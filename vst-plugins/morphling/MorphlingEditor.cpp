#include "MorphlingEditor.h"
#include <cmath>

MorphlingEditor::MorphlingEditor (MorphlingProcessor& p)
    : AudioProcessorEditor (&p), processor (p)
{
    setLookAndFeel (&lnf);
    setSize (640, 344);

    addAndMakeVisible (loadVstBtn);
    loadVstBtn.onClick = [this] { openVST3Chooser(); };

    addAndMakeVisible (pluginUiBtn);
    pluginUiBtn.onClick = [this] { toggleHostedPluginUI(); };

    addAndMakeVisible (setBtn);
    setBtn.onClick = [this] {
        const int s = (int) std::lround (processor.apvts.getRawParameterValue ("slot")->load());
        processor.captureSlot (s);
    };

    addAndMakeVisible (recallBtn);
    recallBtn.onClick = [this] {
        const int s = (int) std::lround (processor.apvts.getRawParameterValue ("slot")->load());
        processor.recallSlot (s);
    };

    addAndMakeVisible (clearBtn);
    clearBtn.onClick = [this] {
        const int s = (int) std::lround (processor.apvts.getRawParameterValue ("slot")->load());
        processor.clearSlot (s);
    };

    addAndMakeVisible (clearAllBtn);
    clearAllBtn.onClick = [this] { processor.clearAllSlots(); };

    addAndMakeVisible (exportBtn);
    exportBtn.onClick = [this] { openExportChooser(); };

    addAndMakeVisible (importBtn);
    importBtn.onClick = [this] { openImportChooser(); };

    for (auto* b : { &partialBtn, &powerGateBtn, &snapDiscBtn, &childActBtn })
    {
        b->setClickingTogglesState (true);
        addAndMakeVisible (*b);
    }

    partialAtt   = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "partial", partialBtn);
    powerGateAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "power_gate", powerGateBtn);
    snapDiscAtt  = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "snap_disc", snapDiscBtn);
    childActAtt  = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "child_active", childActBtn);

    auto setupKnob = [this] (juce::Slider& s, juce::Label& lbl, juce::Label& val,
                             const juce::String& name, juce::Colour accent) {
        s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        tnui::TnLookAndFeel::setKnobAccent (s, accent);
        addAndMakeVisible (s);

        lbl.setText (name, juce::dontSendNotification);
        lbl.setJustificationType (juce::Justification::centred);
        lbl.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        lbl.setColour (juce::Label::textColourId, tnui::kText);
        addAndMakeVisible (lbl);

        val.setJustificationType (juce::Justification::centred);
        val.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        val.setColour (juce::Label::textColourId, accent);
        addAndMakeVisible (val);
    };

    setupKnob (morphKnob, morphLbl, morphVal, "MORPH", tnui::kAmber);
    setupKnob (slotKnob,  slotLbl,  slotVal,  "SLOT",  tnui::kTeal);

    morphAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "morph", morphKnob);
    slotAtt  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "slot", slotKnob);

    startTimerHz (24);
    timerCallback();
}

MorphlingEditor::~MorphlingEditor()
{
    stopTimer();
    hostedWindow.reset();
    setLookAndFeel (nullptr);
}

juce::Rectangle<float> MorphlingEditor::getTimelineRect() const
{
    return { 20.0f, 56.0f, (float) getWidth() - 40.0f, 50.0f };
}

void MorphlingEditor::timerCallback()
{
    slotMap = processor.getSlotMapView();

    const float morphV = processor.apvts.getRawParameterValue ("morph")->load();
    const int slotV    = (int) std::lround (processor.apvts.getRawParameterValue ("slot")->load());
    const bool act     = processor.apvts.getRawParameterValue ("child_active")->load() > 0.5f;

    morphVal.setText (juce::String (morphV, 1), juce::dontSendNotification);
    slotVal.setText ("Slot " + juce::String (slotV), juce::dontSendNotification);
    childActBtn.setButtonText (act ? "Child: ON" : "Child: OFF");

    // Highlight Set button green when selected slot has a stored snapshot (exact morpher.js UX!)
    const bool hasSnap = processor.isSlotOccupied (slotV);
    setBtn.setColour (juce::TextButton::buttonColourId,
                      hasSnap ? juce::Colour (0xff144a29) : tnui::kPanel);
    setBtn.setColour (juce::TextButton::textColourOffId,
                      hasSnap ? tnui::kGreen : tnui::kText);

    pluginUiBtn.setEnabled (processor.hasHostedPlugin());
    repaint();
}

