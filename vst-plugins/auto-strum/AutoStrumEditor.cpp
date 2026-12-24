#include "AutoStrumEditor.h"
#include <cmath>

AutoStrumEditor::AutoStrumEditor (AutoStrumProcessor& p)
    : AudioProcessorEditor (&p), processor (p)
{
    setLookAndFeel (&lnf);
    setSize (560, 268);

    auto setupKnob = [this] (juce::Slider& s, juce::Label& title, juce::Label& val,
                             const juce::String& name, juce::Colour accent) {
        s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        tnui::TnLookAndFeel::setKnobAccent (s, accent);
        addAndMakeVisible (s);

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

    setupKnob (timeKnob,    timeLbl,    timeVal,    "STRUM TIME", tnui::kAmber);
    setupKnob (tensionKnob, tensionLbl, tensionVal, "TENSION",    tnui::kTeal);
    setupKnob (crescKnob,   crescLbl,   crescVal,   "CRESCENDO",  tnui::kSky);
    setupKnob (looseKnob,   looseLbl,   looseVal,   "LOOSENESS",  tnui::kGreen);
    setupKnob (collectKnob, collectLbl, collectVal, "COLLECT",    tnui::kMuted);

    timeAtt    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "strum_time", timeKnob);
    tensionAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "tension", tensionKnob);
    crescAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "crescendo", crescKnob);
    looseAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "looseness", looseKnob);
    collectAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "chord_ms", collectKnob);

    dirBox.addItemList ({ "Dir: Up", "Dir: Down", "Dir: Alternate", "Dir: Random" }, 1);
    addAndMakeVisible (dirBox);
    dirAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (processor.apvts, "direction", dirBox);

    bypassBtn.setClickingTogglesState (true);
    addAndMakeVisible (bypassBtn);
    bypassAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "bypass", bypassBtn);

    startTimerHz (24);
    timerCallback();
}

AutoStrumEditor::~AutoStrumEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void AutoStrumEditor::timerCallback()
{
    lastSnap = processor.getUiSnapshot();

    const float tm   = processor.apvts.getRawParameterValue ("strum_time")->load();
    const float tens = processor.apvts.getRawParameterValue ("tension")->load();
    const float cres = processor.apvts.getRawParameterValue ("crescendo")->load();
    const float loos = processor.apvts.getRawParameterValue ("looseness")->load();
    const float col  = processor.apvts.getRawParameterValue ("chord_ms")->load();

    timeVal.setText    (juce::String ((int) std::lround (tm)) + " ms", juce::dontSendNotification);
    tensionVal.setText ((tens > 0 ? "+" : "") + juce::String ((int) std::lround (tens)) + "%", juce::dontSendNotification);
    crescVal.setText   ((cres > 0 ? "+" : "") + juce::String ((int) std::lround (cres)) + "%", juce::dontSendNotification);
    looseVal.setText   (juce::String (loos, 1) + " ms", juce::dontSendNotification);
    collectVal.setText (juce::String (col, 1) + " ms", juce::dontSendNotification);

    repaint();
}

void AutoStrumEditor::paint (juce::Graphics& g)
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
    g.drawText ("TN AUTO STRUM", 16, 6, 200, 18, juce::Justification::left);

    g.setColour (tnui::kMuted);
    g.setFont (juce::FontOptions (11.0f));
    g.drawText ("Chord Strummer with Tension & Crescendo", 16, 23, 280, 14, juce::Justification::left);

    // Knobs Card
    auto card = juce::Rectangle<float> (12.0f, 54.0f, (float) getWidth() - 24.0f, 126.0f);
    g.setColour (tnui::kPanel);
    g.fillRoundedRectangle (card, 8.0f);
    g.setColour (tnui::kPanelEdge);
    g.drawRoundedRectangle (card, 8.0f, 1.0f);

    // Visual strum curve preview strip
    auto strip = juce::Rectangle<float> (12.0f, 190.0f, (float) getWidth() - 24.0f, 66.0f);
    g.setColour (tnui::kPanelDark);
    g.fillRoundedRectangle (strip, 7.0f);
    g.setColour (tnui::kPanelEdge);
    g.drawRoundedRectangle (strip, 7.0f, 1.0f);

    // Plot 6 sample strummed chord notes showing real Tension timing & Crescendo height!
    const float tens = processor.apvts.getRawParameterValue ("tension")->load();
    const float cres = processor.apvts.getRawParameterValue ("crescendo")->load();
    const double tExp = std::exp ((double) tens * -0.0138629);

    const int nPreview = 6;
    const float plotX = strip.getX() + 18.0f;
    const float plotW = 330.0f;
    const float plotBottom = strip.getBottom() - 10.0f;
    const float maxH = 44.0f;

    for (int i = 0; i < nPreview; ++i)
    {
        const double frac = (i == 0) ? 0.0 : std::exp (tExp * std::log ((double) i / (double) (nPreview - 1)));
        double vScale = 1.0;
        if (cres > 0.0f) vScale = 1.0 - 0.009 * (double) cres * (1.0 - (double) i / (double) (nPreview - 1));
        else if (cres < 0.0f) vScale = 1.0 + 0.009 * (double) cres * ((double) i / (double) (nPreview - 1));
        vScale = std::clamp (vScale, 0.12, 1.0);

        const float x = plotX + (float) frac * plotW;
        const float h = (float) vScale * maxH;
        g.setColour (tnui::kAmber.interpolatedWith (tnui::kTeal, (float) i / (float) (nPreview - 1)));
        g.fillRoundedRectangle (x - 4.0f, plotBottom - h, 8.0f, h, 2.5f);
    }

    // Telemetry right
    static const char* kDirNames[3] = { "UP", "DOWN", "RAND" };
    g.setFont (juce::FontOptions (11.5f, juce::Font::bold));
    g.setColour (tnui::kText);
    g.drawText ("LAST CHORD: " + juce::String (lastSnap.lastChordSize) + " notes (" + kDirNames[std::clamp (lastSnap.lastDirUsed, 0, 2)] + ")",
                366, 202, 170, 18, juce::Justification::right);

    g.setFont (juce::FontOptions (11.0f));
    g.setColour (tnui::kMuted);
    g.drawText ("STRUMS: " + juce::String (lastSnap.strumCount),
                366, 224, 170, 18, juce::Justification::right);
}

void AutoStrumEditor::resized()
{
    dirBox.setBounds    (356, 10, 130, 24);
    bypassBtn.setBounds (492, 10, 56, 24);

    const int colW = 104;
    const int startX = 20;
    const int topY = 62;

    auto placeKnob = [&] (int col, juce::Slider& s, juce::Label& title, juce::Label& val) {
        const int x = startX + col * colW;
        title.setBounds (x, topY, colW, 16);
        s.setBounds     (x + 14, topY + 16, 76, 74);
        val.setBounds   (x, topY + 90, colW, 18);
    };

    placeKnob (0, timeKnob,    timeLbl,    timeVal);
    placeKnob (1, tensionKnob, tensionLbl, tensionVal);
    placeKnob (2, crescKnob,   crescLbl,   crescVal);
    placeKnob (3, looseKnob,   looseLbl,   looseVal);
    placeKnob (4, collectKnob, collectLbl, collectVal);
}
