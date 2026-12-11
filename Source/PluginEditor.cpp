#include "PluginEditor.h"

namespace
{
    const juce::Colour background (0xff0b0f0d), panel (0xff131a16), line (0xff24302a),
                       green (0xff2ee57a), white (0xfff2f5f3), dim (0xff7d8c84),
                       yellow (0xfff5c542), red (0xffff5252);

    constexpr float minHz = 20.0f, maxHz = 8000.0f;

    juce::Font font (float height, bool bold = false)
    {
        return juce::Font (juce::FontOptions (height, bold ? juce::Font::bold : juce::Font::plain));
    }
}

//==============================================================================
KaomboLookAndFeel::KaomboLookAndFeel()
{
    setColour (juce::Slider::textBoxTextColourId, white);
    setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour (juce::Label::textColourId, dim);
    setColour (juce::ComboBox::backgroundColourId, panel);
    setColour (juce::ComboBox::outlineColourId, line);
    setColour (juce::ComboBox::textColourId, white);
    setColour (juce::ComboBox::arrowColourId, green);
    setColour (juce::PopupMenu::backgroundColourId, panel);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, green.withAlpha (0.25f));
    setColour (juce::TextButton::buttonColourId, panel);
    setColour (juce::TextButton::textColourOffId, green);
}

void KaomboLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                                          float startAngle, float endAngle, juce::Slider&)
{
    const auto area = juce::Rectangle<int> (x, y, w, h).toFloat().reduced (4.0f);
    const float radius = juce::jmin (area.getWidth(), area.getHeight()) * 0.5f;
    const auto c = area.getCentre();
    const float angle = startAngle + pos * (endAngle - startAngle);
    const juce::PathStrokeType stroke (3.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

    juce::Path track, value;
    track.addCentredArc (c.x, c.y, radius, radius, 0.0f, startAngle, endAngle, true);
    value.addCentredArc (c.x, c.y, radius, radius, 0.0f, startAngle, angle, true);

    g.setColour (line);
    g.strokePath (track, stroke);
    g.setColour (green);
    g.strokePath (value, stroke);

    g.setColour (panel);
    g.fillEllipse (c.x - radius + 6, c.y - radius + 6, (radius - 6) * 2, (radius - 6) * 2);
    g.setColour (white);
    g.drawLine ({ c.getPointOnCircumference (radius - 15, angle),
                  c.getPointOnCircumference (radius - 7, angle) }, 2.5f);
}

//==============================================================================
KaomboDisplay::KaomboDisplay (KaomboProcessor& p) : processor (p)
{
    smoothed.fill (-100.0f);
    setOpaque (true);
}

void KaomboDisplay::update()
{
    const double sr = processor.getSampleRate() > 0 ? processor.getSampleRate() : 44100.0;
    if (! juce::exactlyEqual (sr, pitchRate))
    {
        pitchRate = sr;
        pitch.prepare (sr);
    }

    int total = 0;
    for (int pass = 0; pass < 8; ++pass)
    {
        const int n = processor.readScope (incoming.data(), (int) incoming.size());
        if (n == 0)
            break;
        pitch.push (incoming.data(), n);
        std::copy (history.begin() + n, history.end(), history.begin());
        std::copy_n (incoming.begin(), n, history.end() - n);
        total += n;
    }

    if (total == 0)                 // transporte parado: deixa cair o desenho
        history.fill (0.0f);

    fftData.fill (0.0f);
    std::copy (history.begin(), history.end(), fftData.begin());
    window.multiplyWithWindowingTable (fftData.data(), fftSize);
    fft.performFrequencyOnlyForwardTransform (fftData.data(), true);

    for (size_t i = 0; i < smoothed.size(); ++i)
    {
        const float db = juce::Decibels::gainToDecibels (fftData[i] * 4.0f / fftSize, -100.0f);
        smoothed[i] = db > smoothed[i] ? db : smoothed[i] + 0.25f * (db - smoothed[i]);
    }

    const float hz = total > 0 ? pitch.detect() : 0.0f;
    if (hz > 0.0f)           { fundamental = hz; pitchHold = 20; }
    else if (pitchHold > 0)  { --pitchHold; }
    else                     { fundamental = 0.0f; }

    // Mantém a última leitura por ~0,6 s para se conseguir ler entre notas.
    for (int b = 0; b < kaombo::numBands; ++b)
    {
        const auto i = (size_t) b;
        const float db = total > 0 ? processor.getBandDb (b) : -120.0f;
        if (db > kaombo::silenceDb)  { shown[i] = db; hold[i] = 18; }
        else if (hold[i] > 0)        { --hold[i]; }
        else                         { shown[i] = -120.0f; }
    }

    repaint();
}

float KaomboDisplay::xForHz (float hz, juce::Rectangle<float> r) const
{
    return r.getX() + r.getWidth() * std::log (hz / minHz) / std::log (maxHz / minHz);
}

void KaomboDisplay::paint (juce::Graphics& g)
{
    g.fillAll (background);
    auto r = getLocalBounds().toFloat();
    paintLights (g, r.removeFromBottom (118.0f));
    r.removeFromBottom (10.0f);
    paintSpectrum (g, r);
}

void KaomboDisplay::paintSpectrum (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setColour (panel);
    g.fillRoundedRectangle (r, 8.0f);

    struct Zone { float lo, hi; const char* name; };
    const Zone zones[] = { { 30, 60, "SUB" }, { 60, 120, "PUNCH" }, { 150, 350, "LAMA" },
                           { 700, 1500, "PRESENCA" }, { 2000, 5000, "ATAQUE" } };
    int index = 0;
    for (const auto& z : zones)
    {
        const float x1 = xForHz (z.lo, r), x2 = xForHz (z.hi, r);
        g.setColour ((index == 2 ? red : green).withAlpha (index % 2 == 0 ? 0.09f : 0.05f));
        g.fillRect (x1, r.getY(), x2 - x1, r.getHeight());
        g.setColour (dim);
        g.setFont (font (11.0f, true));
        g.drawText (z.name, juce::Rectangle<float> (x1, r.getY() + 6, x2 - x1, 14), juce::Justification::centred);
        ++index;
    }

    g.setFont (font (10.0f));
    for (float hz : { 30.0f, 60.0f, 120.0f, 350.0f, 700.0f, 1500.0f, 5000.0f })
    {
        const float x = xForHz (hz, r);
        g.setColour (line);
        g.drawVerticalLine ((int) x, r.getY() + 24, r.getBottom() - 16);
        g.setColour (dim);
        g.drawText (hz >= 1000 ? juce::String (hz / 1000.0f, 1) + "k" : juce::String ((int) hz),
                    juce::Rectangle<float> (x - 20, r.getBottom() - 15, 40, 12), juce::Justification::centred);
    }

    juce::Path path;
    const double sr = pitchRate > 0 ? pitchRate : 44100.0;
    bool started = false;
    for (float x = r.getX(); x <= r.getRight(); x += 2.0f)
    {
        const float hz = minHz * std::pow (maxHz / minHz, (x - r.getX()) / r.getWidth());
        const float bin = juce::jlimit (1.0f, (float) smoothed.size() - 2.0f, hz * fftSize / (float) sr);
        const int i = (int) bin;
        const float db = juce::jmap (bin - (float) i, smoothed[(size_t) i], smoothed[(size_t) i + 1]);
        const float y = juce::jmap (juce::jlimit (-72.0f, 0.0f, db), -72.0f, 0.0f,
                                    r.getBottom() - 18, r.getY() + 26);
        if (! started) { path.startNewSubPath (x, y); started = true; }
        else           { path.lineTo (x, y); }
    }
    g.setColour (green);
    g.strokePath (path, juce::PathStrokeType (1.8f));

    if (fundamental > 0.0f)
    {
        const float x = xForHz (juce::jlimit (minHz, maxHz, fundamental), r);
        g.setColour (white.withAlpha (0.8f));
        g.drawVerticalLine ((int) x, r.getY() + 24, r.getBottom() - 16);
    }

    auto box = juce::Rectangle<float> (r.getRight() - 150, r.getY() + 28, 138, 46);
    g.setColour (background.withAlpha (0.85f));
    g.fillRoundedRectangle (box, 6.0f);
    g.setColour (white);
    g.setFont (font (22.0f, true));
    g.drawText (kaombo::noteName (fundamental), box.removeFromTop (28), juce::Justification::centred);
    g.setColour (dim);
    g.setFont (font (11.0f));
    g.drawText (fundamental > 0 ? juce::String (fundamental, 1) + " Hz" : "sem nota",
                box, juce::Justification::centred);
}

void KaomboDisplay::paintLights (juce::Graphics& g, juce::Rectangle<float> r)
{
    const char* names[] = { "SUB  30-60 Hz", "PUNCH  60-120 Hz", "TONE  120-800 Hz" };
    const char* low[] = { "Sub fraco", "808 magro", "Some no telemovel" };
    const char* high[] = { "Engole o kick", "Boomy / embolado", "Distorcido demais" };

    const auto targets = processor.getTargets();
    const float offset = processor.apvts.getRawParameterValue ("offset")->load();
    const float width = (r.getWidth() - 20.0f) / 3.0f;

    for (int b = 0; b < kaombo::numBands; ++b)
    {
        const auto i = (size_t) b;
        auto card = juce::Rectangle<float> (r.getX() + (float) b * (width + 10.0f), r.getY(), width, r.getHeight());
        g.setColour (panel);
        g.fillRoundedRectangle (card, 8.0f);
        card.reduce (12.0f, 8.0f);

        const float db = shown[i];
        const float lo = targets[i].lo + offset, hi = targets[i].hi + offset;
        const bool silent = db <= kaombo::silenceDb;
        const auto colour = silent ? line : db < lo ? yellow : db > hi ? red : green;
        const juce::String verdict = silent ? "A espera de sinal" : db < lo ? low[b] : db > hi ? high[b] : "No ponto";

        g.setColour (dim);
        g.setFont (font (11.0f, true));
        g.drawText (names[b], card.removeFromTop (14), juce::Justification::centredLeft);

        auto row = card.removeFromTop (44);
        auto lamp = row.removeFromLeft (44).reduced (7.0f);
        g.setColour (colour.withAlpha (0.25f));
        g.fillEllipse (lamp.expanded (5.0f));
        g.setColour (colour);
        g.fillEllipse (lamp);

        row.removeFromLeft (10.0f);
        g.setColour (white);
        g.setFont (font (22.0f, true));
        g.drawText (silent ? "-- dB" : juce::String (db, 1) + " dB", row.removeFromTop (26),
                    juce::Justification::centredLeft);
        g.setColour (silent ? dim : colour);
        g.setFont (font (12.0f));
        g.drawText (verdict, row, juce::Justification::centredLeft);

        // Barra: -42..0 dB com a zona verde marcada
        auto bar = card.removeFromTop (18).reduced (0.0f, 5.0f);
        auto toX = [&bar] (float v) { return bar.getX() + bar.getWidth() * juce::jlimit (0.0f, 1.0f, (v + 42.0f) / 42.0f); };
        g.setColour (background);
        g.fillRect (bar);
        g.setColour (green.withAlpha (0.35f));
        g.fillRect (toX (lo), bar.getY(), toX (hi) - toX (lo), bar.getHeight());
        if (! silent)
        {
            g.setColour (white);
            g.fillRect (toX (db) - 1.5f, bar.getY() - 3, 3.0f, bar.getHeight() + 6);
        }

        g.setColour (dim);
        g.setFont (font (10.0f));
        g.drawText ("alvo " + juce::String (lo, 1) + " a " + juce::String (hi, 1) + " dB RMS",
                    card, juce::Justification::centredLeft);
    }
}

//==============================================================================
KaomboEditor::KaomboEditor (KaomboProcessor& p)
    : AudioProcessorEditor (p), processor (p), display (p)
{
    setLookAndFeel (&lookAndFeel);
    addAndMakeVisible (content);
    content.setBounds (0, 0, baseWidth, baseHeight);
    content.addAndMakeVisible (display);
    display.setBounds (16, 60, baseWidth - 32, 290);

    const char* ids[] = { "input", "hpf", "sub", "level", "punch", "mud",
                          "drive", "harm", "tone", "clip", "output", "offset" };
    const char* titles[] = { "INPUT", "LOW CUT", "SUB", "NIVELAR", "PUNCH", "ANTI-LAMA",
                             "DRIVE", "HARMONICOS", "HIGH CUT", "CLIPPER", "OUTPUT", "AJUSTE ALVO" };

    for (size_t i = 0; i < knobs.size(); ++i)
    {
        auto& k = knobs[i];
        const int col = (int) i % 6, row = (int) i / 6;
        const int w = (baseWidth - 32) / 6, x = 16 + col * w, y = 362 + row * 116;

        k.label.setText (titles[i], juce::dontSendNotification);
        k.label.setJustificationType (juce::Justification::centred);
        k.label.setFont (font (11.0f, true));
        k.label.setBounds (x, y, w, 16);
        content.addAndMakeVisible (k.label);

        k.slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 80, 18);
        k.slider.setBounds (x, y + 16, w, 94);
        content.addAndMakeVisible (k.slider);
        k.slider.sendLookAndFeelChange();
        k.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
            processor.apvts, ids[i], k.slider);

        if (auto* param = processor.apvts.getParameter (ids[i]))
        {
            k.slider.setTextValueSuffix (" " + param->getLabel());
            k.slider.setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));
        }
    }

    preset.addItemList ({ "Trap Moderno", "Drill / Sub Pesado", "Boing / 808 Curto" }, 1);
    preset.setTextWhenNothingSelected ("Alvos: preset");
    preset.setBounds (430, 16, 190, 28);
    preset.onChange = [this]
    {
        const int i = preset.getSelectedItemIndex();
        if (i >= 0)
            processor.setTargets (kaombo::presetTargets (i), preset.getText());
    };
    content.addAndMakeVisible (preset);

    match.setBounds (632, 16, 212, 28);
    match.onClick = [this] { chooseReference(); };
    content.addAndMakeVisible (match);

    targetLabel.setBounds (200, 16, 222, 28);
    targetLabel.setJustificationType (juce::Justification::centredRight);
    targetLabel.setFont (font (12.0f));
    content.addAndMakeVisible (targetLabel);

    setResizable (true, true);
    setResizeLimits (645, 450, 1720, 1200);
    getConstrainer()->setFixedAspectRatio ((double) baseWidth / baseHeight);
    setSize (baseWidth, baseHeight);

    timerCallback();
    startTimerHz (30);
}

