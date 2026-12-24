#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include <array>

class VocalSamplerLookAndFeel : public juce::LookAndFeel_V4
{
public:
    VocalSamplerLookAndFeel();
    static void setKnobAccent (juce::Slider& s, juce::Colour c);
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h,
                           float sliderPos, float startAngle, float endAngle,
                           juce::Slider&) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&,
                               bool highlighted, bool down) override;
};

class TNVocalSamplerEditor : public juce::AudioProcessorEditor,
                             private juce::Timer
{
public:
    explicit TNVocalSamplerEditor (TNVocalSamplerProcessor&);
    ~TNVocalSamplerEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;

private:
    // Button that supports BOTH 1-click auto-send to Ableton Live AND native OS drag-and-drop of the .adv file!
    class DraggableExportButton : public juce::TextButton
    {
    public:
        DraggableExportButton (const juce::String& label,
                               std::function<void()> onClickFn,
                               std::function<juce::File()> onDragStartFn)
            : TextButton (label),
              clickCallback (std::move (onClickFn)),
              dragCallback (std::move (onDragStartFn))
        {}

        void mouseDown (const juce::MouseEvent& e) override
        {
            dragStarted = false;
            TextButton::mouseDown (e);
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (! dragStarted && e.getDistanceFromDragStart() > 7 && dragCallback)
            {
                dragStarted = true;
                auto adv = dragCallback();
                if (adv.existsAsFile())
                    juce::DragAndDropContainer::performExternalDragDropOfFiles ({ adv.getFullPathName() }, false, this);
            }
        }

        void mouseUp (const juce::MouseEvent& e) override
        {
            if (! dragStarted && isEnabled() && getLocalBounds().contains (e.getPosition()) && clickCallback)
                clickCallback();
            dragStarted = false;
            TextButton::mouseUp (e);
        }

    private:
        std::function<void()> clickCallback;
        std::function<juce::File()> dragCallback;
        bool dragStarted = false;
    };
    void timerCallback() override;
    juce::Rectangle<float> getVisualizerRect() const;
    void handleVisualizerPointer (const juce::MouseEvent&);
    void updateSlotButtons();

    TNVocalSamplerProcessor& processor;
    VocalSamplerLookAndFeel lnf;

    // Top bar
    juce::TextButton freezeBtn { "FREEZE" };
    std::array<juce::TextButton, vocal::kNumFreezeSlots> slotBtns;
    juce::ComboBox playModeBox;
    juce::ComboBox pitchModeBox;
    juce::ComboBox algoBox;

    // Plausible Root Note quick-pick pills (#1 .. #5)
    std::array<juce::TextButton, vocal::kMaxCandidates> rankBtns;

    // Row 1: Main Sampler Knobs (10)
    juce::Slider startKnob, rankKnob, gateKnob, speedKnob, formantKnob, lenKnob, attKnob, relKnob, fineKnob, outGainKnob;
    juce::Label  startLbl,  rankLbl,  gateLbl,  speedLbl,  formantLbl,  lenLbl,  attLbl,  relLbl,  fineLbl,  outGainLbl;
    juce::Label  startVal,  rankVal,  gateVal,  speedVal,  formantVal,  lenVal,  attVal,  relVal,  fineVal,  outGainVal;

    // Row 2 Left: Dedicated Granular Texture Knobs (4 — disabled/grayed out unless Granular mode!)
    juce::Slider gSizeKnob, gDensKnob, gSprayKnob, gDetuneKnob;
    juce::Label  gSizeLbl,  gDensLbl,  gSprayLbl,  gDetuneLbl;
    juce::Label  gSizeVal,  gDensVal,  gSprayVal,  gDetuneVal;

    // Row 2 Right: Octave + Input Gain + Mode Toggles
    juce::Slider octKnob, inGainKnob;
    juce::Label  octLbl,  inGainLbl;
    juce::Label  octVal,  inGainVal;

    juce::TextButton snapPitchBtn { "Snap Pitch" };
    juce::TextButton skipSilBtn   { "Skip Silence" };
    juce::TextButton snapOnsetBtn { "Snap Onsets" };
    juce::TextButton loopBtn      { "Loop" };
    juce::TextButton monitorBtn   { "Monitor" };

    // Bottom Ableton Live Send / Drag-Export Bar
    std::unique_ptr<DraggableExportButton> toSimplerBtn;
    std::unique_ptr<DraggableExportButton> toSamplerBtn;
    std::unique_ptr<DraggableExportButton> toGranulatorBtn;

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>
        startAtt, rankAtt, gateAtt, speedAtt, formantAtt, lenAtt, attAtt, relAtt, fineAtt, outGainAtt,
        gSizeAtt, gDensAtt, gSprayAtt, gDetuneAtt, octAtt, inGainAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>
        snapPitchAtt, skipSilAtt, snapOnsetAtt, loopAtt, monitorAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>
        playModeAtt, pitchModeAtt, algoAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TNVocalSamplerEditor)
};
