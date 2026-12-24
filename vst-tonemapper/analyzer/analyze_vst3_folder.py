"""Universal Offline VST3 Preset Folder Tone-Map Analyzer (Pure VST3, zero VST2!).

Launched directly by Tone Mapper VST3/Standalone's 'Analyze...' button or from CLI:
  uv run --python 3.12 --with dawdreamer --with numpy --with scipy --with librosa \
      --with scikit-learn --with umap-learn python -u analyze_vst3_folder.py \
      --vst3 "C:/Vst/Vital.vst3" --presets "C:/Users/.../MyVitalPack" --out "MyVital_tonemap.json"

Supports:
  - .vital      (Vital.vst3 via JUCE VC2! VstW/CcnK/FBCh injection)
  - .fxp        (Surge XT.vst3 via sub3 chunk injection, or Vital .fxp FPCh)
  - .patch/.fxb (UJAM VST3s via merged JSON <IComponent> injection)
  - .vstpreset  (Any standard Steinberg VST3 preset via 'Comp' chunk injection)

Produces a complete 6-mode (UMAP 4D, Musical 4D, Hybrid 2+2 OT-2D, Att/Sus, 2D UMAP, 2D Env/Brt)
v2 perceptual Tone Map JSON ready to load directly into Tone Mapper VST3 & Max for Live!
"""
import argparse
import copy
import json
import os
import re
import struct
import sys
import tempfile
import time
from pathlib import Path
import numpy as np

