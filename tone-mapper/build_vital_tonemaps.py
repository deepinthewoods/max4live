"""Headless multi-core Vital VST3 renderer + 3-slice DSP extractor + 4D tone-mapper.

Auto-discovers Vital.vst3 (in C:\Vst\ or C:\Program Files\Common Files\VST3\), renders all
deduplicated .vital presets listed in tone-mapper/vital/manifest.json via DawDreamer using
JUCE VC2! VST3 state injection (credited to hyu-man/headless-presets, MIT), and builds:
  1. tone-mapper/banks/Vital_All_tonemap.json      (all non-silent unique presets)
  2. tone-mapper/banks/Vital_Open_CC0_GPL_tonemap.json (strictly CC0-1.0 + GPL-3.0 bank)

Install Vital first (free Basic tier at https://vital.audio -> VitalInstaller.exe, copying
Vital.vst3 to C:\Vst\Vital.vst3 for Ableton Live), then run:
    uv run --python 3.12 --with dawdreamer --with numpy --with scipy --with librosa --with scikit-learn --with umap-learn python -u build_vital_tonemaps.py
"""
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
from scipy.stats import rankdata
from sklearn.preprocessing import StandardScaler
import librosa
import umap

BASE_DIR = Path(r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper")
VITAL_DIR = BASE_DIR / "vital"
UNIQ_DIR = VITAL_DIR / "unique_vital"
MANIFEST_PATH = VITAL_DIR / "manifest.json"
BANKS_DIR = BASE_DIR / "banks"

SR = 44100
BLK = 512
ALPHABET = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"
_IDX = {c: i for i, c in enumerate(ALPHABET)}


def find_vital_vst3():
    candidates = [
        Path(r"C:\Vst\Vital.vst3"),
        Path(r"C:\Vst\Vital\Vital.vst3"),
        Path(r"C:\Program Files\Common Files\VST3\Vital.vst3"),
        Path(r"C:\Vst\Vitalium.vst3"),
        Path(r"C:\Program Files\Common Files\VST3\Vitalium.vst3"),
    ]
    for p in candidates:
        if p.exists():
            return str(p)
    return None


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
    lut = np.frombuffer(ALPHABET.encode("ascii"), dtype=np.uint8)
    return f"{n}." + lut[vals].tobytes().decode("ascii")


def split_state(raw: bytes):
    sz = struct.unpack("<I", raw[4:8])[0]
    return raw[8 : 8 + sz].decode("utf-8"), raw[8 + sz :]


def get_component(raw: bytes) -> bytes:
    xml, _ = split_state(raw)
    m = re.search(r"<IComponent>([^<]*)</IComponent>", xml)
    return juce_decode(m.group(1))


def set_component(raw: bytes, data: bytes) -> bytes:
    xml, tail = split_state(raw)
    enc = juce_encode(data)
    xml = re.sub(r"<IComponent>[^<]*</IComponent>", "<IComponent>" + enc + "</IComponent>", xml)
    xml = re.sub(r"<IEditController>[^<]*</IEditController>", "<IEditController>" + enc + "</IEditController>", xml)
    body = xml.encode("utf-8")
    return b"VC2!" + struct.pack("<I", len(body)) + body + tail


def make_vital_inner(default_inner: bytes, preset_bytes: bytes) -> bytes:
    if not (default_inner[:4] == b"VstW" and default_inner[16:20] == b"CcnK" and default_inner[24:28] == b"FBCh"):
        raise ValueError("Unexpected Vital VST3 state layout")
    new = bytearray(default_inner[:176]) + preset_bytes
    new[172:176] = struct.pack(">I", len(preset_bytes))
    new[20:24] = struct.pack(">I", len(new) - 24)
    return bytes(new)


_W = {}


def _worker_init(vst3_path):
    import dawdreamer as daw
    engine = daw.RenderEngine(SR, BLK)
    vt = engine.make_plugin_processor("vital", vst3_path)
    tmp_dir = tempfile.mkdtemp(prefix="vital_tm_")
    def_path = os.path.join(tmp_dir, "default.bin")
    st_path = os.path.join(tmp_dir, "state.bin")
    vt.save_state(def_path)
    def_raw = Path(def_path).read_bytes()
    def_inner = get_component(def_raw)
    engine.load_graph([(vt, [])])
    _W["engine"] = engine
    _W["vt"] = vt
    _W["def_raw"] = def_raw
    _W["def_inner"] = def_inner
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
    vt = _W["vt"]
    def_raw = _W["def_raw"]
    def_inner = _W["def_inner"]
    st_path = _W["st_path"]
    out = []
    for item in items:
        try:
            raw_preset = (UNIQ_DIR / item["file"]).read_bytes()
            new_inner = make_vital_inner(def_inner, raw_preset)
            st = set_component(def_raw, new_inner)
            Path(st_path).write_bytes(st)
            vt.load_state(st_path)
            vt.clear_midi()
            vt.add_midi_note(60, 100, 0.02, 1.8)
            engine.render(3.02)
            aud = engine.get_audio()
            mono = 0.5 * (aud[0] + aud[1])
            side = 0.5 * (aud[0] - aud[1])
            feats = _extract_features(mono, side)
            if feats is None:
                continue
            timbre_vec, full_vec, musical, attack_vec, sustain_vec = feats
            out.append((
                item["idx"], item["name"], item["category"], item["hash"], item["license"],
                str(UNIQ_DIR / item["file"]),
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


def build_and_save(label, filename, rows, render_sec=0.0):
    n = len(rows)
    if n < 5:
        return
    X_timbre = np.nan_to_num(np.vstack([r[6] for r in rows]), nan=0.0, posinf=0.0, neginf=0.0)
    X_full = np.nan_to_num(np.vstack([r[7] for r in rows]), nan=0.0, posinf=0.0, neginf=0.0)
    M = np.array([r[8] for r in rows], dtype=np.float64)
    X_attack = np.nan_to_num(np.vstack([r[9] for r in rows]), nan=0.0, posinf=0.0, neginf=0.0)
    X_sustain = np.nan_to_num(np.vstack([r[10] for r in rows]), nan=0.0, posinf=0.0, neginf=0.0)

    env_ax = 1.2 * zscore(M[:, 0]) + 1.0 * zscore(M[:, 1]) + 0.8 * zscore(M[:, 2]) + 0.5 * zscore(M[:, 3]) - 0.7 * zscore(M[:, 4])
    bri_ax = 1.2 * zscore(M[:, 5]) + 1.0 * zscore(M[:, 6]) + 0.8 * zscore(M[:, 7]) - 0.6 * zscore(M[:, 8])
    chr_ax = 1.2 * zscore(M[:, 9]) + 0.9 * zscore(M[:, 10]) + 0.8 * zscore(M[:, 11])
    mov_ax = 1.1 * zscore(M[:, 14]) + 1.0 * zscore(M[:, 15]) + 0.9 * zscore(M[:, 12]) + 0.8 * zscore(M[:, 13]) + 0.4 * zscore(M[:, 16])
    coords_musical = uniformize_cols(np.column_stack([env_ax, bri_ax, chr_ax, mov_ax]))

    n_nbrs = min(15, max(5, n - 2))
    coords_umap4 = uniformize_cols(umap.UMAP(n_components=4, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine", random_state=42, low_memory=True).fit_transform(StandardScaler().fit_transform(X_full)))
    t2_u = uniformize_cols(umap.UMAP(n_components=2, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine", random_state=42, low_memory=True).fit_transform(StandardScaler().fit_transform(X_timbre)))
    coords_hybrid = np.column_stack([t2_u[:, 0], t2_u[:, 1], coords_musical[:, 0], coords_musical[:, 3]])
    att_u = uniformize_cols(umap.UMAP(n_components=2, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine", random_state=42, low_memory=True).fit_transform(StandardScaler().fit_transform(X_attack)))
    sus_u = uniformize_cols(umap.UMAP(n_components=2, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine", random_state=42, low_memory=True).fit_transform(StandardScaler().fit_transform(X_sustain)))
    coords_attsus = np.column_stack([att_u, sus_u])

    def r4(mat):
        return [[round(float(v), 4) for v in row] for row in mat]

    out_doc = {
        "class_name": "PluginDevice",
        "device_name_match": "Vital",
        "recall_mode": "vital_index",
        "bank_label": label,
        "preset_count": n,
        "param_names": [],
        "discrete": [],
        "modes": {
            "umap4d": {"label": "UMAP 4D", "axes": ["Dim 1", "Dim 2", "Dim 3", "Dim 4"], "coords": r4(coords_umap4)},
            "musical4d": {"label": "Musical 4D", "axes": ["Env", "Bright", "Char", "Move"], "coords": r4(coords_musical)},
            "hybrid2p2": {"label": "Hybrid 2+2", "axes": ["Timb X", "Timb Y", "Env", "Move"], "coords": r4(coords_hybrid)},
            "attsus": {"label": "Att / Sus", "axes": ["Att X", "Att Y", "Sus X", "Sus Y"], "coords": r4(coords_attsus)},
        },
        "presets": [
            {"name": r[1], "category": r[2], "hash": r[3], "license": r[4], "file": r[5]}
            for r in rows
        ],
    }
    out_path = BANKS_DIR / filename
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(out_doc, f, separators=(",", ":"))
    print(f"[{label}] {n:,} presets -> {filename} ({out_path.stat().st_size/1048576:.2f} MB)", flush=True)


def main():
    vst3 = find_vital_vst3()
    if not vst3:
        print("Vital.vst3 not found! Install Vital (free at https://vital.audio) and copy Vital.vst3 into C:\\Vst\\Vital.vst3, then re-run.")
        sys.exit(1)
    manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))["presets"]
    total = len(manifest)
    workers = min(10, os.cpu_count() or 8)
    chunks = [manifest[i : i + 32] for i in range(0, total, 32)]
    print(f"Found {vst3}. Rendering {total:,} Vital presets across {workers} cores...", flush=True)
    t0 = time.time()
    all_rows = []
    done = 0
    with mp.Pool(processes=workers, initializer=_worker_init, initargs=(vst3,)) as pool:
        for res in pool.imap_unordered(_process_chunk, chunks):
            all_rows.extend(res)
            done += 32
            if done % 256 < 32 or done >= total:
                elapsed = time.time() - t0
                print(f"  Progress: {min(done, total):,}/{total:,} ({len(all_rows):,} non-silent) in {elapsed:.1f}s", flush=True)
    all_rows.sort(key=lambda r: r[0])
    build_and_save("Vital All", "Vital_All_tonemap.json", all_rows, time.time() - t0)
    open_rows = [r for r in all_rows if r[4] in ("CC0-1.0", "GPL-3.0")]
    build_and_save("Vital Open CC0+GPL", "Vital_Open_CC0_GPL_tonemap.json", open_rows, 0.0)


if __name__ == "__main__":
    mp.freeze_support()
    main()
