#include "PluginEditor.h"
#include <algorithm>
#include <cmath>

namespace {
const juce::Colour kBg        (0xff11141a);
const juce::Colour kPanel     (0xff1a1f29);
const juce::Colour kPanelDark (0xff12161e);
const juce::Colour kPanelEdge (0xff2c3445);
const juce::Colour kAmber     (0xfff2b441);
const juce::Colour kTeal      (0xff4ce0b3);
const juce::Colour kCoral     (0xfff05a5a);
const juce::Colour kSky       (0xff59b4ff);
const juce::Colour kGreen     (0xff49d17d);
const juce::Colour kPurple    (0xffb47cff);
const juce::Colour kText      (0xffe8edf5);
const juce::Colour kMuted     (0xff8c96a8);
}

VocalSamplerLookAndFeel::VocalSamplerLookAndFeel()
{
    setColour (juce::ResizableWindow::backgroundColourId, kBg);
    setColour (juce::ComboBox::backgroundColourId, kPanel);
    setColour (juce::ComboBox::outlineColourId, kPanelEdge);
    setColour (juce::ComboBox::textColourId, kText);
    setColour (juce::PopupMenu::backgroundColourId, kPanel);
    setColour (juce::PopupMenu::textColourId, kText);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, kAmber.withAlpha (0.25f));
    setColour (juce::TextButton::buttonColourId, kPanel);
    setColour (juce::TextButton::buttonOnColourId, kAmber.withAlpha (0.28f));
    setColour (juce::TextButton::textColourOffId, kText);
    setColour (juce::TextButton::textColourOnId, kAmber);
}

void VocalSamplerLookAndFeel::setKnobAccent (juce::Slider& s, juce::Colour c)
{
    s.getProperties().set ("tnAccent", (int) c.getARGB());
}

void VocalSamplerLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                                                float sliderPos, float startAngle, float endAngle,
                                                juce::Slider& slider)
{
    const bool enabled = slider.isEnabled();
    const auto bounds = juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height).reduced (4.0f);
    const float radius = std::min (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto centre = bounds.getCentre();
    const float angle = startAngle + sliderPos * (endAngle - startAngle);

    juce::Colour accent = kAmber;
    if (slider.getProperties().contains ("tnAccent"))
        accent = juce::Colour ((juce::uint32) (int) slider.getProperties()["tnAccent"]);

    juce::Path bgArc;
    bgArc.addCentredArc (centre.x, centre.y, radius - 2.5f, radius - 2.5f, 0.0f, startAngle, endAngle, true);
    g.setColour (kPanelEdge.withAlpha (enabled ? 1.0f : 0.30f));
    g.strokePath (bgArc, juce::PathStrokeType (3.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    juce::Path valArc;
    valArc.addCentredArc (centre.x, centre.y, radius - 2.5f, radius - 2.5f, 0.0f, startAngle, angle, true);
    g.setColour (enabled ? accent.withAlpha (0.95f) : kMuted.withAlpha (0.18f));
    g.strokePath (valArc, juce::PathStrokeType (3.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const float innerR = radius * 0.72f;
    g.setColour (juce::Colour (0xff202633).withAlpha (enabled ? 1.0f : 0.42f));
    g.fillEllipse (centre.x - innerR, centre.y - innerR, innerR * 2.0f, innerR * 2.0f);
    g.setColour (kPanelEdge.brighter (0.15f).withAlpha (enabled ? 0.9f : 0.25f));
    g.drawEllipse (centre.x - innerR, centre.y - innerR, innerR * 2.0f, innerR * 2.0f, 1.1f);

    juce::Path pointer;
    pointer.addRoundedRectangle (-1.6f, -innerR + 3.0f, 3.2f, innerR * 0.48f, 1.4f);
    g.setColour (enabled ? accent : kMuted.withAlpha (0.28f));
    g.fillPath (pointer, juce::AffineTransform::rotation (angle).translated (centre.x, centre.y));
}

void VocalSamplerLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button,
                                                    const juce::Colour& bg, bool highlighted, bool down)
{
    const bool enabled = button.isEnabled();
    auto r = button.getLocalBounds().toFloat().reduced (0.5f);
    auto c = enabled ? bg : bg.withAlpha (0.35f);
    if (enabled && down) c = c.brighter (0.18f);
    else if (enabled && highlighted) c = c.brighter (0.08f);
    g.setColour (c);
    g.fillRoundedRectangle (r, 5.0f);
    g.setColour ((enabled && button.getToggleState()) ? kAmber.withAlpha (0.7f) : kPanelEdge.withAlpha (enabled ? 1.0f : 0.35f));
    g.drawRoundedRectangle (r, 5.0f, 1.0f);
}

// ==============================================================================
TNVocalSamplerEditor::TNVocalSamplerEditor (TNVocalSamplerProcessor& p)
    : AudioProcessorEditor (&p), processor (p)
{
    setLookAndFeel (&lnf);
    setSize (940, 614);

    freezeBtn.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff782128));
    freezeBtn.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
    freezeBtn.onClick = [this] { processor.requestFreeze (true); };
    addAndMakeVisible (freezeBtn);

    for (int i = 0; i < vocal::kNumFreezeSlots; ++i)
    {
        auto& b = slotBtns[(size_t) i];
        b.setButtonText ("S" + juce::String (i + 1));
        b.onClick = [this, i] {
            if (auto* param = processor.apvts.getParameter ("slot"))
                param->setValueNotifyingHost (param->convertTo0to1 ((float) i));
        };
        addAndMakeVisible (b);
    }

    playModeBox.addItemList ({ "Mode: Chromatic", "Mode: Slice (Gaps)" }, 1);
    addAndMakeVisible (playModeBox);
    playModeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (processor.apvts, "play_mode", playModeBox);

    pitchModeBox.addItemList ({ "Shift: Varispeed", "Shift: Vocal PSOLA", "Shift: Stretch (Pro)", "Shift: Granular" }, 1);
    addAndMakeVisible (pitchModeBox);
    pitchModeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (processor.apvts, "pitch_mode", pitchModeBox);

    algoBox.addItemList ({ "pYIN (Vocal)", "YIN-FFT (Fast)", "MPM (McLeod)",
                           "HPS (Harmonic)", "SpecACF (Cepstral)" }, 1);
    addAndMakeVisible (algoBox);
    algoAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (processor.apvts, "algo", algoBox);

    for (int i = 0; i < vocal::kMaxCandidates; ++i)
    {
        auto& rb = rankBtns[(size_t) i];
        rb.setButtonText ("#" + juce::String (i + 1) + " --");
        rb.onClick = [this, i] {
            if (auto* param = processor.apvts.getParameter ("pitch_rank"))
                param->setValueNotifyingHost (param->convertTo0to1 ((float) (i + 1)));
        };
        addAndMakeVisible (rb);
    }

    auto initKnob = [this] (juce::Slider& s, juce::Label& title, juce::Label& val,
                            const juce::String& name, juce::Colour accent) {
        s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        VocalSamplerLookAndFeel::setKnobAccent (s, accent);
        addAndMakeVisible (s);

        title.setText (name, juce::dontSendNotification);
        title.setJustificationType (juce::Justification::centred);
        title.setFont (juce::FontOptions (10.5f, juce::Font::bold));
        title.setColour (juce::Label::textColourId, kText);
        addAndMakeVisible (title);

        val.setJustificationType (juce::Justification::centred);
        val.setFont (juce::FontOptions (10.5f));
        val.setColour (juce::Label::textColourId, accent);
        addAndMakeVisible (val);
    };

    initKnob (startKnob,   startLbl,   startVal,   "START / SEEK", kAmber);
    initKnob (rankKnob,    rankLbl,    rankVal,    "PITCH RANK",   kTeal);
    initKnob (gateKnob,    gateLbl,    gateVal,    "GATE THRESH",  kCoral);
    initKnob (speedKnob,   speedLbl,   speedVal,   "SPEED",        kSky);
    initKnob (formantKnob, formantLbl, formantVal, "FORMANT",      kSky);
    initKnob (lenKnob,     lenLbl,     lenVal,     "LENGTH",       kAmber);
    initKnob (attKnob,     attLbl,     attVal,     "ATTACK",       kGreen);
    initKnob (relKnob,     relLbl,     relVal,     "RELEASE",      kGreen);
    initKnob (fineKnob,    fineLbl,    fineVal,    "FINE TUNE",    kTeal);
    initKnob (outGainKnob, outGainLbl, outGainVal, "OUT GAIN",     kAmber);

    initKnob (gSizeKnob,   gSizeLbl,   gSizeVal,   "GRAIN SIZE",   kPurple);
    initKnob (gDensKnob,   gDensLbl,   gDensVal,   "DENSITY",      kPurple);
    initKnob (gSprayKnob,  gSprayLbl,  gSprayVal,  "SPRAY",        kPurple);
    initKnob (gDetuneKnob, gDetuneLbl, gDetuneVal, "DETUNE",       kPurple);

    initKnob (octKnob,     octLbl,     octVal,     "OCTAVE",       kTeal);
    initKnob (inGainKnob,  inGainLbl,  inGainVal,  "IN GAIN",      kMuted);

    startAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "start", startKnob);
    rankAtt    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "pitch_rank", rankKnob);
    gateAtt    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "gate_db", gateKnob);
    speedAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "speed", speedKnob);
    formantAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "formant", formantKnob);
    lenAtt     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "length_s", lenKnob);
    attAtt     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "attack_ms", attKnob);
    relAtt     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "release_ms", relKnob);
    fineAtt    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "fine_cents", fineKnob);
    outGainAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "out_gain_db", outGainKnob);

    gSizeAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "grain_size", gSizeKnob);
    gDensAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "grain_density", gDensKnob);
    gSprayAtt  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "grain_spray", gSprayKnob);
    gDetuneAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "grain_detune", gDetuneKnob);

    octAtt     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "octave", octKnob);
    inGainAtt  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "in_gain_db", inGainKnob);

    for (auto* b : { &snapPitchBtn, &skipSilBtn, &snapOnsetBtn, &loopBtn, &monitorBtn })
    {
        b->setClickingTogglesState (true);
        addAndMakeVisible (*b);
    }
    snapPitchBtn.setColour (juce::TextButton::buttonOnColourId, kTeal.withAlpha (0.28f));
    snapPitchBtn.setColour (juce::TextButton::textColourOnId, kTeal);

    snapPitchAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "snap_pitch", snapPitchBtn);
    skipSilAtt   = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "skip_silence", skipSilBtn);
    snapOnsetAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "snap_onsets", snapOnsetBtn);
    loopAtt      = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "loop_mode", loopBtn);
    monitorAtt   = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "monitor", monitorBtn);

    auto makeExpBtn = [this] (const juce::String& label, vocal::AbletonTarget tgt, juce::Colour accent) {
        auto b = std::make_unique<DraggableExportButton> (
            label,
            [this, tgt] { processor.triggerAbletonExportAsync (tgt); },
            [this, tgt] () -> juce::File {
                auto r = processor.exportAbletonPresetSync (tgt, false);
                return r.ok ? r.advFile : juce::File();
            });
        b->setColour (juce::TextButton::buttonColourId, accent.withAlpha (0.20f));
        b->setColour (juce::TextButton::textColourOffId, accent);
        addAndMakeVisible (*b);
        return b;
    };
    toSimplerBtn    = makeExpBtn ("-> Simpler",    vocal::AbletonTarget::Simpler,    kAmber);
    toSamplerBtn    = makeExpBtn ("-> Sampler",    vocal::AbletonTarget::Sampler,    kTeal);
    toGranulatorBtn = makeExpBtn ("-> Granulator", vocal::AbletonTarget::Granulator, kPurple);

    startTimerHz (25);
    timerCallback();
}

