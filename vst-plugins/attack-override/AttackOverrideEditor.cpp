#include "AttackOverrideEditor.h"
#include <cmath>

AttackOverrideEditor::AttackOverrideEditor (AttackOverrideProcessor& p)
    : AudioProcessorEditor (&p), processor (p)
{
    setLookAndFeel (&lnf);
    setSize (580, 278);

    addAndMakeVisible (loadVstBtn);
    loadVstBtn.onClick = [this] { openVST3Chooser(); };

    addAndMakeVisible (pluginUiBtn);
    pluginUiBtn.onClick = [this] { toggleHostedPluginUI(); };

    addAndMakeVisible (rescanBtn);
    rescanBtn.onClick = [this] { processor.rescanBaseline(); };

    padAssistBtn.setClickingTogglesState (true);
    trackFiltBtn.setClickingTogglesState (true);
    addAndMakeVisible (padAssistBtn);
    addAndMakeVisible (trackFiltBtn);

    engineModeBox.addItemList ({ "Engine: Auto", "Engine: Synth Params", "Engine: Audio Swell" }, 1);
    addAndMakeVisible (engineModeBox);

    attackKnob.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    attackKnob.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    tnui::TnLookAndFeel::setKnobAccent (attackKnob, tnui::kTeal);
    addAndMakeVisible (attackKnob);

    attackLbl.setText ("ATTACK OVERRIDE", juce::dontSendNotification);
    attackLbl.setJustificationType (juce::Justification::centred);
    attackLbl.setFont (juce::FontOptions (11.5f, juce::Font::bold));
    attackLbl.setColour (juce::Label::textColourId, tnui::kText);
    addAndMakeVisible (attackLbl);

    attackVal.setJustificationType (juce::Justification::centred);
    attackVal.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    attackVal.setColour (juce::Label::textColourId, tnui::kTeal);
    addAndMakeVisible (attackVal);

    attackAtt     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "attack", attackKnob);
    padAssistAtt  = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "pad_assist", padAssistBtn);
    trackFiltAtt  = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "track_filter", trackFiltBtn);
    engineModeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (processor.apvts, "engine_mode", engineModeBox);

    startTimerHz (24);
    timerCallback();
}

AttackOverrideEditor::~AttackOverrideEditor()
{
    stopTimer();
    hostedWindow.reset();
    setLookAndFeel (nullptr);
}

void AttackOverrideEditor::timerCallback()
{
    const float raw = processor.apvts.getRawParameterValue ("attack")->load();
    const bool isPreset = (raw >= 124.5f);

    attackVal.setText (AttackOverrideProcessor::formatReadout (raw), juce::dontSendNotification);
    const auto accent = isPreset ? tnui::kTeal : tnui::kAmber;
    tnui::TnLookAndFeel::setKnobAccent (attackKnob, accent);
    attackVal.setColour (juce::Label::textColourId, accent);

    pluginUiBtn.setEnabled (processor.hasHostedPlugin());
    rescanBtn.setEnabled (processor.hasHostedPlugin());
    repaint();
}

void AttackOverrideEditor::openVST3Chooser()
{
    juce::File startDir ("C:\\Program Files\\Common Files\\VST3");
    if (! startDir.isDirectory())
        startDir = juce::File ("C:\\Vst");

    fileChooser = std::make_unique<juce::FileChooser> (
        "Select a VST3 Synth to Host Inside Attack Override", startDir, "*.vst3");

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::canSelectDirectories,
                              [this] (const juce::FileChooser& fc) {
        const auto f = fc.getResult();
        if (f.exists())
        {
            hostedWindow.reset();
            juce::String err;
            if (! processor.loadChildVST3 (f, err))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Load VST3 Failed", err);
        }
    });
}

void AttackOverrideEditor::toggleHostedPluginUI()
{
    if (hostedWindow != nullptr)
    {
        hostedWindow.reset();
        return;
    }

    auto* plugin = processor.getHostedPlugin();
    if (plugin == nullptr || ! plugin->hasEditor())
        return;

    if (auto* ed = plugin->createEditorAndMakeActive())
    {
        hostedWindow = std::make_unique<HostedPluginWindow> (
            "Attack Override: " + processor.getHostedPluginName(),
            [this] { hostedWindow.reset(); });
        hostedWindow->setContentOwned (ed, true);
        hostedWindow->centreWithSize (ed->getWidth(), ed->getHeight());
        hostedWindow->setVisible (true);
    }
}

