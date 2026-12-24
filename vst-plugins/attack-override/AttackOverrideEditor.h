#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "AttackOverrideProcessor.h"
#include "TnLookAndFeel.h"

class AttackOverrideEditor : public juce::AudioProcessorEditor,
                             private juce::Timer
{
public:
    explicit AttackOverrideEditor (AttackOverrideProcessor&);
    ~AttackOverrideEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class HostedPluginWindow : public juce::DocumentWindow
    {
    public:
        HostedPluginWindow (const juce::String& title, std::function<void()> onCloseFn)
            : DocumentWindow (title, tnui::kBg, DocumentWindow::closeButton),
              onClose (std::move (onCloseFn))
        {
            setUsingNativeTitleBar (true);
            setResizable (true, false);
        }
        void closeButtonPressed() override
        {
            if (onClose) onClose();
        }
    private:
        std::function<void()> onClose;
    };

    void timerCallback() override;
    void openVST3Chooser();
    void toggleHostedPluginUI();

    AttackOverrideProcessor& processor;
    tnui::TnLookAndFeel lnf;

    juce::TextButton loadVstBtn   { "Load VST3..." };
    juce::TextButton pluginUiBtn  { "Plugin UI" };
    juce::TextButton rescanBtn    { "Rescan" };
    juce::TextButton padAssistBtn { "Pad Assist" };
    juce::TextButton trackFiltBtn { "Track Filter" };
    juce::ComboBox engineModeBox;

    juce::Slider attackKnob;
    juce::Label attackLbl, attackVal;

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attackAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> padAssistAtt, trackFiltAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> engineModeAtt;

    std::unique_ptr<juce::FileChooser> fileChooser;
    std::unique_ptr<HostedPluginWindow> hostedWindow;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AttackOverrideEditor)
};
