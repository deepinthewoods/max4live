#pragma once
#include "VocalPitchEngine.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

namespace vocal {

static constexpr double kMaxRecordSeconds = 30.0;
static constexpr int kNumFreezeSlots = 4;

struct ActiveSegment {
    int startFrame = 0;
    int endFrame = 0;     // exclusive
    int64_t startSample = 0;
    int64_t endSample = 0;
    int assignedMidiKey = 48;    // C3 = 48, C#3 = 49, D3 = 50, ...
    float exactSungMidi = 60.0f; // detected sung pitch of this section
    float snapSemi = 0.0f;       // nearest-semitone pitch correction (round(m) - m)
};

struct FrozenBuffer {
    double sampleRate = 44100.0;
    int numSamples = 0;
    std::vector<float> left;
    std::vector<float> right;
    std::vector<AnalysisFrame> frames;
    std::vector<ActiveSegment> activeSegments;
    std::vector<int> onsetFrames; // frame indices of detected word/note starts
    int totalActiveFrames = 0;
    PitchAlgo analyzedAlgo = PitchAlgo::PYIN;
    float analyzedGateDb = -42.0f;
    bool valid = false;

    // Rebuilds non-silent active segments & onset list using current gate threshold
    void rebuildSegmentsAndOnsets (float gateThreshDb)
    {
        analyzedGateDb = gateThreshDb;
        activeSegments.clear();
        onsetFrames.clear();
        totalActiveFrames = 0;

        const int N = (int) frames.size();
        if (N == 0) return;

        // Hangover of 10 frames (~116 ms) prevents short consonants from chopping a sung word
        // Pre-roll of 3 frames (~35 ms) preserves initial vocal attack consonants
        constexpr int kHangover = 10;
        constexpr int kPreRoll = 3;

        std::vector<bool> active ((size_t) N, false);
        int hang = 0;
        bool prevRawGate = false;
        int framesSinceOnset = 999;

        for (int i = 0; i < N; ++i)
        {
            auto& f = frames[(size_t) i];
            f.gateOpen = (f.rmsDb >= gateThreshDb);

            const bool gateRose = (f.gateOpen && ! prevRawGate);
            const bool energyJump = (i > 0 && f.gateOpen && (f.rmsDb - frames[(size_t) (i - 1)].rmsDb) > 6.5f && f.flux > 0.22f);
            if ((gateRose || energyJump) && framesSinceOnset >= 5)
            {
                f.isOnset = true;
                onsetFrames.push_back (i);
                framesSinceOnset = 0;
            }
            else
            {
                f.isOnset = false;
                framesSinceOnset++;
            }
            prevRawGate = f.gateOpen;

            if (f.gateOpen)
            {
                hang = kHangover;
                for (int p = std::max (0, i - kPreRoll); p <= i; ++p)
                    active[(size_t) p] = true;
            }
            else if (hang > 0)
            {
                active[(size_t) i] = true;
                hang--;
            }
        }

        // Collect contiguous active segments (gap-separated vocal sections!)
        int i = 0;
        int segIdx = 0;
        while (i < N)
        {
            while (i < N && ! active[(size_t) i]) ++i;
            if (i >= N) break;
            const int s = i;
            while (i < N && active[(size_t) i]) ++i;
            const int e = i;
            if (e - s >= 2)
            {
                ActiveSegment seg;
                seg.startFrame = s;
                seg.endFrame = e;
                seg.startSample = std::clamp ((int64_t) s * kAnalysisHop, (int64_t) 0, (int64_t) std::max (0, numSamples - 1));
                seg.endSample   = std::clamp ((int64_t) e * kAnalysisHop, (int64_t) 0, (int64_t) numSamples);
                seg.assignedMidiKey = std::min (127, 48 + segIdx); // Starts at C3 (48) up the keyboard!

                // Pre-compute detected pitch & nearest-semitone Snap Pitch offset for this section
                auto cands = VocalPitchEngine::computePhraseRootCandidates (frames, s);
                if (cands[0].score > 0.01f)
                {
                    seg.exactSungMidi = cands[0].exactMidi;
                    seg.snapSemi = std::round (seg.exactSungMidi) - seg.exactSungMidi;
                }
                else
                {
                    seg.exactSungMidi = 60.0f;
                    seg.snapSemi = 0.0f;
                }

                activeSegments.push_back (seg);
                totalActiveFrames += (e - s);
                segIdx++;
            }
        }

        // Ensure every active segment start has an onset marker if none nearby
        for (const auto& seg : activeSegments)
        {
            bool hasNear = false;
            for (int of : onsetFrames)
                if (std::abs (of - seg.startFrame) <= 6) { hasNear = true; break; }
            if (! hasNear)
                onsetFrames.push_back (seg.startFrame);
        }
        std::sort (onsetFrames.begin(), onsetFrames.end());
    }

