"""Offline 2D Drum Tone-Map Analyzer for TN Drum Cell.vst3.

Scans local Ableton libraries + downloaded free/CC0 drum packs, classifies one-shots
into 14 drum categories, extracts fast spectral + temporal drum features in parallel,
computes BOTH:
  1. Semantic 2D Axes: X = Dark -> Bright/Snappy, Y = Short/Tight -> Long/Deep
  2. UMAP 2D Similarity embedding (fallback to PCA if umap-learn unavailable)
and writes compact JSON catalog to:
  - %APPDATA%\\DeepInTheWoods\\TNDrumCell\\drum_tonemap.json
  - vst-drumcell\\data\\drum_tonemap.json
"""
import concurrent.futures
import json
import math
import os
import re
import time
from collections import Counter, defaultdict

import numpy as np
import soundfile as sf
from scipy.signal import resample_poly

AUDIO_EXTS = {".wav", ".aif", ".aiff", ".flac", ".ogg", ".mp3"}

SCAN_ROOTS = [
    (r"c:\Users\gubernetic\Documents\Ableton\desktop composing\drum-samples", True),
    (r"C:\ProgramData\Ableton\Live 12 Beta\Resources\Core Library", False),
    (r"C:\Users\gubernetic\Documents\Ableton\Factory Packs", False),
    (r"C:\Users\gubernetic\Documents\Ableton\User Library", False),
    (r"C:\Users\gubernetic\Music", False),
    (r"C:\Users\gubernetic\Downloads", False),
]

CC0_PACK_SLUGS = {
    "boochi44-free-drum-samples",
    "sfz-body-percussion",
    "karoryfer-frankensnare",
    "karoryfer-big-rusty-drums",
    "karoryfer-swirly-drums",
    "karoryfer-unruly-drums",
    "sfz-virtuosity-drums",
}

SKIP_DIRS = {
    "ableton folder info", "backup", ".git", "__pycache__", "node_modules",
    "samples\\imported", "lessons", "templates", "demo songs",
}

DRUM_DIR_HINTS = (
    "drum", "kick", "snare", "hat", "hihat", "hi-hat", "clap", "perc",
    "cymbal", "tom", "rim", "shaker", "crash", "ride", "808", "909",
    "707", "606", "505", "linn", "cr78", "kit", "one-shot", "oneshot", "hits",
    "bd", "sd", "hh", "cp", "cb", "lt", "mt", "ht", "frankensnare", "rusty",
    "swirly", "unruly", "virtuosity", "body_percussion", "moogdrums", "retrodrums",
)

# Canonical category list (order matches TN Drum Cell UI dropdown exactly!)
CATEGORIES = [
    "Kick",
    "Snare",
    "Clap",
    "Closed Hat",
    "Open Hat",
    "Hi-Hat (All)",
    "Tom",
    "Cymbal",
    "Rim / Stick",
    "Shaker / Tamb",
    "Perc / World",
    "808 / Sub",
    "FX / Electronic",
    "All Drums",
]

CAT_RULES = [
    ("808 / Sub",      re.compile(r"(808.*(kick|bd|sub|bass)|(kick|bd|sub).*808|\bsub[\s_-]*kick\b|\b808\b)", re.I)),
    ("Kick",           re.compile(r"\b(kick|bd|bassdrum|bass[\s_-]*drum|kck|kik|stomp)\b", re.I)),
    ("Snare",          re.compile(r"\b(snare|sd|snr|frankensnare)\b", re.I)),
    ("Clap",           re.compile(r"\b(clap|clp|handclap|cp|snap|fingersnap)\b", re.I)),
    ("Closed Hat",     re.compile(r"(closed[\s_-]*hat|\bch\b|\bchh\b|hat[\s_-]*closed|hh[\s_-]*cl|cl[\s_-]*hat|hihat[\s_-]*cl|hhc)", re.I)),
    ("Open Hat",       re.compile(r"(open[\s_-]*hat|\boh\b|\bohh\b|hat[\s_-]*open|hh[\s_-]*op|op[\s_-]*hat|hihat[\s_-]*op|hho)", re.I)),
    ("Hi-Hat (All)",   re.compile(r"\b(hat|hihat|hi[\s_-]*hat|hh|pedal[\s_-]*hat|hhp)\b", re.I)),
    ("Cymbal",         re.compile(r"\b(cymbal|cym|crash|ride|china|splash)\b", re.I)),
    ("Tom",            re.compile(r"\b(tom|toms|floor[\s_-]*tom|rack[\s_-]*tom|hi[\s_-]*tom|low[\s_-]*tom|mid[\s_-]*tom|lt|mt|ht)\b", re.I)),
    ("Rim / Stick",    re.compile(r"\b(rim|rimshot|sidestick|side[\s_-]*stick|cross[\s_-]*stick|stick|rs)\b", re.I)),
    ("Shaker / Tamb",  re.compile(r"\b(shaker|cabasa|maraca|maracas|guiro|tamb|tambourine|shak)\b", re.I)),
    ("Perc / World",   re.compile(r"\b(perc|percussion|conga|bongo|cowbell|cb|clave|woodblock|wood[\s_-]*block|agogo|triangle|bell|block|timbale|timbales|djembe|tabla|cajon|darbuka|cuica|castanet|chime|wood|body)\b", re.I)),
    ("FX / Electronic",re.compile(r"\b(fx|zap|laser|noise|hit|stab|scratch|impact|glitch|blip|bleep|electro|synth[\s_-]*perc)\b", re.I)),
]

