#pragma once
#include "PluginProcessor.h"
#include <juce_gui_extra/juce_gui_extra.h>

class DrumMapCanvas : public juce::Component {
public:
    explicit DrumMapCanvas(TNDrumCellProcessor& proc);

    void paint(juce::Graphics& g) override;
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;

    void resetView();

private:
    juce::Point<float> mapToScreen(float nx, float ny, juce::Rectangle<float> area) const noexcept;
    juce::Point<float> screenToMap(juce::Point<float> pt, juce::Rectangle<float> area) const noexcept;
    juce::Rectangle<float> getPlotArea() const noexcept;
    int hitTestNearest(juce::Point<float> screenPt, float maxPixelDist) const;

    TNDrumCellProcessor& processor;

    float zoom = 1.0f;
    float viewCx = 0.5f;
    float viewCy = 0.5f;
    bool isPanning = false;
    juce::Point<float> panStartMouse;
    float panStartCx = 0.5f;
    float panStartCy = 0.5f;

    int hoveredPoint = -1;
    juce::Point<float> lastHoverScreen;
    juce::int64 lastHoverAuditionMs = 0;
    int lastAuditionedPoint = -1;
};

class TNDrumCellEditor : public juce::AudioProcessorEditor,
                         private juce::Timer {
public:
    explicit TNDrumCellEditor(TNDrumCellProcessor& proc);
    ~TNDrumCellEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override;
    void updateLayerStripAndBanner();
    void applyExpandState(bool expanded);

    struct LabeledKnob {
        juce::Slider slider;
        juce::Label label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };

    struct LayerTab {
        juce::TextButton selectBtn;
        juce::TextButton muteBtn { "M" };
        juce::TextButton clearBtn { "x" };
    };

    TNDrumCellProcessor& processor;

    // Top header controls
    juce::ComboBox categoryBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> categoryAtt;

    juce::ComboBox mapModeBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> mapModeAtt;

    juce::ComboBox alignBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> alignAtt;

    juce::ToggleButton autoPhaseBtn { "Auto Ø" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> autoPhaseAtt;

    juce::ToggleButton cc0Btn { "CC0" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> cc0Att;

    juce::ToggleButton hoverBtn { "Hover" };
    juce::TextButton auditionBtn { "Play" };
    juce::TextButton expandBtn { "Large Map" };
    juce::TextButton reloadBtn { "Reload" };

    // 6-layer tab bar (L1..L6)
    std::array<LayerTab, TNDrumCellProcessor::kNumLayers> layerTabs;

    // Main 2D map canvas
    DrumMapCanvas mapCanvas;

    // Active sample readout bar
    juce::Label sampleInfoLabel;
    juce::ToggleButton phaseInvBtn { "Ø Inv" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> phaseInvAtt;
    juce::TextButton prevVarBtn { "<" };
    juce::TextButton nextVarBtn { ">" };
    juce::TextButton rndBtn { "Rnd" };
    juce::TextButton resetZoomBtn { "1:1" };

    // 9 shaping knobs: Level, Pitch, Offset, Attack, Decay, Tone (layer) + Drive, Vel, Gain (master)
    std::array<LabeledKnob, 9> knobs;

    uint32_t lastSeenRev = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TNDrumCellEditor)
};
