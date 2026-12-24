"""Tone Mapper Experiments: 4D Manifold Mapping & Topology-Aware Interpolation.

Part 1 — 4D Mapping Benchmark on Operator (396 real rendered WAVs):
  Compares:
    1. Baseline feature vector (current build_tonemap.py) vs Enhanced Perceptual Features
       (HPSS harmonic/percussive ratio, spectral contrast, liftered MFCCs 1-12, balanced block weights)
    2. Coordinate projection / warping methods:
       - UMAP 4D + Independent Rank-Uniformize (current baseline)
       - UMAP 4D + PCA-aligned Robust MinMax (1-99%)
       - UMAP 4D + PCA-aligned Soft-Blend (50% MinMax + 50% Rank)
       - UMAP 4D + Optimal Transport to 4D Sobol Quasi-Uniform Lattice (Jonker-Volgenant / LAP)
       - Tuned UMAP (n_neighbors=25, min_dist=0.25) + Soft-Blend / OT-4D
       - Improved Musical 4D (HPSS + spectral contrast + octave-log brightness)
       - Decorrelated Hybrid 2+2 (residualize Env & Move out of Timbre before 2D UMAP + OT-2D)
  Evaluated on 4 concrete UX metrics:
    - k-NN Perceptual Recall@10: Do neighbors in [0,1]^4 actually sound similar?
    - 1D Dial Sweep Smoothness (Mean Acoustic Jump): When you turn ONE dial while holding
      the other 3 fixed, how smooth vs jumpy are preset transitions?
    - 1D Dial Sweep Coverage: How many distinct presets do you actually traverse on a 1D sweep?
    - Hypercube Fill / Dead-Zone Rate: Fraction of random query points in [0,1]^4 whose
      nearest preset is far away (or unique presets reachable via random 4D queries).

Part 2 — Real Acoustic Interpolation Benchmark on Dexed (FM) & Synth1 (Subtractive):
  Renders 60 real midpoint interpolations each on Dexed & Synth1 via DawDreamer comparing:
    - Naive IDW (current: blend all continuous params of 4D K=4 nearest, snap discrete to #1)
    - Discrete-Compatibility-Weighted IDW (exp(-lambda * discrete_mismatch))
    - Same-Topology K-NN IDW (prefer K=4 neighbors sharing primary topology / high discrete match)
  Measures real rendered audio:
    - Midpoint Feature Error: ||feat(render(mid)) - 0.5*(feat(A)+feat(B))|| (lower = truer morph)
    - Detour / Spike Ratio: max(d(mid,A), d(mid,B)) / d(A,B) (>1.35 = screech/outlier artifact!)
    - Silence / Dead-Patch Rate (peak < 0.01) & Clipping/Explosion Rate

Run:
  uv run --python 3.12 --with dawdreamer --with numpy --with scipy --with librosa --with scikit-learn --with umap-learn python -u tone-mapper/experiments/run_experiments.py
"""
import concurrent.futures
import json
import os
import sys
import time
import wave
from pathlib import Path
import numpy as np
from scipy.optimize import linear_sum_assignment
from scipy.spatial.distance import cdist
from scipy.stats import rankdata, qmc
from sklearn.decomposition import PCA
from sklearn.preprocessing import StandardScaler
import librosa
import umap

