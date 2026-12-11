#pragma once
#include <juce_dsp/juce_dsp.h>
#include <array>
#include "Analysis.h"

namespace kaombo
{
enum Saturation { tube = 0, tape, fuzz };

struct Settings
{
    float inputDb = 0.0f;
    float hpfHz = 25.0f;       // 20..30 Hz
    float subDb = 0.0f;        // bell na fundamental, ±12 dB
    float level = 0.35f;       // 0..1, nivelador da fundamental
    float punchDb = 0.0f;      // bell 100 Hz, ou 2x a fundamental com Key-Track
    float mudDb = 4.0f;        // corte dinâmico máximo, 0..12 dB
    float driveDb = 18.0f;
    float harmonics = 0.35f;   // mistura paralela, 0..1
    float toneHz = 3000.0f;    // low-pass
    float clipDb = 0.0f;
    float outputDb = -1.0f;
    bool keyTrack = false;
    int saturation = tube;
    bool duckOn = true;        // só atua se chegar sinal ao sidechain
    float duckDb = 3.0f;
    float presenceDb = 0.0f;   // bell 1 kHz, -24..+12 dB (corta ou realça o grit)
};

/** Cadeia: HPF 24 dB/oct -> sub na fundamental -> nivelador e ducking do kick -> punch
    -> corte de lama -> [4x oversampling: harmónicos paralelos -> low-pass -> soft clip] -> saída.
    Não aloca memória depois de prepare(). */
class Engine
{
public:
    static constexpr int chunkSize = 32;
    static constexpr float ceiling = 0.9661f;   // -0.3 dBFS

    void prepare (double sampleRate, int numChannels)
    {
        sr = sampleRate;
        channels = juce::jlimit (1, 2, numChannels);

        oversampling = std::make_unique<juce::dsp::Oversampling<float>> (
            (size_t) channels, 2,
            juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true);
        oversampling->initProcessing (chunkSize);
        osRate = sr * 4.0;

        const juce::dsp::ProcessSpec base { sr, (juce::uint32) chunkSize, (juce::uint32) channels };
        const juce::dsp::ProcessSpec over { osRate, (juce::uint32) chunkSize * 4, (juce::uint32) channels };
        using Type = juce::dsp::StateVariableTPTFilterType;

        auto setup = [] (Filter& f, const juce::dsp::ProcessSpec& spec, Type type, float hz, float q)
        {
            f.prepare (spec);
            f.setType (type);
            f.setCutoffFrequency (hz);
            f.setResonance (q);
        };

        setup (hpf1, base, Type::highpass, settings.hpfHz, 0.5412f);   // Butterworth de 4.ª ordem
        setup (hpf2, base, Type::highpass, settings.hpfHz, 1.3066f);
        setup (subBell, base, Type::bandpass, 45.0f, subQ);
        setup (punchBell, base, Type::bandpass, 100.0f, bellQ);
        setup (mudBand, base, Type::bandpass, 283.0f, mudQ);

        split.prepare (base);
        split.setCutoffFrequency (120.0f);

        setup (harmSource, over, Type::lowpass, 200.0f, 0.707f);
        setup (harmHp1, over, Type::highpass, 100.0f, 0.5412f);
        setup (harmHp2, over, Type::highpass, 100.0f, 1.3066f);
        setup (harmDip, over, Type::bandpass, 283.0f, 1.0f);      // não enche a zona de lama
        setup (harmLift, over, Type::bandpass, 950.0f, 1.0f);     // presença para telemóvel
        setup (harmLp, over, Type::lowpass, 2000.0f, 0.707f);
        setup (toneLp, over, Type::lowpass, settings.toneHz, 0.707f);
        setup (presenceBell, over, Type::bandpass, 1000.0f, presenceQ);

        for (auto* s : { &inputGain, &subGain, &levelAmount, &punchGain, &mudDepth, &outputGain, &hpfHz })
            s->reset (sr, 0.02);
        for (auto* s : { &drive, &harmMix, &clipGain, &toneHz, &presenceGain })
            s->reset (osRate, 0.02);

        fastCoeff = coeff (0.040, sr);
        slowCoeff = coeff (1.5, sr);
        mudCoeff = coeff (0.030, sr);
        keyAttack = coeff (0.001, sr);
        keyRelease = coeff (0.080, sr);
        subHz.reset (sr, 0.03);
        punchHz.reset (sr, 0.03);
        subHz.setCurrentAndTargetValue (45.0f);
        punchHz.setCurrentAndTargetValue (100.0f);
        tracker.prepare (sr);
        envAttack = coeff (0.001, osRate);
        envRelease = coeff (0.080, osRate);

        applyTargets (true);
        reset();
    }

