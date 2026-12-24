#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <algorithm>
#include <cmath>

TNVocalSamplerProcessor::TNVocalSamplerProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "VocalSamplerState", createParameterLayout()),
      juce::Thread ("TNVocalAnalysisThread")
{
    for (auto& a : voiceNormPosAtomics) a.store (-1.0f, std::memory_order_relaxed);
    for (int i = 0; i < vocal::kMaxCandidates; ++i)
    {
        rootCandidates[(size_t) i].midiNote = 60;
        rootCandidates[(size_t) i].exactMidi = 60.0f;
        rootCandidates[(size_t) i].label = "C4";
    }

    masterBuffer.prepare (44100.0);

    for (auto* id : { "start", "pitch_rank", "algo", "gate_db", "slot", "freeze_trig",
                      "skip_silence", "snap_onsets", "auto_tune" })
        apvts.addParameterListener (id, this);

    startThread (juce::Thread::Priority::normal);
}

TNVocalSamplerProcessor::~TNVocalSamplerProcessor()
{
    signalThreadShouldExit();
    notify();
    stopThread (2000);

    for (auto* id : { "start", "pitch_rank", "algo", "gate_db", "slot", "freeze_trig",
                      "skip_silence", "snap_onsets", "auto_tune" })
        apvts.removeParameterListener (id, this);
}

juce::AudioProcessorValueTreeState::ParameterLayout TNVocalSamplerProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "start", 1 }, "Start / Seek",
        juce::NormalisableRange<float> (0.0f, 100.0f, 0.05f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%")));

    params.push_back (std::make_unique<juce::AudioParameterInt> (
        juce::ParameterID { "pitch_rank", 1 }, "Pitch Rank", 1, vocal::kMaxCandidates, 1));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "algo", 1 }, "Pitch Algorithm",
        juce::StringArray { "pYIN (Vocal)", "YIN-FFT (Fast)", "MPM (McLeod)",
                            "HPS (Harmonic)", "SpecACF (Cepstral)" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "gate_db", 1 }, "Gate Thresh",
        juce::NormalisableRange<float> (-60.0f, -6.0f, 0.5f), -40.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "slot", 1 }, "Buffer Slot",
        juce::StringArray { "Slot 1", "Slot 2", "Slot 3", "Slot 4" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "freeze_trig", 1 }, "Freeze", false));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "skip_silence", 1 }, "Skip Silence", true));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "snap_onsets", 1 }, "Snap Onsets", false));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "auto_tune", 1 }, "Auto-Tune Root", true));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "loop_mode", 1 }, "Loop", false));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "length_s", 1 }, "Length",
        juce::NormalisableRange<float> (0.08f, 30.0f, 0.01f, 0.35f), 4.0f,
        juce::AudioParameterFloatAttributes().withLabel ("s")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "attack_ms", 1 }, "Attack",
        juce::NormalisableRange<float> (1.0f, 1000.0f, 0.5f, 0.35f), 8.0f,
        juce::AudioParameterFloatAttributes().withLabel ("ms")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "release_ms", 1 }, "Release",
        juce::NormalisableRange<float> (5.0f, 2000.0f, 1.0f, 0.35f), 120.0f,
        juce::AudioParameterFloatAttributes().withLabel ("ms")));

    params.push_back (std::make_unique<juce::AudioParameterInt> (
        juce::ParameterID { "octave", 1 }, "Octave", -2, 2, 0));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "fine_cents", 1 }, "Fine Tune",
        juce::NormalisableRange<float> (-50.0f, 50.0f, 0.5f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("ct")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "in_gain_db", 1 }, "Input Gain",
        juce::NormalisableRange<float> (-24.0f, 24.0f, 0.5f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "out_gain_db", 1 }, "Output Gain",
        juce::NormalisableRange<float> (-24.0f, 12.0f, 0.5f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "monitor", 1 }, "Input Monitor", false));

    return { params.begin(), params.end() };
}

void TNVocalSamplerProcessor::prepareToPlay (double sampleRate, int /*samplesPerBlock*/)
{
    const double sr = (sampleRate > 8000.0) ? sampleRate : 44100.0;
    if (std::abs (sr - currentSampleRate) > 1.0 || masterBuffer.getCapacitySamples() == 0)
    {
        currentSampleRate = sr;
        masterBuffer.prepare (sr);
        liveEngine.reset();
    }
    for (auto& v : voices) v.active = false;
    for (auto& a : voiceNormPosAtomics) a.store (-1.0f, std::memory_order_relaxed);
}

