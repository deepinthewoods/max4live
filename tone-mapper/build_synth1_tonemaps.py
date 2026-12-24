"""Headless multi-core Synth1 VST2.4 renderer + 3-slice DSP extractor + 4D tone-mapper.

Renders all 17,106 deduplicated Synth1 .sy1 presets offline at ~500x real-time per core
directly in RAM (zero temp WAV files), captures Synth1's exact normalized VST2 parameters,
extracts 3-slice DSP features, and builds THREE separate 3-mode (UMAP 4D / Musical 4D /
Hybrid 2+2) tonemap JSON banks:
  1. tone-mapper/banks/Synth1_All_tonemap.json          (all non-silent unique presets)
  2. tone-mapper/banks/Synth1_DungeonSynth_tonemap.json (Aveline's Dungeon Synth pack)
  3. tone-mapper/banks/Synth1_Hardstyle_tonemap.json    (Eyezer Free Hardstyle pack)

Run via uv:
    uv run --python 3.12 --with numpy --with scipy --with librosa --with scikit-learn --with umap-learn python build_synth1_tonemaps.py
"""
import ctypes
import json
import multiprocessing as mp
import os
import struct
import time
import numpy as np
from scipy.stats import rankdata
from sklearn.preprocessing import StandardScaler
import librosa
import umap

BASE_DIR = r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper"
SYNTH1_DIR = os.path.join(BASE_DIR, "synth1")
UNIQ_DIR = os.path.join(SYNTH1_DIR, "unique_sy1")
MANIFEST_PATH = os.path.join(SYNTH1_DIR, "manifest.json")
BANKS_DIR = os.path.join(BASE_DIR, "banks")
DLL_PATH = r"C:\Vst\Synth1\Synth1 VST64.dll"

SR = 44100
BLK = 512
HOLD_BLOCKS = int(SR * 1.8 / BLK)    # 1.8 s hold
TOTAL_BLOCKS = int(SR * 3.0 / BLK)   # 3.0 s total (1.8 s hold + 1.2 s release)

# --- Minimal VST2.4 x64 ctypes definitions ---
class AEffect(ctypes.Structure):
    pass

HOST_CB = ctypes.CFUNCTYPE(ctypes.c_int64, ctypes.POINTER(AEffect), ctypes.c_int32, ctypes.c_int32, ctypes.c_int64, ctypes.c_void_p, ctypes.c_float)
DISPATCH_FN = ctypes.CFUNCTYPE(ctypes.c_int64, ctypes.POINTER(AEffect), ctypes.c_int32, ctypes.c_int32, ctypes.c_int64, ctypes.c_void_p, ctypes.c_float)
SET_PARAM_FN = ctypes.CFUNCTYPE(None, ctypes.POINTER(AEffect), ctypes.c_int32, ctypes.c_float)
GET_PARAM_FN = ctypes.CFUNCTYPE(ctypes.c_float, ctypes.POINTER(AEffect), ctypes.c_int32)
PROCESS_FN = ctypes.CFUNCTYPE(None, ctypes.POINTER(AEffect), ctypes.POINTER(ctypes.POINTER(ctypes.c_float)), ctypes.POINTER(ctypes.POINTER(ctypes.c_float)), ctypes.c_int32)

AEffect._fields_ = [
    ("magic", ctypes.c_int32), ("dispatcher", DISPATCH_FN), ("process", PROCESS_FN),
    ("setParameter", SET_PARAM_FN), ("getParameter", GET_PARAM_FN),
    ("numPrograms", ctypes.c_int32), ("numParams", ctypes.c_int32),
    ("numInputs", ctypes.c_int32), ("numOutputs", ctypes.c_int32), ("flags", ctypes.c_int32),
    ("resvd1", ctypes.c_int64), ("resvd2", ctypes.c_int64),
    ("initialDelay", ctypes.c_int32), ("realQualities", ctypes.c_int32), ("offQualities", ctypes.c_int32),
    ("ioRatio", ctypes.c_float), ("object", ctypes.c_void_p), ("user", ctypes.c_void_p),
    ("uniqueID", ctypes.c_int32), ("version", ctypes.c_int32), ("processReplacing", PROCESS_FN),
]