# Reuse our verified v2 perceptual feature extractor & 6-mode mapper!
TM_DIR = Path(r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper")
if TM_DIR.exists():
    sys.path.insert(0, str(TM_DIR))
from build_tonemap import extract_features_v2, build_4_modes_v2

SR = 44100
BLK = 512
ALPH = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"
_IDX = {c: i for i, c in enumerate(ALPH)}


def juce_decode(text: str) -> bytes:
    n, chars = text.split(".", 1)
    n = int(n)
    out = bytearray(n)
    pos = 0
    for c in chars:
        v = _IDX[c]
        for bit in range(6):
            if v & (1 << bit):
                b = pos >> 3
                if b < n:
                    out[b] |= 1 << (pos & 7)
            pos += 1
    return bytes(out)


def juce_encode(data: bytes) -> str:
    n = len(data)
    arr = np.frombuffer(data, dtype=np.uint8)
    bits = np.unpackbits(arr, bitorder="little")
    rem = len(bits) % 6
    if rem:
        bits = np.concatenate([bits, np.zeros(6 - rem, dtype=np.uint8)])
    g = bits.reshape(-1, 6)
    vals = g[:, 0] | (g[:, 1] << 1) | (g[:, 2] << 2) | (g[:, 3] << 3) | (g[:, 4] << 4) | (g[:, 5] << 5)
    lut = np.frombuffer(ALPH.encode("ascii"), dtype=np.uint8)
    return f"{n}." + lut[vals].tobytes().decode("ascii")


def split_vc2(raw: bytes):
    sz = struct.unpack("<I", raw[4:8])[0]
    return raw[8 : 8 + sz].decode("utf-8"), raw[8 + sz :]


def get_icomponent(raw: bytes) -> bytes:
    xml, _ = split_vc2(raw)
    m = re.search(r"<IComponent>([^<]*)</IComponent>", xml)
    return juce_decode(m.group(1)) if m else b""


def set_icomponent(raw: bytes, new_ic: bytes, sync_ctrl: bool = True) -> bytes:
    xml, tail = split_vc2(raw)
    enc = juce_encode(new_ic)
    xml = re.sub(r"<IComponent>[^<]*</IComponent>", "<IComponent>" + enc + "</IComponent>", xml)
    if sync_ctrl and "<IEditController>" in xml:
        xml = re.sub(r"<IEditController>[^<]*</IEditController>", "<IEditController>" + enc + "</IEditController>", xml)
    body = xml.encode("utf-8")
    return b"VC2!" + struct.pack("<I", len(body)) + body + tail


def build_ic_for_preset(base_ic: bytes, preset_path: Path, vst3_name: str):
    data = preset_path.read_bytes()
    ext = preset_path.suffix.lower()
    low_v = vst3_name.lower()

    if ext == ".vstpreset":
        if len(data) < 48 or data[:4] != b"VST3":
            return None
        list_off = struct.unpack("<q", data[40:48])[0]
        if list_off < 48 or data[list_off : list_off + 4] != b"List":
            return None
        cnt = struct.unpack("<i", data[list_off + 4 : list_off + 8])[0]
        pos = list_off + 8
        for _ in range(cnt):
            cid = data[pos : pos + 4]
            coff, csz = struct.unpack("<qq", data[pos + 4 : pos + 20])
            if cid == b"Comp":
                return data[coff : coff + csz]
            pos += 20
        return None

    if "vital" in low_v or ext == ".vital":
        if len(base_ic) < 176 or base_ic[:4] != b"VstW":
            return None
        payload = data[60:] if (len(data) > 60 and data[:4] == b"CcnK" and data[8:12] == b"FPCh") else data
        new = bytearray(base_ic[:176]) + payload
        new[172:176] = struct.pack(">I", len(payload))
        new[20:24] = struct.pack(">I", len(new) - 24)
        return bytes(new)

    if "surge" in low_v or (ext == ".fxp" and b"sub3" in data[:256]):
        idx = data[:256].find(b"sub3")
        return data[idx:] if idx >= 0 else None

    if ext == ".fxb" and len(data) > 164 and data[:4] == b"CcnK" and data[8:12] == b"FBCh":
        csz = struct.unpack(">I", data[156:160])[0]
        return data[160 : 160 + csz].rstrip(b"\x00")

    if ext == ".patch":
        base_obj = json.loads(base_ic.decode("utf-8", errors="replace"))
        po = json.loads(data.decode("utf-8", errors="replace"))
        m = copy.deepcopy(base_obj)
        for k in ("general_program_information", "meta", "stateInfos", "uiStates"):
            if k in po:
                m[k] = po[k]
        if "dsp_settings" in po and isinstance(m.get("dsp_settings"), list):
            by_k = {e["key"]: e for e in po["dsp_settings"] if isinstance(e, dict) and "key" in e}
            for e in m["dsp_settings"]:
                if isinstance(e, dict) and e.get("key") in by_k:
                    if "value" in by_k[e["key"]]:
                        e["value"] = by_k[e["key"]]["value"]
                    if "valueName" in by_k[e["key"]]:
                        e["valueName"] = by_k[e["key"]]["valueName"]
        return json.dumps(m, separators=(",", ":")).encode("utf-8")

    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--vst3", required=True)
    ap.add_argument("--presets", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--max", type=int, default=0, help="Optional cap for quick tests")
    args = ap.parse_args()

    import dawdreamer as daw

    vst3_path = Path(args.vst3)
    preset_root = Path(args.presets)
    out_path = Path(args.out)

    exts = {".vital", ".fxp", ".fxb", ".patch", ".vstpreset"}
    files = sorted(p for p in preset_root.rglob("*") if p.is_file() and p.suffix.lower() in exts)
    if args.max > 0:
        files = files[: args.max]
    print(f"[Analyzer] Found {len(files)} preset files in {preset_root} for {vst3_path.name}", flush=True)
    if len(files) < 5:
        print("[Analyzer] Need at least 5 presets to build a 4D/2D map.", file=sys.stderr)
        sys.exit(2)

    t0 = time.time()
    eng = daw.RenderEngine(SR, BLK)
    plug = eng.make_plugin_processor("s", str(vst3_path))
    eng.load_graph([(plug, [])])

    td = tempfile.mkdtemp(prefix="tm_ana_")
    base_st = os.path.join(td, "base.bin")
    tmp_st = os.path.join(td, "cur.bin")
    plug.save_state(base_st)
    base_raw = Path(base_st).read_bytes()
    base_ic = get_icomponent(base_raw)
    sync_ctrl = ("surge" not in vst3_path.name.lower())

    rows = []
    for idx, pf in enumerate(files):
        try:
            new_ic = build_ic_for_preset(base_ic, pf, vst3_path.name)
            if new_ic is None:
                continue
            Path(tmp_st).write_bytes(set_icomponent(base_raw, new_ic, sync_ctrl=sync_ctrl))
            plug.load_state(tmp_st)
            plug.clear_midi()
            eng.render(0.15)
            plug.clear_midi()
            plug.add_midi_note(60, 100, 0.02, 1.8)
            eng.render(2.82)
            aud = eng.get_audio()
            mono = np.nan_to_num(0.5 * (aud[0] + aud[1]))
            side = np.nan_to_num(0.5 * (aud[0] - aud[1]))
            if float(np.max(np.abs(mono))) < 1e-3:
                continue
            feats = extract_features_v2(mono, side, sr=SR)
            if feats[5]["is_silent"]:
                continue
            rel = pf.relative_to(preset_root)
            cat = rel.parts[0] if len(rel.parts) > 1 else "Bank"
            rows.append((pf.stem, cat, str(pf).replace("\\", "/")) + feats)
            if (idx + 1) % 25 == 0 or (idx + 1) == len(files):
                print(f"[Analyzer] {idx+1}/{len(files)} rendered (kept={len(rows)}) in {time.time()-t0:.1f}s", flush=True)
        except Exception as e:
            print(f"[Analyzer] Skip {pf.name}: {e}", flush=True)

    n = len(rows)
    if n < 5:
        print(f"[Analyzer] Only {n} non-silent presets rendered.", file=sys.stderr)
        sys.exit(3)

    X_timbre = np.nan_to_num(np.vstack([r[3] for r in rows]))
    X_env    = np.nan_to_num(np.vstack([r[4] for r in rows]))
    X_attack = np.nan_to_num(np.vstack([r[5] for r in rows]))
    X_sus    = np.nan_to_num(np.vstack([r[6] for r in rows]))
    X_move   = np.nan_to_num(np.vstack([r[7] for r in rows]))
    M        = [r[8] for r in rows]

    c_u4, c_m4, c_hyb, c_as, m_tim = build_4_modes_v2(X_timbre, X_env, X_attack, X_sus, X_move, M)
    c_u2 = m_tim.pop("coords_umap2d")
    c_m2 = m_tim.pop("coords_mus2d")

    def round4(mat):
        return [[round(float(v), 4) for v in row] for row in mat]

    low_v = vst3_path.name.lower()
    recall_mode = "vital_host" if "vital" in low_v else ("surge_osc" if "surge" in low_v else "vst3_state")

    doc = {
        "class_name": "PluginDevice",
        "device_name_match": vst3_path.stem,
        "recall_mode": recall_mode,
        "mapping_version": "v2_perceptual_ot2d_6mode",
        "preset_count": n,
        "modes": {
            "umap4d":    {"label": "UMAP 4D",    "axes": ["Dim 1", "Dim 2", "Dim 3", "Dim 4"], "coords": round4(c_u4)},
            "musical4d": {"label": "Musical 4D", "axes": ["Env", "Bright", "Char", "Move"],    "coords": round4(c_m4)},
            "hybrid2p2": {"label": "Hybrid 2+2", "axes": ["Timb X", "Timb Y", "Env", "Move"],  "coords": round4(c_hyb)},
            "attsus":    {"label": "Att / Sus",  "axes": ["Att X", "Att Y", "Sus X", "Sus Y"], "coords": round4(c_as)},
            "umap2d":    {"label": "2D UMAP",    "dims": 2, "axes": ["Map X", "Map Y", "-", "-"], "coords": round4(c_u2)},
            "musical2d": {"label": "2D Env/Brt", "dims": 2, "axes": ["Env", "Bright", "-", "-"],  "coords": round4(c_m2)},
        },
        "presets": [{"name": r[0], "category": r[1], "path": r[2]} for r in rows],
    }

    out_path.parent.mkdir(parents=True, exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(doc, f)
    print(f"[Analyzer] DONE -> {out_path} ({n} presets, 6 modes, {time.time()-t0:.1f}s)", flush=True)


if __name__ == "__main__":
    main()
