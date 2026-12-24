#pragma once
#include "DrumCatalog.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>

class TNDrumCellProcessor : public juce::AudioProcessor,
                            private juce::AudioProcessorValueTreeState::Listener {
public:
    static constexpr int kNumLayers = 6;
    static constexpr int kMaxVoices = 24; // 6 layers x 4 polyphonic overlaps

    struct DecodedSample {
        juce::AudioBuffer<float> audio;
        double sampleRate = 44100.0;
        juce::String path;
        juce::String name;
        juce::String pack;
        int durationMs = 0;
        float anchorMs = 0.0f;
        int anchorSample = 0;
    };

    struct LayerState {
        bool enabled = false;
        bool muted = false;
        int categoryIndex = 0;
        int cell = 12;
        int variation = 0;
        int bucketSize = 0;
        int pointIndex = -1;
        int sampleIndex = -1;
        juce::String samplePath;
        juce::String sampleName;
        juce::String packName;
        int durationMs = 0;
        float trimMs = 0.0f;
        float anchorMs = 0.0f;

        // Per-layer shaping
        float levelDb = 0.0f;
        float pitchSt = 0.0f;
        float offsetMs = 0.0f;
        float attackMs = 0.0f;
        float decayMs = 4000.0f;
        float tone = 0.0f;
        bool phaseInvert = false;
        bool autoPhaseFlipped = false;
    };

    struct Snapshot {
        int activeLayer = 0;
        int mapMode = 0;
        bool cc0Only = false;
        int alignMode = 0; // 0 = Smart Align, 1 = Tight (0ms), 2 = Raw
        bool autoPhase = true;
        std::array<LayerState, kNumLayers> layers;
    };

    TNDrumCellProcessor();
    ~TNDrumCellProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "TN Drum Cell"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState& getAPVTS() { return apvts; }
    std::shared_ptr<const tndrum::DrumCatalog> getCatalog() const;
    Snapshot getSnapshot() const;
    int getActiveLayersMask() const;

    // Layer & sample selection actions (thread-safe)
    void setActiveLayer(int layerIndex);
    void clearLayer(int layerIndex);
    void toggleLayerMute(int layerIndex);
    void selectCellOrCycle(int cell, bool audition);
    void selectPoint(int pointIndex, bool audition);
    void stepVariation(int delta, bool audition);
    void randomizeSample(bool audition);
    void triggerAudition(float velocity = 0.88f, int singleLayerOnly = -1);
    void reloadCatalog();
    void loadSampleDirectlyForTest(int layerIndex, const juce::File& file, float anchorMs = 0.0f);

    // Persisted UI preferences
    std::atomic<bool> hoverAudition { false };
    std::atomic<bool> largeMode { false };
    std::atomic<float> lastOutputPeak { 0.0f };
    std::atomic<int> activeVoiceCount { 0 };
    std::atomic<uint32_t> stateRevision { 0 };

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

private:
    struct AudioLayerConfig {
        bool enabled = false;
        bool muted = false;
        float levelGain = 1.0f;
        float pitchRatio = 1.0f;
        float offsetMs = 0.0f;
        float attackMs = 0.0f;
        float decayMs = 4000.0f;
        float tone = 0.0f;
        float phaseSign = 1.0f;
        std::shared_ptr<const DecodedSample> sample;
    };

    struct Voice {
        bool active = false;
        int layerIndex = 0;
        std::shared_ptr<const DecodedSample> sample;
        double position = 0.0;
        int delayRemaining = 0;
        int microFadeSamples = 0;
        float velocity = 1.0f;
        int samplesPlayed = 0;
        float envGain = 1.0f;
        float releaseGain = 1.0f;
        bool releasing = false;

        // Per-voice snapshot of layer shaping
        float levelGain = 1.0f;
        double pitchRatio = 1.0;
        int attackSamples = 0;
        bool useDecay = false;
        float decayCoeff = 1.0f;
        bool useLP = false;
        bool useHP = false;
        float filterG = 0.0f;
        float phaseSign = 1.0f;
        float lpZ1L = 0.0f, lpZ2L = 0.0f, lpZ1R = 0.0f, lpZ2R = 0.0f;
    };

    class SampleLoaderThread : public juce::Thread {
    public:
        explicit SampleLoaderThread(TNDrumCellProcessor& owner);
        void requestLoad(int layerIdx, const juce::String& path, const juce::String& name,
                         const juce::String& pack, int durMs, float trimMs, float anchorMs, bool auditionAfter);
        void run() override;

    private:
        struct Request {
            bool pending = false;
            juce::String path, name, pack;
            int durMs = 0;
            float trimMs = 0.0f;
            float anchorMs = 0.0f;
            bool audition = false;
        };

        TNDrumCellProcessor& owner;
        juce::AudioFormatManager formatManager;
        std::mutex reqMutex;
        std::array<Request, kNumLayers> pendingReqs;

        std::deque<std::shared_ptr<const DecodedSample>> lruCache;
        std::shared_ptr<const DecodedSample> findInCache(const juce::String& path);
        void putInCache(std::shared_ptr<const DecodedSample> s);
    };

    void parameterChanged(const juce::String& parameterID, float newValue) override;
    void syncParamsFromActiveLayer();
    void resolveLayerAndQueue(int layerIdx, bool auditionAfter);
    void recomputeAutoPhase();
    void pushAudioConfig();
    void setParamValue(const juce::String& id, float plainVal);

    void triggerHit(float velocity, int singleLayerOnly, int alignMode);
    void launchLayerVoice(int layerIdx, const AudioLayerConfig& cfg, float velocity,
                          double startPos, int delaySamples, int microFadeSamples);
    void retireSampleFromAudio(std::shared_ptr<const DecodedSample>&& old);
    void drainRetiredSamples();

    juce::AudioProcessorValueTreeState apvts;

    mutable std::mutex catalogMutex;
    std::shared_ptr<const tndrum::DrumCatalog> catalog;

    mutable std::mutex stateMutex;
    Snapshot snapshot;
    std::array<std::shared_ptr<const DecodedSample>, kNumLayers> decodedLayers;
    std::atomic<bool> suppressParamCallbacks { false };

    // Audio-thread double-buffered layer configs
    juce::SpinLock audioCfgLock;
    std::array<AudioLayerConfig, kNumLayers> pendingAudioCfg;
    std::array<AudioLayerConfig, kNumLayers> activeAudioCfg;
    bool audioCfgDirty = false;

    // Sample retirement queue so audio thread never frees audio buffers
    static constexpr int kRetireSlots = 64;
    juce::SpinLock retireLock;
    std::array<std::shared_ptr<const DecodedSample>, kRetireSlots> retiredSamples;
    int retireCount = 0;

    std::array<Voice, kMaxVoices> voices;
    double currentSampleRate = 44100.0;
    std::atomic<float> pendingAuditionVel { 0.0f };
    std::atomic<int> pendingAuditionLayer { -1 };

    std::unique_ptr<SampleLoaderThread> loaderThread;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TNDrumCellProcessor)
};
