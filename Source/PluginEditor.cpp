#include "PluginEditor.h"

namespace
{
    const juce::Colour background (0xff121216), panel (0xff1b1b22), line (0xff2d2d37),
                       green (0xff2ee57a), white (0xfff2f5f3), dim (0xff8a8a98),
                       yellow (0xfff5c542), red (0xffff5252);

    constexpr float minHz = 20.0f, maxHz = 1600.0f;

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
    setColour (juce::ToggleButton::textColourId, white);
    setColour (juce::ToggleButton::tickColourId, green);
    setColour (juce::ToggleButton::tickDisabledColourId, dim);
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
    int total = 0;
    for (int pass = 0; pass < 8; ++pass)
    {
        const int n = processor.readScope (incoming.data(), (int) incoming.size());
        if (n == 0)
            break;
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

    // Mantém a última leitura por ~0,6 s para se conseguir ler entre notas.
    if (total > 0 && processor.getLowDb() > kaombo::silenceDb)
    {
        for (int z = 0; z < kaombo::numBands; ++z)
            shown[(size_t) z] = processor.getZoneDb (z);
        fundamental = processor.getFundamental();
        hold = 18;
        active = true;
    }
    else if (hold > 0)  { --hold; }
    else                { active = false; fundamental = 0.0f; }

    repaint();
}

float KaomboDisplay::xForHz (float hz, juce::Rectangle<float> r) const
{
    return r.getX() + r.getWidth() * std::log (hz / minHz) / std::log (maxHz / minHz);
}

bool KaomboDisplay::inKey (int midi) const
{
    const int key = juce::roundToInt (processor.apvts.getRawParameterValue ("key")->load());
    if (key <= 0)
        return false;
    const int root = (key - 1) % 12;
    const int step = ((midi - root) % 12 + 12) % 12;
    const int major[] = { 0, 2, 4, 5, 7, 9, 11 }, minor[] = { 0, 2, 3, 5, 7, 8, 10 };
    const auto* scale = key <= 12 ? major : minor;
    return std::find (scale, scale + 7, step) != scale + 7;
}

void KaomboDisplay::paint (juce::Graphics& g)
{
    g.fillAll (background);
    auto r = getLocalBounds().toFloat();
    paintLights (g, r.removeFromBottom (132.0f));
    r.removeFromBottom (10.0f);
    paintSpectrum (g, r);
}

void KaomboDisplay::paintSpectrum (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setColour (panel);
    g.fillRoundedRectangle (r, 8.0f);

    const float edges[][2] = { { 30, 60 }, { 60, 130 }, { 200, 400 }, { 700, 1500 } };
    const char* names[] = { "SUB", "PUNCH", "BOXINESS", "PRESENCE / GRIT" };
    for (int z = 0; z < 4; ++z)
    {
        const float x1 = xForHz (edges[z][0], r), x2 = xForHz (edges[z][1], r);
        g.setColour ((z == 2 ? red : green).withAlpha (z == 1 ? 0.05f : 0.09f));
        g.fillRect (x1, r.getY(), x2 - x1, r.getHeight());
        g.setColour (dim);
        g.setFont (font (11.0f, true));
        g.drawText (names[z], juce::Rectangle<float> (x1, r.getY() + 6, x2 - x1, 14), juce::Justification::centred);
    }

    g.setFont (font (10.0f));
    for (float hz : { 30.0f, 60.0f, 130.0f, 200.0f, 400.0f, 700.0f, 1500.0f })
    {
        const float x = xForHz (hz, r);
        g.setColour (line);
        g.drawVerticalLine ((int) x, r.getY() + 24, r.getBottom() - 28);
        g.setColour (dim);
        g.drawText (hz >= 1000 ? juce::String (hz / 1000.0f, 1) + "k" : juce::String ((int) hz),
                    juce::Rectangle<float> (x - 20, r.getBottom() - 15, 40, 12), juce::Justification::centred);
    }

    // Notas do tom escolhido (tónica mais forte), com nome na zona do 808.
    const int key = juce::roundToInt (processor.apvts.getRawParameterValue ("key")->load());
    float lastLabel = -100.0f;
    for (int midi = 16; midi <= 91; ++midi)
    {
        const float hz = 440.0f * std::pow (2.0f, (float) (midi - 69) / 12.0f);
        if (hz < minHz || hz > maxHz || ! inKey (midi))
            continue;
        const bool root = midi % 12 == (key - 1) % 12;
        const float x = xForHz (hz, r);
        g.setColour (root ? white : dim);
        g.fillRect (x - 0.75f, r.getBottom() - (root ? 28.0f : 24.0f), 1.5f, root ? 11.0f : 7.0f);
        // nome só se não colidir com o anterior nem com o da tónica seguinte
        const float semitone = xForHz (minHz * 1.05946f, r) - r.getX();
        const int toRoot = ((key - 1) % 12 - midi % 12 + 12) % 12;
        if (midi >= 24 && midi < 48 && (root || (x - lastLabel > 22.0f
                                                 && ! (toRoot > 0 && (float) toRoot * semitone < 22.0f))))
        {
            lastLabel = x;
            g.setFont (font (9.0f, root));
            g.drawText (kaombo::noteName (hz), juce::Rectangle<float> (x - 12, r.getBottom() - 39, 24, 10),
                        juce::Justification::centred);
        }
    }

    juce::Path path;
    const double sr = processor.getSampleRate() > 0 ? processor.getSampleRate() : 44100.0;
    bool started = false;
    for (float x = r.getX(); x <= r.getRight(); x += 2.0f)
    {
        const float hz = minHz * std::pow (maxHz / minHz, (x - r.getX()) / r.getWidth());
        const float bin = juce::jlimit (1.0f, (float) smoothed.size() - 2.0f, hz * fftSize / (float) sr);
        const int i = (int) bin;
        const float db = juce::jmap (bin - (float) i, smoothed[(size_t) i], smoothed[(size_t) i + 1]);
        const float y = juce::jmap (juce::jlimit (-72.0f, 0.0f, db), -72.0f, 0.0f,
                                    r.getBottom() - 40, r.getY() + 26);
        if (! started) { path.startNewSubPath (x, y); started = true; }
        else           { path.lineTo (x, y); }
    }
    g.setColour (green);
    g.strokePath (path, juce::PathStrokeType (1.8f));

    if (fundamental > 0.0f)
    {
        const float x = xForHz (juce::jlimit (minHz, maxHz, fundamental), r);
        g.setColour (white.withAlpha (0.8f));
        g.drawVerticalLine ((int) x, r.getY() + 24, r.getBottom() - 40);
    }

    const int midi = fundamental > 0 ? juce::roundToInt (69.0 + 12.0 * std::log2 (fundamental / 440.0)) : 0;
    auto box = juce::Rectangle<float> (r.getRight() - 160, r.getY() + 28, 148, 58);
    g.setColour (background.withAlpha (0.9f));
    g.fillRoundedRectangle (box, 6.0f);
    g.setColour (white);
    g.setFont (font (22.0f, true));
    g.drawText (kaombo::noteName (fundamental), box.removeFromTop (28), juce::Justification::centred);
    g.setColour (dim);
    g.setFont (font (11.0f));
    g.drawText (fundamental > 0 ? juce::String (fundamental, 1) + " Hz" : "sem nota",
                box.removeFromTop (14), juce::Justification::centred);
    if (key > 0 && fundamental > 0)
    {
        const bool ok = inKey (midi);
        g.setColour (ok ? green : red);
        g.drawText (ok ? "no tom" : "FORA DO TOM", box, juce::Justification::centred);
    }
}

void KaomboDisplay::paintLights (juce::Graphics& g, juce::Rectangle<float> r)
{
    const char* names[] = { "SUB  30-60 Hz", "PUNCH  60-130 Hz", "BOXINESS  200-400 Hz", "PRESENCE  0.7-1.5 kHz" };
    const char* good[] = { "No ponto", "No ponto", "LIMPO", "No ponto" };
    const char* low[] = { "Sub fraco", "808 magro", "LIMPO", "Some no telemovel" };
    const char* high[] = { "Sub a mais", "Boomy", "Embrulhado", "Grit a mais" };

    const auto targets = processor.getTargets();
    const float width = (r.getWidth() - 30.0f) / 4.0f;

    for (int z = 0; z < kaombo::numBands; ++z)
    {
        const auto i = (size_t) z;
        auto card = juce::Rectangle<float> (r.getX() + (float) z * (width + 10.0f), r.getY(), width, r.getHeight());
        g.setColour (panel);
        g.fillRoundedRectangle (card, 8.0f);

        const float v = shown[i], lo = targets[i].lo, hi = targets[i].hi;
        const auto colour = ! active ? line : v > hi ? red : v < lo ? yellow : green;
        juce::String verdict = ! active ? "A espera de sinal" : v > hi ? high[z] : v < lo ? low[z] : good[z];
        if (active && z == 0 && v < lo && fundamental > 60.0f)
            verdict = "Nota acima de 60 Hz";

        g.setColour (colour);
        g.fillRoundedRectangle (card.withHeight (5.0f), 2.5f);
        card.reduce (12.0f, 10.0f);

        g.setColour (dim);
        g.setFont (font (11.0f, true));
        g.drawText (names[z], card.removeFromTop (16), juce::Justification::centredLeft);

        auto row = card.removeFromTop (46);
        auto lamp = row.removeFromLeft (40).reduced (7.0f, 10.0f);
        g.setColour (colour.withAlpha (0.25f));
        g.fillEllipse (lamp.expanded (5.0f));
        g.setColour (colour);
        g.fillEllipse (lamp);

        row.removeFromLeft (10.0f);
        g.setColour (white);
        g.setFont (font (21.0f, true));
        g.drawText (active ? juce::String (juce::jmax (-60.0f, v), 1) + " dB" : "-- dB",
                    row.removeFromTop (28), juce::Justification::centredLeft);
        g.setColour (active ? colour : dim);
        g.setFont (font (12.0f));
        g.drawText (verdict, row, juce::Justification::centredLeft);

        auto bar = card.removeFromTop (20).reduced (0.0f, 6.0f);
        auto toX = [&bar] (float d) { return bar.getX() + bar.getWidth() * juce::jlimit (0.0f, 1.0f, (d + 40.0f) / 40.0f); };
        g.setColour (background);
        g.fillRect (bar);
        g.setColour (green.withAlpha (0.35f));
        g.fillRect (toX (lo), bar.getY(), toX (hi) - toX (lo), bar.getHeight());
        if (active)
        {
            g.setColour (white);
            g.fillRect (toX (v) - 1.5f, bar.getY() - 3, 3.0f, bar.getHeight() + 6);
        }

        g.setColour (dim);
        g.setFont (font (10.0f));
        const juce::String range = lo <= -59.0f ? "abaixo de " + juce::String (hi, 0)
                                                : juce::String (lo, 0) + " a " + juce::String (hi, 0);
        g.drawText ("alvo " + range + (z < 2 ? " dB do pico" : " dB da nota"),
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
    display.setBounds (16, 60, baseWidth - 32, 310);

    // { id, título, x, y, largura, altura }
    struct Spec { const char* id; const char* title; int x, y, w, h; };
    const Spec specs[] = {
        { "sub", "SUB", 16, 382, 217, 118 },      { "punch", "PUNCH", 233, 382, 217, 118 },
        { "mud", "MUD CUT", 450, 382, 217, 118 }, { "harm", "HARMONICS", 667, 382, 217, 118 },
        { "input", "INPUT", 16, 548, 108, 92 },   { "hpf", "HPF", 124, 548, 108, 92 },
        { "level", "NIVELAR", 232, 548, 108, 92 },{ "drive", "DRIVE", 340, 548, 108, 92 },
        { "tone", "LOW-PASS", 448, 548, 108, 92 },{ "clip", "CLIPPER", 556, 548, 108, 92 },
        { "duck", "DUCK KICK", 664, 548, 108, 92 },{ "output", "OUTPUT TRIM", 772, 548, 108, 92 } };

    for (size_t i = 0; i < knobs.size(); ++i)
    {
        auto& k = knobs[i];
        const auto& s = specs[i];

        k.label.setText (s.title, juce::dontSendNotification);
        k.label.setJustificationType (juce::Justification::centred);
        k.label.setFont (font (i < 4 ? 13.0f : 11.0f, true));
        k.label.setBounds (s.x, s.y, s.w, 16);
        content.addAndMakeVisible (k.label);

        k.slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 80, 18);
        k.slider.setBounds (s.x, s.y + 16, s.w, s.h - 16);
        content.addAndMakeVisible (k.slider);
        k.slider.sendLookAndFeelChange();
        k.attachment = std::make_unique<APVTS::SliderAttachment> (processor.apvts, s.id, k.slider);

        if (auto* param = processor.apvts.getParameter (s.id))
        {
            k.slider.setTextValueSuffix (" " + param->getLabel());
            k.slider.setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));
        }
    }

