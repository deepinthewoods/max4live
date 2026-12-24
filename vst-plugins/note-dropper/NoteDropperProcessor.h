#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "TnPrng.h"
#include <array>
#include <atomic>

class NoteDropperProcessor : public juce::AudioProcessor
{
public:
    NoteDropperProcessor();
    ~NoteDropperProcessor() override = default;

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

    // UI visualization state (lock-free atomics)
    static constexpr int kHistoryLen = 16;
    struct HistorySnapshot {
        std::array<uint8_t, kHistoryLen> items {}; // 0=empty, 1=passed, 2=dropped
        uint32_t totalPassed = 0;
        uint32_t totalDropped = 0;
        int lastNote = -1;
        uint8_t lastState = 0;
    };
    HistorySnapshot getHistorySnapshot() const noexcept;
    void requestManualReseed() noexcept { manualReseedPending.store (true, std::memory_order_release); }

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void recordEvent (int noteNumber, bool passed) noexcept;

    double currentSampleRate = 44100.0;
    int64_t sampleClock = 0;
    int64_t lastNoteOnSample = 0;
    int64_t lastBarIndex = -1;
    bool hasSeenNote = false;
    int lastSeedCoarse = -1;
    int lastSeedFine = -1;

    tn::SeededPrng prng;
    juce::MidiBuffer scratchMidi;

    std::array<std::atomic<uint8_t>, kHistoryLen> historyRing {};
    std::atomic<uint32_t> historyWriteIdx { 0 };
    std::atomic<uint32_t> passedCount { 0 };
    std::atomic<uint32_t> droppedCount { 0 };
    std::atomic<int> lastNoteNumber { -1 };
    std::atomic<uint8_t> lastEventState { 0 };
    std::atomic<bool> manualReseedPending { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NoteDropperProcessor)
};
