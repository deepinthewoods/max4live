#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "TnPrng.h"
#include <array>
#include <atomic>
#include <vector>

class AutoStrumProcessor : public juce::AudioProcessor
{
public:
    AutoStrumProcessor();
    ~AutoStrumProcessor() override = default;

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
    double getTailLengthSeconds() const override { return 0.5; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;

    struct UiSnapshot {
        int lastChordSize = 0;
        int lastDirUsed = 0; // 0=Up, 1=Down, 2=Random
        uint32_t strumCount = 0;
    };
    UiSnapshot getUiSnapshot() const noexcept;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    struct PendingNote {
        int channel = 1;
        int note = 60;
        uint8_t velocity = 100;
    };

    struct ScheduledEvent {
        int64_t fireSample = 0;
        int channel = 1;
        int note = 60;
        uint8_t velocity = 0; // 0 = Note-Off, >0 = Note-On
        uint32_t serial = 0;
    };

    void flushCollectedChord (int64_t flushSample, float strumTimeMs, float tension,
                              float crescendo, float loosenessMs, int dirMode) noexcept;
    void dispatchDueEventsUpTo (int64_t limitSample, int numSamples, juce::MidiBuffer& out) noexcept;
    void flushAllSounding (juce::MidiBuffer& out, int sampleOffset) noexcept;

    double currentSampleRate = 44100.0;
    int64_t sampleClock = 0;

    bool collecting = false;
    int64_t collectDeadlineSample = -1;
    std::vector<PendingNote> collectBuf;

    // Pre-allocated queue of scheduled Note-On / Note-Off events (zero heap allocs in processBlock)
    std::vector<ScheduledEvent> eventQueue;

    // Exact serial tracking matching [TN] Auto Strum's coll tables (cG, cS, cD, cP)
    std::array<std::array<bool, 128>, 16> inGroup {};
    std::array<std::array<uint32_t, 128>, 16> lastScheduledSerial {};
    std::array<std::array<int64_t, 128>, 16> lastScheduledDelaySamples {};
    std::array<std::array<uint32_t, 128>, 16> soundingSerial {};

    uint32_t serialCounter = 1;
    bool altFlip = false;
    bool wasBypassed = false;

    tn::SeededPrng prng;
    juce::MidiBuffer scratchMidi;

    std::atomic<int> lastChordSizeAtomic { 0 };
    std::atomic<int> lastDirUsedAtomic { 0 };
    std::atomic<uint32_t> strumCountAtomic { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoStrumProcessor)
};
