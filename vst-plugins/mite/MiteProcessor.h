#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "TnPrng.h"
#include <array>
#include <atomic>

class MiteProcessor : public juce::AudioProcessor
{
public:
    MiteProcessor();
    ~MiteProcessor() override = default;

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
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;

    static constexpr int kHistoryLen = 16;
    struct UiSnapshot {
        std::array<uint8_t, kHistoryLen> pulseRing {}; // 0=empty, 1=hit, 2=dropped
        int heldNotes = 0;
        float currentBpm = 120.0f;
        float currentStepMs = 125.0f;
        uint32_t totalHits = 0;
        uint32_t totalDrops = 0;
    };
    UiSnapshot getUiSnapshot() const noexcept;
    void requestManualReseed() noexcept { manualReseedPending.store (true, std::memory_order_release); }

    static const std::array<int, 12> kSyncDivisions;
    static const std::array<double, 5> kPhraseBars;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    void flushSounding (juce::MidiBuffer& out, int sampleOffset) noexcept;
    void recordPulse (bool hit) noexcept;
    int64_t computeNextFireSample (int64_t fromSample, double stepSamples, double stepBeats,
                                   double bpm, bool syncMode, bool quantize, bool havePlayHead,
                                   double blockStartPpq, int blockOffset,
                                   int rndDelayMode, float rndDelayPct, float rndDelayMs) noexcept;

    double currentSampleRate = 44100.0;
    int64_t sampleClock = 0;

    // Polyphonic held input notes & currently sounding output notes
    std::array<std::array<uint8_t, 128>, 16> heldVel {};
    std::array<std::array<bool, 128>, 16> sounding {};
    int heldCount = 0;

    bool looping = false;
    bool wasBypassed = false;
    int64_t firstChordSample = -1;
    int64_t nextFireSample = -1;
    int64_t nextGateOffSample = -1;

    int stepCounter = 0;
    int noteOnCounter = 0;
    int lastSeedCoarse = -1;
    int lastSeedFine = -1;

    tn::SeededPrng dropPrng;
    tn::SeededPrng delayPrng;
    juce::MidiBuffer scratchMidi;

    // UI lock-free telemetry
    std::array<std::atomic<uint8_t>, kHistoryLen> historyRing {};
    std::atomic<uint32_t> historyWriteIdx { 0 };
    std::atomic<uint32_t> hitsCount { 0 };
    std::atomic<uint32_t> dropsCount { 0 };
    std::atomic<int> heldCountAtomic { 0 };
    std::atomic<float> bpmAtomic { 120.0f };
    std::atomic<float> stepMsAtomic { 125.0f };
    std::atomic<bool> manualReseedPending { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MiteProcessor)
};