    void reset()
    {
        for (auto* f : { &hpf1, &hpf2, &subBell, &punchBell, &mudBand,
                         &harmSource, &harmHp1, &harmHp2, &harmDip, &harmLift, &harmLp, &toneLp, &presenceBell })
            f->reset();
        split.reset();
        if (oversampling != nullptr)
            oversampling->reset();
        fastPower = slowPower = mudPower = fullPower = env = 0.0f;
        keyEnv = fundamental = 0.0f;
        activeSamples = sinceDetect = 0;
    }

    /** Última fundamental detetada na entrada (Hz), 0 se ainda não houve nota. */
    float getFundamental() const noexcept   { return fundamental; }

    int getLatencySamples() const
    {
        return oversampling != nullptr ? juce::roundToInt (oversampling->getLatencyInSamples()) : 0;
    }

    void setSettings (const Settings& s)
    {
        settings = s;
        applyTargets (false);
    }

    /** key: canais do sidechain (kick), ou nullptr. */
    void process (juce::dsp::AudioBlock<float> block,
                  const float* const* key = nullptr, int keyChannels = 0)
    {
        for (size_t start = 0; start < block.getNumSamples(); start += chunkSize)
        {
            auto chunk = block.getSubBlock (start, juce::jmin ((size_t) chunkSize,
                                                              block.getNumSamples() - start));
            track (chunk);
            processBase (chunk, key, keyChannels, (int) start);
            auto up = oversampling->processSamplesUp (chunk);
            processOversampled (up);
            oversampling->processSamplesDown (chunk);

            const int n = (int) chunk.getNumSamples();
            for (int i = 0; i < n; ++i)
            {
                const float g = outputGain.getNextValue();
                for (int c = 0; c < channels; ++c)
                {
                    // O filtro de downsampling pode ultrapassar o teto: apara só esse excesso.
                    auto& v = chunk.getChannelPointer ((size_t) c)[i];
                    v = juce::jlimit (-ceiling, ceiling, v) * g;
                }
            }
        }
    }

    /** Linear até 70 % do teto, depois curva tanh que nunca o ultrapassa. */
    static float softClip (float x) noexcept
    {
        constexpr float knee = 0.7f * ceiling;
        const float a = std::abs (x);
        if (a <= knee)
            return x;
        return std::copysign (knee + (ceiling - knee) * std::tanh ((a - knee) / (ceiling - knee)), x);
    }

private:
    using Filter = juce::dsp::StateVariableTPTFilter<float>;
    using Smooth = juce::SmoothedValue<float>;

    static constexpr float subQ = 2.0f, bellQ = 1.2f, mudQ = 1.4f, presenceQ = 0.9f;
    static constexpr float gate = 1.0e-5f;   // -50 dB em potência

    static float coeff (double seconds, double rate)
    {
        return (float) (1.0 - std::exp (-1.0 / (seconds * rate)));
    }

    void applyTargets (bool immediately)
    {
        auto set = [immediately] (Smooth& s, float v)
        {
            if (immediately) s.setCurrentAndTargetValue (v);
            else             s.setTargetValue (v);
        };
        auto gain = [] (float db) { return juce::Decibels::decibelsToGain (db); };

        set (inputGain, gain (settings.inputDb));
        set (hpfHz, settings.hpfHz);
        set (subGain, gain (settings.subDb));
        set (levelAmount, settings.level);
        set (punchGain, gain (settings.punchDb));
        set (mudDepth, settings.mudDb);
        set (drive, gain (settings.driveDb));
        set (harmMix, settings.harmonics);
        set (toneHz, juce::jmin (settings.toneHz, (float) (sr * 0.45)));
        set (clipGain, gain (settings.clipDb));
        set (outputGain, gain (settings.outputDb));
        set (presenceGain, gain (settings.presenceDb));
    }