TNVocalSamplerEditor::~TNVocalSamplerEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

juce::Rectangle<float> TNVocalSamplerEditor::getVisualizerRect() const
{
    return { 14.0f, 54.0f, (float) getWidth() - 28.0f, 202.0f };
}

void TNVocalSamplerEditor::updateSlotButtons()
{
    const int activeSlot = processor.getActiveSlotIndex();
    for (int i = 0; i < vocal::kNumFreezeSlots; ++i)
    {
        const bool sel = (i == activeSlot);
        const bool pop = processor.isSlotPopulated (i);
        auto& b = slotBtns[(size_t) i];
        b.setToggleState (sel, juce::dontSendNotification);
        b.setColour (juce::TextButton::buttonColourId,
                     sel ? kAmber.withAlpha (0.28f) : (pop ? juce::Colour (0xff193230) : kPanel));
        b.setColour (juce::TextButton::textColourOffId,
                     sel ? kAmber : (pop ? kTeal : kMuted));
    }
}

void TNVocalSamplerEditor::timerCallback()
{
    updateSlotButtons();

    const int playMode  = (int) std::lround (processor.apvts.getRawParameterValue ("play_mode")->load());
    const int pitchMode = (int) std::lround (processor.apvts.getRawParameterValue ("pitch_mode")->load());
    const bool isSlice    = (playMode == 1);
    const bool isVarispd  = (pitchMode == 0);
    const bool isStretch  = (pitchMode == 2);
    const bool isGranular = (pitchMode == 3);

    auto setKnobEnabled = [] (juce::Slider& s, juce::Label& title, juce::Label& val, bool on, juce::Colour accent) {
        s.setEnabled (on);
        title.setColour (juce::Label::textColourId, on ? kText : kMuted.withAlpha (0.35f));
        val.setColour (juce::Label::textColourId, on ? accent : kMuted.withAlpha (0.30f));
    };

    // Smart graying out per active mode!
    setKnobEnabled (startKnob,   startLbl,   startVal,   ! isSlice,    kAmber);
    setKnobEnabled (rankKnob,    rankLbl,    rankVal,    ! isSlice,    kTeal);
    setKnobEnabled (speedKnob,   speedLbl,   speedVal,   ! isVarispd,  kSky);
    setKnobEnabled (formantKnob, formantLbl, formantVal, isStretch,    kSky);

    setKnobEnabled (gSizeKnob,   gSizeLbl,   gSizeVal,   isGranular,   kPurple);
    setKnobEnabled (gDensKnob,   gDensLbl,   gDensVal,   isGranular,   kPurple);
    setKnobEnabled (gSprayKnob,  gSprayLbl,  gSprayVal,  isGranular,   kPurple);
    setKnobEnabled (gDetuneKnob, gDetuneLbl, gDetuneVal, isGranular,   kPurple);

    skipSilBtn.setEnabled (! isSlice);
    snapOnsetBtn.setEnabled (! isSlice);

    const float startPct = processor.apvts.getRawParameterValue ("start")->load();
    const int rank       = std::clamp ((int) std::lround (processor.apvts.getRawParameterValue ("pitch_rank")->load()), 1, vocal::kMaxCandidates);
    const float gateDb   = processor.apvts.getRawParameterValue ("gate_db")->load();
    const float speed    = processor.apvts.getRawParameterValue ("speed")->load();
    const float formant  = processor.apvts.getRawParameterValue ("formant")->load();
    const float lenS     = processor.apvts.getRawParameterValue ("length_s")->load();
    const float attMs    = processor.apvts.getRawParameterValue ("attack_ms")->load();
    const float relMs    = processor.apvts.getRawParameterValue ("release_ms")->load();
    const int oct        = (int) std::lround (processor.apvts.getRawParameterValue ("octave")->load());
    const float fineCt   = processor.apvts.getRawParameterValue ("fine_cents")->load();
    const float inDb     = processor.apvts.getRawParameterValue ("in_gain_db")->load();
    const float outDb    = processor.apvts.getRawParameterValue ("out_gain_db")->load();

    const float gSize  = processor.apvts.getRawParameterValue ("grain_size")->load();
    const float gDens  = processor.apvts.getRawParameterValue ("grain_density")->load();
    const float gSpray = processor.apvts.getRawParameterValue ("grain_spray")->load();
    const float gDet   = processor.apvts.getRawParameterValue ("grain_detune")->load();

    startVal.setText   (juce::String (startPct, 1) + "%", juce::dontSendNotification);
    rankVal.setText    ("#" + juce::String (rank) + " (" + vocal::midiNoteName (processor.getActiveRootMidiInt()) + ")", juce::dontSendNotification);
    gateVal.setText    (juce::String (gateDb, 1) + " dB", juce::dontSendNotification);
    speedVal.setText   (speed < 0.01f ? "FREEZE" : (juce::String (speed, 2) + "x"), juce::dontSendNotification);
    formantVal.setText ((formant > 0 ? "+" : "") + juce::String (formant, 1) + " st", juce::dontSendNotification);
    lenVal.setText     (lenS < 1.0f ? (juce::String ((int) std::lround (lenS * 1000.0f)) + " ms") : (juce::String (lenS, 2) + " s"), juce::dontSendNotification);
    attVal.setText     (juce::String ((int) std::lround (attMs)) + " ms", juce::dontSendNotification);
    relVal.setText     (juce::String ((int) std::lround (relMs)) + " ms", juce::dontSendNotification);
    octVal.setText     ((oct > 0 ? "+" : "") + juce::String (oct) + " oct", juce::dontSendNotification);
    fineVal.setText    ((fineCt > 0 ? "+" : "") + juce::String (fineCt, 1) + " ct", juce::dontSendNotification);
    inGainVal.setText  ((inDb > 0 ? "+" : "") + juce::String (inDb, 1) + " dB", juce::dontSendNotification);
    outGainVal.setText ((outDb > 0 ? "+" : "") + juce::String (outDb, 1) + " dB", juce::dontSendNotification);

    gSizeVal.setText   (juce::String ((int) std::lround (gSize)) + " ms", juce::dontSendNotification);
    gDensVal.setText   (juce::String (gDens, 1) + "x", juce::dontSendNotification);
    gSprayVal.setText  (juce::String ((int) std::lround (gSpray)) + " ms", juce::dontSendNotification);
    gDetuneVal.setText (juce::String (gDet, 1) + " ct", juce::dontSendNotification);

    const auto cands = processor.getRootCandidates();
    for (int i = 0; i < vocal::kMaxCandidates; ++i)
    {
        auto& rb = rankBtns[(size_t) i];
        rb.setEnabled (! isSlice);
        const auto& c = cands[(size_t) i];
        const int pct = (int) std::lround (c.score * 100.0f);
        rb.setButtonText ("#" + juce::String (i + 1) + "  " + c.label + " (" + juce::String (c.midiNote) + ")  " + juce::String (pct) + "%");
        const bool isChosen = (! isSlice && (i + 1) == rank);
        rb.setToggleState (isChosen, juce::dontSendNotification);
        rb.setColour (juce::TextButton::buttonColourId, isChosen ? kTeal.withAlpha (0.25f) : kPanelDark);
        rb.setColour (juce::TextButton::textColourOffId, isChosen ? kTeal : kMuted);
    }

    const bool hasBuf = processor.getActiveFrozenBuffer() != nullptr;
    if (toSimplerBtn)    toSimplerBtn->setEnabled (hasBuf);
    if (toSamplerBtn)    toSamplerBtn->setEnabled (hasBuf);
    if (toGranulatorBtn) toGranulatorBtn->setEnabled (hasBuf);

    repaint();
}

