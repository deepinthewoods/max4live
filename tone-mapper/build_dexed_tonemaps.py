"""Headless multi-core Dexed VST3 renderer + 3-slice DSP extractor + 4D tone-mapper.

Merges all DX7 .syx cartridges (BlackWinny Dexed_cart_1.0, Yamaha-DX7-patch-library, and
Aquanode Soundscapes CC0-1.0), deduplicates by the 118-byte voice parameter payload, renders
every unique voice via DawDreamer + Dexed.vst3 across CPU cores directly in RAM, extracts
3-slice DSP features, tags discrete FM parameters, and builds TWO 4-mode tone-map banks:
  1. tone-mapper/banks/Dexed_All_tonemap.json          (all non-silent unique DX7 voices)
  2. tone-mapper/banks/Dexed_Aquanode_CC0_tonemap.json (100% CC0-1.0 redistributable bank)

Run via uv:
    uv run --python 3.12 --with dawdreamer --with numpy --with scipy --with librosa --with scikit-learn --with umap-learn python build_dexed_tonemaps.py
"""
import hashlib
import json
import multiprocessing as mp
import os
import time
import zipfile
from pathlib import Path
import numpy as np
from scipy.stats import rankdata
from sklearn.preprocessing import StandardScaler
import librosa
import umap

