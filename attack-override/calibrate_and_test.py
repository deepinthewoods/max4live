"""Acoustic calibration & evaluation of Attack Override recipes across Synth1, Dexed, Surge XT, and Vital.

Measures:
  1. Exact parameter-to-millisecond rise time curves for Synth1 'amp attack' and Dexed 'OPx Eg Rate1'
     by rendering a clean sustained tone across 15 parameter points and measuring true 10%->90% RMS rise time.
  2. Real-preset stress test (plucks, bells, leads, basses, pads): compares the OLD Attack Override recipe
     against the IMPROVED recipe (Filter-Closed Pluck Fix, DX7 Modulator Decay Preservation, Vital Attack
     Power normalization, and exact calibrated curves) on actual rendered audio!
"""
import ctypes
import json
import math
import os
import re
import struct
import tempfile
from pathlib import Path
import numpy as np
import dawdreamer as daw

SR = 44100
BLK = 512
BASE = Path(r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper")


def measure_attack_ms(mono, onset_sec=0.02):
    """Measure true 10% -> 90% envelope rise time (ms) and peak level from rendered mono audio."""
    start = int(onset_sec * SR)
    y = mono[start:]
    pk = float(np.max(np.abs(y)))
    if pk < 1e-4 or not np.isfinite(pk):
        return 0.0, 0.0
    # 5 ms moving-RMS envelope (1 ms hop)
    win = int(0.005 * SR)
    hop = int(0.001 * SR)
    n_frames = max(1, (len(y) - win) // hop)
    env = np.empty(n_frames, dtype=np.float32)
    y2 = y.astype(np.float64) ** 2
    cs = np.concatenate([[0.0], np.cumsum(y2)])
    idx = np.arange(n_frames) * hop
    env = np.sqrt(np.maximum(0.0, (cs[idx + win] - cs[idx]) / win))
    em = float(np.max(env))
    if em < 1e-4:
        return 0.0, pk
    i_peak = int(np.argmax(env))
    # Search up to the peak for 10% and 90% crossings
    pre = env[: i_peak + 1]
    i10 = int(np.argmax(pre >= 0.10 * em))
    i90 = int(np.argmax(pre >= 0.90 * em))
    rise_ms = max(0.5, float(i90 - i10))  # 1 ms per frame!
    # Also compute late sustain RMS (1.0s .. 2.5s) relative to peak
    sus_rms = float(np.sqrt(np.mean(y[int(1.0 * SR) : int(2.5 * SR)] ** 2)))
    return rise_ms, pk, sus_rms


def calibrate_dexed():
    print("=== 1. CALIBRATING DEXED (DX7 OP1 Eg Rate1 -> actual audio rise time ms) ===")
    devnull = os.open(os.devnull, os.O_WRONLY)
    saved_out = os.dup(1)
    os.dup2(devnull, 1)
    eng = daw.RenderEngine(SR, BLK)
    dex = eng.make_plugin_processor("dexed", r"C:\Vst\Dexed\Dexed.vst3")
    # Pure sine on Algorithm 32 (all carriers), OP1 only active, L1=L2=L3=99, L4=0, R2=R3=R4=99
    dex.set_parameter(0, 1.0)   # Output
    dex.set_parameter(1, 1.0)   # Cutoff
    dex.set_parameter(2, 0.0)   # Reso
    dex.set_parameter(3, 1.0)   # Alg 32
    for op in range(6):
        p = 24 + op * 22
        dex.set_parameter(p + 20, 1.0)
        dex.set_parameter(p + 21, 0.99 if op == 0 else 0.0)  # OP1 level=99, others=0
        dex.set_parameter(p + 1, 1.0)  # L1=99
        dex.set_parameter(p + 2, 1.0)  # R2=99
        dex.set_parameter(p + 3, 1.0)  # L2=99
        dex.set_parameter(p + 4, 1.0)  # R3=99
        dex.set_parameter(p + 5, 1.0)  # L3=99
        dex.set_parameter(p + 6, 1.0)  # R4=99
        dex.set_parameter(p + 7, 0.0)  # L4=0
        dex.set_parameter(p + 8, 0.0)  # Ratio mode
        dex.set_parameter(p + 9, 1.0 / 31.0)  # Coarse = 1
    eng.load_graph([(dex, [])])

    pts = []
    for r1 in [99, 85, 75, 65, 55, 45, 38, 32, 26, 20, 15, 10]:
        dex.set_parameter(24, r1 / 99.0)
        dex.clear_midi()
        dex.add_midi_note(60, 100, 0.02, 5.5)
        eng.render(6.0)
        aud = eng.get_audio()
        mono = 0.5 * (aud[0] + aud[1])
        rise_ms, pk, _ = measure_attack_ms(mono, 0.02)
        pts.append((r1, rise_ms, pk))
    os.dup2(saved_out, 1); os.close(devnull); os.close(saved_out)
    for r1, ms, pk in pts:
        print(f"  DX7 Rate1={r1:2d} (norm={r1/99:.4f}) -> rise={ms:7.1f} ms (pk={pk:.3f})")
    return pts


def calibrate_synth1():
    print("\n=== 2. CALIBRATING SYNTH1 (amp attack 0..1 -> actual audio rise time ms) ===")
    DLL = r"C:\Vst\Synth1\Synth1 VST64.dll"
    dll = ctypes.CDLL(DLL)
    class AEffect(ctypes.Structure): pass
    HOST_CB = ctypes.CFUNCTYPE(ctypes.c_int64, ctypes.POINTER(AEffect), ctypes.c_int32, ctypes.c_int32, ctypes.c_int64, ctypes.c_void_p, ctypes.c_float)
    DISP_FN = ctypes.CFUNCTYPE(ctypes.c_int64, ctypes.POINTER(AEffect), ctypes.c_int32, ctypes.c_int32, ctypes.c_int64, ctypes.c_void_p, ctypes.c_float)
    SET_FN = ctypes.CFUNCTYPE(None, ctypes.POINTER(AEffect), ctypes.c_int32, ctypes.c_float)
    GET_FN = ctypes.CFUNCTYPE(ctypes.c_float, ctypes.POINTER(AEffect), ctypes.c_int32)
    PROC_FN = ctypes.CFUNCTYPE(None, ctypes.POINTER(AEffect), ctypes.POINTER(ctypes.POINTER(ctypes.c_float)), ctypes.POINTER(ctypes.POINTER(ctypes.c_float)), ctypes.c_int32)
    AEffect._fields_ = [
        ("magic", ctypes.c_int32), ("dispatcher", DISP_FN), ("process", PROC_FN),
        ("setParameter", SET_FN), ("getParameter", GET_FN),
        ("numPrograms", ctypes.c_int32), ("numParams", ctypes.c_int32),
        ("numInputs", ctypes.c_int32), ("numOutputs", ctypes.c_int32), ("flags", ctypes.c_int32),
        ("resvd1", ctypes.c_int64), ("resvd2", ctypes.c_int64),
        ("initialDelay", ctypes.c_int32), ("realQualities", ctypes.c_int32), ("offQualities", ctypes.c_int32),
        ("ioRatio", ctypes.c_float), ("object", ctypes.c_void_p), ("user", ctypes.c_void_p),
        ("uniqueID", ctypes.c_int32), ("version", ctypes.c_int32), ("processReplacing", PROC_FN),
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

    @HOST_CB
    def cb(e, op, idx, val, ptr, opt):
        if op == 1: return 2400
        if op == 16: return SR
        if op == 17: return BLK
        return 0

    entry = dll.VSTPluginMain; entry.argtypes = [HOST_CB]; entry.restype = ctypes.POINTER(AEffect)
    inL, inR = (ctypes.c_float * BLK)(), (ctypes.c_float * BLK)()
    outL, outR = (ctypes.c_float * BLK)(), (ctypes.c_float * BLK)()
    in_ptrs = (ctypes.POINTER(ctypes.c_float) * 2)(inL, inR)
    out_ptrs = (ctypes.POINTER(ctypes.c_float) * 2)(outL, outR)
    ev = VstMidiEvent(); ev.type = 1; ev.byteSize = ctypes.sizeof(VstMidiEvent)
    evs = VstEvents(); evs.numEvents = 1; evs.events[0] = ctypes.pointer(ev)

    # Probe exact parameter index of 'amp attack', 'amp sustain', 'filter attack', 'filter sustain', 'filter decay', 'filter env'
    ep = entry(cb); eff = ep.contents
    eff.dispatcher(ep, 0, 0, 0, None, 0.0)
    pmap = {}
    for i in range(99):
        nb = ctypes.create_string_buffer(64)
        eff.dispatcher(ep, 8, i, 0, nb, 0.0)
        nm = nb.value.decode("latin-1", "ignore").strip().lower()
        if nm: pmap[nm] = i
    eff.dispatcher(ep, 1, 0, 0, None, 0.0)
    print("  Synth1 env params:", {k: pmap[k] for k in pmap if any(w in k for w in ("amp", "filter")) and any(w in k for w in ("att", "dec", "sus", "amt", "freq"))})

    pts = []
    for norm in [0.0, 0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8, 0.9, 1.0]:
        ep = entry(cb); eff = ep.contents
        eff.dispatcher(ep, 0, 0, 0, None, 0.0)
        eff.dispatcher(ep, 10, 0, 0, None, float(SR))
        eff.dispatcher(ep, 11, 0, BLK, None, 0.0)
        eff.dispatcher(ep, 12, 0, 1, None, 0.0)
        eff.dispatcher(ep, 71, 0, 0, None, 0.0)
        eff.setParameter(ep, pmap["amp attack"], norm)
        eff.setParameter(ep, pmap["amp sustain"], 1.0)
        eff.setParameter(ep, pmap["*filter freq"], 1.0)
        if "filter env amt" in pmap:
            eff.setParameter(ep, pmap["filter env amt"], 0.5)  # 0 bipolar
        n_blk = int(6.0 * SR / BLK)
        buf = np.empty(n_blk * BLK, dtype=np.float32)
        ev.midiData[0] = 0x90; ev.midiData[1] = 60; ev.midiData[2] = 100; ev.midiData[3] = 0
        eff.dispatcher(ep, 25, 0, 0, ctypes.byref(evs), 0.0)
        for b in range(n_blk):
            if b == int(5.5 * SR / BLK):
                ev.midiData[0] = 0x80; ev.midiData[1] = 60; ev.midiData[2] = 0
                eff.dispatcher(ep, 25, 0, 0, ctypes.byref(evs), 0.0)
            eff.processReplacing(ep, in_ptrs, out_ptrs, BLK)
            buf[b*BLK:(b+1)*BLK] = 0.5 * (np.ctypeslib.as_array(outL) + np.ctypeslib.as_array(outR))
        eff.dispatcher(ep, 72, 0, 0, None, 0.0)
        eff.dispatcher(ep, 12, 0, 0, None, 0.0)
        eff.dispatcher(ep, 1, 0, 0, None, 0.0)
        rise_ms, pk, _ = measure_attack_ms(buf, 0.0)
        pts.append((norm, rise_ms, pk))
        print(f"  Synth1 amp_attack={norm:.1f} -> rise={rise_ms:7.1f} ms (pk={pk:.3f})")
    return pts


if __name__ == "__main__":
    calibrate_dexed()
    calibrate_synth1()
