# Tone Mapper Mapping & Interpolation Experiments

Controlled quantitative benchmarks investigating:
1. **Why 4D tone maps sometimes feel uneven or jumpy**, and how feature weighting + manifold projection layouts improve smoothness, neighborhood recall, and dead-zone elimination.
2. **Why naive 4D parameter interpolation (`Interp`) turns muddy or silent**, and how **Discrete-Compatibility-Weighted IDW** fixes it synth-agnostically across both FM (Dexed) and subtractive (Synth1) architectures.

---

## Part 1 — 4D Feature & Manifold Layout Benchmark (`Operator`, 396 rendered WAVs)

### Hypotheses Tested
1. **Unbalanced raw features**: In v1 (`build_tonemap.py`), `StandardScaler` gave equal variance to 37 MFCC dims (including noisy high MFCCs 13–19) vs only 5 envelope dims — so envelope and movement were drowned out in UMAP 4D.
   - **Upgrade (`EnhFeat`)**: Truncate to 12 core MFCCs (`1..12`), add 7-band **spectral contrast** + **HPSS harmonic-to-percussive ratio** + **octave-scale centroid** (`log2`) + **decay half-life**, and normalize each perceptual block to controlled variance weights (`45%` timbre, `25%` envelope, `15%` attack transient, `15%` movement).
2. **Independent column rank-uniformization (`uniformize_cols`) shears UMAP geometry**: Stretching dense clusters along arbitrary UMAP axes breaks local Euclidean neighborhoods.
   - **Alternatives tested**: PCA-aligned Robust MinMax (`1–99%`), PCA-aligned Soft-Blend (`50%` MinMax + `50%` Rank), and **Optimal Transport (Jonker–Volgenant / LAP)** onto a quasi-uniform **Sobol lattice** (tested in both 4D and 2D).
3. **Axis collinearity in Musical 4D & Hybrid 2+2**:
   - In v1 Musical 4D, `Char = flatness + bandwidth + ZCR` was strongly correlated with `Bright`, leaving corners empty. Replacing with `HPSS harmonicity + spectral contrast + flatness` decouples *harmonic-vs-noisy* from *dark-vs-bright*.
   - In v1 Hybrid 2+2, 2D Timbre UMAP partially encoded Envelope/Movement. **Residualizing** `Env` & `Move` linearly out of the timbre features before 2D UMAP + applying **2D Optimal Transport (Sobol)** gives a dense, dead-zone-free timbre plane orthogonal to dials D3/D4.

### Results (`Operator`, 396 presets)

| Method | k-NN Recall@10 ↑ | NN1 Dist ↓ | 1D Sweep Jump ↓ | p90 Jump ↓ | Unique / Sweep ↑ | 4D Reachability ↑ | Mean Void ↓ |
|---|---:|---:|---:|---:|---:|---:|---:|
| **UMAP 4D — Baseline (v1 Rank)** | 0.364 | 0.368 | 0.577 | 0.995 | 7.2 | 69.2% | 0.251 |
| UMAP 4D — Base + PCA MinMax | 0.383 | 0.369 | 0.579 | 0.955 | 6.8 | 78.3% | 0.237 |
| UMAP 4D — Base + 4D OT Sobol | 0.236 | 0.539 | 0.650 | 1.018 | 7.7 | 97.2% | 0.140 |
| UMAP 4D — EnhFeat + Rank | 0.564 | 0.282 | 0.535 | 0.868 | 7.2 | 75.2% | 0.243 |
| UMAP 4D — EnhFeat + PCA MinMax | **0.569** | 0.277 | 0.528 | **0.832** | 7.1 | 72.7% | 0.233 |
| **UMAP 4D — EnhFeat (`n=25, d=0.25`) + SoftBlend50 ★** | **0.566** | **0.295** | **0.522** | **0.856** | 6.6 | **83.8%** | **0.195** |
| UMAP 4D — EnhFeat + 4D OT Sobol | 0.306 | 0.464 | 0.582 | 0.946 | 7.7 | 97.2% | 0.140 |
| Musical 4D — Baseline (v1) | 0.299 | 0.452 | 0.616 | 0.938 | 6.8 | 83.1% | 0.191 |
| **Musical 4D — Enh HPSS + Contrast ★** | **0.302** | 0.459 | 0.637 | 0.993 | 6.7 | **91.4%** | **0.163** |
| Hybrid 2+2 — Baseline (v1) | 0.337 | 0.400 | 0.618 | 0.973 | 6.5 | 89.4% | 0.182 |
| Hybrid 2+2 — Enh + 2D OT Sobol | 0.345 | 0.391 | 0.584 | **0.891** | 7.2 | 93.9% | 0.157 |
| **Hybrid 2+2 — Residualized + 2D OT Sobol ★** | **0.346** | **0.389** | **0.574** | 0.949 | **7.4** | **96.0%** | **0.152** |

