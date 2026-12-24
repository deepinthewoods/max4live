"""Build a copy of MOLECULAR 1.1.amxd that replaces jit.pwindow with a normal
Max 2D lcd + tiny JS renderer (lcd-viz.js), eliminating Windows OpenGL/Jitter
context initialization lag on first track click.

Never modifies the original MOLECULAR 1.1.amxd.
"""
import json
import os
import struct

SRC = r"C:\Users\gubernetic\Documents\Ableton\User Library\MOLECULAR 1.1.amxd"
DST = r"C:\Users\gubernetic\Documents\Ableton\User Library\MOLECULAR 1.1 (LCD).amxd"

LCD_VIZ_JS = """\
// Render MOLECULAR's ---visualize 4-plane char Jitter matrix onto a 132x132 lcd
// without any OpenGL context.
autowatch = 0;
inlets = 1;
outlets = 1;

var W = 132, H = 132;
var mat = null;
var lastName = "";

function jit_matrix(name) {
    if (!name) return;
    if (name !== lastName || !mat) {
        mat = new JitterMatrix(name);
        lastName = name;
    }
    var dim = mat.dim;
    if (!dim || dim.length < 2) return;
    var cols = dim[0] | 0;
    var rows = dim[1] | 0;
    if (cols <= 0 || rows <= 0) return;

    var x, y, y0, y1, runStart, r, g, b, nr, ng, nb, c;
    for (y = 0; y < rows; y++) {
        y0 = Math.round(y * H / rows);
        y1 = Math.round((y + 1) * H / rows);
        if (y1 <= y0) continue;

        runStart = 0;
        c = mat.getcell(0, y);
        if (!c || c.length < 1) continue;
        if (c.length >= 4) { r = c[1] | 0; g = c[2] | 0; b = c[3] | 0; }
        else { r = g = b = c[0] | 0; }

        for (x = 1; x <= cols; x++) {
            var flush = (x === cols);
            if (!flush) {
                c = mat.getcell(x, y);
                if (c && c.length >= 4) { nr = c[1] | 0; ng = c[2] | 0; nb = c[3] | 0; }
                else if (c && c.length >= 1) { nr = ng = nb = c[0] | 0; }
                else { nr = r; ng = g; nb = b; }
                if (nr !== r || ng !== g || nb !== b) flush = true;
            }
            if (flush) {
                var x0 = Math.round(runStart * W / cols);
                var x1 = Math.round(x * W / cols);
                if (x1 > x0) {
                    outlet(0, "paintrect", x0, y0, x1, y1, r, g, b);
                }
                if (x < cols) {
                    runStart = x;
                    r = nr; g = ng; b = nb;
                }
            }
        }
    }
}

function notifydeleted() {
    mat = null;
    lastName = "";
}
"""


def parse_mxf(mxf: bytes):
    magic, hdr_len, unk, dlst_off = struct.unpack(">4sIII", mxf[:16])
    assert magic == b"mx@c" and hdr_len == 16
    dlst_tag, dlst_len = struct.unpack(">4sI", mxf[dlst_off:dlst_off + 8])
    assert dlst_tag == b"dlst"
    assert dlst_off + dlst_len == len(mxf)

    entries = []
    pos = dlst_off + 8
    while pos < len(mxf):
        tag, elen = struct.unpack(">4sI", mxf[pos:pos + 8])
        assert tag == b"dire", f"Unexpected tag {tag!r} at {pos}"
        body = mxf[pos + 8:pos + elen]
        sub = []
        p = 0
        while p < len(body):
            st, sl = struct.unpack(">4sI", body[p:p + 8])
            sub.append((st, body[p + 8:p + sl]))
            p += sl
        info = dict(sub)
        of = struct.unpack(">I", info[b"of32"])[0]
        sz = struct.unpack(">I", info[b"sz32"])[0]
        name = info[b"fnam"].rstrip(b"\x00").decode("utf-8")
        entries.append({
            "name": name,
            "sub": sub,
            "blob": mxf[of:of + sz],
        })
        pos += elen
    return unk, entries


def pad_fnam(name: str) -> bytes:
    raw = name.encode("utf-8") + b"\x00"
    rem = len(raw) % 4
    if rem:
        raw += b"\x00" * (4 - rem)
    return raw


def build_dire(sub_list) -> bytes:
    body = bytearray()
    for st, val in sub_list:
        body += struct.pack(">4sI", st, 8 + len(val)) + val
    return struct.pack(">4sI", b"dire", 8 + len(body)) + bytes(body)


def pack_mxf(unk: int, entries) -> bytes:
    blobs = bytearray()
    dires = bytearray()
    cur_off = 16
    for e in entries:
        blob = e["blob"]
        new_sub = []
        for st, val in e["sub"]:
            if st == b"sz32":
                val = struct.pack(">I", len(blob))
            elif st == b"of32":
                val = struct.pack(">I", cur_off)
            new_sub.append((st, val))
        blobs += blob
        dires += build_dire(new_sub)
        cur_off += len(blob)

    dlst_off = 16 + len(blobs)
    dlst = struct.pack(">4sI", b"dlst", 8 + len(dires)) + bytes(dires)
    hdr = struct.pack(">4sIII", b"mx@c", 16, unk, dlst_off)
    return hdr + bytes(blobs) + dlst