void TNVocalSamplerProcessor::releaseResources() {}

bool TNVocalSamplerProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::stereo() && out != juce::AudioChannelSet::mono())
        return false;
    const auto& in = layouts.getMainInputChannelSet();
    return in.isDisabled() || in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
}

void TNVocalSamplerProcessor::parameterChanged (const juce::String& parameterID, float newValue)
{
    if (parameterID == "freeze_trig")
    {
        const bool isHigh = (newValue > 0.5f);
        const bool wasHigh = lastFreezeParamState.exchange (isHigh, std::memory_order_acq_rel);
        if (isHigh && ! wasHigh)
            requestFreeze (true);
        return;
    }

    if (parameterID == "algo" || parameterID == "gate_db")
    {
        reanalyzePending.store (true, std::memory_order_release);
        notify();
        return;
    }

    if (parameterID == "start" || parameterID == "pitch_rank" || parameterID == "slot"
        || parameterID == "skip_silence" || parameterID == "snap_onsets" || parameterID == "auto_tune")
    {
        rootRecalcPending.store (true, std::memory_order_release);
        notify();
    }
}

void TNVocalSamplerProcessor::requestFreeze (bool advanceSlot)
{
    freezeAdvanceSlot.store (advanceSlot, std::memory_order_relaxed);
    freezePending.store (true, std::memory_order_release);
    notify();
}

void TNVocalSamplerProcessor::requestReanalyzeActiveSlot()
{
    reanalyzePending.store (true, std::memory_order_release);
    notify();
}

void TNVocalSamplerProcessor::pumpAnalysisSync()
{
    const auto algo = (vocal::PitchAlgo) std::clamp ((int) std::lround (apvts.getRawParameterValue ("algo")->load()), 0, 4);
    const float gateDb = apvts.getRawParameterValue ("gate_db")->load();
    while (masterBuffer.pumpAnalysis (liveEngine, algo, gateDb, 128) > 0) {}
}

void TNVocalSamplerProcessor::freezeNowSync (bool advanceSlot)
{
    pumpAnalysisSync();
    const auto algo = (vocal::PitchAlgo) std::clamp ((int) std::lround (apvts.getRawParameterValue ("algo")->load()), 0, 4);
    const float gateDb = apvts.getRawParameterValue ("gate_db")->load();

    auto snap = masterBuffer.createChronologicalSnapshot (algo, gateDb, false);
    if (! snap || ! snap->valid) return;

    int targetSlot = 0;
    {
        const juce::SpinLock::ScopedLockType sl (slotLock);
        if (advanceSlot)
        {
            targetSlot = nextFreezeSlot;
            nextFreezeSlot = (nextFreezeSlot + 1) % vocal::kNumFreezeSlots;
        }
        else
        {
            targetSlot = getActiveSlotIndex();
        }
        frozenSlots[(size_t) targetSlot] = snap;
    }

    if (auto* p = apvts.getParameter ("slot"))
        p->setValueNotifyingHost (p->convertTo0to1 ((float) targetSlot));

    updateStartAndRootLocked (snap);
}

void TNVocalSamplerProcessor::reanalyzeActiveSlotSync()
{
    const auto algo = (vocal::PitchAlgo) std::clamp ((int) std::lround (apvts.getRawParameterValue ("algo")->load()), 0, 4);
    const float gateDb = apvts.getRawParameterValue ("gate_db")->load();
    const int slotIdx = getActiveSlotIndex();

    std::shared_ptr<vocal::FrozenBuffer> cur;
    {
        const juce::SpinLock::ScopedLockType sl (slotLock);
        cur = frozenSlots[(size_t) slotIdx];
    }
    if (! cur || ! cur->valid) return;

    // Make an updated copy off-thread so audio playback never contends!
    auto updated = std::make_shared<vocal::FrozenBuffer> (*cur);
    if (updated->analyzedAlgo != algo)
        vocal::RollingMasterBuffer::reanalyzeFrozen (*updated, algo, gateDb);
    else
        updated->rebuildSegmentsAndOnsets (gateDb);

    {
        const juce::SpinLock::ScopedLockType sl (slotLock);
        frozenSlots[(size_t) slotIdx] = updated;
    }
    updateStartAndRootLocked (updated);
}

