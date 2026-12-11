#pragma once
#include "Engine.h"

namespace kaombo
{
struct MatchResult
{
    Settings settings;
    Levels zones {};
    int greens = 0;
    bool valid = false;
};

/** Processa o áudio capturado várias vezes, corrigindo Sub, Punch, Mud e Harmonics
    até as zonas entrarem no alvo. Devolve a melhor tentativa. Nunca na thread de áudio. */
inline MatchResult autoMatch (const std::vector<float>& input, double sampleRate,
                              Settings settings, const Targets& targets)
{
    MatchResult best;
    float bestError = 1.0e9f;
    const int length = (int) juce::jmin (input.size(), (size_t) (sampleRate * 8.0));
    if (length < (int) (sampleRate * 0.5))
        return best;

    settings.duckOn = false;
    juce::AudioBuffer<float> work (1, length);

    for (int iteration = 0; iteration < 16; ++iteration)
    {
        Engine engine;
        engine.setSettings (settings);
        engine.prepare (sampleRate, 1);
        work.copyFrom (0, 0, input.data(), length);
        juce::dsp::AudioBlock<float> block (work);
        engine.process (block);

        Levels zones {};
        if (! analyseReference (work, sampleRate, zones))
            return best;

        // erro: distância ao alvo (positivo = falta, negativo = sobra)
        Levels error {};
        float total = 0.0f;
        int greens = 0;
        for (size_t z = 0; z < zones.size(); ++z)
        {
            if (zones[z] < targets[z].lo)      error[z] = targets[z].lo - zones[z];
            else if (zones[z] > targets[z].hi) error[z] = targets[z].hi - zones[z];
            total += juce::jmin (12.0f, std::abs (error[z]));
            greens += juce::exactlyEqual (error[z], 0.0f) ? 1 : 0;
        }

        if (! best.valid || greens > best.greens || (greens == best.greens && total < bestError))
        {
            best = { settings, zones, greens, true };
            bestError = total;
        }
        if (greens == numBands)
            break;

        auto nudge = [] (float e, float gain) { return e + (e > 0 ? 0.3f : e < 0 ? -0.3f : 0.0f) > 0
                                                       ? gain * (e + 0.3f) : gain * (e - 0.3f); };
        if (std::abs (error[0]) > 0.0f)
            settings.subDb = juce::jlimit (-6.0f, 6.0f, settings.subDb + nudge (error[0], 0.8f));
        if (std::abs (error[1]) > 0.0f)
            settings.punchDb = juce::jlimit (-6.0f, 6.0f, settings.punchDb + nudge (error[1], 0.7f));
        if (error[2] < 0.0f)
        {
            if (settings.mudDb >= 6.0f)
                settings.harmonics = juce::jmax (0.0f, settings.harmonics - 0.05f);
            settings.mudDb = juce::jlimit (0.0f, 6.0f, settings.mudDb - error[2]);
        }
        if (std::abs (error[3]) > 0.0f)
            settings.harmonics = juce::jlimit (0.0f, 1.0f, settings.harmonics + nudge (error[3], 0.03f));
    }
    return best;
}
} // namespace kaombo
