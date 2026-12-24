"""Capture 100% exact in-place parameter banks for Ableton native synths
(Operator, Drift, LoungeLizard/Electric, UltraAnalog, InstrumentMeld,
StringStudio/Tension) via AbletonMCP's live socket.

Usage (while Ableton Live is open):
    python capture_synth_bank.py [Operator|Drift|all]

Scans User Library/Presets/Instruments/Desktop Composing/ (and optionally
Core Library Operator presets) on a temporary track, reads exact Live
device.parameters values, and writes:
    User Library/Presets/Instruments/Desktop Composing/InPlace/<ClassName>.json
"""
import json
import os
import socket
import sys
import time

HOST = "127.0.0.1"
PORT = 9877
INPLACE_DIR = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\Instruments"
    r"\Desktop Composing\InPlace"
)

NATIVE_SYNTH_CLASSES = {
    "Operator",
    "Drift",
    "LoungeLizard",
    "UltraAnalog",
    "InstrumentMeld",
    "StringStudio",
    "InstrumentVector",
    "Collision",
}


def send_cmd(cmd_type, params=None, timeout=15.0):
    s = socket.create_connection((HOST, PORT), timeout=timeout)
    s.settimeout(timeout)
    payload = json.dumps({"type": cmd_type, "params": params or {}}).encode("utf-8")
    s.sendall(payload)
    chunks = []
    while True:
        try:
            data = s.recv(65536)
            if not data:
                break
            chunks.append(data)
            try:
                return json.loads(b"".join(chunks).decode("utf-8"))
            except ValueError:
                continue
        except socket.timeout:
            break
    s.close()
    return json.loads(b"".join(chunks).decode("utf-8"))


def get_browser_items(path):
    res = send_cmd("get_browser_items_at_path", {"path": path})
    return res.get("result", {}).get("items", [])


def capture_from_browser_folder(track_index, folder_path, filter_classes=None, limit=None, adv_only=True):
    items = [
        it for it in get_browser_items(folder_path)
        if it.get("is_loadable") and (not adv_only or it.get("name", "").lower().endswith(".adv"))
    ]
    if limit:
        items = items[:limit]
    banks = {}  # class_name -> list of {name, values}
    for it in items:
        uri = it["uri"]
        name = os.path.splitext(it["name"])[0]
        r = send_cmd("load_browser_item", {"track_index": track_index, "item_uri": uri})
        if r.get("status") != "success":
            print("  skip (load failed):", name, r.get("message"))
            continue
        time.sleep(0.08)
        ti = send_cmd("get_track_info", {"track_index": track_index}).get("result", {})
        devs = ti.get("devices", [])
        if not devs:
            continue
        # Last loaded device is the instrument
        dev_idx = len(devs) - 1
        cls = devs[dev_idx].get("class_name", "")
        if cls not in NATIVE_SYNTH_CLASSES:
            continue
        if filter_classes and cls not in filter_classes:
            continue
        dp = send_cmd("get_device_parameters", {
            "track_index": track_index,
            "device_index": dev_idx,
        }).get("result", {})
        params = dp.get("device", {}).get("parameters", [])
        vals = [float(p["value"]) for p in params]
        banks.setdefault(cls, []).append({"name": name, "values": vals})
        print(f"  captured [{cls}] {name} ({len(vals)} params)")
    return banks


def save_banks(banks):
    os.makedirs(INPLACE_DIR, exist_ok=True)
    for cls, presets in banks.items():
        if not presets:
            continue
        out = os.path.join(INPLACE_DIR, f"{cls}.json")
        with open(out, "w", encoding="utf-8") as f:
            json.dump({"class_name": cls, "presets": presets}, f, indent=2)
        print(f"Wrote {out} ({len(presets)} presets)")


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "all"
    si = send_cmd("get_session_info").get("result", {})
    print(f"Connected to Live set '{si.get('name')}' ({si.get('track_count')} tracks)")
    created = send_cmd("create_midi_track", {"index": -1}).get("result", {})
    tr_idx = created.get("index", si.get("track_count", 0))
    print(f"Using temporary track index {tr_idx} ({created.get('name')})")

    if mode == "OperatorCore":
        # Capture Core Library Operator Bass / Lead / Pad / Keys presets
        banks = {}
        for sub in ("Bass", "Synth Lead", "Synth Keys", "Pad"):
            b = capture_from_browser_folder(
                tr_idx,
                f"instruments/Operator/{sub}",
                filter_classes={"Operator"},
                limit=8,
            )
            for k, v in b.items():
                banks.setdefault(k, []).extend(v)
        save_banks(banks)
    else:
        filt = None if mode == "all" else {mode}
        banks = capture_from_browser_folder(
            tr_idx,
            "user_library/Presets/Instruments/Desktop Composing",
            filter_classes=filt,
        )
        save_banks(banks)

    print(f"Done! Remember to delete temporary track index {tr_idx} in Live.")


if __name__ == "__main__":
    main()
