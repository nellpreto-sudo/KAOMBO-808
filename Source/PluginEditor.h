#pragma once
#include "PluginProcessor.h"

class KaomboLookAndFeel : public juce::LookAndFeel_V4
{
public:
    KaomboLookAndFeel();
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos,
                           float startAngle, float endAngle, juce::Slider&) override;
};

/** Espectro com as 5 zonas, fundamental e o semáforo. */
class KaomboDisplay : public juce::Component
{
public:
    explicit KaomboDisplay (KaomboProcessor&);
    void paint (juce::Graphics&) override;
    void update();   // chamado pelo timer do editor

private:
    static constexpr int fftOrder = 13, fftSize = 1 << fftOrder;

    void paintSpectrum (juce::Graphics&, juce::Rectangle<float>);
    void paintLights (juce::Graphics&, juce::Rectangle<float>);
    float xForHz (float hz, juce::Rectangle<float>) const;

    KaomboProcessor& processor;
    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { (size_t) fftSize,
        juce::dsp::WindowingFunction<float>::hann, false };

    std::array<float, fftSize> history {};
    std::array<float, fftSize * 2> fftData {};
    std::array<float, fftSize / 2> smoothed {};
    std::array<float, 4096> incoming {};

    kaombo::PitchTracker pitch;
    double pitchRate = 0.0;
    float fundamental = 0.0f;
    kaombo::Levels shown { -120.0f, -120.0f, -120.0f };
    std::array<int, kaombo::numBands> hold {};
    int pitchHold = 0;
};

class KaomboEditor : public juce::AudioProcessorEditor,
                     private juce::Timer
{
public:
    explicit KaomboEditor (KaomboProcessor&);
    ~KaomboEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int baseWidth = 860, baseHeight = 600;

private:
    void timerCallback() override;
    void chooseReference();

    struct Knob
    {
        juce::Slider slider;
        juce::Label label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };

    KaomboProcessor& processor;
    KaomboLookAndFeel lookAndFeel;
    juce::Component content;       // desenhado a 860x600 e escalado
    KaomboDisplay display;
    std::array<Knob, 12> knobs;
    juce::ComboBox preset;
    juce::TextButton match { "MATCH REFERENCIA" };
    juce::Label targetLabel;
    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KaomboEditor)
};
