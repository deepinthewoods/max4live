# AbletonMCP/preset_swapper.py
"""Unified T8 preset switcher running natively inside Ableton Live's Remote Script.

Automatically adapts to whatever instrument is on the selected MIDI track:
  1. In-Place Synth Bank (<5 ms, keeps the exact same instrument instance):
     If the track's instrument class_name (e.g. Operator, Drift, LoungeLizard,
     UltraAnalog, InstrumentMeld, StringStudio) has a JSON parameter bank at
     User Library/Presets/Instruments/Desktop Composing/InPlace/<ClassName>.json,
     T8 writes all parameters in-place without deleting or reloading the device.
  2. UJAM Preset Stepper (<0.1 s, keeps the same 5 GB plugin loaded):
     If the track has SE-BRAAASS or SE-STRIIIINGS (bare or inside a 1-chain rack),
     turning T8 clockwise clicks '>' (next preset) and counter-clockwise clicks '<'
     (previous preset) inside the open UJAM plugin window (restoring mouse pos).
  3. Full Preset Swap (~0.15 s for native synths/racks):
     Otherwise, T8 swaps .adv/.adg presets from
     User Library/Presets/Instruments/Desktop Composing/.
"""
from __future__ import absolute_import, print_function, unicode_literals

import glob
import json
import os
import subprocess
import threading
import time
import traceback

try:
    import ctypes
    from ctypes import wintypes
except Exception:
    ctypes = None
    wintypes = None

try:
    import Live
    INSTRUMENT_TYPE = Live.Device.DeviceType.instrument
except Exception:
    INSTRUMENT_TYPE = 1

PRESET_PATH = ("Presets", "Instruments", "Desktop Composing")
USER_LIB_BASE = os.path.join(
    os.path.expanduser("~"),
    "Documents",
    "Ableton",
    "User Library",
    "Presets",
    "Instruments",
    "Desktop Composing",
)
INPLACE_DIR = os.path.join(USER_LIB_BASE, "InPlace")
UJAM_COORDS_FILE = os.path.join(INPLACE_DIR, "ujam_ui_coords.json")

DIAL_DEVICE_NAME = "T8"
DIAL_PARAM_NAME = "Input"
CONTROL_TRACK_NAME = "control"
SETTLE_SECONDS = 2.5
DEBOUNCE_TICKS_FULL = 4     # ~250 ms for full browser load
DEBOUNCE_TICKS_INPLACE = 2  # ~100 ms for <5 ms in-place parameter swap
UJAM_STEP_COOLDOWN = 0.35   # seconds between UJAM < / > clicks

# Default fractional (x_frac, y_frac) positions of '<' and '>' inside UJAM's
# JUCE* child client area (DPI-independent). Overridable via InPlace/ujam_ui_coords.json.
DEFAULT_UJAM_COORDS = {
    "SE-BRAAASS": {"prev": [0.3365, 0.0666], "next": [0.3548, 0.0666]},
    "SE-STRIIIINGS": {"prev": [0.3363, 0.0666], "next": [0.3550, 0.0666]},
}

# Win32 constants for un-pinning VST windows & invisible background clicks
_GWL_EXSTYLE = -20
_GWLP_HWNDPARENT = -8
_WS_EX_LAYERED = 0x00080000
_WS_EX_NOACTIVATE = 0x08000000
_LWA_ALPHA = 0x00000002
_SWP_NOSIZE = 0x0001
_SWP_NOMOVE = 0x0002
_SWP_NOACTIVATE = 0x0010
_MOUSEEVENTF_LEFTDOWN = 0x0002
_MOUSEEVENTF_LEFTUP = 0x0004


def _win32_user32():
    if ctypes is None or not hasattr(ctypes, "windll"):
        return None
    u = ctypes.windll.user32
    if not getattr(u, "_ps_configured", False):
        try:
            u.SetWindowPos.argtypes = [
                wintypes.HWND, wintypes.HWND,
                ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                wintypes.UINT,
            ]
            u.SetWindowPos.restype = wintypes.BOOL
            u.SetLayeredWindowAttributes.argtypes = [
                wintypes.HWND, wintypes.COLORREF, ctypes.c_ubyte, wintypes.DWORD,
            ]
            u.SetLayeredWindowAttributes.restype = wintypes.BOOL
            u.GetDC.argtypes = [wintypes.HWND]
            u.GetDC.restype = wintypes.HDC
            u.ReleaseDC.argtypes = [wintypes.HWND, wintypes.HDC]
            u.ReleaseDC.restype = ctypes.c_int
            u.GetForegroundWindow.argtypes = []
            u.GetForegroundWindow.restype = wintypes.HWND
            u.SetForegroundWindow.argtypes = [wintypes.HWND]
            u.SetForegroundWindow.restype = wintypes.BOOL
            u.BringWindowToTop.argtypes = [wintypes.HWND]
            u.BringWindowToTop.restype = wintypes.BOOL
            u.WindowFromPoint.argtypes = [wintypes.POINT]
            u.WindowFromPoint.restype = wintypes.HWND
            u.GetAncestor.argtypes = [wintypes.HWND, wintypes.UINT]
            u.GetAncestor.restype = wintypes.HWND
            u.GetWindow.argtypes = [wintypes.HWND, wintypes.UINT]
            u.GetWindow.restype = wintypes.HWND
            u.GetWindowLongW.argtypes = [wintypes.HWND, ctypes.c_int]
            u.GetWindowLongW.restype = wintypes.LONG
            u.SetWindowLongW.argtypes = [wintypes.HWND, ctypes.c_int, wintypes.LONG]
            u.SetWindowLongW.restype = wintypes.LONG
            if hasattr(u, "SetWindowLongPtrW"):
                u.SetWindowLongPtrW.argtypes = [wintypes.HWND, ctypes.c_int, ctypes.c_void_p]
                u.SetWindowLongPtrW.restype = ctypes.c_void_p
                u.GetWindowLongPtrW.argtypes = [wintypes.HWND, ctypes.c_int]
                u.GetWindowLongPtrW.restype = ctypes.c_void_p
            u._ps_configured = True
        except Exception:
            pass
    return u


