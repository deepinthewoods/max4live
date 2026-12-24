#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>

namespace {
constexpr float kPi = 3.14159265358979323846f;

inline float hermiteSample(const float* data, int numSamples, double pos) noexcept {
    int i1 = static_cast<int>(pos);
    if (i1 < 0 || i1 >= numSamples)
        return 0.0f;
    float frac = static_cast<float>(pos - static_cast<double>(i1));
    int i0 = juce::jmax(0, i1 - 1);
    int i2 = juce::jmin(numSamples - 1, i1 + 1);
    int i3 = juce::jmin(numSamples - 1, i1 + 2);

    float y0 = data[i0];
    float y1 = data[i1];
    float y2 = data[i2];
    float y3 = data[i3];

    float c0 = y1;
    float c1 = 0.5f * (y2 - y0);
    float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}

// Compute low-passed (<250Hz) cross-correlation around perceptual anchors to detect out-of-phase layering
bool shouldFlipLowEndPhase(const TNDrumCellProcessor::DecodedSample& ref,
                           const TNDrumCellProcessor::DecodedSample& other) {
    const int nRef = ref.audio.getNumSamples();
    const int nOth = other.audio.getNumSamples();
    if (nRef < 64 || nOth < 64)
        return false;

    const double sr = 44100.0;
    const int winLen = static_cast<int>(sr * 0.025); // first 25 ms around impact
    const float lpG = 1.0f - std::exp(-2.0f * kPi * 240.0f / static_cast<float>(sr));
    const double stepRef = ref.sampleRate / sr;
    const double stepOth = other.sampleRate / sr;

    double posRef = static_cast<double>(juce::jmax(0, ref.anchorSample - static_cast<int>(ref.sampleRate * 0.002)));
    double posOth = static_cast<double>(juce::jmax(0, other.anchorSample - static_cast<int>(other.sampleRate * 0.002)));

    const float* rPtr = ref.audio.getReadPointer(0);
    const float* oPtr = other.audio.getReadPointer(0);

    float lpR = 0.0f, lpO = 0.0f;
    double dot = 0.0, eR = 0.0, eO = 0.0;

    for (int i = 0; i < winLen; ++i) {
        if (posRef >= nRef - 1 || posOth >= nOth - 1)
            break;
        float srVal = hermiteSample(rPtr, nRef, posRef);
        float soVal = hermiteSample(oPtr, nOth, posOth);
        lpR += lpG * (srVal - lpR);
        lpO += lpG * (soVal - lpO);
        dot += static_cast<double>(lpR * lpO);
        eR += static_cast<double>(lpR * lpR);
        eO += static_cast<double>(lpO * lpO);
        posRef += stepRef;
        posOth += stepOth;
    }

    double denom = std::sqrt(eR * eO);
    if (denom < 1e-6)
        return false;
    // Flip polarity if low-end correlation is clearly negative
    return (dot / denom) < -0.15;
}
} // namespace

// =============================================================================
// Background Sample Loader Thread (6-layer queue + 64-entry LRU Cache)
// =============================================================================

TNDrumCellProcessor::SampleLoaderThread::SampleLoaderThread(TNDrumCellProcessor& o)
    : juce::Thread("TNDrumCellLoader"), owner(o) {
    formatManager.registerBasicFormats();
    startThread(juce::Thread::Priority::normal);
}

void TNDrumCellProcessor::SampleLoaderThread::requestLoad(
    int layerIdx, const juce::String& path, const juce::String& name,
    const juce::String& pack, int durMs, float trimMs, float anchorMs, bool auditionAfter) {
    if (layerIdx < 0 || layerIdx >= kNumLayers)
        return;
    {
        std::lock_guard<std::mutex> lock(reqMutex);
        auto& r = pendingReqs[static_cast<size_t>(layerIdx)];
        r.path = path;
        r.name = name;
        r.pack = pack;
        r.durMs = durMs;
        r.trimMs = trimMs;
        r.anchorMs = anchorMs;
        r.audition = auditionAfter;
        r.pending = true;
    }
    notify();
}

std::shared_ptr<const TNDrumCellProcessor::DecodedSample>
TNDrumCellProcessor::SampleLoaderThread::findInCache(const juce::String& path) {
    for (auto it = lruCache.begin(); it != lruCache.end(); ++it) {
        if ((*it)->path == path) {
            auto found = *it;
            lruCache.erase(it);
            lruCache.push_front(found);
            return found;
        }
    }
    return nullptr;
}

void TNDrumCellProcessor::SampleLoaderThread::putInCache(std::shared_ptr<const DecodedSample> s) {
    if (!s) return;
    for (auto it = lruCache.begin(); it != lruCache.end(); ++it) {
        if ((*it)->path == s->path) {
            lruCache.erase(it);
            break;
        }
    }
    lruCache.push_front(std::move(s));
    while (lruCache.size() > 64)
        lruCache.pop_back();
}

