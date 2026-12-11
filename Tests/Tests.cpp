// Testes sem DAW: DSP, medidores, pitch, estado e captura da interface.
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <iostream>

namespace
{
int failures = 0;

void check (bool ok, const juce::String& what)
{
    std::cout << (ok ? "  OK   " : " FALHA ") << what << std::endl;
    if (! ok)
        ++failures;
}

void sine (juce::AudioBuffer<float>& b, double sr, float hz, float amp, juce::int64 offset = 0)
{
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (c, i, amp * (float) std::sin (juce::MathConstants<double>::twoPi * hz
                                                       * (double) (offset + i) / sr));
}

void render (kaombo::Engine& e, juce::AudioBuffer<float>& b)
{
    juce::dsp::AudioBlock<float> block (b);
    e.process (block);
}
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;

    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (int channels : { 1, 2 })
        {
            kaombo::Settings s;
            s.inputDb = 18; s.subDb = 6; s.punchDb = 6; s.mudDb = 6;
            s.driveDb = 30; s.harmonics = 1; s.level = 1; s.clipDb = 12; s.outputDb = 0;
            s.keyTrack = true;
            s.saturation = channels == 1 ? kaombo::fuzz : kaombo::tape;
            kaombo::Engine e;
            e.setSettings (s);
            e.prepare (sr, channels);
            juce::AudioBuffer<float> b (channels, (int) sr);
            sine (b, sr, 43.65f, 1.0f);
            render (e, b);
            bool finite = true;
            for (int c = 0; c < channels; ++c)
                for (int i = 0; i < b.getNumSamples(); ++i)
                    finite = finite && std::isfinite (b.getSample (c, i));
            const float peak = b.getMagnitude (0, b.getNumSamples());
            check (finite && peak <= kaombo::Engine::ceiling + 1.0e-4f, "extremos " + juce::String (sr) + " Hz, " + juce::String (channels)
                   + " canais: pico " + juce::String (peak, 3));
        }

    {   // latência reportada = atraso real
        kaombo::Settings s;
        s.level = 0; s.mudDb = 0; s.harmonics = 0; s.toneHz = 20000; s.outputDb = 0;
        kaombo::Engine e;
        e.setSettings (s);
        e.prepare (48000, 1);
        juce::AudioBuffer<float> in (1, 48000), out (1, 48000);
        sine (in, 48000, 500.0f, 0.2f);
        out.makeCopyOf (in);
        render (e, out);
        const int latency = e.getLatencySamples();
        // o HPF e o crossover rodam a fase: mede-se com um impulso
        e.reset();
        juce::AudioBuffer<float> imp (1, 2048);
        imp.clear();
        imp.setSample (0, 0, 0.5f);
        render (e, imp);
        int at = 0;
        for (int i = 1; i < 2048; ++i)
            if (std::abs (imp.getSample (0, i)) > std::abs (imp.getSample (0, at)))
                at = i;
        check (latency > 0 && std::abs (at - latency) <= 3,
               "latencia reportada " + juce::String (latency) + ", impulso em " + juce::String (at));
        check (std::abs (out.getRMSLevel (0, 24000, 24000) / in.getRMSLevel (0, 24000, 24000) - 1.0f) < 0.05f,
               "500 Hz passa a ganho unitario sem processamento");
    }

    {   // harmónicos aparecem sem engordar o sub
        auto spectrumAt = [] (float mix, float hz)
        {
            kaombo::Settings s;
            s.harmonics = mix; s.level = 0; s.mudDb = 0;
            kaombo::Engine e;
            e.setSettings (s);
            e.prepare (48000, 1);
            juce::AudioBuffer<float> b (1, 96000);
            sine (b, 48000, 50.0f, 0.4f);
            render (e, b);
            double re = 0, im = 0;
            for (int i = 48000; i < 96000; ++i)
            {
                const double p = juce::MathConstants<double>::twoPi * hz * i / 48000.0;
                re += b.getSample (0, i) * std::cos (p);
                im += b.getSample (0, i) * std::sin (p);
            }
            return (float) juce::Decibels::gainToDecibels (2.0 * std::sqrt (re * re + im * im) / 48000.0, -120.0);
        };
        for (float hz : { 150.0f, 250.0f, 750.0f, 950.0f })
        {
            const float off = spectrumAt (0.0f, hz), on = spectrumAt (0.5f, hz);
            check (on > off + 10.0f, "harmonico " + juce::String (hz) + " Hz: " + juce::String (off, 1)
                   + " -> " + juce::String (on, 1) + " dB");
        }
        const float d = spectrumAt (0.5f, 50.0f) - spectrumAt (0.0f, 50.0f);
        check (std::abs (d) < 1.0f, "fundamental muda " + juce::String (d, 2) + " dB com harmonicos a 50%");
    }