    // Maps Start/Seek (0..1) -> exact frame index, optionally skipping all silence and/or snapping to word onsets!
    int mapSeekToFrame (float seek01, bool skipSilence, bool snapOnsets) const noexcept
    {
        const int N = (int) frames.size();
        if (N == 0) return 0;
        const float u = std::clamp (seek01, 0.0f, 1.0f);

        if (snapOnsets && ! onsetFrames.empty())
        {
            const int idx = std::clamp ((int) std::floor (u * (float) onsetFrames.size() * 0.9999f),
                                        0, (int) onsetFrames.size() - 1);
            return onsetFrames[(size_t) idx];
        }

        if (skipSilence && ! activeSegments.empty() && totalActiveFrames > 0)
        {
            int targetActive = std::clamp ((int) std::lround (u * (float) std::max (0, totalActiveFrames - 1)),
                                           0, std::max (0, totalActiveFrames - 1));
            for (const auto& seg : activeSegments)
            {
                const int len = seg.endFrame - seg.startFrame;
                if (targetActive < len)
                    return std::clamp (seg.startFrame + targetActive, 0, N - 1);
                targetActive -= len;
            }
            return std::clamp (activeSegments.back().endFrame - 1, 0, N - 1);
        }

        return std::clamp ((int) std::lround (u * (float) (N - 1)), 0, N - 1);
    }

    int64_t frameToSample (int frameIdx) const noexcept
    {
        return std::clamp ((int64_t) frameIdx * kAnalysisHop, (int64_t) 0, (int64_t) std::max (0, numSamples - 1));
    }

    // Find end of the active phrase containing startSample (for Auto-Phrase stop or visual highlight)
    int64_t phraseEndSampleFor (int frameIdx) const noexcept
    {
        for (const auto& seg : activeSegments)
            if (frameIdx >= seg.startFrame && frameIdx < seg.endFrame)
                return seg.endSample;
        return (int64_t) numSamples;
    }
};

// ==============================================================================
// Continuous 30-Second Stereo Master Ring Buffer + Parallel Frame Ring
// ==============================================================================
class RollingMasterBuffer
{
public:
    void prepare (double sr)
    {
        sampleRate = (sr > 8000.0) ? sr : 44100.0;
        capacitySamples = (int) std::ceil (kMaxRecordSeconds * sampleRate);
        // Round up to multiple of hop for clean ring alignment
        capacitySamples = ((capacitySamples + kAnalysisHop - 1) / kAnalysisHop) * kAnalysisHop;
        capacityFrames = capacitySamples / kAnalysisHop;

        left.assign ((size_t) capacitySamples, 0.0f);
        right.assign ((size_t) capacitySamples, 0.0f);
        frames.assign ((size_t) capacityFrames, AnalysisFrame {});

        totalWrittenSamples.store (0, std::memory_order_relaxed);
        totalAnalyzedSamples.store (0, std::memory_order_relaxed);
    }

    // Audio-thread lock-free write!
    void pushStereo (const float* inL, const float* inR, int numSamples, float gainLin) noexcept
    {
        if (capacitySamples <= 0 || numSamples <= 0) return;
        int64_t w = totalWrittenSamples.load (std::memory_order_relaxed);
        for (int i = 0; i < numSamples; ++i)
        {
            const int idx = (int) (w % capacitySamples);
            const float l = (inL != nullptr) ? (inL[i] * gainLin) : 0.0f;
            const float r = (inR != nullptr) ? (inR[i] * gainLin) : l;
            left[(size_t) idx]  = l;
            right[(size_t) idx] = r;
            ++w;
        }
        totalWrittenSamples.store (w, std::memory_order_release);
    }

    // Background thread: analyze any newly written 512-sample hops into the parallel frame ring!
    int pumpAnalysis (VocalPitchEngine& engine, PitchAlgo algo, float gateThreshDb, int maxHops = 32)
    {
        if (capacitySamples < kAnalysisWindow) return 0;

        const int64_t w = totalWrittenSamples.load (std::memory_order_acquire);
        int64_t a = totalAnalyzedSamples.load (std::memory_order_relaxed);

        // If analysis fell more than 29s behind, fast-forward
        if (w - a > (int64_t) (capacitySamples - kAnalysisWindow))
            a = w - (int64_t) (capacitySamples - kAnalysisWindow);

        int done = 0;
        std::array<float, kAnalysisWindow> win {};

        while (a + kAnalysisWindow <= w && done < maxHops)
        {
            // Read mono sum of [a .. a + kAnalysisWindow)
            for (int i = 0; i < kAnalysisWindow; ++i)
            {
                const int idx = (int) ((a + i) % capacitySamples);
                win[(size_t) i] = 0.5f * (left[(size_t) idx] + right[(size_t) idx]);
            }

            AnalysisFrame f;
            engine.analyzeFrame (win.data(), sampleRate, algo, gateThreshDb, f);
            f.sampleIndex = a;

            const int frameSlot = (int) ((a / kAnalysisHop) % capacityFrames);
            frames[(size_t) frameSlot] = f;
            latestGateAtomic.store (f.gateOpen, std::memory_order_relaxed);
            latestMidiAtomic.store (f.voiced ? f.bestMidi : 0.0f, std::memory_order_relaxed);

            a += kAnalysisHop;
            done++;
        }

        totalAnalyzedSamples.store (a, std::memory_order_release);
        return done;
    }

