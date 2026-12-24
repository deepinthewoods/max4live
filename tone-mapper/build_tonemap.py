"""Extract 3-slice perceptual DSP features (v2: HPSS, spectral contrast, decay half-life,
perceptually block-balanced weights) from rendered Operator WAVs, build all 4 4D tone-mapping
modes (UMAP 4D SoftBlend50, Musical 4D HPSS, Residualized Hybrid 2+2 OT-2D, Att/Sus 2D+2D),
benchmark every stage, and write:
    tone-mapper/banks/Operator_tonemap.json

Run via uv:
    uv run --python 3.12 --with numpy --with scipy --with librosa --with scikit-learn --with umap-learn python build_tonemap.py
"""
import concurrent.futures
import json
import os
import time
import wave
import numpy as np
from scipy.optimize import linear_sum_assignment
from scipy.spatial.distance import cdist
from scipy.stats import rankdata, qmc
from sklearn.decomposition import PCA
from sklearn.preprocessing import StandardScaler
import librosa
import umap

BASE_DIR = r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper"
AUDIO_DIR = os.path.join(BASE_DIR, "audio", "Operator")
RAW_JSON = os.path.join(BASE_DIR, "banks", "Operator_raw.json")
OUT_JSON = os.path.join(BASE_DIR, "banks", "Operator_tonemap.json")


def read_wav_stereo(path):
    with wave.open(path, "rb") as wf:
        sr = wf.getframerate()
        ch = wf.getnchannels()
        sw = wf.getsampwidth()
        frames = wf.getnframes()
        raw = wf.readframes(frames)
    if sw == 2:
        arr = np.frombuffer(raw, dtype=np.int16).astype(np.float32) / 32768.0
    elif sw == 3:
        b = np.frombuffer(raw, dtype=np.uint8).reshape(-1, 3)
        ints = (b[:, 0].astype(np.int32) | (b[:, 1].astype(np.int32) << 8) | (b[:, 2].astype(np.int32) << 16))
        ints = np.where(ints >= 0x800000, ints - 0x1000000, ints)
        arr = ints.astype(np.float32) / 8388608.0
    else:
        arr = np.frombuffer(raw, dtype=np.float32)
    if ch == 2:
        stereo = arr.reshape(-1, 2)
        mono = 0.5 * (stereo[:, 0] + stereo[:, 1])
        side = 0.5 * (stereo[:, 0] - stereo[:, 1])
    else:
        mono = arr
        side = np.zeros_like(mono)
    return mono, side, sr