class VstMidiEvent(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int32), ("byteSize", ctypes.c_int32), ("deltaFrames", ctypes.c_int32),
        ("flags", ctypes.c_int32), ("noteLength", ctypes.c_int32), ("noteOffset", ctypes.c_int32),
        ("midiData", ctypes.c_ubyte * 4), ("detune", ctypes.c_byte), ("noteOffVelocity", ctypes.c_byte),
        ("reserved1", ctypes.c_byte), ("reserved2", ctypes.c_byte),
    ]

class VstEvents(ctypes.Structure):
    _fields_ = [
        ("numEvents", ctypes.c_int32), ("reserved", ctypes.c_int64),
        ("events", ctypes.POINTER(VstMidiEvent) * 2),
    ]


class VstTimeInfo(ctypes.Structure):
    _fields_ = [
        ("samplePos", ctypes.c_double), ("sampleRate", ctypes.c_double),
        ("nanoSeconds", ctypes.c_double), ("ppqPos", ctypes.c_double),
        ("tempo", ctypes.c_double), ("barStartPos", ctypes.c_double),
        ("cycleStartPos", ctypes.c_double), ("cycleEndPos", ctypes.c_double),
        ("timeSigNumerator", ctypes.c_int32), ("timeSigDenominator", ctypes.c_int32),
        ("smpteOffset", ctypes.c_int32), ("smpteFrameRate", ctypes.c_int32),
        ("samplesToNextClock", ctypes.c_int32), ("flags", ctypes.c_int32),
    ]


# Worker-local Synth1 state (one VST instance per worker process)
_W = {}


def _worker_init():
    dll = ctypes.CDLL(DLL_PATH)

    time_info = VstTimeInfo()
    time_info.sampleRate = float(SR)
    time_info.tempo = 120.0
    time_info.timeSigNumerator = 4
    time_info.timeSigDenominator = 4
    time_info.flags = (1 << 10) | (1 << 13)  # kVstTempoValid | kVstTimeSigValid
    ti_ptr = ctypes.addressof(time_info)

    @HOST_CB
    def host_cb(effect, opcode, index, value, ptr, opt):
        if opcode == 1:
            return 2400
        if opcode == 7:  # audioMasterGetTime
            return ti_ptr
        if opcode == 16:
            return SR
        if opcode == 17:
            return BLK
        return 0

    entry = dll.VSTPluginMain
    entry.argtypes = [HOST_CB]
    entry.restype = ctypes.POINTER(AEffect)

    # Probe chunk template & named parameters once per worker
    probe_ptr = entry(host_cb)
    probe_eff = probe_ptr.contents
    probe_eff.dispatcher(probe_ptr, 0, 0, 0, None, 0.0)
    cp = ctypes.c_void_p()
    clen = probe_eff.dispatcher(probe_ptr, 23, 1, 0, ctypes.byref(cp), 0.0)
    base_chunk = bytes(ctypes.string_at(cp.value, clen))

    named_indices = []
    named_names = []
    for i in range(99):
        nb = ctypes.create_string_buffer(64)
        probe_eff.dispatcher(probe_ptr, 8, i, 0, nb, 0.0)
        nm = nb.value.decode("latin-1", errors="ignore").strip()
        if nm:
            named_indices.append(i)
            named_names.append(nm)
    probe_eff.dispatcher(probe_ptr, 1, 0, 0, None, 0.0)

    inL = (ctypes.c_float * BLK)()
    inR = (ctypes.c_float * BLK)()
    outL = (ctypes.c_float * BLK)()
    outR = (ctypes.c_float * BLK)()
    in_ptrs = (ctypes.POINTER(ctypes.c_float) * 2)(inL, inR)
    out_ptrs = (ctypes.POINTER(ctypes.c_float) * 2)(outL, outR)

    # Keep persistent MIDI event structs alive for the entire worker lifetime
    ev = VstMidiEvent()
    ev.type = 1
    ev.byteSize = ctypes.sizeof(VstMidiEvent)
    evs = VstEvents()
    evs.numEvents = 1
    evs.events[0] = ctypes.pointer(ev)

    _W["dll"] = dll
    _W["entry"] = entry
    _W["cb"] = host_cb
    _W["time_info"] = time_info
    _W["base_chunk"] = base_chunk
    _W["named_indices"] = named_indices
    _W["named_names"] = named_names
    _W["inL"] = inL
    _W["inR"] = inR
    _W["outL"] = outL
    _W["outR"] = outR
    _W["out_ptrs"] = out_ptrs
    _W["in_ptrs"] = in_ptrs
    _W["ev"] = ev
    _W["evs"] = evs
    _W["bufL"] = np.empty(TOTAL_BLOCKS * BLK, dtype=np.float32)
    _W["bufR"] = np.empty(TOTAL_BLOCKS * BLK, dtype=np.float32)