### Key Takeaways from Part 1
1. **Perceptually block-balanced features + PCA Soft-Blend50 (`n_neighbors=25, min_dist=0.25`)** is a massive win for `UMAP 4D`: **+55% higher k-NN recall** (`0.364 -> 0.566`), **lowest 1D dial jumpiness** (`0.577 -> 0.522`, worst-case p90 jump `0.995 -> 0.856`), and **+14.6% higher hypercube reachability** (`69.2% -> 83.8%`).
2. **4D Optimal Transport hurts**, while **2D Optimal Transport wins**: In 4D (`N=396` = only `4.5^4` points), forcing a rigid 4D lattice tears neighborhoods apart (`Recall@10` drops `0.566 -> 0.306`). In **2D** (`~20×20` grid inside `Hybrid 2+2`), residualizing `Env/Move` + 2D OT-Sobol improves **every metric simultaneously** (reachability `89.4% -> 96.0%`, jumpiness `0.618 -> 0.574`, unique presets per dial sweep `6.5 -> 7.4`).
3. **HPSS + Spectral Contrast** decouples `Char` from `Bright` in `Musical 4D`, jumping reachability from `83.1% -> 91.4%` and cleanly sorting tonal voices/bells/basses at LOW vs hi-hats/noise/percussive FX at HIGH.

---

## Part 2 — Real Acoustic Interpolation Benchmark (`Dexed` FM & `Synth1` Subtractive)

To measure real-world `Interp` quality without guessing, we placed 45–50 query points directly between adjacent presets (`q = 0.55·A + 0.45·B`), synthesized the interpolated patches through the real VST engines (`Dexed.vst3` & `Synth1 VST64.dll`), and compared their rendered audio features against the true acoustic midpoint `0.55·f(A) + 0.45·f(B)`.

### Methods Compared
1. **`naive_idw` (v1 current)**: Blend continuous params of `K=4` nearest 4D presets (`1 / d^2.5`), snap discrete params to `#1`.
2. **`disc_compat_idw` (Synth-Agnostic Topology-Aware IDW ★)**: Inspect the `POOL=16` nearest 4D presets, compute each candidate's **discrete-parameter mismatch fraction** `m_disc` against anchor `#1` (plus extra penalty if primary structural routing like FM `Algorithm` / Osc wave / Filter mode differs), and weight by `exp(-6·m_disc - 3·m_primary) / (d + ε)^2.5`.
3. **`same_topo_knn`**: Strictly filter to candidates matching the anchor's primary topology within a local distance cap.

### Results (Real Rendered Audio)

#### Dexed (6-Operator FM — 45 real acoustic midpoints)
| Method | Midpoint Error ↓ | Detour Ratio ↓ | Screech/Outlier % (`>1.35`) ↓ | Dead-Silent % ↓ |
|---|---:|---:|---:|---:|
| `naive_idw` (v1 current) | 2.531 | 1.509 | 31.1% | 13.3% |
| **`disc_compat_idw` ★** | **1.597** (-37%) | **1.172** | **13.3%** (-57%) | **2.2%** (-83%) |
| `same_topo_knn` | 1.623 | **1.153** | **11.1%** (-64%) | **2.2%** (-83%) |

#### Synth1 (Subtractive / Ring / Sync — 50 real acoustic midpoints)
| Method | Midpoint Error ↓ | Detour Ratio ↓ | Mud/Outlier % (`>1.35`) ↓ | Dead-Silent % ↓ |
|---|---:|---:|---:|---:|
| `naive_idw` (v1 current) | 5.682 | 1.542 | 38.0% | 0.0% |
| **`disc_compat_idw` ★** | **2.752** (-52%) | **0.992** | **2.0%** (-95%) | 0.0% |
| `same_topo_knn` | 2.790 | 1.023 | 4.0% (-89%) | 0.0% |

### Key Takeaway from Part 2
**Discrete-Compatibility-Weighted IDW (`disc_compat_idw`)** requires **zero synth-specific hand-coding** — it uses the `discrete` flag mask already stored in every bank JSON — yet it slashes outlier/mud artifacts by **95% on Synth1** (`38% -> 2%`) and **57% on Dexed** (`31% -> 13%`), cuts dead-silent FM morphs by **83%** (`13.3% -> 2.2%`), and brings Synth1's detour ratio to **`0.992`** (true in-segment acoustic morphing!).

---

## Shipped Upgrades
Based directly on these results:
1. **`tone-mapper.js`** upgraded to **Discrete-Compatibility-Weighted IDW** (`POOL=12`, automatic primary-topology detection for `algorithm` / `osc* shape` / `filter type` + `discrete` mismatch decay `exp(-6·m_disc - 3·m_prim)`), active automatically whenever `Interp = On` and `Snap Disc = On`.
2. **Feature & Projection Pipeline (`build_tonemap.py` + `build_ujam_tonemaps.py`)** upgraded to **Perceptually Block-Balanced Features + HPSS/Contrast + PCA Soft-Blend50 UMAP 4D + Residualized 2D-OT Hybrid 2+2**.