def _win32_gdi32():
    if ctypes is None or not hasattr(ctypes, "windll"):
        return None
    g = ctypes.windll.gdi32
    if not getattr(g, "_ps_configured", False):
        try:
            g.CreateCompatibleDC.argtypes = [wintypes.HDC]
            g.CreateCompatibleDC.restype = wintypes.HDC
            g.CreateCompatibleBitmap.argtypes = [wintypes.HDC, ctypes.c_int, ctypes.c_int]
            g.CreateCompatibleBitmap.restype = wintypes.HBITMAP
            g.SelectObject.argtypes = [wintypes.HDC, wintypes.HGDIOBJ]
            g.SelectObject.restype = wintypes.HGDIOBJ
            g.BitBlt.argtypes = [
                wintypes.HDC, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                wintypes.HDC, ctypes.c_int, ctypes.c_int, wintypes.DWORD,
            ]
            g.BitBlt.restype = wintypes.BOOL
            g.GetDIBits.argtypes = [
                wintypes.HDC, wintypes.HBITMAP, wintypes.UINT, wintypes.UINT,
                ctypes.c_void_p, ctypes.c_void_p, wintypes.UINT,
            ]
            g.GetDIBits.restype = ctypes.c_int
            g.DeleteObject.argtypes = [wintypes.HGDIOBJ]
            g.DeleteObject.restype = wintypes.BOOL
            g.DeleteDC.argtypes = [wintypes.HDC]
            g.DeleteDC.restype = wintypes.BOOL
            g._ps_configured = True
        except Exception:
            pass
    return g


def _find_live_main_hwnd():
    """Return Win32 HWND of the Ableton Live main window (excluding Settings/dialogs)."""
    u = _win32_user32()
    if u is None:
        return None
    candidates = []
    WNDENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def cb(hwnd, _):
        if u.IsWindowVisible(hwnd):
            cls = ctypes.create_unicode_buffer(128)
            u.GetClassNameW(hwnd, cls, 128)
            if cls.value == "Ableton Live Window Class":
                t = ctypes.create_unicode_buffer(256)
                u.GetWindowTextW(hwnd, t, 256)
                title = t.value or ""
                r = wintypes.RECT()
                u.GetWindowRect(hwnd, ctypes.byref(r))
                area = max(0, r.right - r.left) * max(0, r.bottom - r.top)
                is_main = 1 if "ableton live" in title.lower() else 0
                candidates.append((is_main, area, hwnd))
        return True

    u.EnumWindows(WNDENUMPROC(cb), 0)
    if not candidates:
        return None
    candidates.sort(reverse=True)
    return candidates[0][2]


def _find_ujam_window(ujam_name, track_name=None):
    """Return (parent_hwnd, juce_child_hwnd, title) for an open UJAM VST window.

    Matches AbletonVstPlugClass windows first by '<ujam_name>/<track_name>'
    (when multiple UJAM tracks exist), then falls back to any window matching ujam_name.
    """
    u = _win32_user32()
    if u is None:
        return None
    WNDENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    ujam_low = (ujam_name or "").lower()
    track_suffix = ("/" + (track_name or "").strip()).lower() if track_name else None
    exact = []
    fallback = []

    def cb(hwnd, _):
        if not u.IsWindowVisible(hwnd):
            return True
        cls = ctypes.create_unicode_buffer(128)
        u.GetClassNameW(hwnd, cls, 128)
        if cls.value != "AbletonVstPlugClass":
            return True
        buf = ctypes.create_unicode_buffer(256)
        u.GetWindowTextW(hwnd, buf, 256)
        title = buf.value or ""
        t_low = title.lower()
        if ujam_low in t_low:
            if track_suffix and t_low.endswith(track_suffix):
                exact.append((hwnd, title))
            else:
                fallback.append((hwnd, title))
        return True

    u.EnumWindows(WNDENUMPROC(cb), 0)
    pick = exact[0] if exact else (fallback[0] if fallback else None)
    if not pick:
        return None
    parent_hwnd, title = pick

    # Locate the JUCE* child peer inside AbletonVstPlugClass (excludes Windows titlebar)
    juce_child = []

    def child_cb(ch, _):
        ccls = ctypes.create_unicode_buffer(128)
        u.GetClassNameW(ch, ccls, 128)
        if (ccls.value or "").startswith("JUCE"):
            juce_child.append(ch)
            return False
        return True

    u.EnumChildWindows(parent_hwnd, WNDENUMPROC(child_cb), 0)
    return (parent_hwnd, juce_child[0] if juce_child else parent_hwnd, title)


