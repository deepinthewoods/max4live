#include <juce_audio_processors/juce_audio_processors.h>
#include "NoteDropperProcessor.h"
#include "MiteProcessor.h"
#include "MorphlingProcessor.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

static void setParamNorm (juce::AudioProcessorValueTreeState& apvts, const char* id, float plainVal)
{
    auto* p = apvts.getParameter (id);
    jassert (p != nullptr);
    p->setValueNotifyingHost (p->convertTo0to1 (plainVal));
}

static bool testNoteDropper()
{
    std::cout << "[TEST] NoteDropperProcessor...\n";
    NoteDropperProcessor proc;
    const double sr = 44100.0;
    const int bs = 512;
    proc.prepareToPlay (sr, bs);

    // 1. Probability = 0% -> drops all Note-Ons, passes all Note-Offs
    setParamNorm (proc.apvts, "prob", 0.0f);
    {
        juce::AudioBuffer<float> buf (2, bs);
        juce::MidiBuffer midi;
        for (int i = 0; i < 8; ++i)
        {
            midi.addEvent (juce::MidiMessage::noteOn (1, 60 + i, (juce::uint8) 100), i * 10);
            midi.addEvent (juce::MidiMessage::noteOff (1, 60 + i), i * 10 + 5);
        }
        proc.processBlock (buf, midi);
        int ons = 0, offs = 0;
        for (const auto m : midi)
        {
            if (m.getMessage().isNoteOn()) ons++;
            if (m.getMessage().isNoteOff()) offs++;
        }
        if (ons != 0 || offs != 8)
        {
            std::cerr << "FAIL prob=0%: ons=" << ons << " offs=" << offs << "\n";
            return false;
        }
    }

    // 2. Probability = 100% -> passes all Note-Ons
    setParamNorm (proc.apvts, "prob", 100.0f);
    {
        juce::AudioBuffer<float> buf (2, bs);
        juce::MidiBuffer midi;
        for (int i = 0; i < 8; ++i)
            midi.addEvent (juce::MidiMessage::noteOn (1, 60 + i, (juce::uint8) 100), i * 10);
        proc.processBlock (buf, midi);
        int ons = 0;
        for (const auto m : midi)
            if (m.getMessage().isNoteOn()) ons++;
        if (ons != 8)
        {
            std::cerr << "FAIL prob=100%: ons=" << ons << "\n";
            return false;
        }
    }

    // 3. Probability = 50% + Chord Gap (100 ms): two identical 12-note chords separated by 250 ms produce identical mask!
    setParamNorm (proc.apvts, "prob", 50.0f);
    setParamNorm (proc.apvts, "seed_coarse", 0.0f);
    setParamNorm (proc.apvts, "seed_fine", 7.0f);
    setParamNorm (proc.apvts, "chord_ms", 100.0f);
    setParamNorm (proc.apvts, "reset_mode", 0.0f);

    auto runChord = [&]() -> std::vector<int> {
        juce::AudioBuffer<float> buf (2, bs);
        juce::MidiBuffer midi;
        for (int i = 0; i < 12; ++i)
            midi.addEvent (juce::MidiMessage::noteOn (1, 48 + i, (juce::uint8) 100), i * 5);
        proc.processBlock (buf, midi);
        std::vector<int> passed;
        for (const auto m : midi)
            if (m.getMessage().isNoteOn()) passed.push_back (m.getMessage().getNoteNumber());
        return passed;
    };

    auto maskA = runChord();
    // Advance 250 ms (> 100 ms chord gap)
    {
        juce::AudioBuffer<float> buf (2, bs);
        juce::MidiBuffer empty;
        for (int b = 0; b < 25; ++b)
            proc.processBlock (buf, empty);
    }
    auto maskB = runChord();

    if (maskA.empty() || maskA.size() == 12)
    {
        std::cerr << "FAIL prob=50% unexpected count: " << maskA.size() << "\n";
        return false;
    }
    if (maskA != maskB)
    {
        std::cerr << "FAIL Chord-Gap deterministic seed repeatability!\n";
        return false;
    }

    // Change seed_fine -> mask should differ
    setParamNorm (proc.apvts, "seed_fine", 8.0f);
    auto maskC = runChord();
    if (maskC == maskA)
    {
        std::cerr << "FAIL changing Seed Fine produced identical 12-note mask!\n";
        return false;
    }

    std::cout << "  PASS NoteDropper (0%, 100%, 50% chord-gap determinism: "
              << maskA.size() << "/12 passed identically across chords)\n";
    return true;
}