void TNDrumCellProcessor::SampleLoaderThread::run() {
    while (!threadShouldExit()) {
        owner.drainRetiredSamples();

        int layerIdx = -1;
        Request req;
        {
            std::lock_guard<std::mutex> lock(reqMutex);
            for (int i = 0; i < kNumLayers; ++i) {
                if (pendingReqs[static_cast<size_t>(i)].pending) {
                    layerIdx = i;
                    req = pendingReqs[static_cast<size_t>(i)];
                    pendingReqs[static_cast<size_t>(i)].pending = false;
                    break;
                }
            }
        }

        if (layerIdx < 0) {
            wait(120);
            continue;
        }

        if (req.path.isEmpty())
            continue;

        auto decoded = findInCache(req.path);
        if (!decoded) {
            juce::File file(req.path);
            if (file.existsAsFile()) {
                std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(file));
                if (reader != nullptr && reader->lengthInSamples > 0) {
                    const double sr = reader->sampleRate > 0.0 ? reader->sampleRate : 44100.0;
                    const int maxFrames = static_cast<int>(juce::jmin<juce::int64>(
                        reader->lengthInSamples, static_cast<juce::int64>(sr * 6.0)));
                    const int numCh = juce::jlimit(1, 2, static_cast<int>(reader->numChannels));

                    auto smp = std::make_shared<DecodedSample>();
                    smp->audio.setSize(numCh, maxFrames);
                    reader->read(&smp->audio, 0, maxFrames, 0, true, numCh > 1);
                    smp->sampleRate = sr;
                    smp->path = req.path;
                    smp->name = req.name;
                    smp->pack = req.pack;
                    smp->durationMs = req.durMs > 0 ? req.durMs : static_cast<int>(maxFrames / sr * 1000.0);

                    // Non-destructive dead-silence trim using pre-analyzed trimMs (or fallback -54 dB scan)
                    float peak = smp->audio.getMagnitude(0, maxFrames);
                    if (peak > 1e-4f) {
                        int startOff = 0;
                        if (req.trimMs > 0.1f) {
                            startOff = juce::jlimit(0, juce::jmax(0, maxFrames - 64),
                                                    static_cast<int>(req.trimMs * 0.001 * sr));
                        } else {
                            const float thresh = peak * 0.002f; // -54 dB
                            for (int i = 0; i < maxFrames - 64; ++i) {
                                float v = std::abs(smp->audio.getSample(0, i));
                                if (numCh > 1) v = juce::jmax(v, std::abs(smp->audio.getSample(1, i)));
                                if (v >= thresh) {
                                    startOff = juce::jmax(0, i - static_cast<int>(sr * 0.001));
                                    break;
                                }
                            }
                        }

                        if (startOff > 16) {
                            int trimmedLen = maxFrames - startOff;
                            juce::AudioBuffer<float> trimmed(numCh, trimmedLen);
                            for (int ch = 0; ch < numCh; ++ch)
                                trimmed.copyFrom(ch, 0, smp->audio, ch, startOff, trimmedLen);
                            smp->audio = std::move(trimmed);
                        }

                        // Compute or store perceptual impact anchor in samples (relative to trimmed start)
                        float anMs = req.anchorMs;
                        if (anMs <= 0.0f && req.trimMs <= 0.0f) {
                            // Runtime fallback anchor scan if sample wasn't from catalog
                            const int n = smp->audio.getNumSamples();
                            const int searchN = juce::jmin(n, static_cast<int>(sr * 0.045));
                            const int winN = juce::jmax(16, static_cast<int>(sr * 0.002));
                            if (searchN > winN) {
                                float maxE = 1e-12f;
                                std::vector<float> energies(static_cast<size_t>(searchN - winN), 0.0f);
                                const float* p0 = smp->audio.getReadPointer(0);
                                float runSum = 0.0f;
                                for (int i = 0; i < winN; ++i) runSum += p0[i] * p0[i];
                                for (int i = 0; i < searchN - winN; ++i) {
                                    energies[static_cast<size_t>(i)] = runSum / static_cast<float>(winN);
                                    if (energies[static_cast<size_t>(i)] > maxE) maxE = energies[static_cast<size_t>(i)];
                                    runSum += p0[i + winN] * p0[i + winN] - p0[i] * p0[i];
                                }
                                int hitIdx = 0;
                                for (int i = 0; i < static_cast<int>(energies.size()); ++i) {
                                    if (energies[static_cast<size_t>(i)] >= maxE * 0.35f) {
                                        hitIdx = i;
                                        break;
                                    }
                                }
                                anMs = juce::jlimit(0.0f, 35.0f, static_cast<float>(hitIdx / sr * 1000.0));
                            }
                        }
                        smp->anchorMs = juce::jlimit(0.0f, 35.0f, anMs);
                        smp->anchorSample = juce::jlimit(0, juce::jmax(0, smp->audio.getNumSamples() - 1),
                                                         static_cast<int>(smp->anchorMs * 0.001 * sr));

                        // Peak-normalize softly to -1 dB so browsing and layering feel consistent
                        float normGain = juce::jlimit(0.25f, 4.0f, 0.89f / peak);
                        smp->audio.applyGain(normGain);
                    }

                    putInCache(smp);
                    decoded = std::move(smp);
                }
            }
        }

        if (decoded) {
            {
                std::lock_guard<std::mutex> lock(owner.stateMutex);
                owner.decodedLayers[static_cast<size_t>(layerIdx)] = decoded;
            }
            owner.recomputeAutoPhase();
            owner.pushAudioConfig();
            if (req.audition)
                owner.triggerAudition(0.88f, -1); // Audition full composite stack so you hear how layers blend!
        }
    }
}

// =============================================================================
// Processor
// =============================================================================

juce::AudioProcessorValueTreeState::ParameterLayout TNDrumCellProcessor::createParameterLayout() {
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    // Layer selector + active-layer sample selection
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID("activeLayer", 1), "Active Layer", 0, kNumLayers - 1, 0));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("layerEnabled", 1), "Layer Enabled", true));
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID("layersMask", 1), "Layers Mask", 0, (1 << kNumLayers) - 1, 1));
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("category", 1), "Category", tndrum::DrumCatalog::defaultCategories(), 0));
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("mapMode", 1), "Map Mode", juce::StringArray{ "Axes (Tone x Length)", "UMAP Similarity" }, 0));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("cc0Only", 1), "CC0 Only", false));
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID("cell", 1), "Grid Cell", 0, 24, 12));
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID("variation", 1), "Variation", 0, 127, 0));

    // Alignment & phase engine
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("alignMode", 1), "Transient Align",
        juce::StringArray{ "Smart Align", "Tight (0ms)", "Raw" }, 0));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("autoPhase", 1), "Auto Phase", true));

    // Active-layer shaping (mirrors snapshot.layers[activeLayer])
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("level", 1), "Layer Level", juce::NormalisableRange<float>(-24.0f, 6.0f, 0.1f), 0.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("pitch", 1), "Pitch", juce::NormalisableRange<float>(-24.0f, 24.0f, 0.01f), 0.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("offset", 1), "Time Offset", juce::NormalisableRange<float>(-20.0f, 40.0f, 0.1f), 0.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("attack", 1), "Attack", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f, 0.45f), 0.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("decay", 1), "Decay", juce::NormalisableRange<float>(10.0f, 4000.0f, 1.0f, 0.35f), 4000.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("tone", 1), "Tone Filter", juce::NormalisableRange<float>(-1.0f, 1.0f, 0.005f), 0.0f));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("phaseInvert", 1), "Phase Invert", false));

    // Master output shaping
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("drive", 1), "Drive", juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), 0.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("velSens", 1), "Vel Sens", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.75f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("gain", 1), "Master Gain", juce::NormalisableRange<float>(-24.0f, 12.0f, 0.1f), 0.0f));

    return { params.begin(), params.end() };
}