KaomboEditor::~KaomboEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void KaomboEditor::timerCallback()
{
    targetLabel.setText (processor.getTargetName(), juce::dontSendNotification);
    display.update();
}

void KaomboEditor::chooseReference()
{
    chooser = std::make_unique<juce::FileChooser> ("Escolhe a referencia", juce::File(), "*.wav;*.aif;*.aiff;*.flac");
    juce::Component::SafePointer<KaomboEditor> safe (this);

    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe] (const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (safe == nullptr || file == juce::File())
            return;

        if (safe->processor.matchReference (file))
            safe->preset.setSelectedId (0, juce::dontSendNotification);
        else
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "KAOMBO 808",
                "Nao consegui analisar este ficheiro. Usa um WAV ou AIFF com audio nos graves.");
    });
}

void KaomboEditor::paint (juce::Graphics& g)
{
    g.fillAll (background);
    g.addTransform (juce::AffineTransform::scale ((float) getWidth() / baseWidth));
    g.setColour (white);
    g.setFont (font (28.0f, true));
    g.drawText ("KAOMBO", 16, 12, 140, 36, juce::Justification::centredLeft);
    g.setColour (green);
    g.drawText ("808", 150, 12, 60, 36, juce::Justification::centredLeft);
}

void KaomboEditor::resized()
{
    content.setTransform (juce::AffineTransform::scale ((float) getWidth() / baseWidth));
}
