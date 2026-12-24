#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include <cmath>
#include <iostream>
#include <vector>

static void setParamPlain (juce::AudioProcessorValueTreeState& apvts, const char* id, float plain)
{
    auto* p = apvts.getParameter (id);
    jassert (p != nullptr);
    p->setValueNotifyingHost (p->convertTo0to1 (plain));
}

// Synthesizes a realistic harmonic vocal-like tone (F0 + formant-weighted harmonics + subtle 5Hz vibrato)
static void appendVocalNote (std::vector<float>& dst, double sr, float freqHz, double durSec, float amp = 0.45f)
{
    const int n = (int) std::llround (durSec * sr);
    const int att = (int) (0.025 * sr);
    const int rel = (int) (0.030 * sr);
    double phase = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double t = (double) i / sr;
        const double vib = 1.0 + 0.008 * std::sin (2.0 * juce::MathConstants<double>::pi * 5.2 * t);
        const double f = (double) freqHz * vib;
        phase += 2.0 * juce::MathConstants<double>::pi * f / sr;

        // Formant-like vocal spectrum (strong F0 + H2 + H3 + gentler H4, H5)
        double s = 0.50 * std::sin (phase)
                 + 0.32 * std::sin (2.0 * phase + 0.3)
                 + 0.20 * std::sin (3.0 * phase + 0.7)
                 + 0.10 * std::sin (4.0 * phase)
                 + 0.05 * std::sin (5.0 * phase);

        float env = 1.0f;
        if (i < att) env = (float) i / (float) std::max (1, att);
        else if (i > n - rel) env = (float) (n - i) / (float) std::max (1, rel);

        dst.push_back ((float) s * amp * env);
    }
}

static void appendSilence (std::vector<float>& dst, double sr, double durSec)
{
    const int n = (int) std::llround (durSec * sr);
    dst.insert (dst.end(), (size_t) n, 0.0f);
}