    auto addHint = [this] (juce::Label& label, const char* text, int x)
    {
        label.setText (text, juce::dontSendNotification);
        label.setJustificationType (juce::Justification::centred);
        label.setFont (font (11.0f));
        label.setBounds (x, 506, 217, 24);
        content.addAndMakeVisible (label);
    };
    addHint (subHint, "Segue a fundamental", 16);
    addHint (mudHint, "Corte dinamico", 450);

    keyTrack.setBounds (292, 506, 100, 24);
    content.addAndMakeVisible (keyTrack);
    keyTrackAttachment = std::make_unique<APVTS::ButtonAttachment> (processor.apvts, "keytrack", keyTrack);

    saturation.addItemList ({ "Tube", "Tape", "Fuzz" }, 1);
    saturation.setBounds (721, 506, 108, 24);
    content.addAndMakeVisible (saturation);
    satAttachment = std::make_unique<APVTS::ComboBoxAttachment> (processor.apvts, "sat", saturation);

    sidechain.setBounds (660, 534, 130, 18);
    content.addAndMakeVisible (sidechain);
    sidechainAttachment = std::make_unique<APVTS::ButtonAttachment> (processor.apvts, "duckon", sidechain);

    kickStatus.setBounds (772, 534, 112, 18);
    kickStatus.setFont (font (10.0f));
    content.addAndMakeVisible (kickStatus);

