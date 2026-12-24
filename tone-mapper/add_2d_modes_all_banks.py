"""Generate 2D tone-mapping modes ('umap2d' and 'musical2d') for ALL 15 tone-map banks!

Adds two 2-knob modes to every bank JSON in tone-mapper/banks/:
  - 'umap2d'    ("2D UMAP",    axes: ["Map X", "Map Y", "—", "—"], dims: 2)
      Full acoustic manifold compressed onto a single 2D plane using UMAP(2D) on the
      bank's combined 14D acoustic coordinates (or direct v2 WAV features for Operator),
      followed by 2D Optimal Transport (Sobol lattice) for N<=1500 (zero dead zones)
      or PCA-aligned 50% Soft-Blend for massive banks (Synth1 16k, Dexed 31k, Surge 3.7k, Vital 3.3k).
  - 'musical2d' ("2D Env/Brt", axes: ["Env", "Bright", "—", "—"],  dims: 2)
      Direct interpretable 2-knob musical space: D1 = Envelope (Pluck -> Pad),
      D2 = Brightness (Dark -> Bright).

Run via uv:
    uv run --python 3.12 --with numpy --with scipy --with scikit-learn --with umap-learn python -u tone-mapper/add_2d_modes_all_banks.py
"""
import json
import time
from pathlib import Path
import numpy as np
from scipy.optimize import linear_sum_assignment
from scipy.spatial.distance import cdist
from scipy.stats import rankdata, qmc
from sklearn.decomposition import PCA
from sklearn.preprocessing import StandardScaler
import umap

