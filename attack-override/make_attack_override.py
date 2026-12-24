"""Build standalone Max for Live MIDI Effect '[TN] Attack Override.amxd'.

Completely separate from both max4live and tone-mapper.
Features:
  - 1 main 'Attack' dial (0..124 = 1 ms .. 4.0 s log curve; 125..127 full right = PRESET default)
  - Live time / PRESET readout
  - 'Pad Assist' toggle (opens Sustain/Decay on plucks when pushing into slow-pad territory)
  - 'Filter' toggle (tracks Filter Env Attack on subtractive synths)
  - 'Refresh' button + MIDI thru (midiin -> midiout)
  - UDP OSC out (udpsend 127.0.0.1 53280) + [receive tn_surge_patch] for Surge XT sync

Writes:
  - attack-override/[TN] Attack Override.amxd
  - User Library/Presets/MIDI Effects/Max MIDI Effect/Attack Override/[TN] Attack Override.amxd + attack-override.js
"""
import json
import os
import shutil
import struct

TEMPLATE_AMXD = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\MIDI Effects"
    r"\Max MIDI Effect\max4live\[TN] Instrument Rack Power Manager.amxd"
)
BASE_DIR = r"c:\Users\gubernetic\Documents\Ableton\desktop composing\attack-override"
JS_SRC = os.path.join(BASE_DIR, "attack-override.js")
OUT_AMXD = os.path.join(BASE_DIR, "[TN] Attack Override.amxd")
USER_LIB_DIR = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\MIDI Effects"
    r"\Max MIDI Effect\Attack Override"
)


