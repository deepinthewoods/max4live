#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include "SamplerBuffer.h"
#include <array>
#include <atomic>
#include <memory>

class TNVocalSamplerProcessor : public juce::AudioProcessor,
                                private juce::AudioProcessorValueTreeState::Listener,
                                private juce::Thread
{
public:
    static constexpr int kMaxVoices = 16;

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

    // --- Freeze & Slot Controls (UI + Automatable) ---
    void requestFreeze (bool advanceSlot = true);
    void requestReanalyzeActiveSlot();
    // Synchronous helpers for deterministic unit tests
    void pumpAnalysisSync();
    void freezeNowSync (bool advanceSlot = true);
    void reanalyzeActiveSlotSync();

    // --- UI Telemetry & Snapshot Access ---
    std::shared_ptr<const vocal::FrozenBuffer> getActiveFrozenBuffer() const;
    bool isSlotPopulated (int slotIdx) const;
    int getActiveSlotIndex() const;
    int getCurrentStartFrame() const { return currentStartFrameAtomic.load (std::memory_order_relaxed); }
    int64_t getCurrentStartSample() const { return currentStartSampleAtomic.load (std::memory_order_relaxed); }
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

    // Interactive seek from clicking/dragging directly on waveform visualizer (xNorm 0..1 in full buffer)
    void seekToBufferFraction (float frac01);

private:
    struct Voice {
        bool active = false;
        bool releasing = false;
        int channel = 1;
        int midiNote = 60;
        float velocity = 1.0f;
        double playPos = 0.0;      // sample position inside buf
        double pitchRatio = 1.0;
        int64_t startSample = 0;
        int64_t endSample = 0;
        float env = 0.0f;
        float attackInc = 0.01f;
        float releaseDec = 0.001f;
        uint64_t age = 0;
        std::shared_ptr<const vocal::FrozenBuffer> buf;
    };

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void parameterChanged (const juce::String& parameterID, float newValue) override;
    void run() override; // background analysis & freeze thread

    void updateStartAndRootLocked (const std::shared_ptr<const vocal::FrozenBuffer>& fb);
    void startVoice (int channel, int midiNote, float velocity,
                     const std::shared_ptr<const vocal::FrozenBuffer>& fb,
                     int64_t startSamp, int64_t endSamp, float rootMidiFloat);
    void releaseVoice (int channel, int midiNote);
    static float sampleCubic (const std::vector<float>& data, double pos) noexcept;

    double currentSampleRate = 44100.0;

    // Continuously rolling 30-second master buffer (NEVER stops recording!)
    vocal::RollingMasterBuffer masterBuffer;
    vocal::VocalPitchEngine liveEngine;

    // 4 Frozen snapshot slots (immutable shared_ptrs swapped under tiny SpinLock)
    mutable juce::SpinLock slotLock;
    std::array<std::shared_ptr<vocal::FrozenBuffer>, vocal::kNumFreezeSlots> frozenSlots;
    int nextFreezeSlot = 0;

    // Computed root candidates for current slot + start position
    mutable juce::SpinLock rootLock;
    std::array<vocal::RootCandidate, vocal::kMaxCandidates> rootCandidates;
    std::atomic<int> currentStartFrameAtomic { 0 };
    std::atomic<int64_t> currentStartSampleAtomic { 0 };
    std::atomic<float> activeRootMidiExactAtomic { 60.0f };
    std::atomic<int> activeRootMidiIntAtomic { 60 };

    // Polyphonic playback voices (audio thread only)
    std::array<Voice, kMaxVoices> voices;
    uint64_t voiceAgeCounter = 1;
    std::array<std::atomic<float>, kMaxVoices> voiceNormPosAtomics {};

    // Background thread command flags
    std::atomic<bool> freezePending { false };
    std::atomic<bool> freezeAdvanceSlot { true };
    std::atomic<bool> reanalyzePending { false };
    std::atomic<bool> rootRecalcPending { false };
    std::atomic<bool> lastFreezeParamState { false };

    // Live input telemetry
    std::atomic<float> inputMeterDbAtomic { -96.0f };
    std::atomic<float> liveDetectedMidiAtomic { 0.0f };
    std::atomic<bool> liveGateOpenAtomic { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TNVocalSamplerProcessor)
};