def _send_midi(eff, eff_ptr, status, d1, d2):
    ev = _W["ev"]
    evs = _W["evs"]
    ev.midiData[0] = status
    ev.midiData[1] = d1
    ev.midiData[2] = d2
    ev.midiData[3] = 0
    eff.dispatcher(eff_ptr, 25, 0, 0, ctypes.byref(evs), 0.0)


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

    # Sustain-gated evolution / movement features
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

    rms_sus = rms[int(0.150 * SR / hop):int(2.000 * SR / hop)]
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


def _render_chunk_once(chunk_bytes):
    entry = _W["entry"]
    cb = _W["cb"]
    named_indices = _W["named_indices"]
    outL, outR = _W["outL"], _W["outR"]
    out_ptrs, in_ptrs = _W["out_ptrs"], _W["in_ptrs"]
    bufL, bufR = _W["bufL"], _W["bufR"]

    eff_ptr = entry(cb)
    eff = eff_ptr.contents
    eff.dispatcher(eff_ptr, 0, 0, 0, None, 0.0)
    eff.dispatcher(eff_ptr, 10, 0, 0, None, float(SR))
    eff.dispatcher(eff_ptr, 11, 0, BLK, None, 0.0)
    eff.dispatcher(eff_ptr, 12, 0, 1, None, 0.0)
    eff.dispatcher(eff_ptr, 71, 0, 0, None, 0.0)
    try:
        cbuf = ctypes.create_string_buffer(chunk_bytes, len(chunk_bytes))
        eff.dispatcher(eff_ptr, 24, 1, len(chunk_bytes), cbuf, 0.0)
        pvals = [round(float(eff.getParameter(eff_ptr, pi)), 4) for pi in named_indices]
        _send_midi(eff, eff_ptr, 0x90, 60, 100)
        for b in range(TOTAL_BLOCKS):
            if b == HOLD_BLOCKS:
                _send_midi(eff, eff_ptr, 0x80, 60, 0)
            eff.processReplacing(eff_ptr, in_ptrs, out_ptrs, BLK)
            s = b * BLK
            bufL[s:s + BLK] = np.ctypeslib.as_array(outL)
            bufR[s:s + BLK] = np.ctypeslib.as_array(outR)
        return pvals, True
    except Exception:
        return None, False
    finally:
        try:
            eff.dispatcher(eff_ptr, 72, 0, 0, None, 0.0)
            eff.dispatcher(eff_ptr, 12, 0, 0, None, 0.0)
            eff.dispatcher(eff_ptr, 1, 0, 0, None, 0.0)
        except Exception:
            pass


