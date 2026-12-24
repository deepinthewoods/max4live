"""Build standalone Max for Live MIDI Effect '[TN] Tone Dial Follower.amxd'.

Companion to [TN] Dial Follower on the 'control' track (keeps max4live git repo untouched!).
Maps hardware control dials to the selected track's Tone Mapper & Attack Override:
  M7  -> [TN] Tone Mapper -> D1
  M8  -> [TN] Tone Mapper -> D2
  B7  -> [TN] Tone Mapper -> D3
  B8  -> [TN] Tone Mapper -> D4
  2T7 -> [TN] Attack Override -> Attack
"""
import json
import os
import shutil
import struct

TEMPLATE_AMXD = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\MIDI Effects"
    r"\Max MIDI Effect\max4live\[TN] Instrument Rack Power Manager.amxd"
)
BASE_DIR = r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper"
JS_SRC = os.path.join(BASE_DIR, "tone-dial-follower.js")
OUT_AMXD = os.path.join(BASE_DIR, "[TN] Tone Dial Follower.amxd")
USER_LIB_DIR = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\MIDI Effects"
    r"\Max MIDI Effect\Tone Mapper"
)


def build_patcher():
    boxes = [
        {"box": {"id": "obj-midiin", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": ["int"], "patching_rect": [20.0, 20.0, 40.0, 22.0], "text": "midiin"}},
        {"box": {"id": "obj-midiout", "maxclass": "newobj", "numinlets": 1, "numoutlets": 0, "patching_rect": [20.0, 60.0, 47.0, 22.0], "text": "midiout"}},
        {
            "box": {
                "fontface": 1, "fontname": "Ableton Sans Bold", "fontsize": 10.0,
                "id": "obj-title", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [80.0, 15.0, 150.0, 18.0], "presentation": 1,
                "presentation_rect": [8.0, 6.0, 156.0, 18.0],
                "text": "TONE DIAL FOLLOWER", "textcolor": [0.95, 0.72, 0.25, 1.0],
            }
        },
        {
            "box": {
                "fontname": "Ableton Sans Medium", "fontsize": 9.0,
                "id": "obj-legend", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [80.0, 40.0, 160.0, 42.0], "presentation": 1,
                "presentation_rect": [8.0, 26.0, 166.0, 42.0],
                "text": "M7/M8/B7/B8 -> Tone D1..D4\nT7 (or 2T7) -> Attack Override",
                "textcolor": [0.80, 0.84, 0.88, 1.0],
            }
        },
        {
            "box": {
                "bgcolor": [0.14, 0.15, 0.17, 1.0], "fontname": "Ableton Sans Medium", "fontsize": 9.0,
                "id": "obj-dials", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [80.0, 220.0, 160.0, 20.0], "presentation": 1,
                "presentation_rect": [8.0, 74.0, 166.0, 20.0],
                "text": "Starting...", "textcolor": [0.40, 0.85, 0.95, 1.0],
            }
        },
        {
            "box": {
                "bgcolor": [0.14, 0.15, 0.17, 1.0], "fontname": "Ableton Sans Medium", "fontsize": 9.0,
                "id": "obj-status", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [80.0, 250.0, 160.0, 32.0], "presentation": 1,
                "presentation_rect": [8.0, 98.0, 166.0, 34.0],
                "text": "Waiting for track...", "textcolor": [0.92, 0.94, 0.96, 1.0],
            }
        },
        {"box": {"id": "obj-thisdev", "maxclass": "newobj", "numinlets": 1, "numoutlets": 3, "outlettype": ["bang", "int", "int"], "patching_rect": [120.0, 90.0, 84.0, 22.0], "text": "live.thisdevice"}},
        {
            "box": {
                "filename": "tone-dial-follower.js", "id": "obj-js", "maxclass": "newobj",
                "numinlets": 1, "numoutlets": 2, "outlettype": ["", ""],
                "patching_rect": [120.0, 150.0, 140.0, 22.0],
                "saved_object_attributes": {"parameter_enable": 0},
                "text": "js tone-dial-follower.js",
                "textfile": {"filename": "tone-dial-follower.js", "flags": 0, "embed": 0, "autowatch": 1},
            }
        },
    ]
    lines = [
        {"patchline": {"source": ["obj-midiin", 0], "destination": ["obj-midiout", 0]}},
        {"patchline": {"source": ["obj-thisdev", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-js", 0], "destination": ["obj-dials", 0]}},
        {"patchline": {"source": ["obj-js", 1], "destination": ["obj-status", 0]}},
    ]
    return {
        "patcher": {
            "fileversion": 1,
            "appversion": {"major": 8, "minor": 6, "revision": 5, "architecture": "x64", "modernui": 1},
            "classnamespace": "box",
            "rect": [100.0, 100.0, 420.0, 320.0],
            "bglocked": 0, "openinpresentation": 1,
            "default_fontsize": 10.0, "default_fontname": "Ableton Sans Medium",
            "gridonopen": 1, "gridsize": [8.0, 8.0], "devicewidth": 182.0,
            "description": "Maps control-track M7/M8/B7/B8 -> Tone Mapper D1..D4 and 2T7 -> Attack Override on selected track",
            "boxes": boxes, "lines": lines,
            "parameters": {"parameterbanks": {"0": {"index": 0, "name": "", "parameters": ["-", "-", "-", "-", "-", "-", "-", "-"]}}, "inherited_shortname": 1},
            "dependency_cache": [
                {"name": "tone-dial-follower.js", "bootpath": USER_LIB_DIR.replace("\\", "/"), "type": "TEXT", "implicit": 1}
            ],
            "autosave": 0,
        }
    }


def main():
    with open(TEMPLATE_AMXD, "rb") as f:
        raw = f.read()
    ptch_pos = raw.index(b"ptch")
    payload = json.dumps(build_patcher(), indent=2).encode("utf-8") + b"\n"
    out = raw[:ptch_pos] + b"ptch" + struct.pack("<I", len(payload)) + payload
    with open(OUT_AMXD, "wb") as f:
        f.write(out)
    os.makedirs(USER_LIB_DIR, exist_ok=True)
    shutil.copy2(OUT_AMXD, os.path.join(USER_LIB_DIR, "[TN] Tone Dial Follower.amxd"))
    shutil.copy2(JS_SRC, os.path.join(USER_LIB_DIR, "tone-dial-follower.js"))
    print(f"Built & installed {OUT_AMXD} ({len(out)} bytes)")


if __name__ == "__main__":
    main()