def _unpin_vst_window(parent_hwnd, send_behind_live=False):
    """Disable Ableton's always-on-top owner relationship on a VST plugin window.

    AbletonVstPlugClass floats over Live because GW_OWNER (GWLP_HWNDPARENT) points
    to Live's main HWND. Clearing GWLP_HWNDPARENT turns it into a normal window
    that sits politely behind Live whenever Live is clicked.
    """
    u = _win32_user32()
    if u is None or not parent_hwnd:
        return False
    try:
        if hasattr(u, "SetWindowLongPtrW"):
            u.SetWindowLongPtrW(parent_hwnd, _GWLP_HWNDPARENT, 0)
        else:
            u.SetWindowLongW(parent_hwnd, _GWLP_HWNDPARENT, 0)
        if send_behind_live:
            live_hwnd = _find_live_main_hwnd()
            insert_after = live_hwnd if live_hwnd else wintypes.HWND(1)  # HWND_BOTTOM
            u.SetWindowPos(
                parent_hwnd, insert_after, 0, 0, 0, 0,
                _SWP_NOMOVE | _SWP_NOSIZE | _SWP_NOACTIVATE,
            )
        return True
    except Exception:
        return False


def _ghost_click_ujam(parent_hwnd, target_hwnd, x_frac, y_frac):
    """Click fractional coords (x_frac, y_frac) of target_hwnd invisibly (~25 ms).

    JUCE's Win32 peer ignores synthetic PostMessage/ControlClick messages, so we
    set the plugin window to alpha=1 (0.4% opacity, visually invisible), briefly
    bring it topmost without visual flash, send a real OS click at the exact JUCE
    arrow coordinates, immediately restore the cursor, send the window behind Live,
    restore full opacity, and restore the previous foreground window.
    """
    u = _win32_user32()
    if u is None or not parent_hwnd or not target_hwnd:
        return False

    rect = wintypes.RECT()
    if not u.GetWindowRect(target_hwnd, ctypes.byref(rect)):
        return False
    w = rect.right - rect.left
    h = rect.bottom - rect.top
    if w <= 10 or h <= 10:
        return False

    tx = rect.left + int(round(w * x_frac))
    ty = rect.top + int(round(h * y_frac))

    orig_ex = u.GetWindowLongW(parent_hwnd, _GWL_EXSTYLE)
    orig_fg = u.GetForegroundWindow()
    old_pt = wintypes.POINT()
    u.GetCursorPos(ctypes.byref(old_pt))
    live_hwnd = _find_live_main_hwnd()

    _unpin_vst_window(parent_hwnd, send_behind_live=False)

    try:
        u.SetWindowLongW(parent_hwnd, _GWL_EXSTYLE, orig_ex | _WS_EX_LAYERED)
        u.SetLayeredWindowAttributes(parent_hwnd, 0, 1, _LWA_ALPHA)

        # 1. Try non-activating HWND_TOP first (raises above Live without stealing focus)
        u.SetWindowPos(
            parent_hwnd, wintypes.HWND(0), 0, 0, 0, 0,
            _SWP_NOMOVE | _SWP_NOSIZE | _SWP_NOACTIVATE,
        )
        time.sleep(0.025)
        hit = u.WindowFromPoint(wintypes.POINT(tx, ty))

        # 2. If another app is covering Live, briefly bring the invisible window up
        if hit not in (parent_hwnd, target_hwnd):
            u.SetWindowPos(
                parent_hwnd, wintypes.HWND(-1), 0, 0, 0, 0,
                _SWP_NOMOVE | _SWP_NOSIZE | _SWP_NOACTIVATE,
            )
            u.BringWindowToTop(parent_hwnd)
            u.SetForegroundWindow(parent_hwnd)
            time.sleep(0.025)
            hit = u.WindowFromPoint(wintypes.POINT(tx, ty))

        # Safety guard: NEVER send a mouse click unless the UJAM window is under the target
        if hit not in (parent_hwnd, target_hwnd):
            return False

        u.SetCursorPos(tx, ty)
        time.sleep(0.008)
        u.mouse_event(_MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0)
        time.sleep(0.020)
        u.mouse_event(_MOUSEEVENTF_LEFTUP, 0, 0, 0, 0)
        time.sleep(0.010)
        u.SetCursorPos(old_pt.x, old_pt.y)
        return True
    finally:
        u.SetCursorPos(old_pt.x, old_pt.y)
        u.SetWindowPos(
            parent_hwnd, wintypes.HWND(-2), 0, 0, 0, 0,
            _SWP_NOMOVE | _SWP_NOSIZE | _SWP_NOACTIVATE,
        )
        insert_after = live_hwnd if live_hwnd else wintypes.HWND(1)
        u.SetWindowPos(
            parent_hwnd, insert_after, 0, 0, 0, 0,
            _SWP_NOMOVE | _SWP_NOSIZE | _SWP_NOACTIVATE,
        )
        u.SetLayeredWindowAttributes(parent_hwnd, 0, 255, _LWA_ALPHA)
        u.SetWindowLongW(parent_hwnd, _GWL_EXSTYLE, orig_ex)
        target_fg = orig_fg if (orig_fg and orig_fg != parent_hwnd) else live_hwnd
        if target_fg and u.GetForegroundWindow() != target_fg:
            u.SetForegroundWindow(target_fg)