# Multi-mic / round-robin acoustic SFZ packs: filter out redundant mic bleed & RR copies so they enrich without flooding
SFZ_DEDUP_PACKS = {
    "karoryfer-frankensnare",
    "karoryfer-big-rusty-drums",
    "karoryfer-swirly-drums",
    "karoryfer-unruly-drums",
    "sfz-virtuosity-drums",
}
SFZ_SKIP_MIC_RX = re.compile(r"([_\s-])(room|oh|overhead|bleed|amb|ambient|bottom|bot|submic)([_\s.\-]|$)", re.I)
SFZ_RR_KEEP_RX = re.compile(r"([_\s-])rr([2-9]|[1-9]\d)\b", re.I)


def classify_file(rel_path, fname):
    text_fn = re.sub(r"[_\-.]+", " ", fname)
    text_full = re.sub(r"[_\-.\\\/]+", " ", rel_path)
    for cat, rx in CAT_RULES:
        if rx.search(text_fn):
            return cat
    for cat, rx in CAT_RULES:
        if rx.search(text_full):
            return cat
    return None


def discover_samples():
    candidates = []
    seen = set()
    sfz_counts = Counter()

    for root, is_downloaded in SCAN_ROOTS:
        if not os.path.isdir(root):
            continue
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = [d for d in dirnames if d.lower() not in SKIP_DIRS and not d.startswith(".")]
            dp_low = dirpath.lower()
            # Inside oramics-sampled, only scan DRUMS subfolder (skip pianos/guitars/synths)
            if "oramics-sampled" in dp_low and "\\drums" not in dp_low:
                continue
            in_drum_dir = (is_downloaded and "dirt-samples" not in dp_low) or any(h in dp_low for h in DRUM_DIR_HINTS)

            for fn in sorted(filenames):
                ext = os.path.splitext(fn)[1].lower()
                if ext not in AUDIO_EXTS:
                    continue
                if ext == ".ogg" and not is_downloaded:
                    # Skip Ableton preview oggs
                    continue
                full = os.path.join(dirpath, fn)
                rel = os.path.relpath(full, root)
                if re.search(r"\b(loop|loops|demo|full[\s_-]*beat|breakbeat|groove|preview)\b", rel, re.I):
                    continue

                parts = rel.split(os.sep)
                pack = parts[0] if len(parts) > 1 else os.path.basename(root)
                is_cc0 = is_downloaded and (pack in CC0_PACK_SLUGS)

                # Thin redundant round-robins & room/overhead mics on huge multi-mic SFZ kits
                if is_downloaded and pack in SFZ_DEDUP_PACKS:
                    if SFZ_SKIP_MIC_RX.search(rel):
                        continue
                    if SFZ_RR_KEEP_RX.search(fn):
                        continue

                cat = classify_file(rel, fn)
                if cat is None:
                    if not in_drum_dir:
                        continue
                    cat = "Perc / World"

                if is_downloaded and pack in SFZ_DEDUP_PACKS:
                    # Cap each SFZ pack to max 160 diverse hits per category so it blends nicely
                    key_cap = (pack, cat)
                    if sfz_counts[key_cap] >= 160:
                        continue
                    sfz_counts[key_cap] += 1

                try:
                    sz = os.path.getsize(full)
                except OSError:
                    continue
                if sz < 512 or sz > 12_000_000:
                    continue
                dedup = (fn.lower(), sz)
                if dedup in seen:
                    continue
                seen.add(dedup)

                # Nice display pack name
                if root.endswith("Core Library"):
                    pack_label = "Ableton Core Library"
                elif root.endswith("Factory Packs"):
                    pack_label = parts[0] if parts else "Factory Packs"
                elif is_downloaded:
                    pack_label = pack
                else:
                    pack_label = os.path.basename(root)

                candidates.append((full, fn, pack_label, cat, is_cc0))
    return candidates


