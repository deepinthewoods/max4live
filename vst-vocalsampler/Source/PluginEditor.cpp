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
    const auto bounds = juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height).reduced (4.0f);
    const float radius = std::min (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto centre = bounds.getCentre();
    const float angle = startAngle + sliderPos * (endAngle - startAngle);

    juce::Colour accent = kAmber;
    if (slider.getProperties().contains ("tnAccent"))
        accent = juce::Colour ((juce::uint32) (int) slider.getProperties()["tnAccent"]);

    juce::Path bgArc;
    bgArc.addCentredArc (centre.x, centre.y, radius - 2.5f, radius - 2.5f, 0.0f, startAngle, endAngle, true);
    g.setColour (kPanelEdge);
    g.strokePath (bgArc, juce::PathStrokeType (3.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    juce::Path valArc;
    valArc.addCentredArc (centre.x, centre.y, radius - 2.5f, radius - 2.5f, 0.0f, startAngle, angle, true);
    g.setColour (accent.withAlpha (0.95f));
    g.strokePath (valArc, juce::PathStrokeType (3.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const float innerR = radius * 0.72f;
    g.setColour (juce::Colour (0xff202633));
    g.fillEllipse (centre.x - innerR, centre.y - innerR, innerR * 2.0f, innerR * 2.0f);
    g.setColour (kPanelEdge.brighter (0.15f));
    g.drawEllipse (centre.x - innerR, centre.y - innerR, innerR * 2.0f, innerR * 2.0f, 1.1f);

    juce::Path pointer;
    pointer.addRoundedRectangle (-1.6f, -innerR + 3.0f, 3.2f, innerR * 0.48f, 1.4f);
    g.setColour (accent);
    g.fillPath (pointer, juce::AffineTransform::rotation (angle).translated (centre.x, centre.y));
}

void VocalSamplerLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button,
                                                    const juce::Colour& bg, bool highlighted, bool down)
{
    auto r = button.getLocalBounds().toFloat().reduced (0.5f);
    auto c = bg;
    if (down) c = c.brighter (0.18f);
    else if (highlighted) c = c.brighter (0.08f);
    g.setColour (c);
    g.fillRoundedRectangle (r, 5.0f);
    g.setColour (button.getToggleState() ? kAmber.withAlpha (0.7f) : kPanelEdge);
    g.drawRoundedRectangle (r, 5.0f, 1.0f);
}

// ==============================================================================
TNVocalSamplerEditor::TNVocalSamplerEditor (TNVocalSamplerProcessor& p)
    : AudioProcessorEditor (&p), processor (p)
{
    setLookAndFeel (&lnf);
    setSize (880, 476);

    freezeBtn.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff782128));
    freezeBtn.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
    freezeBtn.onClick = [this] { processor.requestFreeze (true); };
    addAndMakeVisible (freezeBtn);

    for (int i = 0; i < vocal::kNumFreezeSlots; ++i)
    {
        auto& b = slotBtns[(size_t) i];
        b.setButtonText ("Slot " + juce::String (i + 1));
        b.onClick = [this, i] {
            if (auto* param = processor.apvts.getParameter ("slot"))
                param->setValueNotifyingHost (param->convertTo0to1 ((float) i));
        };
        addAndMakeVisible (b);
    }

    algoBox.addItemList ({ "pYIN (Vocal)", "YIN-FFT (Fast)", "MPM (McLeod)",
                           "HPS (Harmonic)", "SpecACF (Cepstral)" }, 1);
    addAndMakeVisible (algoBox);
    algoAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (processor.apvts, "algo", algoBox);

    monitorBtn.setClickingTogglesState (true);
    addAndMakeVisible (monitorBtn);
    monitorAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "monitor", monitorBtn);

    // Top-5 Plausible Root Note clickable pills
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
    initKnob (lenKnob,     lenLbl,     lenVal,     "LENGTH",       kSky);
    initKnob (attKnob,     attLbl,     attVal,     "ATTACK",       kGreen);
    initKnob (relKnob,     relLbl,     relVal,     "RELEASE",      kGreen);
    initKnob (octKnob,     octLbl,     octVal,     "OCTAVE",       kTeal);
    initKnob (fineKnob,    fineLbl,    fineVal,    "FINE TUNE",    kTeal);
    initKnob (inGainKnob,  inGainLbl,  inGainVal,  "IN GAIN",      kMuted);
    initKnob (outGainKnob, outGainLbl, outGainVal, "OUT GAIN",     kAmber);

    startAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "start", startKnob);
    rankAtt    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "pitch_rank", rankKnob);
    gateAtt    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "gate_db", gateKnob);
    lenAtt     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "length_s", lenKnob);
    attAtt     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "attack_ms", attKnob);
    relAtt     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "release_ms", relKnob);
    octAtt     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "octave", octKnob);
    fineAtt    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "fine_cents", fineKnob);
    inGainAtt  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "in_gain_db", inGainKnob);
    outGainAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, "out_gain_db", outGainKnob);

    for (auto* b : { &skipSilBtn, &snapOnsetBtn, &autoTuneBtn, &loopBtn })
    {
        b->setClickingTogglesState (true);
        addAndMakeVisible (*b);
    }

    skipSilAtt   = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "skip_silence", skipSilBtn);
    snapOnsetAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "snap_onsets", snapOnsetBtn);
    autoTuneAtt  = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "auto_tune", autoTuneBtn);
    loopAtt      = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.apvts, "loop_mode", loopBtn);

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
    return { 14.0f, 54.0f, (float) getWidth() - 28.0f, 212.0f };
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

    const float startPct = processor.apvts.getRawParameterValue ("start")->load();
    const int rank       = std::clamp ((int) std::lround (processor.apvts.getRawParameterValue ("pitch_rank")->load()), 1, vocal::kMaxCandidates);
    const float gateDb   = processor.apvts.getRawParameterValue ("gate_db")->load();
    const float lenS     = processor.apvts.getRawParameterValue ("length_s")->load();
    const float attMs    = processor.apvts.getRawParameterValue ("attack_ms")->load();
    const float relMs    = processor.apvts.getRawParameterValue ("release_ms")->load();
    const int oct        = (int) std::lround (processor.apvts.getRawParameterValue ("octave")->load());
    const float fineCt   = processor.apvts.getRawParameterValue ("fine_cents")->load();
    const float inDb     = processor.apvts.getRawParameterValue ("in_gain_db")->load();
    const float outDb    = processor.apvts.getRawParameterValue ("out_gain_db")->load();

    startVal.setText   (juce::String (startPct, 1) + "%", juce::dontSendNotification);
    rankVal.setText    ("#" + juce::String (rank) + " (" + vocal::midiNoteName (processor.getActiveRootMidiInt()) + ")", juce::dontSendNotification);
    gateVal.setText    (juce::String (gateDb, 1) + " dB", juce::dontSendNotification);
    lenVal.setText     (lenS < 1.0f ? (juce::String ((int) std::lround (lenS * 1000.0f)) + " ms") : (juce::String (lenS, 2) + " s"), juce::dontSendNotification);
    attVal.setText     (juce::String ((int) std::lround (attMs)) + " ms", juce::dontSendNotification);
    relVal.setText     (juce::String ((int) std::lround (relMs)) + " ms", juce::dontSendNotification);
    octVal.setText     ((oct > 0 ? "+" : "") + juce::String (oct) + " oct", juce::dontSendNotification);
    fineVal.setText    ((fineCt > 0 ? "+" : "") + juce::String (fineCt, 1) + " ct", juce::dontSendNotification);
    inGainVal.setText  ((inDb > 0 ? "+" : "") + juce::String (inDb, 1) + " dB", juce::dontSendNotification);
    outGainVal.setText ((outDb > 0 ? "+" : "") + juce::String (outDb, 1) + " dB", juce::dontSendNotification);

    // Update Top-5 plausible root note pills
    const auto cands = processor.getRootCandidates();
    for (int i = 0; i < vocal::kMaxCandidates; ++i)
    {
        auto& rb = rankBtns[(size_t) i];
        const auto& c = cands[(size_t) i];
        const int pct = (int) std::lround (c.score * 100.0f);
        rb.setButtonText ("#" + juce::String (i + 1) + "  " + c.label + " (" + juce::String (c.midiNote) + ")  " + juce::String (pct) + "%");
        const bool isChosen = ((i + 1) == rank);
        rb.setToggleState (isChosen, juce::dontSendNotification);
        rb.setColour (juce::TextButton::buttonColourId, isChosen ? kTeal.withAlpha (0.25f) : kPanelDark);
        rb.setColour (juce::TextButton::textColourOffId, isChosen ? kTeal : kMuted);
    }

    repaint();
}