def extract_features_v2(mono, side, sr=44100):
    """Perceptually balanced v2 3-slice DSP extractor (shared across Operator & UJAM)."""
    peak = float(np.max(np.abs(mono))) + 1e-9
    is_silent = peak < 5e-4 or not np.isfinite(peak)
    y = np.nan_to_num(mono / peak if not is_silent else mono, nan=0.0, posinf=0.0, neginf=0.0)

    n = len(y)
    i_att = min(n, int(0.150 * sr))
    i_ear = min(n, int(0.800 * sr))
    i_lat = min(n, int(2.000 * sr))

    hop = 256
    rms = librosa.feature.rms(y=y, frame_length=1024, hop_length=hop)[0]
    times = librosa.frames_to_time(np.arange(len(rms)), sr=sr, hop_length=hop)
    rms_max = float(np.max(rms)) + 1e-9
    idx_10 = int(np.argmax(rms >= 0.10 * rms_max))
    idx_90 = int(np.argmax(rms >= 0.90 * rms_max))
    attack_time = max(0.002, float(times[max(idx_90, idx_10)] - times[idx_10]))
    log_attack = float(np.log10(attack_time + 1e-3))

    # Decay half-life (peak -> 30% RMS)
    idx_pk = int(np.argmax(rms))
    after_pk = rms[idx_pk:]
    below_30 = np.where(after_pk <= 0.30 * rms_max)[0]
    if len(below_30) > 0:
        decay_t = max(0.005, float(times[min(len(times) - 1, idx_pk + int(below_30[0]))] - times[idx_pk]))
    else:
        decay_t = 2.5
    log_decay = float(np.log10(decay_t + 1e-3))

    rms_att = float(np.sqrt(np.mean(y[:i_att] ** 2))) + 1e-9
    rms_ear = float(np.sqrt(np.mean(y[i_att:i_ear] ** 2))) + 1e-9
    rms_lat = float(np.sqrt(np.mean(y[i_ear:i_lat] ** 2))) + 1e-9
    rms_rel = float(np.sqrt(np.mean(y[i_lat:] ** 2))) + 1e-9 if i_lat < n else 1e-9

    sustain_ratio = float(np.clip(rms_lat / rms_ear, 0.0, 4.0))
    early_to_att = float(np.clip(rms_ear / rms_att, 0.0, 6.0))
    release_tail = float(np.clip(rms_rel / (rms_ear + rms_lat), 0.0, 2.0))
    attack_sharpness = float(np.log1p(np.clip(rms_att / (rms_ear + 1e-9), 0.0, 20.0)))

    y_body = y[:i_lat]
    S = np.abs(librosa.stft(y_body, n_fft=2048, hop_length=512)) + 1e-9
    freqs = librosa.fft_frequencies(sr=sr, n_fft=2048)

    f_att = max(1, int(0.150 * sr / 512))
    f_ear = max(f_att + 1, int(0.800 * sr / 512))
    f_lat = S.shape[1]

    cent = librosa.feature.spectral_centroid(S=S, sr=sr)[0]
    bw = librosa.feature.spectral_bandwidth(S=S, sr=sr)[0]
    roll = librosa.feature.spectral_rolloff(S=S, sr=sr, roll_percent=0.85)[0]
    flat = librosa.feature.spectral_flatness(S=S)[0]
    zcr = librosa.feature.zero_crossing_rate(y=y_body, frame_length=2048, hop_length=512)[0]
    mfcc = librosa.feature.mfcc(S=librosa.power_to_db(S ** 2), sr=sr, n_mfcc=20)
    contrast = librosa.feature.spectral_contrast(S=S, sr=sr, n_bands=6)

    # HPSS harmonic-vs-percussive/noise ratio
    S_harm, S_perc = librosa.decompose.hpss(S, margin=1.5)
    e_harm = float(np.sum(S_harm ** 2))
    e_perc = float(np.sum(S_perc ** 2))
    harm_ratio = e_harm / (e_harm + e_perc + 1e-9)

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
    contrast_early = np.sum(contrast[:, sl_main] * w_main[None, :], axis=1)
    mfcc_att = np.mean(mfcc[:, :f_att], axis=1)
    mfcc_late = np.mean(mfcc[:, f_ear:f_lat], axis=1) if f_lat > f_ear else mfcc_early

    oct_cent = float(np.log2(cent_early + 40.0))
    oct_roll = float(np.log2(roll_early + 40.0))
    mean_contrast = float(np.mean(contrast_early[1:6]))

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
        delta_mfcc = sustain_weight * float(np.linalg.norm(mfcc_late[1:13] - mfcc_early[1:13]))
    else:
        delta_centroid = 0.0
        delta_mfcc = 0.0

    rms_sus = rms[int(0.150 * sr / hop):int(2.000 * sr / hop)]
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

    # Block 1: Core Timbre (liftered MFCC 1..12 + 7 spectral contrast + octave brightness + HPSS + bands)
    timbre_vec = np.concatenate([
        mfcc_early[1:13],
        contrast_early,
        [oct_cent, oct_roll, np.log10(bw_early + 50.0), np.log10(flat_early + 1e-5),
         harm_ratio, sub_ratio, mid_ratio, pres_ratio, air_ratio, stereo_width],
    ]).astype(np.float32)

    # Block 2: Envelope
    env_vec = np.array([
        log_attack, log_decay, sustain_ratio, early_to_att, release_tail, attack_sharpness,
    ], dtype=np.float32)

    # Block 3: Attack-only vector (0..150ms transient shape + spectral color)
    attack_vec = np.concatenate([
        mfcc_att[1:13],
        [log_attack, attack_sharpness, early_to_att,
         np.log2(cent_att + 40.0), np.log10(bw_att + 50.0),
         np.log2(roll_att + 40.0), np.log10(flat_att + 1e-5), zcr_att],
    ]).astype(np.float32)

    # Block 4: Sustain & evolution vector
    sustain_vec = np.concatenate([
        mfcc_early[1:13],
        mfcc_late[1:13],
        contrast_early,
        [log_decay, sustain_ratio, release_tail, oct_cent, oct_roll,
         np.log10(flat_early + 1e-5), harm_ratio,
         sub_ratio, mid_ratio, pres_ratio, air_ratio,
         delta_centroid, delta_mfcc, amp_mod, spec_flux, stereo_width],
    ]).astype(np.float32)

    # Block 5: Movement
    move_vec = np.array([delta_centroid, delta_mfcc, amp_mod, spec_flux, stereo_width], dtype=np.float32)

    musical_raw = {
        "log_attack": log_attack,
        "log_decay": log_decay,
        "sustain_ratio": sustain_ratio,
        "early_to_att": early_to_att,
        "release_tail": release_tail,
        "attack_sharpness": attack_sharpness,
        "oct_cent": oct_cent,
        "oct_roll": oct_roll,
        "high_ratio": pres_ratio + air_ratio,
        "sub_ratio": sub_ratio,
        "log_flat": float(np.log10(flat_early + 1e-5)),
        "log_bw": float(np.log10(bw_early + 50.0)),
        "harm_ratio": harm_ratio,
        "mean_contrast": mean_contrast,
        "delta_centroid": delta_centroid,
        "delta_mfcc": delta_mfcc,
        "amp_mod": amp_mod,
        "spec_flux": spec_flux,
        "stereo_width": stereo_width,
        "is_silent": is_silent,
    }
    return timbre_vec, env_vec, attack_vec, sustain_vec, move_vec, musical_raw


