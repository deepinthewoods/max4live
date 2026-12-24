#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include "PitchShiftVoices.h"
#include "AbletonExporter.h"
#include <array>
#include <atomic>
#include <memory>

class TNVocalSamplerProcessor : public juce::AudioProcessor,
                                private juce::AudioProcessorValueTreeState::Listener,
                                private juce::Thread
{
public:
    static constexpr int kMaxVoices = 12;
    static constexpr int kSliceBaseMidi = 48; // C3

    TNVocalSamplerProcessor();
    ~TNVocalSamplerProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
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

    // --- Freeze & Slot Controls ---
    void requestFreeze (bool advanceSlot = true);
    void requestReanalyzeActiveSlot();
    void pumpAnalysisSync();
    void freezeNowSync (bool advanceSlot = true);
    void reanalyzeActiveSlotSync();

    // --- UI Telemetry & Snapshot Access ---
    std::shared_ptr<const vocal::FrozenBuffer> getActiveFrozenBuffer() const;
    bool isSlotPopulated (int slotIdx) const;
    int getActiveSlotIndex() const;
    int getCurrentStartFrame() const { return currentStartFrameAtomic.load (std::memory_order_relaxed); }
    int64_t getCurrentStartSample() const { return currentStartSampleAtomic.load (std::memory_order_relaxed); }
    int getLastTriggeredSlice() const { return lastTriggeredSliceAtomic.load (std::memory_order_relaxed); }
    float getInputMeterDb() const { return inputMeterDbAtomic.load (std::memory_order_relaxed); }
    float getRecordedSeconds() const;
    float getLiveDetectedMidi() const { return liveDetectedMidiAtomic.load (std::memory_order_relaxed); }
    bool getLiveGateOpen() const { return liveGateOpenAtomic.load (std::memory_order_relaxed); }

    std::array<vocal::RootCandidate, vocal::kMaxCandidates> getRootCandidates() const;
    int getActiveRootMidiInt() const;
    float getActiveRootMidiFloat() const;

    struct VoiceTelemetry {
        std::array<float, kMaxVoices> normPos {}; // 0..1 inside buffer, <0 if inactive
    };
    VoiceTelemetry getVoiceTelemetry() const noexcept;

    void seekToBufferFraction (float frac01);

    // --- Send to Ableton Live (Simpler / Sampler / Granulator III) ---
    vocal::ExportRequest buildExportRequest (vocal::AbletonTarget target) const;
    vocal::ExportResult exportAbletonPresetSync (vocal::AbletonTarget target, bool tryAutoLoadInAbleton);
    void triggerAbletonExportAsync (vocal::AbletonTarget target);
    juce::String getExportStatusText() const;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void parameterChanged (const juce::String& parameterID, float newValue) override;
    void run() override;

    void updateStartAndRootLocked (const std::shared_ptr<const vocal::FrozenBuffer>& fb);
    void triggerMidiNote (int channel, int midiNote, float velocity,
                          const std::shared_ptr<const vocal::FrozenBuffer>& fb,
                          int64_t startSamp, int64_t lenSamp,
                          vocal::PlayMode playMode, vocal::PitchMode pitchMode,
                          bool snapPitch, float speed, float formantSemi);
    void releaseMidiNote (int channel, int midiNote);

    double currentSampleRate = 44100.0;
    int currentBlockSize = 512;

    vocal::RollingMasterBuffer masterBuffer;
    vocal::VocalPitchEngine liveEngine;

    mutable juce::SpinLock slotLock;
    std::array<std::shared_ptr<vocal::FrozenBuffer>, vocal::kNumFreezeSlots> frozenSlots;
    int nextFreezeSlot = 0;

    // Off-thread garbage collector so releasing voices NEVER call free() on the audio thread!
    juce::SpinLock gcLock;
    std::vector<std::shared_ptr<const vocal::FrozenBuffer>> retiredBuffers;
    void retireBufferOffAudioThread (std::shared_ptr<const vocal::FrozenBuffer>& ptr) noexcept;
    void drainRetiredBuffers();

    mutable juce::SpinLock rootLock;
    std::array<vocal::RootCandidate, vocal::kMaxCandidates> rootCandidates;
    std::atomic<int> currentStartFrameAtomic { 0 };
    std::atomic<int64_t> currentStartSampleAtomic { 0 };
    std::atomic<float> activeRootMidiExactAtomic { 60.0f };
    std::atomic<int> activeRootMidiIntAtomic { 60 };
    std::atomic<int> lastTriggeredSliceAtomic { -1 };

    std::array<vocal::VocalVoice, kMaxVoices> voices;
    uint64_t voiceAgeCounter = 1;
    std::array<std::atomic<float>, kMaxVoices> voiceNormPosAtomics {};

    std::atomic<bool> freezePending { false };
    std::atomic<bool> freezeAdvanceSlot { true };
    std::atomic<bool> reanalyzePending { false };
    std::atomic<bool> rootRecalcPending { false };
    std::atomic<bool> lastFreezeParamState { false };
    std::atomic<int> exportPendingTarget { -1 }; // -1=none, 0=Simpler, 1=Sampler, 2=Granulator

    mutable juce::SpinLock statusLock;
    juce::String exportStatusText { "Send frozen vocal to new Live track (click) or drag button straight into Ableton" };

    std::atomic<float> inputMeterDbAtomic { -96.0f };
    std::atomic<float> liveDetectedMidiAtomic { 0.0f };
    std::atomic<bool> liveGateOpenAtomic { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TNVocalSamplerProcessor)
};