static void feedMonoIntoProcessor (TNVocalSamplerProcessor& proc, const std::vector<float>& mono, int blockSize = 512)
{
    juce::AudioBuffer<float> buf (2, blockSize);
    juce::MidiBuffer midi;
    for (size_t pos = 0; pos < mono.size(); pos += (size_t) blockSize)
    {
        const int n = (int) std::min<size_t> ((size_t) blockSize, mono.size() - pos);
        buf.setSize (2, n, false, false, true);
        for (int i = 0; i < n; ++i)
        {
            buf.setSample (0, i, mono[pos + (size_t) i]);
            buf.setSample (1, i, mono[pos + (size_t) i]);
        }
        midi.clear();
        proc.processBlock (buf, midi);
    }
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    const double sr = 44100.0;

    TNVocalSamplerProcessor proc;
    proc.prepareToPlay (sr, 512);

    // Build test vocal phrase:
    // [0.0..0.5s silence] -> [0.5..1.1s A3=220Hz (MIDI 57)] -> [1.1..1.6s silence] -> [1.6..2.2s E4=329.63Hz (MIDI 64)] -> [2.2..2.5s silence]
    std::vector<float> audio;
    appendSilence   (audio, sr, 0.50);
    appendVocalNote (audio, sr, 220.00f, 0.60); // A3 = MIDI 57
    appendSilence   (audio, sr, 0.50);
    appendVocalNote (audio, sr, 329.63f, 0.60); // E4 = MIDI 64
    appendSilence   (audio, sr, 0.30);

    std::cout << "[TEST 1] Streaming 2.5s vocal take (Silence -> A3 -> Silence -> E4 -> Silence) + Freeze Slot 1...\n";
    feedMonoIntoProcessor (proc, audio);
    proc.freezeNowSync (true);

    auto fb1 = proc.getActiveFrozenBuffer();
    if (! fb1 || ! fb1->valid)
    {
        std::cerr << "FAIL Freeze Slot 1 invalid!\n";
        return 1;
    }
    if (fb1->activeSegments.size() != 2)
    {
        std::cerr << "FAIL expected 2 non-silent vocal phrases, got " << fb1->activeSegments.size() << "\n";
        return 1;
    }
    std::cout << "  PASS Detected 2 vocal phrases cleanly (onsets=" << fb1->onsetFrames.size() << ")\n";

    // Test silence-skipping Start/Seek!
    std::cout << "[TEST 2] Silence-skipping Start/Seek dial...\n";
    setParamPlain (proc.apvts, "skip_silence", 1.0f);
    setParamPlain (proc.apvts, "snap_onsets", 0.0f);
    setParamPlain (proc.apvts, "start", 0.0f);
    proc.reanalyzeActiveSlotSync();
    const double startSec0 = (double) proc.getCurrentStartSample() / sr;
    if (startSec0 < 0.42 || startSec0 > 0.55)
    {
        std::cerr << "FAIL Start=0% with Skip Silence did not skip initial 0.5s silence! startSec0=" << startSec0 << "\n";
        return 1;
    }
    std::cout << "  PASS Start=0% skipped initial 0.5s silence -> landed at " << startSec0 << "s (root="
              << vocal::midiNoteName (proc.getActiveRootMidiInt()) << ")\n";

    // Test ALL 5 selectable pitch algorithms on both Phrase 1 (A3=57) and Phrase 2 (E4=64)!
    std::cout << "[TEST 3] Verifying all 5 vocal pitch algorithms on A3 (57) and E4 (64)...\n";
    static const char* kAlgoNames[5] = { "pYIN", "YIN-FFT", "MPM", "HPS", "SpecACF" };
    for (int a = 0; a < 5; ++a)
    {
        setParamPlain (proc.apvts, "algo", (float) a);
        setParamPlain (proc.apvts, "pitch_rank", 1.0f);

        setParamPlain (proc.apvts, "start", 5.0f); // inside Phrase 1 (A3 = 57)
        proc.reanalyzeActiveSlotSync();
        const int r1 = proc.getActiveRootMidiInt();

        setParamPlain (proc.apvts, "start", 60.0f); // inside Phrase 2 (E4 = 64)
        proc.reanalyzeActiveSlotSync();
        const int r2 = proc.getActiveRootMidiInt();

        std::cout << "  Algo [" << kAlgoNames[a] << "] -> Phrase1=" << vocal::midiNoteName (r1)
                  << " (" << r1 << "), Phrase2=" << vocal::midiNoteName (r2) << " (" << r2 << ")\n";

        if (std::abs (r1 - 57) > 1 || std::abs (r2 - 64) > 1)
        {
            std::cerr << "FAIL Algo " << kAlgoNames[a] << " missed pitch! expected 57 & 64, got " << r1 << " & " << r2 << "\n";
            return 1;
        }
    }

    // Test Pitch Rank 1 -> 2 switches cleanly to second most plausible root note!
    std::cout << "[TEST 4] Plausible Pitch Rank (1..5) selection...\n";
    setParamPlain (proc.apvts, "algo", 0.0f); // pYIN
    setParamPlain (proc.apvts, "start", 5.0f);
    setParamPlain (proc.apvts, "pitch_rank", 1.0f);
    proc.reanalyzeActiveSlotSync();
    const int rank1Note = proc.getActiveRootMidiInt();
    setParamPlain (proc.apvts, "pitch_rank", 2.0f);
    proc.reanalyzeActiveSlotSync();
    const int rank2Note = proc.getActiveRootMidiInt();
    if (rank2Note == rank1Note)
    {
        std::cerr << "FAIL Pitch Rank 2 returned identical note to Rank 1 (" << rank1Note << ")!\n";
        return 1;
    }
    std::cout << "  PASS Pitch Rank #1=" << vocal::midiNoteName (rank1Note)
              << " (" << rank1Note << "), #2=" << vocal::midiNoteName (rank2Note) << " (" << rank2Note << ")\n";

    // Test Double-Freeze multi-buffer behavior: record 1.0s more (C5=523.25Hz) and Freeze into Slot 2!
    std::cout << "[TEST 5] Multi-buffer rolling Freeze (Slot 1 preserved + Slot 2 gets full 3.5s history)...\n";
    std::vector<float> extra;
    appendVocalNote (extra, sr, 523.25f, 0.70); // C5 = MIDI 72
    appendSilence   (extra, sr, 0.30);
    feedMonoIntoProcessor (proc, extra);
    proc.freezeNowSync (true);

    if (! proc.isSlotPopulated (0) || ! proc.isSlotPopulated (1) || proc.getActiveSlotIndex() != 1)
    {
        std::cerr << "FAIL multi-buffer Freeze did not populate Slot 1 & Slot 2!\n";
        return 1;
    }
    auto fb2 = proc.getActiveFrozenBuffer();
    if (! fb2 || fb2->numSamples <= fb1->numSamples + 20000)
    {
        std::cerr << "FAIL Slot 2 should contain full rolling history including Slot 1 + extra audio!\n";
        return 1;
    }
    std::cout << "  PASS Slot 1 (" << fb1->numSamples << " samples) & Slot 2 (" << fb2->numSamples << " samples) both intact!\n";

    // Test polyphonic MIDI playback produces real finite pitched vocal audio!
    std::cout << "[TEST 6] Polyphonic MIDI playback (A3 + E4 chord)...\n";
    setParamPlain (proc.apvts, "pitch_rank", 1.0f);
    setParamPlain (proc.apvts, "start", 5.0f);
    proc.reanalyzeActiveSlotSync();

    double outEnergy = 0.0;
    for (int b = 0; b < 40; ++b)
    {
        juce::AudioBuffer<float> buf (2, 512);
        buf.clear();
        juce::MidiBuffer midi;
        if (b == 0)
        {
            midi.addEvent (juce::MidiMessage::noteOn (1, 57, (juce::uint8) 110), 0);
            midi.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 110), 0);
        }
        if (b == 30)
        {
            midi.addEvent (juce::MidiMessage::noteOff (1, 57), 0);
            midi.addEvent (juce::MidiMessage::noteOff (1, 64), 0);
        }
        proc.processBlock (buf, midi);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 512; ++i)
            {
                const float v = buf.getSample (ch, i);
                if (! std::isfinite (v)) { std::cerr << "FAIL NaN in playback!\n"; return 1; }
                outEnergy += (double) v * (double) v;
            }
    }
    const double outRms = std::sqrt (outEnergy / (40.0 * 512.0 * 2.0));
    if (outRms < 0.02)
    {
        std::cerr << "FAIL polyphonic sampler output was too quiet / silent: rms=" << outRms << "\n";
        return 1;
    }
    std::cout << "  PASS Polyphonic playback produced clean vocal chord audio (rms=" << outRms << ")\n";
    std::cout << "\nALL VOCAL SAMPLER C++ UNIT TESTS PASSED!\n";
    return 0;
}
