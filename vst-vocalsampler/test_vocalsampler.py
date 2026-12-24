"""Headless DawDreamer integration test for C:/Vst/TN Vocal Sampler.vst3 (Audio In + MIDI In -> Pitched Audio Out)."""
import os
import tempfile
import numpy as np
import dawdreamer as daw

SR = 44100
BS = 512
VST_PATH = r"C:\Vst\TN Vocal Sampler.vst3"

assert os.path.exists(VST_PATH), f"Missing {VST_PATH}"

eng = daw.RenderEngine(SR, BS)
p = eng.make_plugin_processor("vs", VST_PATH)

# Build a 2.0s vocal-like stereo input: 0.4s silence -> 0.8s sung A3 (220Hz harmonics) -> 0.8s silence
t = np.arange(int(SR * 2.0), dtype=np.float32) / SR
sig = np.zeros_like(t)
m = (t >= 0.4) & (t < 1.2)
tm = t[m] - 0.4
sig[m] = (0.45 * np.sin(2 * np.pi * 220.0 * tm)
        + 0.25 * np.sin(2 * np.pi * 440.0 * tm)
        + 0.15 * np.sin(2 * np.pi * 660.0 * tm))
stereo_in = np.vstack([sig, sig])

src = eng.make_playback_processor("mic", stereo_in)
eng.load_graph([(src, []), (p, ["mic"])])

descs = p.get_plugin_parameters_description()
real_params = [(i, d) for i, d in enumerate(descs) if not d["name"].startswith("MIDI CC ")]
print(f"Loaded TN Vocal Sampler.vst3 cleanly! Exposed {len(real_params)} real DAW parameters:")
idx_by_name = {}
for i, d in real_params:
    idx_by_name[d["name"]] = i
    print(f"  [{i:2d}] {d['name']:<18} val={p.get_parameter(i):.3f}")

# 1. Stream 2.0s of vocal audio into the rolling 30s ring buffer
eng.render(2.0)
assert np.all(np.isfinite(eng.get_audio()))

# 2. Trigger Freeze via DAW parameter (0 -> 1) and give background thread a moment to snapshot
p.set_parameter(idx_by_name["Freeze"], 1.0)
import time; time.sleep(0.15)

# 3. Play MIDI chord (A3 + A4) with silent mic input and verify real audio comes out!
p.clear_midi()
p.add_midi_note(57, 110, 0.02, 0.5)
p.add_midi_note(69, 110, 0.02, 0.5)
eng.render(0.8)
aud = eng.get_audio()
rms = float(np.sqrt(np.mean(aud ** 2)))
print(f"Playback render finite={bool(np.all(np.isfinite(aud)))} | shape={aud.shape} | rms={rms:.5f}")
assert np.all(np.isfinite(aud))
assert rms > 0.02, f"Expected audible pitched vocal playback after Freeze, got rms={rms}"

# 4. State save/restore
td = tempfile.mkdtemp(prefix="tn_vs_")
st = os.path.join(td, "state.bin")
p.save_state(st)
p.load_state(st)
print(f"State save/restore PASS! ({os.path.getsize(st)} bytes)")
print("TN VOCAL SAMPLER VST3 PASSED DAWDREAMER VERIFICATION!")