void MorphlingEditor::openVST3Chooser()
{
    juce::File startDir ("C:\\Program Files\\Common Files\\VST3");
    if (! startDir.isDirectory())
        startDir = juce::File ("C:\\Vst");

    fileChooser = std::make_unique<juce::FileChooser> (
        "Select a VST3 Plugin to Host Inside Morphling", startDir, "*.vst3");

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

void MorphlingEditor::toggleHostedPluginUI()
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
            "Morphling: " + processor.getHostedPluginName(),
            [this] { hostedWindow.reset(); });
        hostedWindow->setContentOwned (ed, true);
        hostedWindow->centreWithSize (ed->getWidth(), ed->getHeight());
        hostedWindow->setVisible (true);
    }
}

void MorphlingEditor::openExportChooser()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        "Export Morphling Snapshots (JSON)",
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.json");
    fileChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc) {
        auto f = fc.getResult();
        if (f != juce::File())
        {
            if (! f.hasFileExtension (".json"))
                f = f.withFileExtension (".json");
            juce::String err;
            if (! processor.exportSnapshotsJson (f, err))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Export Failed", err);
        }
    });
}

void MorphlingEditor::openImportChooser()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        "Import Morphling Snapshots (JSON)",
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.json");
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc) {
        const auto f = fc.getResult();
        if (f.existsAsFile())
        {
            juce::String err;
            if (! processor.importSnapshotsJson (f, err))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Import Failed", err);
        }
    });
}

void MorphlingEditor::handleTimelineClick (const juce::MouseEvent& e)
{
    const auto r = getTimelineRect();
    if (! r.contains (e.position))
        return;

    const float norm = std::clamp ((e.position.x - r.getX()) / r.getWidth(), 0.0f, 1.0f);
    if (e.mods.isShiftDown() || e.mods.isRightButtonDown())
    {
        if (auto* p = processor.apvts.getParameter ("morph"))
            p->setValueNotifyingHost (norm);
    }
    else
    {
        if (auto* p = processor.apvts.getParameter ("slot"))
            p->setValueNotifyingHost (norm);
    }
}

void MorphlingEditor::mouseDown (const juce::MouseEvent& e) { handleTimelineClick (e); }
void MorphlingEditor::mouseDrag (const juce::MouseEvent& e) { handleTimelineClick (e); }

void MorphlingEditor::paint (juce::Graphics& g)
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
#if MORPHLING_IS_SYNTH
    g.drawText ("TN MORPHLING SYNTH", 16, 6, 200, 18, juce::Justification::left);
#else
    g.drawText ("TN MORPHLING", 16, 6, 170, 18, juce::Justification::left);