void TNVocalSamplerEditor::handleVisualizerPointer (const juce::MouseEvent& e)
{
    const int playMode = (int) std::lround (processor.apvts.getRawParameterValue ("play_mode")->load());
    if (playMode == 1) return; // Slice mode plays directly by key
    const auto r = getVisualizerRect();
    if (! r.contains (e.position)) return;
    const float frac = std::clamp ((e.position.x - r.getX()) / r.getWidth(), 0.0f, 1.0f);
    processor.seekToBufferFraction (frac);
}

void TNVocalSamplerEditor::mouseDown (const juce::MouseEvent& e) { handleVisualizerPointer (e); }
void TNVocalSamplerEditor::mouseDrag (const juce::MouseEvent& e) { handleVisualizerPointer (e); }

void TNVocalSamplerEditor::paint (juce::Graphics& g)
{
    g.fillAll (kBg);

    const int playMode  = (int) std::lround (processor.apvts.getRawParameterValue ("play_mode")->load());
    const int pitchMode = (int) std::lround (processor.apvts.getRawParameterValue ("pitch_mode")->load());
    const bool isSlice    = (playMode == 1);
    const bool isGranular = (pitchMode == 3);

    // Header
    auto header = getLocalBounds().removeFromTop (44);
    g.setColour (kPanel);
    g.fillRect (header);
    g.setColour (kPanelEdge);
    g.drawHorizontalLine (header.getBottom() - 1, 0.0f, (float) getWidth());

    g.setColour (kAmber);
    g.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    g.drawText ("TN VOCAL SAMPLER", 14, 6, 170, 18, juce::Justification::left);

    const float recSec = processor.getRecordedSeconds();
    const float inDb = processor.getInputMeterDb();
    const bool gateOpen = processor.getLiveGateOpen();
    const float liveMidi = processor.getLiveDetectedMidi();

    g.setColour (gateOpen ? kCoral : kCoral.withAlpha (0.45f));
    g.fillEllipse (15.0f, 26.0f, 7.5f, 7.5f);

    g.setColour (kMuted);
    g.setFont (juce::FontOptions (10.0f));
    juce::String liveTxt = "REC " + juce::String (recSec, 1) + "s | " + juce::String ((int) std::lround (inDb)) + "dB";
    if (liveMidi > 20.0f) liveTxt += " | " + vocal::midiNoteName ((int) std::lround (liveMidi));
    g.drawText (liveTxt, 26, 23, 175, 14, juce::Justification::left);

    // Dual-Layer Visualizer
    const auto vr = getVisualizerRect();
    g.setColour (kPanelDark);
    g.fillRoundedRectangle (vr, 8.0f);
    g.setColour (kPanelEdge);
    g.drawRoundedRectangle (vr, 8.0f, 1.0f);

    constexpr float kMinMidiPlot = 36.0f;
    constexpr float kMaxMidiPlot = 86.0f;
    auto midiToY = [&] (float m) -> float {
        const float norm = std::clamp ((m - kMinMidiPlot) / (kMaxMidiPlot - kMinMidiPlot), 0.0f, 1.0f);
        return vr.getBottom() - 14.0f - norm * (vr.getHeight() - 36.0f);
    };

    for (int octMidi : { 36, 48, 60, 72, 84 })
    {
        const float y = midiToY ((float) octMidi);
        g.setColour (kPanelEdge.withAlpha (0.35f));
        g.drawHorizontalLine ((int) std::lround (y), vr.getX() + 30.0f, vr.getRight() - 4.0f);
        g.setColour (kMuted.withAlpha (0.65f));
        g.setFont (juce::FontOptions (9.5f));
        g.drawText (vocal::midiNoteName (octMidi), (int) vr.getX() + 4, (int) y - 6, 26, 12, juce::Justification::left);
    }

    auto fb = processor.getActiveFrozenBuffer();
    if (! fb || ! fb->valid || fb->frames.empty())
    {
        g.setColour (kMuted);
        g.setFont (juce::FontOptions (13.0f));
        g.drawText ("Sing or feed audio into Input — rolling 30s buffer is always recording.\nPress FREEZE to capture into Slot 1–4 and play on MIDI (Chromatic or Slice by Gaps)!",
                    vr.reduced (40.0f, 10.0f), juce::Justification::centred);
    }
    else
    {
        const int nFrames = (int) fb->frames.size();
        const float plotX = vr.getX() + 30.0f;
        const float plotW = vr.getWidth() - 36.0f;
        const float midY  = vr.getCentreY() + 6.0f;
        const float waveHalfH = vr.getHeight() * 0.36f;

        auto frameToX = [&] (int fi) -> float {
            return plotX + ((float) fi / (float) std::max (1, nFrames - 1)) * plotW;
        };

        const int lastSlice = processor.getLastTriggeredSlice();

        // 1. Active non-silent vocal segments (+ Slice Mode MIDI key badges!)
        for (int si = 0; si < (int) fb->activeSegments.size(); ++si)
        {
            const auto& seg = fb->activeSegments[(size_t) si];
            const float x0 = frameToX (seg.startFrame);
            const float x1 = frameToX (std::min (nFrames - 1, seg.endFrame));
            const float sw = std::max (2.0f, x1 - x0);
            const bool activeSlice = (isSlice && si == lastSlice);

            g.setColour (activeSlice ? kAmber.withAlpha (0.16f) : kTeal.withAlpha (0.07f));
            g.fillRect (x0, vr.getY() + 2.0f, sw, vr.getHeight() - 4.0f);

            if (isSlice)
            {
                // Draw slice key header bar (C3, C#3, D3...)
                g.setColour (activeSlice ? kAmber : kTeal.withAlpha (0.75f));
                g.fillRoundedRectangle (x0 + 1.0f, vr.getY() + 4.0f, std::min (sw - 2.0f, 34.0f), 16.0f, 3.0f);
                g.setColour (kBg);
                g.setFont (juce::FontOptions (9.5f, juce::Font::bold));
                g.drawText (vocal::midiNoteName (seg.assignedMidiKey), (int) x0 + 2, (int) vr.getY() + 5, 32, 14, juce::Justification::centred);
                g.setColour (kTeal.withAlpha (0.45f));
                g.drawVerticalLine ((int) std::lround (x0), vr.getY() + 4.0f, vr.getBottom() - 4.0f);
            }
        }

        // 2. Waveform bars
        const int step = std::max (1, nFrames / 440);
        for (int i = 0; i < nFrames; i += step)
        {
            float pk = 0.0f;
            bool gated = false;
            for (int k = i; k < std::min (nFrames, i + step); ++k)
            {
                pk = std::max (pk, fb->frames[(size_t) k].peak);
                if (fb->frames[(size_t) k].gateOpen) gated = true;
            }
            const float x = frameToX (i);
            const float h = std::max (1.5f, std::clamp (pk, 0.0f, 1.0f) * waveHalfH);
            g.setColour (gated ? kTeal.withAlpha (0.42f) : kMuted.withAlpha (0.15f));
            g.drawVerticalLine ((int) std::lround (x), midY - h, midY + h);
        }

        // 3. Onset markers
        g.setColour (kCoral.withAlpha (0.50f));
        for (int of : fb->onsetFrames)
            g.drawVerticalLine ((int) std::lround (frameToX (of)), vr.getY() + 20.0f, vr.getBottom() - 6.0f);

        // 4. Detected Pitch Contour
        juce::Path pitchPath;
        bool inStroke = false;
        float prevM = 0.0f;
        int labelCooldown = 0;
        int lastLabeledNote = -1;

        for (int i = 0; i < nFrames; ++i)
        {
            const auto& f = fb->frames[(size_t) i];
            if (f.voiced && f.bestMidi >= kMinMidiPlot && f.bestMidi <= kMaxMidiPlot)
            {
                const float x = frameToX (i);
                const float y = midiToY (f.bestMidi);
                if (! inStroke || std::abs (f.bestMidi - prevM) > 3.0f)
                {
                    pitchPath.startNewSubPath (x, y);
                    inStroke = true;
                }
                else
                {
                    pitchPath.lineTo (x, y);
                }
                prevM = f.bestMidi;

                const int rounded = (int) std::lround (f.bestMidi);
                if (labelCooldown <= 0 && (rounded != lastLabeledNote || f.isOnset))
                {
                    g.setColour (kAmber);
                    g.setFont (juce::FontOptions (9.5f, juce::Font::bold));
                    g.drawText (vocal::midiNoteName (rounded), (int) x + 2, (int) y - 13, 28, 12, juce::Justification::left);
                    lastLabeledNote = rounded;
                    labelCooldown = 18;
                }
            }
            else
            {
                inStroke = false;
            }
            if (labelCooldown > 0) labelCooldown--;
        }
        g.setColour (kAmber);
        g.strokePath (pitchPath, juce::PathStrokeType (2.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // 5. Start cursor & length window (Chromatic mode)
        if (! isSlice)
        {
            const int startFrame = processor.getCurrentStartFrame();
            const float startX = frameToX (startFrame);
            const float lenS = processor.apvts.getRawParameterValue ("length_s")->load();
            const float bufSec = (float) fb->numSamples / (float) std::max (8000.0, fb->sampleRate);
            const float winW = (bufSec > 0.01f) ? (std::clamp (lenS / bufSec, 0.0f, 1.0f) * plotW) : 0.0f;

            g.setColour (kAmber.withAlpha (0.09f));
            g.fillRect (startX, vr.getY() + 2.0f, std::min (winW, plotX + plotW - startX), vr.getHeight() - 4.0f);

            g.setColour (juce::Colours::white);
            g.fillRect (startX - 1.2f, vr.getY() + 2.0f, 2.4f, vr.getHeight() - 4.0f);
        }

        // 6. Live polyphonic voice playheads
        const auto vt = processor.getVoiceTelemetry();
        for (float np : vt.normPos)
        {
            if (np >= 0.0f && np <= 1.0f)
            {
                const float vx = plotX + np * plotW;
                g.setColour (kGreen);
                g.fillRect (vx - 1.0f, vr.getY() + 4.0f, 2.0f, vr.getHeight() - 8.0f);
            }
        }

        const float bufSec = (float) fb->numSamples / (float) std::max (8000.0, fb->sampleRate);
        g.setColour (kMuted);
        g.setFont (juce::FontOptions (10.0f));
        const juce::String info = isSlice
            ? (juce::String ((int) fb->activeSegments.size()) + " slices mapped from C3 upward  |  Snap Pitch corrects out-of-tune notes")
            : (juce::String (bufSec, 1) + "s frozen  |  " + juce::String ((int) fb->activeSegments.size()) + " phrases  |  Click/drag to seek");
        g.drawText (info, vr.reduced (10.0f, 4.0f), juce::Justification::bottomRight);
    }

    // Main Sampler Deck Card (Row 1)
    auto deck1 = juce::Rectangle<float> (14.0f, 298.0f, (float) getWidth() - 28.0f, 114.0f);
    g.setColour (kPanel);
    g.fillRoundedRectangle (deck1, 8.0f);
    g.setColour (kPanelEdge);
    g.drawRoundedRectangle (deck1, 8.0f, 1.0f);

    // Bottom Left: Dedicated Granular Texture Card (grayed out when not Granular!)
    auto granCard = juce::Rectangle<float> (14.0f, 422.0f, 392.0f, 130.0f);
    g.setColour (isGranular ? kPanel : kPanelDark);
    g.fillRoundedRectangle (granCard, 8.0f);
    g.setColour (isGranular ? kPurple.withAlpha (0.65f) : kPanelEdge.withAlpha (0.45f));
    g.drawRoundedRectangle (granCard, 8.0f, 1.2f);

    g.setFont (juce::FontOptions (10.5f, juce::Font::bold));
    g.setColour (isGranular ? kPurple : kMuted.withAlpha (0.40f));
    g.drawText ("GRANULAR TEXTURE", (int) granCard.getX() + 12, (int) granCard.getY() + 6, 160, 14, juce::Justification::left);
    if (! isGranular)
    {
        g.setFont (juce::FontOptions (10.0f));
        g.setColour (kMuted.withAlpha (0.45f));
        g.drawText ("(Select Shift: Granular to enable)", (int) granCard.getX() + 170, (int) granCard.getY() + 6, 210, 14, juce::Justification::right);
    }

    // Bottom Right: Pitch Correction, Tuning & Mode Toggles Card
    auto utilCard = juce::Rectangle<float> (416.0f, 422.0f, (float) getWidth() - 430.0f, 130.0f);
    g.setColour (kPanel);
    g.fillRoundedRectangle (utilCard, 8.0f);
    g.setColour (kPanelEdge);
    g.drawRoundedRectangle (utilCard, 8.0f, 1.0f);

    // Bottom Ableton Live Send / Export Bar (y = 562 .. 602)
    auto expBar = juce::Rectangle<float> (14.0f, 562.0f, (float) getWidth() - 28.0f, 40.0f);
    g.setColour (kPanelDark);
    g.fillRoundedRectangle (expBar, 7.0f);
    g.setColour (kPanelEdge);
    g.drawRoundedRectangle (expBar, 7.0f, 1.0f);

    g.setColour (kMuted);
    g.setFont (juce::FontOptions (10.5f, juce::Font::bold));
    g.drawText ("SEND TO LIVE:", 24, 574, 92, 16, juce::Justification::left);

    g.setColour (kText.withAlpha (0.85f));
    g.setFont (juce::FontOptions (11.0f));
    g.drawText (processor.getExportStatusText(), 454, 574, 464, 16, juce::Justification::right);
}

void TNVocalSamplerEditor::resized()
{
    // Header controls
    freezeBtn.setBounds (206, 9, 68, 26);

    for (int i = 0; i < vocal::kNumFreezeSlots; ++i)
        slotBtns[(size_t) i].setBounds (280 + i * 38, 10, 34, 24);

    playModeBox.setBounds  (438, 10, 148, 24);
    pitchModeBox.setBounds (592, 10, 164, 24);
    algoBox.setBounds      (762, 10, 164, 24);

    // Top-5 Plausible Root Note pills (y = 264..290)
    const int pillW = 176;
    const int pillGap = 8;
    for (int i = 0; i < vocal::kMaxCandidates; ++i)
        rankBtns[(size_t) i].setBounds (14 + i * (pillW + pillGap), 264, pillW, 26);

    // Row 1: 10 main knobs cleanly distributed across 912px deck
    const int colW = 89;
    const int startX = 24;
    const int knobTop = 306;

    auto placeKnob = [&] (int x, int y, int w, juce::Slider& s, juce::Label& title, juce::Label& val) {
        title.setBounds (x, y, w, 14);
        s.setBounds     (x + (w - 60) / 2, y + 16, 60, 60);
        val.setBounds   (x, y + 78, w, 16);
    };

    placeKnob (startX + 0 * colW, knobTop, colW, startKnob,   startLbl,   startVal);
    placeKnob (startX + 1 * colW, knobTop, colW, rankKnob,    rankLbl,    rankVal);
    placeKnob (startX + 2 * colW, knobTop, colW, gateKnob,    gateLbl,    gateVal);
    placeKnob (startX + 3 * colW, knobTop, colW, speedKnob,   speedLbl,   speedVal);
    placeKnob (startX + 4 * colW, knobTop, colW, formantKnob, formantLbl, formantVal);
    placeKnob (startX + 5 * colW, knobTop, colW, lenKnob,     lenLbl,     lenVal);
    placeKnob (startX + 6 * colW, knobTop, colW, attKnob,     attLbl,     attVal);
    placeKnob (startX + 7 * colW, knobTop, colW, relKnob,     relLbl,     relVal);
    placeKnob (startX + 8 * colW, knobTop, colW, fineKnob,    fineLbl,    fineVal);
    placeKnob (startX + 9 * colW, knobTop, colW, outGainKnob, outGainLbl, outGainVal);

    // Row 2 Left: 4 Granular knobs inside granCard (x = 14..406, y = 422..552)
    const int gTop = 446;
    const int gColW = 92;
    placeKnob (26 + 0 * gColW, gTop, gColW, gSizeKnob,   gSizeLbl,   gSizeVal);
    placeKnob (26 + 1 * gColW, gTop, gColW, gDensKnob,   gDensLbl,   gDensVal);
    placeKnob (26 + 2 * gColW, gTop, gColW, gSprayKnob,  gSprayLbl,  gSprayVal);
    placeKnob (26 + 3 * gColW, gTop, gColW, gDetuneKnob, gDetuneLbl, gDetuneVal);

    // Row 2 Right: Octave & In Gain knobs + 5 Mode Toggles (x = 416..926, y = 422..552)
    placeKnob (430, 440, 86, octKnob,    octLbl,    octVal);
    placeKnob (520, 440, 86, inGainKnob, inGainLbl, inGainVal);

    // Toggle pills grid on far right
    snapPitchBtn.setBounds (620, 442, 140, 30);
    loopBtn.setBounds      (768, 442, 140, 30);
    skipSilBtn.setBounds   (620, 480, 140, 26);
    snapOnsetBtn.setBounds (768, 480, 140, 26);
    monitorBtn.setBounds   (620, 514, 288, 24);

    // Bottom Ableton Live Send / Drag-Export Buttons
    if (toSimplerBtn)    toSimplerBtn->setBounds    (118, 569, 102, 26);
    if (toSamplerBtn)    toSamplerBtn->setBounds    (228, 569, 102, 26);
    if (toGranulatorBtn) toGranulatorBtn->setBounds (338, 569, 108, 26);
}
