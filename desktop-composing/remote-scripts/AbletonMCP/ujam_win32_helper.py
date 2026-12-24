# AbletonMCP/ujam_win32_helper.py
"""Persistent invisible Win32 helper spawned & owned by PresetSwapper.

Ableton Live's embedded Python omits `ctypes`, so PresetSwapper delegates Win32
window operations (un-pinning UJAM VST windows, auto-clicking Live's wrench icon,
and invisible alpha=1 ghost-clicking UJAM's '<' / '>' preset arrows) to this tiny
stdin/stdout JSON-lines worker running under system Python.

Starts silently with CREATE_NO_WINDOW when AbletonMCP loads and exits immediately
when Ableton Live closes stdin.
"""
import ctypes
from ctypes import wintypes
import json
import sys
import time

_GWL_EXSTYLE = -20
_GWLP_HWNDPARENT = -8
_WS_EX_LAYERED = 0x00080000
_LWA_ALPHA = 0x00000002
_SWP_NOSIZE = 0x0001
_SWP_NOMOVE = 0x0002
_SWP_NOACTIVATE = 0x0010
_MOUSEEVENTF_LEFTDOWN = 0x0002
_MOUSEEVENTF_LEFTUP = 0x0004
_SRCCOPY = 0x00CC0020

u = ctypes.windll.user32
g = ctypes.windll.gdi32
u.SetProcessDPIAware()

# Configure 64-bit-safe Win32 signatures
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

WNDENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)


class BITMAPINFOHEADER(ctypes.Structure):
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


def find_live_main_hwnd():
    candidates = []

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


def find_ujam_window(ujam_name, track_name=None):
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


def unpin_vst_window(parent_hwnd, send_behind_live=False):
    if not parent_hwnd:
        return False
    if hasattr(u, "SetWindowLongPtrW"):
        u.SetWindowLongPtrW(parent_hwnd, _GWLP_HWNDPARENT, 0)
    else:
        u.SetWindowLongW(parent_hwnd, _GWLP_HWNDPARENT, 0)
    if send_behind_live:
        live_hwnd = find_live_main_hwnd()
        insert_after = live_hwnd if live_hwnd else wintypes.HWND(1)
        u.SetWindowPos(
            parent_hwnd, insert_after, 0, 0, 0, 0,
            _SWP_NOMOVE | _SWP_NOSIZE | _SWP_NOACTIVATE,
        )
    return True


