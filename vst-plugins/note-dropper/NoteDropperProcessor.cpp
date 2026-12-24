#include "NoteDropperProcessor.h"
#include "NoteDropperEditor.h"
#include <cmath>

NoteDropperProcessor::NoteDropperProcessor()
    : AudioProcessor (BusesProperties()
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "NoteDropperState", createParameterLayout())
{
    for (auto& a : historyRing) a.store (0, std::memory_order_relaxed);
}

juce::AudioProcessorValueTreeState::ParameterLayout NoteDropperProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "prob", 1 }, "Probability",
        juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 100.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%")));

    params.push_back (std::make_unique<juce::AudioParameterInt> (
        juce::ParameterID { "seed_coarse", 1 }, "Seed Coarse", 0, 8, 0));

    params.push_back (std::make_unique<juce::AudioParameterInt> (
        juce::ParameterID { "seed_fine", 1 }, "Seed Fine", 0, 127, 1));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "chord_ms", 1 }, "Chord Window",
        juce::NormalisableRange<float> (10.0f, 500.0f, 1.0f), 100.0f,
        juce::AudioParameterFloatAttributes().withLabel ("ms")));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "reset_mode", 1 }, "Reset Mode",
        juce::StringArray { "Chord Gap", "Bar", "Free" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "bypass", 1 }, "Bypass", false));

    return { params.begin(), params.end() };
}

void NoteDropperProcessor::prepareToPlay (double sampleRate, int /*samplesPerBlock*/)
{
    currentSampleRate = (sampleRate > 1000.0) ? sampleRate : 44100.0;
    sampleClock = 0;
    lastNoteOnSample = 0;
    lastBarIndex = -1;
    hasSeenNote = false;
    lastSeedCoarse = -1;
    lastSeedFine = -1;
    scratchMidi.ensureSize (4096);
}

void NoteDropperProcessor::releaseResources() {}

bool NoteDropperProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void NoteDropperProcessor::recordEvent (int noteNumber, bool passed) noexcept
{
    const uint8_t state = passed ? 1 : 2;
    const uint32_t idx = historyWriteIdx.fetch_add (1, std::memory_order_relaxed);
    historyRing[idx % kHistoryLen].store (state, std::memory_order_relaxed);
    if (passed) passedCount.fetch_add (1, std::memory_order_relaxed);
    else        droppedCount.fetch_add (1, std::memory_order_relaxed);
    lastNoteNumber.store (noteNumber, std::memory_order_relaxed);
    lastEventState.store (state, std::memory_order_relaxed);
}

NoteDropperProcessor::HistorySnapshot NoteDropperProcessor::getHistorySnapshot() const noexcept
{
    HistorySnapshot snap;
    const uint32_t w = historyWriteIdx.load (std::memory_order_relaxed);
    for (int i = 0; i < kHistoryLen; ++i)
    {
        const uint32_t pos = (w + (uint32_t) i) % kHistoryLen;
        snap.items[(size_t) i] = historyRing[pos].load (std::memory_order_relaxed);
    }
    snap.totalPassed  = passedCount.load (std::memory_order_relaxed);
    snap.totalDropped = droppedCount.load (std::memory_order_relaxed);
    snap.lastNote     = lastNoteNumber.load (std::memory_order_relaxed);
    snap.lastState    = lastEventState.load (std::memory_order_relaxed);
    return snap;
}

void NoteDropperProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    const float prob        = apvts.getRawParameterValue ("prob")->load (std::memory_order_relaxed);
    const int seedCoarse    = (int) std::lround (apvts.getRawParameterValue ("seed_coarse")->load (std::memory_order_relaxed));
    const int seedFine      = (int) std::lround (apvts.getRawParameterValue ("seed_fine")->load (std::memory_order_relaxed));
    const float chordMs     = apvts.getRawParameterValue ("chord_ms")->load (std::memory_order_relaxed);
    const int resetMode     = (int) std::lround (apvts.getRawParameterValue ("reset_mode")->load (std::memory_order_relaxed));
    const bool bypassed     = apvts.getRawParameterValue ("bypass")->load (std::memory_order_relaxed) > 0.5f;

    const int64_t chordSamples = (int64_t) std::llround ((double) chordMs * 0.001 * currentSampleRate);

    if (seedCoarse != lastSeedCoarse || seedFine != lastSeedFine || manualReseedPending.exchange (false, std::memory_order_acq_rel))
    {
        lastSeedCoarse = seedCoarse;
        lastSeedFine = seedFine;
        prng.reseedCoarseFine128 (seedCoarse, seedFine);
        hasSeenNote = false;
    }

    // Optional DAW bar position for Bar-reset mode
    double blockStartPpq = 0.0;
    double beatsPerBar = 4.0;
    double bpm = 120.0;
    bool havePlayHead = false;
    if (auto* ph = getPlayHead())
    {
        if (auto pos = ph->getPosition())
        {
            if (auto ppq = pos->getPpqPosition())
            {
                blockStartPpq = *ppq;
                havePlayHead = true;
            }
            if (auto tempo = pos->getBpm(); tempo && *tempo > 10.0)
                bpm = *tempo;
            if (auto sig = pos->getTimeSignature(); sig && sig->numerator > 0 && sig->denominator > 0)
                beatsPerBar = (double) sig->numerator * (4.0 / (double) sig->denominator);
        }
    }
    const double beatsPerSample = (bpm / 60.0) / currentSampleRate;

    scratchMidi.clear();

    for (const auto metadata : midiMessages)
    {
        const auto msg = metadata.getMessage();
        const int samplePos = metadata.samplePosition;

        if (msg.isNoteOn())
        {
            const int64_t eventSample = sampleClock + samplePos;

            if (bypassed)
            {
                scratchMidi.addEvent (msg, samplePos);
                recordEvent (msg.getNoteNumber(), true);
                continue;
            }

            if (resetMode == 0) // Chord Gap (exact [TN] Note Dropper behavior)
            {
                if (! hasSeenNote || (eventSample - lastNoteOnSample) > chordSamples)
                    prng.reseedCoarseFine128 (seedCoarse, seedFine);
            }
            else if (resetMode == 1) // Bar boundary
            {
                if (havePlayHead)
                {
                    const double eventPpq = blockStartPpq + (double) samplePos * beatsPerSample;
                    const int64_t barIdx = (int64_t) std::floor (eventPpq / beatsPerBar);
                    if (! hasSeenNote || barIdx != lastBarIndex)
                    {
                        prng.reseedCoarseFine128 (seedCoarse, seedFine);
                        lastBarIndex = barIdx;
                    }
                }
                else if (! hasSeenNote)
                {
                    prng.reseedCoarseFine128 (seedCoarse, seedFine);
                }
            }

            lastNoteOnSample = eventSample;
            hasSeenNote = true;

            const float roll = prng.nextFloat0to100();
            const bool pass = (prob >= 99.999f) || (prob > 0.001f && roll < prob);

            recordEvent (msg.getNoteNumber(), pass);

            if (pass)
                scratchMidi.addEvent (msg, samplePos);
        }
        else
        {
            // Note-offs, CCs, pitch bend, aftertouch always pass so notes never hang
            scratchMidi.addEvent (msg, samplePos);
        }
    }

    midiMessages.swapWith (scratchMidi);
    sampleClock += buffer.getNumSamples();
}

void NoteDropperProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void NoteDropperProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* NoteDropperProcessor::createEditor()
{
    return new NoteDropperEditor (*this);
}

#if ! TN_BUILDING_UNIT_TESTS
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new NoteDropperProcessor();
}
#endif
