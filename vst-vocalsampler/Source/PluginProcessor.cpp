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
    for (auto& v : voices) v.prepare (44100.0, 512);
    retiredBuffers.reserve (64);

    for (auto* id : { "start", "pitch_rank", "algo", "gate_db", "slot", "freeze_trig",
                      "skip_silence", "snap_onsets", "snap_pitch" })
        apvts.addParameterListener (id, this);

    startThread (juce::Thread::Priority::normal);
}

TNVocalSamplerProcessor::~TNVocalSamplerProcessor()
{
    signalThreadShouldExit();
    notify();
    stopThread (2000);

    for (auto* id : { "start", "pitch_rank", "algo", "gate_db", "slot", "freeze_trig",
                      "skip_silence", "snap_onsets", "snap_pitch" })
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

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "pitch_mode", 1 }, "Pitch Mode",
        juce::StringArray { "Varispeed", "Vocal PSOLA", "Stretch (Pro)", "Granular" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "play_mode", 1 }, "Play Mode",
        juce::StringArray { "Chromatic", "Slice (Gaps)" }, 0));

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
        juce::ParameterID { "snap_pitch", 1 }, "Snap Pitch", true));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "loop_mode", 1 }, "Loop", false));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "speed", 1 }, "Speed",
        juce::NormalisableRange<float> (0.0f, 3.0f, 0.01f, 0.6f), 1.0f,
        juce::AudioParameterFloatAttributes().withLabel ("x")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "formant", 1 }, "Formant",
        juce::NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("st")));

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

    // Granular texture controls (grayed out in UI unless Pitch Mode == Granular)
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "grain_size", 1 }, "Grain Size",
        juce::NormalisableRange<float> (15.0f, 350.0f, 1.0f, 0.5f), 80.0f,
        juce::AudioParameterFloatAttributes().withLabel ("ms")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "grain_density", 1 }, "Grain Density",
        juce::NormalisableRange<float> (1.0f, 8.0f, 0.1f), 3.0f,
        juce::AudioParameterFloatAttributes().withLabel ("x")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "grain_spray", 1 }, "Grain Spray",
        juce::NormalisableRange<float> (0.0f, 250.0f, 1.0f, 0.5f), 15.0f,
        juce::AudioParameterFloatAttributes().withLabel ("ms")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "grain_detune", 1 }, "Grain Detune",
        juce::NormalisableRange<float> (0.0f, 50.0f, 0.5f), 8.0f,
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

void TNVocalSamplerProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    const double sr = (sampleRate > 8000.0) ? sampleRate : 44100.0;
    const int bs = std::max (64, samplesPerBlock);
    if (std::abs (sr - currentSampleRate) > 1.0 || masterBuffer.getCapacitySamples() == 0)
    {
        currentSampleRate = sr;
        masterBuffer.prepare (sr);
        liveEngine.reset();
    }
    currentBlockSize = bs;
    for (auto& v : voices)
    {
        v.active = false;
        v.prepare (sr, bs);
    }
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
        || parameterID == "skip_silence" || parameterID == "snap_onsets" || parameterID == "snap_pitch")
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

        const int hops = masterBuffer.pumpAnalysis (liveEngine, algo, gateDb, 24);
        if (hops > 0)
        {
            liveGateOpenAtomic.store (masterBuffer.getLatestGateOpen(), std::memory_order_relaxed);
            liveDetectedMidiAtomic.store (masterBuffer.getLatestMidi(), std::memory_order_relaxed);
        }

        drainRetiredBuffers();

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

        const int expTarget = exportPendingTarget.exchange (-1, std::memory_order_acq_rel);
        if (expTarget >= 0 && expTarget <= 2)
        {
            {
                const juce::SpinLock::ScopedLockType sl (statusLock);
                exportStatusText = "Exporting WAV + Ableton preset & sending to Live...";
            }
            const auto res = exportAbletonPresetSync ((vocal::AbletonTarget) expTarget, true);
            {
                const juce::SpinLock::ScopedLockType sl (statusLock);
                exportStatusText = res.message;
            }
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
        int bestIdx = 0, bestDist = 999999;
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

void TNVocalSamplerProcessor::triggerMidiNote (int channel, int midiNote, float velocity,
                                               const std::shared_ptr<const vocal::FrozenBuffer>& fb,
                                               int64_t startSamp, int64_t lenSamp,
                                               vocal::PlayMode playMode, vocal::PitchMode pitchMode,
                                               bool snapPitch, float speed, float formantSemi)
{
    if (! fb || ! fb->valid || fb->numSamples <= 64) return;

    const float attackMs  = apvts.getRawParameterValue ("attack_ms")->load (std::memory_order_relaxed);
    const float releaseMs = apvts.getRawParameterValue ("release_ms")->load (std::memory_order_relaxed);
    const int octave      = (int) std::lround (apvts.getRawParameterValue ("octave")->load (std::memory_order_relaxed));
    const float fineCents = apvts.getRawParameterValue ("fine_cents")->load (std::memory_order_relaxed);

    int64_t vStart = startSamp;
    int64_t vEnd   = std::min<int64_t> ((int64_t) fb->numSamples, startSamp + lenSamp);
    double semiShift = 0.0;
    float snapSemi = 0.0f;
    float rootHz = 220.0f;
    int sliceIdx = -1;

    if (playMode == vocal::PlayMode::SliceGaps)
    {
        // Map detected silence-gap sections sequentially across the keyboard starting at C3 (48)!
        const int numSlices = (int) fb->activeSegments.size();
        if (numSlices == 0) return;

        const int rel = midiNote - kSliceBaseMidi;
        if (rel < 0 || rel >= numSlices)
            return; // outside mapped slice key range

        const auto& seg = fb->activeSegments[(size_t) rel];
        vStart = seg.startSample;
        vEnd   = std::min<int64_t> (seg.endSample, seg.startSample + lenSamp);
        semiShift = (double) octave * 12.0 + (double) fineCents * 0.01;
        snapSemi  = snapPitch ? seg.snapSemi : 0.0f; // Nearest-semitone correction only when Snap Pitch is ON!
        rootHz    = vocal::midiToHz (seg.exactSungMidi);
        sliceIdx  = rel;
        lastTriggeredSliceAtomic.store (rel, std::memory_order_relaxed);
    }
    else
    {
        // Chromatic mode: map first sung note after Start to matching keyboard key!
        const int rootInt = activeRootMidiIntAtomic.load (std::memory_order_relaxed);
        const float rootExact = activeRootMidiExactAtomic.load (std::memory_order_relaxed);
        semiShift = ((double) midiNote - (double) rootInt)
                  + (double) octave * 12.0 + (double) fineCents * 0.01;
        // Snap Pitch aligns fractional out-of-tune root to exact concert pitch + continuous per-frame correction!
        snapSemi  = snapPitch ? ((float) rootInt - rootExact) : 0.0f;
        rootHz    = vocal::midiToHz (rootExact);
    }

    // Pick free voice (cap Stretch Pro cleanly at 6 simultaneous voices to protect audio buffer headroom!)
    const int voiceCap = (pitchMode == vocal::PitchMode::StretchPro) ? std::min (6, kMaxVoices) : kMaxVoices;
    int pick = -1;
    for (int i = 0; i < voiceCap; ++i)
        if (! voices[(size_t) i].active) { pick = i; break; }

    if (pick < 0)
    {
        uint64_t oldestAge = UINT64_MAX;
        for (int i = 0; i < voiceCap; ++i)
        {
            const uint64_t sc = voices[(size_t) i].releasing ? voices[(size_t) i].age : (voices[(size_t) i].age + (1ULL << 40));
            if (sc < oldestAge) { oldestAge = sc; pick = i; }
        }
    }

    retireBufferOffAudioThread (voices[(size_t) pick].buf);
    voices[(size_t) pick].trigger (channel, midiNote, velocity, fb,
                                   vStart, vEnd, semiShift, snapSemi, rootHz,
                                   attackMs, releaseMs, currentSampleRate,
                                   pitchMode, speed, formantSemi,
                                   sliceIdx, ++voiceAgeCounter);
}

void TNVocalSamplerProcessor::releaseMidiNote (int channel, int midiNote)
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

    const float inGainDb   = apvts.getRawParameterValue ("in_gain_db")->load (std::memory_order_relaxed);
    const float outGainDb  = apvts.getRawParameterValue ("out_gain_db")->load (std::memory_order_relaxed);
    const bool monitorOn   = apvts.getRawParameterValue ("monitor")->load (std::memory_order_relaxed) > 0.5f;
    const auto pitchMode   = (vocal::PitchMode) std::clamp ((int) std::lround (apvts.getRawParameterValue ("pitch_mode")->load (std::memory_order_relaxed)), 0, 3);
    const auto playMode    = (vocal::PlayMode)  std::clamp ((int) std::lround (apvts.getRawParameterValue ("play_mode")->load (std::memory_order_relaxed)), 0, 1);
    const bool loopOn      = apvts.getRawParameterValue ("loop_mode")->load (std::memory_order_relaxed) > 0.5f;
    const bool snapPitch   = apvts.getRawParameterValue ("snap_pitch")->load (std::memory_order_relaxed) > 0.5f;
    const float speed      = apvts.getRawParameterValue ("speed")->load (std::memory_order_relaxed);
    const float formantSt  = apvts.getRawParameterValue ("formant")->load (std::memory_order_relaxed);
    const float lengthSec  = apvts.getRawParameterValue ("length_s")->load (std::memory_order_relaxed);

    const float inGainLin  = juce::Decibels::decibelsToGain (inGainDb);
    const float outGainLin = juce::Decibels::decibelsToGain (outGainDb);

    // 1. Always record incoming audio continuously into 30s Master Ring Buffer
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

    if (! monitorOn)
        buffer.clear();
    else
        buffer.applyGain (inGainLin);

    // 2. Snapshot current active FrozenBuffer pointer
    std::shared_ptr<const vocal::FrozenBuffer> activeBuf;
    {
        const juce::SpinLock::ScopedTryLockType sl (slotLock);
        if (sl.isLocked())
            activeBuf = frozenSlots[(size_t) getActiveSlotIndex()];
    }

    const int64_t startSamp = currentStartSampleAtomic.load (std::memory_order_relaxed);
    const int64_t lenSamp   = std::max<int64_t> (256, (int64_t) std::llround ((double) lengthSec * currentSampleRate));

    vocal::VoiceRenderParams rp;
    rp.pitchMode     = pitchMode;
    rp.loopOn        = loopOn;
    rp.snapPitch     = snapPitch;
    rp.speed         = speed;
    rp.formantSemi   = formantSt;
    rp.outGainLin    = outGainLin;
    rp.grainSizeMs   = apvts.getRawParameterValue ("grain_size")->load (std::memory_order_relaxed);
    rp.grainDensity  = apvts.getRawParameterValue ("grain_density")->load (std::memory_order_relaxed);
    rp.grainSprayMs  = apvts.getRawParameterValue ("grain_spray")->load (std::memory_order_relaxed);
    rp.grainDetuneCt = apvts.getRawParameterValue ("grain_detune")->load (std::memory_order_relaxed);

    auto* outL = (numOutCh > 0) ? buffer.getWritePointer (0) : nullptr;
    auto* outR = (numOutCh > 1) ? buffer.getWritePointer (1) : outL;

    // 3. Process sample-accurate sub-blocks between MIDI events so ALL 4 engines (including block-based Signalsmith Stretch!) have exact timing!
    int cursor = 0;
    for (const auto metadata : midiMessages)
    {
        const int evPos = std::clamp (metadata.samplePosition, cursor, numSamples);
        if (evPos > cursor)
        {
            for (auto& v : voices)
                if (v.active) v.renderBlock (outL, outR, cursor, evPos - cursor, currentSampleRate, rp);
            cursor = evPos;
        }

        const auto msg = metadata.getMessage();
        if (msg.isNoteOn())
            triggerMidiNote (msg.getChannel(), msg.getNoteNumber(), msg.getFloatVelocity(),
                             activeBuf, startSamp, lenSamp, playMode, pitchMode, snapPitch, speed, formantSt);
        else if (msg.isNoteOff())
            releaseMidiNote (msg.getChannel(), msg.getNoteNumber());
        else if (msg.isAllNotesOff() || msg.isAllSoundOff())
            for (auto& v : voices) v.releasing = true;
    }

    if (cursor < numSamples)
    {
        for (auto& v : voices)
            if (v.active) v.renderBlock (outL, outR, cursor, numSamples - cursor, currentSampleRate, rp);
    }

    // Update live playhead telemetry & safely retire finished voice buffer refs off the audio thread!
    for (int i = 0; i < kMaxVoices; ++i)
    {
        if (voices[(size_t) i].active && voices[(size_t) i].buf && voices[(size_t) i].buf->numSamples > 0)
        {
            voiceNormPosAtomics[(size_t) i].store ((float) (voices[(size_t) i].playPos / (double) voices[(size_t) i].buf->numSamples), std::memory_order_relaxed);
        }
        else
        {
            voiceNormPosAtomics[(size_t) i].store (-1.0f, std::memory_order_relaxed);
            if (voices[(size_t) i].buf)
                retireBufferOffAudioThread (voices[(size_t) i].buf);
        }
    }
    retireBufferOffAudioThread (activeBuf);
}

