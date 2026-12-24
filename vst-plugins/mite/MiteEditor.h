#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "MiteProcessor.h"
#include "TnLookAndFeel.h"

class MiteEditor : public juce::AudioProcessorEditor,
                   private juce::Timer
{
public:
    explicit MiteEditor (MiteProcessor&);
    ~MiteEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    MiteProcessor& processor;
    tnui::TnLookAndFeel lnf;

    // Knobs
    juce::Slider stepSyncKnob, stepMsKnob, rndDropKnob, gateKnob;
    juce::Slider seedCoarseKnob, seedFineKnob, phraseKnob, noteCountKnob, rndDelayPctKnob, rndDelayMsKnob;

    juce::Label stepLbl, stepVal;
    juce::Label dropLbl, dropVal;
    juce::Label gateLbl, gateVal;
    juce::Label scLbl, scVal;
    juce::Label sfLbl, sfVal;
    juce::Label resetParamLbl, resetParamVal;
    juce::Label jitterLbl, jitterVal;

    // Toggles / selectors
    juce::TextButton syncBtn { "Sync" };
    juce::TextButton quantBtn { "Quant" };
    juce::TextButton retrigBtn { "Retrig" };
    juce::TextButton jitterModeBtn { "%" };
    juce::TextButton bypassBtn { "Bypass" };
    juce::TextButton reseedBtn { "Reseed" };
    juce::ComboBox resetModeBox;

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>
        stepSyncAtt, stepMsAtt, rndDropAtt, gateAtt,
        seedCoarseAtt, seedFineAtt, phraseAtt, noteCountAtt,
        rndDelayPctAtt, rndDelayMsAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>
        syncAtt, quantAtt, retrigAtt, bypassAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> resetModeAtt;

    MiteProcessor::UiSnapshot lastSnap;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MiteEditor)
};