TNDrumCellProcessor::TNDrumCellProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "PARAMS", createParameterLayout()) {
    catalog = tndrum::DrumCatalog::getShared(false);
    snapshot.layers[0].enabled = true; // Layer 1 active by default; L2..L6 enabled when assigned
    loaderThread = std::make_unique<SampleLoaderThread>(*this);

    for (const auto& id : { "activeLayer", "layerEnabled", "category", "mapMode", "cc0Only", "cell", "variation",
                            "alignMode", "autoPhase", "level", "pitch", "offset", "attack", "decay", "tone", "phaseInvert" })
        apvts.addParameterListener(id, this);

    resolveLayerAndQueue(0, false);
}

TNDrumCellProcessor::~TNDrumCellProcessor() {
    for (const auto& id : { "activeLayer", "layerEnabled", "category", "mapMode", "cc0Only", "cell", "variation",
                            "alignMode", "autoPhase", "level", "pitch", "offset", "attack", "decay", "tone", "phaseInvert" })
        apvts.removeParameterListener(id, this);

    if (loaderThread)
        loaderThread->stopThread(2000);
    drainRetiredSamples();
}

void TNDrumCellProcessor::prepareToPlay(double sampleRate, int) {
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    for (auto& v : voices)
        v.active = false;
    pushAudioConfig();
}

void TNDrumCellProcessor::releaseResources() {
    for (auto& v : voices) {
        v.active = false;
        v.sample.reset();
    }
    for (auto& c : activeAudioCfg)
        c.sample.reset();
}

bool TNDrumCellProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    const auto& out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void TNDrumCellProcessor::retireSampleFromAudio(std::shared_ptr<const DecodedSample>&& old) {
    if (!old) return;
    if (retireLock.tryEnter()) {
        if (retireCount < kRetireSlots)
            retiredSamples[static_cast<size_t>(retireCount++)] = std::move(old);
        retireLock.exit();
    }
}

void TNDrumCellProcessor::drainRetiredSamples() {
    std::array<std::shared_ptr<const DecodedSample>, kRetireSlots> tmp;
    int count = 0;
    {
        const juce::SpinLock::ScopedLockType sl(retireLock);
        count = retireCount;
        for (int i = 0; i < count; ++i)
            tmp[static_cast<size_t>(i)] = std::move(retiredSamples[static_cast<size_t>(i)]);
        retireCount = 0;
    }
}

void TNDrumCellProcessor::launchLayerVoice(int layerIdx, const AudioLayerConfig& cfg, float velocity,
                                           double startPos, int delaySamples, int microFadeSamples) {
    if (!cfg.sample || cfg.sample->audio.getNumSamples() < 4)
        return;

    int slot = -1;
    int maxAge = -1;
    for (int i = 0; i < kMaxVoices; ++i) {
        if (!voices[static_cast<size_t>(i)].active) {
            slot = i;
            break;
        }
        if (voices[static_cast<size_t>(i)].samplesPlayed > maxAge) {
            maxAge = voices[static_cast<size_t>(i)].samplesPlayed;
            slot = i;
        }
    }
    if (slot < 0) slot = 0;

    auto& v = voices[static_cast<size_t>(slot)];
    if (v.sample && v.sample.get() != cfg.sample.get())
        retireSampleFromAudio(std::move(v.sample));

    v.active = true;
    v.layerIndex = layerIdx;
    v.sample = cfg.sample;
    v.position = juce::jlimit(0.0, static_cast<double>(juce::jmax(0, cfg.sample->audio.getNumSamples() - 2)), startPos);
    v.delayRemaining = juce::jmax(0, delaySamples);
    v.microFadeSamples = juce::jmax(0, microFadeSamples);
    v.velocity = juce::jlimit(0.05f, 1.0f, velocity);
    v.samplesPlayed = 0;
    v.envGain = 1.0f;
    v.releaseGain = 1.0f;
    v.releasing = false;

    v.levelGain = cfg.levelGain;
    v.pitchRatio = static_cast<double>(cfg.pitchRatio);
    v.attackSamples = static_cast<int>(cfg.attackMs * 0.001 * currentSampleRate);
    v.useDecay = (cfg.decayMs < 3950.0f);
    int decaySmp = juce::jmax(16, static_cast<int>(cfg.decayMs * 0.001 * currentSampleRate));
    v.decayCoeff = v.useDecay ? std::exp(-5.0f / static_cast<float>(decaySmp)) : 1.0f;

    v.useLP = (cfg.tone < -0.015f);
    v.useHP = (cfg.tone > 0.015f);
    v.filterG = 0.0f;
    if (v.useLP) {
        float norm = 1.0f + cfg.tone;
        float cutoff = 260.0f * std::pow(18000.0f / 260.0f, juce::jlimit(0.0f, 1.0f, norm));
        v.filterG = 1.0f - std::exp(-2.0f * kPi * cutoff / static_cast<float>(currentSampleRate));
    } else if (v.useHP) {
        float cutoff = 28.0f * std::pow(4500.0f / 28.0f, juce::jlimit(0.0f, 1.0f, cfg.tone));
        v.filterG = 1.0f - std::exp(-2.0f * kPi * cutoff / static_cast<float>(currentSampleRate));
    }

    v.phaseSign = cfg.phaseSign;
    v.lpZ1L = v.lpZ2L = v.lpZ1R = v.lpZ2R = 0.0f;
}

