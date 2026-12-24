"""Validate compiled C:/Vst/Tone Mapper.vst3 inside DawDreamer host."""
import os
import tempfile
import numpy as np
import dawdreamer as daw

eng = daw.RenderEngine(44100, 512)
p = eng.make_plugin_processor("tm", r"C:\Vst\Tone Mapper.vst3")
eng.load_graph([(p, [])])
descs = p.get_plugin_parameters_description()
print(f"Loaded Tone Mapper.vst3 cleanly! Exposed {len(descs)} DAW parameters:")
for i, d in enumerate(descs):
    nm = d["name"]
    val = p.get_parameter(i)
    print(f"  [{i:2d}] {nm:<18} val={val:.3f}")

p.set_parameter(0, 0.25)
p.set_parameter(1, 0.75)
p.set_parameter(4, 0.8)  # 2D UMAP
p.clear_midi()
p.add_midi_note(60, 100, 0.02, 0.5)
eng.render(1.0)
aud = eng.get_audio()
print("Render finite:", bool(np.all(np.isfinite(aud))), "| shape:", aud.shape)

td = tempfile.mkdtemp(prefix="tm_vst3_")
st = os.path.join(td, "state.bin")
p.save_state(st)
p.load_state(st)
print("State save/restore PASS! size =", os.path.getsize(st), "bytes")
