"""Batch-capture and offline-export all Ableton Operator presets to WAV + parameter JSON.

Runs against an open scratch Live Set that has 32 MIDI probe tracks at indices
BASE_TRACK..BASE_TRACK+31, each containing a 6-beat (3.0 s @ 120 BPM) C3 probe
clip (1.8 s hold + 1.2 s release) at arrangement time 0.0.

Usage:
    python render_operator_all.py [--start-batch 0] [--max-batches 99] [--configure-export]
"""
import argparse
import ctypes
from ctypes import wintypes
import glob
import json
import os
import socket
import sys
import time
import wave

BASE_DIR = r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper"
AUDIO_DIR = os.path.join(BASE_DIR, "audio", "Operator")
BANKS_DIR = os.path.join(BASE_DIR, "banks")
RAW_JSON = os.path.join(BANKS_DIR, "Operator_raw.json")

BASE_TRACK = 4
BATCH_SIZE = 32
HOST = "127.0.0.1"
PORT = 9877

u = ctypes.windll.user32
k = ctypes.windll.kernel32
u.SetProcessDPIAware()
WNDENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)


class MCPClient:
    """Persistent TCP connection to AbletonMCP (reuses one socket for speed)."""
    def __init__(self, host=HOST, port=PORT):
        self.host = host
        self.port = port
        self.sock = None

    def _connect(self):
        if self.sock is not None:
            try:
                self.sock.close()
            except Exception:
                pass
        self.sock = socket.create_connection((self.host, self.port), timeout=20.0)
        self.sock.settimeout(20.0)

    def call(self, cmd, params=None):
        payload = json.dumps({"type": cmd, "params": params or {}}).encode("utf-8")
        for attempt in range(2):
            if self.sock is None:
                self._connect()
            try:
                self.sock.sendall(payload)
                chunks = []
                while True:
                    d = self.sock.recv(65536)
                    if not d:
                        raise ConnectionError("EOF")
                    chunks.append(d)
                    try:
                        return json.loads(b"".join(chunks).decode("utf-8"))
                    except ValueError:
                        continue
            except Exception:
                self.sock = None
                if attempt == 1:
                    raise
                time.sleep(0.2)

    def close(self):
        if self.sock is not None:
            try:
                self.sock.close()
            except Exception:
                pass
            self.sock = None


def set_clipboard_text(text):
    CF_UNICODETEXT = 13
    GMEM_MOVEABLE = 0x0002
    k.GlobalAlloc.argtypes = [wintypes.UINT, ctypes.c_size_t]
    k.GlobalAlloc.restype = wintypes.HGLOBAL
    k.GlobalLock.argtypes = [wintypes.HGLOBAL]
    k.GlobalLock.restype = ctypes.c_void_p
    k.GlobalUnlock.argtypes = [wintypes.HGLOBAL]
    u.SetClipboardData.argtypes = [wintypes.UINT, wintypes.HANDLE]
    u.SetClipboardData.restype = wintypes.HANDLE

    data = (text + "\x00").encode("utf-16-le")
    hmem = k.GlobalAlloc(GMEM_MOVEABLE, len(data))
    ptr = k.GlobalLock(hmem)
    ctypes.memmove(ptr, data, len(data))
    k.GlobalUnlock(hmem)
    u.OpenClipboard(0)
    u.EmptyClipboard()
    u.SetClipboardData(CF_UNICODETEXT, hmem)
    u.CloseClipboard()


def tap(vk):
    u.keybd_event(vk, 0, 0, 0)
    time.sleep(0.03)
    u.keybd_event(vk, 0, 2, 0)


def click(x, y):
    u.SetCursorPos(int(x), int(y))
    time.sleep(0.03)
    u.mouse_event(2, 0, 0, 0, 0)
    time.sleep(0.03)
    u.mouse_event(4, 0, 0, 0, 0)


def find_live_hwnd():
    cands = []
    def cb(h, lp):
        if u.IsWindowVisible(h):
            c = ctypes.create_unicode_buffer(128)
            t = ctypes.create_unicode_buffer(256)
            u.GetClassNameW(h, c, 128)
            u.GetWindowTextW(h, t, 256)
            if c.value == "Ableton Live Window Class":
                r = wintypes.RECT()
                u.GetWindowRect(h, ctypes.byref(r))
                area = max(0, r.right - r.left) * max(0, r.bottom - r.top)
                is_main = 1 if "ableton live" in t.value.lower() else 0
                cands.append((is_main, area, h))
        return True
    u.EnumWindows(WNDENUMPROC(cb), 0)
    cands.sort(reverse=True)
    return cands[0][2] if cands else None


