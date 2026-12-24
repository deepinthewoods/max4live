"""Build 6 standalone Max for Live Instrument hosts for all unlocked UJAM VST2 instruments:
  - [TN] UJAM SE-BRAAASS.amxd
  - [TN] UJAM SE-STRIIIINGS.amxd
  - [TN] UJAM VB-DANDY.amxd
  - [TN] UJAM VB-MELLOW.amxd
  - [TN] UJAM VG-AMBER2.amxd
  - [TN] UJAM VG-SPARKLE2.amxd

Each host:
  - Hosts the UJAM VST2 DLL natively inside Max [vst~]
  - Receives lossless .fxb preset paths from [TN] Tone Mapper via [receive tn_ujam_patch] -> [route <ID>] -> read
  - Includes a built-in onset-triggered quadratic audio swell VCA driven by [TN] Attack Override
    via [receive tn_ujam_attack] -> [route <ID>] (transparent 1.0 pass-through in PRESET mode;
    smooth 15..4000 ms pad bloom on chord onset when Attack Override is active, Latch-safe!)
  - Exposes Open UI / Hide buttons and Output Gain (live.gain~)

Installs copies to:
  - tone-mapper/ujam/hosts/
  - User Library/Presets/Instruments/Max Instrument/Tone Mapper/
"""
import json
import os
import shutil
import struct

TEMPLATE_INST_AMXD = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\MIDI Effects"
    r"\Max MIDI Effect\max4live\TN retune pitch sampler.amxd"
)
BASE_DIR = r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper"
HOSTS_DIR = os.path.join(BASE_DIR, "ujam", "hosts")
USER_LIB_DIR = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\Instruments"
    r"\Max Instrument\Tone Mapper"
)

# (inst_id, title, dll_path, accent_rgba, key_idx, latch_idx, t2_name, t2_idx, t2_kind)
# t2_kind: "toggle" (0/1 -> 0.0/1.0) or "speed" (0/1/2 Half/Normal/Double -> 0.0/0.5/1.0)
INSTRUMENTS = [
    ("SE-BRAAASS",    "UJAM BRAAASS",    "C:/Vst/UJAM/SE-BRAAASS.dll",    [0.95, 0.72, 0.30, 1.0], 5, 2, "Speed",       4,  "speed"),
    ("SE-STRIIIINGS", "UJAM STRIIIINGS", "C:/Vst/UJAM/SE-STRIIIINGS.dll", [0.85, 0.55, 0.95, 1.0], 5, 2, "Speed",       4,  "speed"),
    ("VB-DANDY",      "UJAM VB-DANDY",   "C:/Vst/UJAM/VB-DANDY.dll",      [0.45, 0.85, 0.65, 1.0], 9, 5, "DropD",       11, "toggle"),
    ("VB-MELLOW",     "UJAM VB-MELLOW",  "C:/Vst/UJAM/VB-MELLOW.dll",     [0.55, 0.88, 0.55, 1.0], 9, 5, "DropD",       11, "toggle"),
    ("VG-AMBER2",     "UJAM VG-AMBER2",  "C:/Vst/UJAM/VG-AMBER2.dll",     [0.98, 0.62, 0.32, 1.0], 2, 3, "Open Chords", 4,  "toggle"),
    ("VG-SPARKLE2",   "UJAM VG-SPARKLE", "C:/Vst/UJAM/VG-SPARKLE2.dll",   [0.45, 0.82, 0.98, 1.0], 2, 3, "Open Chords", 4,  "toggle"),
]

SONGKEY_ENUM = [
    "-", "C / Am", "C# / Bbm", "D / Bm", "Eb / Cm", "E / C#m", "F / Dm",
    "F# / Ebm", "G / Em", "Ab / Fm", "A / F#m", "Bb / Gm", "B / Abm",
]