    bool getLatestGateOpen() const noexcept { return latestGateAtomic.load (std::memory_order_relaxed); }
    float getLatestMidi() const noexcept { return latestMidiAtomic.load (std::memory_order_relaxed); }

    // Snapshot the latest up to 30 seconds chronologically into an immutable FrozenBuffer!
    std::shared_ptr<FrozenBuffer> createChronologicalSnapshot (PitchAlgo algo, float gateThreshDb, bool reanalyzeAll) const
    {
        auto fb = std::make_shared<FrozenBuffer>();
        fb->sampleRate = sampleRate;
        fb->analyzedAlgo = algo;

        const int64_t w = totalWrittenSamples.load (std::memory_order_acquire);
        const int64_t avail = std::min<int64_t> (w, capacitySamples);
        if (avail < kAnalysisWindow)
        {
            fb->valid = false;
            return fb;
        }

        const int64_t startAbs = w - avail;
        const int nSamp = (int) avail;
        fb->numSamples = nSamp;
        fb->left.resize ((size_t) nSamp);
        fb->right.resize ((size_t) nSamp);

        for (int i = 0; i < nSamp; ++i)
        {
            const int idx = (int) ((startAbs + i) % capacitySamples);
            fb->left[(size_t) i]  = left[(size_t) idx];
            fb->right[(size_t) i] = right[(size_t) idx];
        }

        const int nFrames = std::max (0, (nSamp - kAnalysisWindow) / kAnalysisHop + 1);
        fb->frames.resize ((size_t) nFrames);

        if (reanalyzeAll)
        {
            reanalyzeFrozen (*fb, algo, gateThreshDb);
        }
        else
        {
            // Fast copy pre-computed real-time frames from parallel metadata ring!
            const int64_t analyzed = totalAnalyzedSamples.load (std::memory_order_acquire);
            VocalPitchEngine tailEngine;
            std::array<float, kAnalysisWindow> win {};

            for (int fi = 0; fi < nFrames; ++fi)
            {
                const int64_t absPos = startAbs + (int64_t) fi * kAnalysisHop;
                if (absPos + kAnalysisWindow <= analyzed)
                {
                    const int slot = (int) ((absPos / kAnalysisHop) % capacityFrames);
                    fb->frames[(size_t) fi] = frames[(size_t) slot];
                    fb->frames[(size_t) fi].sampleIndex = (int64_t) fi * kAnalysisHop;
                }
                else
                {
                    // Catch up any last few unanalyzed ms right at the tail
                    for (int k = 0; k < kAnalysisWindow; ++k)
                        win[(size_t) k] = 0.5f * (fb->left[(size_t) (fi * kAnalysisHop + k)] + fb->right[(size_t) (fi * kAnalysisHop + k)]);
                    tailEngine.analyzeFrame (win.data(), sampleRate, algo, gateThreshDb, fb->frames[(size_t) fi]);
                    fb->frames[(size_t) fi].sampleIndex = (int64_t) fi * kAnalysisHop;
                }
            }
            fb->rebuildSegmentsAndOnsets (gateThreshDb);
        }

        fb->valid = true;
        return fb;
    }

    // Re-run any selected algorithm cleanly across an already-frozen buffer!
    static void reanalyzeFrozen (FrozenBuffer& fb, PitchAlgo algo, float gateThreshDb)
    {
        fb.analyzedAlgo = algo;
        const int nFrames = std::max (0, (fb.numSamples - kAnalysisWindow) / kAnalysisHop + 1);
        fb.frames.resize ((size_t) nFrames);

        VocalPitchEngine eng;
        std::array<float, kAnalysisWindow> win {};
        for (int fi = 0; fi < nFrames; ++fi)
        {
            const int base = fi * kAnalysisHop;
            for (int k = 0; k < kAnalysisWindow; ++k)
                win[(size_t) k] = 0.5f * (fb.left[(size_t) (base + k)] + fb.right[(size_t) (base + k)]);
            eng.analyzeFrame (win.data(), fb.sampleRate, algo, gateThreshDb, fb.frames[(size_t) fi]);
            fb.frames[(size_t) fi].sampleIndex = (int64_t) base;
        }
        fb.rebuildSegmentsAndOnsets (gateThreshDb);
    }

    double getSampleRate() const noexcept { return sampleRate; }
    int getCapacitySamples() const noexcept { return capacitySamples; }
    int64_t getTotalWritten() const noexcept { return totalWrittenSamples.load (std::memory_order_acquire); }

private:
    double sampleRate = 44100.0;
    int capacitySamples = 0;
    int capacityFrames = 0;
    std::vector<float> left;
    std::vector<float> right;
    std::vector<AnalysisFrame> frames;
    std::atomic<int64_t> totalWrittenSamples { 0 };
    std::atomic<int64_t> totalAnalyzedSamples { 0 };
    std::atomic<bool> latestGateAtomic { false };
    std::atomic<float> latestMidiAtomic { 0.0f };
};

} // namespace vocal
