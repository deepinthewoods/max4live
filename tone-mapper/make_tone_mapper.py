"""Build standalone Max for Live MIDI Effect '[TN] Tone Mapper.amxd'.

Clones the binary amxd envelope from '[TN] Instrument Rack Power Manager.amxd'
and replaces the patcher JSON with a clean 4-dial + 3-way Mode Tone Mapper UI
wired to tone-mapper.js (with MIDI thru midiin -> midiout).

Writes:
  - tone-mapper/[TN] Tone Mapper.amxd
  - User Library/Presets/MIDI Effects/Max MIDI Effect/Tone Mapper/[TN] Tone Mapper.amxd + tone-mapper.js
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
JS_SRC = os.path.join(BASE_DIR, "tone-mapper.js")
OUT_AMXD = os.path.join(BASE_DIR, "[TN] Tone Mapper.amxd")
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
            "presentation_rect": [pres_x, 65.0, 52.0, 48.0],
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
            "fontsize": 9.5,
            "id": obj_id,
            "maxclass": "comment",
            "numinlets": 1,
            "numoutlets": 0,
            "patching_rect": [patch_x, 340.0, 62.0, 18.0],
            "presentation": 1,
            "presentation_rect": [pres_x - 4.0, 114.0, 60.0, 16.0],
            "text": text,
            "textjustification": 1,
            "textcolor": [0.82, 0.85, 0.88, 1.0],
        }
    }


def build_patcher():
    boxes = [
        # MIDI thru so device sits transparently in front of Operator
        {
            "box": {
                "id": "obj-midiin",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 1,
                "outlettype": ["int"],
                "patching_rect": [20.0, 20.0, 40.0, 22.0],
                "text": "midiin",
            }
        },
        {
            "box": {
                "id": "obj-midiout",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 0,
                "patching_rect": [20.0, 60.0, 47.0, 22.0],
                "text": "midiout",
            }
        },
        # Title banner
        {
            "box": {
                "fontface": 1,
                "fontname": "Ableton Sans Bold",
                "fontsize": 10.5,
                "id": "obj-title",
                "maxclass": "comment",
                "numinlets": 1,
                "numoutlets": 0,
                "patching_rect": [100.0, 15.0, 110.0, 19.0],
                "presentation": 1,
                "presentation_rect": [8.0, 5.0, 102.0, 18.0],
                "text": "TONE MAPPER",
                "textcolor": [0.95, 0.72, 0.25, 1.0],
            }
        },
        # Bank selector menu (Operator / Synth1 / Dexed / Surge XT)
        {
            "box": {
                "id": "obj-bank",
                "maxclass": "live.menu",
                "numinlets": 1,
                "numoutlets": 3,
                "outlettype": ["", "", "float"],
                "parameter_enable": 1,
                "patching_rect": [230.0, 50.0, 100.0, 18.0],
                "presentation": 1,
                "presentation_rect": [110.0, 5.0, 102.0, 18.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": [
                            "Operator",
                            "Synth1 All",
                            "S1 Dungeon",
                            "S1 Hardstyle",
                            "Dexed All",
                            "Dexed CC0",
                            "Surge XT",
                            "Vital All",
                            "Vital CC0+GPL",
                            "UJAM Braaass",
                            "UJAM Striiiings",
                            "UJAM VB-Dandy",
                            "UJAM VB-Mellow",
                            "UJAM VG-Amber2",
                            "UJAM VG-Sparkle2",
                        ],
                        "parameter_initial": [0.0],
                        "parameter_initial_enable": 1,
                        "parameter_longname": "Preset Bank",
                        "parameter_mmax": 14,
                        "parameter_shortname": "Bank",
                        "parameter_type": 2,
                    }
                },
                "varname": "PresetBank",
            }
        },
        {
            "box": {
                "id": "obj-prep-bank",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 1,
                "outlettype": [""],
                "patching_rect": [230.0, 150.0, 86.0, 22.0],
                "text": "prepend setbank",
            }
        },
        # Refresh button
        {
            "box": {
                "id": "obj-refresh",
                "maxclass": "live.text",
                "mode": 0,
                "numinlets": 1,
                "numoutlets": 2,
                "outlettype": ["", ""],
                "parameter_enable": 1,
                "patching_rect": [420.0, 90.0, 56.0, 20.0],
                "presentation": 1,
                "presentation_rect": [216.0, 5.0, 52.0, 18.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["val1", "val2"],
                        "parameter_longname": "Refresh",
                        "parameter_mmax": 1,
                        "parameter_shortname": "Refresh",
                        "parameter_type": 2,
                    }
                },
                "text": "Refresh",
                "varname": "Refresh",
            }
        },
        {
            "box": {
                "id": "obj-msg-refresh",
                "maxclass": "message",
                "numinlets": 2,
                "numoutlets": 1,
                "outlettype": [""],
                "patching_rect": [420.0, 150.0, 47.0, 22.0],
                "text": "refresh",
            }
        },
        {
            "box": {
                "id": "obj-thisdev",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 3,
                "outlettype": ["bang", "int", "int"],
                "patching_rect": [500.0, 90.0, 84.0, 22.0],
                "text": "live.thisdevice",
            }
        },
        {
            "box": {
                "id": "obj-msg-init",
                "maxclass": "message",
                "numinlets": 2,
                "numoutlets": 1,
                "outlettype": [""],
                "patching_rect": [500.0, 150.0, 32.0, 22.0],
                "text": "init",
            }
        },
        # 6-way Mode selector (4D: UMAP / Musical / Hybrid / Att-Sus + 2D: 2D UMAP / 2D Env-Brt)
        {
            "box": {
                "id": "obj-mode",
                "maxclass": "live.tab",
                "num_lines_patching": 2,
                "num_lines_presentation": 2,
                "numinlets": 1,
                "numoutlets": 3,
                "outlettype": ["", "", "float"],
                "parameter_enable": 1,
                "patching_rect": [340.0, 46.0, 260.0, 34.0],
                "presentation": 1,
                "presentation_rect": [8.0, 26.0, 260.0, 34.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["UMAP 4D", "Musical 4D", "Hybrid 2+2", "Att / Sus", "2D UMAP", "2D Env/Brt"],
                        "parameter_initial": [2.0],
                        "parameter_initial_enable": 1,
                        "parameter_longname": "Mapping Mode",
                        "parameter_mmax": 5,
                        "parameter_shortname": "Mode",
                        "parameter_type": 2,
                        "parameter_unitstyle": 9,
                    }
                },
                "varname": "MappingMode",
            }
        },
        {
            "box": {
                "id": "obj-prep-mode",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 1,
                "outlettype": [""],
                "patching_rect": [340.0, 150.0, 76.0, 22.0],
                "text": "prepend mode",
            }
        },
        # Interp toggle (Off = Snap nearest preset, On = 4D IDW morph)
        {
            "box": {
                "id": "obj-interp",
                "maxclass": "live.text",
                "mode": 1,
                "numinlets": 1,
                "numoutlets": 2,
                "outlettype": ["", ""],
                "parameter_enable": 1,
                "patching_rect": [580.0, 50.0, 72.0, 20.0],
                "presentation": 1,
                "presentation_rect": [274.0, 27.0, 74.0, 20.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["Snap", "Interp"],
                        "parameter_initial": [0.0],
                        "parameter_initial_enable": 1,
                        "parameter_longname": "Interpolate",
                        "parameter_mmax": 1,
                        "parameter_shortname": "Interp",
                        "parameter_type": 2,
                    }
                },
                "text": "Interp Off",
                "texton": "Interp On",
                "varname": "Interpolate",
            }
        },
        {
            "box": {
                "id": "obj-prep-interp",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 1,
                "outlettype": [""],
                "patching_rect": [580.0, 150.0, 82.0, 22.0],
                "text": "prepend interp",
            }
        },
        # Snap Discrete toggle (On = snap dropdowns/switches to nearest preset, Off = blend all)
        {
            "box": {
                "id": "obj-snapdisc",
                "maxclass": "live.text",
                "mode": 1,
                "numinlets": 1,
                "numoutlets": 2,
                "outlettype": ["", ""],
                "parameter_enable": 1,
                "patching_rect": [665.0, 50.0, 76.0, 20.0],
                "presentation": 1,
                "presentation_rect": [274.0, 52.0, 74.0, 20.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["Blend Disc", "Snap Disc"],
                        "parameter_initial": [1.0],
                        "parameter_initial_enable": 1,
                        "parameter_longname": "Snap Discrete",
                        "parameter_mmax": 1,
                        "parameter_shortname": "SnapDisc",
                        "parameter_type": 2,
                    }
                },
                "text": "Blend Disc",
                "texton": "Snap Disc",
                "varname": "SnapDiscrete",
            }
        },
        {
            "box": {
                "id": "obj-prep-snapdisc",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 1,
                "outlettype": [""],
                "patching_rect": [665.0, 150.0, 96.0, 22.0],
                "text": "prepend snapdisc",
            }
        },
        # 4 dials (D1..D4)
        make_dial("obj-d1", "D1", "D1", 12.0, 80.0),
        make_dial("obj-d2", "D2", "D2", 78.0, 145.0),
        make_dial("obj-d3", "D3", "D3", 144.0, 210.0),
        make_dial("obj-d4", "D4", "D4", 210.0, 275.0),
        # Prepend d1..d4
        {"box": {"id": "obj-p1", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [80.0, 150.0, 58.0, 22.0], "text": "prepend d1"}},
        {"box": {"id": "obj-p2", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [145.0, 150.0, 58.0, 22.0], "text": "prepend d2"}},
        {"box": {"id": "obj-p3", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [210.0, 150.0, 58.0, 22.0], "text": "prepend d3"}},
        {"box": {"id": "obj-p4", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [275.0, 150.0, 58.0, 22.0], "text": "prepend d4"}},
        # JS engine
        {
            "box": {
                "filename": "tone-mapper.js",
                "id": "obj-js",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 10,
                "outlettype": ["", "", "", "", "", "", "", "", "", ""],
                "patching_rect": [140.0, 220.0, 130.0, 22.0],
                "saved_object_attributes": {"parameter_enable": 0},
                "text": "js tone-mapper.js",
                "textfile": {"filename": "tone-mapper.js", "flags": 0, "embed": 0, "autowatch": 1},
            }
        },
        # UDP OSC sender for Surge XT native /patch/load (127.0.0.1:53280)
        {
            "box": {
                "id": "obj-udpsend",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 0,
                "patching_rect": [360.0, 280.0, 145.0, 22.0],
                "text": "udpsend 127.0.0.1 53280",
            }
        },
        # Broadcast Surge XT patch path so [TN] Attack Override stays synced
        {
            "box": {
                "id": "obj-tx-surge",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 0,
                "patching_rect": [520.0, 280.0, 118.0, 22.0],
                "text": "send tn_surge_patch",
            }
        },
        # Broadcast Vital .fxp path to [TN] Vital Host and [TN] Attack Override
        {
            "box": {
                "id": "obj-tx-vital",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 0,
                "patching_rect": [520.0, 315.0, 118.0, 22.0],
                "text": "send tn_vital_patch",
            }
        },
        # Broadcast UJAM "<INST_ID> <fxb_path>" to [TN] UJAM Hosts
        {
            "box": {
                "id": "obj-tx-ujam",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 0,
                "patching_rect": [520.0, 350.0, 118.0, 22.0],
                "text": "send tn_ujam_patch",
            }
        },
        # Dynamic axis labels under D1..D4
        make_label("obj-lbl1", "Timb X", 12.0, 100.0),
        make_label("obj-lbl2", "Timb Y", 78.0, 175.0),
        make_label("obj-lbl3", "Env", 144.0, 250.0),
        make_label("obj-lbl4", "Move", 210.0, 325.0),
        # Preset readout bar at bottom
        {
            "box": {
                "bgcolor": [0.14, 0.15, 0.17, 1.0],
                "fontname": "Ableton Sans Medium",
                "fontsize": 9.5,
                "id": "obj-status",
                "maxclass": "comment",
                "numinlets": 1,
                "numoutlets": 0,
                "patching_rect": [80.0, 300.0, 260.0, 20.0],
                "presentation": 1,
                "presentation_rect": [8.0, 136.0, 340.0, 22.0],
                "text": "Tone Mapper ready",
                "textcolor": [0.92, 0.94, 0.96, 1.0],
            }
        },
    ]

    lines = [
        {"patchline": {"source": ["obj-midiin", 0], "destination": ["obj-midiout", 0]}},
        {"patchline": {"source": ["obj-d1", 0], "destination": ["obj-p1", 0]}},
        {"patchline": {"source": ["obj-d2", 0], "destination": ["obj-p2", 0]}},
        {"patchline": {"source": ["obj-d3", 0], "destination": ["obj-p3", 0]}},
        {"patchline": {"source": ["obj-d4", 0], "destination": ["obj-p4", 0]}},
        {"patchline": {"source": ["obj-p1", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-p2", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-p3", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-p4", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-mode", 0], "destination": ["obj-prep-mode", 0]}},
        {"patchline": {"source": ["obj-prep-mode", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-bank", 0], "destination": ["obj-prep-bank", 0]}},
        {"patchline": {"source": ["obj-prep-bank", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-interp", 0], "destination": ["obj-prep-interp", 0]}},
        {"patchline": {"source": ["obj-prep-interp", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-snapdisc", 0], "destination": ["obj-prep-snapdisc", 0]}},
        {"patchline": {"source": ["obj-prep-snapdisc", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-refresh", 0], "destination": ["obj-msg-refresh", 0]}},
        {"patchline": {"source": ["obj-msg-refresh", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-thisdev", 0], "destination": ["obj-msg-init", 0]}},
        {"patchline": {"source": ["obj-msg-init", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-js", 0], "destination": ["obj-status", 0]}},
        {"patchline": {"source": ["obj-js", 1], "destination": ["obj-lbl1", 0]}},
        {"patchline": {"source": ["obj-js", 2], "destination": ["obj-lbl2", 0]}},
        {"patchline": {"source": ["obj-js", 3], "destination": ["obj-lbl3", 0]}},
        {"patchline": {"source": ["obj-js", 4], "destination": ["obj-lbl4", 0]}},
        {"patchline": {"source": ["obj-js", 5], "destination": ["obj-bank", 0]}},
        {"patchline": {"source": ["obj-js", 6], "destination": ["obj-udpsend", 0]}},
        {"patchline": {"source": ["obj-js", 7], "destination": ["obj-tx-surge", 0]}},
        {"patchline": {"source": ["obj-js", 8], "destination": ["obj-tx-vital", 0]}},
        {"patchline": {"source": ["obj-js", 9], "destination": ["obj-tx-ujam", 0]}},
    ]

    return {
        "patcher": {
            "fileversion": 1,
            "appversion": {"major": 8, "minor": 6, "revision": 5, "architecture": "x64", "modernui": 1},
            "classnamespace": "box",
            "rect": [100.0, 100.0, 620.0, 420.0],
            "bglocked": 0,
            "openinpresentation": 1,
            "default_fontsize": 10.0,
            "default_fontname": "Ableton Sans Medium",
            "gridonopen": 1,
            "gridsize": [8.0, 8.0],
            "devicewidth": 356.0,
            "description": "4D multi-mode synth preset tone mapper with optional 4D interpolation & discrete-control snapping",
            "boxes": boxes,
            "lines": lines,
            "parameters": {
                "obj-d1": ["D1", "D1", 0],
                "obj-d2": ["D2", "D2", 0],
                "obj-d3": ["D3", "D3", 0],
                "obj-d4": ["D4", "D4", 0],
                "obj-mode": ["Mapping Mode", "Mode", 0],
                "obj-bank": ["Preset Bank", "Bank", 0],
                "obj-interp": ["Interpolate", "Interp", 0],
                "obj-snapdisc": ["Snap Discrete", "SnapDisc", 0],
                "obj-refresh": ["Refresh", "Refresh", 0],
                "parameterbanks": {"0": {"index": 0, "name": "", "parameters": ["-", "-", "-", "-", "-", "-", "-", "-"]}},
                "inherited_shortname": 1,
            },
            "dependency_cache": [
                {"name": "tone-mapper.js", "bootpath": USER_LIB_DIR.replace("\\", "/"), "type": "TEXT", "implicit": 1}
            ],
            "autosave": 0,
        }
    }


def write_amxd(template_path, patcher_dict, out_path):
    with open(template_path, "rb") as f:
        raw = f.read()
    # amxd format: 'ampf' (4) + len (4) + 'mmmm' (4) + 'meta' (4) + 4 + 4 + 'ptch' (4) + ptch_len (4) + json
    ptch_pos = raw.index(b"ptch")
    header = raw[:ptch_pos]
    payload = json.dumps(patcher_dict, indent=2).encode("utf-8") + b"\n"
    out = header + b"ptch" + struct.pack("<I", len(payload)) + payload
    with open(out_path, "wb") as f:
        f.write(out)


def main():
    patcher = build_patcher()
    write_amxd(TEMPLATE_AMXD, patcher, OUT_AMXD)
    print(f"Built {OUT_AMXD} ({os.path.getsize(OUT_AMXD)} bytes)")

    os.makedirs(USER_LIB_DIR, exist_ok=True)
    shutil.copy2(OUT_AMXD, os.path.join(USER_LIB_DIR, "[TN] Tone Mapper.amxd"))
    shutil.copy2(JS_SRC, os.path.join(USER_LIB_DIR, "tone-mapper.js"))
    for jf in (
        "Operator_tonemap.json",
        "Synth1_All_tonemap.json",
        "Synth1_DungeonSynth_tonemap.json",
        "Synth1_Hardstyle_tonemap.json",
        "Dexed_All_tonemap.json",
        "Dexed_Aquanode_CC0_tonemap.json",
        "SurgeXT_All_tonemap.json",
        "Vital_All_tonemap.json",
        "Vital_Open_CC0_GPL_tonemap.json",
        "UJAM_SE_BRAAASS_tonemap.json",
        "UJAM_SE_STRIIIINGS_tonemap.json",
        "UJAM_VB_DANDY_tonemap.json",
        "UJAM_VB_MELLOW_tonemap.json",
        "UJAM_VG_AMBER2_tonemap.json",
        "UJAM_VG_SPARKLE2_tonemap.json",
    ):
        src = os.path.join(BASE_DIR, "banks", jf)
        if os.path.exists(src):
            shutil.copy2(src, os.path.join(USER_LIB_DIR, jf))
    print(f"Installed standalone copy + all available banks to {USER_LIB_DIR}")


if __name__ == "__main__":
    main()
