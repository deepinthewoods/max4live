#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
#include "PluginProcessor.h"
#include <array>
#include <memory>

class ToneMapperLookAndFeel : public juce::LookAndFeel_V4
{
public:
    ToneMapperLookAndFeel();
    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPosProportional, float rotaryStartAngle,
                           float rotaryEndAngle, juce::Slider& slider) override;
};

class HostedPluginWindow : public juce::DocumentWindow
{
public:
    HostedPluginWindow (const juce::String& title, juce::AudioProcessorEditor* content, std::function<void()> onCloseCb)
        : DocumentWindow (title, juce::Colour (0xff141820), DocumentWindow::closeButton),
          onClose (std::move (onCloseCb))
    {
        setUsingNativeTitleBar (true);
        setContentOwned (content, true);
        setResizable (content->isResizable(), false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }

    void closeButtonPressed() override
    {
        if (onClose) onClose();
    }

private:
    std::function<void()> onClose;
};

class ToneMapperAudioProcessorEditor : public juce::AudioProcessorEditor,
                                       private juce::Timer
{
public:
    explicit ToneMapperAudioProcessorEditor (ToneMapperAudioProcessor&);
    ~ToneMapperAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void populateBankMenu();
    void openVST3Chooser();
    void openBankChooser();
    void openAnalyzeFolderChooser();
    void toggleHostedSynthUI();
    void updateModeButtons();

    ToneMapperAudioProcessor& processor;
    ToneMapperLookAndFeel lnf;

    // Top bar controls
    juce::ComboBox bankCombo;
    juce::TextButton loadVstBtn   { "Load VST3..." };
    juce::TextButton openUiBtn    { "Synth UI" };
    juce::TextButton loadBankBtn  { "Load Bank..." };
    juce::TextButton analyzeBtn   { "Analyze..." };

    // Mode strip (4D + 2D) & options
    std::array<juce::TextButton, 6> modeButtons;
    juce::ToggleButton interpBtn   { "Interp" };
    juce::ToggleButton snapDiscBtn { "Snap Disc" };
    juce::ToggleButton midiOutBtn  { "MIDI Out" };

    // 4 Tone Dials + Attack Override
    std::array<juce::Slider, 4> dials;
    std::array<juce::Label, 4>  dialLabels;
    juce::Slider attackDial;
    juce::Label  attackLabel;
    juce::ToggleButton padAssistBtn { "Pad Assist" };

    // APVTS attachments
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 4> dialAttachments;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attackAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> interpAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> snapDiscAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> padAssistAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> midiOutAttachment;

    juce::Array<juce::File> discoveredBanks;
    std::unique_ptr<juce::FileChooser> fileChooser;
    std::unique_ptr<HostedPluginWindow> hostedWindow;
    bool wasAnalyzing = false;
    float meterSmoothed = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ToneMapperAudioProcessorEditor)
};