    {   // nivelador: duas notas com 6 dB de diferença
        auto difference = [] (float amount)
        {
            kaombo::Settings s;
            s.level = amount; s.mudDb = 0; s.harmonics = 0;
            kaombo::Engine e;
            e.setSettings (s);
            e.prepare (48000, 1);
            juce::AudioBuffer<float> loud (1, 96000), quiet (1, 19200);
            sine (loud, 48000, 43.65f, 0.4f);
            sine (quiet, 48000, 43.65f, 0.2f);
            render (e, loud);
            render (e, quiet);
            return juce::Decibels::gainToDecibels (loud.getRMSLevel (0, 76800, 19200)
                                                   / quiet.getRMSLevel (0, 9600, 9600));
        };
        const float off = difference (0.0f), half = difference (0.35f), full = difference (1.0f);
        check (full < off - 2.0f, "diferenca entre notas: 0% = " + juce::String (off, 1) + " dB, 35% = "
               + juce::String (half, 1) + " dB, 100% = " + juce::String (full, 1) + " dB");
    }

    for (float hz : { 32.7f, 43.65f, 55.0f, 98.0f })
        for (double sr : { 44100.0, 96000.0 })
        {
            kaombo::PitchTracker p;
            p.prepare (sr);
            juce::AudioBuffer<float> b (1, (int) sr);
            sine (b, sr, hz, 0.5f);
            p.push (b.getReadPointer (0), b.getNumSamples());
            const float found = p.detect();
            check (std::abs (found - hz) < hz * 0.01f, "pitch " + juce::String (hz) + " Hz -> "
                   + juce::String (found, 2) + " " + kaombo::noteName (found));
        }

    {   // referência: um seno puro lê -3 dB relativo ao pico, a qualquer volume
        juce::AudioBuffer<float> b (2, 48000 * 8);
        for (float amp : { 0.5f, 0.05f })
        {
            sine (b, 48000, 43.65f, amp);
            kaombo::Levels levels {};
            const bool ok = kaombo::analyseReference (b, 48000, levels);
            check (ok && std::abs (levels[0] + 3.0f) < 1.0f,
                   "seno a pico " + juce::String (amp) + ": SUB " + juce::String (levels[0], 2) + " dB do pico");
        }

        sine (b, 48000, 43.65f, 0.5f);
        juce::TemporaryFile temp (".wav");
        {
            auto stream = temp.getFile().createOutputStream();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatWriter> writer (
                wav.createWriterFor (stream.release(), 48000, 2, 24, {}, 0));
            writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }
        KaomboProcessor a, c;
        check (a.matchReference (temp.getFile()), "match de um WAV");
        juce::MemoryBlock state;
        a.getStateInformation (state);
        c.setStateInformation (state.getData(), (int) state.getSize());
        check (std::abs (a.getTargets()[0].lo - c.getTargets()[0].lo) < 0.01f
               && a.getTargetName() == c.getTargetName(), "alvos guardados com o projeto");
    }