def extract_one(preset):
    wav_path = os.path.join(AUDIO_DIR, preset["wav"])
    mono, side, sr = read_wav_stereo(wav_path)
    return (preset["index"],) + extract_features_v2(mono, side, sr)


def uniformize_cols(X):
    out = np.zeros_like(X, dtype=np.float64)
    n = X.shape[0]
    denom = max(1, n - 1)
    for j in range(X.shape[1]):
        out[:, j] = (rankdata(X[:, j], method="average") - 1.0) / denom
    return out


def pca_soft_blend(X, alpha=0.5):
    """PCA-aligned 50% Rank + 50% Robust MinMax (winning UMAP 4D layout from experiments)."""
    Xp = PCA(n_components=X.shape[1], random_state=42).fit_transform(X)
    mm = np.zeros_like(Xp, dtype=np.float64)
    for j in range(Xp.shape[1]):
        p_lo, p_hi = np.percentile(Xp[:, j], [1.0, 99.0])
        mm[:, j] = np.clip((Xp[:, j] - p_lo) / max(1e-9, p_hi - p_lo), 0.0, 1.0)
    rk = uniformize_cols(Xp)
    return alpha * rk + (1.0 - alpha) * mm


def ot_sobol_2d(X):
    """2D Optimal Transport onto a quasi-uniform Sobol lattice (winning 2D layout for N<=1500)."""
    n, d = X.shape
    Xp = PCA(n_components=d, random_state=42).fit_transform(X)
    X0 = np.zeros_like(Xp, dtype=np.float64)
    for j in range(d):
        p_lo, p_hi = np.percentile(Xp[:, j], [1.0, 99.0])
        X0[:, j] = np.clip((Xp[:, j] - p_lo) / max(1e-9, p_hi - p_lo), 0.0, 1.0)
    if n > 1500:
        return pca_soft_blend(X, 0.5)
    sampler = qmc.Sobol(d=d, scramble=True, seed=42)
    m = int(np.ceil(np.log2(max(2, n))))
    grid = sampler.random_base2(m=m)[:n]
    cost = cdist(X0, grid, metric="sqeuclidean")
    row_ind, col_ind = linear_sum_assignment(cost)
    out = np.zeros_like(X0)
    out[row_ind] = grid[col_ind]
    return out


def block_scale(blocks, weights):
    parts = []
    for B, w in zip(blocks, weights):
        Bs = StandardScaler().fit_transform(B)
        Bs = Bs * np.sqrt(w / max(1, B.shape[1]))
        parts.append(Bs)
    return np.hstack(parts)


def zscore(arr):
    arr = np.asarray(arr, dtype=np.float64)
    s = np.std(arr)
    return (arr - np.mean(arr)) / (s if s > 1e-9 else 1.0)