    /** Segue a nota na entrada (a cada 20 ms), também com a janela fechada e no render. */
    void track (const juce::dsp::AudioBlock<float>& block)
    {
        std::array<float, chunkSize> mono {};
        const int n = (int) block.getNumSamples();
        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < n; ++i)
                mono[(size_t) i] += block.getChannelPointer ((size_t) c)[i] / (float) channels;
        tracker.push (mono.data(), n);

        sinceDetect += n;
        if (sinceDetect >= (int) (0.02 * sr))
        {
            sinceDetect = 0;
            const float hz = tracker.detect();
            if (hz > 0.0f)
                fundamental = hz;
        }

        const bool known = fundamental > 0.0f;

        // Em notas graves deixa passar o 2.º harmónico gerado (é o punch que lhes falta).
        const float harmCut = known ? juce::jlimit (52.0f, 100.0f, 1.6f * fundamental) : 100.0f;
        harmHp1.setCutoffFrequency (harmCut);
        harmHp2.setCutoffFrequency (harmCut);
        subHz.setTargetValue (known ? juce::jlimit (28.0f, 120.0f, fundamental) : 45.0f);
        punchHz.setTargetValue (settings.keyTrack && known
                                    ? juce::jlimit (60.0f, 260.0f, 2.0f * fundamental)
                                    : juce::jmax (100.0f, std::sqrt (splitHz (fundamental)
                                                          * punchTopHz (splitHz (fundamental)))));
    }

    void processBase (juce::dsp::AudioBlock<float>& block,
                      const float* const* key, int keyChannels, int keyOffset)
    {
        const int n = (int) block.getNumSamples();
        subBell.setCutoffFrequency (subHz.skip (n));
        punchBell.setCutoffFrequency (punchHz.skip (n));
        const float cutoff = hpfHz.skip (n);
        hpf1.setCutoffFrequency (cutoff);
        hpf2.setCutoffFrequency (cutoff);

        std::array<float, 2> x {}, low {}, high {};

        for (int i = 0; i < n; ++i)
        {
            const float in = inputGain.getNextValue();
            const float sg = subGain.getNextValue();
            const float pg = punchGain.getNextValue();
            const float amount = levelAmount.getNextValue();
            const float depth = mudDepth.getNextValue();

            float lowPower = 0.0f;
            for (int c = 0; c < channels; ++c)
            {
                float v = block.getChannelPointer ((size_t) c)[i] * in;
                v = hpf2.processSample (c, hpf1.processSample (c, v));
                v += (sg - 1.0f) * subBell.processSample (c, v) / subQ;
                split.processSample (c, v, low[(size_t) c], high[(size_t) c]);
                lowPower = juce::jmax (lowPower, low[(size_t) c] * low[(size_t) c]);
            }

            // Nivelador: compara o nível rápido do sub com a média lenta (±6 dB).
            fastPower += fastCoeff * (lowPower - fastPower);
            float levelGain = 1.0f;
            if (fastPower > gate)
            {
                if (activeSamples < (int) (0.1 * sr))
                {
                    ++activeSamples;
                    slowPower = fastPower;
                }
                else
                {
                    slowPower += slowCoeff * (fastPower - slowPower);
                }
                const float ratio = juce::jlimit (0.25f, 4.0f, slowPower / fastPower);
                levelGain = std::pow (ratio, 0.5f * amount);
            }

            // Ducking: o kick no sidechain baixa só os graves do 808.
            float kick = 0.0f;
            for (int c = 0; c < keyChannels; ++c)
                kick = juce::jmax (kick, std::abs (key[c][keyOffset + i]));
            keyEnv += (kick > keyEnv ? keyAttack : keyRelease) * (kick - keyEnv);
            if (settings.duckOn && keyEnv > 0.03f)
            {
                const float amountDb = settings.duckDb * juce::jlimit (0.0f, 1.0f,
                    (juce::Decibels::gainToDecibels (keyEnv) + 30.0f) / 18.0f);
                levelGain *= juce::Decibels::decibelsToGain (-amountDb);
            }

            float bandPower = 0.0f, totalPower = 0.0f;
            for (int c = 0; c < channels; ++c)
            {
                float v = low[(size_t) c] * levelGain + high[(size_t) c];
                v += (pg - 1.0f) * punchBell.processSample (c, v) / bellQ;
                const float mud = mudBand.processSample (c, v) / mudQ;
                bandPower = juce::jmax (bandPower, mud * mud);
                totalPower = juce::jmax (totalPower, v * v);
                x[(size_t) c] = v;
                low[(size_t) c] = mud;
            }

            // Corte dinâmico: só atua quando a zona 150-300 Hz pesa no total.
            mudPower += mudCoeff * (bandPower - mudPower);
            fullPower += mudCoeff * (totalPower - fullPower);
            const float ratioDb = 10.0f * std::log10 ((mudPower + 1.0e-12f) / (fullPower + 1.0e-12f));
            const float cut = depth * juce::jlimit (0.0f, 1.0f, (ratioDb + 24.0f) / 12.0f);
            const float mg = juce::Decibels::decibelsToGain (-cut);

            for (int c = 0; c < channels; ++c)
                block.getChannelPointer ((size_t) c)[i] = x[(size_t) c] + (mg - 1.0f) * low[(size_t) c];
        }
    }