def find_selected_device_wrench(live_hwnd):
    if not live_hwnd:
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
        if not g.BitBlt(mdc, 0, 0, W, strip_h, hdc_screen, src_x, src_y, _SRCCOPY):
            return None
        bmi = BITMAPINFOHEADER()
        bmi.biSize = ctypes.sizeof(BITMAPINFOHEADER)
        bmi.biWidth = W
        bmi.biHeight = -strip_h
        bmi.biPlanes = 1
        bmi.biBitCount = 32
        bmi.biCompression = 0
        buf = (ctypes.c_ubyte * (W * strip_h * 4))()
        if not g.GetDIBits(mdc, bmp, 0, strip_h, buf, ctypes.byref(bmi), 0):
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
        return (
            70 <= r0 <= 215
            and 95 <= g0 <= 248
            and 105 <= b0 <= 255
            and (b0 - r0) >= 18
            and (g0 - r0) >= 12
            and 2 <= (b0 - g0) <= 30
        )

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

    seed_y, seed_x, _ = max(hit_rows, key=lambda t: t[2])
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
    if (hr - hl + 1) < 110:
        return None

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

    wx_local = hl + int(round(2.46 * hh))
    wy_local = ht + (hh // 2)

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


def open_ujam_via_wrench(ujam_name, track_name, live_hwnd):
    if not live_hwnd:
        return None, "no_live_hwnd"
    loc = find_selected_device_wrench(live_hwnd)
    if not loc:
        return None, "header_not_found"
    wx, wy, already_open = loc
    if already_open:
        win = find_ujam_window(ujam_name, track_name)
        return win, "already_open" if win else "orange_but_no_win"

    orig_fg = u.GetForegroundWindow()
    old_pt = wintypes.POINT()
    u.GetCursorPos(ctypes.byref(old_pt))

    hit = u.WindowFromPoint(wintypes.POINT(wx, wy))
    root = u.GetAncestor(hit, 2) if hit else None
    if root != live_hwnd:
        u.SwitchToThisWindow(live_hwnd, True)
        time.sleep(0.05)
        hit = u.WindowFromPoint(wintypes.POINT(wx, wy))
        root = u.GetAncestor(hit, 2) if hit else None
        if root != live_hwnd:
            return None, f"blocked_at_{wx}_{wy}_by_{hit}"

    u.SetCursorPos(wx, wy)
    time.sleep(0.008)
    u.mouse_event(_MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0)
    time.sleep(0.018)
    u.mouse_event(_MOUSEEVENTF_LEFTUP, 0, 0, 0, 0)
    u.SetCursorPos(old_pt.x, old_pt.y)

    deadline = time.time() + 2.0
    while time.time() < deadline:
        win = find_ujam_window(ujam_name, track_name)
        if win:
            parent_hwnd = win[0]
            unpin_vst_window(parent_hwnd, send_behind_live=True)
            target_fg = orig_fg if (orig_fg and orig_fg != parent_hwnd) else live_hwnd
            if target_fg and u.GetForegroundWindow() != target_fg:
                u.SetForegroundWindow(target_fg)
            return win, "opened"
        time.sleep(0.015)

    return None, "open_timeout"


def ghost_click_ujam(parent_hwnd, target_hwnd, x_frac, y_frac):
    rect = wintypes.RECT()
    if not u.GetWindowRect(target_hwnd, ctypes.byref(rect)):
        return False, "no_rect"
    w = rect.right - rect.left
    h = rect.bottom - rect.top
    if w <= 10 or h <= 10:
        return False, "small_rect"

    tx = rect.left + int(round(w * x_frac))
    ty = rect.top + int(round(h * y_frac))

    orig_ex = u.GetWindowLongW(parent_hwnd, _GWL_EXSTYLE)
    orig_fg = u.GetForegroundWindow()
    old_pt = wintypes.POINT()
    u.GetCursorPos(ctypes.byref(old_pt))
    live_hwnd = find_live_main_hwnd()

    unpin_vst_window(parent_hwnd, send_behind_live=False)

    try:
        u.SetWindowLongW(parent_hwnd, _GWL_EXSTYLE, orig_ex | _WS_EX_LAYERED)
        u.SetLayeredWindowAttributes(parent_hwnd, 0, 1, _LWA_ALPHA)

        u.SetWindowPos(
            parent_hwnd, wintypes.HWND(0), 0, 0, 0, 0,
            _SWP_NOMOVE | _SWP_NOSIZE | _SWP_NOACTIVATE,
        )
        time.sleep(0.025)
        hit = u.WindowFromPoint(wintypes.POINT(tx, ty))

        if hit not in (parent_hwnd, target_hwnd):
            u.SetWindowPos(
                parent_hwnd, wintypes.HWND(-1), 0, 0, 0, 0,
                _SWP_NOMOVE | _SWP_NOSIZE | _SWP_NOACTIVATE,
            )
            u.BringWindowToTop(parent_hwnd)
            u.SetForegroundWindow(parent_hwnd)
            time.sleep(0.025)
            hit = u.WindowFromPoint(wintypes.POINT(tx, ty))

        if hit not in (parent_hwnd, target_hwnd):
            return False, f"hit_mismatch_{hit}"

        u.SetCursorPos(tx, ty)
        time.sleep(0.008)
        u.mouse_event(_MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0)
        time.sleep(0.020)
        u.mouse_event(_MOUSEEVENTF_LEFTUP, 0, 0, 0, 0)
        time.sleep(0.010)
        u.SetCursorPos(old_pt.x, old_pt.y)
        return True, "clicked"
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


def handle_req(req):
    cmd = req.get("cmd")
    if cmd == "ping":
        return {"ok": True}
    if cmd == "unpin":
        count = 0
        for key in ("SE-BRAAASS", "SE-STRIIIINGS"):
            win = find_ujam_window(key)
            if win:
                unpin_vst_window(win[0], send_behind_live=False)
                count += 1
        return {"ok": True, "unpinned": count}
    if cmd == "step":
        ujam = req.get("ujam")
        track = req.get("track")
        xf = float(req.get("xf", 0.3548))
        yf = float(req.get("yf", 0.0666))
        auto_wrench = bool(req.get("auto_wrench", True))

        win = find_ujam_window(ujam, track)
        opened = False
        if win is None and auto_wrench:
            time.sleep(0.06)
            live_hwnd = find_live_main_hwnd()
            win, reason = open_ujam_via_wrench(ujam, track, live_hwnd)
            if win is None:
                return {"ok": False, "reason": reason}
            opened = True
            time.sleep(0.22)
        if win is None:
            return {"ok": False, "reason": "window_closed"}

        ok, reason = ghost_click_ujam(win[0], win[1], xf, yf)
        return {"ok": ok, "opened": opened, "reason": reason}
    return {"ok": False, "reason": "unknown_cmd"}


def main():
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
            resp = handle_req(req)
        except Exception as e:
            resp = {"ok": False, "reason": str(e)}
        sys.stdout.write(json.dumps(resp) + "\n")
        sys.stdout.flush()


if __name__ == "__main__":
    main()
