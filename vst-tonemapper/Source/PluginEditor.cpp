#include "PluginEditor.h"

namespace {
const juce::Colour kBg        (0xff11141a);
const juce::Colour kPanel     (0xff1a1f29);
const juce::Colour kPanelEdge (0xff2c3445);
const juce::Colour kAmber     (0xfff2b441);
const juce::Colour kTeal      (0xff4ce0b3);
const juce::Colour kText      (0xffe8edf5);
const juce::Colour kMuted     (0xff8c96a8);
}

ToneMapperLookAndFeel::ToneMapperLookAndFeel()
{
    setColour (juce::ResizableWindow::backgroundColourId, kBg);
    setColour (juce::ComboBox::backgroundColourId, kPanel);
    setColour (juce::ComboBox::outlineColourId, kPanelEdge);
    setColour (juce::ComboBox::textColourId, kText);
    setColour (juce::TextButton::buttonColourId, kPanel);
    setColour (juce::TextButton::buttonOnColourId, kAmber.withAlpha (0.28f));
    setColour (juce::TextButton::textColourOffId, kText);
    setColour (juce::TextButton::textColourOnId, kAmber);
    setColour (juce::ToggleButton::textColourId, kText);
    setColour (juce::ToggleButton::tickColourId, kTeal);
}

void ToneMapperLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                                              float sliderPos, float startAngle, float endAngle,
                                              juce::Slider& slider)
{
    const bool enabled = slider.isEnabled();
    const auto bounds = juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height).reduced (6.0f);
    const float radius = std::min (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto centre = bounds.getCentre();
    const float angle = startAngle + sliderPos * (endAngle - startAngle);
    const bool isAttack = slider.getName() == "Attack";
    const auto accent = isAttack ? kTeal : kAmber;

    juce::Path bgArc;
    bgArc.addCentredArc (centre.x, centre.y, radius - 3.0f, radius - 3.0f, 0.0f, startAngle, endAngle, true);
    g.setColour (kPanelEdge.withAlpha (enabled ? 1.0f : 0.35f));
    g.strokePath (bgArc, juce::PathStrokeType (4.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    juce::Path valArc;
    valArc.addCentredArc (centre.x, centre.y, radius - 3.0f, radius - 3.0f, 0.0f, startAngle, angle, true);
    g.setColour (accent.withAlpha (enabled ? 0.95f : 0.22f));
    g.strokePath (valArc, juce::PathStrokeType (4.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const float innerR = radius * 0.72f;
    g.setColour (juce::Colour (0xff202633).withAlpha (enabled ? 1.0f : 0.45f));
    g.fillEllipse (centre.x - innerR, centre.y - innerR, innerR * 2.0f, innerR * 2.0f);
    g.setColour (kPanelEdge.brighter (0.15f).withAlpha (enabled ? 0.9f : 0.3f));
    g.drawEllipse (centre.x - innerR, centre.y - innerR, innerR * 2.0f, innerR * 2.0f, 1.2f);

    juce::Path pointer;
    pointer.addRoundedRectangle (-2.0f, -innerR + 4.0f, 4.0f, innerR * 0.48f, 1.5f);
    g.setColour (enabled ? accent : kMuted.withAlpha (0.35f));
    g.fillPath (pointer, juce::AffineTransform::rotation (angle).translated (centre.x, centre.y));
}

ToneMapperAudioProcessorEditor::ToneMapperAudioProcessorEditor (ToneMapperAudioProcessor& p)
    : AudioProcessorEditor (&p), processor (p)
{
    setLookAndFeel (&lnf);
    setSize (760, 326);

    addAndMakeVisible (bankCombo);
    bankCombo.setTextWhenNothingSelected ("Select Tone Map Bank...");
    bankCombo.onChange = [this] {
        int idx = bankCombo.getSelectedItemIndex();
        if (idx >= 0 && idx < discoveredBanks.size())
            processor.loadBankFile (discoveredBanks[idx]);
    };
    populateBankMenu();

    addAndMakeVisible (loadVstBtn);
    loadVstBtn.onClick = [this] { openVST3Chooser(); };

    addAndMakeVisible (openUiBtn);
    openUiBtn.onClick = [this] { toggleHostedSynthUI(); };

    addAndMakeVisible (loadBankBtn);
    loadBankBtn.onClick = [this] { openBankChooser(); };

    addAndMakeVisible (analyzeBtn);
    analyzeBtn.onClick = [this] { openAnalyzeFolderChooser(); };

    static const std::array<const char*, 6> kModeNames {
        "UMAP 4D", "Musical 4D", "Hybrid 2+2", "Att / Sus", "2D UMAP", "2D Env/Brt"
    };
    for (size_t i = 0; i < 6; ++i)
    {
        auto& btn = modeButtons[i];
        btn.setButtonText (kModeNames[i]);
        btn.setClickingTogglesState (false);
        btn.onClick = [this, i] {
            if (auto* param = processor.apvts.getParameter ("mode"))
                param->setValueNotifyingHost (param->convertTo0to1 ((float) i));
            updateModeButtons();
        };
        addAndMakeVisible (btn);
    }

    addAndMakeVisible (interpBtn);
    addAndMakeVisible (snapDiscBtn);
    addAndMakeVisible (midiOutBtn);
    interpAttachment   = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "interp", interpBtn);
    snapDiscAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "snap_disc", snapDiscBtn);
    midiOutAttachment  = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "midi_out", midiOutBtn);

    static const std::array<const char*, 4> kDialIds { "d1", "d2", "d3", "d4" };
    for (size_t i = 0; i < 4; ++i)
    {
        auto& s = dials[i];
        s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        s.setName ("D" + juce::String ((int) i + 1));
        addAndMakeVisible (s);
        dialAttachments[i] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
            processor.apvts, kDialIds[i], s);

        auto& lbl = dialLabels[i];
        lbl.setJustificationType (juce::Justification::centred);
        lbl.setFont (juce::FontOptions (12.5f, juce::Font::bold));
        lbl.setColour (juce::Label::textColourId, kText);
        addAndMakeVisible (lbl);
    }

    attackDial.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    attackDial.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    attackDial.setName ("Attack");
    addAndMakeVisible (attackDial);
    attackAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        processor.apvts, "attack", attackDial);

    attackLabel.setJustificationType (juce::Justification::centred);
    attackLabel.setFont (juce::FontOptions (12.0f, juce::Font::bold));
    attackLabel.setColour (juce::Label::textColourId, kTeal);
    addAndMakeVisible (attackLabel);

    addAndMakeVisible (padAssistBtn);
    padAssistAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        processor.apvts, "pad_assist", padAssistBtn);

    updateModeButtons();
    startTimerHz (30);
}