    void processOversampled (juce::dsp::AudioBlock<float>& block)
    {
        const int n = (int) block.getNumSamples();
        toneLp.setCutoffFrequency (toneHz.skip (n));
        const int mode = settings.saturation;
        constexpr float bias = 0.35f;   // assimetria -> harmónicos pares
        const float offset = std::tanh (bias);

        for (int i = 0; i < n; ++i)
        {
            const float d = drive.getNextValue();
            const float mix = harmMix.getNextValue();
            const float cg = clipGain.getNextValue();
            const float pg = presenceGain.getNextValue();

            std::array<float, 2> src {};
            float peak = 0.0f;
            for (int c = 0; c < channels; ++c)
            {
                src[(size_t) c] = harmSource.processSample (c, block.getChannelPointer ((size_t) c)[i]);
                peak = juce::jmax (peak, std::abs (src[(size_t) c]));
            }
            env += (peak > env ? envAttack : envRelease) * (peak - env);
            const float norm = juce::jmax (env, 1.0e-3f);

            for (int c = 0; c < channels; ++c)
            {
                // Normalizado pelo envelope: o timbre não muda com o volume
                // e os harmónicos seguem a cauda do 808.
                const float u = d * src[(size_t) c] / norm;
                float h = mode == fuzz ? juce::jlimit (-0.8f, 1.0f, 4.0f * u)
                        : mode == tape ? u / std::sqrt (1.0f + u * u)
                                       : std::tanh (u + bias) - offset;
                h = harmHp2.processSample (c, harmHp1.processSample (c, h * env));
                h -= 0.5f * harmDip.processSample (c, h);        // -6 dB a 283 Hz
                h += 1.8f * harmLift.processSample (c, h);       // +9 dB a 950 Hz
                h = harmLp.processSample (c, h);

                auto* data = block.getChannelPointer ((size_t) c);
                float v = data[i] + mix * h;
                v += (pg - 1.0f) * presenceBell.processSample (c, v) / presenceQ;
                const float y = toneLp.processSample (c, v);
                data[i] = softClip (y * cg);
            }
        }
    }

    Settings settings;
    double sr = 44100.0, osRate = 176400.0;
    int channels = 2, activeSamples = 0;

    std::unique_ptr<juce::dsp::Oversampling<float>> oversampling;
    Filter hpf1, hpf2, subBell, punchBell, mudBand, harmSource, harmHp1, harmHp2, harmDip, harmLift, harmLp, toneLp, presenceBell;
    juce::dsp::LinkwitzRileyFilter<float> split;

    Smooth inputGain, hpfHz, subGain, levelAmount, punchGain, mudDepth,
           drive, harmMix, toneHz, clipGain, outputGain, presenceGain;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> subHz { 45.0f }, punchHz { 100.0f };
    PitchTracker tracker;
    float keyAttack = 0, keyRelease = 0, keyEnv = 0, fundamental = 0;
    int sinceDetect = 0;

    float fastCoeff = 0, slowCoeff = 0, mudCoeff = 0, envAttack = 0, envRelease = 0;
    float fastPower = 0, slowPower = 0, mudPower = 0, fullPower = 0, env = 0;
};
} // namespace kaombo
