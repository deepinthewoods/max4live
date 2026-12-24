#include "NoteDropperEditor.h"

NoteDropperEditor::NoteDropperEditor (NoteDropperProcessor& p)
    : AudioProcessorEditor (&p), processor (p)
{
    setLookAndFeel (&lnf);
    setSize (476, 250);

    auto setupKnob = [this] (juce::Slider& s, juce::Label& title, juce::Label& val,
                             const juce::String& name, juce::Colour accent) {
        s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        tnui::TnLookAndFeel::setKnobAccent (s, accent);
        addAndMakeVisible (s);

        title.setText (name, juce::dontSendNotification);
        title.setJustificationType (juce::Justification::centred);
        title.setFont (juce::FontOptions (11.5f, juce::Font::bold));
        title.setColour (juce::Label::textColourId, tnui::kText);
        addAndMakeVisible (title);

        val.setJustificationType (juce::Justification::centred);
        val.setFont (juce::FontOptions (11.0f));
        val.setColour (juce::Label::textColourId, accent);
        addAndMakeVisible (val);
    };

    setupKnob (probKnob,   probLbl,   probVal,   "PROBABILITY",  tnui::kAmber);
    setupKnob (coarseKnob, coarseLbl, coarseVal, "SEED COARSE",  tnui::kTeal);
    setupKnob (fineKnob,   fineLbl,   fineVal,   "SEED FINE",    tnui::kTeal);
    setupKnob (windowKnob, windowLbl, windowVal, "CHORD GAP",    tnui::kSky);

    probAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "prob", probKnob);
    coarseAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "seed_coarse", coarseKnob);
    fineAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "seed_fine", fineKnob);
    windowAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "chord_ms", windowKnob);

    resetModeBox.addItemList ({ "Reset: Chord Gap", "Reset: Bar", "Reset: Free" }, 1);
    addAndMakeVisible (resetModeBox);
    resetModeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (processor.apvts, "reset_mode", resetModeBox);

    bypassBtn.setClickingTogglesState (true);
    addAndMakeVisible (bypassBtn);
    bypassAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "bypass", bypassBtn);

    reseedBtn.onClick = [this] { processor.requestManualReseed(); };
    addAndMakeVisible (reseedBtn);

    startTimerHz (24);
    timerCallback();
}

NoteDropperEditor::~NoteDropperEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void NoteDropperEditor::timerCallback()
{
    lastSnap = processor.getHistorySnapshot();

    const float prob = processor.apvts.getRawParameterValue ("prob")->load();
    const int sc     = (int) std::lround (processor.apvts.getRawParameterValue ("seed_coarse")->load());
    const int sf     = (int) std::lround (processor.apvts.getRawParameterValue ("seed_fine")->load());
    const float cw   = processor.apvts.getRawParameterValue ("chord_ms")->load();
    const int mode   = (int) std::lround (processor.apvts.getRawParameterValue ("reset_mode")->load());

    probVal.setText (juce::String (prob, 1) + "%", juce::dontSendNotification);
    coarseVal.setText (juce::String (sc), juce::dontSendNotification);
    fineVal.setText (juce::String (sf), juce::dontSendNotification);
    windowVal.setText (juce::String ((int) std::lround (cw)) + " ms", juce::dontSendNotification);
    windowKnob.setEnabled (mode == 0);

    repaint();
}

void NoteDropperEditor::paint (juce::Graphics& g)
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
    g.drawText ("TN NOTE DROPPER", 16, 6, 200, 18, juce::Justification::left);

    g.setColour (tnui::kMuted);
    g.setFont (juce::FontOptions (11.0f));
    g.drawText ("Seeded Deterministic MIDI Gate", 16, 23, 220, 14, juce::Justification::left);

    // Main knob card
    auto card = juce::Rectangle<float> (12.0f, 54.0f, (float) getWidth() - 24.0f, 128.0f);
    g.setColour (tnui::kPanel);
    g.fillRoundedRectangle (card, 8.0f);
    g.setColour (tnui::kPanelEdge);
    g.drawRoundedRectangle (card, 8.0f, 1.0f);

    // Bottom activity strip
    auto strip = juce::Rectangle<float> (12.0f, 192.0f, (float) getWidth() - 24.0f, 46.0f);
    g.setColour (tnui::kPanelDark);
    g.fillRoundedRectangle (strip, 7.0f);
    g.setColour (tnui::kPanelEdge);
    g.drawRoundedRectangle (strip, 7.0f, 1.0f);

    // 16-event history LEDs
    const float ledStartX = 24.0f;
    const float ledY = 204.0f;
    const float ledW = 13.0f;
    const float ledH = 22.0f;
    const float ledGap = 4.0f;

    for (int i = 0; i < NoteDropperProcessor::kHistoryLen; ++i)
    {
        const uint8_t st = lastSnap.items[(size_t) i];
        auto r = juce::Rectangle<float> (ledStartX + i * (ledW + ledGap), ledY, ledW, ledH);
        if (st == 1)
        {
            g.setColour (tnui::kGreen.withAlpha (0.85f));
            g.fillRoundedRectangle (r, 3.0f);
        }
        else if (st == 2)
        {
            g.setColour (tnui::kCoral.withAlpha (0.45f));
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

    // Counters on right side of strip
    g.setFont (juce::FontOptions (11.5f, juce::Font::bold));
    g.setColour (tnui::kGreen);
    g.drawText ("PASS " + juce::String (lastSnap.totalPassed), 310, 198, 140, 16, juce::Justification::right);
    g.setColour (tnui::kCoral);
    g.drawText ("DROP " + juce::String (lastSnap.totalDropped), 310, 215, 140, 16, juce::Justification::right);
}

void NoteDropperEditor::resized()
{
    resetModeBox.setBounds (214, 10, 128, 24);
    reseedBtn.setBounds    (348, 10, 54, 24);
    bypassBtn.setBounds    (408, 10, 56, 24);

    const int colW = 110;
    const int startX = 18;
    const int topY = 62;

    auto placeKnob = [&] (int col, juce::Slider& s, juce::Label& title, juce::Label& val) {
        const int x = startX + col * colW;
        title.setBounds (x, topY, colW, 16);
        s.setBounds     (x + 15, topY + 16, 80, 76);
        val.setBounds   (x, topY + 92, colW, 18);
    };

    placeKnob (0, probKnob,   probLbl,   probVal);
    placeKnob (1, coarseKnob, coarseLbl, coarseVal);
    placeKnob (2, fineKnob,   fineLbl,   fineVal);
    placeKnob (3, windowKnob, windowLbl, windowVal);
}
