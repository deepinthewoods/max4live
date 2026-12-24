#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_osc/juce_osc.h>
#include "ToneMapBank.h"
#include "Vst3PresetLoader.h"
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

    // Offline folder analyzer launcher (spawns analyze_vst3_folder.py and hot-loads resulting bank!)
    bool startAnalyzeFolder (const juce::File& presetFolder, juce::String& errorOut);
    bool isAnalyzing() const { return analyzerRunning; }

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
    void pollAnalyzerProcess();

    tonemap::ToneMapBank bank;
    juce::String loadedBankPath;
    int currentPresetIdx = -1;
    juce::String statusText { "Load a VST3 synth (or enable MIDI Out) and pick a Tone Map bank" };

    // Pure-VST3 child host + lossless state injector (zero VST2!)
    juce::AudioPluginFormatManager formatManager;
    juce::SpinLock hostLock;
    std::unique_ptr<juce::AudioPluginInstance> hostedPlugin;
    tonemap::Vst3PresetLoader vst3Loader;
    juce::String hostedSynthName;
    juce::String hostedSynthPath;
    std::unordered_map<std::string, juce::AudioProcessorParameter*> hostedParamByName;
    std::vector<std::pair<int, juce::AudioProcessorParameter*>> boundBankParams;

    // Surge XT UDP OSC fallback (only used when Surge XT is external / not hosted inside Tone Mapper)
    juce::OSCSender oscSender;
    bool oscConnected = false;

    // MIDI Out / CC-only mode pending message queue (message thread -> audio thread via SpinLock)
    juce::SpinLock midiOutLock;
    juce::MidiBuffer pendingMidiOut;
    void queueMidiOutCC (int ccNumber, int value0to127);
    void queueMidiOutProgram (int presetIndex);

    // Offline folder analyzer background process
    std::unique_ptr<juce::ChildProcess> analyzerProc;
    juce::File analyzerOutJson;
    bool analyzerRunning = false;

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
