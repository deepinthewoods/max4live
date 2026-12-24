"""Compute and embed exact `discrete` (boolean per parameter) flags into all Synth1
tonemap JSON banks (using Synth1_All's 16,359 presets so small packs inherit accurate
classifications).

Ableton native synths (Operator, etc.) expose `is_quantized` natively via Live's LOM;
VST2 plugins like Synth1 do not, so embedding `discrete` lets Tone Mapper snap dropdowns,
switches, and selectors cleanly while smoothly interpolating continuous sliders.
"""
import json
import os

BANKS_DIR = r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper\banks"

ALWAYS_DISCRETE_SUBSTR = (
    "midi ctrl src",
    "midi ctrl assign",
    "on/off",
    "switch",
    "algorithm",
    "shape",
    "type",
    "mode",
    "destination",
    "sync",
    "octave",
    "oct range",
    "voice num",
    "pitch bend range",
    "ring modulation",
)


def compute_synth1_discrete():
    all_path = os.path.join(BANKS_DIR, "Synth1_All_tonemap.json")
    with open(all_path, "r", encoding="utf-8") as f:
        doc = json.load(f)
    pnames = doc["param_names"]
    presets = doc["presets"]
    flags = []
    disc_names = []
    cont_names = []
    for k, nm in enumerate(pnames):
        uniq = len({round(p["values"][k], 4) for p in presets})
        low = nm.lower()
        is_disc = (uniq <= 16) or any(sub in low for sub in ALWAYS_DISCRETE_SUBSTR)
        # filter kbd track has 128 continuous steps; osc2 kbd track has 2 (caught by uniq <= 16)
        if low == "filter kbd track":
            is_disc = False
        flags.append(bool(is_disc))
        (disc_names if is_disc else cont_names).append(f"{nm}({uniq})")
    print(f"Synth1 classification: {sum(flags)} discrete, {len(flags) - sum(flags)} continuous")
    print("  Discrete  :", ", ".join(disc_names))
    print("  Continuous:", ", ".join(cont_names[:18]), "...")
    return flags


def main():
    s1_flags = compute_synth1_discrete()
    for fname in (
        "Synth1_All_tonemap.json",
        "Synth1_DungeonSynth_tonemap.json",
        "Synth1_Hardstyle_tonemap.json",
    ):
        path = os.path.join(BANKS_DIR, fname)
        with open(path, "r", encoding="utf-8") as f:
            doc = json.load(f)
        doc["discrete"] = s1_flags
        with open(path, "w", encoding="utf-8") as f:
            json.dump(doc, f, separators=(",", ":"))
        print(f"Updated {fname} with {len(s1_flags)} discrete flags")


if __name__ == "__main__":
    main()
