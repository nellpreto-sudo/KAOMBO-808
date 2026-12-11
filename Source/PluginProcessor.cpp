#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
    // Mesma ordem dos campos de kaombo::Settings.
    const char* const paramIds[] = { "input", "hpf", "sub", "level", "punch", "mud",
                                     "drive", "harm", "tone", "clip", "output",
                                     "keytrack", "sat", "duckon", "duck", "presence" };
}

KaomboProcessor::KaomboProcessor()
    : AudioProcessor (BusesProperties()
          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
          .withInput ("Sidechain Kick", juce::AudioChannelSet::stereo(), false)),
      apvts (*this, nullptr, "KAOMBO", createLayout())
{
    for (size_t i = 0; i < raw.size(); ++i)
        raw[i] = apvts.getRawParameterValue (paramIds[i]);
    for (auto& z : zoneDb)
        z.store (-120.0f);
    setTargets (kaombo::presetTargets (0), kaombo::profileNames[0]);
}

KaomboProcessor::~KaomboProcessor()
{
    stopTimer();
    pool.removeAllJobs (true, 20000);
}

juce::AudioProcessorValueTreeState::ParameterLayout KaomboProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    auto add = [&layout] (const char* id, const char* name, float lo, float hi, float step,
                          float def, const char* unit, float skewCentre = 0.0f)
    {
        juce::NormalisableRange<float> range (lo, hi, step);
        if (skewCentre > 0.0f)
            range.setSkewForCentre (skewCentre);
        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { id, 1 }, name, range, def,
            juce::AudioParameterFloatAttributes()
                .withLabel (unit)
                .withStringFromValueFunction ([step] (float v, int)
                {
                    return step >= 1.0f ? juce::String (juce::roundToInt (v)) : juce::String (v, 1);
                })));
    };

    add ("input",  "Input",       -18.0f, 18.0f,    0.1f, 0.0f,    "dB");
    add ("hpf",    "Low Cut",      20.0f, 30.0f,    0.1f, 25.0f,   "Hz");
    add ("sub",    "Sub Boost",          -12.0f, 12.0f,     0.1f, 0.0f,    "dB");
    add ("level",  "Nivelar Sub",   0.0f, 100.0f,   1.0f, 35.0f,   "%");
    add ("punch",  "Punch",        -12.0f, 12.0f,     0.1f, 0.0f,    "dB");
    add ("mud",    "Mud Cut",       0.0f, 12.0f,     0.1f, 4.0f,    "dB");
    add ("drive",  "Drive",         0.0f, 30.0f,    0.1f, 18.0f,   "dB");
    add ("harm",   "Harmonics",     0.0f, 100.0f,   1.0f, 35.0f,   "%");
    add ("tone",   "High Cut",   2000.0f, 20000.0f, 1.0f, 3000.0f, "Hz", 6000.0f);
    add ("clip",   "Clipper",       0.0f, 12.0f,    0.1f, 0.0f,    "dB");
    add ("output", "Output Trim", -18.0f, 12.0f,    0.1f, -1.0f,    "dB");
    add ("duck",   "Ducking Kick",  0.0f, 12.0f,    0.1f, 3.0f,    "dB");
    add ("presence", "Presence",  -24.0f, 12.0f,    0.1f, 0.0f,    "dB");
    add ("offset", "Ajuste Alvo", -12.0f, 12.0f,    0.1f, 0.0f,    "dB");

    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "keytrack", 1 }, "Key-Track", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "duckon", 1 }, "Sidechain Kick", true));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "sat", 1 }, "Saturacao",
        juce::StringArray { "Tube", "Tape", "Fuzz" }, 0));

    juce::StringArray keys { "Sem tom" };
    for (const char* mode : { " Major", " Minor" })
        for (const char* root : { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" })
            keys.add (juce::String (root) + mode);
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "key", 1 }, "Tom", keys, 0));
    return layout;
}

kaombo::Settings KaomboProcessor::readSettings() const
{
    auto v = [this] (size_t i) { return raw[i]->load(); };
    return { v (0), v (1), v (2), v (3) * 0.01f, v (4), v (5),
             v (6), v (7) * 0.01f, v (8), v (9), v (10),
             v (11) > 0.5f, juce::roundToInt (v (12)), v (13) > 0.5f, v (14), v (15) };
}

void KaomboProcessor::prepareToPlay (double sampleRate, int)
{
    engine.setSettings (readSettings());
    engine.prepare (sampleRate, getTotalNumOutputChannels());
    meter.prepare (sampleRate);

    const int latency = engine.getLatencySamples();
    setLatencySamples (latency);

    bypassDelay.prepare ({ sampleRate, 8192, (juce::uint32) juce::jmax (1, getTotalNumOutputChannels()) });
    bypassDelay.setDelay ((float) latency);

    // Memória do Auto-Match: 4 compassos até 60 BPM (16 s), reservada aqui.
    const juce::ScopedLock lock (captureLock);
    captureState.store (idle);
    capture.assign ((size_t) (sampleRate * 6.0), 0.0f);
    captureRate = sampleRate;
}