ToneMapperAudioProcessorEditor::~ToneMapperAudioProcessorEditor()
{
    stopTimer();
    hostedWindow.reset();
    setLookAndFeel (nullptr);
}

void ToneMapperAudioProcessorEditor::populateBankMenu()
{
    bankCombo.clear (juce::dontSendNotification);
    discoveredBanks = processor.scanAvailableBanks();
    int selected = -1;
    auto currentName = processor.getBank().bankFileName;
    for (int i = 0; i < discoveredBanks.size(); ++i)
    {
        auto disp = discoveredBanks[i].getFileNameWithoutExtension().replace ("_tonemap", "");
        bankCombo.addItem (disp, i + 1);
        if (discoveredBanks[i].getFileName() == currentName)
            selected = i + 1;
    }
    if (selected > 0)
        bankCombo.setSelectedId (selected, juce::dontSendNotification);
}

void ToneMapperAudioProcessorEditor::openVST3Chooser()
{
    juce::File startDir ("C:/Vst");
    if (! startDir.isDirectory())
        startDir = juce::File ("C:/Program Files/Common Files/VST3");
    fileChooser = std::make_unique<juce::FileChooser> (
        "Select a VST3 Synth to host inside Tone Mapper", startDir, "*.vst3");
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                              | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectDirectories,
        [this] (const juce::FileChooser& fc) {
            auto f = fc.getResult();
            if (f.exists())
            {
                hostedWindow.reset();
                juce::String err;
                if (! processor.loadChildVST3 (f, err))
                    juce::AlertWindow::showMessageBoxAsync (juce::AlertWindow::WarningIcon, "VST3 Load Failed", err);
                populateBankMenu();
                repaint();
            }
        });
}

