"""Headless parallel UJAM VST2 renderer + v2 3-slice DSP extractor + 4D tone-mapper.

Renders ALL 6 unlocked UJAM VST2 instruments (1,493 presets total) in parallel across 6
processes using DawDreamer + lossless FBCh (.fxb) state merging, saves ready-to-load .fxb
files for Max [vst~] ('[TN] UJAM Host.amxd'), and builds 6 v2 4-mode tone-map banks:
  - tone-mapper/banks/UJAM_SE_BRAAASS_tonemap.json   (271 GlobalPresets)
  - tone-mapper/banks/UJAM_SE_STRIIIINGS_tonemap.json (413 GlobalPresets)
  - tone-mapper/banks/UJAM_VB_DANDY_tonemap.json     (100 presets)
  - tone-mapper/banks/UJAM_VB_MELLOW_tonemap.json    (160 presets)
  - tone-mapper/banks/UJAM_VG_AMBER2_tonemap.json    (268 presets)
  - tone-mapper/banks/UJAM_VG_SPARKLE2_tonemap.json  (281 presets)

Note: USYNTH (2080/CORE/DELUXE) & Virtual Pianist (VIBE/VOGUE) are UJAM v4 container
plugins whose own v4 authorization service throws 'Version 4 not supported' in headless
hosts; they are intentionally skipped without tampering with auth.

Run via uv:
    uv run --python 3.12 --with dawdreamer --with numpy --with scipy --with librosa --with scikit-learn --with umap-learn python -u tone-mapper/build_ujam_tonemaps.py
"""
import copy
import json
import multiprocessing as mp
import os
import re
import struct
import sys
import tempfile
import time
from pathlib import Path
import numpy as np