BASE_DIR = Path(r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper")
EXP_DIR = BASE_DIR / "experiments"
AUDIO_DIR = BASE_DIR / "audio" / "Operator"
RAW_JSON = BASE_DIR / "banks" / "Operator_raw.json"
BANKS_DIR = BASE_DIR / "banks"
EXP_DIR.mkdir(parents=True, exist_ok=True)


def read_wav_stereo(path):
    with wave.open(str(path), "rb") as wf:
        sr = wf.getframerate()
        ch = wf.getnchannels()
        sw = wf.getsampwidth()
        raw = wf.readframes(wf.getnframes())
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
        return 0.5 * (stereo[:, 0] + stereo[:, 1]), 0.5 * (stereo[:, 0] - stereo[:, 1]), sr
    return arr, np.zeros_like(arr), sr


def extract_features_both(mono, side, sr=44100):
    """Extract BOTH baseline features (current pipeline) AND enhanced perceptual features
    (HPSS harmonicity, spectral contrast, liftered MFCCs 1..12, balanced perceptual blocks)."""
    peak = float(np.max(np.abs(mono))) + 1e-9
    is_silent = peak < 5e-4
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

    # Decay half-life (time from peak to 30% RMS)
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
    S_db = librosa.power_to_db(S ** 2)
    mfcc = librosa.feature.mfcc(S=S_db, sr=sr, n_mfcc=20)
    contrast = librosa.feature.spectral_contrast(S=S, sr=sr, n_bands=6)

    # Harmonic vs Percussive/Noise separation (fast median-filter HPSS on STFT magnitude!)
    S_harm, S_perc = librosa.decompose.hpss(S, margin=1.5)
    e_harm = float(np.sum(S_harm ** 2))
    e_perc = float(np.sum(S_perc ** 2))
    harm_ratio = e_harm / (e_harm + e_perc + 1e-9)  # 1.0 = pure harmonic tone, 0.0 = percussive/noise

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

    # Octave-scale spectral centroid (human pitch/timbre perception is log2!)
    oct_cent = float(np.log2(cent_early + 40.0))
    oct_roll = float(np.log2(roll_early + 40.0))
    mean_contrast = float(np.mean(contrast_early[1:6]))  # tonal peak-to-valley dB

    P_main = np.sum((S[:, sl_main] ** 2) * w_main[None, :], axis=1)
    P_tot = float(np.sum(P_main)) + 1e-9
    sub_ratio = float(np.sum(P_main[freqs < 150]) / P_tot)
    mid_ratio = float(np.sum(P_main[(freqs >= 150) & (freqs < 1000)]) / P_tot)
    pres_ratio = float(np.sum(P_main[(freqs >= 1000) & (freqs < 4000)]) / P_tot)
    air_ratio = float(np.sum(P_main[freqs >= 4000]) / P_tot)

    # Evolution / Movement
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

    # --- Baseline vectors (exact match to current build_tonemap.py) ---
    base_timbre = np.concatenate([
        mfcc_early[1:],
        [np.log10(cent_early + 50.0), np.log10(bw_early + 50.0), np.log10(roll_early + 50.0),
         np.log10(flat_early + 1e-5), zcr_early, sub_ratio, mid_ratio, pres_ratio, air_ratio, stereo_width],
    ])
    base_full = np.concatenate([
        base_timbre, mfcc_att[1:10], mfcc_late[1:10],
        [log_attack, sustain_ratio, early_to_att, release_tail, attack_sharpness,
         delta_centroid, delta_mfcc, amp_mod, spec_flux],
    ])

    # --- Enhanced Perceptual Blocks (returned separately so we can normalize & weight per block!) ---
    # Block 1: Core Timbre (liftered MFCC 1..12 + spectral contrast + octave brightness + bands + HPSS)
    enh_timbre = np.concatenate([
        mfcc_early[1:13],       # 12 core timbre MFCCs (drop noisy 13..19!)
        contrast_early,         # 7-band spectral contrast (harmonic peaks vs noise floor)
        [oct_cent, oct_roll, np.log10(bw_early + 50.0), np.log10(flat_early + 1e-5),
         harm_ratio, sub_ratio, mid_ratio, pres_ratio, air_ratio, stereo_width],
    ])
    # Block 2: Envelope (attack, decay half-life, sustain, release, sharpness)
    enh_env = np.array([log_attack, log_decay, sustain_ratio, early_to_att, release_tail, attack_sharpness])
    # Block 3: Attack Transient Color (MFCC 1..8 of attack)
    enh_att = np.concatenate([mfcc_att[1:9], [log_attack, attack_sharpness]])
    # Block 4: Evolution / Movement
    enh_move = np.array([delta_centroid, delta_mfcc, amp_mod, spec_flux, stereo_width])

    musical = {
        "log_attack": log_attack, "log_decay": log_decay, "sustain_ratio": sustain_ratio,
        "early_to_att": early_to_att, "release_tail": release_tail, "attack_sharpness": attack_sharpness,
        "oct_cent": oct_cent, "oct_roll": oct_roll, "high_ratio": pres_ratio + air_ratio,
        "sub_ratio": sub_ratio, "log_flat": float(np.log10(flat_early + 1e-5)),
        "log_bw": float(np.log10(bw_early + 50.0)), "zcr": zcr_early,
        "harm_ratio": harm_ratio, "mean_contrast": mean_contrast,
        "delta_centroid": delta_centroid, "delta_mfcc": delta_mfcc,
        "amp_mod": amp_mod, "spec_flux": spec_flux, "stereo_width": stereo_width,
        "is_silent": is_silent,
    }
    return base_timbre, base_full, enh_timbre, enh_env, enh_att, enh_move, musical


def uniformize_cols(X):
    out = np.zeros_like(X, dtype=np.float64)
    n = X.shape[0]
    denom = max(1, n - 1)
    for j in range(X.shape[1]):
        out[:, j] = (rankdata(X[:, j], method="average") - 1.0) / denom
    return out


def pca_robust_minmax(X, lo=1.0, hi=99.0):
    """Rotate embedding to principal variance axes (so D1=primary axis, D2=secondary, ...)
    then apply isotropic-friendly robust 1-99% min-max scaling to [0,1]."""
    Xp = PCA(n_components=X.shape[1], random_state=42).fit_transform(X)
    out = np.zeros_like(Xp, dtype=np.float64)
    for j in range(Xp.shape[1]):
        p_lo, p_hi = np.percentile(Xp[:, j], [lo, hi])
        span = max(1e-9, p_hi - p_lo)
        out[:, j] = np.clip((Xp[:, j] - p_lo) / span, 0.0, 1.0)
    return out


def pca_soft_blend(X, alpha=0.5):
    """PCA-aligned blend: alpha * rank_uniform + (1-alpha) * robust_minmax.
    Spreads dense clusters without shearing metric geometry!"""
    Xp = PCA(n_components=X.shape[1], random_state=42).fit_transform(X)
    mm = np.zeros_like(Xp, dtype=np.float64)
    for j in range(Xp.shape[1]):
        p_lo, p_hi = np.percentile(Xp[:, j], [1.0, 99.0])
        mm[:, j] = np.clip((Xp[:, j] - p_lo) / max(1e-9, p_hi - p_lo), 0.0, 1.0)
    rk = uniformize_cols(Xp)
    return alpha * rk + (1.0 - alpha) * mm


def ot_sobol_layout(X):
    """Optimal Transport (Linear Sum Assignment) from PCA-aligned MinMax UMAP coords
    onto a quasi-uniform 4D Sobol lattice in [0,1]^d.
    Guarantees ZERO dead zones while minimizing total squared neighborhood distortion!"""
    n, d = X.shape
    X0 = pca_robust_minmax(X)
    sampler = qmc.Sobol(d=d, scramble=True, seed=42)
    # Generate >= n points (Sobol wants power of 2, slice first n)
    m = int(np.ceil(np.log2(max(2, n))))
    grid = sampler.random_base2(m=m)[:n]
    cost = cdist(X0, grid, metric="sqeuclidean")
    row_ind, col_ind = linear_sum_assignment(cost)
    out = np.zeros_like(X0)
    out[row_ind] = grid[col_ind]
    return out


def zscore(arr):
    arr = np.asarray(arr, dtype=np.float64)
    s = np.std(arr)
    return (arr - np.mean(arr)) / (s if s > 1e-9 else 1.0)


def block_scale(blocks, weights):
    """Normalize each perceptual block to unit total variance, then scale by sqrt(weight)
    so e.g. Envelope (6 dims) isn't drowned out by MFCCs (19 dims)!"""
    parts = []
    for B, w in zip(blocks, weights):
        Bs = StandardScaler().fit_transform(B)
        # Scale by 1 / sqrt(n_dims) so total expected squared norm of block == 1.0, then * sqrt(w)
        Bs = Bs * np.sqrt(w / max(1, B.shape[1]))
        parts.append(Bs)
    return np.hstack(parts)


def evaluate_4d_map(coords, X_ref_dist, rng_seed=123):
    """Evaluate a 4D coordinate map [N, 4] in [0,1]^4 against a ground-truth perceptual
    distance matrix X_ref_dist [N, N]."""
    n = coords.shape[0]
    rng = np.random.default_rng(rng_seed)

    # 1. k-NN Perceptual Recall@10 (higher = better neighborhood fidelity)
    D_map = cdist(coords, coords, metric="euclidean")
    np.fill_diagonal(D_map, 1e9)
    D_ref = X_ref_dist.copy()
    np.fill_diagonal(D_ref, 1e9)

    k = 10
    map_nn = np.argpartition(D_map, k, axis=1)[:, :k]
    ref_nn = np.argpartition(D_ref, k, axis=1)[:, :k]
    recalls = []
    nn1_ref_dists = []
    for i in range(n):
        recalls.append(len(set(map_nn[i]).intersection(set(ref_nn[i]))) / float(k))
        j1 = int(np.argmin(D_map[i]))
        nn1_ref_dists.append(float(D_ref[i, j1]))
    recall10 = float(np.mean(recalls))
    # Median acoustic distance to 1st neighbor in map, normalized by random pair distance
    rand_pair_d = float(np.median(X_ref_dist[np.triu_indices(n, k=1)]))
    nn1_ratio = float(np.mean(nn1_ref_dists)) / rand_pair_d  # lower = tighter neighbors

    # 2. 1D Dial Sweep Smoothness & Coverage
    # Simulate 40 realistic user sweeps: fix 3 dials randomly in [0.1, 0.9], sweep 1 dial across 64 steps
    jumps = []
    sweep_unique_counts = []
    for ax in range(4):
        for _ in range(10):
            base_pt = rng.uniform(0.1, 0.9, size=4)
            ts = np.linspace(0.0, 1.0, 64)
            pts = np.tile(base_pt, (64, 1))
            pts[:, ax] = ts
            # Nearest preset at each step
            dm = cdist(pts, coords, metric="euclidean")
            seq = np.argmin(dm, axis=1)
            sweep_unique_counts.append(len(set(seq)))
            for a, b in zip(seq[:-1], seq[1:]):
                if a != b:
                    jumps.append(float(X_ref_dist[a, b]) / rand_pair_d)
    mean_jump = float(np.mean(jumps)) if jumps else 1.0
    p90_jump = float(np.percentile(jumps, 90)) if jumps else 1.0
    mean_sweep_unique = float(np.mean(sweep_unique_counts))

    # 3. Hypercube Reachability & Uniformity (2,000 random 4D queries in [0,1]^4)
    Q = rng.uniform(0.0, 1.0, size=(2000, 4))
    Dq = cdist(Q, coords, metric="euclidean")
    min_d = np.min(Dq, axis=1)
    hits = np.argmin(Dq, axis=1)
    reach_frac = len(set(hits)) / float(n)       # fraction of presets reachable via random 4D points
    mean_void_dist = float(np.mean(min_d))       # smaller = fewer empty dead zones
    p95_void_dist = float(np.percentile(min_d, 95))

    return {
        "recall10": round(recall10, 4),
        "nn1_ratio": round(nn1_ratio, 4),
        "sweep_jump_mean": round(mean_jump, 4),
        "sweep_jump_p90": round(p90_jump, 4),
        "sweep_unique": round(mean_sweep_unique, 2),
        "reach_frac": round(reach_frac, 4),
        "void_mean": round(mean_void_dist, 4),
        "void_p95": round(p95_void_dist, 4),
    }


def part1_mapping_experiments():
    print("=" * 72)
    print("PART 1: 4D MAPPING & FEATURE EXPERIMENTS (Operator, 396 rendered WAVs)")
    print("=" * 72)
    with open(RAW_JSON, "r", encoding="utf-8") as f:
        raw = json.load(f)
    presets = raw["presets"]
    n = len(presets)

    t0 = time.time()
    out = [None] * n
    def _one(idx):
        p = presets[idx]
        mono, side, sr = read_wav_stereo(AUDIO_DIR / p["wav"])
        return extract_features_both(mono, side, sr)

    with concurrent.futures.ThreadPoolExecutor(max_workers=12) as ex:
        futs = {ex.submit(_one, i): i for i in range(n)}
        for fut in concurrent.futures.as_completed(futs):
            out[futs[fut]] = fut.result()
    print(f"Extracted baseline + enhanced features for {n} Operator WAVs in {time.time()-t0:.2f}s")

    X_base_timbre = np.nan_to_num(np.vstack([r[0] for r in out]))
    X_base_full = np.nan_to_num(np.vstack([r[1] for r in out]))
    X_enh_timbre = np.nan_to_num(np.vstack([r[2] for r in out]))
    X_enh_env = np.nan_to_num(np.vstack([r[3] for r in out]))
    X_enh_att = np.nan_to_num(np.vstack([r[4] for r in out]))
    X_enh_move = np.nan_to_num(np.vstack([r[5] for r in out]))
    M = [r[6] for r in out]

    # Balanced perceptual feature space (45% timbre, 25% envelope, 15% attack color, 15% movement)
    X_enh_full = block_scale([X_enh_timbre, X_enh_env, X_enh_att, X_enh_move], [0.45, 0.25, 0.15, 0.15])
    # Ground-truth perceptual distance matrix (cosine on balanced perceptual vector)
    D_ref = cdist(X_enh_full, X_enh_full, metric="cosine")
    D_ref_base = cdist(StandardScaler().fit_transform(X_base_full), StandardScaler().fit_transform(X_base_full), metric="cosine")

    # Build candidate 4D embeddings
    X_bf_s = StandardScaler().fit_transform(X_base_full)
    emb_base_umap = umap.UMAP(n_components=4, n_neighbors=15, min_dist=0.15, metric="cosine", random_state=42).fit_transform(X_bf_s)
    emb_enh_umap15 = umap.UMAP(n_components=4, n_neighbors=15, min_dist=0.15, metric="cosine", random_state=42).fit_transform(X_enh_full)
    emb_enh_umap25 = umap.UMAP(n_components=4, n_neighbors=25, min_dist=0.25, metric="cosine", random_state=42).fit_transform(X_enh_full)

    # Musical 4D: baseline vs improved (HPSS + spectral contrast + log_decay)
    env_base = (1.2*zscore([m["log_attack"] for m in M]) + 1.0*zscore([m["sustain_ratio"] for m in M])
                + 0.8*zscore([m["early_to_att"] for m in M]) + 0.5*zscore([m["release_tail"] for m in M])
                - 0.7*zscore([m["attack_sharpness"] for m in M]))
    bright_base = (1.2*zscore([m["oct_cent"] for m in M]) + 1.0*zscore([m["oct_roll"] for m in M])
                   + 0.8*zscore([m["high_ratio"] for m in M]) - 0.6*zscore([m["sub_ratio"] for m in M]))
    char_base = (1.2*zscore([m["log_flat"] for m in M]) + 0.9*zscore([m["log_bw"] for m in M])
                 + 0.8*zscore([m["zcr"] for m in M]))
    move_base = (1.1*zscore([m["amp_mod"] for m in M]) + 1.0*zscore([m["spec_flux"] for m in M])
                 + 0.9*zscore([m["delta_centroid"] for m in M]) + 0.8*zscore([m["delta_mfcc"] for m in M])
                 + 0.4*zscore([m["stereo_width"] for m in M]))

    env_enh = (1.1*zscore([m["log_attack"] for m in M]) + 1.0*zscore([m["log_decay"] for m in M])
               + 1.0*zscore([m["sustain_ratio"] for m in M]) + 0.6*zscore([m["early_to_att"] for m in M])
               + 0.4*zscore([m["release_tail"] for m in M]) - 0.5*zscore([m["attack_sharpness"] for m in M]))
    char_enh = (-1.3*zscore([m["harm_ratio"] for m in M]) - 1.0*zscore([m["mean_contrast"] for m in M])
                + 1.0*zscore([m["log_flat"] for m in M]) + 0.5*zscore([m["log_bw"] for m in M]))

    # Hybrid 2+2: baseline vs enhanced (block-balanced timbre + residualized out env/move + OT-2D!)
    emb_bt2 = umap.UMAP(n_components=2, n_neighbors=15, min_dist=0.15, metric="cosine", random_state=42).fit_transform(
        StandardScaler().fit_transform(X_base_timbre))
    emb_et2 = umap.UMAP(n_components=2, n_neighbors=20, min_dist=0.22, metric="cosine", random_state=42).fit_transform(
        StandardScaler().fit_transform(X_enh_timbre))

    # Residualize Env & Move linearly out of X_enh_timbre so Timbre X/Y is orthogonal to Env/Move!
    Z_em = np.column_stack([zscore(env_enh), zscore(move_base)])
    X_et_s = StandardScaler().fit_transform(X_enh_timbre)
    coef, _, _, _ = np.linalg.lstsq(Z_em, X_et_s, rcond=None)
    X_et_resid = X_et_s - Z_em @ coef
    emb_et2_resid = umap.UMAP(n_components=2, n_neighbors=20, min_dist=0.22, metric="cosine", random_state=42).fit_transform(X_et_resid)

    candidates = {
        "1_UMAP4D_Base_Rank (current)":     uniformize_cols(emb_base_umap),
        "2_UMAP4D_Base_PCAMinMax":          pca_robust_minmax(emb_base_umap),
        "3_UMAP4D_Base_OT_Sobol":           ot_sobol_layout(emb_base_umap),
        "4_UMAP4D_EnhFeat_Rank":            uniformize_cols(emb_enh_umap15),
        "5_UMAP4D_EnhFeat_PCAMinMax":       pca_robust_minmax(emb_enh_umap15),
        "6_UMAP4D_EnhFeat_SoftBlend50":     pca_soft_blend(emb_enh_umap15, 0.5),
        "7_UMAP4D_EnhFeat_OT_Sobol":        ot_sobol_layout(emb_enh_umap15),
        "8_UMAP4D_Enh25_SoftBlend50":       pca_soft_blend(emb_enh_umap25, 0.5),
        "9_UMAP4D_Enh25_OT_Sobol":          ot_sobol_layout(emb_enh_umap25),
        "10_Musical4D_Base (current)":      uniformize_cols(np.column_stack([env_base, bright_base, char_base, move_base])),
        "11_Musical4D_EnhHPSS":             uniformize_cols(np.column_stack([env_enh, bright_base, char_enh, move_base])),
        "12_Hybrid2p2_Base (current)":      np.column_stack([uniformize_cols(emb_bt2), uniformize_cols(np.column_stack([env_base, move_base]))]),
        "13_Hybrid2p2_Enh_OT2D":            np.column_stack([ot_sobol_layout(emb_et2), uniformize_cols(np.column_stack([env_enh, move_base]))]),
        "14_Hybrid2p2_Resid_OT2D":          np.column_stack([ot_sobol_layout(emb_et2_resid), uniformize_cols(np.column_stack([env_enh, move_base]))]),
    }

    results = {}
    hdr = f"{'Method':<32} | {'Rec@10':>6} | {'NN1':>5} | {'Jump':>5} | {'p90J':>5} | {'SwUnq':>5} | {'Reach':>5} | {'Void':>5} | {'RecB':>6}"
    print("\n" + hdr)
    print("-" * len(hdr))
    for name, coords in candidates.items():
        m_enh = evaluate_4d_map(coords, D_ref)
        m_bas = evaluate_4d_map(coords, D_ref_base)
        m_enh["recall10_base"] = m_bas["recall10"]
        results[name] = m_enh
        print(
            f"{name:<32} | {m_enh['recall10']:>6.3f} | {m_enh['nn1_ratio']:>5.3f} | "
            f"{m_enh['sweep_jump_mean']:>5.3f} | {m_enh['sweep_jump_p90']:>5.3f} | "
            f"{m_enh['sweep_unique']:>5.1f} | {m_enh['reach_frac']:>5.3f} | "
            f"{m_enh['void_mean']:>5.3f} | {m_bas['recall10']:>6.3f}"
        )

    # Also print extremes of EnhHPSS Character axis vs Base Character axis
    print("\n--- Character Axis Comparison (Low = Pure Harmonic -> High = Noisy/Inharmonic/Perc) ---")
    for label, ax in [("Base Char (flat+bw+zcr)", char_base), ("Enh Char (HPSS+contrast+flat)", char_enh)]:
        ord_i = np.argsort(ax)
        lo = [f"{presets[i]['name']} ({presets[i]['category']})" for i in ord_i[:4]]
        hi = [f"{presets[i]['name']} ({presets[i]['category']})" for i in ord_i[-4:]]
        print(f"  {label}:")
        print(f"    LOW : {', '.join(lo)}")
        print(f"    HIGH: {', '.join(hi)}")

    return results


def part2_interpolation_experiments():
    print("\n" + "=" * 72)
    print("PART 2: REAL ACOUSTIC INTERPOLATION BENCHMARK (Dexed FM & Synth1)")
    print("=" * 72)
    import dawdreamer as daw

    SR = 44100
    BLK = 512

    def eval_synth(label, vst_path, bank_file, primary_disc_names, n_queries=50):
        with open(BANKS_DIR / bank_file, "r", encoding="utf-8") as f:
            bank = json.load(f)
        coords = np.array(bank["modes"]["hybrid2p2"]["coords"], dtype=np.float64)
        presets = bank["presets"]
        pnames = bank["param_names"]
        disc = np.array(bank.get("discrete", [False] * len(pnames)), dtype=bool)
        scales = np.array(bank.get("param_scales", [1.0] * len(pnames)), dtype=np.float64)
        n = len(presets)

        # Decode values matrix (sample subset if huge so matrix stays fast, or use all!)
        def get_vals(idx):
            pr = presets[idx]
            if "vhex" in pr:
                hx = pr["vhex"]
                raw = np.array([int(hx[2*i:2*i+2], 16) for i in range(len(pnames))], dtype=np.float64)
                return raw / np.where(scales > 0, scales, 1.0)
            return np.array(pr["values"], dtype=np.float64)

        primary_idx = [i for i, nm in enumerate(pnames) if nm.lower() in [x.lower() for x in primary_disc_names]]
        print(f"\n[{label}] {n} presets, {len(pnames)} params, {int(disc.sum())} discrete, primary_topo={[(i, pnames[i]) for i in primary_idx]}")

        engine = daw.RenderEngine(SR, BLK)
        plug = engine.make_plugin_processor("s", vst_path)
        engine.load_graph([(plug, [])])
        # Build vst param name -> index map
        pinfo = plug.get_plugin_parameters_description()
        vst_by_name = {d["name"].lower(): i for i, d in enumerate(pinfo)}
        bind = [(k, vst_by_name[nm.lower()]) for k, nm in enumerate(pnames) if nm.lower() in vst_by_name]
        print(f"  Bound {len(bind)}/{len(pnames)} params to {Path(vst_path).name}")

        def render_vec(vec):
            for k, vi in bind:
                plug.set_parameter(vi, float(np.clip(vec[k], 0.0, 1.0)))
            plug.clear_midi()
            plug.add_midi_note(60, 100, 0.02, 1.2)
            engine.render(1.6)
            aud = engine.get_audio()
            mono = 0.5 * (aud[0] + aud[1])
            peak = float(np.max(np.abs(mono)))
            if peak < 1e-3 or not np.isfinite(peak):
                return None, peak
            y = np.nan_to_num(mono / (peak + 1e-9))
            S = np.abs(librosa.stft(y[:int(1.2*SR)], n_fft=2048, hop_length=512)) + 1e-9
            mfcc = np.mean(librosa.feature.mfcc(S=librosa.power_to_db(S**2), sr=SR, n_mfcc=14)[1:], axis=1)
            cent = float(np.log2(np.mean(librosa.feature.spectral_centroid(S=S, sr=SR)) + 40.0))
            flat = float(np.log10(np.mean(librosa.feature.spectral_flatness(S=S)) + 1e-5))
            rms = librosa.feature.rms(y=y, frame_length=1024, hop_length=256)[0]
            rms_env = np.array([
                float(np.mean(rms[:25])),
                float(np.mean(rms[25:120])),
                float(np.mean(rms[120:200])),
            ])
            feat = np.concatenate([mfcc / 25.0, [cent, flat], rms_env * 3.0])
            return feat, peak

        # Pick n_queries test points specifically in-between presets (midpoints between a random preset & its 2nd neighbor)
        rng = np.random.default_rng(77)
        anchors = rng.choice(n, size=min(n_queries * 2, n), replace=False)

        methods = ["naive_idw", "disc_compat_idw", "same_topo_knn"]
        stats = {m: {"mid_err": [], "detour": [], "silent": 0, "outlier": 0, "valid": 0} for m in methods}

        # Precompute normalized values only on demand
        tested = 0
        for anc in anchors:
            if tested >= n_queries:
                break
            # Find nearest 64 candidates in 4D space
            d_all = np.linalg.norm(coords - coords[anc], axis=1)
            cand = np.argpartition(d_all, 64)[:64]
            cand = cand[np.argsort(d_all[cand])]
            # Place query 45% of the way from anchor to its nearest distinct neighbor
            nb1 = cand[1]
            q = 0.55 * coords[anc] + 0.45 * coords[nb1]

            vA = get_vals(anc)
            vB = get_vals(nb1)
            fA, pkA = render_vec(vA)
            fB, pkB = render_vec(vB)
            if fA is None or fB is None:
                continue
            dAB = float(np.linalg.norm(fA - fB))
            if dAB < 0.15:
                continue  # identical pair, skip

            # Distances from query q to candidates
            dq = np.linalg.norm(coords[cand] - q, axis=1)
            ord_q = np.argsort(dq)
            cand_q = cand[ord_q]
            dq_q = dq[ord_q]
            anchor_q = cand_q[0]
            v_anchor = get_vals(anchor_q)

            # Method 1: Naive IDW (K=4 nearest, snap discrete to anchor_q)
            K = 4
            top4 = cand_q[:K]
            w1 = 1.0 / np.power(dq_q[:K] + 1e-4, 2.5)
            w1 /= w1.sum()
            v1 = np.zeros_like(v_anchor)
            for idx_k, wt in zip(top4, w1):
                v1 += wt * get_vals(idx_k)
            v1[disc] = v_anchor[disc]

            # Method 2: Discrete-Compatibility-Weighted IDW (top 16 candidates weighted by exp(-5*disc_mismatch))
            pool = cand_q[:16]
            dp = dq_q[:16]
            w2 = np.zeros(len(pool))
            vals_pool = [get_vals(i) for i in pool]
            for j, vj in enumerate(vals_pool):
                # Fraction of discrete params differing + heavy penalty (3x) if primary topology differs
                dmis = float(np.mean(np.abs(vj[disc] - v_anchor[disc]) > 0.02)) if disc.any() else 0.0
                pmis = 0.0
                for pi in primary_idx:
                    if abs(vj[pi] - v_anchor[pi]) > 0.02:
                        pmis = 1.0
                compat = np.exp(-6.0 * dmis - 3.0 * pmis)
                w2[j] = compat / np.power(dp[j] + 1e-4, 2.5)
            w2 /= (w2.sum() + 1e-12)
            v2 = np.zeros_like(v_anchor)
            for vj, wt in zip(vals_pool, w2):
                v2 += wt * vj
            v2[disc] = v_anchor[disc]

            # Method 3: Same-Topology K-NN IDW (filter to candidates matching ALL primary_idx within 2.5x dist of #2)
            r_cap = max(0.08, 3.0 * float(dq_q[1]))
            same = []
            same_d = []
            for j in range(min(48, len(cand_q))):
                if j > 0 and dq_q[j] > r_cap:
                    break
                vj = get_vals(cand_q[j])
                ok = True
                for pi in primary_idx:
                    if abs(vj[pi] - v_anchor[pi]) > 0.02:
                        ok = False
                        break
                if ok:
                    same.append(vj)
                    same_d.append(dq_q[j])
                if len(same) >= K:
                    break
            w3 = 1.0 / np.power(np.array(same_d) + 1e-4, 2.5)
            w3 /= w3.sum()
            v3 = np.zeros_like(v_anchor)
            for vj, wt in zip(same, w3):
                v3 += wt * vj
            v3[disc] = v_anchor[disc]

            # Render all 3 and compare against true acoustic midpoint
            f_mid_target = 0.55 * fA + 0.45 * fB
            for mname, vm in [("naive_idw", v1), ("disc_compat_idw", v2), ("same_topo_knn", v3)]:
                fm, pkm = render_vec(vm)
                if fm is None or pkm < 0.01:
                    stats[mname]["silent"] += 1
                    continue
                err = float(np.linalg.norm(fm - f_mid_target))
                d_to_a = float(np.linalg.norm(fm - fA))
                d_to_b = float(np.linalg.norm(fm - fB))
                detour = max(d_to_a, d_to_b) / (dAB + 1e-6)
                stats[mname]["mid_err"].append(err)
                stats[mname]["detour"].append(detour)
                if detour > 1.35:
                    stats[mname]["outlier"] += 1
                stats[mname]["valid"] += 1
            tested += 1

        summary = {}
        print(f"  Evaluated {tested} real acoustic midpoints:")
        print(f"  {'Method':<18} | {'MidErr':>7} | {'Detour':>7} | {'Outlier%':>8} | {'Silent%':>7}")
        print("  " + "-" * 58)
        for mname in methods:
            st = stats[mname]
            me = float(np.mean(st["mid_err"])) if st["mid_err"] else 9.9
            dt = float(np.mean(st["detour"])) if st["detour"] else 9.9
            out_pct = 100.0 * st["outlier"] / max(1, tested)
            sil_pct = 100.0 * st["silent"] / max(1, tested)
            summary[mname] = {
                "tested": tested, "mid_err": round(me, 4), "detour": round(dt, 4),
                "outlier_pct": round(out_pct, 1), "silent_pct": round(sil_pct, 1),
            }
            print(f"  {mname:<18} | {me:>7.3f} | {dt:>7.3f} | {out_pct:>7.1f}% | {sil_pct:>6.1f}%")
        return summary

    res = {}
    res["dexed"] = eval_synth("Dexed (FM)", r"C:\Vst\Dexed\Dexed.vst3", "Dexed_Aquanode_CC0_tonemap.json", ["Algorithm"], n_queries=45)
    res["synth1"] = eval_synth("Synth1 (Sub)", r"C:\Vst\Synth1\Synth1 VST64.dll", "Synth1_All_tonemap.json", ["osc1 shape", "osc2 shape", "filter type", "osc2 ring modulation"], n_queries=45)
    return res


def main():
    t0 = time.time()
    p1 = part1_mapping_experiments()
    p2 = part2_interpolation_experiments()
    out_json = EXP_DIR / "experiment_results.json"
    with open(out_json, "w", encoding="utf-8") as f:
        json.dump({"part1_mapping": p1, "part2_interpolation": p2, "elapsed_sec": round(time.time() - t0, 2)}, f, indent=2)
    print(f"\nSaved all experiment metrics to {out_json} (total {time.time()-t0:.1f}s)")


if __name__ == "__main__":
    main()