void TNVocalSamplerProcessor::retireBufferOffAudioThread (std::shared_ptr<const vocal::FrozenBuffer>& ptr) noexcept
{
    if (! ptr) return;
    // Fast path: if background/slot still holds another reference (use_count > 1), decrementing won't free memory!
    if (ptr.use_count() > 1)
    {
        ptr.reset();
        return;
    }
    // Last reference! Hand off to background thread so ~FrozenBuffer() NEVER calls free() on the audio thread!
    const juce::SpinLock::ScopedTryLockType gl (gcLock);
    if (gl.isLocked() && retiredBuffers.size() < retiredBuffers.capacity())
    {
        retiredBuffers.push_back (std::move (ptr));
    }
    // If lock contended, leave ptr until next block (still zero free on audio thread!)
}

void TNVocalSamplerProcessor::drainRetiredBuffers()
{
    std::vector<std::shared_ptr<const vocal::FrozenBuffer>> toFree;
    {
        const juce::SpinLock::ScopedLockType gl (gcLock);
        if (! retiredBuffers.empty())
            toFree.swap (retiredBuffers);
    }
    // Destroyed here on background thread!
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

vocal::ExportRequest TNVocalSamplerProcessor::buildExportRequest (vocal::AbletonTarget target) const
{
    vocal::ExportRequest req;
    req.target        = target;
    req.buf           = getActiveFrozenBuffer();
    req.playMode      = (vocal::PlayMode) std::clamp ((int) std::lround (apvts.getRawParameterValue ("play_mode")->load()), 0, 1);
    req.startSample   = currentStartSampleAtomic.load (std::memory_order_relaxed);
    const float lenS  = apvts.getRawParameterValue ("length_s")->load();
    req.lengthSamples = (int64_t) std::llround ((double) lenS * std::max (8000.0, currentSampleRate));
    req.rootMidi      = activeRootMidiIntAtomic.load (std::memory_order_relaxed);
    req.octaveShift   = (int) std::lround (apvts.getRawParameterValue ("octave")->load());
    req.snapPitch     = apvts.getRawParameterValue ("snap_pitch")->load() > 0.5f;
    req.loopOn        = apvts.getRawParameterValue ("loop_mode")->load() > 0.5f;
    req.attackMs      = apvts.getRawParameterValue ("attack_ms")->load();
    req.releaseMs     = apvts.getRawParameterValue ("release_ms")->load();
    req.grainSizeMs   = apvts.getRawParameterValue ("grain_size")->load();
    req.grainDensity  = apvts.getRawParameterValue ("grain_density")->load();

    const float rootExact = activeRootMidiExactAtomic.load (std::memory_order_relaxed);
    const float snapCents = req.snapPitch ? (((float) req.rootMidi - rootExact) * 100.0f) : 0.0f;
    const float userFine  = apvts.getRawParameterValue ("fine_cents")->load();
    req.fineCents = std::clamp (snapCents + userFine, -50.0f, 50.0f);
    return req;
}

vocal::ExportResult TNVocalSamplerProcessor::exportAbletonPresetSync (vocal::AbletonTarget target, bool tryAutoLoadInAbleton)
{
    auto req = buildExportRequest (target);
    auto res = vocal::AbletonExporter::exportPreset (req, tryAutoLoadInAbleton);
    {
        const juce::SpinLock::ScopedLockType sl (statusLock);
        exportStatusText = res.message;
    }
    return res;
}

void TNVocalSamplerProcessor::triggerAbletonExportAsync (vocal::AbletonTarget target)
{
    exportPendingTarget.store ((int) target, std::memory_order_release);
    notify();
}

juce::String TNVocalSamplerProcessor::getExportStatusText() const
{
    const juce::SpinLock::ScopedLockType sl (statusLock);
    return exportStatusText;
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
