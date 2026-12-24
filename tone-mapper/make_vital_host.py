"""Build standalone Max for Live Instrument '[TN] Vital Host.amxd'.

Hosts C:/Vst/Vital.dll (VST2 x64) natively inside Max's [vst~] object so:
  - [TN] Tone Mapper can recall ALL 3,338 .vital presets 100% losslessly via [receive tn_vital_patch] -> read <file.fxp>
  - [TN] Attack Override can sweep Vital's Envelope 1 Attack/Decay/Sustain & Envelope 2 Attack via [receive tn_vital_param]
  - Full MIDI (polyphonic notes, velocity, CC, sustain pedal, pitch bend) passes straight into Vital
  - 'Open Vital UI' button opens Vital's full GUI anytime

Writes:
  - tone-mapper/[TN] Vital Host.amxd
  - User Library/Presets/Instruments/Max Instrument/Tone Mapper/[TN] Vital Host.amxd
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
OUT_AMXD = os.path.join(BASE_DIR, "[TN] Vital Host.amxd")
USER_LIB_DIR = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\Instruments"
    r"\Max Instrument\Tone Mapper"
)


def build_patcher():
    boxes = [
        # Title
        {
            "box": {
                "fontface": 1, "fontname": "Ableton Sans Bold", "fontsize": 10.5,
                "id": "obj-title", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [20.0, 15.0, 150.0, 18.0], "presentation": 1,
                "presentation_rect": [10.0, 6.0, 160.0, 18.0],
                "text": "VITAL HOST (VST2)", "textcolor": [0.55, 0.72, 1.0, 1.0],
            }
        },
        # Open Vital UI button
        {
            "box": {
                "id": "obj-open-btn", "maxclass": "live.text", "mode": 0,
                "numinlets": 1, "numoutlets": 2, "outlettype": ["", ""],
                "parameter_enable": 1, "patching_rect": [20.0, 50.0, 90.0, 22.0],
                "presentation": 1, "presentation_rect": [10.0, 32.0, 108.0, 26.0],
                "saved_attribute_attributes": {
                    "valueof": {
                        "parameter_enum": ["val1", "val2"], "parameter_longname": "Open Vital UI",
                        "parameter_mmax": 1, "parameter_shortname": "OpenUI", "parameter_type": 2,
                    }
                },
                "text": "Open Vital UI", "varname": "OpenVitalUI",
            }
        },
        {"box": {"id": "obj-msg-open", "maxclass": "message", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [20.0, 88.0, 36.0, 22.0], "text": "open"}},
        # Close UI button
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
                "text": "Hide", "varname": "CloseVitalUI",
            }
        },
        {"box": {"id": "obj-msg-close", "maxclass": "message", "numinlets": 2, "numoutlets": 1, "outlettype": [""], "patching_rect": [120.0, 88.0, 46.0, 22.0], "text": "wclose"}},
        # Output Gain dial (defaults 0 dB)
        {
            "box": {
                "id": "obj-gain", "maxclass": "live.gain~", "orientation": 1,
                "numinlets": 2, "numoutlets": 5, "outlettype": ["signal", "signal", "", "float", "list"],
                "parameter_enable": 1, "patching_rect": [200.0, 290.0, 160.0, 38.0],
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
        # Status label
        {
            "box": {
                "bgcolor": [0.14, 0.15, 0.17, 1.0], "fontname": "Ableton Sans Medium", "fontsize": 9.0,
                "id": "obj-status", "maxclass": "comment", "numinlets": 1, "numoutlets": 0,
                "patching_rect": [20.0, 360.0, 220.0, 22.0], "presentation": 1,
                "presentation_rect": [10.0, 114.0, 170.0, 38.0],
                "text": "Ready (3,338 Vital patches via Tone Mapper)",
                "textcolor": [0.85, 0.90, 0.96, 1.0],
            }
        },
        # MIDI input -> midiparse -> midievent for [vst~]
        {"box": {"id": "obj-midiin", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": ["int"], "patching_rect": [260.0, 20.0, 40.0, 22.0], "text": "midiin"}},
        {"box": {"id": "obj-midiparse", "maxclass": "newobj", "numinlets": 1, "numoutlets": 8, "outlettype": ["", "", "", "int", "int", "", "int", ""], "patching_rect": [260.0, 56.0, 180.0, 22.0], "text": "midiparse"}},
        {"box": {"id": "obj-note", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [220.0, 100.0, 115.0, 22.0], "text": "prepend midievent 144"}},
        {"box": {"id": "obj-cc", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [345.0, 100.0, 115.0, 22.0], "text": "prepend midievent 176"}},
        {"box": {"id": "obj-pb", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [470.0, 100.0, 125.0, 22.0], "text": "prepend midievent 224 0"}},
        # Receive lossless Vital .fxp path from [TN] Tone Mapper (and PRESET restore from [TN] Attack Override)
        {"box": {"id": "obj-rx-patch", "maxclass": "newobj", "numinlets": 0, "numoutlets": 1, "outlettype": [""], "patching_rect": [420.0, 150.0, 118.0, 22.0], "text": "receive tn_vital_patch"}},
        {"box": {"id": "obj-prep-read", "maxclass": "newobj", "numinlets": 1, "numoutlets": 1, "outlettype": [""], "patching_rect": [420.0, 184.0, 78.0, 22.0], "text": "prepend read"}},
        # Receive Vital envelope overrides from [TN] Attack Override (1-based vst~ param index + norm float)
        {"box": {"id": "obj-rx-param", "maxclass": "newobj", "numinlets": 0, "numoutlets": 1, "outlettype": [""], "patching_rect": [550.0, 150.0, 122.0, 22.0], "text": "receive tn_vital_param"}},
        # Core [vst~] hosting C:/Vst/Vital.dll
        {
            "box": {
                "autosave": 0, "id": "obj-vst", "maxclass": "newobj",
                "numinlets": 2, "numoutlets": 8,
                "outlettype": ["signal", "signal", "", "list", "int", "", "", ""],
                "patching_rect": [200.0, 230.0, 195.0, 22.0],
                "saved_object_attributes": {"parameter_enable": 0, "parameter_mappable": 0},
                "text": 'vst~ "C:/Vst/Vital.dll"',
            }
        },
        # Stereo audio out to Ableton track
        {"box": {"id": "obj-plugout", "maxclass": "newobj", "numinlets": 2, "numoutlets": 2, "outlettype": ["signal", "signal"], "patching_rect": [200.0, 350.0, 55.0, 22.0], "text": "plugout~"}},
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
        {"patchline": {"source": ["obj-rx-patch", 0], "destination": ["obj-prep-read", 0]}},
        {"patchline": {"source": ["obj-prep-read", 0], "destination": ["obj-vst", 0]}},
        {"patchline": {"source": ["obj-rx-param", 0], "destination": ["obj-vst", 0]}},
        {"patchline": {"source": ["obj-vst", 0], "destination": ["obj-gain", 0]}},
        {"patchline": {"source": ["obj-vst", 1], "destination": ["obj-gain", 1]}},
        {"patchline": {"source": ["obj-gain", 0], "destination": ["obj-plugout", 0]}},
        {"patchline": {"source": ["obj-gain", 1], "destination": ["obj-plugout", 1]}},
    ]

    return {
        "patcher": {
            "fileversion": 1,
            "appversion": {"major": 8, "minor": 6, "revision": 5, "architecture": "x64", "modernui": 1},
            "classnamespace": "box",
            "rect": [100.0, 100.0, 720.0, 440.0],
            "bglocked": 0, "openinpresentation": 1,
            "default_fontsize": 10.0, "default_fontname": "Ableton Sans Medium",
            "gridonopen": 1, "gridsize": [8.0, 8.0], "devicewidth": 192.0,
            "description": "Max for Live VST2 host for Vital enabling lossless 3,338-preset Tone Mapper recall & Attack Override",
            "boxes": boxes, "lines": lines,
            "parameters": {
                "obj-open-btn": ["Open Vital UI", "OpenUI", 0],
                "obj-close-btn": ["Close UI", "CloseUI", 0],
                "obj-gain": ["Output Gain", "Gain", 0],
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
    payload = json.dumps(build_patcher(), indent=2).encode("utf-8") + b"\n"
    out = header + b"ptch" + struct.pack("<I", len(payload)) + payload
    with open(OUT_AMXD, "wb") as f:
        f.write(out)
    os.makedirs(USER_LIB_DIR, exist_ok=True)
    shutil.copy2(OUT_AMXD, os.path.join(USER_LIB_DIR, "[TN] Vital Host.amxd"))
    print(f"Built & installed {OUT_AMXD} ({len(out)} bytes) -> {USER_LIB_DIR}")


if __name__ == "__main__":
    main()