void TNDrumCellProcessor::triggerHit(float velocity, int singleLayerOnly, int alignMode) {
    // 1. Determine active playable layers & compute perceptual alignment reference
    float maxAnchorMs = 0.0f;
    float minManualOffsetMs = 0.0f;
    int playableCount = 0;

    for (int i = 0; i < kNumLayers; ++i) {
        if (singleLayerOnly >= 0 && i != singleLayerOnly)
            continue;
        const auto& cfg = activeAudioCfg[static_cast<size_t>(i)];
        if (!cfg.enabled || cfg.muted || !cfg.sample)
            continue;
        ++playableCount;
        if (cfg.sample->anchorMs > maxAnchorMs)
            maxAnchorMs = cfg.sample->anchorMs;
        if (cfg.offsetMs < minManualOffsetMs)
            minManualOffsetMs = cfg.offsetMs;
    }

    if (playableCount == 0)
        return;

    // Cap Smart Align look-ahead to 14 ms so live triggering stays snappy
    const float refAnchorMs = (alignMode == 0 && playableCount > 1) ? juce::jmin(14.0f, maxAnchorMs) : 0.0f;
    const float baseShiftMs = -minManualOffsetMs; // If any layer has negative offset (pre-flam), shift others slightly later

    for (int i = 0; i < kNumLayers; ++i) {
        if (singleLayerOnly >= 0 && i != singleLayerOnly)
            continue;
        const auto& cfg = activeAudioCfg[static_cast<size_t>(i)];
        if (!cfg.enabled || cfg.muted || !cfg.sample)
            continue;

        const double smpSr = cfg.sample->sampleRate;
        double startPos = 0.0;
        float alignDelayMs = 0.0f;
        int microFade = 0;

        if (alignMode == 0) {
            // Smart Align: preserve pre-transients up to refAnchorMs, align impact peaks exactly!
            if (playableCount > 1) {
                if (cfg.sample->anchorMs <= refAnchorMs) {
                    alignDelayMs = refAnchorMs - cfg.sample->anchorMs;
                } else {
                    float skipMs = cfg.sample->anchorMs - refAnchorMs;
                    startPos = skipMs * 0.001 * smpSr;
                    microFade = static_cast<int>(currentSampleRate * 0.002);
                }
            }
        } else if (alignMode == 1) {
            // Tight (0ms latency): start right at transient rise (1.5 ms before anchor) with micro fade-in
            float tightSkipMs = juce::jmax(0.0f, cfg.sample->anchorMs - 1.5f);
            if (tightSkipMs > 0.2f) {
                startPos = tightSkipMs * 0.001 * smpSr;
                microFade = static_cast<int>(currentSampleRate * 0.0015);
            }
        }
        // alignMode == 2 (Raw): startPos = 0, alignDelayMs = 0

        float totalDelayMs = juce::jmax(0.0f, alignDelayMs + cfg.offsetMs + baseShiftMs);
        int delaySmp = static_cast<int>(totalDelayMs * 0.001 * currentSampleRate);

        launchLayerVoice(i, cfg, velocity, startPos, delaySmp, microFade);
    }
}

void TNDrumCellProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    // Wait-free refresh of 6-layer audio configs
    if (audioCfgLock.tryEnter()) {
        if (audioCfgDirty) {
            for (int i = 0; i < kNumLayers; ++i) {
                auto old = std::move(activeAudioCfg[static_cast<size_t>(i)].sample);
                activeAudioCfg[static_cast<size_t>(i)] = pendingAudioCfg[static_cast<size_t>(i)];
                if (old && old.get() != activeAudioCfg[static_cast<size_t>(i)].sample.get())
                    retireSampleFromAudio(std::move(old));
            }
            audioCfgDirty = false;
        }
        audioCfgLock.exit();
    }

    const int numSamples = buffer.getNumSamples();
    const int numOutCh = buffer.getNumChannels();

    const int alignMode = static_cast<int>(apvts.getRawParameterValue("alignMode")->load());
    const float driveVal = apvts.getRawParameterValue("drive")->load();
    const float velSens = apvts.getRawParameterValue("velSens")->load();
    const float gainDb = apvts.getRawParameterValue("gain")->load();
    const float masterGain = juce::Decibels::decibelsToGain(gainDb);
    const float driveGain = 1.0f + driveVal * 5.0f;
    const float driveComp = 1.0f / std::tanh(driveGain);

    // Handle UI audition request
    float audVel = pendingAuditionVel.exchange(0.0f);
    if (audVel > 0.0f) {
        int audLayer = pendingAuditionLayer.exchange(-1);
        for (auto& v : voices)
            if (v.active) v.releasing = true;
        triggerHit(audVel, audLayer, alignMode);
    }

    // Collect sample-accurate MIDI note-on events
    struct NoteEvent { int offset; float vel; };
    std::array<NoteEvent, 32> events;
    int numEvents = 0;
    for (const auto meta : midiMessages) {
        const auto msg = meta.getMessage();
        if (msg.isNoteOn() && numEvents < 32) {
            events[static_cast<size_t>(numEvents++)] = {
                juce::jlimit(0, juce::jmax(0, numSamples - 1), meta.samplePosition),
                msg.getFloatVelocity()
            };
        }
    }

    float* outL = numOutCh > 0 ? buffer.getWritePointer(0) : nullptr;
    float* outR = numOutCh > 1 ? buffer.getWritePointer(1) : outL;
    int nextEvt = 0;
    float blockPeak = 0.0f;

    for (int s = 0; s < numSamples; ++s) {
        while (nextEvt < numEvents && events[static_cast<size_t>(nextEvt)].offset <= s) {
            triggerHit(events[static_cast<size_t>(nextEvt)].vel, -1, alignMode);
            ++nextEvt;
        }

        float sumL = 0.0f;
        float sumR = 0.0f;

        for (auto& v : voices) {
            if (!v.active || !v.sample)
                continue;

            if (v.delayRemaining > 0) {
                --v.delayRemaining;
                continue;
            }

            const auto& smp = *v.sample;
            const int smpLen = smp.audio.getNumSamples();
            const int smpCh = smp.audio.getNumChannels();
            const double step = (smp.sampleRate / currentSampleRate) * v.pitchRatio;

            if (v.position >= static_cast<double>(smpLen - 1)) {
                v.active = false;
                continue;
            }

            float l = hermiteSample(smp.audio.getReadPointer(0), smpLen, v.position) * v.phaseSign;
            float r = ((smpCh > 1) ? hermiteSample(smp.audio.getReadPointer(1), smpLen, v.position) * v.phaseSign : l);

            float attEnv = 1.0f;
            int effAtt = juce::jmax(v.attackSamples, v.microFadeSamples);
            if (effAtt > 0 && v.samplesPlayed < effAtt)
                attEnv = static_cast<float>(v.samplesPlayed) / static_cast<float>(effAtt);

            if (v.useDecay && v.samplesPlayed > v.attackSamples) {
                v.envGain *= v.decayCoeff;
                if (v.envGain < 0.0005f) {
                    v.active = false;
                    continue;
                }
            }

            if (v.releasing) {
                v.releaseGain *= 0.985f;
                if (v.releaseGain < 0.001f) {
                    v.active = false;
                    continue;
                }
            }

            if (v.useLP) {
                v.lpZ1L += v.filterG * (l - v.lpZ1L);
                v.lpZ2L += v.filterG * (v.lpZ1L - v.lpZ2L);
                l = v.lpZ2L;
                v.lpZ1R += v.filterG * (r - v.lpZ1R);
                v.lpZ2R += v.filterG * (v.lpZ1R - v.lpZ2R);
                r = v.lpZ2R;
            } else if (v.useHP) {
                v.lpZ1L += v.filterG * (l - v.lpZ1L);
                float hp1L = l - v.lpZ1L;
                v.lpZ2L += v.filterG * (hp1L - v.lpZ2L);
                l = hp1L - v.lpZ2L;

                v.lpZ1R += v.filterG * (r - v.lpZ1R);
                float hp1R = r - v.lpZ1R;
                v.lpZ2R += v.filterG * (hp1R - v.lpZ2R);
                r = hp1R - v.lpZ2R;
            }

            const float velGain = (1.0f - velSens) + velSens * v.velocity;
            const float g = attEnv * v.envGain * v.releaseGain * velGain * v.levelGain;
            sumL += l * g;
            sumR += r * g;

            v.position += step;
            ++v.samplesPlayed;
        }

        if (driveVal > 0.005f) {
            sumL = std::tanh(sumL * driveGain) * driveComp;
            sumR = std::tanh(sumR * driveGain) * driveComp;
        }

        sumL *= masterGain;
        sumR *= masterGain;

        if (outL) outL[s] = sumL;
        if (outR && outR != outL) outR[s] = sumR;

        blockPeak = juce::jmax(blockPeak, juce::jmax(std::abs(sumL), std::abs(sumR)));
    }

    int activeCnt = 0;
    for (const auto& v : voices)
        if (v.active) ++activeCnt;
    activeVoiceCount.store(activeCnt, std::memory_order_relaxed);

    float prevPeak = lastOutputPeak.load(std::memory_order_relaxed);
    lastOutputPeak.store(juce::jmax(blockPeak, prevPeak * 0.85f), std::memory_order_relaxed);
}