void TNVocalSamplerProcessor::updateStartAndRootLocked (const std::shared_ptr<const vocal::FrozenBuffer>& fb)
{
    if (! fb || ! fb->valid || fb->frames.empty())
    {
        currentStartFrameAtomic.store (0, std::memory_order_relaxed);
        currentStartSampleAtomic.store (0, std::memory_order_relaxed);
        return;
    }

    const float seek01     = apvts.getRawParameterValue ("start")->load() * 0.01f;
    const bool skipSilence = apvts.getRawParameterValue ("skip_silence")->load() > 0.5f;
    const bool snapOnsets  = apvts.getRawParameterValue ("snap_onsets")->load() > 0.5f;
    const int pitchRank    = std::clamp ((int) std::lround (apvts.getRawParameterValue ("pitch_rank")->load()), 1, vocal::kMaxCandidates);

    const int startFrame = fb->mapSeekToFrame (seek01, skipSilence, snapOnsets);
    const int64_t startSample = fb->frameToSample (startFrame);
    auto cands = vocal::VocalPitchEngine::computePhraseRootCandidates (fb->frames, startFrame);

    {
        const juce::SpinLock::ScopedLockType rl (rootLock);
        rootCandidates = cands;
    }

    const auto& chosen = cands[(size_t) (pitchRank - 1)];
    currentStartFrameAtomic.store (startFrame, std::memory_order_relaxed);
    currentStartSampleAtomic.store (startSample, std::memory_order_relaxed);
    activeRootMidiIntAtomic.store (chosen.midiNote, std::memory_order_relaxed);
    activeRootMidiExactAtomic.store (chosen.exactMidi, std::memory_order_relaxed);
}

void TNVocalSamplerProcessor::run()
{
    vocal::PitchAlgo lastAlgo = vocal::PitchAlgo::PYIN;
    while (! threadShouldExit())
    {
        const auto algo = (vocal::PitchAlgo) std::clamp ((int) std::lround (apvts.getRawParameterValue ("algo")->load()), 0, 4);
        const float gateDb = apvts.getRawParameterValue ("gate_db")->load();
        if (algo != lastAlgo)
        {
            liveEngine.reset();
            lastAlgo = algo;
        }

        // Continuously analyze rolling 30s master buffer
        const int hops = masterBuffer.pumpAnalysis (liveEngine, algo, gateDb, 24);
        if (hops > 0)
        {
            // Peek latest analyzed frame for live HUD pitch indicator
            auto latest = masterBuffer.createChronologicalSnapshot (algo, gateDb, false);
            if (latest && latest->valid && ! latest->frames.empty())
            {
                const auto& f = latest->frames.back();
                liveGateOpenAtomic.store (f.gateOpen, std::memory_order_relaxed);
                liveDetectedMidiAtomic.store (f.voiced ? f.bestMidi : 0.0f, std::memory_order_relaxed);
            }
        }

        if (freezePending.exchange (false, std::memory_order_acq_rel))
        {
            freezeNowSync (freezeAdvanceSlot.load (std::memory_order_relaxed));
        }
        else if (reanalyzePending.exchange (false, std::memory_order_acq_rel))
        {
            reanalyzeActiveSlotSync();
        }
        else if (rootRecalcPending.exchange (false, std::memory_order_acq_rel))
        {
            updateStartAndRootLocked (getActiveFrozenBuffer());
        }

        wait (12);
    }
}

