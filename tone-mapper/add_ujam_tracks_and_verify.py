"""Add 6 ready-to-test UJAM Tone Mapper tracks to Ableton Live (defaultbeta.als)
and run live end-to-end audio + preset-switching + Attack Override v2 verification."""
import json
import socket
import time

HOST, PORT = "127.0.0.1", 9877


def rpc(cmd_type, params=None, timeout=15.0):
    s = socket.create_connection((HOST, PORT), timeout=timeout)
    s.settimeout(timeout)
    payload = json.dumps({"type": cmd_type, "params": params or {}}).encode("utf-8")
    s.sendall(payload)
    chunks = []
    while True:
        try:
            d = s.recv(65536)
            if not d:
                break
            chunks.append(d)
            try:
                return json.loads(b"".join(chunks).decode("utf-8"))
            except json.JSONDecodeError:
                continue
        except socket.timeout:
            break
    s.close()
    return json.loads(b"".join(chunks).decode("utf-8"))


def find_browser_uris(path_str):
    r = rpc("get_browser_items_at_path", {"path": path_str})
    res = r.get("result", r)
    out = {}
    for it in res.get("items", []):
        out[it.get("name", "")] = it.get("uri", "")
    return out


def main():
    info = rpc("get_session_info")["result"]
    n_tracks = info["track_count"]
    print(f"Connected to Live '{info['name']}', tracks={n_tracks}")
    existing = {}
    for i in range(n_tracks):
        ti = rpc("get_track_info", {"track_index": i})["result"]
        existing[ti["name"]] = i
        print(f"  [{i}] {ti['name']} -> {[d['name'] for d in ti.get('devices', [])]}")

    # Lookup User Library URIs
    tm_uris = find_browser_uris("user_library/Presets/MIDI Effects/Max MIDI Effect/Tone Mapper")
    ao_uris = find_browser_uris("user_library/Presets/MIDI Effects/Max MIDI Effect/Attack Override")
    inst_uris = find_browser_uris("user_library/Presets/Instruments/Max Instrument/Tone Mapper")
    print("\nDiscovered URIs:")
    print("  Tone Mapper:", tm_uris)
    print("  Attack Override:", ao_uris)
    print("  Instruments:", inst_uris)

    tm_uri = tm_uris.get("[TN] Tone Mapper")
    ao_uri = ao_uris.get("[TN] Attack Override")
    assert tm_uri and ao_uri, f"Missing TM ({tm_uri}) or AO ({ao_uri})"

    ujam_tracks = [
        ("TM-UJAM-Brass",    "[TN] UJAM SE-BRAAASS",    [(48, 0.0, 3.8), (55, 0.0, 3.8), (60, 0.0, 3.8), (64, 0.0, 3.8), (50, 4.0, 3.8), (57, 4.0, 3.8), (62, 4.0, 3.8), (65, 4.0, 3.8)]),
        ("TM-UJAM-Strings",  "[TN] UJAM SE-STRIIIINGS", [(48, 0.0, 3.8), (55, 0.0, 3.8), (60, 0.0, 3.8), (64, 0.0, 3.8), (50, 4.0, 3.8), (57, 4.0, 3.8), (62, 4.0, 3.8), (65, 4.0, 3.8)]),
        ("TM-UJAM-Dandy",    "[TN] UJAM VB-DANDY",      [(40, 0.0, 1.8), (48, 0.0, 1.8), (60, 0.0, 1.8), (43, 2.0, 1.8), (50, 2.0, 1.8), (60, 2.0, 1.8), (45, 4.0, 3.6), (60, 4.0, 3.6)]),
        ("TM-UJAM-Mellow",   "[TN] UJAM VB-MELLOW",     [(40, 0.0, 1.8), (48, 0.0, 1.8), (60, 0.0, 1.8), (43, 2.0, 1.8), (50, 2.0, 1.8), (60, 2.0, 1.8), (45, 4.0, 3.6), (60, 4.0, 3.6)]),
        ("TM-UJAM-Amber2",   "[TN] UJAM VG-AMBER2",     [(48, 0.0, 3.8), (60, 0.0, 3.8), (64, 0.0, 3.8), (67, 0.0, 3.8), (53, 4.0, 3.8), (60, 4.0, 3.8), (65, 4.0, 3.8), (69, 4.0, 3.8)]),
        ("TM-UJAM-Sparkle2", "[TN] UJAM VG-SPARKLE2",   [(48, 0.0, 3.8), (60, 0.0, 3.8), (64, 0.0, 3.8), (67, 0.0, 3.8), (53, 4.0, 3.8), (60, 4.0, 3.8), (65, 4.0, 3.8), (69, 4.0, 3.8)]),
    ]

    track_indices = {}
    for tname, host_name, notes in ujam_tracks:
        if tname in existing:
            tidx = existing[tname]
            print(f"\nTrack '{tname}' already exists at [{tidx}]")
            track_indices[tname] = tidx
            continue
        h_uri = inst_uris.get(host_name)
        assert h_uri, f"Missing URI for {host_name}"
        cr = rpc("create_midi_track", {"index": -1})["result"]
        tidx = cr["index"]
        rpc("set_track_name", {"track_index": tidx, "name": tname})
        print(f"\nCreated [{tidx}] {tname}; loading Tone Mapper + Attack Override + {host_name}...")
        rpc("load_instrument_or_effect", {"track_index": tidx, "uri": tm_uri}, timeout=20.0)
        time.sleep(0.6)
        rpc("load_instrument_or_effect", {"track_index": tidx, "uri": ao_uri}, timeout=20.0)
        time.sleep(0.6)
        rpc("load_instrument_or_effect", {"track_index": tidx, "uri": h_uri}, timeout=30.0)
        time.sleep(1.8)
        # Create 2-bar (8-beat) looping test clip in slot 0
        rpc("create_clip", {"track_index": tidx, "clip_index": 0, "length": 8.0})
        rpc("set_clip_name", {"track_index": tidx, "clip_index": 0, "name": "Test Loop"})
        note_objs = [{"pitch": p, "start_time": st, "duration": dur, "velocity": 100, "mute": False} for p, st, dur in notes]
        rpc("add_notes_to_clip", {"track_index": tidx, "clip_index": 0, "notes": note_objs})
        track_indices[tname] = tidx

    # Wait 3s for all newly loaded UJAM VST2 DLLs + Tone Mapper auto-detect tasks to finish linking
    print("\nWaiting 3.5s for UJAM hosts & Tone Mapper auto-detection...")
    time.sleep(3.5)

    # --- LIVE AUDIO & PRESET-SWITCHING VERIFICATION ---
    def check_track_audio(tidx, label, sweep_dials=True, test_attack=True, test_interp=False):
        ti = rpc("get_track_info", {"track_index": tidx})["result"]
        devs = ti.get("devices", [])
        print(f"\n[VERIFY] Track [{tidx}] {label} -> {[d['name'] for d in devs]}")
        tm_dev = next((d["index"] for d in devs if "Tone Mapper" in d["name"]), None)
        ao_dev = next((d["index"] for d in devs if "Attack Override" in d["name"]), None)

        # Fire clip & measure master/track audio peak
        rpc("stop_all_clips", {})
        rpc("fire_clip", {"track_index": tidx, "clip_index": 0})
        time.sleep(0.6)
        peaks = []
        for _ in range(10):
            si = rpc("get_session_info")["result"]
            peaks.append(float(si["master_track"]["output_meter_level"]))
            time.sleep(0.1)
        pk1 = max(peaks)
        print(f"  Initial playback Master meter peak = {pk1:.4f}")

        if sweep_dials and tm_dev is not None:
            p_res = rpc("get_device_parameters", {"track_index": tidx, "device_index": tm_dev})["result"]["device"]["parameters"]
            by_nm = {p["name"]: p["index"] for p in p_res}
            bank_val = next((p["value"] for p in p_res if p["name"] == "Bank"), None)
            print(f"  Tone Mapper Bank={bank_val}, params={list(by_nm.keys())}")
            if test_interp and "Interp" in by_nm:
                rpc("set_device_parameter", {"track_index": tidx, "device_index": tm_dev, "parameter_index": by_nm["Interp"], "value": 1.0})
                time.sleep(0.2)
            for step, (v1, v2) in enumerate([(22.0, 30.0), (105.0, 92.0)]):
                rpc("set_device_parameter", {"track_index": tidx, "device_index": tm_dev, "parameter_index": by_nm["D1"], "value": v1})
                rpc("set_device_parameter", {"track_index": tidx, "device_index": tm_dev, "parameter_index": by_nm["D2"], "value": v2})
                time.sleep(0.7)
                pk_s = max(float(rpc("get_session_info")["result"]["master_track"]["output_meter_level"]) for _ in range(8))
                print(f"  Sweep #{step+1} (D1={v1}, D2={v2}) Master meter peak = {pk_s:.4f}")
            if test_interp and "Interp" in by_nm:
                rpc("set_device_parameter", {"track_index": tidx, "device_index": tm_dev, "parameter_index": by_nm["Interp"], "value": 0.0})

        if test_attack and ao_dev is not None:
            p_ao = rpc("get_device_parameters", {"track_index": tidx, "device_index": ao_dev})["result"]["device"]["parameters"]
            ao_by_nm = {p["name"]: p["index"] for p in p_ao}
            if "Attack" in ao_by_nm:
                rpc("set_device_parameter", {"track_index": tidx, "device_index": ao_dev, "parameter_index": ao_by_nm["Attack"], "value": 100.0})
                time.sleep(0.8)
                pk_pad = max(float(rpc("get_session_info")["result"]["master_track"]["output_meter_level"]) for _ in range(8))
                print(f"  Attack Override=100 (~1.2s swell) Master peak = {pk_pad:.4f}")
                rpc("set_device_parameter", {"track_index": tidx, "device_index": ao_dev, "parameter_index": ao_by_nm["Attack"], "value": 127.0})
                time.sleep(0.3)

        rpc("stop_clip", {"track_index": tidx, "clip_index": 0})
        rpc("stop_playback", {})
        time.sleep(0.3)

    # Verify Operator v2 + Interp, Dexed v2 + Interp, and ALL 6 UJAM instruments live!
    if "TM-Operator" in existing:
        check_track_audio(existing["TM-Operator"], "TM-Operator (v2 map + Interp + AO v2)", test_interp=True)
    if "TM-Dexed" in existing:
        check_track_audio(existing["TM-Dexed"], "TM-Dexed (Topo-Interp + AO v2)", test_interp=True)
    for tname in ("TM-UJAM-Brass", "TM-UJAM-Strings", "TM-UJAM-Dandy", "TM-UJAM-Mellow", "TM-UJAM-Amber2", "TM-UJAM-Sparkle2"):
        if tname in track_indices:
            check_track_audio(track_indices[tname], tname)

    rpc("stop_all_clips", {})
    rpc("stop_playback", {})
    print("\nALL LIVE VERIFICATION CHECKS FINISHED!")


if __name__ == "__main__":
    main()