def find_window_by_title(substr, cls_filter=None):
    found = []
    sub_low = substr.lower()
    def cb(h, lp):
        if u.IsWindowVisible(h):
            c = ctypes.create_unicode_buffer(128)
            t = ctypes.create_unicode_buffer(256)
            u.GetClassNameW(h, c, 128)
            u.GetWindowTextW(h, t, 256)
            if cls_filter and c.value != cls_filter:
                return True
            if sub_low in t.value.lower():
                found.append((h, c.value, t.value))
        return True
    u.EnumWindows(WNDENUMPROC(cb), 0)
    return found[0] if found else None


def walk_operator_presets(client):
    def walk(path):
        res = client.call("get_browser_items_at_path", {"path": path})
        items = res.get("result", {}).get("items", [])
        out = []
        for it in items:
            if it.get("is_folder"):
                out.extend(walk(path + "/" + it["name"]))
            elif it.get("is_loadable") and it.get("name", "").lower().endswith(".adv"):
                cat = path.split("instruments/Operator/")[-1] if "instruments/Operator/" in path else "Root"
                out.append({
                    "category": cat,
                    "name": os.path.splitext(it["name"])[0],
                    "uri": it["uri"],
                })
        return out
    presets = walk("instruments/Operator")
    presets.sort(key=lambda x: (x["category"].lower(), x["name"].lower()))
    return presets