// =============================================================================
// 6-Layer State, Auto-Phase & Selection Control
// =============================================================================

std::shared_ptr<const tndrum::DrumCatalog> TNDrumCellProcessor::getCatalog() const {
    std::lock_guard<std::mutex> lock(catalogMutex);
    return catalog;
}

TNDrumCellProcessor::Snapshot TNDrumCellProcessor::getSnapshot() const {
    std::lock_guard<std::mutex> lock(stateMutex);
    return snapshot;
}

int TNDrumCellProcessor::getActiveLayersMask() const {
    std::lock_guard<std::mutex> lock(stateMutex);
    int mask = 0;
    for (int i = 0; i < kNumLayers; ++i)
        if (snapshot.layers[static_cast<size_t>(i)].enabled && !snapshot.layers[static_cast<size_t>(i)].muted)
            mask |= (1 << i);
    return mask;
}

void TNDrumCellProcessor::setParamValue(const juce::String& id, float plainVal) {
    if (auto* p = apvts.getParameter(id)) {
        float norm = p->convertTo0to1(plainVal);
        p->setValueNotifyingHost(norm);
    }
}

void TNDrumCellProcessor::syncParamsFromActiveLayer() {
    LayerState ls;
    int activeL = 0;
    int mask = 0;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        activeL = snapshot.activeLayer;
        ls = snapshot.layers[static_cast<size_t>(activeL)];
        for (int i = 0; i < kNumLayers; ++i)
            if (snapshot.layers[static_cast<size_t>(i)].enabled)
                mask |= (1 << i);
    }

    suppressParamCallbacks.store(true);
    setParamValue("activeLayer", static_cast<float>(activeL));
    setParamValue("layerEnabled", ls.enabled ? 1.0f : 0.0f);
    setParamValue("layersMask", static_cast<float>(mask));
    setParamValue("category", static_cast<float>(ls.categoryIndex));
    setParamValue("cell", static_cast<float>(ls.cell));
    setParamValue("variation", static_cast<float>(juce::jlimit(0, 127, ls.variation)));
    setParamValue("level", ls.levelDb);
    setParamValue("pitch", ls.pitchSt);
    setParamValue("offset", ls.offsetMs);
    setParamValue("attack", ls.attackMs);
    setParamValue("decay", ls.decayMs);
    setParamValue("tone", ls.tone);
    setParamValue("phaseInvert", ls.phaseInvert ? 1.0f : 0.0f);
    suppressParamCallbacks.store(false);
}

void TNDrumCellProcessor::recomputeAutoPhase() {
    std::lock_guard<std::mutex> lock(stateMutex);
    const bool doAuto = snapshot.autoPhase;
    auto ref = decodedLayers[0];
    snapshot.layers[0].autoPhaseFlipped = false;

    for (int i = 1; i < kNumLayers; ++i) {
        auto& ls = snapshot.layers[static_cast<size_t>(i)];
        auto smp = decodedLayers[static_cast<size_t>(i)];
        if (doAuto && ref && smp && ls.enabled)
            ls.autoPhaseFlipped = shouldFlipLowEndPhase(*ref, *smp);
        else
            ls.autoPhaseFlipped = false;
    }
    stateRevision.fetch_add(1, std::memory_order_release);
}

void TNDrumCellProcessor::pushAudioConfig() {
    std::array<AudioLayerConfig, kNumLayers> built;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        for (int i = 0; i < kNumLayers; ++i) {
            const auto& ls = snapshot.layers[static_cast<size_t>(i)];
            auto& c = built[static_cast<size_t>(i)];
            c.enabled = ls.enabled;
            c.muted = ls.muted;
            c.levelGain = juce::Decibels::decibelsToGain(ls.levelDb);
            c.pitchRatio = std::pow(2.0f, ls.pitchSt / 12.0f);
            c.offsetMs = ls.offsetMs;
            c.attackMs = ls.attackMs;
            c.decayMs = ls.decayMs;
            c.tone = ls.tone;
            bool flip = ls.phaseInvert ^ ls.autoPhaseFlipped;
            c.phaseSign = flip ? -1.0f : 1.0f;
            c.sample = decodedLayers[static_cast<size_t>(i)];
        }
    }

    const juce::SpinLock::ScopedLockType sl(audioCfgLock);
    pendingAudioCfg = std::move(built);
    audioCfgDirty = true;
}

