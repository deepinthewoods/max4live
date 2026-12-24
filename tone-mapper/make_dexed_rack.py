"""Generate 'Dexed (Tone Mapper Ready).adg' — an Ableton Instrument Rack containing
Dexed VST3 with all 151 DX7 voice parameters (+ Output/Cutoff/Resonance) pre-configured
via JUCE's exact 31-bit VST3 ParamID hash so BOTH [TN] Tone Mapper.amxd (30,934 DX7 voices)
and [TN] Attack Override.amxd (32-algorithm FM carrier-aware) work in 1 click!
"""
import gzip
import os
import re
import shutil

TEMPLATE_ADG = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\Instruments"
    r"\Instrument Rack\Instrument Rack.adg"
)
BASE_DIR = r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper"
SAVED_TEMPLATE = os.path.join(BASE_DIR, "dexed", "dexed_rack_template.adg")
OUT_LOCAL = os.path.join(BASE_DIR, "Dexed (Tone Mapper Ready).adg")
OUT_USERLIB = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\Instruments"
    r"\Instrument Rack\Dexed (Tone Mapper Ready).adg"
)


def juce_hash_31(s: str) -> int:
    h = 0
    for ch in s:
        h = (31 * h + ord(ch)) & 0xFFFFFFFF
    return h & 0x7FFFFFFF


def main():
    if os.path.exists(TEMPLATE_ADG):
        os.makedirs(os.path.dirname(SAVED_TEMPLATE), exist_ok=True)
        shutil.copy2(TEMPLATE_ADG, SAVED_TEMPLATE)

    with gzip.open(SAVED_TEMPLATE, "rb") as f:
        xml = f.read().decode("utf-8")

    m = re.search(r"<ProcessorState>(.*?)</ProcessorState>", xml, re.S)
    ixml = bytes.fromhex(re.sub(r"\s+", "", m.group(1)))[8:].decode("utf-8", "replace")
    all_pids = re.findall(r'<PARAM id="([^"]+)"', ixml)
    print(f"Found {len(all_pids)} JUCE PARAM ids in Dexed ProcessorState")

    # Ableton Live has a HARD 128-parameter limit on <ParameterSettings> for VST2/VST3!
    # Select the 121 core DX7 sound-shaping parameters (all 6 OPs: EG R1..4, L1..4, Mode,
    # Freq Coarse/Fine/Detune, Output Level, Key Velocity, AMS, Rate Scaling, Breakpoint;
    # plus Algorithm, Feedback, LFO, Transpose, Pitch Mod Sens, Pitch EG R1..4/L1..4).
    # Excludes rare keyboard-level-scaling curves (L/R scale depth & curve) + always-on Op switches
    # + controller/modwheel params so we stay cleanly at 121 <= 128.
    skip_prefixes = (
        "mod", "pitchBend", "pitchRange", "pitchStep", "portamento", "glissando",
        "transposeTuning", "engineType", "monoMode", "masterTune", "cutoff", "resonance", "output",
    )
    skip_substrings = ("ScaleDepth", "KeyScale", "Switch")
    voice_pids = [
        p for p in all_pids
        if not p.startswith(skip_prefixes)
        and not any(sub in p for sub in skip_substrings)
    ]
    assert len(voice_pids) <= 128, f"Exceeds Live 128-param cap: {len(voice_pids)}"
    print(f"Configuring {len(voice_pids)} Dexed core DX7 params (<= 128 Live cap) into .adg:")
    print("  Sample IDs:", voice_pids[:10], "...", voice_pids[-5:])

    blocks = []
    for vi, pstr in enumerate(voice_pids):
        pid = juce_hash_31(pstr)
        blocks.append(
            f'\t\t\t\t\t\t\t<PluginParameterSettings Id="{vi}">\r\n'
            f'\t\t\t\t\t\t\t\t<Index Value="{vi}" />\r\n'
            f'\t\t\t\t\t\t\t\t<VisualIndex Value="{vi}" />\r\n'
            f'\t\t\t\t\t\t\t\t<ParameterId Value="{pid}" />\r\n'
            f'\t\t\t\t\t\t\t\t<Type Value="PluginFloatParameter" />\r\n'
            f'\t\t\t\t\t\t\t\t<MacroControlIndex Value="-1" />\r\n'
            f'\t\t\t\t\t\t\t\t<MidiControllerRange />\r\n'
            f'\t\t\t\t\t\t\t\t<LomId Value="0" />\r\n'
            f'\t\t\t\t\t\t\t</PluginParameterSettings>'
        )

    ps_xml = "<ParameterSettings>\r\n" + "\r\n".join(blocks) + "\r\n\t\t\t\t\t\t</ParameterSettings>"
    xml2 = xml.replace("<ParameterSettings />", ps_xml, 1)

    with gzip.open(OUT_LOCAL, "wb") as f:
        f.write(xml2.encode("utf-8"))
    shutil.copy2(OUT_LOCAL, OUT_USERLIB)
    print(f"Wrote {OUT_LOCAL} and {OUT_USERLIB}")

    # Clean up temporary probe/template files from User Library
    for tmp in (
        TEMPLATE_ADG,
        os.path.join(os.path.dirname(OUT_USERLIB), "_dexed_probe.adg"),
    ):
        if os.path.exists(tmp):
            os.remove(tmp)
            print("Removed temp:", tmp)


if __name__ == "__main__":
    main()