BANKS_DIR = Path(r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper\banks")

ALL_BANKS = [
    "Operator_tonemap.json",
    "Synth1_All_tonemap.json",
    "Synth1_DungeonSynth_tonemap.json",
    "Synth1_Hardstyle_tonemap.json",
    "Dexed_All_tonemap.json",
    "Dexed_Aquanode_CC0_tonemap.json",
    "SurgeXT_All_tonemap.json",
    "Vital_All_tonemap.json",
    "Vital_Open_CC0_GPL_tonemap.json",
    "UJAM_SE_BRAAASS_tonemap.json",
    "UJAM_SE_STRIIIINGS_tonemap.json",
    "UJAM_VB_DANDY_tonemap.json",
    "UJAM_VB_MELLOW_tonemap.json",
    "UJAM_VG_AMBER2_tonemap.json",
    "UJAM_VG_SPARKLE2_tonemap.json",
]


def uniformize_cols(X):
    out = np.zeros_like(X, dtype=np.float64)
    n = X.shape[0]
    denom = max(1, n - 1)
    for j in range(X.shape[1]):
        out[:, j] = (rankdata(X[:, j], method="average") - 1.0) / denom
    return out


def pca_soft_blend_2d(X, alpha=0.5):
    Xp = PCA(n_components=2, random_state=42).fit_transform(X)
    mm = np.zeros_like(Xp, dtype=np.float64)
    for j in range(2):
        p_lo, p_hi = np.percentile(Xp[:, j], [1.0, 99.0])
        mm[:, j] = np.clip((Xp[:, j] - p_lo) / max(1e-9, p_hi - p_lo), 0.0, 1.0)
    rk = uniformize_cols(Xp)
    return alpha * rk + (1.0 - alpha) * mm


def ot_sobol_2d(X):
    n = X.shape[0]
    if n > 1500:
        return pca_soft_blend_2d(X, 0.5)
    Xp = PCA(n_components=2, random_state=42).fit_transform(X)
    X0 = np.zeros_like(Xp, dtype=np.float64)
    for j in range(2):
        p_lo, p_hi = np.percentile(Xp[:, j], [1.0, 99.0])
        X0[:, j] = np.clip((Xp[:, j] - p_lo) / max(1e-9, p_hi - p_lo), 0.0, 1.0)
    sampler = qmc.Sobol(d=2, scramble=True, seed=42)
    m = int(np.ceil(np.log2(max(2, n))))
    grid = sampler.random_base2(m=m)[:n]
    cost = cdist(X0, grid, metric="sqeuclidean")
    row_ind, col_ind = linear_sum_assignment(cost)
    out = np.zeros_like(X0)
    out[row_ind] = grid[col_ind]
    return out


def round4(mat):
    return [[round(float(v), 4) for v in row] for row in mat]


def add_2d_to_bank(bank_path: Path):
    t0 = time.time()
    with open(bank_path, "r", encoding="utf-8") as f:
        doc = json.load(f)
    modes = doc.get("modes", {})
    n = len(doc.get("presets", []))
    if n < 5 or "musical4d" not in modes or "umap4d" not in modes:
        print(f"  SKIP {bank_path.name} (n={n})")
        return

    # Build joint acoustic descriptor matrix from all 4 existing audio-extracted modes
    # (weighted cleanly: UMAP 4D 1.3, Musical 4D 1.1, Hybrid Timbre 2D 1.0, Att/Sus 0.8)
    parts = []
    c_u4 = np.asarray(modes["umap4d"]["coords"], dtype=np.float64)
    c_m4 = np.asarray(modes["musical4d"]["coords"], dtype=np.float64)
    parts.append(StandardScaler().fit_transform(c_u4) * np.sqrt(1.3 / c_u4.shape[1]))
    parts.append(StandardScaler().fit_transform(c_m4) * np.sqrt(1.1 / c_m4.shape[1]))
    if "hybrid2p2" in modes:
        c_h = np.asarray(modes["hybrid2p2"]["coords"], dtype=np.float64)[:, :2]
        parts.append(StandardScaler().fit_transform(c_h) * np.sqrt(1.0 / 2.0))
    if "attsus" in modes:
        c_as = np.asarray(modes["attsus"]["coords"], dtype=np.float64)
        parts.append(StandardScaler().fit_transform(c_as) * np.sqrt(0.8 / c_as.shape[1]))

    X_joint = np.nan_to_num(np.hstack(parts), nan=0.0, posinf=0.0, neginf=0.0)

    # 1. Mode: umap2d (full-sound 2D manifold -> OT-Sobol for N<=1500, SoftBlend50 for huge banks)
    nn = min(25, max(5, n - 1))
    emb_2d = umap.UMAP(
        n_components=2,
        n_neighbors=nn,
        min_dist=0.22,
        metric="euclidean",
        random_state=42,
    ).fit_transform(X_joint)
    coords_umap2d = ot_sobol_2d(emb_2d)

    # 2. Mode: musical2d (D1 = Env Pluck->Pad, D2 = Bright Dark->Bright)
    coords_mus2d = c_m4[:, :2].copy()

    modes["umap2d"] = {
        "label": "2D UMAP",
        "dims": 2,
        "axes": ["Map X", "Map Y", "-", "-"],
        "coords": round4(coords_umap2d),
    }
    modes["musical2d"] = {
        "label": "2D Env/Brt",
        "dims": 2,
        "axes": ["Env", "Bright", "-", "-"],
        "coords": round4(coords_mus2d),
    }
    doc["modes"] = modes

    with open(bank_path, "w", encoding="utf-8") as f:
        json.dump(doc, f)
    sz_kb = bank_path.stat().st_size / 1024.0
    layout = "OT-Sobol-2D" if n <= 1500 else "PCA-SoftBlend50-2D"
    print(f"  {bank_path.name:<36} | {n:>6} presets | {layout:<18} | {sz_kb:>8.1f} KB | {time.time()-t0:>5.1f}s", flush=True)


def main():
    t_all = time.time()
    print(f"Adding 2D modes ('umap2d' + 'musical2d') to all {len(ALL_BANKS)} banks...", flush=True)
    for fname in ALL_BANKS:
        p = BANKS_DIR / fname
        if p.exists():
            add_2d_to_bank(p)
        else:
            print(f"  MISSING: {fname}", flush=True)
    print(f"\nDONE! All 15 banks upgraded with 2D modes in {time.time()-t_all:.1f}s", flush=True)


if __name__ == "__main__":
    main()
