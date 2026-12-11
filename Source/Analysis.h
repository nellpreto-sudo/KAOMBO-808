#pragma once
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <vector>

namespace kaombo
{
constexpr int numBands = 4;                 // SUB, PUNCH, BOXINESS, PRESENCE
constexpr float silenceDb = -50.0f;

struct Target { float lo, hi; };
using Targets = std::array<Target, numBands>;
using Levels = std::array<float, numBands>;

inline const char* const profileNames[] = { "Modern Trap", "Aggressive Trap",
                                            "Clean Sub (R&B / Afro)", "Club / Bass Heavy" };

/** Alvos relativos, independentes do ganho da pista:
    SUB e PUNCH em dB abaixo do pico; BOXINESS e PRESENCE em dB abaixo da fundamental. */
inline Targets presetTargets (int index)
{
    if (index == 1) return {{ { -9, -1 }, { -18, -6 },  { -60, -10 }, { -22, -12 } }};  // Aggressive
    if (index == 2) return {{ { -7, -1 }, { -22, -10 }, { -60, -16 }, { -48, -28 } }};  // Clean Sub
    if (index == 3) return {{ { -7, -1 }, { -20, -9 },  { -60, -16 }, { -36, -22 } }};  // Club
    return {{ { -8, -1 }, { -19, -8 }, { -60, -12 }, { -28, -16 } }};                    // Modern Trap
}

/** O "Ajuste Alvo" sobe ou desce as janelas verdes das quatro zonas. */
inline Targets shifted (Targets t, float offsetDb)
{
    for (auto& z : t)
    {
        if (z.lo > -59.0f)
            z.lo += offsetDb;
        z.hi += offsetDb;
    }
    return t;
}

/** Fronteira SUB/PUNCH: sobe com notas agudas para a fundamental ficar sempre no SUB. */
inline float splitHz (float fundamental) noexcept
{
    return juce::jlimit (60.0f, 130.0f, fundamental * 1.3f);
}

inline float punchTopHz (float split) noexcept   { return juce::jmax (130.0f, 2.0f * split); }

/** RMS por banda (24 dB/oct, janela de 75 ms) e pico geral com queda de 500 ms. */
class BandMeter
{
public:
    void prepare (double sampleRate)
    {
        const float edges[numBands][2] = { { 25, 60 }, { 60, 130 }, { 200, 400 }, { 700, 1500 } };
        const juce::dsp::ProcessSpec spec { sampleRate, 512, 1 };
        const float q[2] = { 0.5412f, 1.3066f };

        for (int b = 0; b < numBands; ++b)
            for (int k = 0; k < 4; ++k)
            {
                auto& f = filters[(size_t) b][(size_t) k];
                f.prepare (spec);
                f.setType (k < 2 ? juce::dsp::StateVariableTPTFilterType::highpass
                                 : juce::dsp::StateVariableTPTFilterType::lowpass);
                f.setCutoffFrequency (edges[b][k < 2 ? 0 : 1]);
                f.setResonance (q[k % 2]);
                f.reset();
            }

        coeff = (float) (1.0 - std::exp (-1.0 / (0.075 * sampleRate)));
        release = (float) std::exp (-1.0 / (0.5 * sampleRate));
        power.fill (0.0f);
        peak = 0.0f;
        split = 60.0f;
    }

    /** Adapta SUB e PUNCH à nota. Não aloca: pode ser chamado na thread de áudio. */
    void setFundamental (float hz) noexcept
    {
        const float wanted = splitHz (hz);
        if (std::abs (wanted - split) < 1.0f)
            return;
        split = wanted;
        for (size_t k = 0; k < 2; ++k)
        {
            filters[0][k + 2].setCutoffFrequency (split);          // topo do SUB
            filters[1][k].setCutoffFrequency (split);              // base do PUNCH
            filters[1][k + 2].setCutoffFrequency (punchTopHz (split));
        }
    }

    void push (float mono) noexcept
    {
        peak = juce::jmax (std::abs (mono), peak * release);
        for (size_t b = 0; b < numBands; ++b)
        {
            float v = mono;
            for (auto& f : filters[b])
                v = f.processSample (0, v);
            power[b] += coeff * (v * v - power[b]);
        }
    }

    float getPower (int band) const noexcept   { return power[(size_t) band]; }
    float getPeak() const noexcept             { return peak; }

private:
    std::array<std::array<juce::dsp::StateVariableTPTFilter<float>, 4>, numBands> filters;
    Levels power {};
    float coeff = 0.0f, release = 0.0f, peak = 0.0f, split = 60.0f;
};

/** Converte potências por banda + pico nas quatro leituras relativas. */
inline Levels zoneValues (const Levels& power, float peak) noexcept
{
    auto db = [] (float p) { return 10.0f * std::log10 (p + 1.0e-12f); };
    const float peakDb = db (peak * peak);
    const float fundamental = juce::jmax (db (power[0]), db (power[1]));
    return { db (power[0]) - peakDb, db (power[1]) - peakDb,
             db (power[2]) - fundamental, db (power[3]) - fundamental };
}

/** Deteção da fundamental com o algoritmo YIN, 25-200 Hz.
    Alimentado pela thread da interface, nunca pela de áudio. */
class PitchTracker
{
public:
    void prepare (double sampleRate)
    {
        factor = juce::jmax (1, (int) (sampleRate / 4000.0));
        rate = sampleRate / factor;

        const juce::dsp::ProcessSpec spec { sampleRate, 512, 1 };
        for (size_t k = 0; k < lp.size(); ++k)
        {
            lp[k].prepare (spec);
            lp[k].setType (juce::dsp::StateVariableTPTFilterType::lowpass);
            lp[k].setCutoffFrequency (400.0f);
            lp[k].setResonance (k == 0 ? 0.5412f : 1.3066f);
            lp[k].reset();
        }
        ring.fill (0.0f);
        write = counter = 0;
    }

