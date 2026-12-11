#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
    // Mesma ordem dos campos de kaombo::Settings.
    const char* const paramIds[] = { "input", "hpf", "sub", "level", "punch", "mud",
                                     "drive", "harm", "tone", "clip", "output" };
}

KaomboProcessor::KaomboProcessor()
    : AudioProcessor (BusesProperties()
          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "KAOMBO", createLayout())
{
    for (size_t i = 0; i < raw.size(); ++i)
        raw[i] = apvts.getRawParameterValue (paramIds[i]);
    for (auto& b : bandDb)
        b.store (-120.0f);
    setTargets (kaombo::presetTargets (0), "Trap Moderno");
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
    add ("sub",    "Sub",          -6.0f, 6.0f,     0.1f, 0.0f,    "dB");
    add ("level",  "Nivelar Sub",   0.0f, 100.0f,   1.0f, 35.0f,   "%");
    add ("punch",  "Punch",        -6.0f, 6.0f,     0.1f, 0.0f,    "dB");
    add ("mud",    "Anti-Lama",     0.0f, 6.0f,     0.1f, 3.0f,    "dB");
    add ("drive",  "Drive",         0.0f, 30.0f,    0.1f, 18.0f,   "dB");
    add ("harm",   "Harmonicos",    0.0f, 100.0f,   1.0f, 25.0f,   "%");
    add ("tone",   "High Cut",   2000.0f, 20000.0f, 1.0f, 5000.0f, "Hz", 6000.0f);
    add ("clip",   "Clipper",       0.0f, 12.0f,    0.1f, 0.0f,    "dB");
    add ("output", "Output",      -18.0f, 12.0f,    0.1f, 0.0f,    "dB");
    add ("offset", "Ajuste Alvo", -18.0f, 12.0f,    0.1f, 0.0f,    "dB");   // só interface
    return layout;
}

kaombo::Settings KaomboProcessor::readSettings() const
{
    auto v = [this] (size_t i) { return raw[i]->load(); };
    return { v (0), v (1), v (2), v (3) * 0.01f, v (4), v (5),
             v (6), v (7) * 0.01f, v (8), v (9), v (10) };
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
}

bool KaomboProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == layouts.getMainInputChannelSet()
        && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

void KaomboProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    engine.setSettings (readSettings());

    juce::dsp::AudioBlock<float> block (buffer);
    engine.process (block);
    pushAnalysis (buffer);
}

void KaomboProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    // Atrasa o sinal seco o mesmo que a latência reportada à DAW.
    juce::dsp::AudioBlock<float> block (buffer);
    bypassDelay.process (juce::dsp::ProcessContextReplacing<float> (block));
    pushAnalysis (buffer);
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
    for (int b = 0; b < kaombo::numBands; ++b)
        bandDb[(size_t) b].store (meter.getDb (b));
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

    const float width[kaombo::numBands] = { 1.5f, 1.5f, 3.0f };
    kaombo::Targets t;
    for (size_t b = 0; b < t.size(); ++b)
        t[b] = { levels[b] - width[b], levels[b] + width[b] };
    setTargets (t, "Ref: " + file.getFileNameWithoutExtension());
    return true;
}

void KaomboProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    const auto t = getTargets();
    for (int b = 0; b < kaombo::numBands; ++b)
    {
        state.setProperty ("lo" + juce::String (b), t[(size_t) b].lo, nullptr);
        state.setProperty ("hi" + juce::String (b), t[(size_t) b].hi, nullptr);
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
        t[(size_t) b].lo = (float) state.getProperty ("lo" + juce::String (b), t[(size_t) b].lo);
        t[(size_t) b].hi = (float) state.getProperty ("hi" + juce::String (b), t[(size_t) b].hi);
    }
    setTargets (t, state.getProperty ("targetName", "Trap Moderno").toString());
}

juce::AudioProcessorEditor* KaomboProcessor::createEditor()
{
    return new KaomboEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new KaomboProcessor();
}
