#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_osc/juce_osc.h>
#include "ToneMapBank.h"
#include <atomic>
#include <memory>
#include <unordered_map>

class ToneMapperAudioProcessor : public juce::AudioProcessor,
                                 private juce::AudioProcessorValueTreeState::Listener,
                                 private juce::Timer
{
public:
    ToneMapperAudioProcessor();
    ~ToneMapperAudioProcessor() override;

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

    // --- Public API for Editor ---
    juce::AudioProcessorValueTreeState apvts;

    bool loadBankFile (const juce::File& file);
    bool loadChildVST3 (const juce::File& vst3File, juce::String& errorOut);
    void unloadChildVST3();
    bool hasHostedSynth() const { return hostedPlugin != nullptr; }
    juce::AudioPluginInstance* getHostedPlugin() const { return hostedPlugin.get(); }
    juce::String getHostedSynthName() const { return hostedSynthName; }
    juce::String getHostedSynthPath() const { return hostedSynthPath; }

    const tonemap::ToneMapBank& getBank() const { return bank; }
    juce::String getStatusText() const { return statusText; }
    std::array<juce::String, 4> getActiveAxisLabels() const;
    bool isActiveMode2D() const;
    float getOutputMeterLevel() const { return outputMeterLevel.load (std::memory_order_relaxed); }

    juce::File getDefaultBanksDirectory() const;
    juce::Array<juce::File> scanAvailableBanks() const;

    static float attackDialToMs (float raw0to127);
    static juce::String formatAttackReadout (float raw0to127);

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void parameterChanged (const juce::String& parameterID, float newValue) override;
    void timerCallback() override;

    void bindHostedParameters();
    void applyToneMap (bool force);
    void applyAttackOverride();

    tonemap::ToneMapBank bank;
    juce::String loadedBankPath;
    int currentPresetIdx = -1;
    juce::String statusText { "Load a VST3 synth and a Tone Map bank (.json)" };

    // Child VST3 host
    juce::AudioPluginFormatManager formatManager;
    juce::SpinLock hostLock;
    std::unique_ptr<juce::AudioPluginInstance> hostedPlugin;
    juce::String hostedSynthName;
    juce::String hostedSynthPath;
    std::unordered_map<std::string, juce::AudioProcessorParameter*> hostedParamByName;
    std::vector<std::pair<int, juce::AudioProcessorParameter*>> boundBankParams;

    // Surge XT UDP OSC sender (127.0.0.1:53280)
    juce::OSCSender oscSender;
    bool oscConnected = false;

    // Audio-thread onset swell VCA for universal Attack Override
    double currentSampleRate = 44100.0;
    int currentBlockSize = 512;
    float swellEnv = 1.0f;
    float swellInc = 0.0f;
    bool swellRising = false;
    int samplesSinceLastOnset = 44100;
    std::atomic<float> outputMeterLevel { 0.0f };

    std::atomic<bool> toneMapDirty { false };
    std::atomic<bool> toneMapForce { false };
    std::atomic<bool> attackDirty { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ToneMapperAudioProcessor)
};
