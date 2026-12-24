#include "DrumCatalog.h"
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cassert>
#include <cmath>
#include <iostream>

static void writeTestWav(const juce::File& file, double sr, int numSamples, float freqHz, float sign = 1.0f, int leadSilentSamples = 0) {
    juce::AudioBuffer<float> buf(1, numSamples + leadSilentSamples);
    buf.clear();
    auto* w = buf.getWritePointer(0);
    for (int i = 0; i < numSamples; ++i) {
        float env = std::exp(-static_cast<float>(i) / (static_cast<float>(sr) * 0.05f));
        w[i + leadSilentSamples] = sign * 0.8f * env * std::sin(2.0f * 3.14159265f * freqHz * static_cast<float>(i) / static_cast<float>(sr));
    }
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::FileOutputStream> fos(file.createOutputStream());
    assert(fos != nullptr);
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(fos.get(), sr, 1, 16, {}, 0));
    assert(writer != nullptr);
    fos.release();
    writer->writeFromAudioSampleBuffer(buf, 0, numSamples + leadSilentSamples);
}

int main() {
    juce::ScopedJuceInitialiser_GUI juceInit;

    // 1. Verify catalog loading
    auto cat = tndrum::DrumCatalog::getShared(true);
    std::cout << "Catalog path: " << cat->loadedPath << " loaded=" << cat->loaded
              << " samples=" << cat->samples.size() << std::endl;

    // 2. Verify cellFromCoords corners
    assert(tndrum::DrumCatalog::cellFromCoords(0.05f, 0.95f) == 0);
    assert(tndrum::DrumCatalog::cellFromCoords(0.95f, 0.95f) == 4);
    assert(tndrum::DrumCatalog::cellFromCoords(0.50f, 0.50f) == 12);
    assert(tndrum::DrumCatalog::cellFromCoords(0.05f, 0.05f) == 20);
    assert(tndrum::DrumCatalog::cellFromCoords(0.95f, 0.05f) == 24);

    // 3. Test 6-layer playback + Smart Align + Auto-Phase coherence!
    TNDrumCellProcessor proc;
    proc.prepareToPlay(44100.0, 512);

    auto tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory);
    auto wav1 = tmpDir.getChildFile("tn_drumcell_l1.wav");
    auto wav2 = tmpDir.getChildFile("tn_drumcell_l2_inv.wav");
    writeTestWav(wav1, 44100.0, 4410, 80.0f, +1.0f, 0);
    writeTestWav(wav2, 44100.0, 4410, 80.0f, -1.0f, 0); // Inverted phase! Auto-Phase must flip it so they reinforce!

    proc.loadSampleDirectlyForTest(0, wav1, 2.0f);
    proc.loadSampleDirectlyForTest(1, wav2, 8.0f); // 6ms later anchor -> Smart Align aligns peaks!
    juce::Thread::sleep(120);

    auto snap = proc.getSnapshot();
    assert(snap.layers[0].enabled && snap.layers[1].enabled);
    assert(proc.getActiveLayersMask() == 0b000011);
    assert(snap.layers[1].autoPhaseFlipped == true);
    std::cout << "Auto-Phase coherence PASS (inverted L2 auto-flipped!)" << std::endl;

    // Trigger note and confirm layered audio reinforces cleanly (does NOT cancel!)
    juce::AudioBuffer<float> audio(2, 1024);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 36, 0.9f), 0);
    proc.processBlock(audio, midi);
    float peak = audio.getMagnitude(0, 1024);
    std::cout << "Layered Smart-Aligned MIDI Note-On peak: " << peak << std::endl;
    assert(peak > 0.6f);

    // 4. Test Editor creation & Large Map sizing
    {
        std::unique_ptr<juce::AudioProcessorEditor> ed(proc.createEditor());
        assert(ed != nullptr);
        assert(ed->getWidth() == 760 && ed->getHeight() == 560);
    }

    // 5. Test full 6-layer state save & restore round-trip
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    assert(state.getSize() > 64);
    proc.clearLayer(1);
    assert(proc.getActiveLayersMask() == 0b000001);
    proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    assert(proc.getSnapshot().layers[1].enabled == true);

    // 6. Real catalog multi-layer & cycling test
    if (cat->loaded) {
        proc.setActiveLayer(0);
        proc.selectCellOrCycle(12, false);
        auto s1 = proc.getSnapshot().layers[0];
        proc.selectCellOrCycle(12, false);
        auto s2 = proc.getSnapshot().layers[0];
        if (s1.bucketSize > 1)
            assert(s2.variation != s1.variation);

        // Assign Layer 3 (index 2) to a Snare category & verify both layers coexist
        proc.setActiveLayer(2);
        proc.selectCellOrCycle(6, false);
        assert(proc.getSnapshot().layers[2].enabled);
        std::cout << "Catalog 6-layer cycling PASS: L1=" << s1.sampleName << " -> " << s2.sampleName << std::endl;
    }

    wav1.deleteFile();
    wav2.deleteFile();
    std::cout << "ALL TN DRUM CELL C++ TESTS PASSED!" << std::endl;
    return 0;
}