void TNVocalSamplerProcessor::seekToBufferFraction (float frac01)
{
    auto fb = getActiveFrozenBuffer();
    if (! fb || ! fb->valid || fb->frames.empty()) return;

    const int targetFrame = std::clamp ((int) std::lround (frac01 * (float) (fb->frames.size() - 1)),
                                        0, (int) fb->frames.size() - 1);
    const bool skipSilence = apvts.getRawParameterValue ("skip_silence")->load() > 0.5f;
    const bool snapOnsets  = apvts.getRawParameterValue ("snap_onsets")->load() > 0.5f;

    float seekNorm = std::clamp (frac01, 0.0f, 1.0f);
    if (snapOnsets && ! fb->onsetFrames.empty())
    {
        int bestIdx = 0;
        int bestDist = 999999;
        for (int i = 0; i < (int) fb->onsetFrames.size(); ++i)
        {
            const int d = std::abs (fb->onsetFrames[(size_t) i] - targetFrame);
            if (d < bestDist) { bestDist = d; bestIdx = i; }
        }
        seekNorm = ((float) bestIdx + 0.5f) / (float) fb->onsetFrames.size();
    }
    else if (skipSilence && ! fb->activeSegments.empty() && fb->totalActiveFrames > 0)
    {
        int accum = 0;
        bool found = false;
        for (const auto& seg : fb->activeSegments)
        {
            if (targetFrame < seg.startFrame) { found = true; break; }
            if (targetFrame < seg.endFrame) { accum += (targetFrame - seg.startFrame); found = true; break; }
            accum += (seg.endFrame - seg.startFrame);
        }
        if (! found) accum = fb->totalActiveFrames - 1;
        seekNorm = (float) accum / (float) std::max (1, fb->totalActiveFrames - 1);
    }

    if (auto* p = apvts.getParameter ("start"))
        p->setValueNotifyingHost (std::clamp (seekNorm, 0.0f, 1.0f));
}

float TNVocalSamplerProcessor::sampleCubic (const std::vector<float>& data, double pos) noexcept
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

void TNVocalSamplerProcessor::startVoice (int channel, int midiNote, float velocity,
                                          const std::shared_ptr<const vocal::FrozenBuffer>& fb,
                                          int64_t startSamp, int64_t endSamp, float rootMidiFloat)
{
    if (! fb || ! fb->valid || startSamp >= fb->numSamples) return;

    const float attackMs  = apvts.getRawParameterValue ("attack_ms")->load (std::memory_order_relaxed);
    const float releaseMs = apvts.getRawParameterValue ("release_ms")->load (std::memory_order_relaxed);
    const int octave      = (int) std::lround (apvts.getRawParameterValue ("octave")->load (std::memory_order_relaxed));
    const float fineCents = apvts.getRawParameterValue ("fine_cents")->load (std::memory_order_relaxed);

    // Find free voice or steal oldest releasing / oldest active voice
    int pick = -1;
    for (int i = 0; i < kMaxVoices; ++i)
        if (! voices[(size_t) i].active) { pick = i; break; }

    if (pick < 0)
    {
        uint64_t oldestAge = UINT64_MAX;
        for (int i = 0; i < kMaxVoices; ++i)
        {
            const uint64_t score = voices[(size_t) i].releasing ? voices[(size_t) i].age : (voices[(size_t) i].age + (1ULL << 40));
            if (score < oldestAge) { oldestAge = score; pick = i; }
        }
    }

    const double semiShift = ((double) midiNote - (double) rootMidiFloat)
                           + (double) octave * 12.0 + (double) fineCents * 0.01;
    const double ratio = std::pow (2.0, semiShift / 12.0) * (fb->sampleRate / currentSampleRate);

    auto& v = voices[(size_t) pick];
    v.active = true;
    v.releasing = false;
    v.channel = channel;
    v.midiNote = midiNote;
    v.velocity = velocity;
    v.playPos = (double) startSamp;
    v.startSample = startSamp;
    v.endSample = std::clamp (endSamp, startSamp + 64, (int64_t) fb->numSamples);
    v.pitchRatio = std::clamp (ratio, 0.0625, 16.0);
    v.env = 0.0f;
    v.attackInc  = 1.0f / std::max (1.0f, (float) (attackMs  * 0.001 * currentSampleRate));
    v.releaseDec = 1.0f / std::max (1.0f, (float) (releaseMs * 0.001 * currentSampleRate));
    v.age = ++voiceAgeCounter;
    v.buf = fb;
}

void TNVocalSamplerProcessor::releaseVoice (int channel, int midiNote)
{
    for (auto& v : voices)
        if (v.active && ! v.releasing && v.channel == channel && v.midiNote == midiNote)
            v.releasing = true;
}

void TNVocalSamplerProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    const int numInCh = getTotalNumInputChannels();
    const int numOutCh = buffer.getNumChannels();

    const float inGainDb  = apvts.getRawParameterValue ("in_gain_db")->load (std::memory_order_relaxed);
    const float outGainDb = apvts.getRawParameterValue ("out_gain_db")->load (std::memory_order_relaxed);
    const bool monitorOn  = apvts.getRawParameterValue ("monitor")->load (std::memory_order_relaxed) > 0.5f;
    const bool loopOn     = apvts.getRawParameterValue ("loop_mode")->load (std::memory_order_relaxed) > 0.5f;
    const float lengthSec = apvts.getRawParameterValue ("length_s")->load (std::memory_order_relaxed);
    const bool autoTune   = apvts.getRawParameterValue ("auto_tune")->load (std::memory_order_relaxed) > 0.5f;

    const float inGainLin  = juce::Decibels::decibelsToGain (inGainDb);
    const float outGainLin = juce::Decibels::decibelsToGain (outGainDb);

    // 1. Always record incoming audio continuously into 30s Master Ring Buffer!
    if (numInCh > 0 && numSamples > 0)
    {
        const float* inL = buffer.getReadPointer (0);
        const float* inR = (numInCh > 1) ? buffer.getReadPointer (1) : inL;
        masterBuffer.pushStereo (inL, inR, numSamples, inGainLin);

        double sumSq = 0.0;
        for (int i = 0; i < numSamples; ++i)
        {
            const float m = 0.5f * (inL[i] + inR[i]) * inGainLin;
            sumSq += (double) m * (double) m;
        }
        const float rms = (float) std::sqrt (sumSq / (double) numSamples);
        inputMeterDbAtomic.store ((rms > 1e-6f) ? 20.0f * std::log10 (rms) : -96.0f, std::memory_order_relaxed);
    }

    // Clear buffer unless input monitoring is explicitly enabled
    if (! monitorOn)
        buffer.clear();
    else
        buffer.applyGain (inGainLin);

    // 2. Snapshot current active FrozenBuffer pointer cleanly (20ns lock!)
    std::shared_ptr<const vocal::FrozenBuffer> activeBuf;
    {
        const juce::SpinLock::ScopedTryLockType sl (slotLock);
        if (sl.isLocked())
            activeBuf = frozenSlots[(size_t) getActiveSlotIndex()];
    }

    const int64_t startSamp = currentStartSampleAtomic.load (std::memory_order_relaxed);
    const int64_t lenSamp = (int64_t) std::llround ((double) lengthSec * currentSampleRate);
    const int64_t endSamp = startSamp + std::max<int64_t> (256, lenSamp);
    const float rootMidi = autoTune
                               ? activeRootMidiExactAtomic.load (std::memory_order_relaxed)
                               : (float) activeRootMidiIntAtomic.load (std::memory_order_relaxed);

    // 3. Handle incoming MIDI Note-On / Note-Off
    auto midiIt = midiMessages.begin();

    auto* outL = (numOutCh > 0) ? buffer.getWritePointer (0) : nullptr;
    auto* outR = (numOutCh > 1) ? buffer.getWritePointer (1) : outL;

    const double xfadeSamples = std::min (512.0, std::max (32.0, 0.012 * currentSampleRate));

    for (int s = 0; s < numSamples; ++s)
    {
        while (midiIt != midiMessages.end() && (*midiIt).samplePosition <= s)
        {
            const auto msg = (*midiIt).getMessage();
            if (msg.isNoteOn())
                startVoice (msg.getChannel(), msg.getNoteNumber(), msg.getFloatVelocity(),
                            activeBuf, startSamp, endSamp, rootMidi);
            else if (msg.isNoteOff())
                releaseVoice (msg.getChannel(), msg.getNoteNumber());
            else if (msg.isAllNotesOff() || msg.isAllSoundOff())
                for (auto& v : voices) v.releasing = true;
            ++midiIt;
        }

        float mixL = 0.0f;
        float mixR = 0.0f;

        for (auto& v : voices)
        {
            if (! v.active || ! v.buf) continue;

            if (v.releasing)
            {
                v.env -= v.releaseDec;
                if (v.env <= 0.0f) { v.active = false; v.buf.reset(); continue; }
            }
            else if (v.env < 1.0f)
            {
                v.env = std::min (1.0f, v.env + v.attackInc);
            }

            if (v.playPos >= (double) v.endSample)
            {
                if (loopOn && (v.endSample - v.startSample) > 256)
                    v.playPos = (double) v.startSample + std::fmod (v.playPos - (double) v.startSample, (double) (v.endSample - v.startSample));
                else
                {
                    v.active = false;
                    v.buf.reset();
                    continue;
                }
            }

            float sL = sampleCubic (v.buf->left, v.playPos);
            float sR = sampleCubic (v.buf->right, v.playPos);

            // Equal-power loop tail crossfade into loop start when Loop is ON
            if (loopOn && (double) v.endSample - v.playPos < xfadeSamples && (v.endSample - v.startSample) > (int64_t) (xfadeSamples * 2.0))
            {
                const float alpha = (float) (((double) v.endSample - v.playPos) / xfadeSamples); // 1 -> 0
                const double wrapPos = (double) v.startSample + (xfadeSamples - ((double) v.endSample - v.playPos));
                const float wL = sampleCubic (v.buf->left, wrapPos);
                const float wR = sampleCubic (v.buf->right, wrapPos);
                sL = sL * alpha + wL * (1.0f - alpha);
                sR = sR * alpha + wR * (1.0f - alpha);
            }

            const float g = v.env * v.velocity * outGainLin;
            mixL += sL * g;
            mixR += sR * g;

            v.playPos += v.pitchRatio;
        }

        if (outL != nullptr) outL[s] += mixL;
        if (outR != nullptr && outR != outL) outR[s] += mixR;
    }

    // Update live playhead telemetry for UI visualizer
    for (int i = 0; i < kMaxVoices; ++i)
    {
        if (voices[(size_t) i].active && voices[(size_t) i].buf && voices[(size_t) i].buf->numSamples > 0)
            voiceNormPosAtomics[(size_t) i].store ((float) (voices[(size_t) i].playPos / (double) voices[(size_t) i].buf->numSamples), std::memory_order_relaxed);
        else
            voiceNormPosAtomics[(size_t) i].store (-1.0f, std::memory_order_relaxed);
    }
}

