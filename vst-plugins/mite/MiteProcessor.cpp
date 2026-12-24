#include "MiteProcessor.h"
#include "MiteEditor.h"
#include <algorithm>
#include <cmath>

const std::array<int, 12> MiteProcessor::kSyncDivisions {
    64, 48, 32, 24, 16, 12, 8, 6, 4, 3, 2, 1
};

const std::array<double, 5> MiteProcessor::kPhraseBars {
    0.25, 0.5, 1.0, 2.0, 4.0
};

MiteProcessor::MiteProcessor()
    : AudioProcessor (BusesProperties()
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "MiteState", createParameterLayout())
{
    for (auto& a : historyRing) a.store (0, std::memory_order_relaxed);
    delayPrng.reseed (0x51A7F3C9B2E4D107ULL);
}

juce::AudioProcessorValueTreeState::ParameterLayout MiteProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "sync_mode", 1 }, "Sync Mode", true));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "step_sync", 1 }, "Step (Sync)",
        juce::StringArray { "1/64", "1/48", "1/32", "1/24", "1/16", "1/12",
                            "1/8", "1/6", "1/4", "1/3", "1/2", "1/1" }, 4));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "step_ms", 1 }, "Step (Ms)",
        juce::NormalisableRange<float> (50.0f, 1000.0f, 1.0f), 500.0f,
        juce::AudioParameterFloatAttributes().withLabel ("ms")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "rnd_drop", 1 }, "Random Drop",
        juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%")));

    params.push_back (std::make_unique<juce::AudioParameterInt> (
        juce::ParameterID { "seed_coarse", 1 }, "Seed Coarse", 0, 8, 0));

    params.push_back (std::make_unique<juce::AudioParameterInt> (
        juce::ParameterID { "seed_fine", 1 }, "Seed Fine", 0, 255, 0));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "reset_mode", 1 }, "Reset Mode",
        juce::StringArray { "Bars", "Notes", "NoteOn" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "phrase", 1 }, "Phrase",
        juce::StringArray { "1/4", "1/2", "1", "2", "4" }, 2));

    params.push_back (std::make_unique<juce::AudioParameterInt> (
        juce::ParameterID { "note_count", 1 }, "Note Count", 1, 64, 8));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "quantize", 1 }, "Quantize", false));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "retrig", 1 }, "Retrigger", false));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "rnd_delay_mode", 1 }, "Rnd Delay Mode",
        juce::StringArray { "%", "Ms" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "rnd_delay_pct", 1 }, "Rnd Delay %",
        juce::NormalisableRange<float> (0.0f, 200.0f, 1.0f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "rnd_delay_ms", 1 }, "Rnd Delay Ms",
        juce::NormalisableRange<float> (0.0f, 200.0f, 1.0f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("ms")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "gate_pct", 1 }, "Gate",
        juce::NormalisableRange<float> (5.0f, 100.0f, 1.0f), 90.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%")));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "bypass", 1 }, "Bypass", false));

    return { params.begin(), params.end() };
}

void MiteProcessor::prepareToPlay (double sampleRate, int /*samplesPerBlock*/)
{
    currentSampleRate = (sampleRate > 1000.0) ? sampleRate : 44100.0;
    sampleClock = 0;
    for (auto& ch : heldVel) ch.fill (0);
    for (auto& ch : sounding) ch.fill (false);
    heldCount = 0;
    looping = false;
    wasBypassed = false;
    firstChordSample = -1;
    nextFireSample = -1;
    nextGateOffSample = -1;
    stepCounter = 0;
    noteOnCounter = 0;
    lastSeedCoarse = -1;
    lastSeedFine = -1;
    heldCountAtomic.store (0, std::memory_order_relaxed);
    scratchMidi.ensureSize (4096);
}

void MiteProcessor::releaseResources() {}

