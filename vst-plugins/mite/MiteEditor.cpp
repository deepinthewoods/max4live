#include "MiteEditor.h"
#include <cmath>

MiteEditor::MiteEditor (MiteProcessor& p)
    : AudioProcessorEditor (&p), processor (p)
{
    setLookAndFeel (&lnf);
    setSize (640, 296);

    auto initKnob = [this] (juce::Slider& s, juce::Colour accent) {
        s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        tnui::TnLookAndFeel::setKnobAccent (s, accent);
        addAndMakeVisible (s);
    };

    auto initPair = [this] (juce::Label& title, juce::Label& val, const juce::String& name, juce::Colour accent) {
        title.setText (name, juce::dontSendNotification);
        title.setJustificationType (juce::Justification::centred);
        title.setFont (juce::FontOptions (11.0f, juce::Font::bold));
        title.setColour (juce::Label::textColourId, tnui::kText);
        addAndMakeVisible (title);

        val.setJustificationType (juce::Justification::centred);
        val.setFont (juce::FontOptions (11.0f));
        val.setColour (juce::Label::textColourId, accent);
        addAndMakeVisible (val);
    };

    initKnob (stepSyncKnob,    tnui::kAmber);
    initKnob (stepMsKnob,      tnui::kAmber);
    initKnob (rndDropKnob,     tnui::kCoral);
    initKnob (gateKnob,        tnui::kSky);
    initKnob (seedCoarseKnob,  tnui::kTeal);
    initKnob (seedFineKnob,    tnui::kTeal);
    initKnob (phraseKnob,      tnui::kGreen);
    initKnob (noteCountKnob,   tnui::kGreen);
    initKnob (rndDelayPctKnob, tnui::kSky);
    initKnob (rndDelayMsKnob,  tnui::kSky);

    initPair (stepLbl,       stepVal,       "RATE",        tnui::kAmber);
    initPair (dropLbl,       dropVal,       "RND DROP",    tnui::kCoral);
    initPair (gateLbl,       gateVal,       "GATE",        tnui::kSky);
    initPair (scLbl,         scVal,         "SEED COARSE", tnui::kTeal);
    initPair (sfLbl,         sfVal,         "SEED FINE",   tnui::kTeal);
    initPair (resetParamLbl, resetParamVal, "PHRASE",      tnui::kGreen);
    initPair (jitterLbl,     jitterVal,     "RND DELAY",   tnui::kSky);

    stepSyncAtt    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "step_sync", stepSyncKnob);
    stepMsAtt      = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "step_ms", stepMsKnob);
    rndDropAtt     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "rnd_drop", rndDropKnob);
    gateAtt        = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "gate_pct", gateKnob);
    seedCoarseAtt  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "seed_coarse", seedCoarseKnob);
    seedFineAtt    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "seed_fine", seedFineKnob);
    phraseAtt      = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "phrase", phraseKnob);
    noteCountAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "note_count", noteCountKnob);
    rndDelayPctAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "rnd_delay_pct", rndDelayPctKnob);
    rndDelayMsAtt  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "rnd_delay_ms", rndDelayMsKnob);

    syncBtn.setClickingTogglesState (true);
    quantBtn.setClickingTogglesState (true);
    retrigBtn.setClickingTogglesState (true);
    bypassBtn.setClickingTogglesState (true);
    addAndMakeVisible (syncBtn);
    addAndMakeVisible (quantBtn);
    addAndMakeVisible (retrigBtn);
    addAndMakeVisible (bypassBtn);

    syncAtt   = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "sync_mode", syncBtn);
    quantAtt  = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "quantize", quantBtn);
    retrigAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "retrig", retrigBtn);
    bypassAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "bypass", bypassBtn);

    jitterModeBtn.onClick = [this] {
        if (auto* param = processor.apvts.getParameter ("rnd_delay_mode"))
        {
            const float cur = param->getValue();
            param->setValueNotifyingHost (cur > 0.5f ? 0.0f : 1.0f);
        }
    };
    addAndMakeVisible (jitterModeBtn);

    reseedBtn.onClick = [this] { processor.requestManualReseed(); };
    addAndMakeVisible (reseedBtn);

    resetModeBox.addItemList ({ "Reset: Bars", "Reset: Notes", "Reset: NoteOn" }, 1);
    addAndMakeVisible (resetModeBox);
    resetModeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (processor.apvts, "reset_mode", resetModeBox);

    startTimerHz (24);
    timerCallback();
}