void TNDrumCellProcessor::parameterChanged(const juce::String& parameterID, float newValue) {
    if (suppressParamCallbacks.load())
        return;

    if (parameterID == "activeLayer") {
        int nl = juce::jlimit(0, kNumLayers - 1, static_cast<int>(std::round(newValue)));
        {
            std::lock_guard<std::mutex> lock(stateMutex);
            snapshot.activeLayer = nl;
        }
        syncParamsFromActiveLayer();
        stateRevision.fetch_add(1, std::memory_order_release);
        return;
    }

    if (parameterID == "mapMode" || parameterID == "cc0Only") {
        int activeL = 0;
        {
            std::lock_guard<std::mutex> lock(stateMutex);
            snapshot.mapMode = static_cast<int>(apvts.getRawParameterValue("mapMode")->load());
            snapshot.cc0Only = apvts.getRawParameterValue("cc0Only")->load() >= 0.5f;
            activeL = snapshot.activeLayer;
        }
        resolveLayerAndQueue(activeL, false);
        return;
    }

    if (parameterID == "alignMode") {
        {
            std::lock_guard<std::mutex> lock(stateMutex);
            snapshot.alignMode = static_cast<int>(std::round(newValue));
        }
        stateRevision.fetch_add(1, std::memory_order_release);
        return;
    }

    if (parameterID == "autoPhase") {
        {
            std::lock_guard<std::mutex> lock(stateMutex);
            snapshot.autoPhase = (newValue >= 0.5f);
        }
        recomputeAutoPhase();
        pushAudioConfig();
        return;
    }

    if (parameterID == "layerEnabled") {
        int activeL = 0;
        {
            std::lock_guard<std::mutex> lock(stateMutex);
            activeL = snapshot.activeLayer;
        }
        if (newValue < 0.5f) {
            clearLayer(activeL);
        } else {
            {
                std::lock_guard<std::mutex> lock(stateMutex);
                snapshot.layers[static_cast<size_t>(activeL)].enabled = true;
                snapshot.layers[static_cast<size_t>(activeL)].muted = false;
            }
            resolveLayerAndQueue(activeL, false);
        }
        syncParamsFromActiveLayer();
        return;
    }

    // Active-layer parameters
    int activeL = 0;
    bool needsSampleResolve = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        activeL = snapshot.activeLayer;
        auto& ls = snapshot.layers[static_cast<size_t>(activeL)];

        if (parameterID == "category") {
            ls.categoryIndex = static_cast<int>(std::round(newValue));
            ls.enabled = true;
            needsSampleResolve = true;
        } else if (parameterID == "cell") {
            ls.cell = juce::jlimit(0, 24, static_cast<int>(std::round(newValue)));
            ls.enabled = true;
            needsSampleResolve = true;
        } else if (parameterID == "variation") {
            ls.variation = juce::jlimit(0, 127, static_cast<int>(std::round(newValue)));
            ls.enabled = true;
            needsSampleResolve = true;
        } else if (parameterID == "level") {
            ls.levelDb = newValue;
        } else if (parameterID == "pitch") {
            ls.pitchSt = newValue;
        } else if (parameterID == "offset") {
            ls.offsetMs = newValue;
        } else if (parameterID == "attack") {
            ls.attackMs = newValue;
        } else if (parameterID == "decay") {
            ls.decayMs = newValue;
        } else if (parameterID == "tone") {
            ls.tone = newValue;
        } else if (parameterID == "phaseInvert") {
            ls.phaseInvert = (newValue >= 0.5f);
        }
    }

    if (needsSampleResolve) {
        resolveLayerAndQueue(activeL, false);
        syncParamsFromActiveLayer();
    } else {
        pushAudioConfig();
        stateRevision.fetch_add(1, std::memory_order_release);
    }
}

void TNDrumCellProcessor::resolveLayerAndQueue(int layerIdx, bool auditionAfter) {
    if (layerIdx < 0 || layerIdx >= kNumLayers)
        return;

    auto cat = getCatalog();
    juce::String path, name, pack;
    int durMs = 0;
    float trimMs = 0.0f, anchorMs = 0.0f;

    {
        std::lock_guard<std::mutex> lock(stateMutex);
        auto& ls = snapshot.layers[static_cast<size_t>(layerIdx)];
        if (!ls.enabled)
            return;

        if (cat && cat->loaded) {
            int bsz = 0, wv = 0;
            int pi = cat->resolvePointIndex(ls.categoryIndex, snapshot.mapMode, snapshot.cc0Only,
                                            ls.cell, ls.variation, &bsz, &wv);
            ls.bucketSize = bsz;
            ls.variation = wv;
            ls.pointIndex = pi;
            if (const auto* cmap = cat->getCategory(ls.categoryIndex);
                cmap != nullptr && pi >= 0 && pi < static_cast<int>(cmap->points.size())) {
                ls.sampleIndex = cmap->points[static_cast<size_t>(pi)].sampleIndex;
                if (const auto* s = cat->getSample(ls.sampleIndex)) {
                    ls.samplePath = s->path;
                    ls.sampleName = s->name;
                    ls.packName = s->pack;
                    ls.durationMs = s->durationMs;
                    ls.trimMs = s->trimMs;
                    ls.anchorMs = s->anchorMs;
                    path = s->path;
                    name = s->name;
                    pack = s->pack;
                    durMs = s->durationMs;
                    trimMs = s->trimMs;
                    anchorMs = s->anchorMs;
                }
            }
        }
    }

    stateRevision.fetch_add(1, std::memory_order_release);

    if (path.isNotEmpty() && loaderThread)
        loaderThread->requestLoad(layerIdx, path, name, pack, durMs, trimMs, anchorMs, auditionAfter);
}

void TNDrumCellProcessor::setActiveLayer(int layerIndex) {
    layerIndex = juce::jlimit(0, kNumLayers - 1, layerIndex);
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        snapshot.activeLayer = layerIndex;
    }
    syncParamsFromActiveLayer();
    stateRevision.fetch_add(1, std::memory_order_release);
}

void TNDrumCellProcessor::clearLayer(int layerIndex) {
    if (layerIndex < 0 || layerIndex >= kNumLayers)
        return;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        auto& ls = snapshot.layers[static_cast<size_t>(layerIndex)];
        ls.enabled = false;
        ls.muted = false;
        ls.pointIndex = -1;
        ls.sampleIndex = -1;
        ls.samplePath.clear();
        ls.sampleName.clear();
        ls.packName.clear();
        ls.durationMs = 0;
        ls.autoPhaseFlipped = false;
        decodedLayers[static_cast<size_t>(layerIndex)].reset();
    }
    recomputeAutoPhase();
    pushAudioConfig();
    syncParamsFromActiveLayer();
    stateRevision.fetch_add(1, std::memory_order_release);
}

