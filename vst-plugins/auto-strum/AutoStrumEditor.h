#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "AutoStrumProcessor.h"
#include "TnLookAndFeel.h"

class AutoStrumEditor : public juce::AudioProcessorEditor,
                        private juce::Timer
{
public:
    explicit AutoStrumEditor (AutoStrumProcessor&);
    ~AutoStrumEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    AutoStrumProcessor& processor;
    tnui::TnLookAndFeel lnf;

    juce::Slider timeKnob, tensionKnob, crescKnob, looseKnob, collectKnob;
    juce::Label timeLbl, tensionLbl, crescLbl, looseLbl, collectLbl;
    juce::Label timeVal, tensionVal, crescVal, looseVal, collectVal;

    juce::ComboBox dirBox;
    juce::TextButton bypassBtn { "Bypass" };

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>
        timeAtt, tensionAtt, crescAtt, looseAtt, collectAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> dirAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> bypassAtt;

    AutoStrumProcessor::UiSnapshot lastSnap;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoStrumEditor)
};
