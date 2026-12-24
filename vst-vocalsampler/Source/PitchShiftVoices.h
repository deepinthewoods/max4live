#pragma once
#include "SamplerBuffer.h"
#include "signalsmith-stretch.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace vocal {

enum class PitchMode : int {
    Varispeed = 0,
    Psola = 1,
    StretchPro = 2,
    Granular = 3
};

enum class PlayMode : int {
    Chromatic = 0,
    SliceGaps = 1
};

struct VoiceRenderParams {
    PitchMode pitchMode = PitchMode::Varispeed;
    bool loopOn = false;
    bool snapPitch = true;
    float speed = 1.0f;            // 0.0 .. 3.0 (used in PSOLA, StretchPro, Granular)
    float formantSemi = 0.0f;      // -12 .. +12 st (used in StretchPro)
    float outGainLin = 1.0f;
    // Granular texture controls
    float grainSizeMs = 80.0f;     // 15 .. 350 ms
    float grainDensity = 3.0f;     // 1 .. 8 overlapping grains
    float grainSprayMs = 15.0f;    // 0 .. 250 ms
    float grainDetuneCt = 8.0f;    // 0 .. 50 cents
};

inline float sampleCubic (const std::vector<float>& data, double pos) noexcept
{
    const int N = (int) data.size();
    if (N == 0) return 0.0f;
    const int i1 = (int) std::floor (pos);
    if (i1 < 0 || i1 >= N) return 0.0f;
    const float t = (float) (pos - (double) i1);
    const float y0 = data[(size_t) std::max (0, i1 - 1)];
    const float y1 = data[(size_t) i1];
    const float y2 = data[(size_t) std::min (N - 1, i1 + 1)];
    const float y3 = data[(size_t) std::min (N - 1, i1 + 2)];

    const float c0 = y1;
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + c0;
}

// Fast zero-allocation grain structure shared by TD-PSOLA and Granular modes
struct MiniGrain {
    bool active = false;
    double srcPos = 0.0;
    double srcInc = 1.0;
    int age = 0;
    int length = 1;
    float panL = 1.0f;
    float panR = 1.0f;
};

struct VocalVoice
{
    static constexpr int kMaxGrains = 12;

    bool active = false;
    bool releasing = false;
    int channel = 1;
    int midiNote = 60;
    float velocity = 1.0f;
    int sliceIndex = -1; // >=0 when triggered in Slice (Gaps) mode

    double playPos = 0.0;        // current source position (samples)
    double baseSemiShift = 0.0;  // MIDI transposition in semitones (0 in Slice mode)
    float initialSnapSemi = 0.0f;// initial nearest-note cent correction for Slice/Chromatic
    float smoothedSnapSemi = 0.0f;
    float rootHz = 220.0f;

    int64_t startSample = 0;
    int64_t endSample = 0;
    float env = 0.0f;
    float attackInc = 0.01f;
    float releaseDec = 0.001f;
    uint64_t age = 0;

    PitchMode activeMode = PitchMode::Varispeed;
    std::shared_ptr<const FrozenBuffer> buf;

    // PSOLA & Granular grain pool (zero audio-thread allocations)
    std::array<MiniGrain, kMaxGrains> grains {};
    double samplesUntilNextGrain = 0.0;
    uint64_t rngState = 0x123456789ABCDEFULL;

    // Signalsmith Stretch Pro engine (pre-configured in prepare())
    signalsmith::stretch::SignalsmithStretch<float> stretcher;
    std::vector<float> stretchInL, stretchInR;
    std::vector<float> stretchOutL, stretchOutR;
    double stretchSampleRate = 44100.0;
    bool stretchReady = false;