void TNDrumCellProcessor::toggleLayerMute(int layerIndex) {
    if (layerIndex < 0 || layerIndex >= kNumLayers)
        return;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        auto& ls = snapshot.layers[static_cast<size_t>(layerIndex)];
        if (ls.enabled)
            ls.muted = !ls.muted;
    }
    pushAudioConfig();
    stateRevision.fetch_add(1, std::memory_order_release);
}

void TNDrumCellProcessor::selectCellOrCycle(int cell, bool audition) {
    cell = juce::jlimit(0, 24, cell);
    int activeL = 0;
    int newVar = 0;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        activeL = snapshot.activeLayer;
        auto& ls = snapshot.layers[static_cast<size_t>(activeL)];
        if (ls.enabled && cell == ls.cell && ls.bucketSize > 1)
            newVar = (ls.variation + 1) % ls.bucketSize;
        ls.enabled = true;
        ls.muted = false;
        ls.cell = cell;
        ls.variation = newVar;
    }

    suppressParamCallbacks.store(true);
    setParamValue("cell", static_cast<float>(cell));
    setParamValue("variation", static_cast<float>(juce::jlimit(0, 127, newVar)));
    suppressParamCallbacks.store(false);

    resolveLayerAndQueue(activeL, audition);
}

void TNDrumCellProcessor::selectPoint(int pointIndex, bool audition) {
    auto cat = getCatalog();
    if (!cat || !cat->loaded) return;

    int activeL = 0;
    int cell = 12;
    int var = 0;
    juce::String path, name, pack;
    int durMs = 0;
    float trimMs = 0.0f, anchorMs = 0.0f;

    {
        std::lock_guard<std::mutex> lock(stateMutex);
        activeL = snapshot.activeLayer;
        auto& ls = snapshot.layers[static_cast<size_t>(activeL)];
        const auto* cmap = cat->getCategory(ls.categoryIndex);
        if (!cmap || pointIndex < 0 || pointIndex >= static_cast<int>(cmap->points.size()))
            return;

        const auto& mp = cmap->points[static_cast<size_t>(pointIndex)];
        cell = tndrum::DrumCatalog::cellFromCoords(mp.getX(snapshot.mapMode), mp.getY(snapshot.mapMode));
        const auto& bucket = cmap->buckets[static_cast<size_t>(juce::jlimit(0, 1, snapshot.mapMode))]
                                         [snapshot.cc0Only ? 1 : 0][static_cast<size_t>(cell)];

        for (int i = 0; i < static_cast<int>(bucket.size()); ++i) {
            if (bucket[static_cast<size_t>(i)] == pointIndex) {
                var = i;
                break;
            }
        }

        ls.enabled = true;
        ls.muted = false;
        ls.cell = cell;
        ls.variation = var;
        ls.bucketSize = static_cast<int>(bucket.size());
        ls.pointIndex = pointIndex;
        ls.sampleIndex = mp.sampleIndex;
        if (const auto* s = cat->getSample(mp.sampleIndex)) {
            ls.samplePath = s->path;
            ls.sampleName = s->name;
            ls.packName = s->pack;
            ls.durationMs = s->durationMs;
            ls.trimMs = s->trimMs;
            ls.anchorMs = s->anchorMs;
            path = s->path;
            name = s->name;
            pack = s->pack;
            durMs = s->durationMs;
            trimMs = s->trimMs;
            anchorMs = s->anchorMs;
        }
    }

    suppressParamCallbacks.store(true);
    setParamValue("cell", static_cast<float>(cell));
    setParamValue("variation", static_cast<float>(juce::jlimit(0, 127, var)));
    suppressParamCallbacks.store(false);
    stateRevision.fetch_add(1, std::memory_order_release);

    if (path.isNotEmpty() && loaderThread)
        loaderThread->requestLoad(activeL, path, name, pack, durMs, trimMs, anchorMs, audition);
}

void TNDrumCellProcessor::stepVariation(int delta, bool audition) {
    int activeL = 0;
    int nextVar = 0;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        activeL = snapshot.activeLayer;
        auto& ls = snapshot.layers[static_cast<size_t>(activeL)];
        if (!ls.enabled || ls.bucketSize <= 1) {
            if (audition) triggerAudition(0.88f, -1);
            return;
        }
        nextVar = ((ls.variation + delta) % ls.bucketSize + ls.bucketSize) % ls.bucketSize;
        ls.variation = nextVar;
    }

    suppressParamCallbacks.store(true);
    setParamValue("variation", static_cast<float>(juce::jlimit(0, 127, nextVar)));
    suppressParamCallbacks.store(false);
    resolveLayerAndQueue(activeL, audition);
}

void TNDrumCellProcessor::randomizeSample(bool audition) {
    auto cat = getCatalog();
    if (!cat || !cat->loaded) return;

    int catIdx = 0;
    bool cc0 = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        catIdx = snapshot.layers[static_cast<size_t>(snapshot.activeLayer)].categoryIndex;
        cc0 = snapshot.cc0Only;
    }

    const auto* cmap = cat->getCategory(catIdx);
    if (!cmap || cmap->points.empty()) return;

    auto& rng = juce::Random::getSystemRandom();
    for (int tries = 0; tries < 32; ++tries) {
        int pi = rng.nextInt(static_cast<int>(cmap->points.size()));
        if (!cc0 || cat->samples[static_cast<size_t>(cmap->points[static_cast<size_t>(pi)].sampleIndex)].isCC0) {
            selectPoint(pi, audition);
            return;
        }
    }
}

void TNDrumCellProcessor::triggerAudition(float velocity, int singleLayerOnly) {
    pendingAuditionLayer.store(singleLayerOnly, std::memory_order_release);
    pendingAuditionVel.store(juce::jlimit(0.05f, 1.0f, velocity), std::memory_order_release);
}

void TNDrumCellProcessor::reloadCatalog() {
    auto fresh = tndrum::DrumCatalog::getShared(true);
    {
        std::lock_guard<std::mutex> lock(catalogMutex);
        catalog = std::move(fresh);
    }
    for (int i = 0; i < kNumLayers; ++i)
        resolveLayerAndQueue(i, false);
}