def build_4_modes_v2(X_timbre, X_env, X_attack, X_sustain, X_move, M):
    """Build all 4 winning 4D maps using v2 experiment winners."""
    n = X_timbre.shape[0]
    nn = min(25, max(5, n - 1))
    nn2 = min(20, max(5, n - 1))

    # Mode B: Enhanced Musical 4D (HPSS + Spectral Contrast + Decay Half-Life)
    t0 = time.time()
    env_axis = (
        1.1 * zscore([m["log_attack"] for m in M])
        + 1.0 * zscore([m["log_decay"] for m in M])
        + 1.0 * zscore([m["sustain_ratio"] for m in M])
        + 0.6 * zscore([m["early_to_att"] for m in M])
        + 0.4 * zscore([m["release_tail"] for m in M])
        - 0.5 * zscore([m["attack_sharpness"] for m in M])
    )
    bright_axis = (
        1.2 * zscore([m["oct_cent"] for m in M])
        + 1.0 * zscore([m["oct_roll"] for m in M])
        + 0.8 * zscore([m["high_ratio"] for m in M])
        - 0.6 * zscore([m["sub_ratio"] for m in M])
    )
    char_axis = (
        -1.3 * zscore([m["harm_ratio"] for m in M])
        - 1.0 * zscore([m["mean_contrast"] for m in M])
        + 1.0 * zscore([m["log_flat"] for m in M])
        + 0.5 * zscore([m["log_bw"] for m in M])
    )
    move_axis = (
        1.1 * zscore([m["amp_mod"] for m in M])
        + 1.0 * zscore([m["spec_flux"] for m in M])
        + 0.9 * zscore([m["delta_centroid"] for m in M])
        + 0.8 * zscore([m["delta_mfcc"] for m in M])
        + 0.4 * zscore([m["stereo_width"] for m in M])
    )
    coords_musical = uniformize_cols(np.column_stack([env_axis, bright_axis, char_axis, move_axis]))
    t_b = time.time() - t0

    # Mode A: Perceptually Block-Balanced UMAP 4D + PCA Soft-Blend50
    t0 = time.time()
    X_full_bal = block_scale([X_timbre, X_env, X_attack, X_move], [0.45, 0.25, 0.15, 0.15])
    emb_4d = umap.UMAP(
        n_components=4, n_neighbors=nn, min_dist=0.25, metric="cosine", random_state=42,
    ).fit_transform(X_full_bal)
    coords_umap4d = pca_soft_blend(emb_4d, 0.5)
    t_a = time.time() - t0

    # Mode C: Hybrid 2+2 — Residualized Timbre 2D UMAP + 2D OT-Sobol + Env + Move
    t0 = time.time()
    Z_em = np.column_stack([zscore(env_axis), zscore(move_axis)])
    X_ts = StandardScaler().fit_transform(X_timbre)
    coef, _, _, _ = np.linalg.lstsq(Z_em, X_ts, rcond=None)
    X_t_resid = X_ts - Z_em @ coef
    emb_2d = umap.UMAP(
        n_components=2, n_neighbors=nn2, min_dist=0.22, metric="cosine", random_state=42,
    ).fit_transform(X_t_resid)
    timbre_2d = ot_sobol_2d(emb_2d)
    coords_hybrid = np.column_stack([timbre_2d[:, 0], timbre_2d[:, 1], coords_musical[:, 0], coords_musical[:, 3]])
    t_c = time.time() - t0

    # Mode D: Attack 2D + Sustain 2D (with 2D OT-Sobol!)
    t0 = time.time()
    emb_att = umap.UMAP(
        n_components=2, n_neighbors=nn2, min_dist=0.22, metric="cosine", random_state=42,
    ).fit_transform(StandardScaler().fit_transform(X_attack))
    emb_sus = umap.UMAP(
        n_components=2, n_neighbors=nn2, min_dist=0.22, metric="cosine", random_state=42,
    ).fit_transform(StandardScaler().fit_transform(X_sustain))
    coords_attsus = np.column_stack([ot_sobol_2d(emb_att), ot_sobol_2d(emb_sus)])
    t_d = time.time() - t0

    # Mode E: 2D UMAP (full-sound 2D plane -> OT-Sobol for N<=1500, SoftBlend50 for huge banks)
    t0 = time.time()
    emb_2d_full = umap.UMAP(
        n_components=2, n_neighbors=nn, min_dist=0.22, metric="cosine", random_state=42,
    ).fit_transform(X_full_bal)
    coords_umap2d = ot_sobol_2d(emb_2d_full)
    t_e = time.time() - t0

    # Mode F: 2D Musical (Env Pluck->Pad x Bright Dark->Bright)
    coords_mus2d = coords_musical[:, :2].copy()

    return (
        coords_umap4d, coords_musical, coords_hybrid, coords_attsus,
        {"mode_a_umap4d": round(t_a, 3), "mode_b_musical4d": round(t_b, 4),
         "mode_c_hybrid2p2": round(t_c, 3), "mode_d_attsus": round(t_d, 3),
         "mode_e_umap2d": round(t_e, 3), "coords_umap2d": coords_umap2d, "coords_mus2d": coords_mus2d},
    )