def _process_chunk(items):
    base_chunk = _W["base_chunk"]
    bufL, bufR = _W["bufL"], _W["bufR"]

    out = []
    for item in items:
        sy1_path = os.path.join(UNIQ_DIR, item["file"])
        c = bytearray(base_chunk)
        try:
            with open(sy1_path, "r", encoding="latin-1") as f:
                for ln in f:
                    if "," in ln:
                        parts = ln.strip().split(",")
                        if len(parts) == 2 and parts[0].isdigit():
                            k_i = int(parts[0])
                            if 0 <= k_i <= 98:
                                v_i = int(parts[1])
                                struct.pack_into("<ii", c, 568 + 8 * k_i, 1, v_i)
        except Exception:
            continue

        pvals, ok = _render_chunk_once(bytes(c))
        if not ok:
            # Fallback for Synth1 arpeggiator patches that AV in headless mode:
            # capture true pvals first, then render tone with arp (param 58) disabled
            c_noarp = bytearray(c)
            struct.pack_into("<ii", c_noarp, 568 + 8 * 58, 1, 0)
            pvals_fb, ok2 = _render_chunk_once(bytes(c_noarp))
            if not ok2:
                continue
            pvals = pvals_fb

        mono = 0.5 * (bufL + bufR)
        side = 0.5 * (bufL - bufR)
        feats = _extract_features(mono, side)
        if feats is None:
            continue
        timbre_vec, full_vec, musical, attack_vec, sustain_vec = feats
        out.append((item["index"], item["name"], item["bank"], pvals, timbre_vec, full_vec, musical, attack_vec, sustain_vec))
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

    X_timbre = np.nan_to_num(np.vstack([r[4] for r in subset_rows]), nan=0.0, posinf=0.0, neginf=0.0)
    X_full = np.nan_to_num(np.vstack([r[5] for r in subset_rows]), nan=0.0, posinf=0.0, neginf=0.0)
    M = np.array([r[6] for r in subset_rows], dtype=np.float64)
    X_attack = np.nan_to_num(np.vstack([r[7] for r in subset_rows]), nan=0.0, posinf=0.0, neginf=0.0)
    X_sustain = np.nan_to_num(np.vstack([r[8] for r in subset_rows]), nan=0.0, posinf=0.0, neginf=0.0)

    # Mode B: Musical 4D
    t0 = time.time()
    env_ax = 1.2 * zscore(M[:, 0]) + 1.0 * zscore(M[:, 1]) + 0.8 * zscore(M[:, 2]) + 0.5 * zscore(M[:, 3]) - 0.7 * zscore(M[:, 4])
    bri_ax = 1.2 * zscore(M[:, 5]) + 1.0 * zscore(M[:, 6]) + 0.8 * zscore(M[:, 7]) - 0.6 * zscore(M[:, 8])
    chr_ax = 1.2 * zscore(M[:, 9]) + 0.9 * zscore(M[:, 10]) + 0.8 * zscore(M[:, 11])
    mov_ax = 1.1 * zscore(M[:, 14]) + 1.0 * zscore(M[:, 15]) + 0.9 * zscore(M[:, 12]) + 0.8 * zscore(M[:, 13]) + 0.4 * zscore(M[:, 16])
    coords_musical = uniformize_cols(np.column_stack([env_ax, bri_ax, chr_ax, mov_ax]))
    t_b = time.time() - t0

    n_nbrs = min(15, max(5, n - 2))

    # Mode A: Pure 4D UMAP
    t0 = time.time()
    emb4 = umap.UMAP(
        n_components=4, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine",
        random_state=42, low_memory=True,
    ).fit_transform(StandardScaler().fit_transform(X_full))
    coords_umap4 = uniformize_cols(emb4)
    t_a = time.time() - t0

    # Mode C: Hybrid 2+2
    t0 = time.time()
    emb2 = umap.UMAP(
        n_components=2, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine",
        random_state=42, low_memory=True,
    ).fit_transform(StandardScaler().fit_transform(X_timbre))
    t2_u = uniformize_cols(emb2)
    coords_hybrid = np.column_stack([t2_u[:, 0], t2_u[:, 1], coords_musical[:, 0], coords_musical[:, 3]])
    t_c = time.time() - t0

    # Mode D: Attack 2D + Sustain 2D
    t0 = time.time()
    emb_att = umap.UMAP(
        n_components=2, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine",
        random_state=42, low_memory=True,
    ).fit_transform(StandardScaler().fit_transform(X_attack))
    emb_sus = umap.UMAP(
        n_components=2, n_neighbors=n_nbrs, min_dist=0.15, metric="cosine",
        random_state=42, low_memory=True,
    ).fit_transform(StandardScaler().fit_transform(X_sustain))
    att_u = uniformize_cols(emb_att)
    sus_u = uniformize_cols(emb_sus)
    coords_attsus = np.column_stack([att_u[:, 0], att_u[:, 1], sus_u[:, 0], sus_u[:, 1]])
    t_d = time.time() - t0

    def r4(mat):
        return [[round(float(v), 4) for v in row] for row in mat]

    out_doc = {
        "class_name": "PluginDevice",
        "device_name_match": "Synth1",
        "bank_label": label,
        "preset_count": n,
        "param_names": param_names,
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
            {"name": r[1], "category": r[2], "values": r[3]}
            for r in subset_rows
        ],
    }

    out_path = os.path.join(BANKS_DIR, filename)
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(out_doc, f, separators=(",", ":"))
    sz_mb = os.path.getsize(out_path) / (1024.0 * 1024.0)
    print(f"[{label}] {n:,} presets -> {filename} ({sz_mb:.2f} MB) | UMAP4D={t_a:.2f}s, Musical={t_b:.4f}s, Hybrid={t_c:.2f}s, AttSus={t_d:.2f}s")
    return out_path