def export_batch_wavs(batch_idx, expected_ids, configure_export=False):
    live = find_live_hwnd()
    assert live, "Ableton Live main window not found"
    u.SwitchToThisWindow(live, True)
    time.sleep(0.25)

    # Check if Export Audio/Video dialog is already open, else press Ctrl+Shift+R
    exp = find_window_by_title("Export Audio/Video", "Ableton Live Window Class")
    if not exp:
        u.keybd_event(0x11, 0, 0, 0)
        u.keybd_event(0x10, 0, 0, 0)
        u.keybd_event(0x52, 0, 0, 0)
        time.sleep(0.05)
        u.keybd_event(0x52, 0, 2, 0)
        u.keybd_event(0x10, 0, 2, 0)
        u.keybd_event(0x11, 0, 2, 0)
        for _ in range(30):
            time.sleep(0.1)
            exp = find_window_by_title("Export Audio/Video", "Ableton Live Window Class")
            if exp:
                break
    assert exp, "Export Audio/Video dialog did not appear"
    exp_hwnd = exp[0]
    u.SwitchToThisWindow(exp_hwnd, True)
    time.sleep(0.2)

    r = wintypes.RECT()
    u.GetWindowRect(exp_hwnd, ctypes.byref(r))
    W, H = r.right - r.left, r.bottom - r.top

    if configure_export:
        # 1. Set Rendered Track -> All Individual Tracks (dropdown at 72%, 12.3%)
        click(r.left + W * 0.72, r.top + H * 0.123)
        time.sleep(0.25)
        tap(0x24)  # Home -> Main
        time.sleep(0.1)
        tap(0x28)  # Down -> All Individual Tracks
        time.sleep(0.1)
        tap(0x0D)  # Enter
        time.sleep(0.25)
        # 2. Turn Create Analysis File OFF (button at 82%, 40.8%)
        click(r.left + W * 0.82, r.top + H * 0.408)
        time.sleep(0.2)

    # Click Export button (38%, 94.4%)
    click(r.left + W * 0.38, r.top + H * 0.944)

    # Wait for Windows Save dialog (#32770)
    save_dlg = None
    for _ in range(40):
        time.sleep(0.15)
        save_dlg = find_window_by_title("Save", "#32770") or find_window_by_title("Export", "#32770")
        if save_dlg:
            break
    assert save_dlg, "Windows Save dialog did not appear"
    save_hwnd = save_dlg[0]
    u.SwitchToThisWindow(save_hwnd, True)
    time.sleep(0.25)

    # Paste full prefix path into focused File Name edit box and press Enter!
    prefix = f"b{batch_idx:02d}"
    full_prefix = os.path.join(AUDIO_DIR, prefix)
    set_clipboard_text(full_prefix)
    time.sleep(0.05)
    u.keybd_event(0x11, 0, 0, 0); tap(0x41); u.keybd_event(0x11, 0, 2, 0)  # Ctrl+A
    time.sleep(0.05)
    u.keybd_event(0x11, 0, 0, 0); tap(0x56); u.keybd_event(0x11, 0, 2, 0)  # Ctrl+V
    time.sleep(0.15)
    tap(0x0D)  # Enter -> start offline export!

    # Wait for Save dialog to close and all expected OP_XXX WAVs to appear & stabilize
    t0 = time.time()
    expected_tags = [f"OP_{idx:03d}" for idx in expected_ids]
    while time.time() - t0 < 90.0:
        time.sleep(0.4)
        # Check if all expected WAV files exist
        wavs = glob.glob(os.path.join(AUDIO_DIR, f"{prefix} *.wav"))
        found_tags = {tag for tag in expected_tags if any(tag in os.path.basename(w) for w in wavs)}
        if len(found_tags) == len(expected_tags):
            # Also ensure Exporting progress dialog is gone
            prog = find_window_by_title("Exporting", "Ableton Live Window Class")
            if not prog:
                time.sleep(0.4)
                break
    else:
        wavs = glob.glob(os.path.join(AUDIO_DIR, f"{prefix} *.wav"))
        raise RuntimeError(f"Export timeout for batch {batch_idx}; got {len(wavs)} wavs")

    # Rename bXX OP_NNN.wav -> OP_NNN.wav and remove non-OP default track WAVs
    saved = 0
    for wpath in glob.glob(os.path.join(AUDIO_DIR, f"{prefix} *.wav")):
        bname = os.path.basename(wpath)
        matched = None
        for tag in expected_tags:
            if tag in bname:
                matched = tag
                break
        if matched:
            dest = os.path.join(AUDIO_DIR, f"{matched}.wav")
            if os.path.exists(dest):
                os.remove(dest)
            os.rename(wpath, dest)
            saved += 1
        else:
            try:
                os.remove(wpath)
            except Exception:
                pass
    # Also clean any stray .asd files if any
    for asd in glob.glob(os.path.join(AUDIO_DIR, "*.asd")):
        try:
            os.remove(asd)
        except Exception:
            pass
    return saved, time.time() - t0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--start-batch", type=int, default=0)
    ap.add_argument("--max-batches", type=int, default=99)
    ap.add_argument("--configure-export", action="store_true")
    args = ap.parse_args()

    os.makedirs(AUDIO_DIR, exist_ok=True)
    os.makedirs(BANKS_DIR, exist_ok=True)

    client = MCPClient()
    t_all = time.time()

    # Load existing progress if resuming
    existing = {}
    if os.path.exists(RAW_JSON):
        with open(RAW_JSON, "r", encoding="utf-8") as f:
            doc = json.load(f)
            for p in doc.get("presets", []):
                existing[p["index"]] = p
            all_presets = doc.get("manifest") or walk_operator_presets(client)
    else:
        all_presets = walk_operator_presets(client)

    total = len(all_presets)
    num_batches = (total + BATCH_SIZE - 1) // BATCH_SIZE
    print(f"Total Operator presets: {total} ({num_batches} batches of {BATCH_SIZE})")

    param_names = None
    batches_done = 0

    for b in range(args.start_batch, num_batches):
        if batches_done >= args.max_batches:
            break
        start_i = b * BATCH_SIZE
        end_i = min(total, start_i + BATCH_SIZE)
        chunk = all_presets[start_i:end_i]
        tb0 = time.time()
        print(f"\n--- Batch {b+1}/{num_batches}: presets {start_i}..{end_i-1} ({len(chunk)} presets) ---")

        expected_ids = []
        for k, meta in enumerate(chunk):
            g_idx = start_i + k
            tr_idx = BASE_TRACK + k
            r_load = client.call("load_browser_item", {"track_index": tr_idx, "item_uri": meta["uri"]})
            if r_load.get("status") != "success":
                print(f"  WARN load failed [{g_idx}] {meta['name']}: {r_load}")
                continue
            dp = client.call("get_device_parameters", {"track_index": tr_idx, "device_index": 0}).get("result", {})
            params = dp.get("device", {}).get("parameters", [])
            if param_names is None and params:
                param_names = [p["name"] for p in params]
            vals = [float(p["value"]) for p in params]
            client.call("set_track_name", {"track_index": tr_idx, "name": f"OP_{g_idx:03d}"})
            existing[g_idx] = {
                "index": g_idx,
                "name": meta["name"],
                "category": meta["category"],
                "uri": meta["uri"],
                "wav": f"OP_{g_idx:03d}.wav",
                "values": vals,
            }
            expected_ids.append(g_idx)

        t_load = time.time() - tb0
        do_cfg = args.configure_export and (batches_done == 0)
        saved, t_exp = export_batch_wavs(b, expected_ids, configure_export=do_cfg)
        print(f"  Batch {b+1}: loaded {len(expected_ids)} in {t_load:.1f}s, exported {saved} WAVs in {t_exp:.1f}s")

        # Save incremental progress
        ordered = [existing[i] for i in sorted(existing)]
        with open(RAW_JSON, "w", encoding="utf-8") as f:
            json.dump({
                "class_name": "Operator",
                "total_presets": total,
                "param_names": param_names,
                "manifest": all_presets,
                "presets": ordered,
            }, f)

        batches_done += 1

    client.close()
    print(f"\nFinished {batches_done} batch(es) in {time.time() - t_all:.1f}s! Captured {len(existing)}/{total} presets.")


if __name__ == "__main__":
    main()
