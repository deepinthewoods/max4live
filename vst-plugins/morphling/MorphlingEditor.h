#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "MorphlingProcessor.h"
#include "TnLookAndFeel.h"

class MorphlingEditor : public juce::AudioProcessorEditor,
                        private juce::Timer
{
public:
    explicit MorphlingEditor (MorphlingProcessor&);
    ~MorphlingEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;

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
    void openExportChooser();
    void openImportChooser();
    void handleTimelineClick (const juce::MouseEvent& e);

    juce::Rectangle<float> getTimelineRect() const;

    MorphlingProcessor& processor;
    tnui::TnLookAndFeel lnf;

    juce::TextButton loadVstBtn   { "Load VST3..." };
    juce::TextButton pluginUiBtn  { "Plugin UI" };
    juce::TextButton setBtn       { "Set" };
    juce::TextButton recallBtn    { "Recall" };
    juce::TextButton clearBtn     { "Clear" };
    juce::TextButton clearAllBtn  { "Clear All" };
    juce::TextButton exportBtn    { "Export" };
    juce::TextButton importBtn    { "Import" };

    juce::TextButton partialBtn   { "Partial" };
    juce::TextButton powerGateBtn { "Power Gate" };
    juce::TextButton snapDiscBtn  { "Snap Disc" };
    juce::TextButton childActBtn  { "Child ON" };

    juce::Slider morphKnob, slotKnob;
    juce::Label morphLbl, morphVal, slotLbl, slotVal;

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> morphAtt, slotAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> partialAtt, powerGateAtt, snapDiscAtt, childActAtt;

    std::unique_ptr<juce::FileChooser> fileChooser;
    std::unique_ptr<HostedPluginWindow> hostedWindow;

    MorphlingProcessor::SlotMapView slotMap;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MorphlingEditor)
};