# Import winning v2 feature extractor & 4-mode mapper from build_tonemap.py
BASE_DIR = Path(r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper")
sys.path.insert(0, str(BASE_DIR))
from build_tonemap import extract_features_v2, build_4_modes_v2

BANKS_DIR = BASE_DIR / "banks"
FXB_ROOT = BASE_DIR / "ujam" / "fxb"
SR = 44100
BLK = 512

UJAM_INSTRUMENTS = [
    {
        "id": "SE-BRAAASS",
        "label": "UJAM SE-BRAAASS",
        "dll": r"C:\Vst\UJAM\SE-BRAAASS.dll",
        "presets_dir": r"C:\ProgramData\UJAM\SE-BRAAASS\Presets\GlobalPresets",
        "bank_file": "UJAM_SE_BRAAASS_tonemap.json",
        "notes": (48, 55, 60, 64),
    },
    {
        "id": "SE-STRIIIINGS",
        "label": "UJAM SE-STRIIIINGS",
        "dll": r"C:\Vst\UJAM\SE-STRIIIINGS.dll",
        "presets_dir": r"C:\ProgramData\UJAM\SE-STRIIIINGS\Presets\GlobalPresets",
        "bank_file": "UJAM_SE_STRIIIINGS_tonemap.json",
        "notes": (48, 55, 60, 64),
    },
    {
        "id": "VB-DANDY",
        "label": "UJAM VB-DANDY",
        "dll": r"C:\Vst\UJAM\VB-DANDY.dll",
        "presets_dir": r"C:\ProgramData\UJAM\VB-DANDY\Presets",
        "bank_file": "UJAM_VB_DANDY_tonemap.json",
        "notes": (40, 48, 60),
    },
    {
        "id": "VB-MELLOW",
        "label": "UJAM VB-MELLOW",
        "dll": r"C:\Vst\UJAM\VB-MELLOW.dll",
        "presets_dir": r"C:\ProgramData\UJAM\VB-MELLOW\Presets",
        "bank_file": "UJAM_VB_MELLOW_tonemap.json",
        "notes": (40, 48, 60),
    },
    {
        "id": "VG-AMBER2",
        "label": "UJAM VG-AMBER2",
        "dll": r"C:\Vst\UJAM\VG-AMBER2.dll",
        "presets_dir": r"C:\ProgramData\UJAM\VG-AMBER2\Presets",
        "bank_file": "UJAM_VG_AMBER2_tonemap.json",
        "notes": (48, 60, 64, 67),
    },
    {
        "id": "VG-SPARKLE2",
        "label": "UJAM VG-SPARKLE2",
        "dll": r"C:\Vst\UJAM\VG-SPARKLE2.dll",
        "presets_dir": r"C:\ProgramData\UJAM\VG-SPARKLE2\Presets",
        "bank_file": "UJAM_VG_SPARKLE2_tonemap.json",
        "notes": (48, 60, 64, 67),
    },
]


def slugify(s):
    s = re.sub(r"[^A-Za-z0-9._-]+", "_", s).strip("_")
    return s[:64] or "preset"


def clean_category(raw_cat):
    return re.sub(r"^\s*\d+\s*", "", raw_cat).strip() or raw_cat.strip() or "Factory"


def clean_name(stem):
    # Strip UJAM ordering prefixes like "01^^" or "01 "
    s = re.sub(r"^\d+\^\^", "", stem)
    return s.strip() or stem


def merge_ujam_patch(base_obj, patch_obj):
    """Merge a UJAM .patch JSON cleanly onto the plugin's baseline FBCh session JSON."""
    m = copy.deepcopy(base_obj)
    for k in ("general_program_information", "meta", "stateInfos", "uiStates"):
        if k in patch_obj:
            m[k] = patch_obj[k]
    if "dsp_settings" in patch_obj and isinstance(m.get("dsp_settings"), list):
        by_key = {
            e["key"]: e
            for e in patch_obj["dsp_settings"]
            if isinstance(e, dict) and "key" in e
        }
        for e in m["dsp_settings"]:
            if isinstance(e, dict) and e.get("key") in by_key:
                src = by_key[e["key"]]
                if "value" in src:
                    e["value"] = src["value"]
                if "valueName" in src:
                    e["valueName"] = src["valueName"]
    elif "dsp_settings" in patch_obj:
        m["dsp_settings"] = patch_obj["dsp_settings"]
    return m


def build_fxb_bytes(header160, merged_obj):
    body = json.dumps(merged_obj, separators=(",", ":")).encode("utf-8")
    hdr = bytearray(header160)
    hdr[156:160] = struct.pack(">I", len(body))
    hdr[4:8] = struct.pack(">I", 152 + len(body))
    return bytes(hdr) + body


def render_instrument(spec):
    """Worker entry: render all presets of one UJAM instrument and build its v2 tonemap."""
    # Redirect noisy UJAM embedded Node.js stdout to devnull in child worker; report via stderr
    inst_id = spec["id"]
    t_start = time.time()
    log = sys.stderr

    def status(msg):
        log.write(f"[{inst_id}] {msg}\n")
        log.flush()

    # Silence C-level stdout (Node.js logs inside UJAM DLLs) while keeping Python stderr
    devnull_fd = os.open(os.devnull, os.O_WRONLY)
    os.dup2(devnull_fd, 1)
    os.close(devnull_fd)

    import dawdreamer as daw

    pdir = Path(spec["presets_dir"])
    patch_files = sorted(pdir.rglob("*.patch"))
    status(f"Found {len(patch_files)} .patch files. Initializing {Path(spec['dll']).name}...")

    fxb_dir = FXB_ROOT / inst_id
    fxb_dir.mkdir(parents=True, exist_ok=True)

    eng = daw.RenderEngine(SR, BLK)
    plug = eng.make_plugin_processor("u", spec["dll"])
    eng.load_graph([(plug, [])])
    eng.set_bpm(120.0)
    time.sleep(0.5)

    # Save baseline FBCh state to extract 160-byte VST2 header & baseline JSON skeleton
    td = tempfile.mkdtemp(prefix=f"ujam_{inst_id}_")
    base_fxb = os.path.join(td, "base.fxb")
    plug.save_state(base_fxb)
    raw_base = Path(base_fxb).read_bytes()
    if len(raw_base) < 164 or raw_base[8:12] != b"FBCh":
        status(f"ERROR: unexpected state header {raw_base[:16]!r}")
        return (inst_id, 0, 0.0, "bad_header")

    header160 = raw_base[:160]
    csz = struct.unpack(">I", raw_base[156:160])[0]
    base_json_str = raw_base[160 : 160 + csz].rstrip(b"\x00").decode("utf-8", errors="replace")
    base_obj = json.loads(base_json_str)

    # Render each preset
    rows = []
    skipped_silent = 0
    skipped_err = 0
    notes_primary = spec["notes"]
    notes_fallback = (36, 48, 60, 64, 67, 72)

    for idx, ppath in enumerate(patch_files):
        try:
            rel = ppath.relative_to(pdir)
            cat = clean_category(rel.parts[0]) if len(rel.parts) > 1 else "Factory"
            name = clean_name(ppath.stem)
            patch_obj = json.loads(ppath.read_text(encoding="utf-8"))
            merged = merge_ujam_patch(base_obj, patch_obj)
            fxb_bytes = build_fxb_bytes(header160, merged)

            fxb_name = f"{idx:04d}_{slugify(cat)}_{slugify(name)}.fxb"
            fxb_path = fxb_dir / fxb_name
            fxb_path.write_bytes(fxb_bytes)

            plug.load_state(str(fxb_path))

            # Brief silence flush to clear previous reverb/release tail
            plug.clear_midi()
            eng.render(0.25)

            def _try_render(note_tuple):
                plug.clear_midi()
                for midi_n in note_tuple:
                    plug.add_midi_note(midi_n, 100, 0.02, 1.8)
                eng.render(2.82)
                aud = eng.get_audio()
                mono = 0.5 * (aud[0] + aud[1])
                side = 0.5 * (aud[0] - aud[1])
                # Guard against denormal / Inf spikes
                if not np.all(np.isfinite(mono)):
                    mono = np.nan_to_num(mono, nan=0.0, posinf=0.0, neginf=0.0)
                    side = np.nan_to_num(side, nan=0.0, posinf=0.0, neginf=0.0)
                pk = float(np.max(np.abs(mono)))
                if pk > 20.0:
                    # Clip anomalous filter spike defensively
                    mono = np.clip(mono, -2.0, 2.0)
                    side = np.clip(side, -2.0, 2.0)
                    pk = float(np.max(np.abs(mono)))
                return mono, side, pk

            mono, side, pk = _try_render(notes_primary)
            if pk < 1e-3:
                mono, side, pk = _try_render(notes_fallback)
            if pk < 1e-3:
                skipped_silent += 1
                continue

            timbre_v, env_v, att_v, sus_v, move_v, mus = extract_features_v2(mono, side, sr=SR)
            if mus["is_silent"]:
                skipped_silent += 1
                continue

            rows.append((
                name, cat, str(fxb_path).replace("\\", "/"),
                timbre_v, env_v, att_v, sus_v, move_v, mus,
            ))

            if (idx + 1) % 50 == 0 or (idx + 1) == len(patch_files):
                el = time.time() - t_start
                status(f"Rendered {idx+1}/{len(patch_files)} (kept={len(rows)}, silent={skipped_silent}, err={skipped_err}) in {el:.1f}s")
        except Exception as e:
            skipped_err += 1
            if skipped_err <= 5:
                status(f"WARN preset {ppath.name}: {e}")

    t_render = time.time() - t_start
    n = len(rows)
    if n < 5:
        status(f"ERROR: too few valid presets ({n})")
        return (inst_id, n, t_render, "too_few")

    status(f"Building v2 4-mode tone map for {n} presets...")
    X_timbre = np.nan_to_num(np.vstack([r[3] for r in rows]))
    X_env = np.nan_to_num(np.vstack([r[4] for r in rows]))
    X_attack = np.nan_to_num(np.vstack([r[5] for r in rows]))
    X_sustain = np.nan_to_num(np.vstack([r[6] for r in rows]))
    X_move = np.nan_to_num(np.vstack([r[7] for r in rows]))
    M = [r[8] for r in rows]

    c_umap, c_mus, c_hyb, c_as, m_timings = build_4_modes_v2(
        X_timbre, X_env, X_attack, X_sustain, X_move, M
    )
    c_u2 = m_timings.pop("coords_umap2d")
    c_m2 = m_timings.pop("coords_mus2d")
    m_timings["render_and_dsp_sec"] = round(t_render, 2)
    m_timings["total_sec"] = round(time.time() - t_start, 2)

    def round4(mat):
        return [[round(float(v), 4) for v in row] for row in mat]

    out_doc = {
        "class_name": "MxDeviceInstrument",
        "device_name_match": inst_id,
        "recall_mode": "ujam_host",
        "ujam_instrument": inst_id,
        "ujam_dll": spec["dll"].replace("\\", "/"),
        "mapping_version": "v2_perceptual_ot2d",
        "preset_count": n,
        "timings_sec": m_timings,
        "modes": {
            "umap4d": {"label": "UMAP 4D", "axes": ["Dim 1", "Dim 2", "Dim 3", "Dim 4"], "coords": round4(c_umap)},
            "musical4d": {"label": "Musical 4D", "axes": ["Env", "Bright", "Char", "Move"], "coords": round4(c_mus)},
            "hybrid2p2": {"label": "Hybrid 2+2", "axes": ["Timb X", "Timb Y", "Env", "Move"], "coords": round4(c_hyb)},
            "attsus": {"label": "Att / Sus", "axes": ["Att X", "Att Y", "Sus X", "Sus Y"], "coords": round4(c_as)},
            "umap2d": {"label": "2D UMAP", "dims": 2, "axes": ["Map X", "Map Y", "-", "-"], "coords": round4(c_u2)},
            "musical2d": {"label": "2D Env/Brt", "dims": 2, "axes": ["Env", "Bright", "-", "-"], "coords": round4(c_m2)},
        },
        "presets": [
            {"name": r[0], "category": r[1], "path": r[2]}
            for r in rows
        ],
    }

    out_path = BANKS_DIR / spec["bank_file"]
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(out_doc, f)
    sz_kb = out_path.stat().st_size / 1024.0
    status(f"DONE -> {out_path.name} ({sz_kb:.1f} KB, {n} presets, {time.time()-t_start:.1f}s total)")
    return (inst_id, n, round(time.time() - t_start, 1), "ok")


def main():
    t0 = time.time()
    print(f"Launching 6 parallel UJAM render workers ({len(UJAM_INSTRUMENTS)} instruments)...", flush=True)
    ctx = mp.get_context("spawn")
    with ctx.Pool(processes=6) as pool:
        results = pool.map(render_instrument, UJAM_INSTRUMENTS)
    print("\n=== UJAM TONE-MAPPING SUMMARY ===", flush=True)
    total = 0
    for inst_id, cnt, sec, st in results:
        total += cnt
        print(f"  {inst_id:<15} : {cnt:>4} presets | {sec:>6.1f}s | {st}", flush=True)
    print(f"TOTAL UJAM presets mapped: {total} in {time.time()-t0:.1f}s", flush=True)


if __name__ == "__main__":
    main()