def main():
    t_total = time.time()
    with open(RAW_JSON, "r", encoding="utf-8") as f:
        raw = json.load(f)
    presets = raw["presets"]
    n = len(presets)
    print(f"Loaded {n} captured Operator presets from {RAW_JSON}")

    t0 = time.time()
    results = [None] * n
    with concurrent.futures.ThreadPoolExecutor(max_workers=min(12, os.cpu_count() or 8)) as ex:
        futs = {ex.submit(extract_one, p): i for i, p in enumerate(presets)}
        for fut in concurrent.futures.as_completed(futs):
            results[futs[fut]] = fut.result()
    t_feat = time.time() - t0
    print(f"[Timing] v2 3-slice DSP feature extraction ({n} clips): {t_feat:.2f}s")

    X_timbre = np.nan_to_num(np.vstack([r[1] for r in results]))
    X_env = np.nan_to_num(np.vstack([r[2] for r in results]))
    X_attack = np.nan_to_num(np.vstack([r[3] for r in results]))
    X_sustain = np.nan_to_num(np.vstack([r[4] for r in results]))
    X_move = np.nan_to_num(np.vstack([r[5] for r in results]))
    M = [r[6] for r in results]

    coords_umap4d, coords_musical, coords_hybrid, coords_attsus, m_timings = build_4_modes_v2(
        X_timbre, X_env, X_attack, X_sustain, X_move, M
    )
    coords_umap2d = m_timings.pop("coords_umap2d")
    coords_mus2d = m_timings.pop("coords_mus2d")
    m_timings["dsp_feature_extraction"] = round(t_feat, 3)
    m_timings["total_mapping_stage"] = round(time.time() - t_total, 3)

    # Preserve existing discrete mask if already tagged
    existing_disc = None
    if os.path.exists(OUT_JSON):
        try:
            with open(OUT_JSON, "r", encoding="utf-8") as f:
                existing_disc = json.load(f).get("discrete")
        except Exception:
            pass

    def round4(mat):
        return [[round(float(v), 4) for v in row] for row in mat]

    out_doc = {
        "class_name": "Operator",
        "preset_count": n,
        "mapping_version": "v2_perceptual_ot2d",
        "param_names": raw.get("param_names", []),
        "timings_sec": m_timings,
        "modes": {
            "umap4d": {"label": "UMAP 4D", "axes": ["Dim 1", "Dim 2", "Dim 3", "Dim 4"], "coords": round4(coords_umap4d)},
            "musical4d": {"label": "Musical 4D", "axes": ["Env", "Bright", "Char", "Move"], "coords": round4(coords_musical)},
            "hybrid2p2": {"label": "Hybrid 2+2", "axes": ["Timb X", "Timb Y", "Env", "Move"], "coords": round4(coords_hybrid)},
            "attsus": {"label": "Att / Sus", "axes": ["Att X", "Att Y", "Sus X", "Sus Y"], "coords": round4(coords_attsus)},
            "umap2d": {"label": "2D UMAP", "dims": 2, "axes": ["Map X", "Map Y", "-", "-"], "coords": round4(coords_umap2d)},
            "musical2d": {"label": "2D Env/Brt", "dims": 2, "axes": ["Env", "Bright", "-", "-"], "coords": round4(coords_mus2d)},
        },
        "presets": [
            {"name": p["name"], "category": p["category"], "values": [round(float(v), 6) for v in p["values"]]}
            for p in presets
        ],
    }
    if existing_disc:
        out_doc["discrete"] = existing_disc

    with open(OUT_JSON, "w", encoding="utf-8") as f:
        json.dump(out_doc, f)
    print(f"Wrote upgraded v2 {OUT_JSON} ({os.path.getsize(OUT_JSON)/1024:.1f} KB, {n} presets)")


if __name__ == "__main__":
    main()
