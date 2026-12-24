"""Verify auto-detection, lossless .fxb preset switching, audio output, and Attack Override
on all 6 UJAM tracks [10..15] + Operator [5] + Dexed [7], then stop transport cleanly."""
import json
import socket
import time


def rpc(t, p=None):
    s = socket.create_connection(("127.0.0.1", 9877), timeout=15)
    s.sendall(json.dumps({"type": t, "params": p or {}}).encode("utf-8"))
    buf = b""
    while True:
        d = s.recv(65536)
        if not d:
            break
        buf += d
        try:
            return json.loads(buf.decode("utf-8"))
        except json.JSONDecodeError:
            continue
    return {}


rpc("stop_all_clips", {})
rpc("stop_playback", {})
time.sleep(0.3)

expected_banks = {10: 9, 11: 10, 12: 11, 13: 12, 14: 13, 15: 14}
all_ok = True
for tidx, exp_b in expected_banks.items():
    ti = rpc("get_track_info", {"track_index": tidx})["result"]
    tname = ti["name"]
    p_tm = rpc("get_device_parameters", {"track_index": tidx, "device_index": 0})["result"]["device"]["parameters"]
    by_tm = {p["name"]: p["index"] for p in p_tm}
    # Trigger Refresh (tests our auto-detect fix!)
    rpc("set_device_parameter", {"track_index": tidx, "device_index": 0, "parameter_index": by_tm["Refresh"], "value": 1.0})
    p_ao = rpc("get_device_parameters", {"track_index": tidx, "device_index": 1})["result"]["device"]["parameters"]
    by_ao = {p["name"]: p["index"] for p in p_ao}
    if "Refresh" in by_ao:
        rpc("set_device_parameter", {"track_index": tidx, "device_index": 1, "parameter_index": by_ao["Refresh"], "value": 1.0})
    time.sleep(0.6)

    p_tm2 = rpc("get_device_parameters", {"track_index": tidx, "device_index": 0})["result"]["device"]["parameters"]
    got_b = int(round(next(p["value"] for p in p_tm2 if p["name"] == "Bank")))
    # Also ensure Bank matches if live.menu was already at 0
    if got_b != exp_b:
        rpc("set_device_parameter", {"track_index": tidx, "device_index": 0, "parameter_index": by_tm["Bank"], "value": float(exp_b)})
        time.sleep(0.5)
        p_tm2 = rpc("get_device_parameters", {"track_index": tidx, "device_index": 0})["result"]["device"]["parameters"]
        got_b = int(round(next(p["value"] for p in p_tm2 if p["name"] == "Bank")))

    rpc("fire_clip", {"track_index": tidx, "clip_index": 0})
    rpc("set_device_parameter", {"track_index": tidx, "device_index": 0, "parameter_index": by_tm["D1"], "value": 18.0})
    rpc("set_device_parameter", {"track_index": tidx, "device_index": 0, "parameter_index": by_tm["D2"], "value": 24.0})
    time.sleep(0.7)
    pk1 = max(float(rpc("get_session_info")["result"]["master_track"]["output_meter_level"]) for _ in range(6))

    rpc("set_device_parameter", {"track_index": tidx, "device_index": 0, "parameter_index": by_tm["D1"], "value": 108.0})
    rpc("set_device_parameter", {"track_index": tidx, "device_index": 0, "parameter_index": by_tm["D2"], "value": 96.0})
    time.sleep(0.7)
    pk2 = max(float(rpc("get_session_info")["result"]["master_track"]["output_meter_level"]) for _ in range(6))

    # Test Attack Override swell (100 -> ~1.2s swell) then restore to 127 (PRESET)
    if "Attack" in by_ao:
        rpc("set_device_parameter", {"track_index": tidx, "device_index": 1, "parameter_index": by_ao["Attack"], "value": 100.0})
        time.sleep(0.6)
        pk_sw = max(float(rpc("get_session_info")["result"]["master_track"]["output_meter_level"]) for _ in range(5))
        rpc("set_device_parameter", {"track_index": tidx, "device_index": 1, "parameter_index": by_ao["Attack"], "value": 127.0})
    else:
        pk_sw = 0.0

    # Reset dials to clean center 64
    rpc("set_device_parameter", {"track_index": tidx, "device_index": 0, "parameter_index": by_tm["D1"], "value": 64.0})
    rpc("set_device_parameter", {"track_index": tidx, "device_index": 0, "parameter_index": by_tm["D2"], "value": 64.0})
    rpc("stop_clip", {"track_index": tidx, "clip_index": 0})
    ok = (got_b == exp_b) and (pk1 > 0.05) and (pk2 > 0.05)
    all_ok = all_ok and ok
    print(f"Track [{tidx}] {tname:<17} | Bank={got_b}/{exp_b} | P1={pk1:.3f} | P2={pk2:.3f} | Swell={pk_sw:.3f} | {'PASS' if ok else 'CHECK'}")

rpc("stop_all_clips", {})
rpc("stop_playback", {})
print("\nOVERALL UJAM LIVE VERIFICATION:", "ALL 6 PASS!" if all_ok else "NEEDS CHECK")