bool MiteProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void MiteProcessor::flushSounding (juce::MidiBuffer& out, int sampleOffset) noexcept
{
    for (int ch = 0; ch < 16; ++ch)
    {
        for (int n = 0; n < 128; ++n)
        {
            if (sounding[(size_t) ch][(size_t) n])
            {
                out.addEvent (juce::MidiMessage::noteOff (ch + 1, n), sampleOffset);
                sounding[(size_t) ch][(size_t) n] = false;
            }
        }
    }
    nextGateOffSample = -1;
}

void MiteProcessor::recordPulse (bool hit) noexcept
{
    const uint8_t st = hit ? 1 : 2;
    const uint32_t idx = historyWriteIdx.fetch_add (1, std::memory_order_relaxed);
    historyRing[idx % kHistoryLen].store (st, std::memory_order_relaxed);
    if (hit) hitsCount.fetch_add (1, std::memory_order_relaxed);
    else     dropsCount.fetch_add (1, std::memory_order_relaxed);
}

MiteProcessor::UiSnapshot MiteProcessor::getUiSnapshot() const noexcept
{
    UiSnapshot s;
    const uint32_t w = historyWriteIdx.load (std::memory_order_relaxed);
    for (int i = 0; i < kHistoryLen; ++i)
        s.pulseRing[(size_t) i] = historyRing[(w + (uint32_t) i) % kHistoryLen].load (std::memory_order_relaxed);
    s.heldNotes     = heldCountAtomic.load (std::memory_order_relaxed);
    s.currentBpm    = bpmAtomic.load (std::memory_order_relaxed);
    s.currentStepMs = stepMsAtomic.load (std::memory_order_relaxed);
    s.totalHits     = hitsCount.load (std::memory_order_relaxed);
    s.totalDrops    = dropsCount.load (std::memory_order_relaxed);
    return s;
}

int64_t MiteProcessor::computeNextFireSample (int64_t fromSample, double stepSamples, double stepBeats,
                                              double bpm, bool syncMode, bool quantize, bool havePlayHead,
                                              double blockStartPpq, int blockOffset,
                                              int rndDelayMode, float rndDelayPct, float rndDelayMs) noexcept
{
    double jitterSamples = 0.0;
    if (rndDelayMode == 0 && rndDelayPct > 0.01f)
        jitterSamples = (double) delayPrng.nextFloat01() * stepSamples * ((double) rndDelayPct * 0.01);
    else if (rndDelayMode == 1 && rndDelayMs > 0.01f)
        jitterSamples = (double) delayPrng.nextFloat01() * ((double) rndDelayMs * 0.001 * currentSampleRate);

    if (quantize && syncMode && havePlayHead && stepBeats > 1e-6)
    {
        const double beatsPerSample = (bpm / 60.0) / currentSampleRate;
        const double curPpq = blockStartPpq + (double) blockOffset * beatsPerSample;
        const double nextGridPpq = (std::floor (curPpq / stepBeats + 1e-6) + 1.0) * stepBeats;
        const double deltaBeats = std::max (stepBeats * 0.05, nextGridPpq - curPpq);
        const double deltaSamples = deltaBeats / beatsPerSample;
        return fromSample + std::max<int64_t> (16, (int64_t) std::llround (deltaSamples + jitterSamples));
    }

    return fromSample + std::max<int64_t> (16, (int64_t) std::llround (stepSamples + jitterSamples));
}

void MiteProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    const int numSamples = buffer.getNumSamples();

    const bool syncMode     = apvts.getRawParameterValue ("sync_mode")->load (std::memory_order_relaxed) > 0.5f;
    const int stepSyncIdx   = std::clamp ((int) std::lround (apvts.getRawParameterValue ("step_sync")->load (std::memory_order_relaxed)), 0, 11);
    const float stepMsParam = apvts.getRawParameterValue ("step_ms")->load (std::memory_order_relaxed);
    const float rndDrop     = apvts.getRawParameterValue ("rnd_drop")->load (std::memory_order_relaxed);
    const int seedCoarse    = (int) std::lround (apvts.getRawParameterValue ("seed_coarse")->load (std::memory_order_relaxed));
    const int seedFine      = (int) std::lround (apvts.getRawParameterValue ("seed_fine")->load (std::memory_order_relaxed));
    const int resetMode     = (int) std::lround (apvts.getRawParameterValue ("reset_mode")->load (std::memory_order_relaxed));
    const int phraseIdx     = std::clamp ((int) std::lround (apvts.getRawParameterValue ("phrase")->load (std::memory_order_relaxed)), 0, 4);
    const int noteCountLim  = std::max (1, (int) std::lround (apvts.getRawParameterValue ("note_count")->load (std::memory_order_relaxed)));
    const bool quantize     = apvts.getRawParameterValue ("quantize")->load (std::memory_order_relaxed) > 0.5f;
    const bool retrig       = apvts.getRawParameterValue ("retrig")->load (std::memory_order_relaxed) > 0.5f;
    const int rndDelayMode  = (int) std::lround (apvts.getRawParameterValue ("rnd_delay_mode")->load (std::memory_order_relaxed));
    const float rndDelayPct = apvts.getRawParameterValue ("rnd_delay_pct")->load (std::memory_order_relaxed);
    const float rndDelayMs  = apvts.getRawParameterValue ("rnd_delay_ms")->load (std::memory_order_relaxed);
    const float gatePct     = apvts.getRawParameterValue ("gate_pct")->load (std::memory_order_relaxed);
    const bool bypassed     = apvts.getRawParameterValue ("bypass")->load (std::memory_order_relaxed) > 0.5f;

    // Reseed if user changed seed knobs or clicked Reseed
    if (seedCoarse != lastSeedCoarse || seedFine != lastSeedFine || manualReseedPending.exchange (false, std::memory_order_acq_rel))
    {
        lastSeedCoarse = seedCoarse;
        lastSeedFine = seedFine;
        dropPrng.reseedCoarseFine256 (seedCoarse, seedFine);
        stepCounter = 0;
        noteOnCounter = 0;
    }

    // Read DAW tempo & playhead
    double bpm = 120.0;
    double blockStartPpq = 0.0;
    bool havePlayHead = false;
    if (auto* ph = getPlayHead())
    {
        if (auto pos = ph->getPosition())
        {
            if (auto t = pos->getBpm(); t && *t > 10.0)
                bpm = *t;
            if (auto ppq = pos->getPpqPosition())
            {
                blockStartPpq = *ppq;
                havePlayHead = true;
            }
        }
    }

    const int div = kSyncDivisions[(size_t) stepSyncIdx];
    const double stepBeats = 4.0 / (double) div;
    const double stepSec = syncMode ? (stepBeats * 60.0 / bpm) : ((double) stepMsParam * 0.001);
    const double stepSamples = std::max (64.0, stepSec * currentSampleRate);
    const int stepsPerPhrase = std::max (1, (int) std::lround ((double) div * kPhraseBars[(size_t) phraseIdx]));
    const int64_t chordGraceSamples = (int64_t) std::llround (0.018 * currentSampleRate); // 18ms human chord grace

    bpmAtomic.store ((float) bpm, std::memory_order_relaxed);
    stepMsAtomic.store ((float) (stepSec * 1000.0), std::memory_order_relaxed);

    scratchMidi.clear();

    if (bypassed)
    {
        if (! wasBypassed)
        {
            flushSounding (scratchMidi, 0);
            for (auto& ch : heldVel) ch.fill (0);
            heldCount = 0;
            looping = false;
            nextFireSample = -1;
            wasBypassed = true;
        }
        // Pass through all incoming MIDI when bypassed
        for (const auto metadata : midiMessages)
            scratchMidi.addEvent (metadata.getMessage(), metadata.samplePosition);

        midiMessages.swapWith (scratchMidi);
        heldCountAtomic.store (0, std::memory_order_relaxed);
        sampleClock += numSamples;
        return;
    }
    wasBypassed = false;

    auto handleScheduledEventsUpTo = [&] (int64_t limitSample) {
        while (true)
        {
            const bool gateDue = (nextGateOffSample >= 0 && nextGateOffSample <= limitSample);
            const bool fireDue = (looping && heldCount > 0 && nextFireSample >= 0 && nextFireSample <= limitSample);
            if (! gateDue && ! fireDue)
                break;

            if (gateDue && (! fireDue || nextGateOffSample <= nextFireSample))
            {
                const int off = std::clamp ((int) (nextGateOffSample - sampleClock), 0, std::max (0, numSamples - 1));
                flushSounding (scratchMidi, off);
                continue;
            }

            // Fire repeat pulse at nextFireSample
            const int64_t fireSample = nextFireSample;
            const int off = std::clamp ((int) (fireSample - sampleClock), 0, std::max (0, numSamples - 1));

            if (resetMode == 0) // Bars phrase reset
            {
                stepCounter++;
                if (stepCounter >= stepsPerPhrase)
                {
                    stepCounter = 0;
                    dropPrng.reseedCoarseFine256 (seedCoarse, seedFine);
                }
            }

            const float roll = dropPrng.nextFloat0to100();
            const bool pass = (rndDrop <= 0.001f) || (rndDrop < 99.999f && roll >= rndDrop);

            // End previous sounding repeat cleanly before triggering new pulse
            flushSounding (scratchMidi, off);
            recordPulse (pass);

            if (pass)
            {
                for (int ch = 0; ch < 16; ++ch)
                {
                    for (int n = 0; n < 128; ++n)
                    {
                        const uint8_t v = heldVel[(size_t) ch][(size_t) n];
                        if (v > 0)
                        {
                            scratchMidi.addEvent (juce::MidiMessage::noteOn (ch + 1, n, v), off);
                            sounding[(size_t) ch][(size_t) n] = true;
                        }
                    }
                }
                if (gatePct < 99.5f)
                    nextGateOffSample = fireSample + std::max<int64_t> (16, (int64_t) std::llround (stepSamples * ((double) gatePct * 0.01)));
                else
                    nextGateOffSample = -1;
            }

            nextFireSample = computeNextFireSample (fireSample, stepSamples, stepBeats, bpm,
                                                    syncMode, quantize, havePlayHead,
                                                    blockStartPpq, off,
                                                    rndDelayMode, rndDelayPct, rndDelayMs);
        }
    };

    const int64_t blockEndSample = sampleClock + numSamples;

    for (const auto metadata : midiMessages)
    {
        const auto msg = metadata.getMessage();
        const int off = std::clamp (metadata.samplePosition, 0, std::max (0, numSamples - 1));
        const int64_t evSample = sampleClock + off;

        // Process any scheduled gate-offs or repeat fires that occur before this MIDI event
        handleScheduledEventsUpTo (evSample);

        if (msg.isNoteOn())
        {
            const int ch = std::clamp (msg.getChannel() - 1, 0, 15);
            const int n  = std::clamp (msg.getNoteNumber(), 0, 127);
            const uint8_t vel = msg.getVelocity();

            const bool wasEmpty = (heldCount == 0);
            if (heldVel[(size_t) ch][(size_t) n] == 0)
                heldCount++;
            heldVel[(size_t) ch][(size_t) n] = vel;

            // Seed reset modes on Note-On
            if (resetMode == 2) // NoteOn
            {
                dropPrng.reseedCoarseFine256 (seedCoarse, seedFine);
            }
            else if (resetMode == 1) // Notes count
            {
                noteOnCounter++;
                if (noteOnCounter >= noteCountLim)
                {
                    noteOnCounter = 0;
                    dropPrng.reseedCoarseFine256 (seedCoarse, seedFine);
                }
            }

            if (wasEmpty)
            {
                looping = true;
                firstChordSample = evSample;
                stepCounter = 0;

                if (quantize && syncMode && havePlayHead)
                {
                    // Wait for next quantized grid boundary to fire chord
                    nextFireSample = computeNextFireSample (evSample, stepSamples, stepBeats, bpm,
                                                            syncMode, true, true,
                                                            blockStartPpq, off,
                                                            rndDelayMode, rndDelayPct, rndDelayMs);
                }
                else
                {
                    // Immediate first note pass-through (exact Mite behavior!)
                    scratchMidi.addEvent (msg, off);
                    sounding[(size_t) ch][(size_t) n] = true;
                    recordPulse (true);
                    if (gatePct < 99.5f)
                        nextGateOffSample = evSample + std::max<int64_t> (16, (int64_t) std::llround (stepSamples * ((double) gatePct * 0.01)));
                    nextFireSample = computeNextFireSample (evSample, stepSamples, stepBeats, bpm,
                                                            syncMode, false, havePlayHead,
                                                            blockStartPpq, off,
                                                            rndDelayMode, rndDelayPct, rndDelayMs);
                }
            }
            else if (retrig && ! (quantize && syncMode))
            {
                // Retrigger immediately with full held chord
                flushSounding (scratchMidi, off);
                for (int c2 = 0; c2 < 16; ++c2)
                    for (int n2 = 0; n2 < 128; ++n2)
                        if (heldVel[(size_t) c2][(size_t) n2] > 0)
                        {
                            scratchMidi.addEvent (juce::MidiMessage::noteOn (c2 + 1, n2, heldVel[(size_t) c2][(size_t) n2]), off);
                            sounding[(size_t) c2][(size_t) n2] = true;
                        }
                recordPulse (true);
                if (gatePct < 99.5f)
                    nextGateOffSample = evSample + std::max<int64_t> (16, (int64_t) std::llround (stepSamples * ((double) gatePct * 0.01)));
                nextFireSample = computeNextFireSample (evSample, stepSamples, stepBeats, bpm,
                                                        syncMode, false, havePlayHead,
                                                        blockStartPpq, off,
                                                        rndDelayMode, rndDelayPct, rndDelayMs);
            }
            else if (! (quantize && syncMode) && (evSample - firstChordSample) <= chordGraceSamples)
            {
                // Second/third note of an initial chord played simultaneously: pass through so initial chord sounds full
                scratchMidi.addEvent (msg, off);
                sounding[(size_t) ch][(size_t) n] = true;
            }
        }
        else if (msg.isNoteOff())
        {
            const int ch = std::clamp (msg.getChannel() - 1, 0, 15);
            const int n  = std::clamp (msg.getNoteNumber(), 0, 127);

            if (heldVel[(size_t) ch][(size_t) n] > 0)
            {
                heldVel[(size_t) ch][(size_t) n] = 0;
                heldCount = std::max (0, heldCount - 1);
            }

            if (sounding[(size_t) ch][(size_t) n])
            {
                scratchMidi.addEvent (juce::MidiMessage::noteOff (ch + 1, n), off);
                sounding[(size_t) ch][(size_t) n] = false;
            }

            if (heldCount == 0)
            {
                looping = false;
                nextFireSample = -1;
                flushSounding (scratchMidi, off);
            }
        }
        else
        {
            // Non-note MIDI (CC, pitch bend, sustain, etc.) passes straight through
            scratchMidi.addEvent (msg, off);
        }
    }

    // Process remaining scheduled events in this block
    handleScheduledEventsUpTo (blockEndSample - 1);

    midiMessages.swapWith (scratchMidi);
    heldCountAtomic.store (heldCount, std::memory_order_relaxed);
    sampleClock += numSamples;
}

void MiteProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void MiteProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* MiteProcessor::createEditor()
{
    return new MiteEditor (*this);
}

#if ! TN_BUILDING_UNIT_TESTS
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new MiteProcessor();
}
#endif
