"""Probe USYNTH.dll and Virtual Pianist.dll with async load wait + patch state merge."""
import json
import os
import struct
import tempfile
import time
from pathlib import Path
import numpy as np
import dawdreamer as daw


def test_v4(dll_path, patch_paths):
    print("\n=== TEST V4:", os.path.basename(dll_path), "===")
    eng = daw.RenderEngine(44100, 512)
    p = eng.make_plugin_processor("u", dll_path)
    eng.load_graph([(p, [])])
    time.sleep(3.5)
    td = tempfile.mkdtemp(prefix="uv4_")
    sp = os.path.join(td, "base.fxb")
    p.save_state(sp)
    raw = Path(sp).read_bytes()
    csz = struct.unpack(">I", raw[156:160])[0]
    body = raw[160 : 160 + csz].rstrip(b"\x00").decode("utf-8", errors="replace")
    base_obj = json.loads(body)
    print(f"  Base chunk size={csz}, json keys={list(base_obj.keys())}")
    print(f"  Base gpi={base_obj.get('general_program_information')}, stateInfos={base_obj.get('stateInfos')}")

    p.clear_midi()
    for n in (48, 60, 64, 67):
        p.add_midi_note(n, 100, 0.05, 1.5)
    eng.render(2.0)
    print(f"  After 3.5s wait default peak = {float(np.max(np.abs(eng.get_audio()))):.5f}")

    for pp in patch_paths:
        po = json.loads(Path(pp).read_text(encoding="utf-8"))
        print(f"  Patch {Path(pp).parent.parent.parent.name}/{Path(pp).name}: keys={list(po.keys())}, gpi={po.get('general_program_information')}")
        m = json.loads(json.dumps(base_obj))
        for k in ("general_program_information", "meta", "stateInfos", "uiStates", "data", "additionalState"):
            if k in po:
                m[k] = po[k]
        if "dsp_settings" in po and isinstance(m.get("dsp_settings"), list):
            by_key = {e["key"]: e for e in po["dsp_settings"] if isinstance(e, dict) and "key" in e}
            for e in m["dsp_settings"]:
                if isinstance(e, dict) and e.get("key") in by_key:
                    e["value"] = by_key[e["key"]].get("value", e.get("value"))
                    if "valueName" in by_key[e["key"]]:
                        e["valueName"] = by_key[e["key"]]["valueName"]
        elif "dsp_settings" in po:
            m["dsp_settings"] = po["dsp_settings"]

        new_body = json.dumps(m, separators=(",", ":")).encode("utf-8")
        hdr = bytearray(raw[:160])
        hdr[156:160] = struct.pack(">I", len(new_body))
        hdr[4:8] = struct.pack(">I", 152 + len(new_body))
        out_f = os.path.join(td, "p.fxb")
        Path(out_f).write_bytes(bytes(hdr) + new_body)
        p.load_state(out_f)
        time.sleep(2.0)
        p.clear_midi()
        for n in (48, 60, 64, 67):
            p.add_midi_note(n, 100, 0.05, 1.5)
        eng.render(2.0)
        aud = eng.get_audio()
        print(f"    -> loaded peak={float(np.max(np.abs(aud))):.5f}, rms={float(np.sqrt(np.mean(aud**2))):.5f}")


if __name__ == "__main__":
    us_patches = [
        str(next(Path(r"C:\ProgramData\UJAM\USYNTH-2080\Presets").rglob("*.patch"))),
        str(next(Path(r"C:\ProgramData\UJAM\USYNTH-CORE\Presets").rglob("*.patch"))),
        str(next(Path(r"C:\ProgramData\UJAM\USYNTH-DELUXE\Presets").rglob("*.patch"))),
    ]
    vp_patches = [
        str(next(Path(r"C:\ProgramData\UJAM\VP-VIBE\Presets").rglob("*.patch"))),
        str(next(Path(r"C:\ProgramData\UJAM\VP-VOGUE\Presets").rglob("*.patch"))),
    ]
    test_v4(r"C:\Vst\UJAM\USYNTH.dll", us_patches)
    test_v4(r"C:\Vst\UJAM\Virtual Pianist.dll", vp_patches)
