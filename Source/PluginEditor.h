#pragma once
#include "PluginProcessor.h"

class KaomboLookAndFeel : public juce::LookAndFeel_V4
{
public:
    KaomboLookAndFeel();
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos,
                           float startAngle, float endAngle, juce::Slider&) override;
};

/** Espectro 20 Hz - 1,6 kHz, notas do tom, fundamental e as 4 zonas com semáforo. */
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
    bool inKey (int midi) const;

    KaomboProcessor& processor;
    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { (size_t) fftSize,
        juce::dsp::WindowingFunction<float>::hann, false };

    std::array<float, fftSize> history {};
    std::array<float, fftSize * 2> fftData {};
    std::array<float, fftSize / 2> smoothed {};
    std::array<float, 4096> incoming {};

    float fundamental = 0.0f;
    kaombo::Levels shown {};
    int hold = 0;
    bool active = false;
};

class KaomboEditor : public juce::AudioProcessorEditor,
                     private juce::Timer
{
public:
    explicit KaomboEditor (KaomboProcessor&);
    ~KaomboEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int baseWidth = 900, baseHeight = 660;

private:
    using APVTS = juce::AudioProcessorValueTreeState;

    void timerCallback() override;
    void chooseReference();

    struct Knob
    {
        juce::Slider slider;
        juce::Label label;
        std::unique_ptr<APVTS::SliderAttachment> attachment;
    };

    KaomboProcessor& processor;
    KaomboLookAndFeel lookAndFeel;
    juce::Component content;       // desenhado a 900x660 e escalado
    KaomboDisplay display;
    std::array<Knob, 12> knobs;    // 0-3: macros; 4-11: pequenos
    juce::ComboBox key, profile, saturation;
    juce::TextButton autoMatch { "AUTO-MATCH" }, matchRef { "MATCH REF" };
    juce::ToggleButton keyTrack { "Key-Track" }, sidechain { "Sidechain Kick" };
    juce::Label subHint, mudHint, status, kickStatus;
    std::unique_ptr<APVTS::ComboBoxAttachment> keyAttachment, satAttachment;
    std::unique_ptr<APVTS::ButtonAttachment> keyTrackAttachment, sidechainAttachment;
    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KaomboEditor)
};
