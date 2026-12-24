"""Acoustic interpolation benchmark on Synth1 (Subtractive, 16,368 presets) via ctypes VST2."""
import ctypes
import json
from pathlib import Path
import numpy as np
import librosa

SR, BLK = 44100, 512
HOLD_BLOCKS = int(SR * 1.1 / BLK)
TOTAL_BLOCKS = int(SR * 1.5 / BLK)
BANKS_DIR = Path(r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper\banks")
DLL_PATH = r"C:\Vst\Synth1\Synth1 VST64.dll"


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
    _fields_ = [("numEvents", ctypes.c_int32), ("reserved", ctypes.c_int64), ("events", ctypes.POINTER(VstMidiEvent) * 2)]


class VstTimeInfo(ctypes.Structure):
    _fields_ = [
        ("samplePos", ctypes.c_double), ("sampleRate", ctypes.c_double), ("nanoSeconds", ctypes.c_double),
        ("ppqPos", ctypes.c_double), ("tempo", ctypes.c_double), ("barStartPos", ctypes.c_double),
        ("cycleStartPos", ctypes.c_double), ("cycleEndPos", ctypes.c_double),
        ("timeSigNumerator", ctypes.c_int32), ("timeSigDenominator", ctypes.c_int32),
        ("smpteOffset", ctypes.c_int32), ("smpteFrameRate", ctypes.c_int32),
        ("samplesToNextClock", ctypes.c_int32), ("flags", ctypes.c_int32),
    ]


time_info = VstTimeInfo()
time_info.sampleRate = float(SR)
time_info.tempo = 120.0
time_info.timeSigNumerator = 4
time_info.timeSigDenominator = 4
time_info.flags = 0x200 | 0x400 | 0x2000


@HOST_CB
def host_cb(effect, opcode, index, value, ptr, opt):
    if opcode == 1:
        return 2400
    if opcode == 7:
        return ctypes.addressof(time_info)
    if opcode == 16:
        return SR
    if opcode == 17:
        return BLK
    return 0


dll = ctypes.CDLL(DLL_PATH)
entry = dll.VSTPluginMain
entry.argtypes = [HOST_CB]
entry.restype = ctypes.POINTER(AEffect)
eff = entry(host_cb)
disp = eff.contents.dispatcher
setp = eff.contents.setParameter
proc = eff.contents.processReplacing
disp(eff, 0, 0, 0, None, 0.0)
disp(eff, 10, 0, 0, None, float(SR))
disp(eff, 11, 0, BLK, None, 0.0)
disp(eff, 12, 0, 1, None, 0.0)

vst_by_name = {}
buf = ctypes.create_string_buffer(64)
for idx in range(eff.contents.numParams):
    buf.value = b""
    disp(eff, 8, idx, 0, buf, 0.0)
    nm = buf.value.decode("latin-1", errors="ignore").strip().lower()
    if nm and nm not in vst_by_name:
        vst_by_name[nm] = idx

inL = (ctypes.c_float * BLK)()
inR = (ctypes.c_float * BLK)()
outL = (ctypes.c_float * BLK)()
outR = (ctypes.c_float * BLK)()
in_ptrs = (ctypes.POINTER(ctypes.c_float) * 2)(inL, inR)
out_ptrs = (ctypes.POINTER(ctypes.c_float) * 2)(outL, outR)
ev = VstMidiEvent()
ev.type = 1
ev.byteSize = ctypes.sizeof(VstMidiEvent)
evs = VstEvents()
evs.numEvents = 1
evs.events[0] = ctypes.pointer(ev)


def send_midi(status, d1, d2):
    ev.midiData[0] = status
    ev.midiData[1] = d1
    ev.midiData[2] = d2
    disp(eff, 25, 0, 0, ctypes.byref(evs), 0.0)


with open(BANKS_DIR / "Synth1_All_tonemap.json", "r", encoding="utf-8") as f:
    bank = json.load(f)

coords = np.array(bank["modes"]["hybrid2p2"]["coords"], dtype=np.float64)
presets = bank["presets"]
pnames = bank["param_names"]
disc = np.array(bank.get("discrete", [False] * len(pnames)), dtype=bool)
n = len(presets)
primary_names = ["osc1 shape", "osc2 shape", "filter type", "osc2 ring modulation", "osc2 sync"]
primary_idx = [i for i, nm in enumerate(pnames) if nm.lower() in primary_names]
bind = [(k, vst_by_name[nm.lower()]) for k, nm in enumerate(pnames) if nm.lower() in vst_by_name]
print(f"[Synth1] {n} presets, bound {len(bind)}/{len(pnames)}, primary_topo={[(i, pnames[i]) for i in primary_idx]}")


def get_vals(idx):
    return np.array(presets[idx]["values"], dtype=np.float64)


def render_vec(vec):
    e_ptr = entry(host_cb)
    e = e_ptr.contents
    d = e.dispatcher
    d(e_ptr, 0, 0, 0, None, 0.0)
    d(e_ptr, 10, 0, 0, None, float(SR))
    d(e_ptr, 11, 0, BLK, None, 0.0)
    d(e_ptr, 12, 0, 1, None, 0.0)
    for k, vi in bind:
        e.setParameter(e_ptr, vi, float(np.clip(vec[k], 0.0, 1.0)))
    for _ in range(4):
        e.processReplacing(e_ptr, in_ptrs, out_ptrs, BLK)
    ev.midiData[0] = 0x90; ev.midiData[1] = 60; ev.midiData[2] = 100
    d(e_ptr, 25, 0, 0, ctypes.byref(evs), 0.0)
    mono = np.empty(TOTAL_BLOCKS * BLK, dtype=np.float32)
    for b in range(TOTAL_BLOCKS):
        if b == HOLD_BLOCKS:
            ev.midiData[0] = 0x80; ev.midiData[1] = 60; ev.midiData[2] = 0
            d(e_ptr, 25, 0, 0, ctypes.byref(evs), 0.0)
        e.processReplacing(e_ptr, in_ptrs, out_ptrs, BLK)
        mono[b * BLK : (b + 1) * BLK] = 0.5 * (np.ctypeslib.as_array(outL) + np.ctypeslib.as_array(outR))
    d(e_ptr, 12, 0, 0, None, 0.0)
    d(e_ptr, 1, 0, 0, None, 0.0)
    pk = float(np.max(np.abs(mono)))
    if pk < 1e-3 or not np.isfinite(pk):
        return None, pk
    y = np.nan_to_num(mono / (pk + 1e-9))
    S = np.abs(librosa.stft(y[: int(1.1 * SR)], n_fft=2048, hop_length=512)) + 1e-9
    mfcc = np.mean(librosa.feature.mfcc(S=librosa.power_to_db(S ** 2), sr=SR, n_mfcc=14)[1:], axis=1)
    cent = float(np.log2(np.mean(librosa.feature.spectral_centroid(S=S, sr=SR)) + 40.0))
    flat = float(np.log10(np.mean(librosa.feature.spectral_flatness(S=S)) + 1e-5))
    rms = librosa.feature.rms(y=y, frame_length=1024, hop_length=256)[0]
    feat = np.concatenate([
        mfcc / 25.0,
        [cent, flat],
        np.array([np.mean(rms[:25]), np.mean(rms[25:120]), np.mean(rms[120:200])]) * 3.0,
    ])
    return feat, pk


rng = np.random.default_rng(77)
anchors = rng.choice(n, size=140, replace=False)
methods = ["naive_idw", "disc_compat_idw", "same_topo_knn"]
stats = {m: {"mid_err": [], "detour": [], "silent": 0, "outlier": 0} for m in methods}
tested = 0
for anc in anchors:
    if tested >= 50:
        break
    d_all = np.linalg.norm(coords - coords[anc], axis=1)
    cand = np.argpartition(d_all, 64)[:64]
    cand = cand[np.argsort(d_all[cand])]
    nb1 = cand[1]
    q = 0.55 * coords[anc] + 0.45 * coords[nb1]
    vA, vB = get_vals(anc), get_vals(nb1)
    fA, _ = render_vec(vA)
    fB, _ = render_vec(vB)
    if fA is None or fB is None:
        continue
    dAB = float(np.linalg.norm(fA - fB))
    if dAB < 0.15:
        continue
    dq = np.linalg.norm(coords[cand] - q, axis=1)
    ord_q = np.argsort(dq)
    cand_q = cand[ord_q]
    dq_q = dq[ord_q]
    v_anchor = get_vals(cand_q[0])

    # 1. Naive IDW
    w1 = 1.0 / np.power(dq_q[:4] + 1e-4, 2.5)
    w1 /= w1.sum()
    v1 = sum(wt * get_vals(i) for i, wt in zip(cand_q[:4], w1))
    v1[disc] = v_anchor[disc]

    # 2. Discrete-compat IDW
    pool = cand_q[:16]
    dp = dq_q[:16]
    vp = [get_vals(i) for i in pool]
    w2 = np.array([
        np.exp(
            -6.0 * float(np.mean(np.abs(vj[disc] - v_anchor[disc]) > 0.02))
            - 3.0 * float(any(abs(vj[pi] - v_anchor[pi]) > 0.02 for pi in primary_idx))
        )
        / np.power(dp[j] + 1e-4, 2.5)
        for j, vj in enumerate(vp)
    ])
    w2 /= w2.sum() + 1e-12
    v2 = sum(wt * vj for vj, wt in zip(vp, w2))
    v2[disc] = v_anchor[disc]

    # 3. Same-topo K-NN
    r_cap = max(0.08, 3.0 * float(dq_q[1]))
    same, sd = [], []
    for j in range(min(48, len(cand_q))):
        if j > 0 and dq_q[j] > r_cap:
            break
        vj = get_vals(cand_q[j])
        if all(abs(vj[pi] - v_anchor[pi]) <= 0.02 for pi in primary_idx):
            same.append(vj)
            sd.append(dq_q[j])
        if len(same) >= 4:
            break
    w3 = 1.0 / np.power(np.array(sd) + 1e-4, 2.5)
    w3 /= w3.sum()
    v3 = sum(wt * vj for vj, wt in zip(same, w3))
    v3[disc] = v_anchor[disc]

    f_mid = 0.55 * fA + 0.45 * fB
    for mn, vm in [("naive_idw", v1), ("disc_compat_idw", v2), ("same_topo_knn", v3)]:
        fm, pkm = render_vec(vm)
        if fm is None or pkm < 0.01:
            stats[mn]["silent"] += 1
            continue
        err = float(np.linalg.norm(fm - f_mid))
        det = max(float(np.linalg.norm(fm - fA)), float(np.linalg.norm(fm - fB))) / (dAB + 1e-6)
        stats[mn]["mid_err"].append(err)
        stats[mn]["detour"].append(det)
        if det > 1.35:
            stats[mn]["outlier"] += 1
    tested += 1

print(f"Evaluated {tested} real Synth1 acoustic midpoints:")
for mn in methods:
    st = stats[mn]
    me = float(np.mean(st["mid_err"]))
    dt = float(np.mean(st["detour"]))
    op = 100.0 * st["outlier"] / tested
    sp = 100.0 * st["silent"] / tested
    print(f"  {mn:<18} | MidErr={me:.3f} | Detour={dt:.3f} | Outlier={op:.1f}% | Silent={sp:.1f}%")