    if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (processor.apvts.getParameter ("key")))
        key.addItemList (choice->choices, 1);
    key.setBounds (236, 16, 120, 28);
    content.addAndMakeVisible (key);
    keyAttachment = std::make_unique<APVTS::ComboBoxAttachment> (processor.apvts, "key", key);

    for (int i = 0; i < 4; ++i)
        profile.addItem (kaombo::profileNames[i], i + 1);
    profile.setBounds (366, 16, 190, 28);
    profile.onChange = [this]
    {
        const int i = profile.getSelectedItemIndex();
        if (i >= 0)
            processor.setTargets (kaombo::presetTargets (i), profile.getText());
    };
    content.addAndMakeVisible (profile);

    autoMatch.setBounds (566, 16, 120, 28);
    autoMatch.onClick = [this]
    {
        if (processor.isListening()) processor.cancelAutoMatch();
        else                         processor.startAutoMatch();
    };
    content.addAndMakeVisible (autoMatch);

    matchRef.setBounds (696, 16, 100, 28);
    matchRef.onClick = [this] { chooseReference(); };
    content.addAndMakeVisible (matchRef);

    status.setBounds (800, 14, 96, 32);
    status.setFont (font (10.0f));
    status.setMinimumHorizontalScale (0.8f);
    content.addAndMakeVisible (status);

    setResizable (true, true);
    setResizeLimits (675, 495, 1800, 1320);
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
    status.setText (processor.pollAutoMatch(), juce::dontSendNotification);
    autoMatch.setButtonText (processor.isListening() ? "CANCELAR" : "AUTO-MATCH");

    // O nome do alvo pode vir do projeto ou de um ficheiro de referência.
    const auto name = processor.getTargetName();
    if (profile.getText() != name)
        profile.setText (name, juce::dontSendNotification);

    const bool kick = processor.hasKickSignal();
    kickStatus.setText (kick ? "kick a entrar" : "sem sinal do kick", juce::dontSendNotification);
    kickStatus.setColour (juce::Label::textColourId, kick ? green : dim);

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
        if (safe != nullptr && file != juce::File() && ! safe->processor.matchReference (file))
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "KAOMBO 808",
                "Nao consegui analisar este ficheiro. Usa um WAV ou AIFF com audio nos graves.");
    });
}

void KaomboEditor::paint (juce::Graphics& g)
{
    g.fillAll (background);
    g.addTransform (juce::AffineTransform::scale ((float) getWidth() / baseWidth));
    g.setColour (white);
    g.setFont (font (24.0f, true));
    g.drawText ("KAOMBO", 16, 10, 110, 26, juce::Justification::centredLeft);
    g.setColour (green);
    g.drawText ("808", 132, 10, 50, 26, juce::Justification::centredLeft);
    g.setColour (dim);
    g.setFont (font (10.0f, true));
    g.drawText ("TONAL LOCK", 17, 36, 120, 14, juce::Justification::centredLeft);
}

void KaomboEditor::resized()
{
    content.setTransform (juce::AffineTransform::scale ((float) getWidth() / baseWidth));
}