    void prepare (double sr, int maxBlockSize)
    {
        stretchSampleRate = (sr > 8000.0) ? sr : 44100.0;
        stretcher.presetCheaper (2, (float) stretchSampleRate, true);
        const int maxIn = std::max (2048, maxBlockSize * 4 + 512);
        const int maxOut = std::max (2048, maxBlockSize + 256);
        stretchInL.assign ((size_t) maxIn, 0.0f);
        stretchInR.assign ((size_t) maxIn, 0.0f);
        stretchOutL.assign ((size_t) maxOut, 0.0f);
        stretchOutR.assign ((size_t) maxOut, 0.0f);
        stretchReady = true;
    }

    float nextRand01() noexcept
    {
        uint64_t z = (rngState += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        z ^= (z >> 31);
        return (float) ((z >> 40) * (1.0 / 16777216.0));
    }

    void resetGrains() noexcept
    {
        for (auto& g : grains) g.active = false;
        samplesUntilNextGrain = 0.0;
    }

    void trigger (int ch, int note, float vel,
                  const std::shared_ptr<const FrozenBuffer>& bufferPtr,
                  int64_t startSamp, int64_t endSamp,
                  double semiShift, float snapCorrectionSemi, float detectedRootHz,
                  float attackMs, float releaseMs, double sr,
                  PitchMode mode, float speed, float formantSemi,
                  int sliceIdx, uint64_t voiceAge)
    {
        active = true;
        releasing = false;
        channel = ch;
        midiNote = note;
        velocity = vel;
        sliceIndex = sliceIdx;
        buf = bufferPtr;
        startSample = startSamp;
        endSample = std::clamp (endSamp, startSamp + 64, (int64_t) buf->numSamples);
        playPos = (double) startSample;
        baseSemiShift = semiShift;
        initialSnapSemi = snapCorrectionSemi;
        smoothedSnapSemi = snapCorrectionSemi;
        rootHz = std::clamp (detectedRootHz, 65.0f, 1200.0f);
        env = 0.0f;
        attackInc  = 1.0f / std::max (1.0f, (float) (attackMs  * 0.001 * sr));
        releaseDec = 1.0f / std::max (1.0f, (float) (releaseMs * 0.001 * sr));
        age = voiceAge;
        activeMode = mode;
        rngState = 0x9E3779B97F4A7C15ULL ^ (voiceAge * 0xBF58476D1CE4E5B9ULL) ^ (uint64_t) note;

        resetGrains();

        if (mode == PitchMode::StretchPro && stretchReady)
        {
            stretcher.reset();
            stretcher.setTransposeSemitones ((float) (baseSemiShift + initialSnapSemi));
            stretcher.setFormantSemitones (formantSemi, true);
            stretcher.setFormantBase (rootHz / (float) sr);

            // Feed tiny pre-roll into Signalsmith Stretch so attacks start crisply with zero latency gap!
            const int seekLen = std::min ((int) stretchInL.size(), stretcher.seekLength());
            if (seekLen > 0)
            {
                const int64_t preStart = startSample - seekLen;
                for (int i = 0; i < seekLen; ++i)
                {
                    const int64_t idx = preStart + i;
                    if (idx >= 0 && idx < buf->numSamples)
                    {
                        stretchInL[(size_t) i] = buf->left[(size_t) idx];
                        stretchInR[(size_t) i] = buf->right[(size_t) idx];
                    }
                    else
                    {
                        stretchInL[(size_t) i] = 0.0f;
                        stretchInR[(size_t) i] = 0.0f;
                    }
                }
                float* inPtrs[2] = { stretchInL.data(), stretchInR.data() };
                stretcher.seek (inPtrs, seekLen, std::max (0.1, (double) speed));
            }
        }
    }

    // Looks up local tracked frame pitch at current playPos for live nearest-semitone Snap Pitch & PSOLA
    void lookupLocalPitch (double pos, bool& outVoiced, float& outHz, float& outMidi, float& outConf) const noexcept
    {
        outVoiced = false;
        outHz = rootHz;
        outMidi = hzToMidi (rootHz);
        outConf = 0.0f;
        if (! buf || buf->frames.empty()) return;
        const int fi = std::clamp ((int) (pos / (double) kAnalysisHop), 0, (int) buf->frames.size() - 1);
        const auto& f = buf->frames[(size_t) fi];
        if (f.voiced && f.bestHz >= 65.0f)
        {
            outVoiced = true;
            outHz = f.bestHz;
            outMidi = f.bestMidi;
            outConf = f.bestConf;
        }
    }

    // Computes dynamic nearest-semitone pitch correction (smoothly pulls out-of-tune notes to nearest semitone!)
    float computeDynamicSnapSemi (double pos, bool snapPitchOn, float smoothAlpha) noexcept
    {
        if (! snapPitchOn)
        {
            smoothedSnapSemi = 0.0f;
            return 0.0f;
        }
        bool voiced = false;
        float hz = 0.0f, midi = 0.0f, conf = 0.0f;
        lookupLocalPitch (pos, voiced, hz, midi, conf);
        float target = initialSnapSemi;
        if (voiced && conf > 0.48f)
        {
            const float nearest = std::round (midi);
            const float err = nearest - midi; // in [-0.5, +0.5] semitones
            // Apply 85% gentle vocal pitch-snap so singing locks in tune while staying natural
            target = err * 0.85f;
        }
        smoothedSnapSemi += smoothAlpha * (target - smoothedSnapSemi);
        return smoothedSnapSemi;
    }

    // Render [startSampleInBlock .. startSampleInBlock + count) and mix into outL/outR
    void renderBlock (float* outL, float* outR, int startIdx, int count, double sr, const VoiceRenderParams& p) noexcept
    {
        if (! active || ! buf || count <= 0) return;

        switch (activeMode)
        {
            case PitchMode::Varispeed:  renderVarispeed  (outL, outR, startIdx, count, sr, p); break;
            case PitchMode::Psola:      renderPsola      (outL, outR, startIdx, count, sr, p); break;
            case PitchMode::StretchPro: renderStretchPro (outL, outR, startIdx, count, sr, p); break;
            case PitchMode::Granular:   renderGranular   (outL, outR, startIdx, count, sr, p); break;
        }
    }

private:
    bool advanceEnvelope () noexcept
    {
        if (releasing)
        {
            env -= releaseDec;
            if (env <= 0.0f)
            {
                active = false;
                buf.reset();
                return false;
            }
        }
        else if (env < 1.0f)
        {
            env = std::min (1.0f, env + attackInc);
        }
        return true;
    }

    bool wrapOrStopPlayPos (bool loopOn) noexcept
    {
        if (playPos >= (double) endSample)
        {
            const double span = (double) (endSample - startSample);
            if (loopOn && span > 256.0)
                playPos = (double) startSample + std::fmod (playPos - (double) startSample, span);
            else
            {
                active = false;
                buf.reset();
                return false;
            }
        }
        return true;
    }

    // -------------------------------------------------------------------------
    // 1. Varispeed (4-point Catmull-Rom cubic resampling)
    // -------------------------------------------------------------------------
    void renderVarispeed (float* outL, float* outR, int startIdx, int count, double sr, const VoiceRenderParams& p) noexcept
    {
        const double snapSemi = p.snapPitch ? (double) initialSnapSemi : 0.0;
        const double ratio = std::clamp (std::pow (2.0, (baseSemiShift + snapSemi) / 12.0) * (buf->sampleRate / sr), 0.0625, 16.0);
        const double xfadeSamples = std::min (512.0, std::max (32.0, 0.012 * sr));
        const int64_t span = endSample - startSample;

        for (int i = 0; i < count; ++i)
        {
            if (! advanceEnvelope()) return;
            if (! wrapOrStopPlayPos (p.loopOn)) return;

            float sL = sampleCubic (buf->left, playPos);
            float sR = sampleCubic (buf->right, playPos);

            if (p.loopOn && (double) endSample - playPos < xfadeSamples && span > (int64_t) (xfadeSamples * 2.0))
            {
                const float alpha = (float) (((double) endSample - playPos) / xfadeSamples);
                const double wrapPos = (double) startSample + (xfadeSamples - ((double) endSample - playPos));
                sL = sL * alpha + sampleCubic (buf->left, wrapPos) * (1.0f - alpha);
                sR = sR * alpha + sampleCubic (buf->right, wrapPos) * (1.0f - alpha);
            }

            const float g = env * velocity * p.outGainLin;
            if (outL != nullptr) outL[startIdx + i] += sL * g;
            if (outR != nullptr && outR != outL) outR[startIdx + i] += sR * g;

            playPos += ratio;
        }
    }

    // -------------------------------------------------------------------------
    // 2. Vocal TD-PSOLA (Zero-latency pitch-synchronous overlap-add -> preserves formants!)
    // -------------------------------------------------------------------------
    void spawnGrain (double centerPos, double inc, int lengthSamples, float panL, float panR) noexcept
    {
        int slot = -1;
        int oldestAge = -1;
        for (int i = 0; i < kMaxGrains; ++i)
        {
            if (! grains[(size_t) i].active) { slot = i; break; }
            if (grains[(size_t) i].age > oldestAge) { oldestAge = grains[(size_t) i].age; slot = i; }
        }
        auto& gr = grains[(size_t) slot];
        gr.active = true;
        gr.length = std::max (32, lengthSamples);
        gr.age = 0;
        gr.srcInc = inc;
        gr.srcPos = std::clamp (centerPos - 0.5 * (double) gr.length * inc, 0.0, (double) std::max (0, buf->numSamples - 2));
        gr.panL = panL;
        gr.panR = panR;
    }

    // Refine glottal pitch-mark to nearest local waveform peak within ±0.35*T0 for crisp phase-coherent PSOLA!
    double refinePitchMark (double pos, double periodSamples) const noexcept
    {
        const int searchR = std::clamp ((int) std::llround (periodSamples * 0.35), 4, 240);
        const int c = std::clamp ((int) std::llround (pos), 0, std::max (0, buf->numSamples - 1));
        const int lo = std::max (0, c - searchR);
        const int hi = std::min (buf->numSamples - 1, c + searchR);
        int bestIdx = c;
        float bestAbs = -1.0f;
        for (int k = lo; k <= hi; ++k)
        {
            const float a = std::abs (buf->left[(size_t) k]);
            if (a > bestAbs) { bestAbs = a; bestIdx = k; }
        }
        return (double) bestIdx;
    }

    void renderPsola (float* outL, float* outR, int startIdx, int count, double sr, const VoiceRenderParams& p) noexcept
    {
        const double srcSpeed = std::max (0.0, (double) p.speed) * (buf->sampleRate / sr);
        const double grainInc = buf->sampleRate / sr; // 1.0x natural formant rate!
        const float twoPi = juce::MathConstants<float>::twoPi;

        for (int i = 0; i < count; ++i)
        {
            if (! advanceEnvelope()) return;

            // Advance source playhead independently of pitch
            if (srcSpeed > 0.0)
            {
                playPos += srcSpeed;
                if (! wrapOrStopPlayPos (p.loopOn)) return;
            }

            // Trigger pitch-synchronous grain when synthesis period expires
            if (samplesUntilNextGrain <= 0.0)
            {
                bool voiced = false;
                float localHz = rootHz, localMidi = 60.0f, conf = 0.0f;
                lookupLocalPitch (playPos, voiced, localHz, localMidi, conf);

                const float snapSemi = computeDynamicSnapSemi (playPos, p.snapPitch, 0.25f);
                const double totalSemi = baseSemiShift + (double) snapSemi;
                const double pitchMult = std::clamp (std::pow (2.0, totalSemi / 12.0), 0.25, 4.0);

                if (voiced && localHz >= 65.0f)
                {
                    const double srcPeriod = std::clamp (sr / (double) localHz, 32.0, sr / 60.0);
                    const double tgtPeriod = std::clamp (srcPeriod / pitchMult, 28.0, sr / 50.0);
                    const int winLen = std::clamp ((int) std::llround (2.0 * srcPeriod), 64, 2400);
                    const double mark = refinePitchMark (playPos, srcPeriod);
                    // Normalize gain inversely with overlap factor (winLen / (2 * tgtPeriod))
                    const float overlapNorm = std::clamp ((float) std::sqrt (tgtPeriod / std::max (16.0, srcPeriod)), 0.45f, 1.45f);
                    spawnGrain (mark, grainInc, winLen, overlapNorm, overlapNorm);
                    samplesUntilNextGrain += tgtPeriod;
                }
                else
                {
                    // Unvoiced consonant: crisp 18 ms 50%-overlap Hann grain at natural 1.0x pitch
                    const int winLen = std::max (64, (int) std::llround (0.018 * sr));
                    spawnGrain (playPos, grainInc, winLen, 1.0f, 1.0f);
                    samplesUntilNextGrain += (double) winLen * 0.5;
                }
            }
            samplesUntilNextGrain -= 1.0;

            // Sum active grains
            float sL = 0.0f, sR = 0.0f;
            for (auto& gr : grains)
            {
                if (! gr.active) continue;
                const float w = 0.5f * (1.0f - std::cos (twoPi * (float) gr.age / (float) gr.length));
                sL += sampleCubic (buf->left, gr.srcPos) * w * gr.panL;
                sR += sampleCubic (buf->right, gr.srcPos) * w * gr.panR;
                gr.srcPos += gr.srcInc;
                if (++gr.age >= gr.length || gr.srcPos >= (double) buf->numSamples)
                    gr.active = false;
            }

            const float g = env * velocity * p.outGainLin;
            if (outL != nullptr) outL[startIdx + i] += sL * g;
            if (outR != nullptr && outR != outL) outR[startIdx + i] += sR * g;
        }
    }

    // -------------------------------------------------------------------------
    // 3. Stretch (Pro) — MIT Signalsmith Stretch with Formant Preservation!
    // -------------------------------------------------------------------------
    void renderStretchPro (float* outL, float* outR, int startIdx, int count, double sr, const VoiceRenderParams& p) noexcept
    {
        if (! stretchReady) { renderVarispeed (outL, outR, startIdx, count, sr, p); return; }

        const int blockN = std::min (count, (int) stretchOutL.size());
        const float snapSemi = computeDynamicSnapSemi (playPos, p.snapPitch, 0.35f);
        const float totalSemi = (float) (baseSemiShift + (double) snapSemi);

        stretcher.setTransposeSemitones (totalSemi);
        stretcher.setFormantSemitones (p.formantSemi, true);

        const double srcSpeed = std::max (0.05, (double) p.speed) * (buf->sampleRate / sr);
        int inSamples = std::clamp ((int) std::llround ((double) blockN * srcSpeed), 1, (int) stretchInL.size());

        const int64_t span = std::max<int64_t> (64, endSample - startSample);
        bool reachedEnd = false;

        for (int i = 0; i < inSamples; ++i)
        {
            if (playPos >= (double) endSample)
            {
                if (p.loopOn)
                    playPos = (double) startSample + std::fmod (playPos - (double) startSample, (double) span);
                else
                {
                    stretchInL[(size_t) i] = 0.0f;
                    stretchInR[(size_t) i] = 0.0f;
                    reachedEnd = true;
                    continue;
                }
            }
            const int idx = std::clamp ((int) std::llround (playPos), 0, std::max (0, buf->numSamples - 1));
            stretchInL[(size_t) i] = buf->left[(size_t) idx];
            stretchInR[(size_t) i] = buf->right[(size_t) idx];
            playPos += 1.0;
        }

        float* inPtrs[2]  = { stretchInL.data(),  stretchInR.data() };
        float* outPtrs[2] = { stretchOutL.data(), stretchOutR.data() };
        stretcher.process (inPtrs, inSamples, outPtrs, blockN);

        for (int i = 0; i < blockN; ++i)
        {
            if (! advanceEnvelope()) return;
            const float g = env * velocity * p.outGainLin;
            if (outL != nullptr) outL[startIdx + i] += stretchOutL[(size_t) i] * g;
            if (outR != nullptr && outR != outL) outR[startIdx + i] += stretchOutR[(size_t) i] * g;
        }

        if (reachedEnd && ! p.loopOn)
            releasing = true;
    }

    // -------------------------------------------------------------------------
    // 4. Granular Cloud / Texture Engine (Grain Size, Density, Spray, Detune!)
    // -------------------------------------------------------------------------
    void renderGranular (float* outL, float* outR, int startIdx, int count, double sr, const VoiceRenderParams& p) noexcept
    {
        const double srcSpeed = std::max (0.0, (double) p.speed) * (buf->sampleRate / sr);
        const int grainLen = std::clamp ((int) std::llround ((double) p.grainSizeMs * 0.001 * sr), 64, (int) (0.4 * sr));
        const double density = std::clamp ((double) p.grainDensity, 1.0, 8.0);
        const double hopSamples = std::max (32.0, (double) grainLen / density);
        const double spraySamples = (double) p.grainSprayMs * 0.001 * sr;
        const float normGain = 1.0f / std::sqrt ((float) std::max (1.0, density * 0.5));
        const float twoPi = juce::MathConstants<float>::twoPi;

        for (int i = 0; i < count; ++i)
        {
            if (! advanceEnvelope()) return;

            if (srcSpeed > 0.0)
            {
                playPos += srcSpeed;
                if (! wrapOrStopPlayPos (p.loopOn)) return;
            }

            if (samplesUntilNextGrain <= 0.0)
            {
                const float snapSemi = computeDynamicSnapSemi (playPos, p.snapPitch, 0.25f);
                const float detuneSemi = (nextRand01() * 2.0f - 1.0f) * (p.grainDetuneCt * 0.01f);
                const double totalSemi = baseSemiShift + (double) snapSemi + (double) detuneSemi;
                const double gInc = std::clamp (std::pow (2.0, totalSemi / 12.0) * (buf->sampleRate / sr), 0.125, 8.0);

                // Spray position scatter clamped safely inside active buffer range
                const double scatter = (nextRand01() * 2.0 - 1.0) * spraySamples;
                const double center = std::clamp (playPos + scatter, (double) startSample, (double) std::max (startSample, endSample - 1));

                // Subtle stereo width spread when detune/spray is active
                const float panAmt = std::clamp (p.grainDetuneCt / 50.0f * 0.65f, 0.0f, 0.65f);
                const float pan = 0.5f + (nextRand01() - 0.5f) * panAmt;
                const float pL = std::cos (pan * juce::MathConstants<float>::halfPi) * 1.4142f * normGain;
                const float pR = std::sin (pan * juce::MathConstants<float>::halfPi) * 1.4142f * normGain;

                spawnGrain (center, gInc, grainLen, pL, pR);
                // Slight 8% jitter on hop prevents metallic comb-filtering in dense clouds
                samplesUntilNextGrain += hopSamples * (0.92 + 0.16 * (double) nextRand01());
            }
            samplesUntilNextGrain -= 1.0;

            float sL = 0.0f, sR = 0.0f;
            for (auto& gr : grains)
            {
                if (! gr.active) continue;
                const float w = 0.5f * (1.0f - std::cos (twoPi * (float) gr.age / (float) gr.length));
                sL += sampleCubic (buf->left, gr.srcPos) * w * gr.panL;
                sR += sampleCubic (buf->right, gr.srcPos) * w * gr.panR;
                gr.srcPos += gr.srcInc;
                if (++gr.age >= gr.length || gr.srcPos >= (double) buf->numSamples)
                    gr.active = false;
            }

            const float g = env * velocity * p.outGainLin;
            if (outL != nullptr) outL[startIdx + i] += sL * g;
            if (outR != nullptr && outR != outL) outR[startIdx + i] += sR * g;
        }
    }
};

} // namespace vocal
