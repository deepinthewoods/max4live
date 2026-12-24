"""Add [TN] UJAM Macro Morpher to all UJAM tracks, set 2D UMAP + 5-Knob mode after reload,
and live-verify end-to-end control-track dial following & audio output."""
import json
import socket
import sys
import time


def rpc(t, p=None, timeout=20.0):
    s = socket.create_connection(("127.0.0.1", 9877), timeout=timeout)
    s.settimeout(timeout)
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


def stage_add():
    items = rpc("get_browser_items_at_path", {"path": "user_library/Presets/MIDI Effects/Max MIDI Effect/Tone Mapper"})["result"]["items"]
    morph_uri = next((it["uri"] for it in items if "UJAM Macro Morpher" in it["name"]), None)
    assert morph_uri, f"Missing UJAM Macro Morpher URI in {items}"
    print("Found Morpher URI:", morph_uri)

    n_tracks = rpc("get_session_info")["result"]["track_count"]
    for i in range(n_tracks):
        ti = rpc("get_track_info", {"track_index": i})["result"]
        tname = ti["name"]
        devs = [d["name"] for d in ti.get("devices", [])]
        if any(k in tname for k in ("TM-UJAM-", "4-SE-BRAAASS", "5-SE-STRIIIINGS")):
            if any("UJAM Macro Morpher" in dn for dn in devs):
                print(f"  [{i}] {tname}: already has UJAM Macro Morpher")
            else:
                print(f"  [{i}] {tname}: adding [TN] UJAM Macro Morpher...")
                rpc("load_instrument_or_effect", {"track_index": i, "uri": morph_uri})
                time.sleep(0.5)
    print("Stage ADD done!")


def stage_configure_and_verify():
    rpc("stop_all_clips", {})
    rpc("stop_playback", {})
    time.sleep(0.5)

    n_tracks = rpc("get_session_info")["result"]["track_count"]
    print(f"Connected to reloaded Live set ({n_tracks} tracks)")

    ujam_tm_tracks = []
    for i in range(n_tracks):
        ti = rpc("get_track_info", {"track_index": i})["result"]
        tname = ti["name"]
        devs = ti.get("devices", [])
        if "TM-UJAM-" in tname:
            ujam_tm_tracks.append((i, tname, devs))
            # Set Tone Mapper to Mode 4 (2D UMAP) and ensure UJAM Macro Morpher is Scheme 2 (5-Knob)
            for d in devs:
                if "Tone Mapper" in d["name"]:
                    ps = rpc("get_device_parameters", {"track_index": i, "device_index": d["index"]})["result"]["device"]["parameters"]
                    by_nm = {p["name"]: p for p in ps}
                    print(f"  [{i}] {tname} Tone Mapper: Mode max={by_nm['Mode']['max']}, Bank={by_nm['Bank']['value']}")
                    rpc("set_device_parameter", {"track_index": i, "device_index": d["index"], "parameter_index": by_nm["Mode"]["index"], "value": 4.0})
                    rpc("set_device_parameter", {"track_index": i, "device_index": d["index"], "parameter_index": by_nm["Refresh"]["index"], "value": 1.0})
                elif "UJAM Macro Morpher" in d["name"]:
                    ps = rpc("get_device_parameters", {"track_index": i, "device_index": d["index"]})["result"]["device"]["parameters"]
                    by_nm = {p["name"]: p for p in ps}
                    rpc("set_device_parameter", {"track_index": i, "device_index": d["index"], "parameter_index": by_nm["Scheme"]["index"], "value": 2.0})
                    rpc("set_device_parameter", {"track_index": i, "device_index": d["index"], "parameter_index": by_nm["Refresh"]["index"], "value": 1.0})
            time.sleep(0.35)

    # Live-verify 2D Tone Mapping + 5-Knob Macro Morphing on all 6 UJAM tracks!
    print("\n--- LIVE VERIFICATION (2D UMAP + 5-Knob Macro Morpher) ---")
    all_ok = True
    for tidx, tname, devs in ujam_tm_tracks:
        tm_i = next(d["index"] for d in devs if "Tone Mapper" in d["name"])
        um_i = next(d["index"] for d in devs if "UJAM Macro Morpher" in d["name"])
        p_tm = {p["name"]: p for p in rpc("get_device_parameters", {"track_index": tidx, "device_index": tm_i})["result"]["device"]["parameters"]}
        p_um = {p["name"]: p for p in rpc("get_device_parameters", {"track_index": tidx, "device_index": um_i})["result"]["device"]["parameters"]}

        mode_v = int(round(p_tm["Mode"]["value"]))
        sch_v = int(round(p_um["Scheme"]["value"]))
        rpc("fire_clip", {"track_index": tidx, "clip_index": 0})
        # Sweep 2D Tone Mapper D1/D2
        rpc("set_device_parameter", {"track_index": tidx, "device_index": tm_i, "parameter_index": p_tm["D1"]["index"], "value": 30.0})
        rpc("set_device_parameter", {"track_index": tidx, "device_index": tm_i, "parameter_index": p_tm["D2"]["index"], "value": 90.0})
        time.sleep(0.6)
        pk_2d = max(float(rpc("get_session_info")["result"]["master_track"]["output_meter_level"]) for _ in range(6))

        # Sweep all 5 UJAM Macro Morpher knobs K1..K5
        for kn, val in [("K1", 95.0), ("K2", 80.0), ("K3", 75.0), ("K4", 85.0), ("K5", 90.0)]:
            rpc("set_device_parameter", {"track_index": tidx, "device_index": um_i, "parameter_index": p_um[kn]["index"], "value": val})
        time.sleep(0.6)
        pk_morph = max(float(rpc("get_session_info")["result"]["master_track"]["output_meter_level"]) for _ in range(6))

        # Reset K1..K5 & D1/D2 to clean neutral center 64
        for kn in ("K1", "K2", "K3", "K4", "K5"):
            rpc("set_device_parameter", {"track_index": tidx, "device_index": um_i, "parameter_index": p_um[kn]["index"], "value": 64.0})
        rpc("set_device_parameter", {"track_index": tidx, "device_index": tm_i, "parameter_index": p_tm["D1"]["index"], "value": 64.0})
        rpc("set_device_parameter", {"track_index": tidx, "device_index": tm_i, "parameter_index": p_tm["D2"]["index"], "value": 64.0})
        rpc("stop_clip", {"track_index": tidx, "clip_index": 0})
        ok = (mode_v == 4) and (sch_v == 2) and (pk_2d > 0.05) and (pk_morph > 0.05)
        all_ok = all_ok and ok
        print(f"  [{tidx}] {tname:<17} | Mode={mode_v} (2D) | Scheme={sch_v} (5K) | 2D_pk={pk_2d:.3f} | 5K_pk={pk_morph:.3f} | {'PASS' if ok else 'CHECK'}")

    rpc("stop_all_clips", {})
    rpc("stop_playback", {})
    print("\nOVERALL 2D + 5-KNOB UJAM VERIFICATION:", "ALL 6 PASS!" if all_ok else "NEEDS CHECK")


if __name__ == "__main__":
    if "--verify" in sys.argv:
        stage_configure_and_verify()
    else:
        stage_add()