def main():
    raw = open(SRC, "rb").read()
    amxd_prefix = raw[:28]
    mxf = raw[32:]
    assert struct.unpack("<I", raw[28:32])[0] == len(mxf)

    unk, entries = parse_mxf(mxf)
    # Sanity check exact round-trip before modifying
    assert pack_mxf(unk, entries) == mxf, "Round-trip pack_mxf mismatch!"

    # Locate main patcher (MOLECULAR.amxd)
    main_entry = entries[0]
    assert main_entry["name"] == "MOLECULAR.amxd"
    has_nul = main_entry["blob"].endswith(b"\x00")
    doc = json.loads(main_entry["blob"].rstrip(b"\x00").decode("utf-8"))

    # Modify obj-203: replace obj-187 (jit.pwindow) with lcd + js lcd-viz.js
    found_203 = False
    for b in doc["patcher"]["boxes"]:
        box = b.get("box", {})
        if box.get("id") == "obj-203":
            found_203 = True
            subp = box["patcher"]
            existing_ids = {sb["box"]["id"] for sb in subp["boxes"] if "box" in sb}
            js_id = "obj-900"
            assert js_id not in existing_ids

            replaced = False
            for sb in subp["boxes"]:
                sbox = sb.get("box", {})
                if sbox.get("id") == "obj-187":
                    assert sbox.get("maxclass") == "jit.pwindow"
                    sb["box"] = {
                        "bgtransparent": 0,
                        "border": 0,
                        "id": "obj-187",
                        "ignoreclick": 1,
                        "local": 0,
                        "maxclass": "lcd",
                        "numinlets": 1,
                        "numoutlets": 4,
                        "outlettype": ["list", "list", "int", ""],
                        "patching_rect": [89.5, 444.0, 132.0, 132.0],
                        "presentation": 1,
                        "presentation_rect": [16.0, 7.5, 132.0, 132.0],
                    }
                    replaced = True
                    break
            assert replaced, "obj-187 not found in obj-203"

            # Add js lcd-viz.js box
            subp["boxes"].append({
                "box": {
                    "id": js_id,
                    "maxclass": "newobj",
                    "numinlets": 1,
                    "numoutlets": 1,
                    "outlettype": [""],
                    "patching_rect": [89.5, 380.0, 72.0, 20.0],
                    "saved_object_attributes": {
                        "filename": "lcd-viz.js",
                        "parameter_enable": 0,
                    },
                    "text": "js lcd-viz.js",
                }
            })

            # Rewire obj-3 -> obj-900 -> obj-187
            rewired = False
            for ln in subp["lines"]:
                pl = ln["patchline"]
                if pl["source"] == ["obj-3", 0] and pl["destination"] == ["obj-187", 0]:
                    pl["destination"] = [js_id, 0]
                    rewired = True
                    break
            assert rewired, "Patchline obj-3 -> obj-187 not found"

            subp["lines"].append({
                "patchline": {
                    "destination": ["obj-187", 0],
                    "source": [js_id, 0],
                }
            })
            break
    assert found_203, "obj-203 not found"

    # Add lcd-viz.js to dependency_cache
    doc["patcher"].setdefault("dependency_cache", []).append({
        "name": "lcd-viz.js",
        "bootpath": ".",
        "type": "TEXT",
        "implicit": 1,
    })

    # Re-serialize main patcher JSON (preserve trailing NUL byte)
    new_json = json.dumps(doc, indent="\t").encode("utf-8")
    main_entry["blob"] = new_json + (b"\x00" if has_nul else b"")

    # Add lcd-viz.js entry to collective (mirroring in.js metadata)
    in_js_entry = next(e for e in entries if e["name"] == "in.js")
    lcd_sub = []
    for st, val in in_js_entry["sub"]:
        if st == b"fnam":
            val = pad_fnam("lcd-viz.js")
        lcd_sub.append((st, val))
    entries.append({
        "name": "lcd-viz.js",
        "sub": lcd_sub,
        "blob": LCD_VIZ_JS.encode("utf-8"),
    })

    new_mxf = pack_mxf(unk, entries)
    new_amxd = amxd_prefix + struct.pack("<I", len(new_mxf)) + new_mxf

    with open(DST, "wb") as f:
        f.write(new_amxd)

    # Verify the written file parses cleanly and has zero jit.pwindow
    verify = open(DST, "rb").read()
    assert b"jit.pwindow" not in verify, "jit.pwindow still present!"
    v_unk, v_entries = parse_mxf(verify[32:])
    assert len(v_entries) == len(entries)
    print(f"Wrote {DST} ({len(verify)} bytes, {len(v_entries)} collective files, 0 jit.pwindow)")


if __name__ == "__main__":
    main()
