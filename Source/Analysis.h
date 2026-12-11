#pragma once
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <vector>

namespace kaombo
{
constexpr int numBands = 3;                 // SUB, PUNCH, TONE
constexpr float silenceDb = -50.0f;

struct Target { float lo, hi; };
using Targets = std::array<Target, numBands>;
using Levels = std::array<float, numBands>;

/** Presets: o "Trap Moderno" segue a tabela da especificação;
    os outros dois são pontos de partida, a afinar de ouvido ou com Match. */
inline Targets presetTargets (int index)
{
    if (index == 1) return {{ { -10.0f, -7.0f }, { -14.0f, -11.0f }, { -23.0f, -17.0f } }};  // Drill
    if (index == 2) return {{ { -14.0f, -11.0f }, { -12.0f, -9.0f }, { -20.0f, -14.0f } }};  // Boing
    return {{ { -12.0f, -9.0f }, { -14.0f, -11.0f }, { -22.0f, -16.0f } }};                  // Trap
}

/** RMS por banda (30-60, 60-120, 120-800 Hz), 24 dB/oct, janela de 75 ms. */
class BandMeter
{
public:
    void prepare (double sampleRate)
    {
        const float edges[numBands][2] = { { 30, 60 }, { 60, 120 }, { 120, 800 } };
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
        power.fill (0.0f);
    }

    void push (float mono) noexcept
    {
        for (size_t b = 0; b < numBands; ++b)
        {
            float v = mono;
            for (auto& f : filters[b])
                v = f.processSample (0, v);
            power[b] += coeff * (v * v - power[b]);
        }
    }

    float getDb (int band) const noexcept
    {
        return 10.0f * std::log10 (power[(size_t) band] + 1.0e-12f);
    }

private:
    std::array<std::array<juce::dsp::StateVariableTPTFilter<float>, 4>, numBands> filters;
    Levels power {};
    float coeff = 0.0f;
};

/** Analisa uma referência: escolhe os 5 s com mais sub e devolve o RMS médio
    de cada banda nesse trecho (ignora silêncio). Corre fora da thread de áudio. */
inline bool analyseReference (const juce::AudioBuffer<float>& audio, double sampleRate, Levels& result)
{
    BandMeter meter;
    meter.prepare (sampleRate);
    const int hop = (int) (sampleRate * 0.1);
    std::vector<Levels> blocks;

    for (int start = 0; start + hop <= audio.getNumSamples(); start += hop)
    {
        for (int i = start; i < start + hop; ++i)
        {
            float mono = 0.0f;
            for (int c = 0; c < audio.getNumChannels(); ++c)
                mono += audio.getSample (c, i);
            meter.push (mono / (float) audio.getNumChannels());
        }
        Levels p {};
        for (int b = 0; b < numBands; ++b)
            p[(size_t) b] = std::pow (10.0f, meter.getDb (b) * 0.1f);
        blocks.push_back (p);
    }

    if (blocks.empty())
        return false;

    const size_t window = juce::jmin ((size_t) 50, blocks.size());
    size_t best = 0;
    float bestSub = -1.0f;
    for (size_t s = 0; s + window <= blocks.size(); ++s)
    {
        float sum = 0.0f;
        for (size_t i = s; i < s + window; ++i)
            sum += blocks[i][0];
        if (sum > bestSub) { bestSub = sum; best = s; }
    }

    Levels sum {};
    int used = 0;
    for (size_t i = best; i < best + window; ++i)
        if (10.0f * std::log10 (blocks[i][0] + blocks[i][1] + blocks[i][2] + 1.0e-12f) > silenceDb)
        {
            for (size_t b = 0; b < numBands; ++b)
                sum[b] += blocks[i][b];
            ++used;
        }

    if (used == 0)
        return false;

    for (size_t b = 0; b < numBands; ++b)
        result[b] = 10.0f * std::log10 (sum[b] / (float) used + 1.0e-12f);
    return true;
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
    static constexpr int size = 800;
    std::array<juce::dsp::StateVariableTPTFilter<float>, 2> lp;
    std::array<float, size> ring {};
    double rate = 4000.0;
    int factor = 11, write = 0, counter = 0;
};

inline juce::String noteName (float hz)
{
    if (hz <= 0.0f)
        return "--";
    const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int midi = juce::roundToInt (69.0 + 12.0 * std::log2 (hz / 440.0));
    return juce::String (names[((midi % 12) + 12) % 12]) + juce::String (midi / 12 - 1);
}
} // namespace kaombo