    {   // ducking: o kick no sidechain baixa os graves
        auto levelWith = [] (bool on)
        {
            kaombo::Settings s;
            s.duckOn = on; s.duckDb = 6; s.level = 0; s.harmonics = 0;
            kaombo::Engine e;
            e.setSettings (s);
            e.prepare (48000, 1);
            juce::AudioBuffer<float> b (1, 48000), kick (1, 48000);
            sine (b, 48000, 46.25f, 0.4f);
            sine (kick, 48000, 60.0f, 0.8f);
            juce::dsp::AudioBlock<float> block (b);
            e.process (block, kick.getArrayOfReadPointers(), 1);
            return juce::Decibels::gainToDecibels (b.getRMSLevel (0, 24000, 24000));
        };
        const float d = levelWith (true) - levelWith (false);
        check (d < -4.0f && d > -7.0f, "ducking de 6 dB mede " + juce::String (d, 1) + " dB");
    }

    // Auto-Match em 808s sintéticos (F#1 com decaimento), nos quatro perfis
    {
        std::vector<float> audio (48000 * 6);
        for (size_t i = 0; i < audio.size(); ++i)
        {
            const double t = (double) i / 48000.0, note = std::fmod (t, 0.857);
            audio[i] = (float) (0.6 * std::exp (-note * 1.5) * std::tanh (1.5 * std::sin (
                           juce::MathConstants<double>::twoPi * 46.25 * t)));
        }
        for (int profile = 0; profile < 4; ++profile)
        {
            kaombo::Settings s;
            const auto targets = kaombo::presetTargets (profile);
            const auto r = kaombo::autoMatch (audio, 48000, s, targets);
            juce::String text;
            for (auto v : r.zones)
                text << juce::String (v, 1) << " ";
            check (r.valid && r.greens >= 3, juce::String ("auto-match ") + kaombo::profileNames[profile] + ": "
                   + juce::String (r.greens) + "/4 [" + text + "] sub " + juce::String (r.settings.subDb, 1)
                   + " punch " + juce::String (r.settings.punchDb, 1) + " mud " + juce::String (r.settings.mudDb, 1)
                   + " harm " + juce::String (r.settings.harmonics, 2));
        }

        // o fluxo completo no processador: captura -> cálculo -> knobs
        KaomboProcessor p;
        p.setPlayConfigDetails (2, 2, 48000, 512);
        p.prepareToPlay (48000, 512);
        p.startAutoMatch();
        juce::AudioBuffer<float> b (2, 512);
        juce::MidiBuffer midi;
        for (size_t pos = 0; p.isListening() && pos < 48000 * 20; pos += 512)
        {
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 512; ++i)
                    b.setSample (c, i, audio[(pos + (size_t) i) % audio.size()]);
            p.processBlock (b, midi);
        }
        juce::String status = p.pollAutoMatch();
        for (int i = 0; i < 600 && ! status.startsWith ("Auto-Match"); ++i)
        {
            juce::Thread::sleep (100);
            status = p.pollAutoMatch();
        }
        check (status.contains ("verde"), "auto-match no processador: " + status);
        check (std::abs (p.getFundamental() - 46.25f) < 0.6f,
               "fundamental seguida no audio: " + juce::String (p.getFundamental(), 2) + " Hz");
    }

    if (argc > 1)   // captura da interface com um 808 em Fá1
    {
        KaomboProcessor p;
        p.setPlayConfigDetails (2, 2, 48000, 512);
        p.prepareToPlay (48000, 512);
        if (auto* key = p.apvts.getParameter ("key"))
            key->setValueNotifyingHost (key->convertTo0to1 (19.0f));   // F# Minor
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        juce::AudioBuffer<float> b (2, 512);
        juce::MidiBuffer midi;
        juce::int64 pos = 0;
        for (int frame = 0; frame < 45; ++frame)
        {
            for (int k = 0; k < 3; ++k, pos += 512)
            {
                sine (b, 48000, 46.25f, 0.42f, pos);
                p.processBlock (b, midi);
            }
            juce::MessageManager::getInstance()->runDispatchLoopUntil (34);
        }
        juce::File out (juce::String::fromUTF8 (argv[1]));
        out.deleteFile();
        juce::FileOutputStream stream (out);
        juce::PNGImageFormat().writeImageToStream (
            editor->createComponentSnapshot (editor->getLocalBounds()), stream);
    }

    std::cout << (failures == 0 ? "TODOS OS TESTES PASSARAM" : "HA FALHAS") << std::endl;
    return failures == 0 ? 0 : 1;
}
