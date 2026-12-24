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
    void timerCallback() override;
    juce::Rectangle<float> getVisualizerRect() const;
    void handleVisualizerPointer (const juce::MouseEvent&);
    void updateSlotButtons();

    TNVocalSamplerProcessor& processor;
    VocalSamplerLookAndFeel lnf;

    // Top bar
    juce::TextButton freezeBtn { "FREEZE" };
    std::array<juce::TextButton, vocal::kNumFreezeSlots> slotBtns;
    juce::ComboBox algoBox;
    juce::TextButton monitorBtn { "Monitor" };

    // Plausible Root Note quick-pick pills (#1 .. #5)
    std::array<juce::TextButton, vocal::kMaxCandidates> rankBtns;

    // Main rotary knobs
    juce::Slider startKnob, rankKnob, gateKnob, lenKnob, attKnob, relKnob, fineKnob, octKnob, inGainKnob, outGainKnob;
    juce::Label  startLbl,  rankLbl,  gateLbl,  lenLbl,  attLbl,  relLbl,  fineLbl,  octLbl,  inGainLbl,  outGainLbl;
    juce::Label  startVal,  rankVal,  gateVal,  lenVal,  attVal,  relVal,  fineVal,  octVal,  inGainVal,  outGainVal;

    // Mode toggles
    juce::TextButton skipSilBtn   { "Skip Silence" };
    juce::TextButton snapOnsetBtn { "Snap Onsets" };
    juce::TextButton autoTuneBtn  { "Auto-Tune" };
    juce::TextButton loopBtn      { "Loop" };

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>
        startAtt, rankAtt, gateAtt, lenAtt, attAtt, relAtt, fineAtt, octAtt, inGainAtt, outGainAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>
        skipSilAtt, snapOnsetAtt, autoTuneAtt, loopAtt, monitorAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> algoAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TNVocalSamplerEditor)
};