def analyze_one(item):
    """Extract compact drum timbre & temporal features from one audio file."""
    full, fn, pack_label, cat, is_cc0 = item
    try:
        info = sf.info(full)
        dur = float(info.duration)
        if dur < 0.012 or dur > 8.0:
            return None
        # Skip likely long non-cymbal/non-808 loops (> 3.8s)
        if dur > 3.8 and cat not in ("Cymbal", "808 / Sub", "FX / Electronic"):
            return None

        sr = int(info.samplerate)
        max_frames = min(int(info.frames), int(sr * 2.5))
        data, sr = sf.read(full, frames=max_frames, dtype="float32", always_2d=True)
        if data.shape[0] < 128:
            return None
        mono = data.mean(axis=1)

        # 1. Trim dead silence (-54 dB) & detect perceptual impact anchor (HFC/energy peak in first 35ms)
        peak = float(np.max(np.abs(mono)))
        if peak < 1e-4:
            return None
        mono_norm = mono / peak
        nz = np.where(np.abs(mono_norm) > 0.002)[0]  # -54 dB dead-silence threshold
        if len(nz) == 0:
            return None
        start_idx = max(0, int(nz[0]) - int(sr * 0.001))  # keep 1 ms pre-ramp
        trim_ms = float(start_idx / sr * 1000.0)
        mono = mono_norm[start_idx:]
        if len(mono) < 128:
            return None

        # Perceptual anchor: find main transient impact within first 40 ms after dead silence
        # Uses short-window (2 ms) energy rise to locate the perceptual "hit" without chopping pre-transient air
        search_len = min(len(mono), int(sr * 0.045))
        seg_a = mono[:search_len]
        win_a = max(16, int(sr * 0.002))
        if len(seg_a) > win_a:
            sq = seg_a * seg_a
            csum = np.cumsum(np.insert(sq, 0, 0.0))
            win_e = (csum[win_a:] - csum[:-win_a]) / float(win_a)
            peak_e = float(np.max(win_e)) + 1e-12
            # Perceptual hit = first moment short-window energy crosses 35% of transient peak energy
            hits = np.where(win_e >= peak_e * 0.35)[0]
            anchor_idx = int(hits[0]) if len(hits) > 0 else int(np.argmax(win_e))
            anchor_ms = float(anchor_idx / sr * 1000.0)
        else:
            anchor_ms = 0.0
        anchor_ms = max(0.0, min(35.0, anchor_ms))

        # Resample to 22050 Hz for consistent fast spectral analysis
        target_sr = 22050
        if sr != target_sr:
            g = math.gcd(sr, target_sr)
            up = target_sr // g
            down = sr // g
            if up > 256 or down > 256:
                # Fast linear fallback for weird sample rates
                n_out = max(128, int(round(len(mono) * target_sr / sr)))
                mono = np.interp(np.linspace(0, len(mono) - 1, n_out), np.arange(len(mono)), mono).astype(np.float32)
            else:
                mono = resample_poly(mono, up, down).astype(np.float32)
            sr = target_sr

        # Effective decay duration: time from start until RMS envelope drops below -24 dB (0.063)
        hop = 256
        n_frames = max(1, len(mono) // hop)
        rms = np.array([
            float(np.sqrt(np.mean(mono[i * hop : (i + 1) * hop] ** 2)))
            for i in range(n_frames)
        ], dtype=np.float32)
        rms_peak = float(np.max(rms)) + 1e-9
        above = np.where(rms >= rms_peak * 0.063)[0]
        eff_dur_ms = float((int(above[-1]) + 1) * hop / sr * 1000.0) if len(above) > 0 else float(len(mono) / sr * 1000.0)
        eff_dur_ms = max(12.0, min(4000.0, eff_dur_ms))

        # Attack sharpness (peak-to-RMS crest in first 30 ms)
        att_len = min(len(mono), int(sr * 0.030))
        att_rms = float(np.sqrt(np.mean(mono[:att_len] ** 2))) + 1e-9
        crest = float(np.max(np.abs(mono[:att_len])) / att_rms)

        # FFT of attack (0..50 ms) and body/full (0..450 ms)
        def band_profile(seg, n_fft=2048):
            if len(seg) < n_fft:
                buf = np.zeros(n_fft, dtype=np.float32)
                buf[:len(seg)] = seg
            else:
                buf = seg[:n_fft]
            win = np.hanning(len(buf)).astype(np.float32)
            mag = np.abs(np.fft.rfft(buf * win)) + 1e-9
            freqs = np.fft.rfftfreq(len(buf), 1.0 / sr)
            power = mag * mag
            tot_p = float(np.sum(power)) + 1e-12

            centroid = float(np.sum(freqs * power) / tot_p)
            flatness = float(np.exp(np.mean(np.log(mag))) / (np.mean(mag) + 1e-9))
            sub_ratio = float(np.sum(power[freqs < 160.0]) / tot_p)
            hi_ratio = float(np.sum(power[freqs > 2200.0]) / tot_p)

            # 10 log-spaced frequency bands from 30 Hz to 10500 Hz
            edges = np.geomspace(30.0, 10500.0, 11)
            bands = []
            for b in range(10):
                m = (freqs >= edges[b]) & (freqs < edges[b + 1])
                e = float(np.sum(power[m]) / tot_p)
                bands.append(math.log10(e + 1e-6))
            return centroid, flatness, sub_ratio, hi_ratio, bands

        att_seg = mono[:min(len(mono), int(sr * 0.055))]
        body_seg = mono[min(len(mono) - 1, int(sr * 0.035)) : min(len(mono), int(sr * 0.45))]
        if len(body_seg) < 128:
            body_seg = mono

        c_att, f_att, sub_att, hi_att, b_att = band_profile(att_seg, 2048)
        c_bod, f_bod, sub_bod, hi_bod, b_bod = band_profile(body_seg, 4096)

        # Brightness score (raw, will be rank-normalized per category)
        brightness = (
            0.55 * math.log2(max(40.0, c_att))
            + 0.25 * math.log2(max(40.0, c_bod))
            + 1.8 * hi_att
            + 1.2 * f_att
            - 1.4 * sub_bod
        )
        # Weight / Length score (raw, will be rank-normalized per category)
        weight_len = (
            0.75 * math.log2(eff_dur_ms)
            + 1.5 * sub_bod
            + 0.8 * sub_att
            - 0.15 * min(crest, 10.0)
        )

        # 24-dim feature vector for UMAP similarity
        feat = (
            b_att
            + b_bod
            + [
                math.log2(eff_dur_ms),
                math.log2(max(40.0, c_att)),
                f_att * 4.0,
                sub_bod * 4.0,
            ]
        )

        return {
            "p": full,
            "n": os.path.splitext(fn)[0],
            "k": pack_label,
            "c": cat,
            "cc0": 1 if is_cc0 else 0,
            "ms": int(round(eff_dur_ms)),
            "tr": round(trim_ms, 2),
            "an": round(anchor_ms, 2),
            "br": round(brightness, 4),
            "wl": round(weight_len, 4),
            "f": feat,
        }
    except Exception:
        return None


def rank_norm(vals):
    n = len(vals)
    if n <= 1:
        return np.full(n, 0.5, dtype=np.float32)
    order = np.argsort(vals, kind="mergesort")
    ranks = np.empty(n, dtype=np.float32)
    ranks[order] = np.linspace(0.015, 0.985, n, dtype=np.float32)
    return ranks


def compute_umap_2d(feats_mat):
    n = feats_mat.shape[0]
    if n < 6:
        x = np.linspace(0.1, 0.9, n, dtype=np.float32)
        y = np.full(n, 0.5, dtype=np.float32)
        return x, y

    # Standardize features
    mu = feats_mat.mean(axis=0, keepdims=True)
    sd = feats_mat.std(axis=0, keepdims=True) + 1e-6
    X = (feats_mat - mu) / sd

    try:
        import umap
        n_neighbors = min(25, max(5, n // 15))
        reducer = umap.UMAP(
            n_components=2,
            n_neighbors=n_neighbors,
            min_dist=0.18,
            metric="euclidean",
            random_state=42,
            low_memory=True,
        )
        emb = reducer.fit_transform(X)
    except Exception:
        # Fast SVD/PCA fallback
        _, _, vt = np.linalg.svd(X, full_matrices=False)
        emb = X @ vt[:2].T

    # Robust percentile normalization + slight rank blend so the 5x5 grid is well-populated
    out = []
    for dim in (0, 1):
        v = emb[:, dim].astype(np.float64)
        lo, hi = np.percentile(v, [1.5, 98.5])
        if hi <= lo + 1e-9:
            lin = np.full(n, 0.5)
        else:
            lin = np.clip((v - lo) / (hi - lo), 0.0, 1.0)
        rnk = rank_norm(v)
        # 65% metric UMAP structure + 35% rank spread keeps clusters crisp while filling all 25 cells!
        blended = np.clip(0.65 * lin + 0.35 * rnk, 0.015, 0.985).astype(np.float32)
        out.append(blended)
    return out[0], out[1]


def build_category_coords(records, indices):
    """Compute both Axes (ax, ay) and UMAP (ux, uy) for a category's subset of records."""
    if not indices:
        return []
    br = np.array([records[i]["br"] for i in indices], dtype=np.float64)
    wl = np.array([records[i]["wl"] for i in indices], dtype=np.float64)
    ax = rank_norm(br)
    ay = rank_norm(wl)

    feats = np.array([records[i]["f"] for i in indices], dtype=np.float32)
    ux, uy = compute_umap_2d(feats)

    entries = []
    for k, idx in enumerate(indices):
        entries.append([
            int(idx),
            round(float(ax[k]), 4),
            round(float(ay[k]), 4),
            round(float(ux[k]), 4),
            round(float(uy[k]), 4),
        ])
    return entries


def main():
    t0 = time.time()
    print("[1/3] Discovering drum one-shots...", flush=True)
    candidates = discover_samples()
    print(f"      Found {len(candidates)} candidate one-shots across all roots.", flush=True)

    print("[2/3] Extracting spectral & envelope features in parallel...", flush=True)
    workers = max(2, min(12, (os.cpu_count() or 4)))
    records = []
    with concurrent.futures.ProcessPoolExecutor(max_workers=workers) as ex:
        for res in ex.map(analyze_one, candidates, chunksize=32):
            if res is not None:
                records.append(res)
    print(f"      Analyzed {len(records)} valid drum one-shots in {time.time() - t0:.1f}s.", flush=True)

    # Group indices by category (plus composite categories: Kick includes 808/Sub, Hi-Hat (All) includes Closed+Open+Hat, All Drums includes everything)
    cat_indices = {c: [] for c in CATEGORIES}
    for idx, rec in enumerate(records):
        c = rec["c"]
        if c in cat_indices:
            cat_indices[c].append(idx)
        if c == "808 / Sub":
            cat_indices["Kick"].append(idx)
        if c in ("Closed Hat", "Open Hat"):
            cat_indices["Hi-Hat (All)"].append(idx)
        cat_indices["All Drums"].append(idx)

    print("[3/3] Computing 2D Axes & UMAP tone maps per category...", flush=True)
    maps = {}
    for c in CATEGORIES:
        t1 = time.time()
        idxs = cat_indices[c]
        # Cap "All Drums" UMAP to 6000 diverse samples if huge, keeping all individual categories uncapped
        if c == "All Drums" and len(idxs) > 6000:
            step = len(idxs) / 6000.0
            idxs = [idxs[int(i * step)] for i in range(6000)]
        maps[c] = build_category_coords(records, idxs)
        print(f"      {c:18s}: {len(maps[c]):5d} samples ({time.time() - t1:.1f}s)", flush=True)

    # Strip raw feature vectors before serializing compact JSON
    compact_samples = [
        {
            "p": r["p"],
            "n": r["n"],
            "k": r["k"],
            "c": r["c"],
            "cc0": r["cc0"],
            "ms": r["ms"],
            "tr": r["tr"],
            "an": r["an"],
        }
        for r in records
    ]

    payload = {
        "version": 1,
        "categories": CATEGORIES,
        "samples": compact_samples,
        "maps": maps,  # cat -> list of [sample_idx, ax, ay, ux, uy]
    }

    appdata_dir = os.path.join(os.environ.get("APPDATA", r"C:\Users\gubernetic\AppData\Roaming"), "DeepInTheWoods", "TNDrumCell")
    local_dir = r"c:\Users\gubernetic\Documents\Ableton\desktop composing\vst-drumcell\data"
    os.makedirs(appdata_dir, exist_ok=True)
    os.makedirs(local_dir, exist_ok=True)

    for out_dir in (appdata_dir, local_dir):
        out_path = os.path.join(out_dir, "drum_tonemap.json")
        with open(out_path, "w", encoding="utf-8") as f:
            json.dump(payload, f, separators=(",", ":"))
        print(f"Wrote {out_path} ({os.path.getsize(out_path) / 1e6:.2f} MB)", flush=True)

    print(f"TOTAL ANALYSIS TIME: {time.time() - t0:.1f}s", flush=True)


if __name__ == "__main__":
    main()