void TNDrumCellProcessor::loadSampleDirectlyForTest(int layerIndex, const juce::File& file, float anchorMs) {
    if (layerIndex < 0 || layerIndex >= kNumLayers)
        return;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        auto& ls = snapshot.layers[static_cast<size_t>(layerIndex)];
        ls.enabled = true;
        ls.muted = false;
        ls.samplePath = file.getFullPathName();
        ls.sampleName = file.getFileNameWithoutExtension();
        ls.packName = "Test";
        ls.anchorMs = anchorMs;
    }
    if (loaderThread)
        loaderThread->requestLoad(layerIndex, file.getFullPathName(), file.getFileNameWithoutExtension(),
                                  "Test", 100, 0.0f, anchorMs, false);
}

// =============================================================================
// Full 6-Layer State Save / Restore
// =============================================================================

void TNDrumCellProcessor::getStateInformation(juce::MemoryBlock& destData) {
    auto state = apvts.copyState();
    auto snap = getSnapshot();

    state.setProperty("hoverAudition", hoverAudition.load(), nullptr);
    state.setProperty("largeMode", largeMode.load(), nullptr);
    state.setProperty("snapActiveLayer", snap.activeLayer, nullptr);
    state.setProperty("snapAlignMode", snap.alignMode, nullptr);
    state.setProperty("snapAutoPhase", snap.autoPhase, nullptr);

    juce::ValueTree layersNode("LAYERS");
    for (int i = 0; i < kNumLayers; ++i) {
        const auto& ls = snap.layers[static_cast<size_t>(i)];
        juce::ValueTree ln("LAYER");
        ln.setProperty("idx", i, nullptr);
        ln.setProperty("enabled", ls.enabled, nullptr);
        ln.setProperty("muted", ls.muted, nullptr);
        ln.setProperty("cat", ls.categoryIndex, nullptr);
        ln.setProperty("cell", ls.cell, nullptr);
        ln.setProperty("var", ls.variation, nullptr);
        ln.setProperty("path", ls.samplePath, nullptr);
        ln.setProperty("level", ls.levelDb, nullptr);
        ln.setProperty("pitch", ls.pitchSt, nullptr);
        ln.setProperty("offset", ls.offsetMs, nullptr);
        ln.setProperty("attack", ls.attackMs, nullptr);
        ln.setProperty("decay", ls.decayMs, nullptr);
        ln.setProperty("tone", ls.tone, nullptr);
        ln.setProperty("phase", ls.phaseInvert, nullptr);
        layersNode.appendChild(ln, nullptr);
    }
    state.removeChild(state.getChildWithName("LAYERS"), nullptr);
    state.appendChild(layersNode, nullptr);

    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void TNDrumCellProcessor::setStateInformation(const void* data, int sizeInBytes) {
    if (auto xml = getXmlFromBinary(data, sizeInBytes)) {
        if (xml->hasTagName(apvts.state.getType())) {
            auto tree = juce::ValueTree::fromXml(*xml);
            hoverAudition.store(static_cast<bool>(tree.getProperty("hoverAudition", false)));
            largeMode.store(static_cast<bool>(tree.getProperty("largeMode", false)));

            suppressParamCallbacks.store(true);
            apvts.replaceState(tree);
            suppressParamCallbacks.store(false);

            auto cat = getCatalog();
            {
                std::lock_guard<std::mutex> lock(stateMutex);
                snapshot.activeLayer = juce::jlimit(0, kNumLayers - 1, static_cast<int>(tree.getProperty("snapActiveLayer", 0)));
                snapshot.mapMode = static_cast<int>(apvts.getRawParameterValue("mapMode")->load());
                snapshot.cc0Only = apvts.getRawParameterValue("cc0Only")->load() >= 0.5f;
                snapshot.alignMode = static_cast<int>(tree.getProperty("snapAlignMode", 0));
                snapshot.autoPhase = static_cast<bool>(tree.getProperty("snapAutoPhase", true));

                auto layersNode = tree.getChildWithName("LAYERS");
                if (layersNode.isValid()) {
                    for (int c = 0; c < layersNode.getNumChildren(); ++c) {
                        auto ln = layersNode.getChild(c);
                        int i = static_cast<int>(ln.getProperty("idx", c));
                        if (i < 0 || i >= kNumLayers) continue;
                        auto& ls = snapshot.layers[static_cast<size_t>(i)];
                        ls.enabled = static_cast<bool>(ln.getProperty("enabled", i == 0));
                        ls.muted = static_cast<bool>(ln.getProperty("muted", false));
                        ls.categoryIndex = static_cast<int>(ln.getProperty("cat", 0));
                        ls.cell = static_cast<int>(ln.getProperty("cell", 12));
                        ls.variation = static_cast<int>(ln.getProperty("var", 0));
                        ls.samplePath = ln.getProperty("path").toString();
                        ls.levelDb = static_cast<float>(static_cast<double>(ln.getProperty("level", 0.0)));
                        ls.pitchSt = static_cast<float>(static_cast<double>(ln.getProperty("pitch", 0.0)));
                        ls.offsetMs = static_cast<float>(static_cast<double>(ln.getProperty("offset", 0.0)));
                        ls.attackMs = static_cast<float>(static_cast<double>(ln.getProperty("attack", 0.0)));
                        ls.decayMs = static_cast<float>(static_cast<double>(ln.getProperty("decay", 4000.0)));
                        ls.tone = static_cast<float>(static_cast<double>(ln.getProperty("tone", 0.0)));
                        ls.phaseInvert = static_cast<bool>(ln.getProperty("phase", false));

                        if (ls.enabled && ls.samplePath.isNotEmpty() && cat && cat->loaded) {
                            int foundCell = ls.cell, foundVar = ls.variation;
                            int pi = cat->findPointBySamplePath(ls.categoryIndex, snapshot.mapMode, snapshot.cc0Only,
                                                                ls.samplePath, &foundCell, &foundVar);
                            if (pi >= 0) {
                                ls.cell = foundCell;
                                ls.variation = foundVar;
                                ls.pointIndex = pi;
                            }
                        }
                    }
                }
            }

            syncParamsFromActiveLayer();
            for (int i = 0; i < kNumLayers; ++i)
                resolveLayerAndQueue(i, false);
        }
    }
}

juce::AudioProcessorEditor* TNDrumCellProcessor::createEditor() {
    return new TNDrumCellEditor(*this);
}

#ifndef TN_BUILDING_UNIT_TESTS
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new TNDrumCellProcessor();
}
#endif
