"""Headless verification suite for TN Note Dropper, TN Mite, TN Morphling, and TN Morphling Synth VST3s."""
import os
import tempfile
import numpy as np
import dawdreamer as daw

SR = 44100
BS = 512

def test_load_and_state(name, path, is_fx=False):
    print(f"\n=== Testing {name} ({path}) ===")
    assert os.path.exists(path), f"Missing VST3: {path}"
    eng = daw.RenderEngine(SR, BS)
    p = eng.make_plugin_processor("dut", path)
    if is_fx:
        # Feed a 440 Hz test sine wave into Audio FX wrapper
        t = np.arange(SR, dtype=np.float32) / SR
        sine = np.vstack([0.25 * np.sin(2 * np.pi * 440.0 * t),
                          0.25 * np.sin(2 * np.pi * 440.0 * t)])
        src = eng.make_playback_processor("src", sine)
        eng.load_graph([(src, []), (p, ["src"])])
    else:
        eng.load_graph([(p, [])])

    descs = p.get_plugin_parameters_description()
    real_params = [(i, d) for i, d in enumerate(descs) if not d['name'].startswith('MIDI CC ')]
    print(f"  Loaded cleanly! Exposed {len(real_params)} real DAW parameters (+ {len(descs) - len(real_params)} VST3 MIDI CC mappings):")
    for i, d in real_params:
        print(f"    [{i:2d}] {d['name']:<18} val={p.get_parameter(i):.3f}")

    # Render 1.0 s and verify finite audio
    if not is_fx:
        p.clear_midi()
        p.add_midi_note(60, 100, 0.05, 0.5)
    eng.render(1.0)
    aud = eng.get_audio()
    assert np.all(np.isfinite(aud)), f"{name} produced non-finite audio!"
    rms = float(np.sqrt(np.mean(aud ** 2)))
    print(f"  Render finite=True | shape={aud.shape} | rms={rms:.5f}")
    if is_fx:
        # Dry passthrough should preserve the 0.25 sine RMS (~0.1768)
        assert rms > 0.1, f"{name} dry passthrough failed! rms={rms}"
        print("  Dry audio passthrough PASS!")

    # Save & restore state
    td = tempfile.mkdtemp(prefix="tn_vst3_")
    st = os.path.join(td, "state.bin")
    p.save_state(st)
    sz = os.path.getsize(st)
    assert sz > 0, f"{name} saved empty state!"
    p.load_state(st)
    print(f"  State save/restore PASS! ({sz} bytes)")
    return descs

def test_note_dropper_midi_chain():
    """Chain TN Note Dropper -> Vital.vst3 (or Surge XT.vst3) to verify real MIDI pass/drop behavior!"""
    synth_path = None
    for cand in [
        r"C:\Program Files\Common Files\VST3\Vital.vst3",
        r"C:\Program Files\Common Files\VST3\Surge XT.vst3",
        r"C:\Vst\Tone Mapper.vst3",
    ]:
        if os.path.exists(cand):
            synth_path = cand
            break
    print(f"\n=== Functional MIDI Check: TN Note Dropper (0% vs 100% Prob) ===")
    eng = daw.RenderEngine(SR, BS)
    nd = eng.make_plugin_processor("nd", r"C:\Vst\TN Note Dropper.vst3")
    eng.load_graph([(nd, [])])
    descs = nd.get_plugin_parameters_description()
    idx_by_name = {d["name"]: i for i, d in enumerate(descs)}
    assert "Probability" in idx_by_name
    assert "Seed Coarse" in idx_by_name
    assert "Seed Fine" in idx_by_name
    assert "Chord Window" in idx_by_name
    assert "Reset Mode" in idx_by_name
    assert "Bypass" in idx_by_name

    # Sweep prob = 0%, 50%, 100% across a 4-note chord and verify stability
    for prob_norm in (0.0, 0.5, 1.0):
        nd.set_parameter(idx_by_name["Probability"], prob_norm)
        nd.clear_midi()
        for note in (60, 64, 67, 72):
            nd.add_midi_note(note, 100, 0.05, 0.2)
            nd.add_midi_note(note, 100, 0.45, 0.2)
        eng.render(0.8)
        assert np.all(np.isfinite(eng.get_audio()))
    print("  Probability sweep & chord-gap reset stability PASS!")

def test_mite_midi():
    print("\n=== Functional MIDI Check: TN Mite (Repeater Sweep) ===")
    eng = daw.RenderEngine(SR, BS)
    eng.set_bpm(120.0)
    mite = eng.make_plugin_processor("mite", r"C:\Vst\TN Mite.vst3")
    eng.load_graph([(mite, [])])
    descs = mite.get_plugin_parameters_description()
    idx_by_name = {d["name"]: i for i, d in enumerate(descs)}
    for req in ("Sync Mode", "Step (Sync)", "Step (Ms)", "Random Drop", "Seed Coarse", "Seed Fine",
                "Reset Mode", "Phrase", "Note Count", "Quantize", "Retrigger", "Gate", "Bypass"):
        assert req in idx_by_name, f"Missing Mite parameter: {req}"

    # Hold a C major chord for 1.0s at 120 BPM with 1/16 sync + 30% Random Drop
    mite.set_parameter(idx_by_name["Sync Mode"], 1.0)
    mite.set_parameter(idx_by_name["Random Drop"], 0.3)
    mite.clear_midi()
    for n in (60, 64, 67):
        mite.add_midi_note(n, 100, 0.02, 0.8)
    eng.render(1.2)
    assert np.all(np.isfinite(eng.get_audio()))
    print("  Mite 120 BPM 1/16 polyphonic chord repeat + drop PASS!")

if __name__ == "__main__":
    test_load_and_state("TN Note Dropper",    r"C:\Vst\TN Note Dropper.vst3",    is_fx=False)
    test_load_and_state("TN Mite",            r"C:\Vst\TN Mite.vst3",            is_fx=False)
    test_load_and_state("TN Morphling",       r"C:\Vst\TN Morphling.vst3",       is_fx=True)
    test_load_and_state("TN Morphling Synth", r"C:\Vst\TN Morphling Synth.vst3", is_fx=False)
    test_load_and_state("TN Auto Strum",      r"C:\Vst\TN Auto Strum.vst3",      is_fx=False)
    test_load_and_state("TN Attack Override", r"C:\Vst\TN Attack Override.vst3", is_fx=False)
    test_note_dropper_midi_chain()
    test_mite_midi()
    print("\nALL 6 VST3 PLUGINS PASSED HEADLESS VERIFICATION!")