bool KaomboProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    auto monoOrStereo = [] (const juce::AudioChannelSet& set)
    {
        return set == juce::AudioChannelSet::mono() || set == juce::AudioChannelSet::stereo();
    };
    if (layouts.inputBuses.size() > 1)
    {
        const auto key = layouts.getChannelSet (true, 1);
        if (! key.isDisabled() && ! monoOrStereo (key))
            return false;
    }
    return out == layouts.getMainInputChannelSet() && monoOrStereo (out);
}

void KaomboProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    engine.setSettings (readSettings());

    auto main = getBusBuffer (buffer, true, 0);
    captureInput (main);

    const float* const* key = nullptr;
    int keyChannels = 0;
    juce::AudioBuffer<float> side;
    if (getBusCount (true) > 1 && getChannelCountOfBus (true, 1) > 0)
    {
        side = getBusBuffer (buffer, true, 1);   // só referencia os canais, não aloca
        key = side.getArrayOfReadPointers();
        keyChannels = side.getNumChannels();
    }
    keyPresent.store (keyChannels > 0 && side.getMagnitude (0, side.getNumSamples()) > 0.03f);

    juce::dsp::AudioBlock<float> block (main);
    engine.process (block, key, keyChannels);
    fundamental.store (engine.getFundamental());
    meter.setFundamental (engine.getFundamental());
    pushAnalysis (main);
}

void KaomboProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    // Atrasa o sinal seco o mesmo que a latência reportada à DAW.
    auto main = getBusBuffer (buffer, true, 0);
    juce::dsp::AudioBlock<float> block (main);
    bypassDelay.process (juce::dsp::ProcessContextReplacing<float> (block));
    pushAnalysis (main);
}

void KaomboProcessor::captureInput (const juce::AudioBuffer<float>& input)
{
    int state = captureState.load();
    if (state != armed && state != recording)
        return;

    const int channels = input.getNumChannels();
    if (channels == 0)
        return;

    if (state == armed)
    {
        if (input.getMagnitude (0, input.getNumSamples()) < 0.01f)
            return;                          // espera pela primeira nota
        capturePos.store (0);
        if (! captureState.compare_exchange_strong (state, recording))
            return;                          // cancelado entretanto
    }

    const int length = juce::jmin (captureLength.load(), (int) capture.size());
    int pos = capturePos.load();
    for (int i = 0; i < input.getNumSamples() && pos < length; ++i, ++pos)
    {
        float mono = 0.0f;
        for (int c = 0; c < channels; ++c)
            mono += input.getSample (c, i);
        capture[(size_t) pos] = mono / (float) channels;
    }
    capturePos.store (pos);
    if (pos >= length)
    {
        int expected = recording;
        captureState.compare_exchange_strong (expected, ready);
    }
}

void KaomboProcessor::pushAnalysis (const juce::AudioBuffer<float>& buffer)
{
    const int n = buffer.getNumSamples();
    const int channels = juce::jmin (2, buffer.getNumChannels());
    if (channels == 0)
        return;

    int start1, size1, start2, size2;
    fifo.prepareToWrite (n, start1, size1, start2, size2);

    for (int i = 0; i < n; ++i)
    {
        float mono = buffer.getSample (0, i);
        if (channels == 2)
            mono = 0.5f * (mono + buffer.getSample (1, i));
        meter.push (mono);

        if (i < size1)               scope[(size_t) (start1 + i)] = mono;
        else if (i - size1 < size2)  scope[(size_t) (start2 + i - size1)] = mono;
    }

    fifo.finishedWrite (size1 + size2);

    kaombo::Levels power {};
    for (int b = 0; b < kaombo::numBands; ++b)
        power[(size_t) b] = meter.getPower (b);
    const auto zones = kaombo::zoneValues (power, meter.getPeak());
    for (size_t z = 0; z < zones.size(); ++z)
        zoneDb[z].store (zones[z]);
    lowDb.store (10.0f * std::log10 (power[0] + power[1] + 1.0e-12f));
}

//==============================================================================
void KaomboProcessor::startAutoMatch()
{
    if (captureState.load() != idle || matching.load() || capture.empty())
        return;

    captureLength.store ((int) (4.0 * captureRate));   // 4 s chegam
    capturePos.store (0);
    status = {};
    captureState.store (armed);
    startTimerHz (10);            // conclui mesmo que a janela seja fechada
}

void KaomboProcessor::cancelAutoMatch()
{
    captureState.store (idle);
    stopTimer();
}

void KaomboProcessor::timerCallback()
{
    pollAutoMatch();
    if (captureState.load() == idle && ! matching.load())
        stopTimer();
}

