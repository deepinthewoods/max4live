#include "AutoStrumProcessor.h"
#include "AutoStrumEditor.h"
#include <algorithm>
#include <cmath>

AutoStrumProcessor::AutoStrumProcessor()
    : AudioProcessor (BusesProperties()
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "AutoStrumState", createParameterLayout())
{
    prng.reseed (0xA07057A012345678ULL);
    collectBuf.reserve (128);
    eventQueue.reserve (1024);
}

juce::AudioProcessorValueTreeState::ParameterLayout AutoStrumProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "strum_time", 1 }, "Strum Time",
        juce::NormalisableRange<float> (0.0f, 400.0f, 0.5f), 80.0f,
        juce::AudioParameterFloatAttributes().withLabel ("ms")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "tension", 1 }, "Tension",
        juce::NormalisableRange<float> (-100.0f, 100.0f, 1.0f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "crescendo", 1 }, "Crescendo",
        juce::NormalisableRange<float> (-100.0f, 100.0f, 1.0f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "looseness", 1 }, "Looseness",
        juce::NormalisableRange<float> (0.0f, 40.0f, 0.2f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("ms")));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "direction", 1 }, "Direction",
        juce::StringArray { "Up", "Down", "Alternate", "Random" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "chord_ms", 1 }, "Chord Collect",
        juce::NormalisableRange<float> (1.0f, 30.0f, 0.5f), 3.0f,
        juce::AudioParameterFloatAttributes().withLabel ("ms")));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "bypass", 1 }, "Bypass", false));

    return { params.begin(), params.end() };
}

void AutoStrumProcessor::prepareToPlay (double sampleRate, int /*samplesPerBlock*/)
{
    currentSampleRate = (sampleRate > 1000.0) ? sampleRate : 44100.0;
    sampleClock = 0;
    collecting = false;
    collectDeadlineSample = -1;
    collectBuf.clear();
    eventQueue.clear();
    for (auto& ch : inGroup) ch.fill (false);
    for (auto& ch : lastScheduledSerial) ch.fill (0);
    for (auto& ch : lastScheduledDelaySamples) ch.fill (0);
    for (auto& ch : soundingSerial) ch.fill (0);
    serialCounter = 1;
    altFlip = false;
    wasBypassed = false;
    scratchMidi.ensureSize (4096);
}

void AutoStrumProcessor::releaseResources() {}

bool AutoStrumProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

AutoStrumProcessor::UiSnapshot AutoStrumProcessor::getUiSnapshot() const noexcept
{
    UiSnapshot s;
    s.lastChordSize = lastChordSizeAtomic.load (std::memory_order_relaxed);
    s.lastDirUsed   = lastDirUsedAtomic.load (std::memory_order_relaxed);
    s.strumCount    = strumCountAtomic.load (std::memory_order_relaxed);
    return s;
}

void AutoStrumProcessor::flushAllSounding (juce::MidiBuffer& out, int sampleOffset) noexcept
{
    for (int ch = 0; ch < 16; ++ch)
    {
        for (int n = 0; n < 128; ++n)
        {
            if (soundingSerial[(size_t) ch][(size_t) n] != 0)
            {
                out.addEvent (juce::MidiMessage::noteOff (ch + 1, n), sampleOffset);
                soundingSerial[(size_t) ch][(size_t) n] = 0;
            }
        }
    }
    eventQueue.clear();
    collectBuf.clear();
    collecting = false;
    collectDeadlineSample = -1;
    for (auto& ch : inGroup) ch.fill (false);
}

