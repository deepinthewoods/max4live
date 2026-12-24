"""Headless multi-core Surge XT VST3 renderer + 3-slice DSP extractor + 4D tone-mapper.

Renders ALL Surge XT 1.4.0 bundled patches (patches_factory + patches_3rdparty = 3,563,
CC0-1.0 / GPL-3.0) PLUS community patches (ironcross32 CC0-1.0 + agehin GPL-3.0 = 205)
across CPU cores directly in RAM via DawDreamer + Surge XT.vst3 using JUCE VC2! state
injection (technique credited to hyu-man/headless-presets, MIT).

Builds a 4-mode tone-map bank:
  tone-mapper/banks/SurgeXT_All_tonemap.json
with `recall_mode = "surge_osc"` (exact `.fxp` path without extension for Surge XT's native
UDP OSC `/patch/load` on 127.0.0.1:53280 — preserves 100% of custom wavetables, modulation
routings, dual scenes, and FX!) plus SHA-256 content hashes and license tags for every patch.

Run via uv:
    uv run --python 3.12 --with dawdreamer --with numpy --with scipy --with librosa --with scikit-learn --with umap-learn python -u build_surge_tonemaps.py
"""
import hashlib
import json
import multiprocessing as mp
import os
import re
import struct
import tempfile
import time
from pathlib import Path
import numpy as np
from scipy.stats import rankdata
from sklearn.preprocessing import StandardScaler
import librosa
import umap