static bool testMite()
{
    std::cout << "[TEST] MiteProcessor...\n";
    MiteProcessor proc;
    const double sr = 44100.0;
    const int bs = 512;
    proc.prepareToPlay (sr, bs);

    // 120 BPM default, Sync ON, Step 1/16 (125 ms = 5512.5 samples), Rnd Drop = 0%, Gate = 80%
    setParamNorm (proc.apvts, "sync_mode", 1.0f);
    setParamNorm (proc.apvts, "step_sync", 4.0f); // 1/16
    setParamNorm (proc.apvts, "rnd_drop", 0.0f);
    setParamNorm (proc.apvts, "gate_pct", 80.0f);

    std::array<int, 128> onCnt {}, offCnt {};
    const int totalBlocks = 60; // ~0.696 s
    const int releaseBlock = 45; // release at ~0.522 s -> expect 4 or 5 pulses of 3-note chord

    for (int b = 0; b < totalBlocks; ++b)
    {
        juce::AudioBuffer<float> buf (2, bs);
        juce::MidiBuffer midi;
        if (b == 0)
        {
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
            midi.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), 2);
            midi.addEvent (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 100), 4);
        }
        if (b == releaseBlock)
        {
            midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
            midi.addEvent (juce::MidiMessage::noteOff (1, 64), 0);
            midi.addEvent (juce::MidiMessage::noteOff (1, 67), 0);
        }
        proc.processBlock (buf, midi);
        for (const auto m : midi)
        {
            const auto msg = m.getMessage();
            if (msg.isNoteOn()) onCnt[(size_t) msg.getNoteNumber()]++;
            if (msg.isNoteOff()) offCnt[(size_t) msg.getNoteNumber()]++;
        }
    }

    if (onCnt[60] < 4 || onCnt[60] != onCnt[64] || onCnt[64] != onCnt[67])
    {
        std::cerr << "FAIL Mite chord repeats: 60=" << onCnt[60] << " 64=" << onCnt[64] << " 67=" << onCnt[67] << "\n";
        return false;
    }
    for (int n = 0; n < 128; ++n)
    {
        if (onCnt[(size_t) n] != offCnt[(size_t) n])
        {
            std::cerr << "FAIL Mite stuck note " << n << ": ons=" << onCnt[(size_t) n] << " offs=" << offCnt[(size_t) n] << "\n";
            return false;
        }
    }

    // Now test 50% Random Drop -> chord polyphony preserved (all 3 notes hit or all 3 drop on every pulse) + zero stuck notes
    setParamNorm (proc.apvts, "rnd_drop", 50.0f);
    setParamNorm (proc.apvts, "seed_fine", 3.0f);
    onCnt.fill (0);
    offCnt.fill (0);
    for (int b = 0; b < 100; ++b)
    {
        juce::AudioBuffer<float> buf (2, bs);
        juce::MidiBuffer midi;
        if (b == 0)
        {
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
            midi.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), 0);
            midi.addEvent (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 100), 0);
        }
        if (b == 85)
        {
            midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
            midi.addEvent (juce::MidiMessage::noteOff (1, 64), 0);
            midi.addEvent (juce::MidiMessage::noteOff (1, 67), 0);
        }
        proc.processBlock (buf, midi);
        for (const auto m : midi)
        {
            const auto msg = m.getMessage();
            if (msg.isNoteOn()) onCnt[(size_t) msg.getNoteNumber()]++;
            if (msg.isNoteOff()) offCnt[(size_t) msg.getNoteNumber()]++;
        }
    }
    if (onCnt[60] != onCnt[64] || onCnt[64] != onCnt[67] || onCnt[60] == 0)
    {
        std::cerr << "FAIL Mite chord polyphony under 50% drop: " << onCnt[60] << "," << onCnt[64] << "," << onCnt[67] << "\n";
        return false;
    }
    for (int n = 0; n < 128; ++n)
        if (onCnt[(size_t) n] != offCnt[(size_t) n])
        {
            std::cerr << "FAIL Mite stuck note under drop: " << n << "\n";
            return false;
        }

    std::cout << "  PASS Mite (120 BPM 1/16 repeats=" << onCnt[60] << " w/ 50% drop, chord polyphony preserved, 0 stuck notes)\n";
    return true;
}