void TNVocalSamplerEditor::handleVisualizerPointer (const juce::MouseEvent& e)
{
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

    // Header
    auto header = getLocalBounds().removeFromTop (44);
    g.setColour (kPanel);
    g.fillRect (header);
    g.setColour (kPanelEdge);
    g.drawHorizontalLine (header.getBottom() - 1, 0.0f, (float) getWidth());

    g.setColour (kAmber);
    g.setFont (juce::FontOptions (15.5f, juce::Font::bold));
    g.drawText ("TN VOCAL SAMPLER", 14, 6, 178, 18, juce::Justification::left);

    // Live rolling recording status + input level dot
    const float recSec = processor.getRecordedSeconds();
    const float inDb = processor.getInputMeterDb();
    const bool gateOpen = processor.getLiveGateOpen();
    const float liveMidi = processor.getLiveDetectedMidi();

    g.setColour (gateOpen ? kCoral : kCoral.withAlpha (0.45f));
    g.fillEllipse (16.0f, 26.0f, 8.0f, 8.0f);

    g.setColour (kMuted);
    g.setFont (juce::FontOptions (10.5f));
    juce::String liveTxt = "REC " + juce::String (recSec, 1) + "s / 30s  |  "
                         + juce::String ((int) std::lround (inDb)) + " dB";
    if (liveMidi > 20.0f)
        liveTxt += "  |  " + vocal::midiNoteName ((int) std::lround (liveMidi));
    g.drawText (liveTxt, 29, 23, 225, 14, juce::Justification::left);

    // =========================================================================
    // Dual-Layer Visualizer: Waveform + Gate + Onsets + Pitch Melody Contour!
    // =========================================================================
    const auto vr = getVisualizerRect();
    g.setColour (kPanelDark);
    g.fillRoundedRectangle (vr, 8.0f);
    g.setColour (kPanelEdge);
    g.drawRoundedRectangle (vr, 8.0f, 1.0f);

    // Pitch grid lines (C2=36, C3=48, C4=60, C5=72, C6=84)
    constexpr float kMinMidiPlot = 36.0f;
    constexpr float kMaxMidiPlot = 86.0f;
    auto midiToY = [&] (float m) -> float {
        const float norm = std::clamp ((m - kMinMidiPlot) / (kMaxMidiPlot - kMinMidiPlot), 0.0f, 1.0f);
        return vr.getBottom() - 14.0f - norm * (vr.getHeight() - 28.0f);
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
        g.drawText ("Sing or feed audio into Input — rolling 30s buffer is always recording.\nPress FREEZE to capture into Slot 1–4 and play chromatically on MIDI!",
                    vr.reduced (40.0f, 10.0f), juce::Justification::centred);
    }
    else
    {
        const int nFrames = (int) fb->frames.size();
        const float plotX = vr.getX() + 30.0f;
        const float plotW = vr.getWidth() - 36.0f;
        const float midY  = vr.getCentreY();
        const float waveHalfH = vr.getHeight() * 0.40f;

        auto frameToX = [&] (int fi) -> float {
            return plotX + ((float) fi / (float) std::max (1, nFrames - 1)) * plotW;
        };

        // 1. Highlight active (non-silent) voiced segments
        for (const auto& seg : fb->activeSegments)
        {
            const float x0 = frameToX (seg.startFrame);
            const float x1 = frameToX (std::min (nFrames - 1, seg.endFrame));
            g.setColour (kTeal.withAlpha (0.06f));
            g.fillRect (x0, vr.getY() + 2.0f, std::max (2.0f, x1 - x0), vr.getHeight() - 4.0f);
        }

        // 2. Waveform bars (dim in silence, bright teal in gated segments!)
        const int step = std::max (1, nFrames / 420);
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
            g.setColour (gated ? kTeal.withAlpha (0.42f) : kMuted.withAlpha (0.16f));
            g.drawVerticalLine ((int) std::lround (x), midY - h, midY + h);
        }

        // 3. Onset vertical markers
        g.setColour (kCoral.withAlpha (0.55f));
        for (int of : fb->onsetFrames)
        {
            const float x = frameToX (of);
            g.drawVerticalLine ((int) std::lround (x), vr.getY() + 6.0f, vr.getBottom() - 6.0f);
        }

        // 4. Detected Sung Note Pitch Contour (glowing amber piano-roll curve + note labels!)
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

                // Place crisp note tag at start of new stable notes
                const int rounded = (int) std::lround (f.bestMidi);
                if (labelCooldown <= 0 && (rounded != lastLabeledNote || f.isOnset))
                {
                    g.setColour (kAmber);
                    g.setFont (juce::FontOptions (10.0f, juce::Font::bold));
                    g.drawText (vocal::midiNoteName (rounded), (int) x + 2, (int) y - 14, 30, 12, juce::Justification::left);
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
        g.strokePath (pitchPath, juce::PathStrokeType (2.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // 5. Active playback window shade (Start .. Start + Length)
        const int startFrame = processor.getCurrentStartFrame();
        const float startX = frameToX (startFrame);
        const float lenS = processor.apvts.getRawParameterValue ("length_s")->load();
        const float bufSec = (float) fb->numSamples / (float) std::max (8000.0, fb->sampleRate);
        const float winW = (bufSec > 0.01f) ? (std::clamp (lenS / bufSec, 0.0f, 1.0f) * plotW) : 0.0f;

        g.setColour (kAmber.withAlpha (0.09f));
        g.fillRect (startX, vr.getY() + 2.0f, std::min (winW, plotX + plotW - startX), vr.getHeight() - 4.0f);

        // Start cursor line
        g.setColour (juce::Colours::white);
        g.fillRect (startX - 1.2f, vr.getY() + 2.0f, 2.4f, vr.getHeight() - 4.0f);

        // 6. Live polyphonic voice playheads (bright green!)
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

        // Info badge top-right of visualizer
        g.setColour (kMuted);
        g.setFont (juce::FontOptions (10.5f));
        g.drawText (juce::String (bufSec, 1) + "s frozen  |  "
                        + juce::String ((int) fb->activeSegments.size()) + " phrases  |  "
                        + juce::String ((int) fb->onsetFrames.size()) + " onsets  |  Click/drag to seek",
                    vr.reduced (10.0f, 4.0f), juce::Justification::topRight);
    }

    // Bottom knob deck card
    auto deck = juce::Rectangle<float> (14.0f, 308.0f, (float) getWidth() - 28.0f, 154.0f);
    g.setColour (kPanel);
    g.fillRoundedRectangle (deck, 8.0f);
    g.setColour (kPanelEdge);
    g.drawRoundedRectangle (deck, 8.0f, 1.0f);
}

void TNVocalSamplerEditor::resized()
{
    // Header controls
    freezeBtn.setBounds (260, 9, 78, 26);

    for (int i = 0; i < vocal::kNumFreezeSlots; ++i)
        slotBtns[(size_t) i].setBounds (346 + i * 62, 10, 56, 24);

    algoBox.setBounds    (604, 10, 174, 24);
    monitorBtn.setBounds (786, 10, 78, 24);

    // Top-5 Plausible Root Note pills directly beneath visualizer (y = 274 .. 300)
    const int pillW = 164;
    const int pillGap = 8;
    for (int i = 0; i < vocal::kMaxCandidates; ++i)
        rankBtns[(size_t) i].setBounds (14 + i * (pillW + pillGap), 274, pillW, 26);

    // 10 rotary knobs cleanly spaced across bottom deck (width = 852 -> 84px per col)
    const int colW = 84;
    const int startX = 20;
    const int knobTop = 316;

    auto placeKnob = [&] (int col, juce::Slider& s, juce::Label& title, juce::Label& val) {
        const int x = startX + col * colW;
        title.setBounds (x, knobTop, colW, 14);
        s.setBounds     (x + 12, knobTop + 15, 60, 60);
        val.setBounds   (x, knobTop + 76, colW, 16);
    };

    placeKnob (0, startKnob,   startLbl,   startVal);
    placeKnob (1, rankKnob,    rankLbl,    rankVal);
    placeKnob (2, gateKnob,    gateLbl,    gateVal);
    placeKnob (3, lenKnob,     lenLbl,     lenVal);
    placeKnob (4, attKnob,     attLbl,     attVal);
    placeKnob (5, relKnob,     relLbl,     relVal);
    placeKnob (6, octKnob,     octLbl,     octVal);
    placeKnob (7, fineKnob,    fineLbl,    fineVal);
    placeKnob (8, inGainKnob,  inGainLbl,  inGainVal);
    placeKnob (9, outGainKnob, outGainLbl, outGainVal);

    // 4 mode toggle pills along bottom of deck (y = 420)
    const int ty = 422;
    skipSilBtn.setBounds   (26,  ty, 130, 26);
    snapOnsetBtn.setBounds (168, ty, 130, 26);
    autoTuneBtn.setBounds  (310, ty, 130, 26);
    loopBtn.setBounds      (452, ty, 110, 26);
}
