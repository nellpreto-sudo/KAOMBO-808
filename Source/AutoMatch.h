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

/** Um clique: parte sempre de um ponto neutro (o resultado não depende dos knobs atuais),
    põe a entrada a um nível padrão e corrige zona a zona, medindo o áudio processado,
    até as quatro ficarem dentro do alvo. No fim iguala o volume de saída ao da entrada.
    Nunca na thread de áudio. */
inline MatchResult autoMatch (const std::vector<float>& input, double sampleRate,
                              Settings s, const Targets& targets)
{
    MatchResult best;
    const int length = (int) juce::jmin (input.size(), (size_t) (sampleRate * 6.0));
    if (length < (int) (sampleRate * 0.5))
        return best;

    juce::AudioBuffer<float> source (1, length), work (1, length);
    source.copyFrom (0, 0, input.data(), length);
    const float inputPeak = source.getMagnitude (0, length);
    if (inputPeak < 0.001f)
        return best;

    s.inputDb = juce::jlimit (-18.0f, 18.0f, -6.0f - juce::Decibels::gainToDecibels (inputPeak));
    s.subDb = s.punchDb = s.presenceDb = s.clipDb = s.outputDb = 0.0f;
    s.mudDb = 4.0f;
    s.harmonics = 0.35f;
    s.driveDb = 18.0f;
    s.toneHz = 3000.0f;
    const bool duck = s.duckOn;
    s.duckOn = false;

    float bestError = 1.0e9f;

    auto run = [&] (const Settings& settings)
    {
        Engine engine;
        engine.setSettings (settings);
        engine.prepare (sampleRate, 1);
        work.copyFrom (0, 0, source, 0, 0, length);
        juce::dsp::AudioBlock<float> block (work);
        engine.process (block);
    };

    for (int iteration = 0; iteration < 40; ++iteration)
    {
        run (s);
        Levels zones {};
        if (! analyseReference (work, sampleRate, zones))
            break;

        // Aponta para dentro da janela (margem) para a luz não ficar na fronteira.
        Levels error {};          // positivo = falta, negativo = sobra
        float total = 0.0f;
        int greens = 0;
        for (size_t z = 0; z < zones.size(); ++z)
        {
            const float margin = juce::jmin (1.0f, 0.25f * (targets[z].hi - targets[z].lo));
            const float lo = targets[z].lo + margin, hi = targets[z].hi - margin;
            if (zones[z] < lo)      error[z] = lo - zones[z];
            else if (zones[z] > hi) error[z] = hi - zones[z];

            const bool green = zones[z] >= targets[z].lo && zones[z] <= targets[z].hi;
            greens += green ? 1 : 0;
            total += juce::jmin (20.0f, std::abs (error[z]));
        }

        if (! best.valid || greens > best.greens || (greens == best.greens && total < bestError))
        {
            best = { s, zones, greens, true };
            bestError = total;
        }
        if (total <= 0.0f)
            break;

        const float step = iteration < 20 ? 0.7f : 0.4f;
        auto move = [step] (float& value, float amount, float lo, float hi)
        {
            value = juce::jlimit (lo, hi, value + step * amount);
        };

        const float sub = error[0], punch = error[1], box = error[2], presence = error[3];

        // SUB: EQ na fundamental; se não chegar, o clipper baixa os picos (cliques).
        if (sub > 0.0f)
        {
            if (s.subDb < 12.0f)  move (s.subDb, sub, -12.0f, 12.0f);
            if (s.subDb >= 5.0f || iteration > 6)  move (s.clipDb, sub, 0.0f, 12.0f);
        }
        else if (sub < 0.0f)
        {
            if (s.clipDb > 0.0f)  move (s.clipDb, sub, 0.0f, 12.0f);
            else                  move (s.subDb, sub, -12.0f, 12.0f);
        }

        if (std::abs (punch) > 0.0f)
        {
            move (s.punchDb, punch, -12.0f, 12.0f);
            // sem material no punch, os harmónicos ajudam a criá-lo
            if (punch > 0.0f && s.punchDb >= 12.0f)
                move (s.harmonics, 0.1f, 0.0f, 1.0f);
        }

        if (box < 0.0f)
        {
            if (s.mudDb < 12.0f)  move (s.mudDb, -1.5f * box, 0.0f, 12.0f);
            else                  move (s.harmonics, 0.03f * box, 0.0f, 1.0f);
        }

        if (presence > 0.0f)       // falta: primeiro harmónicos, depois EQ e drive
        {
            if (s.harmonics < 0.7f)          move (s.harmonics, 0.04f * presence, 0.0f, 1.0f);
            else if (s.presenceDb < 12.0f)   move (s.presenceDb, presence, -12.0f, 12.0f);
            else
            {
                move (s.harmonics, 0.03f * presence, 0.0f, 1.0f);
                move (s.driveDb, presence, 0.0f, 30.0f);
                if (iteration > 20)
                    s.saturation = fuzz;     // último recurso para 808s muito limpos
            }
        }
        else if (presence < 0.0f)  // sobra: tira EQ, depois harmónicos
        {
            move (s.presenceDb, presence, -24.0f, 12.0f);
            if (s.presenceDb < -3.0f)
                move (s.harmonics, 0.04f * presence, 0.0f, 1.0f);
        }
    }

    if (best.valid)
    {
        // Mesmo volume antes e depois, sem deixar o pico passar de -0,3 dBFS.
        run (best.settings);
        const float outRms = work.getRMSLevel (0, 0, length);
        const float outPeak = work.getMagnitude (0, length);
        if (outRms > 0.0f && outPeak > 0.0f)
        {
            const float match = juce::Decibels::gainToDecibels (source.getRMSLevel (0, 0, length) / outRms);
            const float room = juce::Decibels::gainToDecibels (Engine::ceiling / outPeak);
            best.settings.outputDb = juce::jlimit (-18.0f, 12.0f, juce::jmin (match, room));
        }
        best.settings.duckOn = duck;
    }
    return best;
}
} // namespace kaombo
