"""Build standalone Max for Live MIDI Effect '[TN] UJAM Macro Morpher.amxd'.

Provides 2-Knob, 3-Knob, and 5-Knob (default) multi-parameter morphing macros for all
installed UJAM instruments (SE-BRAAASS, SE-STRIIIINGS, VB-DANDY, VB-MELLOW, VG-AMBER2,
VG-SPARKLE2, USYNTH, Virtual Pianist, FIN-NEO, FIN-RETRO, FIN-MICRO), transparently
passing MIDI thru and communicating with [TN] UJAM *.amxd hosts via [send tn_ujam_param]
(or directly via LiveAPI for native VST instances).

Installs to:
  - tone-mapper/[TN] UJAM Macro Morpher.amxd
  - User Library/Presets/MIDI Effects/Max MIDI Effect/Tone Mapper/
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
JS_SRC = os.path.join(BASE_DIR, "ujam-macro-morpher.js")
OUT_AMXD = os.path.join(BASE_DIR, "[TN] UJAM Macro Morpher.amxd")
USER_LIB_DIR = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\MIDI Effects"
    r"\Max MIDI Effect\Tone Mapper"
)


def make_dial(obj_id, varname, shortname, pres_x, patch_x):
    return {
        "box": {
            "id": obj_id,
            "maxclass": "live.dial",
            "numinlets": 1,
            "numoutlets": 2,
            "outlettype": ["", "float"],
            "parameter_enable": 1,
            "patching_rect": [patch_x, 90.0, 44.0, 48.0],
            "presentation": 1,
            "presentation_rect": [pres_x, 60.0, 50.0, 48.0],
            "saved_attribute_attributes": {
                "valueof": {
                    "parameter_initial": [64.0],
                    "parameter_initial_enable": 1,
                    "parameter_longname": shortname,
                    "parameter_mmax": 127.0,
                    "parameter_mmin": 0.0,
                    "parameter_shortname": shortname,
                    "parameter_type": 0,
                    "parameter_unitstyle": 0,
                }
            },
            "varname": varname,
        }
    }


def make_label(obj_id, text, pres_x, patch_x):
    return {
        "box": {
            "fontname": "Ableton Sans Medium",
            "fontsize": 9.0,
            "id": obj_id,
            "maxclass": "comment",
            "numinlets": 1,
            "numoutlets": 0,
            "patching_rect": [patch_x, 340.0, 56.0, 18.0],
            "presentation": 1,
            "presentation_rect": [pres_x - 3.0, 110.0, 56.0, 16.0],
            "text": text,
            "textjustification": 1,
            "textcolor": [0.82, 0.86, 0.90, 1.0],
        }
    }


def build_patcher():
    boxes = [
        # Transparent MIDI thru
        {"box": {"id": "obj-midiin", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": ["int"], "patching_rect": [20.0, 20.0, 40.0, 22.0], "text": "midiin"}},
        {"box": {"id": "obj-midiout", "maxclass": "newobj", "numinlets": 1, "numoutlets": 0, "patching_rect": [20.0, 60.0, 47.0, 22.0], "text": "midiout"}},
        # Title
        {
            "box": {
                "fontface": 1, "fontname": "Ableton Sans Bold", "fontsize": 10.5,
                "id": "obj-title", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [100.0, 15.0, 140.0, 18.0], "presentation": 1,
                "presentation_rect": [8.0, 5.0, 140.0, 18.0],
                "text": "UJAM MORPHER", "textcolor": [0.45, 0.86, 0.72, 1.0],
            }
        },
        # 2 / 3 / 5 Knob mode selector (defaults to 5-Knob = 2)
        {
            "box": {
                "id": "obj-mode", "maxclass": "live.tab",
                "num_lines_patching": 1, "num_lines_presentation": 1,
                "numinlets": 1, "numoutlets": 3, "outlettype": ["", "", "float"],
                "parameter_enable": 1, "patching_rect": [250.0, 46.0, 180.0, 20.0],
                "presentation": 1, "presentation_rect": [8.0, 28.0, 224.0, 22.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["2-Knob", "3-Knob", "5-Knob"],
                        "parameter_initial": [2.0], "parameter_initial_enable": 1,
                        "parameter_longname": "Knob Scheme", "parameter_mmax": 2,
                        "parameter_shortname": "Scheme", "parameter_type": 2, "parameter_unitstyle": 9,
                    }
                },
                "varname": "KnobScheme",
            }
        },
        {"box": {"id": "obj-prep-mode", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [250.0, 150.0, 76.0, 22.0], "text": "prepend mode"}},
        # Refresh button
        {
            "box": {
                "id": "obj-refresh", "maxclass": "live.text", "mode": 0,
                "numinlets": 1, "numoutlets": 2, "outlettype": ["", ""],
                "parameter_enable": 1, "patching_rect": [440.0, 46.0, 54.0, 20.0],
                "presentation": 1, "presentation_rect": [240.0, 28.0, 56.0, 22.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["val1", "val2"], "parameter_longname": "Refresh",
                        "parameter_mmax": 1, "parameter_shortname": "Refresh", "parameter_type": 2,
                    }
                },
                "text": "Refresh", "varname": "Refresh",
            }
        },
        {"box": {"id": "obj-msg-refresh", "maxclass": "message", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [440.0, 150.0, 47.0, 22.0], "text": "refresh"}},
        {"box": {"id": "obj-thisdev", "maxclass": "newobj", "numinlets": 1, "numoutlets": 3, "outlettype": ["bang", "int", "int"], "patching_rect": [500.0, 46.0, 84.0, 22.0], "text": "live.thisdevice"}},
        {"box": {"id": "obj-msg-init", "maxclass": "message", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [500.0, 150.0, 32.0, 22.0], "text": "init"}},
        # 5 Macro Morph dials K1..K5
        make_dial("obj-k1", "K1", "K1", 8.0, 80.0),
        make_dial("obj-k2", "K2", "K2", 66.0, 140.0),
        make_dial("obj-k3", "K3", "K3", 124.0, 200.0),
        make_dial("obj-k4", "K4", "K4", 182.0, 260.0),
        make_dial("obj-k5", "K5", "K5", 240.0, 320.0),
        {"box": {"id": "obj-p1", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [80.0, 150.0, 56.0, 22.0], "text": "prepend k1"}},
        {"box": {"id": "obj-p2", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [140.0, 150.0, 56.0, 22.0], "text": "prepend k2"}},
        {"box": {"id": "obj-p3", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [200.0, 150.0, 56.0, 22.0], "text": "prepend k3"}},
        {"box": {"id": "obj-p4", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [260.0, 150.0, 56.0, 22.0], "text": "prepend k4"}},
        {"box": {"id": "obj-p5", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [320.0, 150.0, 56.0, 22.0], "text": "prepend k5"}},
        # JS engine
        {
            "box": {
                "filename": "ujam-macro-morpher.js",
                "id": "obj-js",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 7,
                "outlettype": ["", "", "", "", "", "", ""],
                "patching_rect": [140.0, 220.0, 165.0, 22.0],
                "saved_object_attributes": {"parameter_enable": 0},
                "text": "js ujam-macro-morpher.js",
                "textfile": {"filename": "ujam-macro-morpher.js", "flags": 0, "embed": 0, "autowatch": 1},
            }
        },
        # Send param messages to [TN] UJAM *.amxd hosts
        {"box": {"id": "obj-tx-param", "maxclass": "newobj", "numinlets": 1, "numoutlets": 0, "patching_rect": [360.0, 280.0, 126.0, 22.0], "text": "send tn_ujam_param"}},
        # Dynamic knob labels
        make_label("obj-l1", "K1", 8.0, 80.0),
        make_label("obj-l2", "K2", 66.0, 140.0),
        make_label("obj-l3", "K3", 124.0, 200.0),
        make_label("obj-l4", "K4", 182.0, 260.0),
        make_label("obj-l5", "K5", 240.0, 320.0),
        # Status bar
        {
            "box": {
                "bgcolor": [0.14, 0.15, 0.17, 1.0], "fontname": "Ableton Sans Medium", "fontsize": 9.5,
                "id": "obj-status", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [80.0, 300.0, 260.0, 20.0], "presentation": 1,
                "presentation_rect": [8.0, 134.0, 288.0, 22.0],
                "text": "UJAM Morpher ready", "textcolor": [0.92, 0.94, 0.96, 1.0],
            }
        },
    ]

    lines = [
        {"patchline": {"source": ["obj-midiin", 0], "destination": ["obj-midiout", 0]}},
        {"patchline": {"source": ["obj-k1", 0], "destination": ["obj-p1", 0]}},
        {"patchline": {"source": ["obj-k2", 0], "destination": ["obj-p2", 0]}},
        {"patchline": {"source": ["obj-k3", 0], "destination": ["obj-p3", 0]}},
        {"patchline": {"source": ["obj-k4", 0], "destination": ["obj-p4", 0]}},
        {"patchline": {"source": ["obj-k5", 0], "destination": ["obj-p5", 0]}},
        {"patchline": {"source": ["obj-p1", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-p2", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-p3", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-p4", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-p5", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-mode", 0], "destination": ["obj-prep-mode", 0]}},
        {"patchline": {"source": ["obj-prep-mode", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-refresh", 0], "destination": ["obj-msg-refresh", 0]}},
        {"patchline": {"source": ["obj-msg-refresh", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-thisdev", 0], "destination": ["obj-msg-init", 0]}},
        {"patchline": {"source": ["obj-msg-init", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-js", 0], "destination": ["obj-status", 0]}},
        {"patchline": {"source": ["obj-js", 1], "destination": ["obj-l1", 0]}},
        {"patchline": {"source": ["obj-js", 2], "destination": ["obj-l2", 0]}},
        {"patchline": {"source": ["obj-js", 3], "destination": ["obj-l3", 0]}},
        {"patchline": {"source": ["obj-js", 4], "destination": ["obj-l4", 0]}},
        {"patchline": {"source": ["obj-js", 5], "destination": ["obj-l5", 0]}},
        {"patchline": {"source": ["obj-js", 6], "destination": ["obj-tx-param", 0]}},
    ]

    return {
        "patcher": {
            "fileversion": 1,
            "appversion": {"major": 8, "minor": 6, "revision": 5, "architecture": "x64", "modernui": 1},
            "classnamespace": "box",
            "rect": [100.0, 100.0, 620.0, 420.0],
            "bglocked": 0, "openinpresentation": 1,
            "default_fontsize": 10.0, "default_fontname": "Ableton Sans Medium",
            "gridonopen": 1, "gridsize": [8.0, 8.0], "devicewidth": 304.0,
            "description": "2-, 3-, and 5-knob multi-parameter morphing controller for all UJAM plugins",
            "boxes": boxes, "lines": lines,
            "parameters": {
                "obj-k1": ["K1", "K1", 0],
                "obj-k2": ["K2", "K2", 0],
                "obj-k3": ["K3", "K3", 0],
                "obj-k4": ["K4", "K4", 0],
                "obj-k5": ["K5", "K5", 0],
                "obj-mode": ["Knob Scheme", "Scheme", 0],
                "obj-refresh": ["Refresh", "Refresh", 0],
                "parameterbanks": {"0": {"index": 0, "name": "", "parameters": ["-", "-", "-", "-", "-", "-", "-", "-"]}},
                "inherited_shortname": 1,
            },
            "dependency_cache": [
                {"name": "ujam-macro-morpher.js", "bootpath": USER_LIB_DIR.replace("\\", "/"), "type": "TEXT", "implicit": 1}
            ],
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
    with open(OUT_AMXD, "wb") as f:
        f.write(out)
    os.makedirs(USER_LIB_DIR, exist_ok=True)
    shutil.copy2(OUT_AMXD, os.path.join(USER_LIB_DIR, "[TN] UJAM Macro Morpher.amxd"))
    shutil.copy2(JS_SRC, os.path.join(USER_LIB_DIR, "ujam-macro-morpher.js"))
    print(f"Built & installed {OUT_AMXD} ({len(out)} bytes) -> {USER_LIB_DIR}")


if __name__ == "__main__":
    main()
