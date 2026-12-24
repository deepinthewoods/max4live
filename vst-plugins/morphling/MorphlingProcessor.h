#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class MorphlingProcessor : public juce::AudioProcessor,
                           private juce::AudioProcessorValueTreeState::Listener,
                           private juce::Timer
{
public:
    static constexpr int kMaxSlots = 128;

    MorphlingProcessor();
    ~MorphlingProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 1.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;

    // --- Child VST3 Hosting (pure VST3, zero VST2) ---
    bool loadChildVST3 (const juce::File& vst3File, juce::String& errorOut);
    void unloadChildVST3();
    bool hasHostedPlugin() const { return hostedPlugin != nullptr; }
    juce::AudioPluginInstance* getHostedPlugin() const { return hostedPlugin.get(); }
    juce::String getHostedPluginName() const { return hostedPluginName; }
    juce::String getHostedPluginPath() const { return hostedPluginPath; }
    int getTrackedParamCount() const { return (int) trackedParams.size(); }

    // --- 128-Slot Snapshot API ---
    bool captureSlot (int slotIdx);
    void clearSlot (int slotIdx);
    void clearAllSlots();
    void recallSlot (int slotIdx);
    bool isSlotOccupied (int slotIdx) const;
    bool isSlotPowered (int slotIdx) const;
    int getOccupiedSlotCount() const;
    int getPartialParamCount() const { return (int) partialIndices.size(); }

    bool exportSnapshotsJson (const juce::File& file, juce::String& errOut) const;
    bool importSnapshotsJson (const juce::File& file, juce::String& errOut);

    juce::String getStatusText() const { return statusText; }
    bool isPowerGateBypassed() const { return ! effectiveChildActive.load (std::memory_order_relaxed); }

    struct SlotMapView {
        std::array<uint8_t, kMaxSlots> state {}; // 0=empty, 1=occupied ON, 2=occupied OFF (power-gate off)
    };
    SlotMapView getSlotMapView() const;

private:
    struct TrackedParam {
        juce::AudioProcessorParameter* param = nullptr;
        std::string name;
        bool isDiscrete = false;
        bool isPowerParam = false;
        bool powerInverted = false; // true if named "Bypass" (1 = bypassed, 0 = active)
        float lastWritten = -1.0f;
    };

    struct Snapshot {
        bool used = false;
        bool childActive = true;
        std::unordered_map<std::string, float> byName;
        std::vector<float> arr;
    };

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    static bool shouldExcludeParamName (const juce::String& name);

    void parameterChanged (const juce::String& parameterID, float newValue) override;
    void timerCallback() override;

    void indexHostedParameters();
    void reindexAllSnapshots();
    void rebuildUsedSlotsAndGate();
    void recomputePartialIndices();
    void applyMorph (bool forceWrite);

    juce::AudioPluginFormatManager formatManager;
    juce::SpinLock hostLock;
    std::unique_ptr<juce::AudioPluginInstance> hostedPlugin;
    juce::String hostedPluginName;
    juce::String hostedPluginPath;

    std::vector<TrackedParam> trackedParams;
    int powerParamIdx = -1;

    std::array<Snapshot, kMaxSlots> slots;
    std::vector<int> usedSlots;
    std::vector<int> partialIndices;

    // Power-gate cached thresholds (exact morpher.js pGate algorithm)
    int gateFirstOn = -1;
    int gateLastOff = -1;
    float gateThreshold = 999.0f;

    double currentSampleRate = 44100.0;
    int currentBlockSize = 512;

    std::atomic<bool> morphDirty { false };
    std::atomic<bool> morphForce { false };
    std::atomic<bool> effectiveChildActive { true };

    juce::String statusText { "Load any VST3 plugin, dial a sound, and click Set to capture snapshots" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MorphlingProcessor)
};