std::shared_ptr<const vocal::FrozenBuffer> TNVocalSamplerProcessor::getActiveFrozenBuffer() const
{
    const juce::SpinLock::ScopedLockType sl (slotLock);
    return frozenSlots[(size_t) getActiveSlotIndex()];
}

bool TNVocalSamplerProcessor::isSlotPopulated (int slotIdx) const
{
    if (slotIdx < 0 || slotIdx >= vocal::kNumFreezeSlots) return false;
    const juce::SpinLock::ScopedLockType sl (slotLock);
    return frozenSlots[(size_t) slotIdx] != nullptr && frozenSlots[(size_t) slotIdx]->valid;
}

int TNVocalSamplerProcessor::getActiveSlotIndex() const
{
    return std::clamp ((int) std::lround (apvts.getRawParameterValue ("slot")->load (std::memory_order_relaxed)),
                       0, vocal::kNumFreezeSlots - 1);
}

float TNVocalSamplerProcessor::getRecordedSeconds() const
{
    const double sr = std::max (8000.0, masterBuffer.getSampleRate());
    return (float) std::min (vocal::kMaxRecordSeconds, (double) masterBuffer.getTotalWritten() / sr);
}

std::array<vocal::RootCandidate, vocal::kMaxCandidates> TNVocalSamplerProcessor::getRootCandidates() const
{
    const juce::SpinLock::ScopedLockType rl (rootLock);
    return rootCandidates;
}

int TNVocalSamplerProcessor::getActiveRootMidiInt() const
{
    return activeRootMidiIntAtomic.load (std::memory_order_relaxed);
}

float TNVocalSamplerProcessor::getActiveRootMidiFloat() const
{
    return activeRootMidiExactAtomic.load (std::memory_order_relaxed);
}

TNVocalSamplerProcessor::VoiceTelemetry TNVocalSamplerProcessor::getVoiceTelemetry() const noexcept
{
    VoiceTelemetry t;
    for (int i = 0; i < kMaxVoices; ++i)
        t.normPos[(size_t) i] = voiceNormPosAtomics[(size_t) i].load (std::memory_order_relaxed);
    return t;
}

void TNVocalSamplerProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void TNVocalSamplerProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* TNVocalSamplerProcessor::createEditor()
{
    return new TNVocalSamplerEditor (*this);
}

#if ! TN_BUILDING_UNIT_TESTS
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new TNVocalSamplerProcessor();
}
#endif