juce::String KaomboProcessor::pollAutoMatch()
{
    const int state = captureState.load();
    if (state == armed)
        return "A espera do 808...";
    if (state == recording)
        return "A ouvir " + juce::String (juce::roundToInt (100.0 * capturePos.load()
                                                          / juce::jmax (1, captureLength.load()))) + "%";

    if (state == ready)
    {
        const juce::ScopedLock lock (captureLock);
        const int length = juce::jmin (capturePos.load(), (int) capture.size());
        auto audio = std::make_shared<std::vector<float>> (capture.begin(), capture.begin() + length);
        const double rate = captureRate;
        const auto settings = readSettings();
        const auto goal = getEffectiveTargets();
        captureState.store (idle);
        matching.store (true);

        pool.addJob ([this, audio, rate, settings, goal]
        {
            const auto found = kaombo::autoMatch (*audio, rate, settings, goal);
            const juce::ScopedLock resultGuard (resultLock);
            result = found;
            resultReady.store (true);
        });
    }

    if (resultReady.exchange (false))
    {
        kaombo::MatchResult r;
        {
            const juce::ScopedLock resultGuard (resultLock);
            r = result;
        }
        matching.store (false);

        if (r.valid)
        {
            auto set = [this] (const char* id, float value)
            {
                if (auto* p = apvts.getParameter (id))
                {
                    p->beginChangeGesture();
                    p->setValueNotifyingHost (p->convertTo0to1 (value));
                    p->endChangeGesture();
                }
            };
            set ("input", r.settings.inputDb);
            set ("sub", r.settings.subDb);
            set ("presence", r.settings.presenceDb);
            set ("drive", r.settings.driveDb);
            set ("clip", r.settings.clipDb);
            set ("tone", r.settings.toneHz);
            set ("output", r.settings.outputDb);
            set ("sat", (float) r.settings.saturation);
            set ("punch", r.settings.punchDb);
            set ("mud", r.settings.mudDb);
            set ("harm", r.settings.harmonics * 100.0f);
            status = "Auto-Match: " + juce::String (r.greens) + "/4 no verde";
        }
        else
        {
            status = "Auto-Match: sem sinal util";
        }
    }

    return matching.load() ? juce::String ("A calcular...") : status;
}

int KaomboProcessor::readScope (float* dest, int maxSamples)
{
    int start1, size1, start2, size2;
    fifo.prepareToRead (juce::jmin (maxSamples, fifo.getNumReady()), start1, size1, start2, size2);
    std::copy_n (scope.begin() + start1, size1, dest);
    std::copy_n (scope.begin() + start2, size2, dest + size1);
    fifo.finishedRead (size1 + size2);
    return size1 + size2;
}

kaombo::Targets KaomboProcessor::getTargets() const
{
    kaombo::Targets t;
    for (size_t b = 0; b < t.size(); ++b)
        t[b] = { targets[b * 2].load(), targets[b * 2 + 1].load() };
    return t;
}

kaombo::Targets KaomboProcessor::getEffectiveTargets() const
{
    return kaombo::shifted (getTargets(), apvts.getRawParameterValue ("offset")->load());
}

void KaomboProcessor::setTargets (const kaombo::Targets& t, const juce::String& name)
{
    for (size_t b = 0; b < t.size(); ++b)
    {
        targets[b * 2].store (t[b].lo);
        targets[b * 2 + 1].store (t[b].hi);
    }
    const juce::ScopedLock lock (nameLock);
    targetName = name;
}

juce::String KaomboProcessor::getTargetName() const
{
    const juce::ScopedLock lock (nameLock);
    return targetName;
}

bool KaomboProcessor::matchReference (const juce::File& file)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->numChannels == 0)
        return false;

    const int length = (int) juce::jmin (reader->lengthInSamples,
                                         (juce::int64) (reader->sampleRate * 300.0));
    if (length <= 0)
        return false;

    juce::AudioBuffer<float> audio ((int) juce::jmin (2u, reader->numChannels), length);
    if (! reader->read (&audio, 0, length, 0, true, true))
        return false;

    kaombo::Levels levels {};
    if (! kaombo::analyseReference (audio, reader->sampleRate, levels))
        return false;

    const kaombo::Targets t {{ { levels[0] - 1.5f, levels[0] + 1.5f },
                              { levels[1] - 3.0f, levels[1] + 3.0f },
                              { -60.0f,           levels[2] + 2.0f },
                              { levels[3] - 4.0f, levels[3] + 4.0f } }};
    setTargets (t, "Ref: " + file.getFileNameWithoutExtension());
    return true;
}

void KaomboProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    const auto t = getTargets();
    for (int b = 0; b < kaombo::numBands; ++b)
    {
        state.setProperty ("zoneLo" + juce::String (b), t[(size_t) b].lo, nullptr);
        state.setProperty ("zoneHi" + juce::String (b), t[(size_t) b].hi, nullptr);
    }
    state.setProperty ("targetName", getTargetName(), nullptr);

    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void KaomboProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return;

    const auto state = juce::ValueTree::fromXml (*xml);
    apvts.replaceState (state);

    auto t = kaombo::presetTargets (0);
    for (int b = 0; b < kaombo::numBands; ++b)
    {
        t[(size_t) b].lo = (float) state.getProperty ("zoneLo" + juce::String (b), t[(size_t) b].lo);
        t[(size_t) b].hi = (float) state.getProperty ("zoneHi" + juce::String (b), t[(size_t) b].hi);
    }
    setTargets (t, state.getProperty ("targetName", kaombo::profileNames[0]).toString());
}

juce::AudioProcessorEditor* KaomboProcessor::createEditor()
{
    return new KaomboEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new KaomboProcessor();
}