void AutoStrumProcessor::flushCollectedChord (int64_t flushSample, float strumTimeMs, float tension,
                                              float crescendo, float loosenessMs, int dirMode) noexcept
{
    collecting = false;
    collectDeadlineSample = -1;
    if (collectBuf.empty())
        return;

    // Sort ascending by pitch first (matches zl sort 1)
    std::sort (collectBuf.begin(), collectBuf.end(), [] (const PendingNote& a, const PendingNote& b) {
        return a.note < b.note;
    });

    int effDir = 0; // 0=Up, 1=Down, 2=Random
    if (dirMode == 0)
        effDir = 0;
    else if (dirMode == 1)
        effDir = 1;
    else if (dirMode == 2) // Alternate
    {
        effDir = altFlip ? 1 : 0;
        altFlip = ! altFlip;
    }
    else
        effDir = 2;

    if (effDir == 1)
    {
        std::reverse (collectBuf.begin(), collectBuf.end());
    }
    else if (effDir == 2 && collectBuf.size() > 1)
    {
        // Deterministic Fisher-Yates scramble (matches zl scramble)
        for (size_t i = collectBuf.size() - 1; i > 0; --i)
        {
            const size_t j = (size_t) (prng.nextU64() % (i + 1));
            std::swap (collectBuf[i], collectBuf[j]);
        }
    }

    const int N = (int) collectBuf.size();
    const double nMinus1 = (double) (N - 1);
    const double denom = std::max (1.0, nMinus1);
    // Exact [TN] Auto Strum tension exponent: exp(tension * -0.0138629)
    const double tensionExp = std::exp ((double) tension * -0.0138629);

    for (int i = 0; i < N; ++i)
    {
        const auto& pn = collectBuf[(size_t) i];
        const int chIdx = std::clamp (pn.channel - 1, 0, 15);
        const int noteIdx = std::clamp (pn.note, 0, 127);

        // Exact [TN] Auto Strum delay formula:
        // ($f1>0)*$f2*exp($f3*log(($f1+0.000001)/$f4)) + $f5*$f6
        const double jitterMs = (double) prng.nextFloat01() * (double) loosenessMs;
        double delayMs = jitterMs;
        if (i > 0 && strumTimeMs > 0.001f)
        {
            const double normIdx = ((double) i + 1e-6) / denom;
            delayMs += (double) strumTimeMs * std::exp (tensionExp * std::log (normIdx));
        }

        // Exact [TN] Auto Strum crescendo velocity formula:
        // vel * (1 - 0.009*(N-1>0)*((cres>0)*cres*(1 - i/denom) - (cres<0)*cres*(i/denom))) + 0.5
        double velScale = 1.0;
        if (N > 1)
        {
            if (crescendo > 0.0f)
                velScale = 1.0 - 0.009 * (double) crescendo * (1.0 - (double) i / denom);
            else if (crescendo < 0.0f)
                velScale = 1.0 + 0.009 * (double) crescendo * ((double) i / denom);
        }
        const uint8_t velOut = (uint8_t) std::clamp ((int) std::floor ((double) pn.velocity * velScale + 0.5), 1, 127);

        const int64_t delaySamples = std::max<int64_t> (0, (int64_t) std::llround (delayMs * 0.001 * currentSampleRate));
        const uint32_t ser = ++serialCounter;
        if (serialCounter == 0) serialCounter = 1;

        inGroup[(size_t) chIdx][(size_t) noteIdx] = false;
        lastScheduledSerial[(size_t) chIdx][(size_t) noteIdx] = ser;
        lastScheduledDelaySamples[(size_t) chIdx][(size_t) noteIdx] = delaySamples;

        if (eventQueue.size() < 2048)
        {
            eventQueue.push_back (ScheduledEvent {
                flushSample + delaySamples,
                pn.channel,
                pn.note,
                velOut,
                ser
            });
        }
    }

    lastChordSizeAtomic.store (N, std::memory_order_relaxed);
    lastDirUsedAtomic.store (effDir, std::memory_order_relaxed);
    strumCountAtomic.fetch_add (1, std::memory_order_relaxed);
    collectBuf.clear();
}

void AutoStrumProcessor::dispatchDueEventsUpTo (int64_t limitSample, int numSamples, juce::MidiBuffer& out) noexcept
{
    // Sort due events chronologically if any are ready
    size_t writeIdx = 0;
    for (size_t i = 0; i < eventQueue.size(); ++i)
    {
        const auto& ev = eventQueue[i];
        if (ev.fireSample <= limitSample)
        {
            const int off = std::clamp ((int) (ev.fireSample - sampleClock), 0, std::max (0, numSamples - 1));
            const int chIdx = std::clamp (ev.channel - 1, 0, 15);
            const int noteIdx = std::clamp (ev.note, 0, 127);

            if (ev.velocity > 0)
            {
                // Note-On: if this pitch is already sounding from an earlier serial, end it cleanly first
                if (soundingSerial[(size_t) chIdx][(size_t) noteIdx] != 0)
                    out.addEvent (juce::MidiMessage::noteOff (ev.channel, ev.note), off);
                out.addEvent (juce::MidiMessage::noteOn (ev.channel, ev.note, ev.velocity), off);
                soundingSerial[(size_t) chIdx][(size_t) noteIdx] = ev.serial;
            }
            else
            {
                // Note-Off: only emit if serial matches currently sounding note (prevents cutting off re-struck note!)
                if (soundingSerial[(size_t) chIdx][(size_t) noteIdx] == ev.serial)
                {
                    out.addEvent (juce::MidiMessage::noteOff (ev.channel, ev.note), off);
                    soundingSerial[(size_t) chIdx][(size_t) noteIdx] = 0;
                }
            }
        }
        else
        {
            eventQueue[writeIdx++] = ev;
        }
    }
    eventQueue.resize (writeIdx);
}

void AutoStrumProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    const int numSamples = buffer.getNumSamples();

    const float strumTimeMs = apvts.getRawParameterValue ("strum_time")->load (std::memory_order_relaxed);
    const float tension     = apvts.getRawParameterValue ("tension")->load (std::memory_order_relaxed);
    const float crescendo   = apvts.getRawParameterValue ("crescendo")->load (std::memory_order_relaxed);
    const float loosenessMs = apvts.getRawParameterValue ("looseness")->load (std::memory_order_relaxed);
    const int dirMode       = (int) std::lround (apvts.getRawParameterValue ("direction")->load (std::memory_order_relaxed));
    const float chordMs     = apvts.getRawParameterValue ("chord_ms")->load (std::memory_order_relaxed);
    const bool bypassed     = apvts.getRawParameterValue ("bypass")->load (std::memory_order_relaxed) > 0.5f;

    const int64_t collectSamples = std::max<int64_t> (1, (int64_t) std::llround ((double) chordMs * 0.001 * currentSampleRate));
    const int64_t offSafetySamples = std::max<int64_t> (1, (int64_t) std::llround (0.003 * currentSampleRate)); // +3ms from M4L

    scratchMidi.clear();

    if (bypassed)
    {
        if (! wasBypassed)
        {
            flushAllSounding (scratchMidi, 0);
            wasBypassed = true;
        }
        for (const auto m : midiMessages)
            scratchMidi.addEvent (m.getMessage(), m.samplePosition);
        midiMessages.swapWith (scratchMidi);
        sampleClock += numSamples;
        return;
    }
    wasBypassed = false;

    for (const auto metadata : midiMessages)
    {
        const auto msg = metadata.getMessage();
        const int off = std::clamp (metadata.samplePosition, 0, std::max (0, numSamples - 1));
        const int64_t evSample = sampleClock + off;

        // If chord collection deadline occurred before this event, flush the chord first!
        if (collecting && collectDeadlineSample <= evSample)
            flushCollectedChord (collectDeadlineSample, strumTimeMs, tension, crescendo, loosenessMs, dirMode);

        // Dispatch any queued Note-Ons/Offs due at or before this event
        dispatchDueEventsUpTo (evSample, numSamples, scratchMidi);

        if (msg.isNoteOn())
        {
            const int ch = msg.getChannel();
            const int chIdx = std::clamp (ch - 1, 0, 15);
            const int n = std::clamp (msg.getNoteNumber(), 0, 127);

            if (! collecting)
            {
                collecting = true;
                collectDeadlineSample = evSample + collectSamples;
            }
            inGroup[(size_t) chIdx][(size_t) n] = true;
            if (collectBuf.size() < 128)
                collectBuf.push_back (PendingNote { ch, n, msg.getVelocity() });
        }
        else if (msg.isNoteOff())
        {
            const int ch = msg.getChannel();
            const int chIdx = std::clamp (ch - 1, 0, 15);
            const int n = std::clamp (msg.getNoteNumber(), 0, 127);

            // If Note-Off arrives while the chord is still in the 3ms collection window,
            // flush the chord immediately so we know the note's exact serial & strum delay!
            if (inGroup[(size_t) chIdx][(size_t) n] && collecting)
                flushCollectedChord (evSample, strumTimeMs, tension, crescendo, loosenessMs, dirMode);

            const uint32_t ser = lastScheduledSerial[(size_t) chIdx][(size_t) n];
            const int64_t dly  = lastScheduledDelaySamples[(size_t) chIdx][(size_t) n];

            if (ser != 0 && eventQueue.size() < 2048)
            {
                eventQueue.push_back (ScheduledEvent {
                    evSample + dly + offSafetySamples,
                    ch,
                    n,
                    0,
                    ser
                });
            }
            else if (soundingSerial[(size_t) chIdx][(size_t) n] != 0)
            {
                scratchMidi.addEvent (msg, off);
                soundingSerial[(size_t) chIdx][(size_t) n] = 0;
            }
        }
        else
        {
            scratchMidi.addEvent (msg, off);
        }
    }

    const int64_t blockEnd = sampleClock + numSamples - 1;
    if (collecting && collectDeadlineSample <= blockEnd)
        flushCollectedChord (collectDeadlineSample, strumTimeMs, tension, crescendo, loosenessMs, dirMode);

    dispatchDueEventsUpTo (blockEnd, numSamples, scratchMidi);

    midiMessages.swapWith (scratchMidi);
    sampleClock += numSamples;
}

void AutoStrumProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void AutoStrumProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* AutoStrumProcessor::createEditor()
{
    return new AutoStrumEditor (*this);
}

#if ! TN_BUILDING_UNIT_TESTS
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AutoStrumProcessor();
}
#endif