def build_patcher():
    boxes = [
        # MIDI thru
        {"box": {"id": "obj-midiin", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": ["int"], "patching_rect": [20.0, 20.0, 40.0, 22.0], "text": "midiin"}},
        {"box": {"id": "obj-midiout", "maxclass": "newobj", "numinlets": 1, "numoutlets": 0, "patching_rect": [20.0, 60.0, 47.0, 22.0], "text": "midiout"}},
        # Title
        {
            "box": {
                "fontface": 1,
                "fontname": "Ableton Sans Bold",
                "fontsize": 10.5,
                "id": "obj-title",
                "maxclass": "comment",
                "numinlets": 1,
                "numoutlets": 0,
                "patching_rect": [90.0, 15.0, 140.0, 19.0],
                "presentation": 1,
                "presentation_rect": [8.0, 5.0, 128.0, 18.0],
                "text": "ATTACK OVERRIDE",
                "textcolor": [0.40, 0.85, 0.95, 1.0],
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
                "patching_rect": [360.0, 60.0, 56.0, 20.0],
                "presentation": 1,
                "presentation_rect": [140.0, 5.0, 50.0, 18.0],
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
        {"box": {"id": "obj-msg-refresh", "maxclass": "message", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [360.0, 120.0, 47.0, 22.0], "text": "refresh"}},
        # Main Attack dial (0..127; 125..127 = PRESET default)
        {
            "box": {
                "id": "obj-attack",
                "maxclass": "live.dial",
                "numinlets": 1,
                "numoutlets": 2,
                "outlettype": ["", "float"],
                "parameter_enable": 1,
                "patching_rect": [90.0, 60.0, 56.0, 56.0],
                "presentation": 1,
                "presentation_rect": [14.0, 32.0, 64.0, 56.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_initial": [127.0],
                        "parameter_initial_enable": 1,
                        "parameter_longname": "Attack Override",
                        "parameter_mmax": 127.0,
                        "parameter_mmin": 0.0,
                        "parameter_shortname": "Attack",
                        "parameter_type": 0,
                        "parameter_unitstyle": 0,
                    }
                },
                "varname": "AttackOverride",
            }
        },
        {"box": {"id": "obj-prep-attack", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [90.0, 130.0, 82.0, 22.0], "text": "prepend attack"}},
        # Time / PRESET live readout under dial
        {
            "box": {
                "bgcolor": [0.14, 0.16, 0.19, 1.0],
                "fontface": 1,
                "fontname": "Ableton Sans Bold",
                "fontsize": 10.0,
                "id": "obj-readout",
                "maxclass": "comment",
                "numinlets": 1,
                "numoutlets": 0,
                "patching_rect": [90.0, 290.0, 76.0, 20.0],
                "presentation": 1,
                "presentation_rect": [10.0, 92.0, 72.0, 20.0],
                "text": "PRESET",
                "textjustification": 1,
                "textcolor": [0.95, 0.78, 0.30, 1.0],
            }
        },
        # Pad Assist toggle
        {
            "box": {
                "id": "obj-pad",
                "maxclass": "live.text",
                "mode": 1,
                "numinlets": 1,
                "numoutlets": 2,
                "outlettype": ["", ""],
                "parameter_enable": 1,
                "patching_rect": [190.0, 60.0, 82.0, 20.0],
                "presentation": 1,
                "presentation_rect": [92.0, 38.0, 96.0, 22.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["Off", "On"],
                        "parameter_initial": [1.0],
                        "parameter_initial_enable": 1,
                        "parameter_longname": "Pad Assist",
                        "parameter_mmax": 1,
                        "parameter_shortname": "PadAssist",
                        "parameter_type": 2,
                    }
                },
                "text": "Pad Assist Off",
                "texton": "Pad Assist On",
                "varname": "PadAssist",
            }
        },
        {"box": {"id": "obj-prep-pad", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [190.0, 130.0, 98.0, 22.0], "text": "prepend padassist"}},
        # Filter track toggle
        {
            "box": {
                "id": "obj-filt",
                "maxclass": "live.text",
                "mode": 1,
                "numinlets": 1,
                "numoutlets": 2,
                "outlettype": ["", ""],
                "parameter_enable": 1,
                "patching_rect": [280.0, 60.0, 76.0, 20.0],
                "presentation": 1,
                "presentation_rect": [92.0, 66.0, 96.0, 22.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["Off", "On"],
                        "parameter_initial": [1.0],
                        "parameter_initial_enable": 1,
                        "parameter_longname": "Track Filter",
                        "parameter_mmax": 1,
                        "parameter_shortname": "Filter",
                        "parameter_type": 2,
                    }
                },
                "text": "Filter Env Off",
                "texton": "Filter Env On",
                "varname": "TrackFilter",
            }
        },
        {"box": {"id": "obj-prep-filt", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [280.0, 130.0, 102.0, 22.0], "text": "prepend trackfilter"}},
        # Startup init trigger
        {"box": {"id": "obj-thisdev", "maxclass": "newobj", "numinlets": 1, "numoutlets": 3, "outlettype": ["bang", "int", "int"], "patching_rect": [440.0, 60.0, 84.0, 22.0], "text": "live.thisdevice"}},
        {"box": {"id": "obj-msg-init", "maxclass": "message", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [440.0, 120.0, 32.0, 22.0], "text": "init"}},
        # Optional Surge XT & Vital Host patch sync from Tone Mapper
        {"box": {"id": "obj-rx-surge", "maxclass": "newobj", "numinlets": 0, "numoutlets": 1, "outlettype": [""], "patching_rect": [520.0, 60.0, 118.0, 22.0], "text": "receive tn_surge_patch"}},
        {"box": {"id": "obj-prep-surge", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [520.0, 120.0, 105.0, 22.0], "text": "prepend surgepatch"}},
        {"box": {"id": "obj-rx-vital", "maxclass": "newobj", "numinlets": 0, "numoutlets": 1, "outlettype": [""], "patching_rect": [520.0, 160.0, 118.0, 22.0], "text": "receive tn_vital_patch"}},
        {"box": {"id": "obj-prep-vital", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [520.0, 195.0, 105.0, 22.0], "text": "prepend vitalpatch"}},
        # JS engine
        {
            "box": {
                "filename": "attack-override.js",
                "id": "obj-js",
                "maxclass": "newobj",
                "numinlets": 1,
                "numoutlets": 6,
                "outlettype": ["", "", "", "", "", ""],
                "patching_rect": [180.0, 200.0, 130.0, 22.0],
                "saved_object_attributes": {"parameter_enable": 0},
                "text": "js attack-override.js",
                "textfile": {"filename": "attack-override.js", "flags": 0, "embed": 0, "autowatch": 1},
            }
        },
        # UDP OSC out to Surge XT (127.0.0.1:53280)
        {"box": {"id": "obj-udpsend", "maxclass": "newobj", "numinlets": 1, "numoutlets": 0, "patching_rect": [340.0, 260.0, 145.0, 22.0], "text": "udpsend 127.0.0.1 53280"}},
        # Vital Host param override & PRESET reload senders
        {"box": {"id": "obj-tx-vparam", "maxclass": "newobj", "numinlets": 1, "numoutlets": 0, "patching_rect": [340.0, 295.0, 122.0, 22.0], "text": "send tn_vital_param"}},
        {"box": {"id": "obj-tx-vpatch", "maxclass": "newobj", "numinlets": 1, "numoutlets": 0, "patching_rect": [340.0, 325.0, 122.0, 22.0], "text": "send tn_vital_patch"}},
        {"box": {"id": "obj-tx-ujam", "maxclass": "newobj", "numinlets": 1, "numoutlets": 0, "patching_rect": [340.0, 355.0, 126.0, 22.0], "text": "send tn_ujam_attack"}},
        # Status bar
        {
            "box": {
                "bgcolor": [0.14, 0.15, 0.17, 1.0],
                "fontname": "Ableton Sans Medium",
                "fontsize": 9.0,
                "id": "obj-status",
                "maxclass": "comment",
                "numinlets": 1,
                "numoutlets": 0,
                "patching_rect": [180.0, 290.0, 220.0, 20.0],
                "presentation": 1,
                "presentation_rect": [8.0, 120.0, 182.0, 38.0],
                "text": "Scanning track...",
                "textcolor": [0.88, 0.91, 0.94, 1.0],
            }
        },
    ]

    lines = [
        {"patchline": {"source": ["obj-midiin", 0], "destination": ["obj-midiout", 0]}},
        {"patchline": {"source": ["obj-attack", 0], "destination": ["obj-prep-attack", 0]}},
        {"patchline": {"source": ["obj-prep-attack", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-pad", 0], "destination": ["obj-prep-pad", 0]}},
        {"patchline": {"source": ["obj-prep-pad", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-filt", 0], "destination": ["obj-prep-filt", 0]}},
        {"patchline": {"source": ["obj-prep-filt", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-refresh", 0], "destination": ["obj-msg-refresh", 0]}},
        {"patchline": {"source": ["obj-msg-refresh", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-thisdev", 0], "destination": ["obj-msg-init", 0]}},
        {"patchline": {"source": ["obj-msg-init", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-rx-surge", 0], "destination": ["obj-prep-surge", 0]}},
        {"patchline": {"source": ["obj-prep-surge", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-rx-vital", 0], "destination": ["obj-prep-vital", 0]}},
        {"patchline": {"source": ["obj-prep-vital", 0], "destination": ["obj-js", 0]}},
        {"patchline": {"source": ["obj-js", 0], "destination": ["obj-status", 0]}},
        {"patchline": {"source": ["obj-js", 1], "destination": ["obj-readout", 0]}},
        {"patchline": {"source": ["obj-js", 2], "destination": ["obj-udpsend", 0]}},
        {"patchline": {"source": ["obj-js", 3], "destination": ["obj-tx-vparam", 0]}},
        {"patchline": {"source": ["obj-js", 4], "destination": ["obj-tx-vpatch", 0]}},
        {"patchline": {"source": ["obj-js", 5], "destination": ["obj-tx-ujam", 0]}},
    ]

    return {
        "patcher": {
            "fileversion": 1,
            "appversion": {"major": 8, "minor": 6, "revision": 5, "architecture": "x64", "modernui": 1},
            "classnamespace": "box",
            "rect": [100.0, 100.0, 660.0, 380.0],
            "bglocked": 0,
            "openinpresentation": 1,
            "default_fontsize": 10.0,
            "default_fontname": "Ableton Sans Medium",
            "gridonopen": 1,
            "gridsize": [8.0, 8.0],
            "devicewidth": 198.0,
            "description": "Universal synth-aware Attack Override (1 ms .. 4 s, full right = Preset Default) with FM carrier awareness & Pad Assist",
            "boxes": boxes,
            "lines": lines,
            "parameters": {
                "obj-attack": ["Attack Override", "Attack", 0],
                "obj-pad": ["Pad Assist", "PadAssist", 0],
                "obj-filt": ["Track Filter", "Filter", 0],
                "obj-refresh": ["Refresh", "Refresh", 0],
                "parameterbanks": {"0": {"index": 0, "name": "", "parameters": ["-", "-", "-", "-", "-", "-", "-", "-"]}},
                "inherited_shortname": 1,
            },
            "dependency_cache": [
                {"name": "attack-override.js", "bootpath": USER_LIB_DIR.replace("\\", "/"), "type": "TEXT", "implicit": 1}
            ],
            "autosave": 0,
        }
    }


def write_amxd(template_path, patcher_dict, out_path):
    with open(template_path, "rb") as f:
        raw = f.read()
    ptch_pos = raw.index(b"ptch")
    header = raw[:ptch_pos]
    payload = json.dumps(patcher_dict, indent=2).encode("utf-8") + b"\n"
    out = header + b"ptch" + struct.pack("<I", len(payload)) + payload
    with open(out_path, "wb") as f:
        f.write(out)


def main():
    os.makedirs(BASE_DIR, exist_ok=True)
    write_amxd(TEMPLATE_AMXD, build_patcher(), OUT_AMXD)
    print(f"Built {OUT_AMXD} ({os.path.getsize(OUT_AMXD)} bytes)")
    os.makedirs(USER_LIB_DIR, exist_ok=True)
    shutil.copy2(OUT_AMXD, os.path.join(USER_LIB_DIR, "[TN] Attack Override.amxd"))
    shutil.copy2(JS_SRC, os.path.join(USER_LIB_DIR, "attack-override.js"))
    print(f"Installed standalone Attack Override device to {USER_LIB_DIR}")


if __name__ == "__main__":
    main()
