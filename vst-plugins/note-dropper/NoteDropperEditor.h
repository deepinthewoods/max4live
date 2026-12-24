#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "NoteDropperProcessor.h"
#include "TnLookAndFeel.h"

class NoteDropperEditor : public juce::AudioProcessorEditor,
                          private juce::Timer
{
public:
    explicit NoteDropperEditor (NoteDropperProcessor&);
    ~NoteDropperEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    NoteDropperProcessor& processor;
    tnui::TnLookAndFeel lnf;

    juce::Slider probKnob, coarseKnob, fineKnob, windowKnob;
    juce::Label probLbl, coarseLbl, fineLbl, windowLbl;
    juce::Label probVal, coarseVal, fineVal, windowVal;

    juce::ComboBox resetModeBox;
    juce::TextButton bypassBtn { "Bypass" };
    juce::TextButton reseedBtn { "Reseed" };

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> probAtt, coarseAtt, fineAtt, windowAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> resetModeAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> bypassAtt;

    NoteDropperProcessor::HistorySnapshot lastSnap;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NoteDropperEditor)
};
