#pragma once
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace vocal {

enum class PitchAlgo : int {
    PYIN = 0,       // Probabilistic YIN (vocal-tuned multi-threshold CMNDF)
    YinFFT = 1,     // Fast FFT-accelerated YIN (Aubio-style)
    MPM = 2,        // McLeod Pitch Method (NSDF key-maximum peak picking)
    HPS = 3,        // Harmonic Product Spectrum (great for bright/formant/missing-F0 vocals)
    SpecACF = 4     // Spectral Autocorrelation / Cepstral comb (strong on resonant vocals)
};

static constexpr int kMaxCandidates = 5;
static constexpr int kAnalysisWindow = 2048;
static constexpr int kAnalysisHop = 512;
static constexpr int kFftOrder = 12; // 4096-point FFT (zero-padded 2x for linear ACF!)
static constexpr int kFftSize = 1 << kFftOrder;

struct PitchCandidate {
    float hz = 0.0f;
    float midi = 0.0f;
    float confidence = 0.0f; // 0..1
};

struct AnalysisFrame {
    int64_t sampleIndex = 0; // start sample inside buffer
    float rmsDb = -96.0f;
    float peak = 0.0f;
    float flux = 0.0f;
    bool gateOpen = false;
    bool isOnset = false;
    bool voiced = false;
    float bestHz = 0.0f;
    float bestMidi = 0.0f;
    float bestConf = 0.0f;
    std::array<PitchCandidate, kMaxCandidates> candidates {};
    int numCandidates = 0;
};

struct RootCandidate {
    int midiNote = 60;
    float exactMidi = 60.0f; // includes fractional cent offset of sung note
    float score = 0.0f;      // normalized plausibility 0..1
    juce::String label;      // e.g. "C4"
};

inline float hzToMidi (float hz) noexcept
{
    if (hz <= 10.0f) return 0.0f;
    return 69.0f + 12.0f * std::log2 (hz / 440.0f);
}

inline float midiToHz (float midi) noexcept
{
    return 440.0f * std::pow (2.0f, (midi - 69.0f) / 12.0f);
}

inline juce::String midiNoteName (int midiNote)
{
    static const char* kNames[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int n = std::clamp (midiNote, 0, 127);
    const int oct = (n / 12) - 1;
    return juce::String (kNames[n % 12]) + juce::String (oct);
}

// ==============================================================================
// Multi-Algorithm Vocal-Tuned Pitch Engine (zero external deps, O(N log N) FFT)
// ==============================================================================
class VocalPitchEngine
{
public:
    VocalPitchEngine() : fft (kFftOrder)
    {
        hannWin.resize (kAnalysisWindow);
        for (int i = 0; i < kAnalysisWindow; ++i)
            hannWin[(size_t) i] = 0.5f * (1.0f - std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) (kAnalysisWindow - 1)));

        filtered.resize (kAnalysisWindow, 0.0f);
        fftBuf.resize ((size_t) kFftSize * 2, 0.0f);
        magSpec.resize ((size_t) (kFftSize / 2 + 1), 0.0f);
        prevMagSpec.resize ((size_t) (kFftSize / 2 + 1), 0.0f);
        acf.resize (kAnalysisWindow, 0.0f);
        df.resize (kAnalysisWindow / 2, 0.0f);
        cmndf.resize (kAnalysisWindow / 2, 1.0f);
        nsdf.resize (kAnalysisWindow / 2, 0.0f);
    }

    void reset()
    {
        std::fill (prevMagSpec.begin(), prevMagSpec.end(), 0.0f);
        prevBestMidi = 0.0f;
        prevGateOpen = false;
        prevRmsDb = -96.0f;
        framesSinceOnset = 999;
    }

    // Vocal range tuned for singing: 70 Hz (C#2) .. 1100 Hz (C#6)
    void analyzeFrame (const float* monoWindow2048, double sampleRate, PitchAlgo algo,
                       float gateThreshDb, AnalysisFrame& out)
    {
        out = AnalysisFrame {};
        const float sr = (float) ((sampleRate > 8000.0) ? sampleRate : 44100.0);

        // 1. Raw RMS & Peak
        double sumSq = 0.0;
        float pk = 0.0f;
        for (int i = 0; i < kAnalysisWindow; ++i)
        {
            const float v = monoWindow2048[i];
            sumSq += (double) v * (double) v;
            pk = std::max (pk, std::abs (v));
        }
        const float rms = (float) std::sqrt (sumSq / (double) kAnalysisWindow);
        out.rmsDb = (rms > 1e-6f) ? (20.0f * std::log10 (rms)) : -96.0f;
        out.peak = pk;
        out.gateOpen = (out.rmsDb >= gateThreshDb);

        // 2. Vocal-tuned band-pass pre-filter (HP ~65 Hz + LP ~1800 Hz, simple zero-phase-ish 1-pole cascade)
        // Keeps vocal fundamental + first 3 harmonics crystal clear while rejecting rumble & breath sibilance
        const float hpAlpha = 1.0f / (1.0f + 2.0f * juce::MathConstants<float>::pi * 65.0f / sr);
        const float lpAlpha = (2.0f * juce::MathConstants<float>::pi * 1800.0f / sr)
                            / (1.0f + 2.0f * juce::MathConstants<float>::pi * 1800.0f / sr);
        float hpPrevIn = 0.0f, hpPrevOut = 0.0f, lpOut = 0.0f;
        for (int i = 0; i < kAnalysisWindow; ++i)
        {
            const float x = monoWindow2048[i];
            const float yHp = hpAlpha * (hpPrevOut + x - hpPrevIn);
            hpPrevIn = x;
            hpPrevOut = yHp;
            lpOut += lpAlpha * (yHp - lpOut);
            filtered[(size_t) i] = lpOut;
        }

        // 3. Windowed FFT magnitude spectrum (used for spectral flux onset + HPS + SpecACF)
        std::fill (fftBuf.begin(), fftBuf.end(), 0.0f);
        for (int i = 0; i < kAnalysisWindow; ++i)
            fftBuf[(size_t) i] = monoWindow2048[i] * hannWin[(size_t) i];
        fft.performRealOnlyForwardTransform (fftBuf.data(), true);

        const int numBins = kFftSize / 2 + 1;
        float fluxSum = 0.0f;
        float magSum = 1e-6f;
        for (int b = 0; b < numBins; ++b)
        {
            const float re = fftBuf[(size_t) (2 * b)];
            const float im = fftBuf[(size_t) (2 * b + 1)];
            const float m = std::sqrt (re * re + im * im);
            magSpec[(size_t) b] = m;
            magSum += m;
            const float diff = m - prevMagSpec[(size_t) b];
            if (diff > 0.0f) fluxSum += diff;
            prevMagSpec[(size_t) b] = m;
        }
        out.flux = fluxSum / magSum;

        // 4. Onset detection (silence -> voiced gate rise OR strong energy + spectral flux jump)
        const bool gateRose = (out.gateOpen && ! prevGateOpen);
        const bool energyJump = (out.gateOpen && (out.rmsDb - prevRmsDb) > 6.5f && out.flux > 0.22f);
        if ((gateRose || energyJump) && framesSinceOnset >= 5)
        {
            out.isOnset = true;
            framesSinceOnset = 0;
        }
        else
        {
            framesSinceOnset++;
        }
        prevGateOpen = out.gateOpen;
        prevRmsDb = out.rmsDb;

        if (! out.gateOpen)
        {
            prevBestMidi = 0.0f;
            return;
        }

        // 5. Run selected pitch algorithm (vocal range 70..1100 Hz)
        const int minTau = std::max (2, (int) std::floor (sr / 1100.0f));
        const int maxTau = std::min (kAnalysisWindow / 2 - 2, (int) std::ceil (sr / 70.0f));

        switch (algo)
        {
            case PitchAlgo::PYIN:    runPYIN    (sr, minTau, maxTau, out); break;
            case PitchAlgo::YinFFT:  runYinFFT  (sr, minTau, maxTau, out); break;
            case PitchAlgo::MPM:     runMPM     (sr, minTau, maxTau, out); break;
            case PitchAlgo::HPS:     runHPS     (sr, out); break;
            case PitchAlgo::SpecACF: runSpecACF (sr, out); break;
        }

        if (out.numCandidates > 0 && out.candidates[0].confidence >= 0.30f)
        {
            out.voiced = true;
            out.bestHz = out.candidates[0].hz;
            out.bestMidi = out.candidates[0].midi;
            out.bestConf = out.candidates[0].confidence;
            prevBestMidi = out.bestMidi;
        }
        else
        {
            out.voiced = false;
            prevBestMidi = 0.0f;
        }
    }

    // Aggregate the first sung note after startFrame into Top-5 plausible MIDI root notes!
    static std::array<RootCandidate, kMaxCandidates> computePhraseRootCandidates (
        const std::vector<AnalysisFrame>& frames, int startFrameIdx)
    {
        std::array<RootCandidate, kMaxCandidates> result;
        // Default fallback C4
        for (int i = 0; i < kMaxCandidates; ++i)
        {
            result[(size_t) i].midiNote = 60;
            result[(size_t) i].exactMidi = 60.0f;
            result[(size_t) i].score = 0.0f;
            result[(size_t) i].label = "C4";
        }
        if (frames.empty())
            return result;

        const int N = (int) frames.size();
        int idx = std::clamp (startFrameIdx, 0, N - 1);

        // Advance past any unvoiced consonant/silence to the first voiced frame (search up to 1.5s = ~130 frames)
        int voicedStart = -1;
        const int searchEnd = std::min (N, idx + 130);
        for (int i = idx; i < searchEnd; ++i)
        {
            if (frames[(size_t) i].voiced)
            {
                voicedStart = i;
                break;
            }
        }
        if (voicedStart < 0)
            return result;

        // Collect frames belonging to the FIRST sung note (up to ~350 ms = 30 frames, stopping on silence or >1.8 st jump)
        std::array<float, 128> noteScore {};
        std::array<float, 128> noteWeightedMidi {};
        std::array<float, 128> noteWeightSum {};

        float anchorMidi = frames[(size_t) voicedStart].bestMidi;
        int collected = 0;
        int unvoicedRun = 0;
        const int maxNoteFrames = 32;

        for (int i = voicedStart; i < N && collected < maxNoteFrames; ++i)
        {
            const auto& f = frames[(size_t) i];
            if (! f.voiced)
            {
                if (++unvoicedRun >= 3) break;
                continue;
            }
            unvoicedRun = 0;

            // If a clear new syllable/note jump happened after at least 4 stable frames, stop!
            if (collected >= 4 && std::abs (f.bestMidi - anchorMidi) > 1.8f
                && std::abs (std::abs (f.bestMidi - anchorMidi) - 12.0f) > 1.8f)
            {
                break;
            }

            // Slightly decay weight for later frames so initial stable vowel dominates
            const float timeW = (collected < 2) ? 0.65f : 1.0f;
            const float ampW = std::clamp ((f.rmsDb + 60.0f) / 45.0f, 0.2f, 1.2f);

            for (int c = 0; c < f.numCandidates; ++c)
            {
                const auto& cand = f.candidates[(size_t) c];
                if (cand.hz < 65.0f || cand.hz > 1200.0f) continue;
                const int m = std::clamp ((int) std::lround (cand.midi), 36, 96);
                const float rankDecay = (c == 0) ? 1.0f : (c == 1 ? 0.55f : (c == 2 ? 0.35f : 0.22f));
                // Gentle vocal-range prior: penalize extreme subharmonics below F2 (41, ~87Hz) so octave candidates rank higher!
                const float vocalPrior = (m < 41) ? 0.55f : ((m > 84) ? 0.70f : 1.0f);
                const float w = cand.confidence * rankDecay * timeW * ampW * vocalPrior;
                noteScore[(size_t) m] += w;
                noteWeightedMidi[(size_t) m] += cand.midi * w;
                noteWeightSum[(size_t) m] += w;
            }

            if (collected < 4)
                anchorMidi = 0.7f * anchorMidi + 0.3f * f.bestMidi;
            collected++;
        }

        // Gather all scored notes and sort descending
        struct Bin { int midi; float score; float exact; };
        std::vector<Bin> bins;
        float totalTop = 0.0f;
        for (int m = 36; m <= 96; ++m)
        {
            if (noteScore[(size_t) m] > 0.001f)
            {
                const float ex = (noteWeightSum[(size_t) m] > 0.0f)
                                     ? (noteWeightedMidi[(size_t) m] / noteWeightSum[(size_t) m])
                                     : (float) m;
                bins.push_back ({ m, noteScore[(size_t) m], ex });
                totalTop = std::max (totalTop, noteScore[(size_t) m]);
            }
        }
        std::sort (bins.begin(), bins.end(), [] (const Bin& a, const Bin& b) { return a.score > b.score; });

        // Ensure classic vocal octave / fifth alternatives are always available in slots #2..#5 if fewer than 5 bins!
        if (! bins.empty())
        {
            const int primary = bins[0].midi;
            const float pExact = bins[0].exact;
            const int fallbacks[4] = { primary - 12, primary + 12, primary - 7, primary + 7 };
            for (int fb : fallbacks)
            {
                if (fb < 36 || fb > 96) continue;
                bool exists = false;
                for (const auto& b : bins)
                    if (b.midi == fb) { exists = true; break; }
                if (! exists)
                    bins.push_back ({ fb, totalTop * 0.12f, pExact + (float) (fb - primary) });
            }
        }

        for (int i = 0; i < kMaxCandidates && i < (int) bins.size(); ++i)
        {
            result[(size_t) i].midiNote  = bins[(size_t) i].midi;
            result[(size_t) i].exactMidi = bins[(size_t) i].exact;
            result[(size_t) i].score     = (totalTop > 0.0f) ? std::clamp (bins[(size_t) i].score / totalTop, 0.0f, 1.0f) : 0.0f;
            result[(size_t) i].label     = midiNoteName (bins[(size_t) i].midi);
        }
        return result;
    }

private:
    void computeLinearACFAndCMNDF (int maxTau)
    {
        // O(N log N) exact linear autocorrelation via 2x zero-padded FFT on vocal-filtered signal!
        std::fill (fftBuf.begin(), fftBuf.end(), 0.0f);
        for (int i = 0; i < kAnalysisWindow; ++i)
            fftBuf[(size_t) i] = filtered[(size_t) i];

        fft.performRealOnlyForwardTransform (fftBuf.data(), true);
        const int numBins = kFftSize / 2 + 1;
        for (int b = 0; b < numBins; ++b)
        {
            const float re = fftBuf[(size_t) (2 * b)];
            const float im = fftBuf[(size_t) (2 * b + 1)];
            fftBuf[(size_t) (2 * b)] = re * re + im * im;
            fftBuf[(size_t) (2 * b + 1)] = 0.0f;
        }
        fft.performRealOnlyInverseTransform (fftBuf.data());

        // Prefix sum of squares for exact sliding-window difference function d(tau)
        std::array<double, kAnalysisWindow + 1> prefSq {};
        prefSq[0] = 0.0;
        for (int i = 0; i < kAnalysisWindow; ++i)
            prefSq[(size_t) (i + 1)] = prefSq[(size_t) i] + (double) filtered[(size_t) i] * (double) filtered[(size_t) i];

        const int W = kAnalysisWindow / 2;
        const double e0 = prefSq[(size_t) W];

        df[0] = 0.0f;
        cmndf[0] = 1.0f;
        nsdf[0] = 1.0f;
        double runningSum = 0.0;

        for (int tau = 1; tau <= maxTau + 1 && tau < W; ++tau)
        {
            // Cross-correlation of x[0..W-1] with x[tau..tau+W-1]:
            // Note: full ACF uses x[0..N-1], so compute exact windowed cross-term cleanly for tau
            // Using full zero-padded ACF divided by overlap length gives fast, smooth YIN-FFT / NSDF!
            const double rTau = (double) fftBuf[(size_t) tau];
            const double eLeft = prefSq[(size_t) (kAnalysisWindow - tau)];
            const double eRight = prefSq[(size_t) kAnalysisWindow] - prefSq[(size_t) tau];
            const double denom = std::max (1e-12, eLeft + eRight);

            const double dVal = std::max (0.0, eLeft + eRight - 2.0 * rTau);
            df[(size_t) tau] = (float) dVal;
            runningSum += dVal;
            cmndf[(size_t) tau] = (runningSum > 1e-12) ? (float) (dVal * (double) tau / runningSum) : 1.0f;
            nsdf[(size_t) tau]  = (float) std::clamp ((2.0 * rTau) / denom, -1.0, 1.0);
        }
        (void) e0;
    }

    static float parabolicRefine (const std::vector<float>& arr, int idx) noexcept
    {
        if (idx <= 1 || idx >= (int) arr.size() - 1) return (float) idx;
        const float y0 = arr[(size_t) (idx - 1)];
        const float y1 = arr[(size_t) idx];
        const float y2 = arr[(size_t) (idx + 1)];
        const float denom = (y0 - 2.0f * y1 + y2);
        if (std::abs (denom) < 1e-9f) return (float) idx;
        const float shift = std::clamp (0.5f * (y0 - y2) / denom, -0.5f, 0.5f);
        return (float) idx + shift;
    }

    void pushUniqueCandidate (AnalysisFrame& out, float hz, float conf) noexcept
    {
        if (hz < 68.0f || hz > 1150.0f || conf <= 0.01f) return;
        const float midi = hzToMidi (hz);
        // Merge if within 0.45 semitones of an existing candidate
        for (int i = 0; i < out.numCandidates; ++i)
        {
            if (std::abs (out.candidates[(size_t) i].midi - midi) < 0.45f)
            {
                if (conf > out.candidates[(size_t) i].confidence)
                    out.candidates[(size_t) i] = { hz, midi, conf };
                return;
            }
        }
        if (out.numCandidates < kMaxCandidates)
            out.candidates[(size_t) (out.numCandidates++)] = { hz, midi, conf };
        else
        {
            // Replace weakest if stronger
            int minI = 0;
            for (int i = 1; i < kMaxCandidates; ++i)
                if (out.candidates[(size_t) i].confidence < out.candidates[(size_t) minI].confidence)
                    minI = i;
            if (conf > out.candidates[(size_t) minI].confidence)
                out.candidates[(size_t) minI] = { hz, midi, conf };
        }
    }

    void sortCandidates (AnalysisFrame& out) noexcept
    {
        std::sort (out.candidates.begin(), out.candidates.begin() + out.numCandidates,
                   [] (const PitchCandidate& a, const PitchCandidate& b) { return a.confidence > b.confidence; });
    }

    // 1. pYIN (Probabilistic YIN — Beta-distributed threshold bank + continuity prior!)
    void runPYIN (float sr, int minTau, int maxTau, AnalysisFrame& out)
    {
        computeLinearACFAndCMNDF (maxTau);

        // Find all local minima of CMNDF in [minTau, maxTau]
        struct Valley { int tau; float val; float prob; };
        std::vector<Valley> valleys;
        valleys.reserve (32);

        for (int t = minTau + 1; t < maxTau; ++t)
        {
            if (cmndf[(size_t) t] < cmndf[(size_t) (t - 1)] && cmndf[(size_t) t] <= cmndf[(size_t) (t + 1)])
            {
                if (cmndf[(size_t) t] < 0.55f)
                    valleys.push_back ({ t, cmndf[(size_t) t], 0.0f });
            }
        }
        if (valleys.empty()) return;

        // Beta(2, 18) approximate vocal threshold bank (mean ~0.10, range 0.02..0.45)
        static const float kThresh[10] = { 0.03f, 0.06f, 0.09f, 0.12f, 0.16f, 0.21f, 0.27f, 0.34f, 0.42f, 0.52f };
        static const float kPrior[10]  = { 0.14f, 0.20f, 0.19f, 0.15f, 0.11f, 0.08f, 0.05f, 0.04f, 0.025f, 0.015f };

        for (int ti = 0; ti < 10; ++ti)
        {
            int picked = -1;
            // First valley strictly below threshold (classic YIN preference for fundamental over subharmonics!)
            for (int vi = 0; vi < (int) valleys.size(); ++vi)
            {
                if (valleys[(size_t) vi].val < kThresh[ti]) { picked = vi; break; }
            }
            if (picked >= 0)
            {
                valleys[(size_t) picked].prob += kPrior[ti];
            }
            else
            {
                // Otherwise global minimum gets minor mass
                int bestV = 0;
                for (int vi = 1; vi < (int) valleys.size(); ++vi)
                    if (valleys[(size_t) vi].val < valleys[(size_t) bestV].val) bestV = vi;
                valleys[(size_t) bestV].prob += kPrior[ti] * 0.25f * std::max (0.0f, 1.0f - valleys[(size_t) bestV].val);
            }
        }

        for (const auto& v : valleys)
        {
            const float refinedTau = parabolicRefine (cmndf, v.tau);
            const float hz = sr / refinedTau;
            const float midi = hzToMidi (hz);
            // Slight temporal continuity prior (discourages single-frame octave glitches in singing!)
            float continuityBoost = 1.0f;
            if (prevBestMidi > 20.0f)
            {
                const float dist = std::abs (midi - prevBestMidi);
                if (dist < 2.0f) continuityBoost = 1.18f;
                else if (std::abs (dist - 12.0f) < 1.5f) continuityBoost = 0.85f;
            }
            const float conf = std::clamp ((v.prob * 0.72f + (1.0f - v.val) * 0.35f) * continuityBoost, 0.0f, 1.0f);
            pushUniqueCandidate (out, hz, conf);
        }
        sortCandidates (out);
    }

    // 2. YIN-FFT (Fast classic thresholded CMNDF)
    void runYinFFT (float sr, int minTau, int maxTau, AnalysisFrame& out)
    {
        computeLinearACFAndCMNDF (maxTau);
        constexpr float kYinThresh = 0.15f;

        // First collect first valley below threshold (highest priority), plus deepest valleys
        int firstBelow = -1;
        for (int t = minTau + 1; t < maxTau; ++t)
        {
            if (cmndf[(size_t) t] < kYinThresh && cmndf[(size_t) t] < cmndf[(size_t) (t - 1)] && cmndf[(size_t) t] <= cmndf[(size_t) (t + 1)])
            {
                firstBelow = t;
                break;
            }
        }

        for (int t = minTau + 1; t < maxTau; ++t)
        {
            if (cmndf[(size_t) t] < cmndf[(size_t) (t - 1)] && cmndf[(size_t) t] <= cmndf[(size_t) (t + 1)])
            {
                if (cmndf[(size_t) t] < 0.55f)
                {
                    const float refTau = parabolicRefine (cmndf, t);
                    float conf = std::clamp (1.0f - cmndf[(size_t) t], 0.0f, 1.0f);
                    if (t == firstBelow) conf = std::min (1.0f, conf + 0.12f);
                    pushUniqueCandidate (out, sr / refTau, conf);
                }
            }
        }
        sortCandidates (out);
    }

    // 3. MPM (McLeod Pitch Method — NSDF key-maximum peak picking)
    void runMPM (float sr, int minTau, int maxTau, AnalysisFrame& out)
    {
        computeLinearACFAndCMNDF (maxTau);

        // Find positive lobes of NSDF and the maximum peak inside each positive lobe
        struct Peak { int tau; float val; };
        std::vector<Peak> peaks;
        peaks.reserve (32);

        int t = minTau;
        // Skip initial positive slope near tau=0
        while (t < maxTau && nsdf[(size_t) t] > 0.0f) ++t;

        float globalMax = 0.0f;
        while (t < maxTau)
        {
            // Wait for positive zero-crossing
            while (t < maxTau && nsdf[(size_t) t] <= 0.0f) ++t;
            int bestT = -1;
            float bestV = 0.0f;
            while (t < maxTau && nsdf[(size_t) t] > 0.0f)
            {
                if (nsdf[(size_t) t] > bestV) { bestV = nsdf[(size_t) t]; bestT = t; }
                ++t;
            }
            if (bestT > 0 && bestV > 0.30f)
            {
                peaks.push_back ({ bestT, bestV });
                globalMax = std::max (globalMax, bestV);
            }
        }
        if (peaks.empty()) return;

        // McLeod key-maximum threshold k = 0.88 (vocal-tuned)
        const float thresh = 0.88f * globalMax;
        int firstKeyIdx = -1;
        for (int i = 0; i < (int) peaks.size(); ++i)
        {
            if (peaks[(size_t) i].val >= thresh) { firstKeyIdx = i; break; }
        }

        for (int i = 0; i < (int) peaks.size(); ++i)
        {
            const float refTau = parabolicRefine (nsdf, peaks[(size_t) i].tau);
            float conf = std::clamp (peaks[(size_t) i].val, 0.0f, 1.0f);
            if (i == firstKeyIdx) conf = std::min (1.0f, conf + 0.10f);
            pushUniqueCandidate (out, sr / refTau, conf);
        }
        sortCandidates (out);
    }

    // 4. HPS (Harmonic Product Spectrum — log-domain 4-harmonic product)
    void runHPS (float sr, AnalysisFrame& out)
    {
        const float binHz = sr / (float) kFftSize;
        const int minBin = std::max (2, (int) std::floor (70.0f / binHz));
        const int maxBin = std::min (kFftSize / 8 - 2, (int) std::ceil (1100.0f / binHz));

        std::vector<float> hps ((size_t) (maxBin + 2), -100.0f);
        float maxVal = -1e9f;
        float meanVal = 0.0f;
        int cnt = 0;

        for (int b = minBin; b <= maxBin; ++b)
        {
            const float m1 = std::log (magSpec[(size_t) b] + 1e-6f);
            const float m2 = std::log (magSpec[(size_t) (b * 2)] + 1e-6f);
            const float m3 = std::log (magSpec[(size_t) (b * 3)] + 1e-6f);
            const float m4 = std::log (magSpec[(size_t) (b * 4)] + 1e-6f);
            // Weighted sum emphasizes F0 + 2nd + 3rd harmonics (robust on sung vowels!)
            const float s = 1.0f * m1 + 0.9f * m2 + 0.7f * m3 + 0.45f * m4;
            hps[(size_t) b] = s;
            maxVal = std::max (maxVal, s);
            meanVal += s;
            cnt++;
        }
        if (cnt == 0) return;
        meanVal /= (float) cnt;
        const float dyn = std::max (1.0f, maxVal - meanVal);

        for (int b = minBin + 1; b < maxBin; ++b)
        {
            if (hps[(size_t) b] > hps[(size_t) (b - 1)] && hps[(size_t) b] >= hps[(size_t) (b + 1)])
            {
                const float refBin = parabolicRefine (hps, b);
                const float prominence = (hps[(size_t) b] - meanVal) / dyn;
                if (prominence > 0.45f)
                    pushUniqueCandidate (out, refBin * binHz, std::clamp (prominence * 0.95f, 0.0f, 1.0f));
            }
        }
        sortCandidates (out);
    }

    // 5. SpecACF / Cepstral Harmonic Comb (autocorrelation of log-magnitude spectrum!)
    void runSpecACF (float sr, AnalysisFrame& out)
    {
        const int numBins = kFftSize / 2 + 1;
        std::fill (fftBuf.begin(), fftBuf.end(), 0.0f);
        // Log-compressed power spectrum -> inverse FFT = real cepstrum (quefrency peak = fundamental period!)
        for (int b = 0; b < numBins; ++b)
        {
            const float freq = (float) b * sr / (float) kFftSize;
            // Weight vocal band 65..3200 Hz smoothly
            const float w = (freq >= 65.0f && freq <= 3200.0f) ? 1.0f : 0.15f;
            fftBuf[(size_t) (2 * b)] = w * std::log (magSpec[(size_t) b] + 1e-4f);
            fftBuf[(size_t) (2 * b + 1)] = 0.0f;
        }
        fft.performRealOnlyInverseTransform (fftBuf.data());

        const int minQ = std::max (2, (int) std::floor (sr / 1100.0f));
        const int maxQ = std::min (kAnalysisWindow / 2 - 2, (int) std::ceil (sr / 70.0f));

        std::vector<float> cep ((size_t) (maxQ + 2), 0.0f);
        float maxC = 1e-6f;
        float meanC = 0.0f;
        for (int q = minQ; q <= maxQ; ++q)
        {
            cep[(size_t) q] = fftBuf[(size_t) q];
            maxC = std::max (maxC, cep[(size_t) q]);
            meanC += std::max (0.0f, cep[(size_t) q]);
        }
        meanC /= (float) std::max (1, maxQ - minQ + 1);
        const float norm = std::max (1e-5f, maxC - meanC);

        for (int q = minQ + 1; q < maxQ; ++q)
        {
            if (cep[(size_t) q] > cep[(size_t) (q - 1)] && cep[(size_t) q] >= cep[(size_t) (q + 1)] && cep[(size_t) q] > meanC * 2.0f)
            {
                const float refQ = parabolicRefine (cep, q);
                const float conf = std::clamp ((cep[(size_t) q] - meanC) / norm * 0.92f, 0.0f, 1.0f);
                if (conf > 0.32f)
                    pushUniqueCandidate (out, sr / refQ, conf);
            }
        }
        sortCandidates (out);
    }

    juce::dsp::FFT fft;
    std::vector<float> hannWin;
    std::vector<float> filtered;
    std::vector<float> fftBuf;
    std::vector<float> magSpec;
    std::vector<float> prevMagSpec;
    std::vector<float> acf;
    std::vector<float> df;
    std::vector<float> cmndf;
    std::vector<float> nsdf;

    float prevBestMidi = 0.0f;
    bool prevGateOpen = false;
    float prevRmsDb = -96.0f;
    int framesSinceOnset = 999;
};

} // namespace vocal