#endif

    g.setColour (tnui::kMuted);
    g.setFont (juce::FontOptions (11.0f));
    const auto hostedTxt = processor.hasHostedPlugin()
                               ? (processor.getHostedPluginName() + " (" + juce::String (processor.getTrackedParamCount()) + " params)")
                               : juce::String ("128-Slot VST3 Parameter Morpher");
    g.drawText (hostedTxt, 16, 23, 390, 14, juce::Justification::left);

    // 128-Slot Timeline Card
    const auto tl = getTimelineRect();
    g.setColour (tnui::kPanelDark);
    g.fillRoundedRectangle (tl, 7.0f);
    g.setColour (tnui::kPanelEdge);
    g.drawRoundedRectangle (tl, 7.0f, 1.0f);

    const float morphV = processor.apvts.getRawParameterValue ("morph")->load();
    const int slotV    = (int) std::lround (processor.apvts.getRawParameterValue ("slot")->load());
    const float morphX = tl.getX() + (morphV / 127.0f) * tl.getWidth();
    const float slotX  = tl.getX() + ((float) slotV / 127.0f) * tl.getWidth();

    // Subtle morph progress fill
    g.setColour (tnui::kAmber.withAlpha (processor.isPowerGateBypassed() ? 0.08f : 0.14f));
    g.fillRoundedRectangle (juce::Rectangle<float> (tl.getX() + 1.0f, tl.getY() + 1.0f,
                                                    std::max (0.0f, morphX - tl.getX() - 1.0f),
                                                    tl.getHeight() - 2.0f), 6.0f);

    // Draw 128 slot ticks
    for (int i = 0; i < MorphlingProcessor::kMaxSlots; ++i)
    {
        const float x = tl.getX() + ((float) i / 127.0f) * tl.getWidth();
        const uint8_t st = slotMap.state[(size_t) i];
        if (st == 1)
        {
            g.setColour (tnui::kTeal);
            g.fillRect (x - 1.5f, tl.getY() + 8.0f, 3.0f, tl.getHeight() - 16.0f);
        }
        else if (st == 2)
        {
            g.setColour (tnui::kCoral);
            g.fillRect (x - 1.5f, tl.getY() + 14.0f, 3.0f, tl.getHeight() - 28.0f);
        }
        else if (i % 16 == 0)
        {
            g.setColour (tnui::kPanelEdge.withAlpha (0.55f));
            g.drawVerticalLine ((int) std::lround (x), tl.getY() + 18.0f, tl.getBottom() - 18.0f);
        }
    }

    // Selected slot marker (Teal triangle top)
    juce::Path slotTri;
    slotTri.addTriangle (slotX - 5.0f, tl.getY() + 2.0f, slotX + 5.0f, tl.getY() + 2.0f, slotX, tl.getY() + 9.0f);
    g.setColour (tnui::kTeal);
    g.fillPath (slotTri);

    // Live Morph cursor line (Amber)
    g.setColour (processor.isPowerGateBypassed() ? tnui::kCoral : tnui::kAmber);
    g.fillRect (morphX - 1.5f, tl.getY() + 2.0f, 3.0f, tl.getHeight() - 4.0f);

    g.setColour (tnui::kMuted.withAlpha (0.85f));
    g.setFont (juce::FontOptions (10.0f));
    g.drawText ("Click timeline: select Slot  |  Shift-drag: scrub Morph",
                (int) tl.getX() + 6, (int) tl.getBottom() - 14, (int) tl.getWidth() - 12, 12,
                juce::Justification::right);

    // Main controls card
    auto card = juce::Rectangle<float> (12.0f, 118.0f, (float) getWidth() - 24.0f, 178.0f);
    g.setColour (tnui::kPanel);
    g.fillRoundedRectangle (card, 8.0f);
    g.setColour (tnui::kPanelEdge);
    g.drawRoundedRectangle (card, 8.0f, 1.0f);

    // Bottom status bar
    auto statusBar = juce::Rectangle<float> (12.0f, 304.0f, (float) getWidth() - 24.0f, 28.0f);
    g.setColour (tnui::kPanelDark);
    g.fillRoundedRectangle (statusBar, 6.0f);
    g.setColour (tnui::kPanelEdge);
    g.drawRoundedRectangle (statusBar, 6.0f, 1.0f);

    g.setColour (processor.isPowerGateBypassed() ? tnui::kCoral : tnui::kText);
    g.setFont (juce::FontOptions (11.5f));
    g.drawText (processor.getStatusText(), statusBar.reduced (10.0f, 0.0f), juce::Justification::centredLeft);
}

void MorphlingEditor::resized()
{
    loadVstBtn.setBounds  (432, 10, 102, 24);
    pluginUiBtn.setBounds (540, 10, 84, 24);

    // Left: big MORPH knob & SLOT knob
    morphLbl.setBounds  (26,  128, 126, 18);
    morphKnob.setBounds (34,  148, 110, 110);
    morphVal.setBounds  (26,  260, 126, 20);

    slotLbl.setBounds   (166, 128, 116, 18);
    slotKnob.setBounds  (179, 154, 90,  90);
    slotVal.setBounds   (166, 260, 116, 20);

    // Right: Snapshot action buttons (Row 1) & Bank/Mode buttons (Rows 2-3)
    const int rx = 304;
    const int bw = 74;
    const int bh = 30;
    const int gap = 8;

    setBtn.setBounds      (rx,               138, bw, bh);
    recallBtn.setBounds   (rx + (bw + gap),  138, bw, bh);
    clearBtn.setBounds    (rx + 2*(bw + gap),138, bw, bh);
    clearAllBtn.setBounds (rx + 3*(bw + gap),138, bw, bh);

    partialBtn.setBounds   (rx,               182, bw, bh);
    powerGateBtn.setBounds (rx + (bw + gap),  182, bw, bh);
    snapDiscBtn.setBounds  (rx + 2*(bw + gap),182, bw, bh);
    childActBtn.setBounds  (rx + 3*(bw + gap),182, bw, bh);

    exportBtn.setBounds    (rx,               230, 156, 28);
    importBtn.setBounds    (rx + 164,         230, 156, 28);
}