def build_patcher(inst_id, title, dll_path, accent_rgba, key_param_idx, latch_idx, t2_name, t2_idx, t2_kind):
    boxes = [
        # Title
        {
            "box": {
                "fontface": 1, "fontname": "Ableton Sans Bold", "fontsize": 10.5,
                "id": "obj-title", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [20.0, 15.0, 175.0, 18.0], "presentation": 1,
                "presentation_rect": [10.0, 6.0, 175.0, 18.0],
                "text": title, "textcolor": accent_rgba,
            }
        },
        # Open UI / Hide buttons
        {
            "box": {
                "id": "obj-open-btn", "maxclass": "live.text", "mode": 0,
                "numinlets": 1, "numoutlets": 2, "outlettype": ["", ""],
                "parameter_enable": 1, "patching_rect": [20.0, 50.0, 90.0, 22.0],
                "presentation": 1, "presentation_rect": [10.0, 32.0, 108.0, 26.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["val1", "val2"], "parameter_longname": "Open UI",
                        "parameter_mmax": 1, "parameter_shortname": "OpenUI", "parameter_type": 2,
                    }
                },
                "text": "Open UJAM UI", "varname": "OpenUjamUI",
            }
        },
        {"box": {"id": "obj-msg-open", "maxclass": "message", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [20.0, 88.0, 36.0, 22.0], "text": "open"}},
        {
            "box": {
                "id": "obj-close-btn", "maxclass": "live.text", "mode": 0,
                "numinlets": 1, "numoutlets": 2, "outlettype": ["", ""],
                "parameter_enable": 1, "patching_rect": [120.0, 50.0, 60.0, 22.0],
                "presentation": 1, "presentation_rect": [124.0, 32.0, 56.0, 26.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["val1", "val2"], "parameter_longname": "Close UI",
                        "parameter_mmax": 1, "parameter_shortname": "CloseUI", "parameter_type": 2,
                    }
                },
                "text": "Hide", "varname": "CloseUjamUI",
            }
        },
        {"box": {"id": "obj-msg-close", "maxclass": "message", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [120.0, 88.0, 46.0, 22.0], "text": "wclose"}},
        # Output Gain
        {
            "box": {
                "id": "obj-gain", "maxclass": "live.gain~", "orientation": 1,
                "numinlets": 2, "numoutlets": 5, "outlettype": ["signal", "signal", "", "float", "list"],
                "parameter_enable": 1, "patching_rect": [200.0, 395.0, 160.0, 38.0],
                "presentation": 1, "presentation_rect": [10.0, 66.0, 170.0, 38.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_initial": [0.0], "parameter_initial_enable": 1,
                        "parameter_longname": "Output Gain", "parameter_mmax": 6.0, "parameter_mmin": -70.0,
                        "parameter_shortname": "Gain", "parameter_type": 0, "parameter_unitstyle": 4,
                    }
                },
                "varname": "OutputGain",
            }
        },
        # Auto-synced SongKey + ID75 UJAM Toggle Controls (CC 80 = Latch, CC 81 = per-plugin toggle)
        {
            "box": {
                "fontname": "Ableton Sans Medium", "fontsize": 9.0,
                "id": "obj-key-lbl", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [20.0, 415.0, 52.0, 18.0], "presentation": 1,
                "presentation_rect": [10.0, 106.0, 46.0, 18.0],
                "text": "Key", "textcolor": [0.78, 0.82, 0.88, 1.0],
            }
        },
        {
            "box": {
                "id": "obj-songkey", "maxclass": "live.menu",
                "numinlets": 1, "numoutlets": 3, "outlettype": ["", "", "float"],
                "parameter_enable": 1, "patching_rect": [80.0, 415.0, 90.0, 18.0],
                "presentation": 1, "presentation_rect": [42.0, 106.0, 138.0, 16.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": SONGKEY_ENUM,
                        "parameter_initial": [0.0], "parameter_initial_enable": 1,
                        "parameter_longname": "SongKey", "parameter_mmax": 12,
                        "parameter_shortname": "SongKey", "parameter_type": 2,
                    }
                },
                "varname": "SongKey",
            }
        },
        {"box": {"id": "obj-key-div", "maxclass": "newobj", "numinlets": 2, "numoutlets": 1, "outlettype": ["float"], "patching_rect": [80.0, 445.0, 36.0, 22.0], "text": "/ 12."}},
        {"box": {"id": "obj-key-prep", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [80.0, 475.0, 74.0, 22.0], "text": f"prepend {key_param_idx}"}},
        {"box": {"id": "obj-key-trig", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": ["bang"], "patching_rect": [420.0, 235.0, 24.0, 22.0], "text": "t b"}},
        {"box": {"id": "obj-key-del", "maxclass": "newobj", "numinlets": 2, "numoutlets": 1, "outlettype": ["bang"], "patching_rect": [420.0, 265.0, 54.0, 22.0], "text": "delay 80"}},
        # CC 80 -> Latch toggle
        {
            "box": {
                "id": "obj-latch", "maxclass": "live.text", "mode": 1,
                "numinlets": 1, "numoutlets": 2, "outlettype": ["", ""],
                "parameter_enable": 1, "patching_rect": [200.0, 490.0, 66.0, 20.0],
                "presentation": 1, "presentation_rect": [10.0, 128.0, 78.0, 20.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["Off", "On"],
                        "parameter_initial": [0.0], "parameter_initial_enable": 1,
                        "parameter_longname": "Latch", "parameter_mmax": 1,
                        "parameter_shortname": "Latch", "parameter_type": 2,
                    }
                },
                "text": "Latch", "texton": "Latch ON", "varname": "Latch",
            }
        },
        {"box": {"id": "obj-latch-prep", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [200.0, 520.0, 74.0, 22.0], "text": f"prepend {latch_idx}"}},
        # CC 81 -> Per-plugin toggle (Speed / DropD / Open Chords)
        (
            {
                "box": {
                    "id": "obj-t2", "maxclass": "live.menu",
                    "numinlets": 1, "numoutlets": 3, "outlettype": ["", "", "float"],
                    "parameter_enable": 1, "patching_rect": [300.0, 490.0, 86.0, 18.0],
                    "presentation": 1, "presentation_rect": [94.0, 130.0, 86.0, 16.0],
                    "saved_attribute_attributes": {
                        "valueof": {
                            "parameter_enum": ["Half", "Normal", "Double"],
                            "parameter_initial": [1.0], "parameter_initial_enable": 1,
                            "parameter_longname": t2_name, "parameter_mmax": 2,
                            "parameter_shortname": t2_name, "parameter_type": 2,
                        }
                    },
                    "varname": t2_name.replace(" ", ""),
                }
            }
            if t2_kind == "speed"
            else {
                "box": {
                    "id": "obj-t2", "maxclass": "live.text", "mode": 1,
                    "numinlets": 1, "numoutlets": 2, "outlettype": ["", ""],
                    "parameter_enable": 1, "patching_rect": [300.0, 490.0, 86.0, 20.0],
                    "presentation": 1, "presentation_rect": [94.0, 128.0, 86.0, 20.0],
                    "saved_attribute_attributes": {
                        "valueof": {
                            "parameter_enum": ["Off", "On"],
                            "parameter_initial": [0.0], "parameter_initial_enable": 1,
                            "parameter_longname": t2_name, "parameter_mmax": 1,
                            "parameter_shortname": t2_name, "parameter_type": 2,
                        }
                    },
                    "text": t2_name, "texton": f"{t2_name} ON", "varname": t2_name.replace(" ", ""),
                }
            }
        ),
        {"box": {"id": "obj-t2-div", "maxclass": "newobj", "numinlets": 2, "numoutlets": 1, "outlettype": ["float"], "patching_rect": [300.0, 520.0, 40.0, 22.0], "text": "/ 2." if t2_kind == "speed" else "/ 1."}},
        {"box": {"id": "obj-t2-prep", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [300.0, 550.0, 74.0, 22.0], "text": f"prepend {t2_idx}"}},
        # Status label
        {
            "box": {
                "bgcolor": [0.14, 0.15, 0.17, 1.0], "fontname": "Ableton Sans Medium", "fontsize": 8.0,
                "id": "obj-status", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [20.0, 560.0, 240.0, 20.0], "presentation": 1,
                "presentation_rect": [10.0, 152.0, 170.0, 15.0],
                "text": f"{inst_id} (Auto Key + CC80/81)",
                "textcolor": [0.75, 0.82, 0.90, 1.0],
            }
        },
        # MIDI input -> midiparse -> midievent for [vst~]
        {"box": {"id": "obj-midiin", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": ["int"], "patching_rect": [260.0, 20.0, 40.0, 22.0], "text": "midiin"}},
        {"box": {"id": "obj-midiparse", "maxclass": "newobj", "numinlets": 1, "numoutlets": 8, "outlettype": ["", "", "", "int", "int", "", "int", ""], "patching_rect": [260.0, 56.0, 180.0, 22.0], "text": "midiparse"}},
        {"box": {"id": "obj-note", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [200.0, 100.0, 115.0, 22.0], "text": "prepend midievent 144"}},
        {"box": {"id": "obj-cc", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [325.0, 100.0, 115.0, 22.0], "text": "prepend midievent 176"}},
        {"box": {"id": "obj-pb", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [450.0, 100.0, 125.0, 22.0], "text": "prepend midievent 224 0"}},

        # Receive lossless UJAM .fxb path from [TN] Tone Mapper
        {"box": {"id": "obj-rx-patch", "maxclass": "newobj", "numinlets": 0, "numoutlets": 1, "outlettype": [""], "patching_rect": [420.0, 145.0, 122.0, 22.0], "text": "receive tn_ujam_patch"}},
        {"box": {"id": "obj-route-patch", "maxclass": "newobj", "numinlets": 2, "numoutlets": 2, "outlettype": ["", ""], "patching_rect": [420.0, 175.0, 128.0, 22.0], "text": f"route {inst_id}"}},
        {"box": {"id": "obj-prep-read", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [420.0, 205.0, 78.0, 22.0], "text": "prepend read"}},
        # Receive VST2 param morphs from [TN] UJAM Macro Morpher ("<ID> <1-based idx> <norm>")
        {"box": {"id": "obj-rx-param", "maxclass": "newobj", "numinlets": 0, "numoutlets": 1, "outlettype": [""], "patching_rect": [260.0, 145.0, 126.0, 22.0], "text": "receive tn_ujam_param"}},
        {"box": {"id": "obj-route-param", "maxclass": "newobj", "numinlets": 2, "numoutlets": 2, "outlettype": ["", ""], "patching_rect": [260.0, 175.0, 128.0, 22.0], "text": f"route {inst_id}"}},

        # Core [vst~] hosting the UJAM VST2 DLL
        {
            "box": {
                "autosave": 0, "id": "obj-vst", "maxclass": "newobj",
                "numinlets": 2, "numoutlets": 8,
                "outlettype": ["signal", "signal", "", "list", "int", "", "", ""],
                "patching_rect": [200.0, 240.0, 220.0, 22.0],
                "saved_object_attributes": {"parameter_enable": 0, "parameter_mappable": 0},
                "text": f'vst~ "{dll_path}"',
            }
        },

        # --- Built-in Attack Override Onset Swell VCA (Latch-safe, 1.0 transparent in PRESET mode) ---
        # Receive attack_ms (-1 or <=15 = bypass/1.0, >15 = onset swell duration in ms)
        {"box": {"id": "obj-rx-att", "maxclass": "newobj", "numinlets": 0, "numoutlets": 1, "outlettype": [""], "patching_rect": [575.0, 100.0, 126.0, 22.0], "text": "receive tn_ujam_attack"}},
        {"box": {"id": "obj-route-att", "maxclass": "newobj", "numinlets": 2, "numoutlets": 2, "outlettype": ["", ""], "patching_rect": [575.0, 130.0, 128.0, 22.0], "text": f"route {inst_id}"}},
        # Store active attack_ms (float) & compute gate_open = (ms > 15.)
        {"box": {"id": "obj-att-gt", "maxclass": "newobj", "numinlets": 2, "numoutlets": 1, "outlettype": ["int"], "patching_rect": [575.0, 165.0, 46.0, 22.0], "text": "> 15."}},
        {"box": {"id": "obj-att-sel0", "maxclass": "newobj", "numinlets": 2, "numoutlets": 2, "outlettype": ["bang", ""], "patching_rect": [635.0, 195.0, 36.0, 22.0], "text": "sel 0"}},
        {"box": {"id": "obj-msg-unity", "maxclass": "message", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [635.0, 230.0, 42.0, 22.0], "text": "1. 10"}},
        {"box": {"id": "obj-load-unity", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": ["bang"], "patching_rect": [700.0, 195.0, 58.0, 22.0], "text": "loadbang"}},
        # Detect chord onset from MIDI note-on (vel > 0), debounced 45ms so chords trigger once
        {"box": {"id": "obj-unpack", "maxclass": "newobj", "numinlets": 1, "numoutlets": 2, "outlettype": ["int", "int"], "patching_rect": [520.0, 56.0, 62.0, 22.0], "text": "unpack 0 0"}},
        {"box": {"id": "obj-vel-gt", "maxclass": "newobj", "numinlets": 2, "numoutlets": 1, "outlettype": ["int"], "patching_rect": [595.0, 56.0, 32.0, 22.0], "text": "> 0"}},
        {"box": {"id": "obj-vel-sel", "maxclass": "newobj", "numinlets": 2, "numoutlets": 2, "outlettype": ["bang", ""], "patching_rect": [640.0, 56.0, 36.0, 22.0], "text": "sel 1"}},
        {"box": {"id": "obj-debounce", "maxclass": "newobj", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [685.0, 56.0, 74.0, 22.0], "text": "speedlim 45"}},
        # Gate note-on bang by (attack_ms > 15.) -> trigger stored attack_ms -> "0. 4, 1. $1" -> line~
        {"box": {"id": "obj-gate", "maxclass": "newobj", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [540.0, 200.0, 44.0, 22.0], "text": "gate 1 0"}},
        {"box": {"id": "obj-f-ms", "maxclass": "newobj", "numinlets": 2, "numoutlets": 1, "outlettype": ["float"], "patching_rect": [540.0, 232.0, 42.0, 22.0], "text": "f 500."}},
        {"box": {"id": "obj-msg-ramp", "maxclass": "message", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [540.0, 265.0, 74.0, 22.0], "text": "0. 4, 1. $1"}},
        {"box": {"id": "obj-line", "maxclass": "newobj", "numinlets": 2, "numoutlets": 2, "outlettype": ["signal", "bang"], "patching_rect": [540.0, 300.0, 46.0, 22.0], "text": "line~ 1."}},
        # Quadratic curve (v*v): exponential musical bloom, bit-exact 1.0 when bypassed!
        {"box": {"id": "obj-curve", "maxclass": "newobj", "numinlets": 2, "numoutlets": 1, "outlettype": ["signal"], "patching_rect": [540.0, 330.0, 32.0, 22.0], "text": "*~"}},
        {"box": {"id": "obj-mul-l", "maxclass": "newobj", "numinlets": 2, "numoutlets": 1, "outlettype": ["signal"], "patching_rect": [200.0, 345.0, 32.0, 22.0], "text": "*~"}},
        {"box": {"id": "obj-mul-r", "maxclass": "newobj", "numinlets": 2, "numoutlets": 1, "outlettype": ["signal"], "patching_rect": [250.0, 345.0, 32.0, 22.0], "text": "*~"}},

        # Stereo audio out
        {"box": {"id": "obj-plugout", "maxclass": "newobj", "numinlets": 2, "numoutlets": 2, "outlettype": ["signal", "signal"], "patching_rect": [200.0, 450.0, 55.0, 22.0], "text": "plugout~"}},
    ]

    lines = [
        {"patchline": {"source": ["obj-open-btn", 0], "destination": ["obj-msg-open", 0]}},
        {"patchline": {"source": ["obj-msg-open", 0], "destination": ["obj-vst", 0]}},
        {"patchline": {"source": ["obj-close-btn", 0], "destination": ["obj-msg-close", 0]}},
        {"patchline": {"source": ["obj-msg-close", 0], "destination": ["obj-vst", 0]}},
        {"patchline": {"source": ["obj-midiin", 0], "destination": ["obj-midiparse", 0]}},
        {"patchline": {"source": ["obj-midiparse", 0], "destination": ["obj-note", 0]}},
        {"patchline": {"source": ["obj-midiparse", 2], "destination": ["obj-cc", 0]}},
        {"patchline": {"source": ["obj-midiparse", 5], "destination": ["obj-pb", 0]}},
        {"patchline": {"source": ["obj-note", 0], "destination": ["obj-vst", 0]}},
        {"patchline": {"source": ["obj-cc", 0], "destination": ["obj-vst", 0]}},
        {"patchline": {"source": ["obj-pb", 0], "destination": ["obj-vst", 0]}},
        {"patchline": {"source": ["obj-rx-patch", 0], "destination": ["obj-route-patch", 0]}},
        {"patchline": {"source": ["obj-route-patch", 0], "destination": ["obj-prep-read", 0]}},
        {"patchline": {"source": ["obj-prep-read", 0], "destination": ["obj-vst", 0]}},
        # Re-apply SongKey 80ms after .fxb preset load so Tone Mapper never resets key
        {"patchline": {"source": ["obj-route-patch", 0], "destination": ["obj-key-trig", 0]}},
        {"patchline": {"source": ["obj-key-trig", 0], "destination": ["obj-key-del", 0]}},
        {"patchline": {"source": ["obj-key-del", 0], "destination": ["obj-songkey", 0]}},
        {"patchline": {"source": ["obj-songkey", 0], "destination": ["obj-key-div", 0]}},
        {"patchline": {"source": ["obj-key-div", 0], "destination": ["obj-key-prep", 0]}},
        {"patchline": {"source": ["obj-key-prep", 0], "destination": ["obj-vst", 0]}},
        # Latch & per-plugin toggle wiring -> [vst~]
        {"patchline": {"source": ["obj-latch", 0], "destination": ["obj-latch-prep", 0]}},
        {"patchline": {"source": ["obj-latch-prep", 0], "destination": ["obj-vst", 0]}},
        {"patchline": {"source": ["obj-t2", 0], "destination": ["obj-t2-div", 0]}},
        {"patchline": {"source": ["obj-t2-div", 0], "destination": ["obj-t2-prep", 0]}},
        {"patchline": {"source": ["obj-t2-prep", 0], "destination": ["obj-vst", 0]}},
        {"patchline": {"source": ["obj-rx-param", 0], "destination": ["obj-route-param", 0]}},
        {"patchline": {"source": ["obj-route-param", 0], "destination": ["obj-vst", 0]}},
        # Attack Override onset swell wiring
        {"patchline": {"source": ["obj-midiparse", 0], "destination": ["obj-unpack", 0]}},
        {"patchline": {"source": ["obj-unpack", 1], "destination": ["obj-vel-gt", 0]}},
        {"patchline": {"source": ["obj-vel-gt", 0], "destination": ["obj-vel-sel", 0]}},
        {"patchline": {"source": ["obj-vel-sel", 0], "destination": ["obj-debounce", 0]}},
        {"patchline": {"source": ["obj-debounce", 0], "destination": ["obj-gate", 1]}},
        {"patchline": {"source": ["obj-rx-att", 0], "destination": ["obj-route-att", 0]}},
        {"patchline": {"source": ["obj-route-att", 0], "destination": ["obj-att-gt", 0]}},
        {"patchline": {"source": ["obj-route-att", 0], "destination": ["obj-f-ms", 1]}},
        {"patchline": {"source": ["obj-att-gt", 0], "destination": ["obj-gate", 0]}},
        {"patchline": {"source": ["obj-att-gt", 0], "destination": ["obj-att-sel0", 0]}},
        {"patchline": {"source": ["obj-att-sel0", 0], "destination": ["obj-msg-unity", 0]}},
        {"patchline": {"source": ["obj-load-unity", 0], "destination": ["obj-msg-unity", 0]}},
        {"patchline": {"source": ["obj-msg-unity", 0], "destination": ["obj-line", 0]}},
        {"patchline": {"source": ["obj-gate", 0], "destination": ["obj-f-ms", 0]}},
        {"patchline": {"source": ["obj-f-ms", 0], "destination": ["obj-msg-ramp", 0]}},
        {"patchline": {"source": ["obj-msg-ramp", 0], "destination": ["obj-line", 0]}},
        {"patchline": {"source": ["obj-line", 0], "destination": ["obj-curve", 0]}},
        {"patchline": {"source": ["obj-line", 0], "destination": ["obj-curve", 1]}},
        # Audio signal path through onset swell VCA -> live.gain~ -> plugout~
        {"patchline": {"source": ["obj-vst", 0], "destination": ["obj-mul-l", 0]}},
        {"patchline": {"source": ["obj-vst", 1], "destination": ["obj-mul-r", 0]}},
        {"patchline": {"source": ["obj-curve", 0], "destination": ["obj-mul-l", 1]}},
        {"patchline": {"source": ["obj-curve", 0], "destination": ["obj-mul-r", 1]}},
        {"patchline": {"source": ["obj-mul-l", 0], "destination": ["obj-gain", 0]}},
        {"patchline": {"source": ["obj-mul-r", 0], "destination": ["obj-gain", 1]}},
        {"patchline": {"source": ["obj-gain", 0], "destination": ["obj-plugout", 0]}},
        {"patchline": {"source": ["obj-gain", 1], "destination": ["obj-plugout", 1]}},
    ]

    return {
        "patcher": {
            "fileversion": 1,
            "appversion": {"major": 8, "minor": 6, "revision": 5, "architecture": "x64", "modernui": 1},
            "classnamespace": "box",
            "rect": [100.0, 100.0, 820.0, 520.0],
            "bglocked": 0, "openinpresentation": 1,
            "default_fontsize": 10.0, "default_fontname": "Ableton Sans Medium",
            "gridonopen": 1, "gridsize": [8.0, 8.0], "devicewidth": 192.0,
            "description": f"Max for Live VST2 host for UJAM {inst_id} with lossless Tone Mapper recall & Attack Override swell",
            "boxes": boxes, "lines": lines,
            "parameters": {
                "obj-open-btn": ["Open UI", "OpenUI", 0],
                "obj-close-btn": ["Close UI", "CloseUI", 0],
                "obj-gain": ["Output Gain", "Gain", 0],
                "obj-songkey": ["SongKey", "SongKey", 0],
                "obj-latch": ["Latch", "Latch", 0],
                "obj-t2": [t2_name, t2_name, 0],
                "parameterbanks": {"0": {"index": 0, "name": "", "parameters": ["-", "-", "-", "-", "-", "-", "-", "-"]}},
                "inherited_shortname": 1,
            },
            "autosave": 0,
        }
    }


def main():
    with open(TEMPLATE_INST_AMXD, "rb") as f:
        raw = f.read()
    ptch_pos = raw.index(b"ptch")
    header = raw[:ptch_pos]
    os.makedirs(HOSTS_DIR, exist_ok=True)
    os.makedirs(USER_LIB_DIR, exist_ok=True)

    for inst_id, title, dll_path, accent, key_idx, latch_idx, t2_name, t2_idx, t2_kind in INSTRUMENTS:
        fname = f"[TN] UJAM {inst_id}.amxd"
        payload = json.dumps(build_patcher(inst_id, title, dll_path, accent, key_idx, latch_idx, t2_name, t2_idx, t2_kind), indent=2).encode("utf-8") + b"\n"
        out = header + b"ptch" + struct.pack("<I", len(payload)) + payload
        p1 = os.path.join(HOSTS_DIR, fname)
        p2 = os.path.join(USER_LIB_DIR, fname)
        with open(p1, "wb") as f:
            f.write(out)
        shutil.copy2(p1, p2)
        print(f"Built & installed {fname} ({len(out)} bytes)")


if __name__ == "__main__":
    main()