BASE_DIR = Path(r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper")
DEXED_DIR = BASE_DIR / "dexed"
BANKS_DIR = BASE_DIR / "banks"
VST3_PATH = r"C:\Vst\Dexed\Dexed.vst3"

SR = 44100
BLK = 512

# Exact 151 Dexed VST3 parameter indices controlled by a DX7 voice (verified 0/151 mismatches!)
# Global voice params: [3..13, 16..23] (19 params)
# 6 operators (OP1..OP6): 24 + (op-1)*22 + [0..21] (132 params, incl. Op switch=1.0)
VOICE_PARAM_INDICES = (
    list(range(3, 14))
    + list(range(16, 24))
    + [24 + op * 22 + k for op in range(6) for k in range(22)]
)

# Discrete / stepped FM parameters that should SNAP (not smoothly morph) when Snap Disc = On:
# Algorithm (3), Lfo Key Sync (9), Osc Key Sync (10), Lfo Waveform (11), Transpose (12),
# and for each OP1..6: Mode (+8), Frequency Coarse (+9), L Key Scale (+15), R Key Scale (+16), Op switch (+20)
DISCRETE_INDICES_SET = {3, 9, 10, 11, 12} | {
    24 + op * 22 + k for op in range(6) for k in (8, 9, 15, 16, 20)
}
VOICE_DISCRETE_FLAGS = [1 if idx in DISCRETE_INDICES_SET else 0 for idx in VOICE_PARAM_INDICES]


def extract_voices_from_syx_bytes(data):
    voices = []
    i = 0
    n = len(data)
    while i < n:
        if data[i] == 0xF0 and i + 6 < n and data[i + 1] == 0x43:
            if data[i + 3] == 0x09 and i + 4104 <= n and data[i + 4] == 0x20 and data[i + 5] == 0x00:
                payload = data[i + 6 : i + 6 + 4096]
                for v in range(32):
                    voices.append(payload[v * 128 : (v + 1) * 128])
                i += 4104
                continue
        i += 1
    if not voices and len(data) == 4096:
        for v in range(32):
            voices.append(data[v * 128 : (v + 1) * 128])
    return voices


def voice_name(v128):
    raw = bytes(b & 0x7F for b in v128[118:128])
    return "".join(chr(b) if 32 <= b < 127 else " " for b in raw).strip()


def unpack_dx7_to_values(v128):
    """Unpack 128-byte DX7 voice into ordered list matching VOICE_PARAM_INDICES."""
    d = {}
    for op_num in range(1, 7):
        syx_off = (6 - op_num) * 17
        b = v128[syx_off : syx_off + 17]
        p = 24 + (op_num - 1) * 22
        d[p + 0] = min(b[0] & 0x7F, 99) / 99.0
        d[p + 1] = min(b[4] & 0x7F, 99) / 99.0
        d[p + 2] = min(b[1] & 0x7F, 99) / 99.0
        d[p + 3] = min(b[5] & 0x7F, 99) / 99.0
        d[p + 4] = min(b[2] & 0x7F, 99) / 99.0
        d[p + 5] = min(b[6] & 0x7F, 99) / 99.0
        d[p + 6] = min(b[3] & 0x7F, 99) / 99.0
        d[p + 7] = min(b[7] & 0x7F, 99) / 99.0
        d[p + 8] = float(b[15] & 0x01)
        d[p + 9] = min((b[15] >> 1) & 0x1F, 31) / 31.0
        d[p + 10] = min(b[16] & 0x7F, 99) / 99.0
        d[p + 11] = min((b[12] >> 3) & 0x0F, 14) / 14.0
        d[p + 12] = min(b[8] & 0x7F, 99) / 99.0
        d[p + 13] = min(b[9] & 0x7F, 99) / 99.0
        d[p + 14] = min(b[10] & 0x7F, 99) / 99.0
        d[p + 15] = (b[11] & 0x03) / 3.0
        d[p + 16] = ((b[11] >> 2) & 0x03) / 3.0
        d[p + 17] = (b[12] & 0x07) / 7.0
        d[p + 18] = (b[13] & 0x03) / 3.0
        d[p + 19] = ((b[13] >> 2) & 0x07) / 7.0
        d[p + 20] = 1.0
        d[p + 21] = min(b[14] & 0x7F, 99) / 99.0

    d[16] = min(v128[102] & 0x7F, 99) / 99.0
    d[18] = min(v128[103] & 0x7F, 99) / 99.0
    d[20] = min(v128[104] & 0x7F, 99) / 99.0
    d[22] = min(v128[105] & 0x7F, 99) / 99.0
    d[17] = min(v128[106] & 0x7F, 99) / 99.0
    d[19] = min(v128[107] & 0x7F, 99) / 99.0
    d[21] = min(v128[108] & 0x7F, 99) / 99.0
    d[23] = min(v128[109] & 0x7F, 99) / 99.0
    d[3] = (v128[110] & 0x1F) / 31.0
    d[4] = (v128[111] & 0x07) / 7.0
    d[10] = float((v128[111] >> 3) & 0x01)
    d[5] = min(v128[112] & 0x7F, 99) / 99.0
    d[6] = min(v128[113] & 0x7F, 99) / 99.0
    d[7] = min(v128[114] & 0x7F, 99) / 99.0
    d[8] = min(v128[115] & 0x7F, 99) / 99.0
    d[9] = float(v128[116] & 0x01)
    d[11] = min((v128[116] >> 1) & 0x07, 5) / 5.0
    d[13] = ((v128[116] >> 4) & 0x07) / 7.0
    d[12] = min(v128[117] & 0x7F, 48) / 48.0
    return [round(d[idx], 4) for idx in VOICE_PARAM_INDICES]


def collect_unique_voices():
    """Collect and deduplicate all DX7 voices from Aquanode CC0 + BlackWinny carts."""
    sources = [
        ("aquanode_cc0", BASE_DIR / "vital/packs/aquanode-soundscapes_CC0.zip"),
        ("dexed_cart_1.0", DEXED_DIR / "packs/Dexed_cart_1.0_archiveorg.zip"),
        ("blackwinny_gh", DEXED_DIR / "packs/Yamaha-DX7-patch-library_BlackWinny.zip"),
    ]
    seen = {}
    for tag, zp in sources:
        if not zp.exists():
            continue
        added = 0
        with zipfile.ZipFile(zp, "r") as zf:
            for info in zf.infolist():
                if info.is_dir() or not info.filename.lower().endswith(".syx"):
                    continue
                try:
                    raw = zf.read(info)
                except Exception:
                    continue
                cat = Path(info.filename).stem
                for v128 in extract_voices_from_syx_bytes(raw):
                    skey = hashlib.sha256(bytes(b & 0x7F for b in v128[:118])).hexdigest()[:16]
                    if skey not in seen:
                        added += 1
                        seen[skey] = {
                            "idx": len(seen),
                            "hash": skey,
                            "name": voice_name(v128) or f"DX7_{len(seen):05d}",
                            "category": f"{tag}/{cat}",
                            "source": tag,
                            "v128": v128.hex(),
                        }
        print(f"  [{tag}] +{added:,} unique voices (running total: {len(seen):,})")
    return list(seen.values())


# --- Worker globals ---
_W = {}


def _worker_init():
    # Redirect C-level stdout inside worker to devnull so Dexed's per-param sysex printf doesn't flood logs
    devnull = os.open(os.devnull, os.O_WRONLY)
    os.dup2(devnull, 1)
    os.close(devnull)
    import dawdreamer as daw
    engine = daw.RenderEngine(SR, BLK)
    dex = engine.make_plugin_processor("dexed", VST3_PATH)
    # Fixed neutral master controls so every voice renders cleanly at unity
    dex.set_parameter(0, 1.0)  # Output = 1.0
    dex.set_parameter(1, 1.0)  # Cutoff = 1.0 (fully open)
    dex.set_parameter(2, 0.0)  # Resonance = 0.0
    dex.set_parameter(14, 0.0)  # Mono Mode = Off
    dex.set_parameter(15, 0.5)  # Master Tune = 0
    _W["engine"] = engine
    _W["dex"] = dex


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
    dex = _W["dex"]
    out = []
    # Load graph once per chunk
    engine.load_graph([(dex, [])])
    for item in items:
        v128 = bytes.fromhex(item["v128"])
        pvals = unpack_dx7_to_values(v128)
        for pidx, pval in zip(VOICE_PARAM_INDICES, pvals):
            dex.set_parameter(pidx, pval)
        dex.clear_midi()
        # Brief 10ms settle, then C3 vel=100 for 1.8s + 1.2s release = 3.01s
        dex.add_midi_note(60, 100, 0.01, 1.8)
        engine.render(3.01)
        aud = engine.get_audio()
        mono = 0.5 * (aud[0] + aud[1])
        side = 0.5 * (aud[0] - aud[1])
        feats = _extract_features(mono, side)
        if feats is None:
            continue
        timbre_vec, full_vec, musical, attack_vec, sustain_vec = feats
        out.append((
            item["idx"], item["name"], item["category"], item["source"],
            pvals, timbre_vec, full_vec, musical, attack_vec, sustain_vec, item["hash"],
        ))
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


def build_and_save_bank(label, filename, subset_rows, param_names, render_sec=0.0):
    n = len(subset_rows)
    if n < 5:
        print(f"Skipping {label}: only {n} presets")
        return None

    X_timbre = np.nan_to_num(np.vstack([r[5] for r in subset_rows]), nan=0.0, posinf=0.0, neginf=0.0)
    X_full = np.nan_to_num(np.vstack([r[6] for r in subset_rows]), nan=0.0, posinf=0.0, neginf=0.0)
    M = np.array([r[7] for r in subset_rows], dtype=np.float64)
    X_attack = np.nan_to_num(np.vstack([r[8] for r in subset_rows]), nan=0.0, posinf=0.0, neginf=0.0)
    X_sustain = np.nan_to_num(np.vstack([r[9] for r in subset_rows]), nan=0.0, posinf=0.0, neginf=0.0)

    t0 = time.time()
    env_ax = 1.2 * zscore(M[:, 0]) + 1.0 * zscore(M[:, 1]) + 0.8 * zscore(M[:, 2]) + 0.5 * zscore(M[:, 3]) - 0.7 * zscore(M[:, 4])
    bri_ax = 1.2 * zscore(M[:, 5]) + 1.0 * zscore(M[:, 6]) + 0.8 * zscore(M[:, 7]) - 0.6 * zscore(M[:, 8])
    chr_ax = 1.2 * zscore(M[:, 9]) + 0.9 * zscore(M[:, 10]) + 0.8 * zscore(M[:, 11])
    mov_ax = 1.1 * zscore(M[:, 14]) + 1.0 * zscore(M[:, 15]) + 0.9 * zscore(M[:, 12]) + 0.8 * zscore(M[:, 13]) + 0.4 * zscore(M[:, 16])
    coords_musical = uniformize_cols(np.column_stack([env_ax, bri_ax, chr_ax, mov_ax]))
    t_b = time.time() - t0

    n_nbrs = min(15, max(5, n - 2))

    t0 = time.time()
    emb4 = umap.UMAP(
        n_components=4, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine",
        random_state=42, low_memory=True,
    ).fit_transform(StandardScaler().fit_transform(X_full))
    coords_umap4 = uniformize_cols(emb4)
    t_a = time.time() - t0

    t0 = time.time()
    emb2 = umap.UMAP(
        n_components=2, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine",
        random_state=42, low_memory=True,
    ).fit_transform(StandardScaler().fit_transform(X_timbre))
    t2_u = uniformize_cols(emb2)
    coords_hybrid = np.column_stack([t2_u[:, 0], t2_u[:, 1], coords_musical[:, 0], coords_musical[:, 3]])
    t_c = time.time() - t0

    t0 = time.time()
    emb_att = umap.UMAP(
        n_components=2, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine",
        random_state=42, low_memory=True,
    ).fit_transform(StandardScaler().fit_transform(X_attack))
    emb_sus = umap.UMAP(
        n_components=2, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine",
        random_state=42, low_memory=True,
    ).fit_transform(StandardScaler().fit_transform(X_sustain))
    coords_attsus = np.column_stack([uniformize_cols(emb_att), uniformize_cols(emb_sus)])
    t_d = time.time() - t0

    def r4(mat):
        return [[round(float(v), 4) for v in row] for row in mat]

    out_doc = {
        "class_name": "PluginDevice",
        "device_name_match": "Dexed",
        "bank_label": label,
        "preset_count": n,
        "param_names": param_names,
        "discrete": VOICE_DISCRETE_FLAGS,
        "timings_sec": {
            "render_and_features": round(render_sec, 2),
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
            {"name": r[1], "category": r[2], "hash": r[10], "values": r[4]}
            for r in subset_rows
        ],
    }

    out_path = BANKS_DIR / filename
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(out_doc, f, separators=(",", ":"))
    sz_mb = out_path.stat().st_size / (1024.0 * 1024.0)
    print(f"[{label}] {n:,} presets -> {filename} ({sz_mb:.2f} MB) | UMAP4D={t_a:.2f}s, Musical={t_b:.4f}s, Hybrid={t_c:.2f}s, AttSus={t_d:.2f}s", flush=True)
    return out_path


def main():
    BANKS_DIR.mkdir(parents=True, exist_ok=True)
    print("Collecting unique DX7 voices...")
    voices = collect_unique_voices()
    total = len(voices)

    # Probe exact Dexed VST3 parameter names for VOICE_PARAM_INDICES
    import dawdreamer as daw
    eng = daw.RenderEngine(SR, BLK)
    dex = eng.make_plugin_processor("dexed", VST3_PATH)
    desc = dex.get_parameters_description()
    param_names = [desc[i]["name"] for i in VOICE_PARAM_INDICES]
    n_disc = sum(VOICE_DISCRETE_FLAGS)
    print(f"Dexed VST3 ready: {len(param_names)} voice params ({n_disc} discrete, {len(param_names)-n_disc} continuous). Rendering {total:,} unique DX7 voices...", flush=True)

    workers = min(12, os.cpu_count() or 8)
    chunk_size = 128
    chunks = [voices[i : i + chunk_size] for i in range(0, total, chunk_size)]

    t0 = time.time()
    all_rows = []
    done = 0
    with mp.Pool(processes=workers, initializer=_worker_init) as pool:
        for res in pool.imap_unordered(_process_chunk, chunks):
            all_rows.extend(res)
            done += chunk_size
            if done % 2560 < chunk_size or done >= total:
                elapsed = time.time() - t0
                rate = min(done, total) / max(elapsed, 0.1)
                print(f"  Progress: {min(done, total):,}/{total:,} ({len(all_rows):,} non-silent) in {elapsed:.1f}s ({rate:.0f} voices/s)", flush=True)

    t_render = time.time() - t0
    all_rows.sort(key=lambda r: r[0])
    print(f"\nCompleted Dexed render + 3-slice DSP for {len(all_rows):,}/{total:,} non-silent voices in {t_render:.1f}s!", flush=True)

    # Bank 1: Full Dexed DX7 Library (all packs)
    build_and_save_bank("Dexed All", "Dexed_All_tonemap.json", all_rows, param_names, render_sec=t_render)

    # Bank 2: 100% CC0-1.0 Aquanode Soundscapes Dexed pack
    aqua_rows = [r for r in all_rows if r[3] == "aquanode_cc0"]
    build_and_save_bank("Dexed Aquanode CC0", "Dexed_Aquanode_CC0_tonemap.json", aqua_rows, param_names, render_sec=0.0)

    print("\nALL DEXED TONE MAPS BUILT SUCCESSFULLY!", flush=True)


if __name__ == "__main__":
    mp.freeze_support()
    main()