BASE_DIR = Path(r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper")
BANKS_DIR = BASE_DIR / "banks"
SURGE_VST3 = r"C:\Vst\Surge Synth Team\Surge XT.vst3"
SURGE_DATA = Path(r"C:\Vst\Surge Synth Team\SurgeXTData")
SURGE_USER_COMM = Path(os.path.expanduser("~")) / "Documents" / "Surge XT" / "Patches" / "Community"

SR = 44100
BLK = 512

ALPHABET = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"


def juce_encode(data: bytes) -> str:
    n = len(data)
    # Fast vectorized/chunked JUCE base64 encoding
    arr = np.frombuffer(data, dtype=np.uint8)
    bits = np.unpackbits(arr, bitorder="little")
    rem = len(bits) % 6
    if rem:
        bits = np.concatenate([bits, np.zeros(6 - rem, dtype=np.uint8)])
    g = bits.reshape(-1, 6)
    vals = (
        g[:, 0]
        | (g[:, 1] << 1)
        | (g[:, 2] << 2)
        | (g[:, 3] << 3)
        | (g[:, 4] << 4)
        | (g[:, 5] << 5)
    )
    lut = np.frombuffer(ALPHABET.encode("ascii"), dtype=np.uint8)
    return f"{n}." + lut[vals].tobytes().decode("ascii")


def set_component(raw: bytes, data: bytes) -> bytes:
    sz = struct.unpack("<I", raw[4:8])[0]
    xml = raw[8 : 8 + sz].decode("utf-8")
    tail = raw[8 + sz :]
    enc = juce_encode(data)
    xml = re.sub(r"<IComponent>[^<]*</IComponent>", "<IComponent>" + enc + "</IComponent>", xml)
    xml = re.sub(r"<IEditController>[^<]*</IEditController>", "<IEditController>" + enc + "</IEditController>", xml)
    body = xml.encode("utf-8")
    return b"VC2!" + struct.pack("<I", len(body)) + body + tail


def collect_surge_patches():
    roots = [
        ("factory", "CC0-1.0", SURGE_DATA / "patches_factory"),
        ("3rdparty", "CC0-1.0", SURGE_DATA / "patches_3rdparty"),
        ("community", "CC0-1.0/GPL-3.0", SURGE_USER_COMM),
    ]
    seen = {}
    items = []
    for src, lic, root in roots:
        if not root.exists():
            continue
        added = 0
        for p in sorted(root.rglob("*.fxp")):
            try:
                raw = p.read_bytes()
            except Exception:
                continue
            if not raw.startswith(b"CcnK") or b"sub3" not in raw:
                continue
            h = hashlib.sha256(raw).hexdigest()[:16]
            if h in seen:
                continue
            seen[h] = True
            rel = p.relative_to(root)
            cat = f"{src}/{'/'.join(rel.parts[:-1])}" if len(rel.parts) > 1 else src
            patch_lic = "GPL-3.0" if "agehin" in str(p).lower() else lic
            # Surge XT OSC /patch/load expects forward slashes and NO .fxp extension
            osc_path = str(p.with_suffix("")).replace("\\", "/")
            items.append({
                "idx": len(items),
                "hash": h,
                "name": p.stem,
                "category": cat,
                "license": patch_lic,
                "fxp_path": str(p),
                "osc_path": osc_path,
            })
            added += 1
        print(f"  [{src}] +{added:,} unique .fxp patches (total: {len(items):,})", flush=True)
    return items


_W = {}


def _worker_init():
    import dawdreamer as daw
    engine = daw.RenderEngine(SR, BLK)
    sg = engine.make_plugin_processor("surge", SURGE_VST3)
    tmp_dir = tempfile.mkdtemp(prefix="surge_tm_")
    def_path = os.path.join(tmp_dir, "default.bin")
    st_path = os.path.join(tmp_dir, "state.bin")
    sg.save_state(def_path)
    def_raw = Path(def_path).read_bytes()
    engine.load_graph([(sg, [])])
    _W["engine"] = engine
    _W["sg"] = sg
    _W["def_raw"] = def_raw
    _W["st_path"] = st_path


def _extract_features(mono, side):
    peak = float(np.max(np.abs(mono)))
    if peak < 1e-3 or not np.isfinite(peak):
        return None
    y = np.nan_to_num(mono / (peak + 1e-9), nan=0.0, posinf=0.0, neginf=0.0)
    n = len(y)
    i_att = min(n, int(0.150 * SR))
    i_ear = min(n, int(0.800 * SR))
    i_lat = min(n, int(2.000 * SR))

    hop = 256
    rms = librosa.feature.rms(y=y, frame_length=1024, hop_length=hop)[0]
    times = librosa.frames_to_time(np.arange(len(rms)), sr=SR, hop_length=hop)
    rms_max = float(np.max(rms)) + 1e-9
    idx_10 = int(np.argmax(rms >= 0.10 * rms_max))
    idx_90 = int(np.argmax(rms >= 0.90 * rms_max))
    attack_time = max(0.002, float(times[max(idx_90, idx_10)] - times[idx_10]))
    log_attack = float(np.log10(attack_time + 1e-3))

    rms_att = float(np.sqrt(np.mean(y[:i_att] ** 2))) + 1e-9
    rms_ear = float(np.sqrt(np.mean(y[i_att:i_ear] ** 2))) + 1e-9
    rms_lat = float(np.sqrt(np.mean(y[i_ear:i_lat] ** 2))) + 1e-9
    rms_rel = float(np.sqrt(np.mean(y[i_lat:] ** 2))) + 1e-9 if i_lat < n else 1e-9

    sustain_ratio = float(np.clip(rms_lat / rms_ear, 0.0, 4.0))
    early_to_att = float(np.clip(rms_ear / rms_att, 0.0, 6.0))
    release_tail = float(np.clip(rms_rel / (rms_ear + rms_lat), 0.0, 2.0))
    attack_sharpness = float(rms_att / (rms_ear + 1e-9))

    y_body = y[:i_lat]
    S = np.abs(librosa.stft(y_body, n_fft=2048, hop_length=512)) + 1e-9
    freqs = librosa.fft_frequencies(sr=SR, n_fft=2048)

    f_att = max(1, int(0.150 * SR / 512))
    f_ear = max(f_att + 1, int(0.800 * SR / 512))
    f_lat = S.shape[1]

    cent = librosa.feature.spectral_centroid(S=S, sr=SR)[0]
    bw = librosa.feature.spectral_bandwidth(S=S, sr=SR)[0]
    roll = librosa.feature.spectral_rolloff(S=S, sr=SR, roll_percent=0.85)[0]
    flat = librosa.feature.spectral_flatness(S=S)[0]
    zcr = librosa.feature.zero_crossing_rate(y=y_body, frame_length=2048, hop_length=512)[0]
    mfcc = librosa.feature.mfcc(S=librosa.power_to_db(S ** 2), sr=SR, n_mfcc=20)

    w_ear = np.sum(S[:, f_att:f_ear] ** 2, axis=0)
    if float(np.sum(w_ear)) < 1e-6:
        sl_main = slice(0, f_att)
        w_main = np.sum(S[:, sl_main] ** 2, axis=0) + 1e-9
    else:
        sl_main = slice(f_att, f_ear)
        w_main = w_ear + 1e-9
    w_main = w_main / np.sum(w_main)

    cent_early = float(np.sum(cent[sl_main] * w_main))
    bw_early = float(np.sum(bw[sl_main] * w_main))
    roll_early = float(np.sum(roll[sl_main] * w_main))
    flat_early = float(np.sum(flat[sl_main] * w_main))
    zcr_early = float(np.sum(zcr[sl_main] * w_main))
    mfcc_early = np.sum(mfcc[:, sl_main] * w_main[None, :], axis=1)
    mfcc_att = np.mean(mfcc[:, :f_att], axis=1)
    mfcc_late = np.mean(mfcc[:, f_ear:f_lat], axis=1) if f_lat > f_ear else mfcc_early

    P_main = np.sum((S[:, sl_main] ** 2) * w_main[None, :], axis=1)
    P_tot = float(np.sum(P_main)) + 1e-9
    sub_ratio = float(np.sum(P_main[freqs < 150]) / P_tot)
    mid_ratio = float(np.sum(P_main[(freqs >= 150) & (freqs < 1000)]) / P_tot)
    pres_ratio = float(np.sum(P_main[(freqs >= 1000) & (freqs < 4000)]) / P_tot)
    air_ratio = float(np.sum(P_main[freqs >= 4000]) / P_tot)

    rms_peak = float(np.sqrt(np.mean(y[:i_ear] ** 2))) + 1e-9
    sustain_weight = float(np.clip(rms_lat / (0.12 * rms_peak), 0.0, 1.0))

    w_lat = np.sum(S[:, f_ear:f_lat] ** 2, axis=0)
    if f_lat > f_ear and float(np.sum(w_lat)) > 1e-5 and sustain_weight > 0.05:
        w_lat_n = w_lat / np.sum(w_lat)
        cent_late = float(np.sum(cent[f_ear:f_lat] * w_lat_n))
        delta_centroid = sustain_weight * abs(cent_late - cent_early) / (cent_early + 200.0)
        delta_mfcc = sustain_weight * float(np.linalg.norm(mfcc_late[1:] - mfcc_early[1:]))
    else:
        delta_centroid = 0.0
        delta_mfcc = 0.0

    rms_sus = rms[int(0.150 * SR / hop) : int(2.000 * SR / hop)]
    active_mask = rms_sus > (0.08 * rms_max)
    if int(np.sum(active_mask)) > 8:
        act = rms_sus[active_mask]
        t_x = np.linspace(0.0, 1.0, len(act))
        slope, intercept = np.polyfit(t_x, act, 1)
        resid = act - (slope * t_x + intercept)
        amp_mod = sustain_weight * float(np.std(resid) / (np.mean(act) + 1e-6))
    else:
        amp_mod = 0.0

    S_norm = S / (np.linalg.norm(S, axis=0, keepdims=True) + 1e-9)
    frame_e = np.sqrt(np.mean(S ** 2, axis=0))
    e_thresh = 0.08 * (float(np.max(frame_e)) + 1e-9)
    sus_e = frame_e[f_att:f_lat]
    if f_lat > f_att + 4 and int(np.sum(sus_e > e_thresh)) > 4:
        flux_all = np.sqrt(np.sum(np.diff(S_norm[:, f_att:f_lat], axis=1) ** 2, axis=0))
        valid_f = (sus_e[:-1] > e_thresh) & (sus_e[1:] > e_thresh)
        spec_flux = sustain_weight * (float(np.mean(flux_all[valid_f])) if np.any(valid_f) else 0.0)
    else:
        spec_flux = 0.0

    stereo_width = float(np.sqrt(np.mean(side[:i_lat] ** 2)) / (np.sqrt(np.mean(mono[:i_lat] ** 2)) + 1e-9))

    w_att = np.sum(S[:, :f_att] ** 2, axis=0) + 1e-9
    w_att = w_att / np.sum(w_att)
    cent_att = float(np.sum(cent[:f_att] * w_att))
    bw_att = float(np.sum(bw[:f_att] * w_att))
    roll_att = float(np.sum(roll[:f_att] * w_att))
    flat_att = float(np.sum(flat[:f_att] * w_att))
    zcr_att = float(np.sum(zcr[:f_att] * w_att))

    timbre_vec = np.concatenate([
        mfcc_early[1:],
        [
            np.log10(cent_early + 50.0), np.log10(bw_early + 50.0),
            np.log10(roll_early + 50.0), np.log10(flat_early + 1e-5),
            zcr_early, sub_ratio, mid_ratio, pres_ratio, air_ratio, stereo_width,
        ],
    ]).astype(np.float32)

    attack_vec = np.concatenate([
        mfcc_att[1:14],
        [
            log_attack, attack_sharpness, early_to_att,
            np.log10(cent_att + 50.0), np.log10(bw_att + 50.0),
            np.log10(roll_att + 50.0), np.log10(flat_att + 1e-5), zcr_att,
        ],
    ]).astype(np.float32)

    sustain_vec = np.concatenate([
        mfcc_early[1:14],
        mfcc_late[1:14],
        [
            sustain_ratio, release_tail,
            np.log10(cent_early + 50.0), np.log10(roll_early + 50.0), np.log10(flat_early + 1e-5),
            sub_ratio, mid_ratio, pres_ratio, air_ratio,
            delta_centroid, delta_mfcc, amp_mod, spec_flux, stereo_width,
        ],
    ]).astype(np.float32)

    full_vec = np.concatenate([
        timbre_vec,
        mfcc_att[1:10],
        mfcc_late[1:10],
        [
            log_attack, sustain_ratio, early_to_att, release_tail,
            attack_sharpness, delta_centroid, delta_mfcc, amp_mod, spec_flux,
        ],
    ]).astype(np.float32)

    musical = (
        log_attack, sustain_ratio, early_to_att, release_tail, attack_sharpness,
        float(np.log10(cent_early + 50.0)), float(np.log10(roll_early + 50.0)),
        pres_ratio + air_ratio, sub_ratio,
        float(np.log10(flat_early + 1e-5)), float(np.log10(bw_early + 50.0)), zcr_early,
        delta_centroid, delta_mfcc, amp_mod, spec_flux, stereo_width,
    )
    return timbre_vec, full_vec, musical, attack_vec, sustain_vec


def _process_chunk(items):
    engine = _W["engine"]
    sg = _W["sg"]
    def_raw = _W["def_raw"]
    st_path = _W["st_path"]
    out = []
    for item in items:
        try:
            fxp = Path(item["fxp_path"]).read_bytes()
            i = fxp.find(b"sub3")
            if i < 0:
                continue
            st = set_component(def_raw, fxp[i:])
            Path(st_path).write_bytes(st)
            sg.load_state(st_path)
            sg.clear_midi()
            sg.add_midi_note(60, 100, 0.02, 1.8)
            engine.render(3.02)
            aud = engine.get_audio()
            mono = 0.5 * (aud[0] + aud[1])
            side = 0.5 * (aud[0] - aud[1])
            feats = _extract_features(mono, side)
            if feats is None:
                continue
            timbre_vec, full_vec, musical, attack_vec, sustain_vec = feats
            out.append((
                item["idx"], item["name"], item["category"], item["osc_path"],
                item["hash"], item["license"],
                timbre_vec, full_vec, musical, attack_vec, sustain_vec,
            ))
        except Exception:
            continue
    return out


def uniformize_cols(X):
    out = np.zeros_like(X, dtype=np.float64)
    n = X.shape[0]
    denom = max(1, n - 1)
    for j in range(X.shape[1]):
        out[:, j] = (rankdata(X[:, j], method="average") - 1.0) / denom
    return out


def zscore(arr):
    arr = np.asarray(arr, dtype=np.float64)
    s = np.std(arr)
    return (arr - np.mean(arr)) / (s if s > 1e-9 else 1.0)


def main():
    BANKS_DIR.mkdir(parents=True, exist_ok=True)
    print("Collecting Surge XT .fxp patches...", flush=True)
    items = collect_surge_patches()
    total = len(items)

    workers = min(10, os.cpu_count() or 8)
    chunk_size = 32
    chunks = [items[i : i + chunk_size] for i in range(0, total, chunk_size)]

    print(f"Rendering + extracting {total:,} Surge XT patches across {workers} cores...", flush=True)
    t0 = time.time()
    all_rows = []
    done = 0
    with mp.Pool(processes=workers, initializer=_worker_init) as pool:
        for res in pool.imap_unordered(_process_chunk, chunks):
            all_rows.extend(res)
            done += chunk_size
            if done % 256 < chunk_size or done >= total:
                elapsed = time.time() - t0
                rate = min(done, total) / max(elapsed, 0.1)
                print(f"  Progress: {min(done, total):,}/{total:,} ({len(all_rows):,} non-silent) in {elapsed:.1f}s ({rate:.1f} patches/s)", flush=True)

    t_render = time.time() - t0
    all_rows.sort(key=lambda r: r[0])
    n = len(all_rows)
    print(f"\nCompleted Surge XT render + 3-slice DSP for {n:,}/{total:,} non-silent patches in {t_render:.1f}s!", flush=True)

    X_timbre = np.nan_to_num(np.vstack([r[6] for r in all_rows]), nan=0.0, posinf=0.0, neginf=0.0)
    X_full = np.nan_to_num(np.vstack([r[7] for r in all_rows]), nan=0.0, posinf=0.0, neginf=0.0)
    M = np.array([r[8] for r in all_rows], dtype=np.float64)
    X_attack = np.nan_to_num(np.vstack([r[9] for r in all_rows]), nan=0.0, posinf=0.0, neginf=0.0)
    X_sustain = np.nan_to_num(np.vstack([r[10] for r in all_rows]), nan=0.0, posinf=0.0, neginf=0.0)

    t0 = time.time()
    env_ax = 1.2 * zscore(M[:, 0]) + 1.0 * zscore(M[:, 1]) + 0.8 * zscore(M[:, 2]) + 0.5 * zscore(M[:, 3]) - 0.7 * zscore(M[:, 4])
    bri_ax = 1.2 * zscore(M[:, 5]) + 1.0 * zscore(M[:, 6]) + 0.8 * zscore(M[:, 7]) - 0.6 * zscore(M[:, 8])
    chr_ax = 1.2 * zscore(M[:, 9]) + 0.9 * zscore(M[:, 10]) + 0.8 * zscore(M[:, 11])
    mov_ax = 1.1 * zscore(M[:, 14]) + 1.0 * zscore(M[:, 15]) + 0.9 * zscore(M[:, 12]) + 0.8 * zscore(M[:, 13]) + 0.4 * zscore(M[:, 16])
    coords_musical = uniformize_cols(np.column_stack([env_ax, bri_ax, chr_ax, mov_ax]))
    t_b = time.time() - t0

    n_nbrs = min(15, max(5, n - 2))

    t0 = time.time()
    emb4 = umap.UMAP(n_components=4, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine", random_state=42, low_memory=True).fit_transform(StandardScaler().fit_transform(X_full))
    coords_umap4 = uniformize_cols(emb4)
    t_a = time.time() - t0

    t0 = time.time()
    emb2 = umap.UMAP(n_components=2, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine", random_state=42, low_memory=True).fit_transform(StandardScaler().fit_transform(X_timbre))
    t2_u = uniformize_cols(emb2)
    coords_hybrid = np.column_stack([t2_u[:, 0], t2_u[:, 1], coords_musical[:, 0], coords_musical[:, 3]])
    t_c = time.time() - t0

    t0 = time.time()
    emb_att = umap.UMAP(n_components=2, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine", random_state=42, low_memory=True).fit_transform(StandardScaler().fit_transform(X_attack))
    emb_sus = umap.UMAP(n_components=2, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine", random_state=42, low_memory=True).fit_transform(StandardScaler().fit_transform(X_sustain))
    coords_attsus = np.column_stack([uniformize_cols(emb_att), uniformize_cols(emb_sus)])
    t_d = time.time() - t0

    def r4(mat):
        return [[round(float(v), 4) for v in row] for row in mat]

    out_doc = {
        "class_name": "PluginDevice",
        "device_name_match": "Surge XT",
        "recall_mode": "surge_osc",
        "osc_port": 53280,
        "bank_label": "Surge XT All",
        "preset_count": n,
        "param_names": [],
        "discrete": [],
        "timings_sec": {
            "render_and_features": round(t_render, 2),
            "mode_a_umap4d": round(t_a, 3),
            "mode_b_musical4d": round(t_b, 4),
            "mode_c_hybrid2p2": round(t_c, 3),
            "mode_d_attsus": round(t_d, 3),
        },
        "modes": {
            "umap4d": {"label": "UMAP 4D", "axes": ["Dim 1", "Dim 2", "Dim 3", "Dim 4"], "coords": r4(coords_umap4)},
            "musical4d": {"label": "Musical 4D", "axes": ["Env", "Bright", "Char", "Move"], "coords": r4(coords_musical)},
            "hybrid2p2": {"label": "Hybrid 2+2", "axes": ["Timb X", "Timb Y", "Env", "Move"], "coords": r4(coords_hybrid)},
            "attsus": {"label": "Att / Sus", "axes": ["Att X", "Att Y", "Sus X", "Sus Y"], "coords": r4(coords_attsus)},
        },
        "presets": [
            {"name": r[1], "category": r[2], "path": r[3], "hash": r[4], "license": r[5]}
            for r in all_rows
        ],
    }

    out_path = BANKS_DIR / "SurgeXT_All_tonemap.json"
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(out_doc, f, separators=(",", ":"))
    sz_mb = out_path.stat().st_size / (1024.0 * 1024.0)
    print(f"[Surge XT All] {n:,} patches -> {out_path.name} ({sz_mb:.2f} MB) | UMAP4D={t_a:.2f}s, Musical={t_b:.4f}s, Hybrid={t_c:.2f}s, AttSus={t_d:.2f}s", flush=True)
    print("SURGE XT TONE MAP BUILT SUCCESSFULLY!", flush=True)


if __name__ == "__main__":
    mp.freeze_support()
    main()