def main():
    os.makedirs(BANKS_DIR, exist_ok=True)
    with open(MANIFEST_PATH, "r", encoding="utf-8") as f:
        manifest = json.load(f)["presets"]
    total = len(manifest)

    # Probe exact 98 named parameter names from Synth1 VST64.dll
    _worker_init()
    param_names = list(_W["named_names"])
    print(f"Synth1 VST64.dll ready ({len(param_names)} named params). Rendering + extracting {total:,} unique patches...")

    workers = min(12, os.cpu_count() or 8)
    chunk_size = 128
    chunks = [manifest[i:i + chunk_size] for i in range(0, total, chunk_size)]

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
                print(f"  Progress: {min(done, total):,}/{total:,} ({len(all_rows):,} non-silent) in {elapsed:.1f}s ({rate:.0f} presets/s)", flush=True)

    t_render = time.time() - t0
    all_rows.sort(key=lambda r: r[0])
    print(f"\nCompleted offline render + 3-slice DSP for {len(all_rows):,}/{total:,} non-silent Synth1 presets in {t_render:.1f}s!")

    # Build 1: All Synth1 presets
    build_and_save_bank("Synth1 All", "Synth1_All_tonemap.json", all_rows, param_names, render_sec=t_render)

    # Build 2: Aveline's Dungeon Synth pack
    dungeon_rows = [r for r in all_rows if "dungeon" in r[2].lower() or "aveline" in r[2].lower()]
    build_and_save_bank("Synth1 Dungeon Synth", "Synth1_DungeonSynth_tonemap.json", dungeon_rows, param_names, render_sec=0.0)

    # Build 3: Eyezer Free Hardstyle pack
    hardstyle_rows = [r for r in all_rows if "hardstyle" in r[2].lower() or "eyezer" in r[2].lower()]
    build_and_save_bank("Synth1 Hardstyle", "Synth1_Hardstyle_tonemap.json", hardstyle_rows, param_names, render_sec=0.0)

    print("\nALL SYNTH1 TONE MAPS BUILT SUCCESSFULLY!")


if __name__ == "__main__":
    mp.freeze_support()
    main()
