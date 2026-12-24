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
        phase += 2.0 * juce::MathConstants<double>::pi * (double) freqHz * vib / sr;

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
    dst.insert (dst.end(), (size_t) std::llround (durSec * sr), 0.0f);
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

static double renderMidiChord (TNVocalSamplerProcessor& proc, std::initializer_list<int> notes, int numBlocks = 40)
{
    double sumSq = 0.0;
    for (int b = 0; b < numBlocks; ++b)
    {
        juce::AudioBuffer<float> buf (2, 512);
        buf.clear();
        juce::MidiBuffer midi;
        if (b == 0)
            for (int n : notes)
                midi.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 110), 0);
        if (b == numBlocks - 8)
            for (int n : notes)
                midi.addEvent (juce::MidiMessage::noteOff (1, n), 0);
        proc.processBlock (buf, midi);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 512; ++i)
            {
                const float v = buf.getSample (ch, i);
                if (! std::isfinite (v)) return -1.0;
                sumSq += (double) v * (double) v;
            }
    }
    return std::sqrt (sumSq / ((double) numBlocks * 512.0 * 2.0));
}

int main (int argc, char** argv)
{
    const bool runLiveTest = (argc > 1 && std::string (argv[1]) == "--live");
    juce::ScopedJuceInitialiser_GUI juceInit;
    const double sr = 44100.0;

    TNVocalSamplerProcessor proc;
    proc.prepareToPlay (sr, 512);

    // Vocal phrase with deliberate 30-cent flat note in Phrase 2 to test Snap Pitch correction too!
    // [0.5s silence] -> [0.6s A3=220Hz (57)] -> [0.5s silence] -> [0.6s E4 -30ct (323.97Hz)] -> [0.3s silence]
    std::vector<float> audio;
    appendSilence   (audio, sr, 0.50);
    appendVocalNote (audio, sr, 220.00f, 0.60); // A3 (MIDI 57.00)
    appendSilence   (audio, sr, 0.50);
    appendVocalNote (audio, sr, 323.97f, 0.60); // E4 - 30 cents (MIDI 63.70 -> nearest E4=64, snap=+0.30st!)
    appendSilence   (audio, sr, 0.30);

    std::cout << "[TEST 1] Streaming vocal take + Freeze Slot 1...\n";
    feedMonoIntoProcessor (proc, audio);
    proc.freezeNowSync (true);

    auto fb1 = proc.getActiveFrozenBuffer();
    if (! fb1 || ! fb1->valid || fb1->activeSegments.size() != 2)
    {
        std::cerr << "FAIL expected 2 gap-separated vocal segments!\n";
        return 1;
    }
    std::cout << "  PASS 2 gap-separated phrases detected: Slice 0 -> "
              << vocal::midiNoteName (fb1->activeSegments[0].assignedMidiKey)
              << " (snap=" << fb1->activeSegments[0].snapSemi << " st), Slice 1 -> "
              << vocal::midiNoteName (fb1->activeSegments[1].assignedMidiKey)
              << " (snap=" << fb1->activeSegments[1].snapSemi << " st)\n";

    // Verify Snap Pitch detected the ~+0.30 semitone flat error on Slice 1!
    if (fb1->activeSegments[1].snapSemi < 0.15f || fb1->activeSegments[1].snapSemi > 0.45f)
    {
        std::cerr << "FAIL Snap Pitch did not detect -30ct flat offset on Slice 1! snapSemi="
                  << fb1->activeSegments[1].snapSemi << "\n";
        return 1;
    }

    // Test all 5 pitch detection algorithms
    std::cout << "[TEST 2] All 5 pitch detection algorithms...\n";
    static const char* kAlgoNames[5] = { "pYIN", "YIN-FFT", "MPM", "HPS", "SpecACF" };
    for (int a = 0; a < 5; ++a)
    {
        setParamPlain (proc.apvts, "algo", (float) a);
        setParamPlain (proc.apvts, "pitch_rank", 1.0f);
        setParamPlain (proc.apvts, "start", 5.0f);
        proc.reanalyzeActiveSlotSync();
        const int r1 = proc.getActiveRootMidiInt();
        setParamPlain (proc.apvts, "start", 60.0f);
        proc.reanalyzeActiveSlotSync();
        const int r2 = proc.getActiveRootMidiInt();
        std::cout << "  Algo [" << kAlgoNames[a] << "] -> Phrase1=" << vocal::midiNoteName (r1)
                  << " (" << r1 << "), Phrase2=" << vocal::midiNoteName (r2) << " (" << r2 << ")\n";
        if (std::abs (r1 - 57) > 1 || std::abs (r2 - 64) > 1)
        {
            std::cerr << "FAIL Algo " << kAlgoNames[a] << "!\n";
            return 1;
        }
    }

    // Test ALL 4 Pitch-Shifting Engines in Chromatic mode!
    std::cout << "[TEST 3] All 4 pitch-shifting engines (Varispeed, Vocal PSOLA, Stretch Pro, Granular)...\n";
    setParamPlain (proc.apvts, "algo", 0.0f);
    setParamPlain (proc.apvts, "play_mode", 0.0f); // Chromatic
    setParamPlain (proc.apvts, "start", 5.0f);
    setParamPlain (proc.apvts, "snap_pitch", 1.0f);
    proc.reanalyzeActiveSlotSync();

    static const char* kShiftNames[4] = { "Varispeed", "Vocal PSOLA", "Stretch (Pro)", "Granular" };
    for (int pm = 0; pm < 4; ++pm)
    {
        setParamPlain (proc.apvts, "pitch_mode", (float) pm);
        setParamPlain (proc.apvts, "speed", 1.0f);
        setParamPlain (proc.apvts, "formant", 2.0f);
        setParamPlain (proc.apvts, "grain_size", 70.0f);
        setParamPlain (proc.apvts, "grain_density", 4.0f);
        setParamPlain (proc.apvts, "grain_spray", 25.0f);
        setParamPlain (proc.apvts, "grain_detune", 15.0f);

        const double rms = renderMidiChord (proc, { 57, 61, 64 }, 45);
        std::cout << "  Shift [" << kShiftNames[pm] << "] polyphonic chord RMS = " << rms << "\n";
        if (rms < 0.02)
        {
            std::cerr << "FAIL Shift mode " << kShiftNames[pm] << " produced invalid/silent audio (" << rms << ")!\n";
            return 1;
        }
    }

    // Test Slice (Gaps) mode across all 4 engines: C3 (48) plays Slice 0, C#3 (49) plays Slice 1!
    std::cout << "[TEST 4] Slice (Gaps) keyboard mapping (C3 -> Slice 0, C#3 -> Slice 1) + Snap Pitch toggle...\n";
    setParamPlain (proc.apvts, "play_mode", 1.0f); // Slice (Gaps)
    setParamPlain (proc.apvts, "pitch_mode", 2.0f); // Stretch (Pro)
    setParamPlain (proc.apvts, "snap_pitch", 1.0f);

    const double rmsSlice0 = renderMidiChord (proc, { 48 }, 35); // C3 = Slice 0
    if (rmsSlice0 < 0.02 || proc.getLastTriggeredSlice() != 0)
    {
        std::cerr << "FAIL Slice 0 (C3): rms=" << rmsSlice0 << " lastSlice=" << proc.getLastTriggeredSlice() << "\n";
        return 1;
    }
    const double rmsSlice1 = renderMidiChord (proc, { 49 }, 35); // C#3 = Slice 1
    if (rmsSlice1 < 0.02 || proc.getLastTriggeredSlice() != 1)
    {
        std::cerr << "FAIL Slice 1 (C#3): rms=" << rmsSlice1 << " lastSlice=" << proc.getLastTriggeredSlice() << "\n";
        return 1;
    }
    std::cout << "  PASS Slice (Gaps): C3->Slice 0 (rms=" << rmsSlice0 << "), C#3->Slice 1 (rms=" << rmsSlice1 << ")\n";

    // Test Granular Freeze-Time (Speed = 0.0x) produces sustained lush vocal pad!
    std::cout << "[TEST 5] Granular texture freeze-time (Speed=0.0x)...\n";
    setParamPlain (proc.apvts, "play_mode", 0.0f);
    setParamPlain (proc.apvts, "pitch_mode", 3.0f);
    setParamPlain (proc.apvts, "speed", 0.0f);
    setParamPlain (proc.apvts, "start", 12.0f);
    proc.reanalyzeActiveSlotSync();
    const double rmsFreeze = renderMidiChord (proc, { 60, 64, 67 }, 50);
    if (rmsFreeze < 0.02)
    {
        std::cerr << "FAIL Granular freeze-time pad silent: rms=" << rmsFreeze << "\n";
        return 1;
    }
    std::cout << "  PASS Granular freeze-time vocal pad RMS = " << rmsFreeze << "\n";

    // Test Ableton Live .adv + RIFF smpl WAV Exporter (Simpler Chromatic, Sampler Multi-Zone Slices, Granulator III!)
    std::cout << "[TEST 6] Ableton Live Exporter (Simpler, Sampler Slices & Granulator III .adv + RIFF smpl WAV)...\n";
    setParamPlain (proc.apvts, "play_mode", 0.0f); // Chromatic A3 (57)
    setParamPlain (proc.apvts, "start", 5.0f);
    proc.reanalyzeActiveSlotSync();

    auto rSimpler = proc.exportAbletonPresetSync (vocal::AbletonTarget::Simpler, runLiveTest);
    if (! rSimpler.ok || ! rSimpler.wavFile.existsAsFile() || ! rSimpler.advFile.existsAsFile())
    {
        std::cerr << "FAIL Simpler export: " << rSimpler.message << "\n";
        return 1;
    }

    auto rGran = proc.exportAbletonPresetSync (vocal::AbletonTarget::Granulator, runLiveTest);
    if (! rGran.ok || ! rGran.advFile.existsAsFile())
    {
        std::cerr << "FAIL Granulator export: " << rGran.message << "\n";
        return 1;
    }

    setParamPlain (proc.apvts, "play_mode", 1.0f); // Slice (Gaps) -> Multi-Zone Sampler!
    auto rSampler = proc.exportAbletonPresetSync (vocal::AbletonTarget::Sampler, runLiveTest);
    if (! rSampler.ok || ! rSampler.advFile.existsAsFile())
    {
        std::cerr << "FAIL Sampler Slice export: " << rSampler.message << "\n";
        return 1;
    }
    std::cout << "  PASS Exported Simpler (" << rSimpler.message
              << "), Sampler Slices (" << rSampler.message
              << "), Granulator III (" << rGran.message << ")\n";

    if (! runLiveTest)
    {
        for (auto* r : { &rSimpler, &rSampler, &rGran })
        {
            r->wavFile.deleteFile();
            r->advFile.deleteFile();
        }
    }

    // [BENCH] Measure real-time audio-thread CPU % per 512-sample block (budget = 11,610 us at 44.1 kHz)
    std::cout << "\n[BENCH] Real-time Audio-Thread CPU Benchmark (512 samples @ 44.1 kHz, budget = 11,610 us):\n";
    auto benchBlocks = [&] (const char* label, int numBlocks, std::initializer_list<int> notes) {
        juce::AudioBuffer<float> buf (2, 512);
        juce::MidiBuffer midi;
        // Warmup trigger
        if (notes.size() > 0)
        {
            buf.clear();
            midi.clear();
            for (int n : notes) midi.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100), 0);
            proc.processBlock (buf, midi);
        }
        const auto t0 = juce::Time::getHighResolutionTicks();
        for (int b = 0; b < numBlocks; ++b)
        {
            buf.clear();
            midi.clear();
            proc.processBlock (buf, midi);
        }
        const double elapsedUs = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0) * 1e6;
        const double usPerBlock = elapsedUs / (double) numBlocks;
        const double pctRt = (usPerBlock / (512.0 / 44100.0 * 1e6)) * 100.0;
        std::cout << "  " << label << ": " << usPerBlock << " us/block (" << pctRt << "% of 1 core)\n";
        // Release notes cleanly
        if (notes.size() > 0)
        {
            midi.clear();
            for (int n : notes) midi.addEvent (juce::MidiMessage::noteOff (1, n), 0);
            for (int b = 0; b < 30; ++b) { buf.clear(); proc.processBlock (buf, midi); midi.clear(); }
        }
    };

    setParamPlain (proc.apvts, "play_mode", 0.0f);
    setParamPlain (proc.apvts, "loop_mode", 1.0f);
    setParamPlain (proc.apvts, "start", 5.0f);
    proc.reanalyzeActiveSlotSync();

    benchBlocks ("Idle Recording (30s Ring Write)", 200, {});
    for (int pm = 0; pm < 4; ++pm)
    {
        setParamPlain (proc.apvts, "pitch_mode", (float) pm);
        const std::string lbl = std::string ("4-Voice Chord [") + kShiftNames[pm] + "]";
        benchBlocks (lbl.c_str(), 120, { 57, 60, 64, 69 });
    }

    // Background thread pitch analysis CPU benchmark (how fast pYIN analyzes 1.0 second of audio)
    {
        vocal::VocalPitchEngine bgEng;
        vocal::AnalysisFrame fr;
        std::array<float, vocal::kAnalysisWindow> win {};
        for (int i = 0; i < vocal::kAnalysisWindow; ++i)
            win[(size_t) i] = 0.4f * std::sin (2.0f * juce::MathConstants<float>::pi * 220.0f * (float) i / 44100.0f);
        const int hopsPerSec = 44100 / vocal::kAnalysisHop; // 86 hops/sec
        const auto t0 = juce::Time::getHighResolutionTicks();
        for (int h = 0; h < hopsPerSec; ++h)
            bgEng.analyzeFrame (win.data(), 44100.0, vocal::PitchAlgo::PYIN, -40.0f, fr);
        const double bgMs = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0) * 1000.0;
        std::cout << "  Background Thread pYIN (1.0s of live audio = " << hopsPerSec << " hops): "
                  << bgMs << " ms (" << (bgMs / 10.0) << "% of 1 background core)\n";
    }

    std::cout << "\nALL VOCAL SAMPLER V2 C++ UNIT TESTS PASSED!\n";
    return 0;
}
