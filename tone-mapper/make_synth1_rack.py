"""Generate 'Synth1 (Tone Mapper Ready).adg' — an Ableton Instrument Rack containing
Synth1 VST64 with all 98 named parameters pre-configured so [TN] Tone Mapper.amxd
can write all 16,359 Synth1 presets in-place (<5 ms) without manual Configure clicking.
"""
import ctypes
import gzip
import os
import re
import shutil

TEMPLATE_ADG = r"C:\Users\gubernetic\Documents\Ableton\User Library\brass rack.adg"
DLL_PATH = r"C:\Vst\Synth1\Synth1 VST64.dll"
BASE_DIR = r"c:\Users\gubernetic\Documents\Ableton\desktop composing\tone-mapper"
OUT_LOCAL = os.path.join(BASE_DIR, "Synth1 (Tone Mapper Ready).adg")
OUT_USERLIB = (
    r"C:\Users\gubernetic\Documents\Ableton\User Library\Presets\Instruments"
    r"\Instrument Rack\Synth1 (Tone Mapper Ready).adg"
)


class AEffect(ctypes.Structure):
    pass

HOST_CB = ctypes.CFUNCTYPE(ctypes.c_int64, ctypes.POINTER(AEffect), ctypes.c_int32, ctypes.c_int32, ctypes.c_int64, ctypes.c_void_p, ctypes.c_float)
DISPATCH_FN = ctypes.CFUNCTYPE(ctypes.c_int64, ctypes.POINTER(AEffect), ctypes.c_int32, ctypes.c_int32, ctypes.c_int64, ctypes.c_void_p, ctypes.c_float)
SET_PARAM_FN = ctypes.CFUNCTYPE(None, ctypes.POINTER(AEffect), ctypes.c_int32, ctypes.c_float)
GET_PARAM_FN = ctypes.CFUNCTYPE(ctypes.c_float, ctypes.POINTER(AEffect), ctypes.c_int32)
PROCESS_FN = ctypes.CFUNCTYPE(None, ctypes.POINTER(AEffect), ctypes.POINTER(ctypes.POINTER(ctypes.c_float)), ctypes.POINTER(ctypes.POINTER(ctypes.c_float)), ctypes.c_int32)

AEffect._fields_ = [
    ("magic", ctypes.c_int32), ("dispatcher", DISPATCH_FN), ("process", PROCESS_FN),
    ("setParameter", SET_PARAM_FN), ("getParameter", GET_PARAM_FN),
    ("numPrograms", ctypes.c_int32), ("numParams", ctypes.c_int32),
    ("numInputs", ctypes.c_int32), ("numOutputs", ctypes.c_int32), ("flags", ctypes.c_int32),
    ("resvd1", ctypes.c_int64), ("resvd2", ctypes.c_int64),
    ("initialDelay", ctypes.c_int32), ("realQualities", ctypes.c_int32), ("offQualities", ctypes.c_int32),
    ("ioRatio", ctypes.c_float), ("object", ctypes.c_void_p), ("user", ctypes.c_void_p),
    ("uniqueID", ctypes.c_int32), ("version", ctypes.c_int32), ("processReplacing", PROCESS_FN),
]


def probe_synth1():
    dll = ctypes.CDLL(DLL_PATH)

    @HOST_CB
    def cb(e, op, idx, val, ptr, opt):
        return 2400 if op == 1 else 0

    entry = dll.VSTPluginMain
    entry.argtypes = [HOST_CB]
    entry.restype = ctypes.POINTER(AEffect)
    ep = entry(cb)
    eff = ep.contents
    eff.dispatcher(ep, 0, 0, 0, None, 0.0)

    cp = ctypes.c_void_p()
    clen = eff.dispatcher(ep, 23, 1, 0, ctypes.byref(cp), 0.0)
    chunk = bytes(ctypes.string_at(cp.value, clen))

    named_ids = []
    for i in range(99):
        nb = ctypes.create_string_buffer(64)
        eff.dispatcher(ep, 8, i, 0, nb, 0.0)
        if nb.value.strip():
            named_ids.append(i)

    info = {
        "unique_id": int(eff.uniqueID),
        "version": int(eff.version),
        "num_params": int(eff.numParams),
        "chunk": chunk,
        "named_ids": named_ids,
    }
    eff.dispatcher(ep, 1, 0, 0, None, 0.0)
    return info


def format_hex_buffer(raw_bytes):
    hx = raw_bytes.hex().upper()
    lines = ["\t\t\t\t\t\t\t" + hx[i:i + 80] for i in range(0, len(hx), 80)]
    return "\r\n" + "\r\n".join(lines) + "\r\n\t\t\t\t\t\t"


def main():
    info = probe_synth1()
    print(f"Synth1 VST2: uniqueID={info['unique_id']}, version={info['version']}, numParams={info['num_params']}, named={len(info['named_ids'])}, chunk={len(info['chunk'])}B")

    with gzip.open(TEMPLATE_ADG, "rb") as f:
        xml = f.read().decode("utf-8")

    # Build 98 <PluginParameterSettings> blocks
    p_blocks = []
    for visual_i, param_id in enumerate(info["named_ids"]):
        p_blocks.append(
            f'\t\t\t\t\t\t\t<PluginParameterSettings Id="{visual_i}">\r\n'
            f'\t\t\t\t\t\t\t\t<Index Value="{param_id}" />\r\n'
            f'\t\t\t\t\t\t\t\t<VisualIndex Value="{visual_i}" />\r\n'
            f'\t\t\t\t\t\t\t\t<ParameterId Value="{param_id}" />\r\n'
            f'\t\t\t\t\t\t\t\t<Type Value="PluginFloatParameter" />\r\n'
            f'\t\t\t\t\t\t\t\t<MacroControlIndex Value="-1" />\r\n'
            f'\t\t\t\t\t\t\t\t<MidiControllerRange />\r\n'
            f'\t\t\t\t\t\t\t\t<LomId Value="0" />\r\n'
            f'\t\t\t\t\t\t\t</PluginParameterSettings>'
        )
    param_settings_xml = "<ParameterSettings>\r\n" + "\r\n".join(p_blocks) + "\r\n\t\t\t\t\t\t</ParameterSettings>"

    xml = re.sub(r"<ParameterSettings>.*?</ParameterSettings>", param_settings_xml, xml, count=1, flags=re.S)
    xml = re.sub(r'<ParameterCount Value="\d+" />', f'<ParameterCount Value="{info["num_params"]}" />', xml, count=1)
    xml = re.sub(r'<PluginVersion Value="-?\d+" />', f'<PluginVersion Value="{info["version"]}" />', xml, count=1)
    xml = re.sub(r'<UniqueId Value="-?\d+" />', f'<UniqueId Value="{info["unique_id"]}" />', xml, count=1)
    xml = re.sub(r"<Buffer>.*?</Buffer>", "<Buffer>" + format_hex_buffer(info["chunk"]) + "</Buffer>", xml, count=1, flags=re.S)

    with gzip.open(OUT_LOCAL, "wb") as f:
        f.write(xml.encode("utf-8"))
    os.makedirs(os.path.dirname(OUT_USERLIB), exist_ok=True)
    shutil.copy2(OUT_LOCAL, OUT_USERLIB)
    print(f"Wrote {OUT_LOCAL} and {OUT_USERLIB}")


if __name__ == "__main__":
    main()