void AttackOverrideEditor::paint (juce::Graphics& g)
{
    g.fillAll (tnui::kBg);

    // Header
    auto header = getLocalBounds().removeFromTop (44);
    g.setColour (tnui::kPanel);
    g.fillRect (header);
    g.setColour (tnui::kPanelEdge);
    g.drawHorizontalLine (header.getBottom() - 1, 0.0f, (float) getWidth());

    g.setColour (tnui::kAmber);
    g.setFont (juce::FontOptions (15.5f, juce::Font::bold));
    g.drawText ("TN ATTACK OVERRIDE", 16, 6, 220, 18, juce::Justification::left);

    g.setColour (tnui::kMuted);
    g.setFont (juce::FontOptions (11.0f));
    g.drawText ("Universal Synth-Aware Envelope & Onset-Swell Wrapper", 16, 23, 320, 14, juce::Justification::left);

    // Main Card
    auto card = juce::Rectangle<float> (12.0f, 54.0f, (float) getWidth() - 24.0f, 178.0f);
    g.setColour (tnui::kPanel);
    g.fillRoundedRectangle (card, 8.0f);
    g.setColour (tnui::kPanelEdge);
    g.drawRoundedRectangle (card, 8.0f, 1.0f);

    // Live Envelope Preview Box (Right top)
    auto envBox = juce::Rectangle<float> (192.0f, 68.0f, 360.0f, 92.0f);
    g.setColour (tnui::kPanelDark);
    g.fillRoundedRectangle (envBox, 6.0f);
    g.setColour (tnui::kPanelEdge);
    g.drawRoundedRectangle (envBox, 6.0f, 1.0f);

    const float raw = processor.apvts.getRawParameterValue ("attack")->load();
    const bool isPreset = (raw >= 124.5f);
    const bool padAssist = processor.apvts.getRawParameterValue ("pad_assist")->load() > 0.5f;

    if (isPreset)
    {
        g.setColour (tnui::kTeal.withAlpha (0.85f));
        g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        g.drawText ("PRESET DEFAULT (BYPASS)", envBox, juce::Justification::centred);
    }
    else
    {
        const float ms = AttackOverrideProcessor::dialToMs (raw);
        const float normAtt = std::clamp (raw / 124.0f, 0.02f, 0.85f);
        const float padLift = (padAssist && ms > 250.0f)
                                  ? std::clamp (std::log10 (ms / 250.0f) / std::log10 (4000.0f / 250.0f), 0.0f, 1.0f)
                                  : 0.0f;

        const float x0 = envBox.getX() + 14.0f;
        const float yBot = envBox.getBottom() - 12.0f;
        const float yTop = envBox.getY() + 16.0f;
        const float w = envBox.getWidth() - 28.0f;
        const float h = yBot - yTop;

        const float xPeak = x0 + normAtt * w * 0.78f;
        const float susY  = yBot - (0.32f + 0.58f * padLift) * h;

        juce::Path envPath;
        envPath.startNewSubPath (x0, yBot);
        if (processor.isUsingAudioSwell())
            envPath.quadraticTo (x0 + (xPeak - x0) * 0.65f, yBot, xPeak, yTop);
        else
            envPath.lineTo (xPeak, yTop);
        envPath.lineTo (xPeak + w * 0.14f, susY);
        envPath.lineTo (x0 + w, susY);

        juce::Path fillPath (envPath);
        fillPath.lineTo (x0 + w, yBot);
        fillPath.closeSubPath();

        g.setColour (tnui::kAmber.withAlpha (0.16f));
        g.fillPath (fillPath);

        g.setColour (tnui::kAmber);
        g.strokePath (envPath, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        g.setColour (tnui::kMuted);
        g.setFont (juce::FontOptions (10.5f));
        const juce::String modeLbl = processor.isUsingAudioSwell()
                                         ? "Quadratic Onset-Swell VCA"
                                         : (padLift > 0.05f ? "Synth Params + Pad Assist" : "Synth Params Override");
        g.drawText (modeLbl, envBox.reduced (8.0f, 5.0f), juce::Justification::topRight);
    }

    // Bottom status bar
    auto statusBar = juce::Rectangle<float> (12.0f, 240.0f, (float) getWidth() - 24.0f, 28.0f);
    g.setColour (tnui::kPanelDark);
    g.fillRoundedRectangle (statusBar, 6.0f);
    g.setColour (tnui::kPanelEdge);
    g.drawRoundedRectangle (statusBar, 6.0f, 1.0f);

    g.setColour (tnui::kText);
    g.setFont (juce::FontOptions (11.5f));
    g.drawText (processor.getStatusText(), statusBar.reduced (10.0f, 0.0f), juce::Justification::centredLeft);
}

void AttackOverrideEditor::resized()
{
    loadVstBtn.setBounds  (372, 10, 102, 24);
    pluginUiBtn.setBounds (480, 10, 86, 24);

    // Big centerpiece ATTACK knob on left
    attackLbl.setBounds  (24, 66, 152, 18);
    attackKnob.setBounds (42, 86, 116, 116);
    attackVal.setBounds  (24, 202, 152, 22);

    // Right bottom controls row
    engineModeBox.setBounds (192, 174, 152, 28);
    padAssistBtn.setBounds  (352, 174, 96, 28);
    trackFiltBtn.setBounds  (456, 174, 96, 28);

    rescanBtn.setBounds     (456, 206, 96, 20);
}