    void push (const float* data, int n)
    {
        for (int i = 0; i < n; ++i)
        {
            const float v = lp[1].processSample (0, lp[0].processSample (0, data[i]));
            if (++counter >= factor)
            {
                counter = 0;
                ring[(size_t) write] = v;
                write = (write + 1) % size;
            }
        }
    }

    /** Hz, ou 0 se não houver nota clara. */
    float detect() const
    {
        std::array<float, size> x {};
        float energy = 0.0f;
        for (int i = 0; i < size; ++i)
        {
            x[(size_t) i] = ring[(size_t) ((write + i) % size)];
            energy += x[(size_t) i] * x[(size_t) i];
        }
        if (energy / size < 1.0e-5f)
            return 0.0f;

        const int minLag = (int) (rate / 200.0);
        const int maxLag = juce::jmin ((int) (rate / 25.0) + 1, size / 2);
        const int length = size - maxLag;

        std::array<float, size / 2 + 1> d {};
        float running = 0.0f;
        d[0] = 1.0f;
        for (int lag = 1; lag <= maxLag; ++lag)
        {
            float sum = 0.0f;
            for (int i = size - length - lag; i < size - lag; ++i)
            {
                const float diff = x[(size_t) i] - x[(size_t) (i + lag)];
                sum += diff * diff;
            }
            running += sum;
            d[(size_t) lag] = running > 0.0f ? sum * (float) lag / running : 1.0f;
        }

        for (int lag = juce::jmax (2, minLag); lag < maxLag; ++lag)
        {
            if (d[(size_t) lag] < 0.15f)
            {
                while (lag + 1 < maxLag && d[(size_t) lag + 1] < d[(size_t) lag])
                    ++lag;
                const float a = d[(size_t) lag - 1], b = d[(size_t) lag], c = d[(size_t) lag + 1];
                const float denom = a - 2.0f * b + c;
                const float shift = std::abs (denom) > 1.0e-9f ? 0.5f * (a - c) / denom : 0.0f;
                return (float) (rate / (lag + shift));
            }
        }
        return 0.0f;
    }

private:
    static constexpr int size = 480;   // 120 ms a 4 kHz
    std::array<juce::dsp::StateVariableTPTFilter<float>, 2> lp;
    std::array<float, size> ring {};
    double rate = 4000.0;
    int factor = 11, write = 0, counter = 0;
};

/** Analisa os 5 s com mais graves de um áudio e devolve as leituras relativas.
    Corre fora da thread de áudio. */
inline bool analyseReference (const juce::AudioBuffer<float>& audio, double sampleRate, Levels& result)
{
    BandMeter meter;
    meter.prepare (sampleRate);
    const int hop = (int) (sampleRate * 0.1);

    PitchTracker tracker;
    tracker.prepare (sampleRate);
    std::vector<float> monoBlock ((size_t) juce::jmax (1, hop));

    struct Block { Levels power; float peak; };
    std::vector<Block> blocks;

    for (int start = 0; start + hop <= audio.getNumSamples(); start += hop)
    {
        for (int i = start; i < start + hop; ++i)
        {
            float mono = 0.0f;
            for (int c = 0; c < audio.getNumChannels(); ++c)
                mono += audio.getSample (c, i);
            monoBlock[(size_t) (i - start)] = mono / (float) audio.getNumChannels();
        }
        tracker.push (monoBlock.data(), hop);
        const float hz = tracker.detect();
        if (hz > 0.0f)
            meter.setFundamental (hz);
        for (float v : monoBlock)
            meter.push (v);
        Block block { {}, meter.getPeak() };
        for (int b = 0; b < numBands; ++b)
            block.power[(size_t) b] = meter.getPower (b);
        blocks.push_back (block);
    }

    if (blocks.empty())
        return false;

    auto low = [&blocks] (size_t i) { return blocks[i].power[0] + blocks[i].power[1]; };
    const size_t window = juce::jmin ((size_t) 50, blocks.size());
    size_t best = 0;
    float bestLow = -1.0f;
    for (size_t s = 0; s + window <= blocks.size(); ++s)
    {
        float sum = 0.0f;
        for (size_t i = s; i < s + window; ++i)
            sum += low (i);
        if (sum > bestLow) { bestLow = sum; best = s; }
    }

    Levels sum {};
    float peakSum = 0.0f;
    int used = 0;
    for (size_t i = best; i < best + window; ++i)
        if (10.0f * std::log10 (low (i) + 1.0e-12f) > silenceDb)
        {
            for (size_t b = 0; b < numBands; ++b)
                sum[b] += blocks[i].power[b];
            peakSum += blocks[i].peak;
            ++used;
        }

    if (used == 0)
        return false;

    for (auto& p : sum)
        p /= (float) used;
    result = zoneValues (sum, peakSum / (float) used);
    return true;
}

inline juce::String noteName (float hz)
{
    if (hz <= 0.0f)
        return "--";
    const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int midi = juce::roundToInt (69.0 + 12.0 * std::log2 (hz / 440.0));
    return juce::String (names[((midi % 12) + 12) % 12]) + juce::String (midi / 12 - 1);
}
} // namespace kaombo
