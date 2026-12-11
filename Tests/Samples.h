#pragma once
#include <juce_dsp/juce_dsp.h>

// 808s sintéticos muito diferentes entre si, para pôr o Auto-Match à prova.
struct Sample808 { const char* name; float hz, decay, drive, click, extraHz, extra, gain; };

inline const Sample808 samples808[] = {
    { "limpo F#1",        46.25f, 1.5f,  1.0f, 0.0f,    0.0f, 0.0f,  0.6f  },
    { "grave C1 longo",   32.70f, 0.3f,  1.0f, 0.0f,    0.0f, 0.0f,  0.6f  },
    { "agudo G2",         98.00f, 1.5f,  1.5f, 0.0f,    0.0f, 0.0f,  0.6f  },
    { "A1 curto c/click", 55.00f, 6.0f,  1.0f, 0.8f,    0.0f, 0.0f,  0.5f  },
    { "distorcido F1",    43.65f, 1.0f, 12.0f, 0.0f,    0.0f, 0.0f,  0.8f  },
    { "lamacento E1",     41.20f, 1.5f,  1.0f, 0.0f,  280.0f, 0.5f,  0.5f  },
    { "estridente G1",    49.00f, 1.5f,  1.5f, 0.0f,  950.0f, 0.4f,  0.5f  },
    { "muito baixo D2",   73.42f, 1.5f,  2.0f, 0.2f,    0.0f, 0.0f,  0.04f },
};

inline std::vector<float> render808 (const Sample808& s, double sr = 48000.0, double seconds = 4.0)
{
    std::vector<float> audio ((size_t) (sr * seconds));
    const double twoPi = juce::MathConstants<double>::twoPi;
    for (size_t i = 0; i < audio.size(); ++i)
    {
        const double t = (double) i / sr, note = std::fmod (t, 0.857);
        double v = std::tanh (s.drive * std::sin (twoPi * s.hz * note)) / std::tanh ((double) s.drive);
        v += s.extra * std::sin (twoPi * s.extraHz * note);
        v += s.click * std::exp (-note * 300.0) * std::sin (twoPi * 180.0 * note);
        v *= std::exp (-note * s.decay) * juce::jmin (1.0, note * 500.0);
        audio[i] = (float) (v * s.gain);
    }
    return audio;
}