def _load_ujam_coords():
    coords = dict(DEFAULT_UJAM_COORDS)
    try:
        if os.path.exists(UJAM_COORDS_FILE):
            with open(UJAM_COORDS_FILE, "r") as f:
                custom = json.load(f)
            if isinstance(custom, dict):
                coords.update(custom)
    except Exception:
        pass
    return coords


class _BITMAPINFOHEADER(ctypes.Structure if ctypes else object):
    if ctypes:
        _fields_ = [
            ("biSize", wintypes.DWORD),
            ("biWidth", wintypes.LONG),
            ("biHeight", wintypes.LONG),
            ("biPlanes", wintypes.WORD),
            ("biBitCount", wintypes.WORD),
            ("biCompression", wintypes.DWORD),
            ("biSizeImage", wintypes.DWORD),
            ("biXPelsPerMeter", wintypes.LONG),
            ("biYPelsPerMeter", wintypes.LONG),
            ("biClrUsed", wintypes.DWORD),
            ("biClrImportant", wintypes.DWORD),
        ]


def _find_selected_device_wrench(live_hwnd):
    """Locate the wrench button of the currently selected VST device in Ableton's
    bottom Device View.

    Returns (screen_x, screen_y, is_open) or None if not found.
    Uses 64-bit-safe GDI BitBlt on only the bottom 520px strip of Live's window
    (~12 ms, zero WM_PRINT cross-thread stalls inside Live's own process).
    """
    u = _win32_user32()
    g = _win32_gdi32()
    if u is None or g is None or not live_hwnd:
        return None
    r = wintypes.RECT()
    if not u.GetWindowRect(live_hwnd, ctypes.byref(r)):
        return None
    W = r.right - r.left
    H = r.bottom - r.top
    if W < 400 or H < 400:
        return None

    strip_h = min(520, H)
    src_x = r.left
    src_y = r.top + H - strip_h

    hdc_screen = u.GetDC(None)
    if not hdc_screen:
        return None
    mdc = g.CreateCompatibleDC(hdc_screen)
    bmp = g.CreateCompatibleBitmap(hdc_screen, W, strip_h)
    old = g.SelectObject(mdc, bmp)
    try:
        SRCCOPY = 0x00CC0020
        if not g.BitBlt(mdc, 0, 0, W, strip_h, hdc_screen, src_x, src_y, SRCCOPY):
            return None
        bmi = _BITMAPINFOHEADER()
        bmi.biSize = ctypes.sizeof(_BITMAPINFOHEADER)
        bmi.biWidth = W
        bmi.biHeight = -strip_h  # top-down
        bmi.biPlanes = 1
        bmi.biBitCount = 32
        bmi.biCompression = 0

        buf = (ctypes.c_ubyte * (W * strip_h * 4))()
        lines = g.GetDIBits(mdc, bmp, 0, strip_h, buf, ctypes.byref(bmi), 0)
        if not lines:
            return None
    finally:
        g.SelectObject(mdc, old)
        g.DeleteObject(bmp)
        g.DeleteDC(mdc)
        u.ReleaseDC(None, hdc_screen)

    y_start = 0
    y_end = max(0, strip_h - 45)
    stride = W * 4

    def is_sel_hdr(b0, g0, r0):
        # Matches BOTH Ableton Live's focused selected header (176,221,235)
        # and unfocused selected header (99,126,134)
        return (
            70 <= r0 <= 215
            and 95 <= g0 <= 248
            and 105 <= b0 <= 255
            and (b0 - r0) >= 18
            and (g0 - r0) >= 12
            and 2 <= (b0 - g0) <= 30
        )

    # Coarse scan (step=2 vertically, step=4 horizontally) to hit the solid top/bottom
    # borders of the selected-device header bar cleanly
    hit_rows = []
    for y in range(y_start, y_end, 2):
        base = y * stride
        run = 0
        best_run = 0
        best_x = 0
        for x in range(0, W, 4):
            off = base + x * 4
            if is_sel_hdr(buf[off], buf[off + 1], buf[off + 2]):
                run += 4
                if run > best_run:
                    best_run = run
                    best_x = x
            else:
                run = 0
        if best_run >= 80:
            hit_rows.append((y, best_x - best_run // 2, best_run))

    if not hit_rows:
        return None

    # Pick the widest uninterrupted horizontal border row (top or bottom edge of titlebar)
    seed_y, seed_x, _ = max(hit_rows, key=lambda t: t[2])

    # Refine exact left (hl) and right (hr) along this solid border row
    base = seed_y * stride
    hl = seed_x
    while hl > 0:
        off = base + (hl - 1) * 4
        if is_sel_hdr(buf[off], buf[off + 1], buf[off + 2]):
            hl -= 1
        else:
            break
    hr = seed_x
    while hr < W - 1:
        off = base + (hr + 1) * 4
        if is_sel_hdr(buf[off], buf[off + 1], buf[off + 2]):
            hr += 1
        else:
            break
    bw = hr - hl + 1
    if bw < 110:
        return None

    # Expand vertically across [hl..hr] using row teal-pixel counts so title text never splits hh
    def row_has_hdr(yy):
        row_off = yy * stride
        cnt = 0
        for xx in range(hl, hr + 1, 2):
            off = row_off + xx * 4
            if is_sel_hdr(buf[off], buf[off + 1], buf[off + 2]):
                cnt += 2
                if cnt >= 40:
                    return True
        return False

    ht = seed_y
    while ht > y_start and row_has_hdr(ht - 1):
        ht -= 1
    hb = seed_y
    while hb < y_end - 1 and row_has_hdr(hb + 1):
        hb += 1
    hh = hb - ht + 1
    if hh < 14 or hh > 55:
        return None

    # 3rd button from left in VST header is always the wrench at offset 2.46 * hh
    wx_local = hl + int(round(2.46 * hh))
    wy_local = ht + (hh // 2)

    # Check if wrench icon is already highlighted orange/yellow (window open)
    orange_px = 0
    rad = max(4, hh // 3)
    for yy in range(max(ht, wy_local - rad), min(hb, wy_local + rad) + 1):
        row_off = yy * stride
        for xx in range(max(hl, wx_local - rad), min(hr, wx_local + rad) + 1):
            off = row_off + xx * 4
            b0, g0, r0 = buf[off], buf[off + 1], buf[off + 2]
            if r0 > 180 and g0 > 110 and b0 < 90:
                orange_px += 1

    return (src_x + wx_local, src_y + wy_local, orange_px >= 20)


def _open_ujam_via_wrench(ujam_name, track_name, live_hwnd, log_fn=None):
    """Click the selected UJAM device's wrench button to open its window,
    immediately un-pin it and tuck it behind Live as soon as it appears.

    Returns (parent_hwnd, juce_hwnd, title) or None.
    """
    u = _win32_user32()
    if u is None or not live_hwnd:
        return None

    loc = _find_selected_device_wrench(live_hwnd)
    if not loc:
        if log_fn:
            log_fn("Auto-wrench: selected header not found in bottom strip")
        return None
    wx, wy, already_open = loc
    if already_open:
        return _find_ujam_window(ujam_name, track_name)

    orig_fg = u.GetForegroundWindow()
    old_pt = wintypes.POINT()
    u.GetCursorPos(ctypes.byref(old_pt))

    # Safety guard: only click the wrench if Live is actually visible at (wx, wy)
    hit = u.WindowFromPoint(wintypes.POINT(wx, wy))
    root = u.GetAncestor(hit, 2) if hit else None
    if root != live_hwnd:
        u.SetForegroundWindow(live_hwnd)
        time.sleep(0.03)
        hit = u.WindowFromPoint(wintypes.POINT(wx, wy))
        root = u.GetAncestor(hit, 2) if hit else None
        if root != live_hwnd:
            if log_fn:
                log_fn("Auto-wrench: blocked at (%d,%d) by hwnd=%s" % (wx, wy, hit))
            return None

    # Click the wrench icon and immediately restore the user's cursor
    u.SetCursorPos(wx, wy)
    time.sleep(0.008)
    u.mouse_event(_MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0)
    time.sleep(0.018)
    u.mouse_event(_MOUSEEVENTF_LEFTUP, 0, 0, 0, 0)
    u.SetCursorPos(old_pt.x, old_pt.y)

    # Poll rapidly so we catch the window immediately and tuck it behind Live
    deadline = time.time() + 2.0
    win = None
    while time.time() < deadline:
        win = _find_ujam_window(ujam_name, track_name)
        if win:
            parent_hwnd = win[0]
            _unpin_vst_window(parent_hwnd, send_behind_live=True)
            target_fg = orig_fg if (orig_fg and orig_fg != parent_hwnd) else live_hwnd
            if target_fg and u.GetForegroundWindow() != target_fg:
                u.SetForegroundWindow(target_fg)
            break
        time.sleep(0.015)

    if not win and log_fn:
        log_fn("Auto-wrench: clicked (%d,%d) but %s window did not appear" % (wx, wy, ujam_name))
    return win


def _detect_ujam_device(device):
    """Return (ujam_name, plugin_device) if device (or 1-chain rack) is UJAM."""
    candidates = [device]
    try:
        if getattr(device, "can_have_chains", False) and len(device.chains) == 1:
            candidates.extend(list(device.chains[0].devices))
    except Exception:
        pass
    for d in candidates:
        nm = (getattr(d, "name", "") or "").upper()
        for key in ("SE-BRAAASS", "SE-STRIIIINGS"):
            if key in nm:
                return key, d
    return None, None


def _detect_ujam_name(device):
    """Return 'SE-BRAAASS' or 'SE-STRIIIINGS' if device (or 1-chain rack) is UJAM."""
    key, _ = _detect_ujam_device(device)
    return key


def _find_system_python():
    """Find a real Windows Python executable (avoiding the Microsoft Store stub)."""
    home = os.path.expanduser("~")
    patterns = [
        os.path.join(home, "AppData", "Roaming", "uv", "python", "*", "python.exe"),
        os.path.join(home, "AppData", "Local", "Programs", "Python", "Python*", "python.exe"),
        r"C:\Python*\python.exe",
    ]
    for pat in patterns:
        matches = sorted(glob.glob(pat), reverse=True)
        for m in matches:
            if os.path.isfile(m):
                return m
    return None


class _Win32Bridge(object):
    """Owns the silent ujam_win32_helper.py subprocess when Live's embedded Python
    lacks `ctypes`. Starts on demand and terminates cleanly on disconnect().
    """
    def __init__(self, log_fn=None):
        self._log = log_fn
        self._proc = None
        self._io_lock = threading.Lock()
        self._helper_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "ujam_win32_helper.py")

    def _ensure_started(self):
        if self._proc is not None and self._proc.poll() is None:
            return True
        py = _find_system_python()
        if not py or not os.path.isfile(self._helper_path):
            if self._log:
                self._log("Win32 helper unavailable (py=%s)" % (py,))
            return False
        try:
            CREATE_NO_WINDOW = 0x08000000
            self._proc = subprocess.Popen(
                [py, "-u", self._helper_path],
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
                creationflags=CREATE_NO_WINDOW,
            )
            return True
        except Exception as e:
            if self._log:
                self._log("Failed starting Win32 helper: " + str(e))
            self._proc = None
            return False

    def call(self, payload):
        with self._io_lock:
            if not self._ensure_started():
                return {"ok": False, "reason": "helper_start_failed"}
            try:
                line = (json.dumps(payload) + "\n").encode("utf-8")
                self._proc.stdin.write(line)
                self._proc.stdin.flush()
                out = self._proc.stdout.readline()
                if not out:
                    self._proc = None
                    return {"ok": False, "reason": "helper_eof"}
                return json.loads(out.decode("utf-8"))
            except Exception as e:
                if self._log:
                    self._log("Win32 helper call error: " + str(e))
                self.close()
                return {"ok": False, "reason": str(e)}

    def close(self):
        proc = self._proc
        self._proc = None
        if proc is not None:
            try:
                if proc.stdin:
                    proc.stdin.close()
            except Exception:
                pass
            try:
                proc.terminate()
            except Exception:
                pass


class PresetSwapper(object):
    def __init__(self, control_surface):
        self._cs = control_surface
        self._song = control_surface.song()
        self._closed = False
        self._t8_param = None
        self._t8_cb = None
        self._tracks_cb = None
        self._sel_track_cb = None
        self._last_val = None
        self._ready_at = 0.0
        self._gen = 0
        self._presets = []          # list of (display_name, browser_item)
        self._inplace_cache = {}    # class_name -> (mtime, list_of_preset_dicts)
        self._last_ujam_step = 0.0
        self._ujam_lock = threading.Lock()
        self._win32 = _Win32Bridge(log_fn=self._log)
        self._is_swapping = False

        try:
            self._tracks_cb = self._on_tracks_changed
            self._song.add_tracks_listener(self._tracks_cb)
        except Exception as e:
            self._log("tracks listener failed: " + str(e))

        try:
            self._sel_track_cb = self._on_selected_track_changed
            self._song.view.add_selected_track_listener(self._sel_track_cb)
        except Exception as e:
            self._log("selected_track listener failed: " + str(e))

        self._cs.schedule_message(5, self._attach_or_retry)

    def _log(self, msg):
        try:
            self._cs.log_message("[PresetSwapper] " + str(msg))
        except Exception:
            pass

    def _show(self, msg):
        try:
            self._cs.show_message(str(msg))
        except Exception:
            pass

    def disconnect(self):
        self._closed = True
        self._gen += 1
        self._detach_t8()
        try:
            self._win32.close()
        except Exception:
            pass
        if self._tracks_cb is not None:
            try:
                if self._song.tracks_has_listener(self._tracks_cb):
                    self._song.remove_tracks_listener(self._tracks_cb)
            except Exception:
                pass
            self._tracks_cb = None
        if self._sel_track_cb is not None:
            try:
                if self._song.view.selected_track_has_listener(self._sel_track_cb):
                    self._song.view.remove_selected_track_listener(self._sel_track_cb)
            except Exception:
                pass
            self._sel_track_cb = None

    def _on_selected_track_changed(self):
        """Whenever the user switches tracks, automatically un-pin any open UJAM
        plugin window so it never stays stuck on top of Ableton Live.
        """
        if self._closed:
            return
        self._cs.schedule_message(2, self._unpin_any_ujam_windows)

    def _unpin_any_ujam_windows(self):
        if self._closed:
            return
        if ctypes is not None and hasattr(ctypes, "windll"):
            for key in ("SE-BRAAASS", "SE-STRIIIINGS"):
                win = _find_ujam_window(key)
                if win:
                    _unpin_vst_window(win[0], send_behind_live=False)
            return
        t = threading.Thread(target=lambda: self._win32.call({"cmd": "unpin"}))
        t.daemon = True
        t.start()

    def _detach_t8(self):
        if self._t8_param is not None and self._t8_cb is not None:
            try:
                if self._t8_param.value_has_listener(self._t8_cb):
                    self._t8_param.remove_value_listener(self._t8_cb)
            except Exception:
                pass
        self._t8_param = None
        self._t8_cb = None

    def _on_tracks_changed(self):
        if self._closed or self._is_swapping:
            return
        if self._t8_param is not None:
            try:
                _ = self._t8_param.value
                return
            except Exception:
                self._detach_t8()
        self._cs.schedule_message(5, self._attach_or_retry)

    def _find_t8_param(self):
        try:
            tracks = list(self._song.tracks)
        except Exception:
            return None
        for tr in tracks:
            try:
                if (tr.name or "").strip().lower() != CONTROL_TRACK_NAME:
                    continue
                for dev in tr.devices:
                    if (dev.name or "").strip() == DIAL_DEVICE_NAME:
                        for p in dev.parameters:
                            if (p.name or "").strip() == DIAL_PARAM_NAME:
                                return p
            except Exception:
                continue
        return None

    def _attach_or_retry(self, retries_left=20):
        if self._closed:
            return
        if self._t8_param is not None:
            try:
                _ = self._t8_param.value
                return
            except Exception:
                self._detach_t8()

        param = self._find_t8_param()
        if param is None:
            if retries_left > 0:
                self._cs.schedule_message(10, lambda: self._attach_or_retry(retries_left - 1))
            return

        self._t8_param = param
        self._last_val = float(param.value)
        self._ready_at = time.time() + SETTLE_SECONDS
        self._t8_cb = self._on_t8_changed
        try:
            param.add_value_listener(self._t8_cb)
            self._refresh_presets()
            self._log(
                "Bound to control/T8 (init=%s, %d browser presets)"
                % (self._last_val, len(self._presets))
            )
        except Exception as e:
            self._log("Failed adding T8 listener: " + str(e))
            self._t8_param = None
            self._t8_cb = None

    def _refresh_presets(self):
        try:
            app = self._cs.application()
            browser = app.browser
            node = browser.user_library
            for part in PRESET_PATH:
                found = None
                for child in node.children:
                    if (child.name or "").strip().lower() == part.lower():
                        found = child
                        break
                if found is None:
                    self._presets = []
                    return self._presets
                node = found

            items = []
            for child in node.children:
                if getattr(child, "is_loadable", False):
                    raw_name = child.name or ""
                    display = os.path.splitext(raw_name)[0]
                    items.append((raw_name, display, child))
            items.sort(key=lambda x: x[0].lower())
            self._presets = [(disp, item) for _, disp, item in items]
            return self._presets
        except Exception as e:
            self._log("Preset scan error: " + str(e))
            return self._presets

    def _load_inplace_bank(self, class_name):
        if not class_name:
            return None
        bank_path = os.path.join(INPLACE_DIR, class_name + ".json")
        if not os.path.exists(bank_path):
            return None
        try:
            mtime = os.path.getmtime(bank_path)
            cached = self._inplace_cache.get(class_name)
            if cached and cached[0] == mtime:
                return cached[1]
            with open(bank_path, "r") as f:
                doc = json.load(f)
            presets = doc.get("presets", []) if isinstance(doc, dict) else []
            if not presets:
                return None
            self._inplace_cache[class_name] = (mtime, presets)
            return presets
        except Exception as e:
            self._log("InPlace bank load error (%s): %s" % (class_name, e))
            return None

    def _find_track_instrument(self, track):
        """Return (index, device) of the first instrument device on track, or (None, None)."""
        try:
            for d_idx, dev in enumerate(track.devices):
                if getattr(dev, "type", 0) == INSTRUMENT_TYPE and not getattr(dev, "can_have_drum_pads", False):
                    return d_idx, dev
        except Exception:
            pass
        return None, None

    def _is_eligible_track(self, track):
        if track is None:
            return False
        try:
            if not getattr(track, "has_midi_input", False):
                return False
            if getattr(track, "is_foldable", False):
                return False
            tname = (track.name or "").strip().lower()
            if tname == CONTROL_TRACK_NAME or "drum" in tname:
                return False
            for dev in track.devices:
                if getattr(dev, "can_have_drum_pads", False):
                    return False
            return True
        except Exception:
            return False

    def _on_t8_changed(self):
        if self._closed or self._t8_param is None:
            return
        try:
            v = float(self._t8_param.value)
        except Exception:
            self._detach_t8()
            return

        prev_v = self._last_val
        if prev_v is not None and abs(v - prev_v) < 1e-6:
            return
        self._last_val = v

        now = time.time()
        if now < self._ready_at:
            self._ready_at = now + 1.5
            return

        try:
            track = self._song.view.selected_track
        except Exception:
            return
        if not self._is_eligible_track(track):
            return

        _, inst_dev = self._find_track_instrument(track)

        # --- Mode 2: UJAM < / > stepper ---
        if inst_dev is not None:
            ujam, ujam_dev = _detect_ujam_device(inst_dev)
            if ujam:
                direction = "next" if (prev_v is None or v > prev_v) else "prev"
                if now - self._last_ujam_step >= UJAM_STEP_COOLDOWN:
                    self._last_ujam_step = now
                    tname = getattr(track, "name", None)
                    self._cs.schedule_message(
                        1,
                        lambda u=ujam, d=direction, tn=tname, dev=ujam_dev: self._step_ujam(u, d, tn, dev),
                    )
                return

            # --- Mode 1: In-place stock synth bank ---
            cls_name = getattr(inst_dev, "class_name", "") or ""
            bank = self._load_inplace_bank(cls_name)
            if bank:
                n = len(bank)
                idx = int(round((v / 127.0) * (n - 1)))
                idx = max(0, min(n - 1, idx))
                pname = bank[idx].get("name", "Preset %d" % (idx + 1))
                self._show("%s [%d/%d]: %s" % (cls_name, idx + 1, n, pname))
                self._gen += 1
                gen = self._gen
                self._cs.schedule_message(
                    DEBOUNCE_TICKS_INPLACE,
                    lambda g=gen, c=cls_name, i=idx: self._commit_inplace(g, c, i),
                )
                return

        # --- Mode 3: Full Desktop Composing browser preset swap ---
        presets = self._presets if self._presets else self._refresh_presets()
        if not presets:
            self._show("T8: No presets in User Library/Presets/Instruments/Desktop Composing")
            return

        n = len(presets)
        idx = int(round((v / 127.0) * (n - 1)))
        idx = max(0, min(n - 1, idx))
        disp, _ = presets[idx]
        self._show("T8 [%d/%d]: %s" % (idx + 1, n, disp))

        self._gen += 1
        gen = self._gen
        self._cs.schedule_message(DEBOUNCE_TICKS_FULL, lambda g=gen, i=idx: self._commit_browser(g, i))

    def _step_ujam(self, ujam_name, direction, track_name=None, ujam_dev=None):
        if self._closed:
            return
        coords = _load_ujam_coords().get(ujam_name)
        if not coords or direction not in coords:
            return
        xf, yf = coords[direction]

        # Always ensure Device View is showing and the UJAM device is selected on Live's
        # main thread so if its window is closed, the auto-wrench locator sees its header.
        if ujam_dev is not None:
            try:
                app_view = self._cs.application().view
                if not app_view.is_view_visible("Detail/DeviceChain"):
                    app_view.show_view("Detail/DeviceChain")
                self._song.view.select_device(ujam_dev)
            except Exception as e:
                self._log("select_device failed: " + str(e))

        if not self._ujam_lock.acquire(False):
            return

        arrow = ">" if direction == "next" else "<"
        self._show("%s: Preset %s" % (ujam_name, arrow))

        def _worker():
            try:
                if ctypes is not None and hasattr(ctypes, "windll"):
                    target_win = _find_ujam_window(ujam_name, track_name)
                    if target_win is None:
                        time.sleep(0.06)
                        live_hwnd = _find_live_main_hwnd()
                        target_win = _open_ujam_via_wrench(
                            ujam_name, track_name, live_hwnd, log_fn=self._log
                        )
                        if not target_win:
                            self._log("Auto-wrench could not open %s/%s" % (ujam_name, track_name))
                            return
                        time.sleep(0.22)
                    parent_hwnd, juce_hwnd, _ = target_win
                    _ghost_click_ujam(parent_hwnd, juce_hwnd, xf, yf)
                else:
                    resp = self._win32.call({
                        "cmd": "step",
                        "ujam": ujam_name,
                        "track": track_name,
                        "xf": xf,
                        "yf": yf,
                        "auto_wrench": True,
                    })
                    if not resp.get("ok"):
                        self._log("UJAM helper failed (%s/%s): %s" % (ujam_name, track_name, resp))
            except Exception as e:
                self._log("UJAM step error: " + str(e))
            finally:
                self._ujam_lock.release()

        t = threading.Thread(target=_worker)
        t.daemon = True
        t.start()

    def _commit_inplace(self, gen, expected_cls, idx):
        if self._closed or gen != self._gen:
            return
        try:
            track = self._song.view.selected_track
        except Exception:
            return
        if not self._is_eligible_track(track):
            return
        _, inst_dev = self._find_track_instrument(track)
        if inst_dev is None or (getattr(inst_dev, "class_name", "") or "") != expected_cls:
            return

        bank = self._load_inplace_bank(expected_cls)
        if not bank or idx < 0 or idx >= len(bank):
            return

        preset = bank[idx]
        values = preset.get("values") or []
        by_name = preset.get("params") or {}
        params = list(inst_dev.parameters)

        applied = 0
        if values and len(values) == len(params):
            for p_idx, val in enumerate(values):
                if p_idx == 0:  # keep Device On untouched
                    continue
                p = params[p_idx]
                try:
                    if not p.is_enabled:
                        continue
                    v = float(val)
                    if v < p.min:
                        v = p.min
                    elif v > p.max:
                        v = p.max
                    if abs(float(p.value) - v) > 1e-6:
                        p.value = v
                    applied += 1
                except Exception:
                    continue
        elif by_name:
            for p in params[1:]:
                if p.name in by_name:
                    try:
                        if not p.is_enabled:
                            continue
                        v = max(p.min, min(p.max, float(by_name[p.name])))
                        if abs(float(p.value) - v) > 1e-6:
                            p.value = v
                        applied += 1
                    except Exception:
                        continue

        pname = preset.get("name", "Preset %d" % (idx + 1))
        self._show("%s [%d/%d]: %s" % (expected_cls, idx + 1, len(bank), pname))
        self._log("In-place %s -> '%s' (%d params)" % (expected_cls, pname, applied))

    def _commit_browser(self, gen, idx):
        if self._closed or gen != self._gen:
            return
        try:
            track = self._song.view.selected_track
        except Exception:
            return
        if not self._is_eligible_track(track):
            return

        presets = self._refresh_presets()
        if not presets or idx < 0 or idx >= len(presets):
            return

        disp, item = presets[idx]
        self._is_swapping = True
        try:
            inst_indices = []
            for d_idx, dev in enumerate(track.devices):
                try:
                    if getattr(dev, "type", 0) == INSTRUMENT_TYPE and not getattr(dev, "can_have_drum_pads", False):
                        inst_indices.append(d_idx)
                except Exception:
                    continue

            for d_idx in reversed(inst_indices):
                track.delete_device(d_idx)

            self._song.view.selected_track = track
            self._cs.application().browser.load_item(item)
            self._show("Loaded [%d/%d]: %s" % (idx + 1, len(presets), disp))
            self._log("Swapped track '%s' -> '%s'" % (track.name, disp))
        except Exception as e:
            self._log("Swap failed: " + str(e) + "\n" + traceback.format_exc())
            self._show("T8 swap failed: " + str(e))
        finally:
            self._is_swapping = False