void ToneMapperAudioProcessorEditor::openBankChooser()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        "Load Tone Map Bank (.json)", processor.getDefaultBanksDirectory(), "*.json");
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this] (const juce::FileChooser& fc) {
            auto f = fc.getResult();
            if (f.existsAsFile())
            {
                processor.loadBankFile (f);
                populateBankMenu();
                repaint();
            }
        });
}

void ToneMapperAudioProcessorEditor::openAnalyzeFolderChooser()
{
    if (! processor.hasHostedSynth())
    {
        juce::AlertWindow::showMessageBoxAsync (
            juce::AlertWindow::InfoIcon,
            "Load a VST3 First",
            "Click 'Load VST3...' first to choose the synth whose presets you want to analyze.");
        return;
    }
    fileChooser = std::make_unique<juce::FileChooser> (
        "Select Preset Folder (.vital / .fxp / .syx / .patch / .vstpreset) to Tone-Map",
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory));
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [this] (const juce::FileChooser& fc) {
            auto dir = fc.getResult();
            if (dir.isDirectory())
            {
                juce::String err;
                if (! processor.startAnalyzeFolder (dir, err))
                    juce::AlertWindow::showMessageBoxAsync (juce::AlertWindow::WarningIcon, "Analyzer Error", err);
            }
        });
}

void ToneMapperAudioProcessorEditor::toggleHostedSynthUI()
{
    if (hostedWindow != nullptr)
    {
        hostedWindow.reset();
        return;
    }
    auto* plug = processor.getHostedPlugin();
    if (plug == nullptr)
    {
        openVST3Chooser();
        return;
    }
    if (auto* ed = plug->createEditorAndMakeActive())
    {
        hostedWindow = std::make_unique<HostedPluginWindow> (
            processor.getHostedSynthName(), ed, [this] { hostedWindow.reset(); });
    }
}

void ToneMapperAudioProcessorEditor::updateModeButtons()
{
    int mi = juce::jlimit (0, 5, (int) std::round (processor.apvts.getRawParameterValue ("mode")->load()));
    for (size_t i = 0; i < 6; ++i)
        modeButtons[i].setToggleState ((int) i == mi, juce::dontSendNotification);

    const bool is2D = processor.isActiveMode2D();
    dials[2].setEnabled (! is2D);
    dials[3].setEnabled (! is2D);
    dialLabels[2].setColour (juce::Label::textColourId, is2D ? kMuted.withAlpha (0.4f) : kText);
    dialLabels[3].setColour (juce::Label::textColourId, is2D ? kMuted.withAlpha (0.4f) : kText);

    auto axes = processor.getActiveAxisLabels();
    for (size_t i = 0; i < 4; ++i)
        dialLabels[i].setText (axes[i], juce::dontSendNotification);
}

void ToneMapperAudioProcessorEditor::timerCallback()
{
    updateModeButtons();
    float rawAtt = processor.apvts.getRawParameterValue ("attack")->load();
    attackLabel.setText ("Att: " + ToneMapperAudioProcessor::formatAttackReadout (rawAtt), juce::dontSendNotification);
    openUiBtn.setButtonText (processor.hasHostedSynth() ? "Synth UI" : "No Synth");

    const bool analyzing = processor.isAnalyzing();
    analyzeBtn.setButtonText (analyzing ? "Analyzing..." : "Analyze...");
    analyzeBtn.setEnabled (! analyzing);
    if (wasAnalyzing && ! analyzing)
        populateBankMenu();
    wasAnalyzing = analyzing;

    float pk = processor.getOutputMeterLevel();
    meterSmoothed = pk > meterSmoothed ? pk : meterSmoothed * 0.85f;
    repaint();
}