MiteEditor::~MiteEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void MiteEditor::timerCallback()
{
    lastSnap = processor.getUiSnapshot();

    const bool syncOn   = processor.apvts.getRawParameterValue ("sync_mode")->load() > 0.5f;
    const int syncIdx   = std::clamp ((int) std::lround (processor.apvts.getRawParameterValue ("step_sync")->load()), 0, 11);
    const float stepMs  = processor.apvts.getRawParameterValue ("step_ms")->load();
    const float dropPct = processor.apvts.getRawParameterValue ("rnd_drop")->load();
    const float gatePct = processor.apvts.getRawParameterValue ("gate_pct")->load();
    const int sc        = (int) std::lround (processor.apvts.getRawParameterValue ("seed_coarse")->load());
    const int sf        = (int) std::lround (processor.apvts.getRawParameterValue ("seed_fine")->load());
    const int rMode     = (int) std::lround (processor.apvts.getRawParameterValue ("reset_mode")->load());
    const int pIdx      = std::clamp ((int) std::lround (processor.apvts.getRawParameterValue ("phrase")->load()), 0, 4);
    const int nCnt      = (int) std::lround (processor.apvts.getRawParameterValue ("note_count")->load());
    const int jMode     = (int) std::lround (processor.apvts.getRawParameterValue ("rnd_delay_mode")->load());
    const float jPct    = processor.apvts.getRawParameterValue ("rnd_delay_pct")->load();
    const float jMs     = processor.apvts.getRawParameterValue ("rnd_delay_ms")->load();

    static const char* kSyncNames[12] = {
        "1/64", "1/48", "1/32", "1/24", "1/16", "1/12",
        "1/8", "1/6", "1/4", "1/3", "1/2", "1/1"
    };
    static const char* kPhraseNames[5] = { "1/4 bar", "1/2 bar", "1 bar", "2 bars", "4 bars" };

    stepSyncKnob.setVisible (syncOn);
    stepMsKnob.setVisible (! syncOn);
    stepLbl.setText (syncOn ? "STEP (SYNC)" : "STEP (MS)", juce::dontSendNotification);
    stepVal.setText (syncOn ? kSyncNames[syncIdx] : (juce::String ((int) std::lround (stepMs)) + " ms"), juce::dontSendNotification);

    dropVal.setText (juce::String (dropPct, 1) + "%", juce::dontSendNotification);
    gateVal.setText (juce::String ((int) std::lround (gatePct)) + "%", juce::dontSendNotification);
    scVal.setText (juce::String (sc), juce::dontSendNotification);
    sfVal.setText (juce::String (sf), juce::dontSendNotification);

    phraseKnob.setVisible (rMode == 0);
    noteCountKnob.setVisible (rMode == 1);
    phraseKnob.setEnabled (rMode == 0);
    noteCountKnob.setEnabled (rMode == 1);
    if (rMode == 0)
    {
        resetParamLbl.setText ("PHRASE", juce::dontSendNotification);
        resetParamVal.setText (kPhraseNames[pIdx], juce::dontSendNotification);
    }
    else if (rMode == 1)
    {
        resetParamLbl.setText ("NOTE COUNT", juce::dontSendNotification);
        resetParamVal.setText (juce::String (nCnt) + " notes", juce::dontSendNotification);
    }
    else
    {
        resetParamLbl.setText ("RESET", juce::dontSendNotification);
        resetParamVal.setText ("Every NoteOn", juce::dontSendNotification);
    }

    rndDelayPctKnob.setVisible (jMode == 0);
    rndDelayMsKnob.setVisible (jMode == 1);
    jitterModeBtn.setButtonText (jMode == 0 ? "%" : "ms");
    jitterVal.setText (jMode == 0
                           ? (juce::String ((int) std::lround (jPct)) + "%")
                           : (juce::String ((int) std::lround (jMs)) + " ms"),
                       juce::dontSendNotification);

    quantBtn.setEnabled (syncOn);
    repaint();
}