static bool testMorphling()
{
    std::cout << "[TEST] MorphlingProcessor (real child VST3 hosting + 128-slot morph + Power Gate + JSON)...\n";
    MorphlingProcessor proc;
    proc.prepareToPlay (44100.0, 512);

    juce::String err;
    const juce::File childFile ("C:\\Vst\\TN Note Dropper.vst3");
    if (! proc.loadChildVST3 (childFile, err))
    {
        std::cerr << "FAIL loadChildVST3: " << err << "\n";
        return false;
    }

    const int tracked = proc.getTrackedParamCount();
    if (tracked <= 0 || tracked > 20)
    {
        std::cerr << "FAIL expected ~6 real params (excluding 2080 MIDI CCs), got " << tracked << "\n";
        return false;
    }

    auto* child = proc.getHostedPlugin();
    juce::AudioProcessorParameter* probParam = nullptr;
    for (auto* p : child->getParameters())
        if (p->getName (64) == "Probability") { probParam = p; break; }
    if (probParam == nullptr)
    {
        std::cerr << "FAIL could not find child 'Probability' param!\n";
        return false;
    }

    // Capture Slot 0 (prob=0.0, Child OFF -> tests Power Gate too!), Slot 20 (prob=0.2, Child ON), Slot 120 (prob=1.0, Child ON)
    setParamNorm (proc.apvts, "child_active", 0.0f);
    probParam->setValue (0.0f);
    proc.captureSlot (0);

    setParamNorm (proc.apvts, "child_active", 1.0f);
    probParam->setValue (0.2f);
    proc.captureSlot (20);

    probParam->setValue (1.0f);
    proc.captureSlot (120);

    // Disable Power Gate first to test pure linear interpolation between Slot 20 (0.2) and Slot 120 (1.0)
    setParamNorm (proc.apvts, "power_gate", 0.0f);
    proc.recallSlot (70); // exact midpoint between 20 and 120 -> expect 0.60!
    const float midVal = probParam->getValue();
    if (std::abs (midVal - 0.60f) > 0.02f)
    {
        std::cerr << "FAIL linear morph at slot 70: expected ~0.60, got " << midVal << "\n";
        return false;
    }

    // Enable Power Gate: Slot 0 is OFF, Slot 20 is first ON -> threshold T = lastOff + 1 = 1!
    setParamNorm (proc.apvts, "power_gate", 1.0f);
    setParamNorm (proc.apvts, "morph", 0.5f);
    proc.recallSlot (0); // pos=0 < T=1 -> bypassed!
    if (! proc.isPowerGateBypassed())
    {
        std::cerr << "FAIL Power Gate did not bypass at Morph=0!\n";
        return false;
    }
    proc.recallSlot (64); // pos=64 >= T=1 -> active!
    if (proc.isPowerGateBypassed())
    {
        std::cerr << "FAIL Power Gate stayed bypassed at Morph=64!\n";
        return false;
    }

    // Export & Import JSON round-trip
    auto tmpJson = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("tn_morphling_test.json");
    if (! proc.exportSnapshotsJson (tmpJson, err))
    {
        std::cerr << "FAIL exportSnapshotsJson: " << err << "\n";
        return false;
    }
    proc.clearAllSlots();
    if (proc.getOccupiedSlotCount() != 0)
    {
        std::cerr << "FAIL clearAllSlots!\n";
        return false;
    }
    if (! proc.importSnapshotsJson (tmpJson, err) || proc.getOccupiedSlotCount() != 3)
    {
        std::cerr << "FAIL importSnapshotsJson: " << err << " count=" << proc.getOccupiedSlotCount() << "\n";
        return false;
    }
    tmpJson.deleteFile();

    // Full state save/restore round-trip
    juce::MemoryBlock state;
    proc.getStateInformation (state);
    MorphlingProcessor proc2;
    proc2.prepareToPlay (44100.0, 512);
    proc2.setStateInformation (state.getData(), (int) state.getSize());
    if (! proc2.hasHostedPlugin() || proc2.getOccupiedSlotCount() != 3)
    {
        std::cerr << "FAIL Morphling state save/restore!\n";
        return false;
    }

    std::cout << "  PASS Morphling (tracked=" << tracked << " params, midMorph=" << midVal
              << ", PowerGate OK, JSON round-trip OK, VST3 state restore OK)\n";
    return true;
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    bool ok = true;
    ok &= testNoteDropper();
    ok &= testMite();
    ok &= testMorphling();
    if (ok)
        std::cout << "\nALL C++ UNIT TESTS PASSED!\n";
    else
        std::cerr << "\nSOME TESTS FAILED!\n";
    return ok ? 0 : 1;
}