void ToneMapperAudioProcessorEditor::paint (juce::Graphics& g)
{
    g.fillAll (kBg);

    g.setColour (kPanel);
    g.fillRect (0, 0, getWidth(), 46);
    g.setColour (kPanelEdge);
    g.drawHorizontalLine (46, 0.0f, (float) getWidth());

    g.setColour (kAmber);
    g.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    g.drawText ("TONE MAPPER", 14, 6, 145, 20, juce::Justification::centredLeft);
    g.setColour (kMuted);
    g.setFont (juce::FontOptions (10.5f));
    g.drawText ("VST3 + 4D / 2D HOST", 14, 24, 145, 16, juce::Justification::centredLeft);

    auto deck = juce::Rectangle<float> (12.0f, 96.0f, (float) getWidth() - 24.0f, 164.0f);
    g.setColour (kPanel);
    g.fillRoundedRectangle (deck, 8.0f);
    g.setColour (kPanelEdge);
    g.drawRoundedRectangle (deck, 8.0f, 1.0f);

    g.setColour (kPanelEdge);
    g.drawVerticalLine (getWidth() - 172, 110.0f, 246.0f);

    auto footer = juce::Rectangle<float> (12.0f, 270.0f, (float) getWidth() - 24.0f, 44.0f);
    g.setColour (kPanel);
    g.fillRoundedRectangle (footer, 6.0f);
    g.setColour (kPanelEdge);
    g.drawRoundedRectangle (footer, 6.0f, 1.0f);

    g.setColour (kText);
    g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    g.drawText (processor.getStatusText(), 22, 274, getWidth() - 240, 18, juce::Justification::centredLeft, true);

    g.setColour (kMuted);
    g.setFont (juce::FontOptions (11.0f));
    const bool midiOutOn = processor.apvts.getRawParameterValue ("midi_out")->load() > 0.5f;
    auto hostTxt = processor.hasHostedSynth()
                       ? ("VST3 Host: " + processor.getHostedSynthName() + (midiOutOn ? "  |  MIDI Out CC20-24 + PC" : ""))
                       : (midiOutOn ? "MIDI Out Only: CC20-23 (D1-D4), CC24 (Att), Bank/PC"
                                    : "No VST3 hosted — click 'Load VST3...' or toggle 'MIDI Out'");
    g.drawText (hostTxt, 22, 293, getWidth() - 240, 16, juce::Justification::centredLeft, true);

    auto meterBg = juce::Rectangle<float> ((float) getWidth() - 200.0f, 286.0f, 174.0f, 12.0f);
    g.setColour (kBg);
    g.fillRoundedRectangle (meterBg, 4.0f);
    float fillW = juce::jlimit (0.0f, 1.0f, meterSmoothed) * meterBg.getWidth();
    if (fillW > 1.0f)
    {
        g.setColour (meterSmoothed > 0.92f ? juce::Colours::orangered : kTeal);
        g.fillRoundedRectangle (meterBg.withWidth (fillW), 4.0f);
    }
}

void ToneMapperAudioProcessorEditor::resized()
{
    // Top bar (760 px wide)
    bankCombo.setBounds   (156, 10, 212, 26);
    loadVstBtn.setBounds  (374, 10,  90, 26);
    openUiBtn.setBounds   (470, 10,  76, 26);
    loadBankBtn.setBounds (552, 10,  96, 26);
    analyzeBtn.setBounds  (654, 10,  94, 26);

    // Mode strip + toggles (y = 56..84)
    int mx = 12;
    for (size_t i = 0; i < 6; ++i)
    {
        modeButtons[i].setBounds (mx, 56, 78, 26);
        mx += 81;
    }
    interpBtn.setBounds   (502, 56, 72, 26);
    snapDiscBtn.setBounds (576, 56, 86, 26);
    midiOutBtn.setBounds  (664, 56, 84, 26);

    // 4 Tone Dials (left of divider)
    const int dialW = 112;
    const int dialH = 112;
    int dx = 34;
    for (size_t i = 0; i < 4; ++i)
    {
        dials[i].setBounds      (dx, 106, dialW, dialH);
        dialLabels[i].setBounds (dx, 220, dialW, 24);
        dx += 134;
    }

    // Attack Override section (right of divider)
    const int ax = getWidth() - 154;
    attackDial.setBounds   (ax + 16, 104, 100, 100);
    attackLabel.setBounds  (ax,      204, 132, 22);
    padAssistBtn.setBounds (ax + 18, 228, 100, 22);
}