void MiteEditor::paint (juce::Graphics& g)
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
    g.drawText ("TN MITE", 16, 6, 120, 18, juce::Justification::left);

    g.setColour (tnui::kMuted);
    g.setFont (juce::FontOptions (11.0f));
    g.drawText ("Polyphonic Seeded Rhythm Repeater", 16, 23, 210, 14, juce::Justification::left);

    // Main knob card
    auto card = juce::Rectangle<float> (12.0f, 54.0f, (float) getWidth() - 24.0f, 174.0f);
    g.setColour (tnui::kPanel);
    g.fillRoundedRectangle (card, 8.0f);
    g.setColour (tnui::kPanelEdge);
    g.drawRoundedRectangle (card, 8.0f, 1.0f);

    // Bottom status + pulse bar
    auto strip = juce::Rectangle<float> (12.0f, 238.0f, (float) getWidth() - 24.0f, 46.0f);
    g.setColour (tnui::kPanelDark);
    g.fillRoundedRectangle (strip, 7.0f);
    g.setColour (tnui::kPanelEdge);
    g.drawRoundedRectangle (strip, 7.0f, 1.0f);

    const float ledStartX = 24.0f;
    const float ledY = 250.0f;
    const float ledW = 14.0f;
    const float ledH = 22.0f;
    const float ledGap = 4.0f;

    for (int i = 0; i < MiteProcessor::kHistoryLen; ++i)
    {
        const uint8_t st = lastSnap.pulseRing[(size_t) i];
        auto r = juce::Rectangle<float> (ledStartX + i * (ledW + ledGap), ledY, ledW, ledH);
        if (st == 1)
        {
            g.setColour (tnui::kAmber.withAlpha (0.88f));
            g.fillRoundedRectangle (r, 3.0f);
        }
        else if (st == 2)
        {
            g.setColour (tnui::kCoral.withAlpha (0.4f));
            g.fillRoundedRectangle (r.reduced (0.0f, 6.0f), 3.0f);
            g.setColour (tnui::kCoral);
            g.drawRoundedRectangle (r.reduced (0.0f, 6.0f), 3.0f, 1.0f);
        }
        else
        {
            g.setColour (tnui::kPanelEdge.withAlpha (0.45f));
            g.fillRoundedRectangle (r.reduced (0.0f, 4.0f), 3.0f);
        }
    }

    // Telemetry right
    g.setFont (juce::FontOptions (11.5f, juce::Font::bold));
    g.setColour (tnui::kText);
    g.drawText ("HELD: " + juce::String (lastSnap.heldNotes)
                    + "   |   " + juce::String (lastSnap.currentBpm, 1) + " BPM"
                    + "   |   " + juce::String (lastSnap.currentStepMs, 1) + " ms",
                326, 244, 290, 16, juce::Justification::right);

    g.setFont (juce::FontOptions (11.0f));
    g.setColour (tnui::kMuted);
    g.drawText ("HITS " + juce::String (lastSnap.totalHits)
                    + "   DROPS " + juce::String (lastSnap.totalDrops),
                326, 261, 290, 16, juce::Justification::right);
}

void MiteEditor::resized()
{
    syncBtn.setBounds      (236, 10, 50, 24);
    quantBtn.setBounds     (292, 10, 52, 24);
    retrigBtn.setBounds    (350, 10, 54, 24);
    resetModeBox.setBounds (410, 10, 106, 24);
    reseedBtn.setBounds    (522, 10, 50, 24);
    bypassBtn.setBounds    (578, 10, 50, 24);

    // 7 knob columns cleanly distributed across 616px card width
    const int colW = 86;
    const int startX = 19;
    const int topY = 66;

    auto placeCol = [&] (int col, juce::Slider& s, juce::Label& title, juce::Label& val) {
        const int x = startX + col * colW;
        title.setBounds (x, topY, colW, 16);
        s.setBounds     (x + 8, topY + 20, 70, 70);
        val.setBounds   (x, topY + 94, colW, 18);
    };

    placeCol (0, stepSyncKnob,    stepLbl,       stepVal);
    stepMsKnob.setBounds (stepSyncKnob.getBounds());

    placeCol (1, rndDropKnob,     dropLbl,       dropVal);
    placeCol (2, gateKnob,        gateLbl,       gateVal);
    placeCol (3, seedCoarseKnob,  scLbl,         scVal);
    placeCol (4, seedFineKnob,    sfLbl,         sfVal);

    placeCol (5, phraseKnob,      resetParamLbl, resetParamVal);
    noteCountKnob.setBounds (phraseKnob.getBounds());

    placeCol (6, rndDelayPctKnob, jitterLbl,     jitterVal);
    rndDelayMsKnob.setBounds (rndDelayPctKnob.getBounds());

    // Small % / ms toggle pill right underneath RND DELAY readout
    jitterModeBtn.setBounds (startX + 6 * colW + 21, topY + 118, 44, 22);
}
