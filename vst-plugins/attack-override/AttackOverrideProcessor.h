#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <atomic>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class AttackOverrideProcessor : public juce::AudioProcessor,
                                private juce::AudioProcessorValueTreeState::Listener,
                                private juce::Timer
{
public:
    enum class SynthKind { None, Dexed, Vital, SurgeXT, Generic, AudioSwellOnly };

    AttackOverrideProcessor();
    ~AttackOverrideProcessor() override;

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
    double getTailLengthSeconds() const override { return 2.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;

    // --- Pure-VST3 Child Hosting ---
    bool loadChildVST3 (const juce::File& vst3File, juce::String& errorOut);
    void unloadChildVST3();
    bool hasHostedPlugin() const { return hostedPlugin != nullptr; }
    juce::AudioPluginInstance* getHostedPlugin() const { return hostedPlugin.get(); }
    juce::String getHostedPluginName() const { return hostedPluginName; }
    juce::String getHostedPluginPath() const { return hostedPluginPath; }

    void rescanBaseline();
    void applyNow() { overrideDirty.store (false, std::memory_order_relaxed); applyOverride(); }
    bool isBypassedPreset() const;
    bool isUsingAudioSwell() const { return audioSwellActive.load (std::memory_order_relaxed); }
    SynthKind getDetectedKind() const { return synthKind; }
    juce::String getStatusText() const { return statusText; }
    float getLiveSwellGain() const { return liveSwellGainAtomic.load (std::memory_order_relaxed); }

    static float dialToMs (float raw0to127);
    static juce::String formatReadout (float raw0to127);

private:
    struct TrackedParam {
        juce::AudioProcessorParameter* param = nullptr;
        std::string key;
        std::string name;
        float baseVal = 0.0f;
        float lastWritten = -1.0f;
        bool hasWritten = false;
    };

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    static float msToDexedRate1Norm (float ms);
    static float msToVitalNorm (float ms);
    static float msToSurgeNorm (float ms);
    static float msToGenericNorm (float ms);

    void parameterChanged (const juce::String& parameterID, float newValue) override;
    void timerCallback() override;

    void detectAndBindChildParams();
    void addTracked (const std::string& key, juce::AudioProcessorParameter* p);
    void writeTracked (const std::string& key, float normVal);
    void restoreOne (const std::string& key);
    void restoreAllTracked();
    void pollExternalPresetChange();
    void applyOverride();

    juce::AudioPluginFormatManager formatManager;
    juce::SpinLock hostLock;
    std::unique_ptr<juce::AudioPluginInstance> hostedPlugin;
    juce::String hostedPluginName;
    juce::String hostedPluginPath;

    SynthKind synthKind = SynthKind::None;
    std::unordered_map<std::string, TrackedParam> tracked;
    juce::AudioProcessorParameter* algParam = nullptr;
    float lastAlgVal = -1.0f;
    bool bypassActive = true;

    double currentSampleRate = 44100.0;
    int currentBlockSize = 512;

    // Audio-thread Latch-safe quadratic onset-swell VCA
    std::atomic<bool> audioSwellActive { false };
    std::atomic<float> audioSwellMs { 10.0f };
    std::atomic<float> liveSwellGainAtomic { 1.0f };
    float swellEnv = 1.0f;
    float swellInc = 0.0f;
    bool swellRising = false;
    int samplesSinceLastOnset = 44100;
    int silentSampleRun = 44100;

    std::atomic<bool> overrideDirty { false };
    int pollTickCounter = 0;

    juce::String statusText { "Load any VST3 synth — 0..124 overrides attack (1 ms..4 s), 125..127 = PRESET" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AttackOverrideProcessor)
};
