r"""Build & install [TN] ID75 LED Tap.amxd (optional post-MIDI-FX playback LED tap for ID75 Rev1).

Installs to:
  - c:\Users\gubernetic\Documents\Ableton\desktop composing\id75\
  - C:\Users\gubernetic\Documents\Ableton\User Library\Presets\MIDI Effects\Max MIDI Effect\max4live\
"""
import json
import os
import shutil
import struct

TEMPLATE_AMXD = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\MIDI Effects"
    r"\Max MIDI Effect\max4live\TN retune pitch sampler.amxd"
)
SRC_DIR = r"c:\Users\gubernetic\Documents\Ableton\desktop composing\id75"
USER_LIB_DIR = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\MIDI Effects"
    r"\Max MIDI Effect\max4live"
)
JS_NAME = "id75-led-tap.js"
AMXD_NAME = "[TN] ID75 LED Tap.amxd"


def build_patcher():
    boxes = [
        {
            "box": {
                "fontface": 1, "fontname": "Ableton Sans Bold", "fontsize": 10.5,
                "id": "obj-title", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [20.0, 14.0, 175.0, 18.0], "presentation": 1,
                "presentation_rect": [10.0, 6.0, 176.0, 18.0],
                "text": "ID75 LED TAP", "textcolor": [0.22, 0.74, 0.97, 1.0],
            }
        },
        {
            "box": {
                "fontname": "Ableton Sans Medium", "fontsize": 9.0,
                "id": "obj-mode-lbl", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [20.0, 46.0, 42.0, 18.0], "presentation": 1,
                "presentation_rect": [10.0, 30.0, 42.0, 16.0],
                "text": "Mode", "textcolor": [0.78, 0.84, 0.90, 1.0],
            }
        },
        {
            "box": {
                "id": "obj-mode", "maxclass": "live.menu",
                "numinlets": 1, "numoutlets": 3, "outlettype": ["", "", "float"],
                "parameter_enable": 1, "patching_rect": [68.0, 46.0, 110.0, 16.0],
                "presentation": 1, "presentation_rect": [54.0, 30.0, 130.0, 16.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["Off", "Root", "All Notes", "Root + Dim"],
                        "parameter_initial": [1.0], "parameter_initial_enable": 1,
                        "parameter_longname": "Mode", "parameter_mmax": 3,
                        "parameter_shortname": "Mode", "parameter_type": 2,
                    }
                },
                "varname": "Mode",
            }
        },
        {
            "box": {
                "fontname": "Ableton Sans Medium", "fontsize": 9.0,
                "id": "obj-oct-lbl", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [20.0, 74.0, 42.0, 18.0], "presentation": 1,
                "presentation_rect": [10.0, 54.0, 42.0, 16.0],
                "text": "Octave", "textcolor": [0.78, 0.84, 0.90, 1.0],
            }
        },
        {
            "box": {
                "id": "obj-oct", "maxclass": "live.tab", "num_lines_patching": 1, "num_lines_presentation": 1,
                "numinlets": 1, "numoutlets": 3, "outlettype": ["", "", "float"],
                "parameter_enable": 1, "patching_rect": [68.0, 74.0, 130.0, 18.0],
                "presentation": 1, "presentation_rect": [54.0, 53.0, 130.0, 18.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["All Oct", "Exact Oct"],
                        "parameter_initial": [0.0], "parameter_initial_enable": 1,
                        "parameter_longname": "Octave", "parameter_mmax": 1,
                        "parameter_shortname": "Octave", "parameter_type": 2,
                    }
                },
                "varname": "Octave",
            }
        },
        {
            "box": {
                "id": "obj-sync-btn", "maxclass": "live.text", "mode": 0,
                "numinlets": 1, "numoutlets": 2, "outlettype": ["", ""],
                "parameter_enable": 1, "patching_rect": [20.0, 108.0, 56.0, 20.0],
                "presentation": 1, "presentation_rect": [10.0, 80.0, 174.0, 22.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["val1", "val2"], "parameter_longname": "Sync Track",
                        "parameter_mmax": 1, "parameter_shortname": "Sync", "parameter_type": 2,
                    }
                },
                "text": "Sync Track & Color", "varname": "SyncTrack",
            }
        },
        {
            "box": {
                "bgcolor": [0.13, 0.15, 0.19, 1.0], "fontname": "Ableton Sans Medium", "fontsize": 9.0,
                "id": "obj-status", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [20.0, 340.0, 240.0, 20.0], "presentation": 1,
                "presentation_rect": [10.0, 110.0, 174.0, 38.0],
                "text": "Detecting track...", "textcolor": [0.85, 0.90, 0.96, 1.0],
            }
        },
        # Transparent 0-latency MIDI pass-through + parallel tap into midiparse
        {"box": {"id": "obj-midiin", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": ["int"], "patching_rect": [260.0, 20.0, 42.0, 22.0], "text": "midiin"}},
        {"box": {"id": "obj-midiout", "maxclass": "newobj", "numinlets": 1, "numoutlets": 0, "patching_rect": [260.0, 280.0, 48.0, 22.0], "text": "midiout"}},
        {"box": {"id": "obj-midiparse", "maxclass": "newobj", "numinlets": 1, "numoutlets": 8, "outlettype": ["", "", "", "int", "int", "", "int", ""], "patching_rect": [340.0, 56.0, 180.0, 22.0], "text": "midiparse"}},
        {"box": {"id": "obj-prep-note", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [340.0, 100.0, 82.0, 22.0], "text": "prepend note"}},
        {"box": {"id": "obj-prep-cc", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [435.0, 100.0, 74.0, 22.0], "text": "prepend cc"}},
        {"box": {"id": "obj-prep-mode", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [68.0, 145.0, 104.0, 22.0], "text": "prepend set_mode"}},
        {"box": {"id": "obj-prep-oct", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [68.0, 175.0, 96.0, 22.0], "text": "prepend set_oct"}},
        {"box": {"id": "obj-msg-sync", "maxclass": "message", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [20.0, 145.0, 36.0, 22.0], "text": "sync"}},
        {"box": {"id": "obj-thisdev", "maxclass": "newobj", "numinlets": 1, "numoutlets": 3, "outlettype": ["bang", "int", "int"], "patching_rect": [180.0, 108.0, 82.0, 22.0], "text": "live.thisdevice"}},
        {"box": {"id": "obj-msg-init", "maxclass": "message", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [180.0, 145.0, 32.0, 22.0], "text": "init"}},
        {"box": {"id": "obj-js", "maxclass": "newobj", "numinlets": 1, "numoutlets": 2, "outlettype": ["", ""], "patching_rect": [200.0, 215.0, 125.0, 22.0], "saved_object_attributes": {"filename": JS_NAME, "parameter_enable": 0}, "text": f"js {JS_NAME}"}},
        {"box": {"id": "obj-udp", "maxclass": "newobj", "numinlets": 1, "numoutlets": 0, "patching_rect": [200.0, 255.0, 145.0, 22.0], "text": "udpsend 127.0.0.1 17575"}},
    ]

    lines = [
        # Direct 0-latency MIDI pass-through
        {"patchline": {"source": ["obj-midiin", 0], "destination": ["obj-midiout", 0]}},
        # Tap MIDI into JS
        {"patchline": {"source": ["obj-midiin", 0], "destination": ["obj-midiparse", 0]}},
        {"patchline": {"source": ["obj-midiparse", 0], "destination": ["obj-prep-note", 0]}},
        {"patchline": {"source": ["obj-midiparse", 2], "destination": ["obj-prep-cc", 0]}},
        {"patchline": {"source": ["obj-prep-note", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-prep-cc", 0], "destination": ["obj-js", 0]}},
        # Controls -> JS
        {"patchline": {"source": ["obj-mode", 0], "destination": ["obj-prep-mode", 0]}},
        {"patchline": {"source": ["obj-prep-mode", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-oct", 0], "destination": ["obj-prep-oct", 0]}},
        {"patchline": {"source": ["obj-prep-oct", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-sync-btn", 0], "destination": ["obj-msg-sync", 0]}},
        {"patchline": {"source": ["obj-msg-sync", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-thisdev", 0], "destination": ["obj-msg-init", 0]}},
        {"patchline": {"source": ["obj-msg-init", 0], "destination": ["obj-js", 0]}},
        # JS -> UDP bridge & status label
        {"patchline": {"source": ["obj-js", 0], "destination": ["obj-udp", 0]}},
        {"patchline": {"source": ["obj-js", 1], "destination": ["obj-status", 0]}},
    ]

    return {
        "patcher": {
            "fileversion": 1,
            "appversion": {"major": 8, "minor": 6, "revision": 5, "architecture": "x64", "modernui": 1},
            "classnamespace": "box",
            "rect": [100.0, 100.0, 620.0, 420.0],
            "bglocked": 0, "openinpresentation": 1,
            "default_fontsize": 10.0, "default_fontname": "Ableton Sans Medium",
            "gridonopen": 1, "gridsize": [8.0, 8.0], "devicewidth": 196.0,
            "description": "Post-MIDI-FX playback LED tap for ID75 Rev1 (zero-latency pass-through + UDP OSC bridge)",
            "boxes": boxes, "lines": lines,
            "parameters": {
                "obj-mode": ["Mode", "Mode", 0],
                "obj-oct": ["Octave", "Octave", 0],
                "obj-sync-btn": ["Sync Track", "Sync", 0],
                "parameterbanks": {"0": {"index": 0, "name": "", "parameters": ["-", "-", "-", "-", "-", "-", "-", "-"]}},
                "inherited_shortname": 1,
            },
            "autosave": 0,
        }
    }


def main():
    with open(TEMPLATE_AMXD, "rb") as f:
        raw = f.read()
    ptch_pos = raw.index(b"ptch")
    header = raw[:ptch_pos]

    payload = json.dumps(build_patcher(), indent=2).encode("utf-8") + b"\n"
    out = header + b"ptch" + struct.pack("<I", len(payload)) + payload

    os.makedirs(SRC_DIR, exist_ok=True)
    os.makedirs(USER_LIB_DIR, exist_ok=True)

    p_amxd_src = os.path.join(SRC_DIR, AMXD_NAME)
    p_amxd_lib = os.path.join(USER_LIB_DIR, AMXD_NAME)
    p_js_src = os.path.join(SRC_DIR, JS_NAME)
    p_js_lib = os.path.join(USER_LIB_DIR, JS_NAME)

    with open(p_amxd_src, "wb") as f:
        f.write(out)
    shutil.copy2(p_amxd_src, p_amxd_lib)
    shutil.copy2(p_js_src, p_js_lib)
    print(f"Built & installed {AMXD_NAME} ({len(out)} bytes) + {JS_NAME} to User Library.")


if __name__ == "__main__":
    main()
