// ujam-macro-morpher.js — 2-, 3-, and 5-Knob Multi-Parameter Macro Morpher for UJAM Plugins
// Auto-detects any UJAM Host ([TN] UJAM SE-BRAAASS / SE-STRIIIINGS / VB-DANDY / VB-MELLOW /
// VG-AMBER2 / VG-SPARKLE2) OR direct UJAM VST2/VST3 plugin (including USYNTH, Virtual Pianist,
// FIN-NEO, FIN-RETRO, FIN-MICRO) on the same track.
//
// Each knob smoothly morphs multiple verified VST parameters with staged zones & auto-enables
// FX switches (Stomp Box / Finisher / Delay / Ambience) above 5%. Only the parameters mapped
// to the knob you turn are written, preserving the loaded preset's remaining settings.

autowatch = 1;
inlets = 1;
outlets = 7;
// outlet 0: status ("set ...")
// outlet 1..5: dynamic labels for K1..K5 ("set ...")
// outlet 6: UJAM Host param message "<INST_ID> <1-based_idx> <norm>" -> send tn_ujam_param

var modeIdx = 2; // 0 = 2-Knob, 1 = 3-Knob, 2 = 5-Knob (default: 5-Knob!)
var detectedId = "";     // "SE-BRAAASS" | "SE-STRIIIINGS" | "VB-DANDY" | "VB-MELLOW" | "VG-AMBER2" | "VG-SPARKLE2" | "USYNTH" | "VP" | "FIN-NEO" | "FIN-RETRO" | "FIN-MICRO"
var isHostMode = false;  // true -> send via tn_ujam_param; false -> write LiveAPI PluginDevice params directly
var devName = "";
var liveParams = {};     // lowercase param name -> { api, min, max, enabled, quant, lastVal }
var retryTask = null;
var retryCount = 0;

// Exact 1-based [vst~] parameter indices for the 6 UJAM VST2 Hosts (verified from DLL parameter dumps)
var HOST_IDX = {
    "SE-BRAAASS": {
        "low shape": 6, "high shape": 7, "low character fx": 9, "low motion fx": 10, "low focus eq": 11,
        "high character fx": 13, "high motion fx": 14, "high focus eq": 15,
        "highlighter": 16, "crossfade": 17, "finisher": 20, "ambience": 21,
    },
    "SE-STRIIIINGS": {
        "low decay": 6, "high decay": 7, "low character fx": 9, "low motion fx": 10, "low focus eq": 11,
        "high character fx": 13, "high motion fx": 14, "high focus eq": 15,
        "highlighter": 16, "crossfade": 17, "finisher": 19, "ambience": 20,
    },
    "VB-DANDY": {
        "character": 12, "amp": 13, "drive": 14, "damping": 15, "force": 16, "pickup": 17,
        "eq": 18, "compressor": 19, "octaver": 20, "finisher": 23,
    },
    "VB-MELLOW": {
        "position": 12, "character": 13, "vibrato": 14, "force": 15, "mic": 16, "room": 17,
        "eq": 18, "compressor": 19, "octaver": 20, "finisher": 23,
    },
    "VG-AMBER2": {
        "focus": 5, "feel": 7, "humanize": 8, "variance": 9, "width": 10, "character": 15,
        "mix": 16, "air": 17, "blend": 18, "stomp box on/off": 19, "stomp box": 21,
        "finisher on/off": 22, "finisher": 24,
    },
    "VG-SPARKLE2": {
        "focus": 5, "feel": 7, "humanize": 8, "variance": 9, "width": 10, "character": 15,
        "amp": 16, "drive": 17, "pickup": 18, "stomp box on/off": 19, "stomp box": 21,
        "finisher on/off": 22, "finisher": 24,
    },
};

var DETECT_LIST = [
    { sub: "se-braaass",      id: "SE-BRAAASS" },
    { sub: "braaass",         id: "SE-BRAAASS" },
    { sub: "se-striiiings",   id: "SE-STRIIIINGS" },
    { sub: "striiiings",      id: "SE-STRIIIINGS" },
    { sub: "vb-dandy",        id: "VB-DANDY" },
    { sub: "dandy",           id: "VB-DANDY" },
    { sub: "vb-mellow",       id: "VB-MELLOW" },
    { sub: "mellow",          id: "VB-MELLOW" },
    { sub: "vg-amber2",       id: "VG-AMBER2" },
    { sub: "amber",           id: "VG-AMBER2" },
    { sub: "vg-sparkle2",     id: "VG-SPARKLE2" },
    { sub: "sparkle",         id: "VG-SPARKLE2" },
    { sub: "usynth",          id: "USYNTH" },
    { sub: "virtual pianist", id: "VP" },
    { sub: "vp-vibe",         id: "VP" },
    { sub: "vp-vogue",        id: "VP" },
    { sub: "fin-neo",         id: "FIN-NEO" },
    { sub: "fin-retro",       id: "FIN-RETRO" },
    { sub: "fin-micro",       id: "FIN-MICRO" },
];

// --- Curve helpers ---
function clamp(v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); }
function lerp(a, b, t) { return a + (b - a) * clamp(t, 0.0, 1.0); }
function zone(t, a, b) {
    if (b <= a) return t >= a ? 1.0 : 0.0;
    return clamp((t - a) / (b - a), 0.0, 1.0);
}
function tri(t, peak) {
    if (t <= peak) return peak > 0 ? clamp(t / peak, 0.0, 1.0) : 1.0;
    return peak < 1.0 ? clamp((1.0 - t) / (1.0 - peak), 0.0, 1.0) : 1.0;
}

function setStatus(txt) { outlet(0, "set", String(txt)); }

function writeUjam(paramName, norm) {
    var key = String(paramName).toLowerCase();
    var v = clamp(Number(norm), 0.0, 1.0);
    if (isHostMode) {
        var map = HOST_IDX[detectedId];
        if (map && map[key]) {
            outlet(6, detectedId, map[key], v);
        }
        return;
    }
    var lp = liveParams[key];
    if (!lp || !lp.enabled) return;
    var scaled = lp.min + v * (lp.max - lp.min);
    if (lp.quant) scaled = Math.round(scaled);
    if (lp.lastVal !== null && Math.abs(lp.lastVal - scaled) < 1e-4) return;
    try {
        lp.api.set("value", scaled);
        lp.lastVal = scaled;
    } catch (e) {}
}

// --- Dynamic Labels per Instrument & Mode (0=2-Knob, 1=3-Knob, 2=5-Knob) ---
var LABELS = {
    "SE-BRAAASS": [
        ["Reg/Filt", "Cine FX", "-", "-", "-"],
        ["Sec Tilt", "Tight/Ln", "Tex/Spc", "-", "-"],
        ["Low<>Hi", "Highlt", "Shape", "Chr/Mot", "FX/Hall"],
    ],
    "SE-STRIIIINGS": [
        ["Reg/Filt", "Cine FX", "-", "-", "-"],
        ["Sec Tilt", "Tight/Ln", "Tex/Spc", "-", "-"],
        ["Low<>Hi", "Highlt", "Decay", "Chr/Mot", "FX/Hall"],
    ],
    "VG-AMBER2": [
        ["Gtr Tone", "Pdl/Amb", "-", "-", "-"],
        ["Body/Air", "Mix/Stmp", "Spc/Wid", "-", "-"],
        ["Foc/Air", "Bld/Mix", "Grv/Feel", "Stomp", "FX/Wid"],
    ],
    "VG-SPARKLE2": [
        ["Gtr Tone", "Pdl/Amb", "-", "-", "-"],
        ["Pkp/Chr", "Drv/Stmp", "Spc/Wid", "-", "-"],
        ["Pkp/Foc", "Drive", "Grv/Feel", "Stomp", "FX/Wid"],
    ],
    "VB-DANDY": [
        ["Sub/Bite", "Wgt/FX", "-", "-", "-"],
        ["Pkp/EQ", "Pnch/Grt", "Sub/FX", "-", "-"],
        ["Pkp/EQ", "Dmp/Drv", "Cmp/Frc", "Octaver", "Finisher"],
    ],
    "VB-MELLOW": [
        ["Sub/Bite", "Wgt/Room", "-", "-", "-"],
        ["Pos/Mic", "Frc/Vib", "Sub/Spc", "-", "-"],
        ["Pos/EQ", "Frc/Mic", "Cmp/Vib", "Octaver", "FX/Room"],
    ],
    "VP": [
        ["Int/Cut", "FX/Room", "-", "-", "-"],
        ["Drk/Lgt", "Dyn/Hum", "Spc/FX", "-", "-"],
        ["Drk/Lgt", "Charact", "Dynamic", "Finisher", "Ambience"],
    ],
    "USYNTH": [
        ["Syn Mrph", "FX/Spc", "-", "-", "-"],
        ["Drk/Brt", "Syn Twst", "FX/Dly", "-", "-"],
        ["Drk/Brt", "Fst/Slw", "SynVars", "Finisher", "Dly/Rev"],
    ],
    "FIN-NEO": [
        ["Effect", "VarMrph", "-", "-", "-"],
        ["Effect", "Var 1-2", "Var 3-4", "-", "-"],
        ["Effect", "Var 1", "Var 2", "Var 3", "Var 4"],
    ],
    "FIN-RETRO": [
        ["Finisher", "VarMrph", "-", "-", "-"],
        ["Finisher", "Var 1-2", "Var 3-4", "-", "-"],
        ["Finisher", "Var 1", "Var 2", "Var 3", "Var 4"],
    ],
    "FIN-MICRO": [
        ["Amount", "Mode", "-", "-", "-"],
        ["Amount", "Mode", "-", "-", "-"],
        ["Amount", "Mode", "-", "-", "-"],
    ],
};

function updateLabels() {
    var set = (LABELS[detectedId] && LABELS[detectedId][modeIdx]) || ["K1", "K2", "K3", "K4", "K5"];
    for (var i = 0; i < 5; i++) {
        outlet(i + 1, "set", String(set[i]));
    }
}

// --- Multi-Parameter Morphing Engine ---
function applyKnob(kIdx, t) {
    if (!detectedId) {
        scanTrack();
        if (!detectedId) return;
    }
    var activeMax = (modeIdx === 0) ? 2 : ((modeIdx === 1) ? 3 : 5);
    if (kIdx >= activeMax) return;

    // 1. Symphonic Elements (SE-BRAAASS / SE-STRIIIINGS)
    if (detectedId === "SE-BRAAASS" || detectedId === "SE-STRIIIINGS") {
        var lenP_lo = (detectedId === "SE-BRAAASS") ? "low shape" : "low decay";
        var lenP_hi = (detectedId === "SE-BRAAASS") ? "high shape" : "high decay";
        if (modeIdx === 0) { // 2-Knob
            if (kIdx === 0) {
                writeUjam("crossfade", t);
                writeUjam("highlighter", lerp(0.42, 0.65, t));
                writeUjam("low focus eq", lerp(0.35, 0.72, t));
                writeUjam("high focus eq", lerp(0.35, 0.78, t));
            } else if (kIdx === 1) {
                writeUjam("ambience", lerp(0.05, 0.78, zone(t, 0.0, 0.55)));
                writeUjam("finisher", lerp(0.0, 0.88, zone(t, 0.35, 1.0)));
                writeUjam("low motion fx", lerp(0.0, 0.55, zone(t, 0.45, 1.0)));
                writeUjam("high motion fx", lerp(0.0, 0.55, zone(t, 0.45, 1.0)));
            }
        } else if (modeIdx === 1) { // 3-Knob
            if (kIdx === 0) {
                writeUjam("crossfade", t);
                writeUjam("low focus eq", lerp(0.75, 0.30, t));
                writeUjam("high focus eq", lerp(0.30, 0.80, t));
            } else if (kIdx === 1) {
                writeUjam(lenP_lo, lerp(0.10, 0.95, t));
                writeUjam(lenP_hi, lerp(0.10, 0.95, t));
                writeUjam("highlighter", lerp(0.34, 0.62, t));
            } else if (kIdx === 2) {
                writeUjam("low character fx", lerp(0.0, 0.62, zone(t, 0.0, 0.6)));
                writeUjam("high character fx", lerp(0.0, 0.62, zone(t, 0.0, 0.6)));
                writeUjam("low motion fx", lerp(0.0, 0.65, zone(t, 0.3, 1.0)));
                writeUjam("high motion fx", lerp(0.0, 0.65, zone(t, 0.3, 1.0)));
                writeUjam("finisher", lerp(0.0, 0.85, zone(t, 0.25, 1.0)));
                writeUjam("ambience", lerp(0.12, 0.85, t));
            }
        } else { // 5-Knob
            if (kIdx === 0) {
                writeUjam("crossfade", t);
            } else if (kIdx === 1) {
                writeUjam("highlighter", lerp(0.15, 0.85, t));
            } else if (kIdx === 2) {
                writeUjam(lenP_lo, t);
                writeUjam(lenP_hi, t);
            } else if (kIdx === 3) {
                var ch = lerp(0.0, 0.85, zone(t, 0.0, 0.65));
                var mo = lerp(0.0, 0.85, zone(t, 0.35, 1.0));
                writeUjam("low character fx", ch);
                writeUjam("high character fx", ch);
                writeUjam("low motion fx", mo);
                writeUjam("high motion fx", mo);
                writeUjam("low focus eq", lerp(0.35, 0.78, t));
                writeUjam("high focus eq", lerp(0.35, 0.78, t));
            } else if (kIdx === 4) {
                writeUjam("finisher", lerp(0.0, 0.92, t));
                writeUjam("ambience", lerp(0.08, 0.88, zone(t, 0.15, 1.0)));
            }
        }
        return;
    }

    // 2. Virtual Guitarist AMBER 2 (Acoustic)
    if (detectedId === "VG-AMBER2") {
        if (modeIdx === 0) { // 2-Knob
            if (kIdx === 0) {
                writeUjam("focus", lerp(0.20, 0.85, t));
                writeUjam("air", lerp(0.08, 0.90, t));
                writeUjam("mix", lerp(0.20, 0.82, t));
                writeUjam("width", lerp(0.30, 1.0, t));
            } else if (kIdx === 1) {
                writeUjam("stomp box on/off", t > 0.05 ? 1.0 : 0.0);
                writeUjam("stomp box", lerp(0.0, 0.78, zone(t, 0.05, 0.60)));
                writeUjam("finisher on/off", t > 0.30 ? 1.0 : 0.0);
                writeUjam("finisher", lerp(0.0, 0.90, zone(t, 0.30, 1.0)));
                writeUjam("width", lerp(0.45, 1.0, zone(t, 0.35, 1.0)));
            }
        } else if (modeIdx === 1) { // 3-Knob
            if (kIdx === 0) {
                writeUjam("focus", lerp(0.15, 0.90, t));
                writeUjam("air", lerp(0.05, 0.92, t));
                writeUjam("blend", lerp(0.20, 0.85, t));
            } else if (kIdx === 1) {
                writeUjam("mix", lerp(0.15, 0.90, t));
                writeUjam("stomp box on/off", t > 0.05 ? 1.0 : 0.0);
                writeUjam("stomp box", lerp(0.0, 0.85, zone(t, 0.05, 1.0)));
            } else if (kIdx === 2) {
                writeUjam("finisher on/off", t > 0.05 ? 1.0 : 0.0);
                writeUjam("finisher", lerp(0.0, 0.92, zone(t, 0.05, 1.0)));
                writeUjam("width", lerp(0.20, 1.0, t));
            }
        } else { // 5-Knob
            if (kIdx === 0) {
                writeUjam("focus", lerp(0.15, 0.92, t));
                writeUjam("air", lerp(0.05, 0.95, t));
            } else if (kIdx === 1) {
                writeUjam("blend", t);
                writeUjam("mix", lerp(0.15, 0.92, t));
            } else if (kIdx === 2) {
                writeUjam("humanize", lerp(0.08, 0.78, t));
                writeUjam("variance", lerp(0.08, 0.82, t));
                writeUjam("feel", lerp(0.32, 0.68, t));
            } else if (kIdx === 3) {
                writeUjam("stomp box on/off", t > 0.04 ? 1.0 : 0.0);
                writeUjam("stomp box", t);
            } else if (kIdx === 4) {
                writeUjam("finisher on/off", t > 0.04 ? 1.0 : 0.0);
                writeUjam("finisher", t);
                writeUjam("width", lerp(0.30, 1.0, t));
            }
        }
        return;
    }

    // 3. Virtual Guitarist SPARKLE 2 (Electric)
    if (detectedId === "VG-SPARKLE2") {
        if (modeIdx === 0) { // 2-Knob
            if (kIdx === 0) {
                writeUjam("pickup", t);
                writeUjam("drive", lerp(0.05, 0.85, t));
                writeUjam("focus", lerp(0.28, 0.82, t));
            } else if (kIdx === 1) {
                writeUjam("stomp box on/off", t > 0.05 ? 1.0 : 0.0);
                writeUjam("stomp box", lerp(0.0, 0.78, zone(t, 0.05, 0.60)));
                writeUjam("finisher on/off", t > 0.30 ? 1.0 : 0.0);
                writeUjam("finisher", lerp(0.0, 0.90, zone(t, 0.30, 1.0)));
                writeUjam("width", lerp(0.40, 1.0, zone(t, 0.35, 1.0)));
            }
        } else if (modeIdx === 1) { // 3-Knob
            if (kIdx === 0) {
                writeUjam("pickup", t);
                writeUjam("focus", lerp(0.20, 0.88, t));
                writeUjam("character", t);
            } else if (kIdx === 1) {
                writeUjam("drive", lerp(0.0, 0.92, t));
                writeUjam("stomp box on/off", t > 0.15 ? 1.0 : 0.0);
                writeUjam("stomp box", lerp(0.0, 0.80, zone(t, 0.15, 1.0)));
            } else if (kIdx === 2) {
                writeUjam("finisher on/off", t > 0.05 ? 1.0 : 0.0);
                writeUjam("finisher", lerp(0.0, 0.92, zone(t, 0.05, 1.0)));
                writeUjam("width", lerp(0.20, 1.0, t));
            }
        } else { // 5-Knob
            if (kIdx === 0) {
                writeUjam("pickup", t);
                writeUjam("focus", lerp(0.20, 0.88, t));
            } else if (kIdx === 1) {
                writeUjam("drive", t);
            } else if (kIdx === 2) {
                writeUjam("humanize", lerp(0.08, 0.78, t));
                writeUjam("variance", lerp(0.08, 0.82, t));
                writeUjam("feel", lerp(0.32, 0.68, t));
            } else if (kIdx === 3) {
                writeUjam("stomp box on/off", t > 0.04 ? 1.0 : 0.0);
                writeUjam("stomp box", t);
            } else if (kIdx === 4) {
                writeUjam("finisher on/off", t > 0.04 ? 1.0 : 0.0);
                writeUjam("finisher", t);
                writeUjam("width", lerp(0.30, 1.0, t));
            }
        }
        return;
    }

    // 4. Virtual Bassist DANDY (Electric)
    if (detectedId === "VB-DANDY") {
        if (modeIdx === 0) { // 2-Knob
            if (kIdx === 0) {
                writeUjam("damping", lerp(0.82, 0.05, zone(t, 0.0, 0.55)));
                writeUjam("pickup", lerp(0.15, 0.85, t));
                writeUjam("drive", lerp(0.05, 0.88, zone(t, 0.40, 1.0)));
                writeUjam("eq", lerp(0.35, 0.85, t));
                writeUjam("force", lerp(0.35, 0.92, t));
            } else if (kIdx === 1) {
                writeUjam("compressor", lerp(0.18, 0.82, zone(t, 0.0, 0.50)));
                writeUjam("octaver", lerp(0.0, 0.60, zone(t, 0.05, 0.55)));
                writeUjam("finisher", lerp(0.0, 0.88, zone(t, 0.42, 1.0)));
            }
        } else if (modeIdx === 1) { // 3-Knob
            if (kIdx === 0) {
                writeUjam("pickup", t);
                writeUjam("eq", lerp(0.25, 0.88, t));
            } else if (kIdx === 1) {
                writeUjam("damping", lerp(0.85, 0.0, zone(t, 0.0, 0.55)));
                writeUjam("drive", lerp(0.0, 0.92, zone(t, 0.35, 1.0)));
                writeUjam("force", lerp(0.30, 0.95, t));
            } else if (kIdx === 2) {
                writeUjam("octaver", lerp(0.0, 0.72, zone(t, 0.0, 0.55)));
                writeUjam("finisher", lerp(0.0, 0.88, zone(t, 0.42, 1.0)));
            }
        } else { // 5-Knob
            if (kIdx === 0) {
                writeUjam("pickup", t);
                writeUjam("eq", lerp(0.25, 0.88, t));
            } else if (kIdx === 1) {
                writeUjam("damping", lerp(0.88, 0.0, zone(t, 0.0, 0.55)));
                writeUjam("drive", lerp(0.0, 0.95, zone(t, 0.35, 1.0)));
            } else if (kIdx === 2) {
                writeUjam("compressor", lerp(0.10, 0.92, t));
                writeUjam("force", lerp(0.25, 0.95, t));
            } else if (kIdx === 3) {
                writeUjam("octaver", t);
            } else if (kIdx === 4) {
                writeUjam("finisher", t);
            }
        }
        return;
    }

    // 5. Virtual Bassist MELLOW (Upright)
    if (detectedId === "VB-MELLOW") {
        if (modeIdx === 0) { // 2-Knob
            if (kIdx === 0) {
                writeUjam("position", t);
                writeUjam("mic", lerp(0.18, 0.88, t));
                writeUjam("eq", lerp(0.28, 0.82, t));
                writeUjam("force", lerp(0.30, 0.88, t));
            } else if (kIdx === 1) {
                writeUjam("compressor", lerp(0.15, 0.80, zone(t, 0.0, 0.50)));
                writeUjam("octaver", lerp(0.0, 0.55, zone(t, 0.05, 0.55)));
                writeUjam("room", lerp(0.10, 0.82, zone(t, 0.30, 1.0)));
                writeUjam("finisher", lerp(0.0, 0.85, zone(t, 0.45, 1.0)));
            }
        } else if (modeIdx === 1) { // 3-Knob
            if (kIdx === 0) {
                writeUjam("position", t);
                writeUjam("mic", lerp(0.15, 0.90, t));
                writeUjam("eq", lerp(0.25, 0.85, t));
            } else if (kIdx === 1) {
                writeUjam("force", lerp(0.20, 0.95, t));
                writeUjam("compressor", lerp(0.15, 0.85, t));
                writeUjam("vibrato", lerp(0.0, 0.68, zone(t, 0.25, 1.0)));
            } else if (kIdx === 2) {
                writeUjam("octaver", lerp(0.0, 0.70, zone(t, 0.0, 0.55)));
                writeUjam("room", lerp(0.10, 0.85, zone(t, 0.30, 1.0)));
                writeUjam("finisher", lerp(0.0, 0.85, zone(t, 0.45, 1.0)));
            }
        } else { // 5-Knob
            if (kIdx === 0) {
                writeUjam("position", t);
                writeUjam("eq", lerp(0.25, 0.85, t));
            } else if (kIdx === 1) {
                writeUjam("force", lerp(0.20, 0.95, t));
                writeUjam("mic", lerp(0.15, 0.92, t));
            } else if (kIdx === 2) {
                writeUjam("compressor", lerp(0.10, 0.90, t));
                writeUjam("vibrato", lerp(0.0, 0.85, t));
            } else if (kIdx === 3) {
                writeUjam("octaver", t);
            } else if (kIdx === 4) {
                writeUjam("finisher", t);
                writeUjam("room", lerp(0.10, 0.88, zone(t, 0.15, 1.0)));
            }
        }
        return;
    }

    // 6. Virtual Pianist (VP-VIBE / VP-VOGUE)
    if (detectedId === "VP") {
        if (modeIdx === 0) {
            if (kIdx === 0) {
                writeUjam("dark / light", lerp(0.10, 0.95, t));
                writeUjam("dynamics", lerp(0.35, 0.88, t));
            } else if (kIdx === 1) {
                writeUjam("ambience on", t > 0.05 ? 1.0 : 0.0);
                writeUjam("ambience", lerp(0.0, 0.78, zone(t, 0.05, 0.55)));
                writeUjam("finisher on", t > 0.40 ? 1.0 : 0.0);
                writeUjam("finisher", lerp(0.0, 0.88, zone(t, 0.40, 1.0)));
            }
        } else if (modeIdx === 1) {
            if (kIdx === 0) writeUjam("dark / light", t);
            else if (kIdx === 1) {
                writeUjam("dynamics", lerp(0.20, 0.95, t));
                writeUjam("humanize", lerp(0.10, 0.58, t));
            } else if (kIdx === 2) {
                writeUjam("ambience on", t > 0.05 ? 1.0 : 0.0);
                writeUjam("ambience", lerp(0.0, 0.80, zone(t, 0.05, 0.60)));
                writeUjam("finisher on", t > 0.35 ? 1.0 : 0.0);
                writeUjam("finisher", lerp(0.0, 0.88, zone(t, 0.35, 1.0)));
            }
        } else {
            if (kIdx === 0) writeUjam("dark / light", t);
            else if (kIdx === 1) writeUjam("character", t);
            else if (kIdx === 2) writeUjam("dynamics", t);
            else if (kIdx === 3) { writeUjam("finisher on", t > 0.04 ? 1.0 : 0.0); writeUjam("finisher", t); }
            else if (kIdx === 4) { writeUjam("ambience on", t > 0.04 ? 1.0 : 0.0); writeUjam("ambience", t); }
        }
        return;
    }

    // 7. USYNTH (2080 / CORE / DELUXE)
    if (detectedId === "USYNTH") {
        if (modeIdx === 0) {
            if (kIdx === 0) {
                writeUjam("dark/bright", lerp(0.10, 0.95, t));
                writeUjam("syn var 1", lerp(0.20, 0.85, t));
            } else if (kIdx === 1) {
                writeUjam("ambience on", t > 0.05 ? 1.0 : 0.0);
                writeUjam("ambience", lerp(0.0, 0.72, zone(t, 0.05, 0.50)));
                writeUjam("fx on", t > 0.35 ? 1.0 : 0.0);
                writeUjam("effect", lerp(0.0, 0.85, zone(t, 0.35, 1.0)));
                writeUjam("delay on", t > 0.50 ? 1.0 : 0.0);
                writeUjam("delay", lerp(0.0, 0.55, zone(t, 0.50, 1.0)));
            }
        } else if (modeIdx === 1) {
            if (kIdx === 0) writeUjam("dark/bright", t);
            else if (kIdx === 1) {
                writeUjam("syn var 1", tri(t, 0.35));
                writeUjam("syn var 2", zone(t, 0.25, 1.0));
                writeUjam("fast/slow", lerp(0.30, 0.72, t));
            } else if (kIdx === 2) {
                writeUjam("fx on", t > 0.05 ? 1.0 : 0.0);
                writeUjam("effect", lerp(0.0, 0.90, t));
                writeUjam("delay on", t > 0.30 ? 1.0 : 0.0);
                writeUjam("delay", lerp(0.0, 0.62, zone(t, 0.30, 1.0)));
                writeUjam("ambience on", t > 0.05 ? 1.0 : 0.0);
                writeUjam("ambience", lerp(0.10, 0.80, t));
            }
        } else {
            if (kIdx === 0) writeUjam("dark/bright", t);
            else if (kIdx === 1) writeUjam("fast/slow", t);
            else if (kIdx === 2) {
                writeUjam("syn var 1", tri(t, 0.25));
                writeUjam("syn var 2", tri(t, 0.55));
                writeUjam("syn var 3", zone(t, 0.45, 1.0));
            } else if (kIdx === 3) {
                writeUjam("fx on", t > 0.04 ? 1.0 : 0.0);
                writeUjam("effect", t);
                writeUjam("fx var 1", lerp(0.25, 0.85, t));
            } else if (kIdx === 4) {
                writeUjam("ambience on", t > 0.04 ? 1.0 : 0.0);
                writeUjam("ambience", lerp(0.0, 0.82, zone(t, 0.04, 0.60)));
                writeUjam("delay on", t > 0.40 ? 1.0 : 0.0);
                writeUjam("delay", lerp(0.0, 0.75, zone(t, 0.40, 1.0)));
                writeUjam("delay feedback", lerp(0.20, 0.65, zone(t, 0.40, 1.0)));
            }
        }
        return;
    }

    // 8. Finisher FX (FIN-NEO / FIN-RETRO / FIN-MICRO)
    if (detectedId === "FIN-NEO" || detectedId === "FIN-RETRO") {
        var mainP = (detectedId === "FIN-NEO") ? "effect" : "finisher";
        if (modeIdx === 0) {
            if (kIdx === 0) writeUjam(mainP, t);
            else if (kIdx === 1) {
                writeUjam("variation 1", tri(t, 0.20));
                writeUjam("variation 2", tri(t, 0.45));
                writeUjam("variation 3", tri(t, 0.70));
                writeUjam("variation 4", zone(t, 0.55, 1.0));
            }
        } else if (modeIdx === 1) {
            if (kIdx === 0) writeUjam(mainP, t);
            else if (kIdx === 1) { writeUjam("variation 1", t); writeUjam("variation 2", tri(t, 0.5)); }
            else if (kIdx === 2) { writeUjam("variation 3", t); writeUjam("variation 4", zone(t, 0.3, 1.0)); }
        } else {
            if (kIdx === 0) writeUjam(mainP, t);
            else if (kIdx === 1) writeUjam("variation 1", t);
            else if (kIdx === 2) writeUjam("variation 2", t);
            else if (kIdx === 3) writeUjam("variation 3", t);
            else if (kIdx === 4) writeUjam("variation 4", t);
        }
        return;
    }
    if (detectedId === "FIN-MICRO") {
        if (kIdx === 0) writeUjam("amount", t);
        else if (kIdx === 1) writeUjam("mode", t);
    }
}

// --- Track Discovery ---
function collectDevices(devIds, acc) {
    if (!devIds || devIds.length < 2) return;
    for (var i = 0; i < devIds.length; i += 2) {
        var did = devIds[i + 1];
        if (!did) continue;
        var d = new LiveAPI("id " + did);
        acc.push({ api: d, cls: String(d.get("class_name") || ""), name: String(d.get("name") || "") });
        if (Number(d.get("can_have_chains")) !== 0) {
            var cIds = d.get("chains");
            if (cIds && cIds.length >= 2) {
                for (var ci = 0; ci < cIds.length; ci += 2) {
                    var cid = cIds[ci + 1];
                    if (!cid) continue;
                    var ch = new LiveAPI("id " + cid);
                    collectDevices(ch.get("devices"), acc);
                }
            }
        }
    }
}

function scanTrack() {
    detectedId = "";
    isHostMode = false;
    devName = "";
    liveParams = {};

    try {
        var track = new LiveAPI("this_device canonical_parent");
        if (!track || track.id == 0) return false;
        var devs = [];
        collectDevices(track.get("devices"), devs);

        var target = null;
        for (var i = 0; i < devs.length; i++) {
            var d = devs[i];
            if (d.cls !== "MxDeviceInstrument" && d.cls !== "PluginDevice") continue;
            var lo = d.name.toLowerCase();
            if (lo.indexOf("morpher") !== -1 || lo.indexOf("tone mapper") !== -1) continue;
            for (var j = 0; j < DETECT_LIST.length; j++) {
                if (lo.indexOf(DETECT_LIST[j].sub) !== -1) {
                    target = d;
                    detectedId = DETECT_LIST[j].id;
                    isHostMode = (d.cls === "MxDeviceInstrument" && Boolean(HOST_IDX[detectedId]));
                    break;
                }
            }
            if (target) break;
        }

        if (!target) {
            setStatus("Waiting for UJAM plugin...");
            return false;
        }

        devName = target.name;
        if (!isHostMode) {
            var pIds = target.api.get("parameters");
            for (var p = 0; p < pIds.length; p += 2) {
                var pa = new LiveAPI("id " + pIds[p + 1]);
                var nm = String(pa.get("name") || "").toLowerCase();
                if (nm && !(nm in liveParams)) {
                    liveParams[nm] = {
                        api: pa,
                        min: Number(pa.get("min")),
                        max: Number(pa.get("max")),
                        enabled: Number(pa.get("is_enabled")) !== 0,
                        quant: Number(pa.get("is_quantized")) !== 0,
                        lastVal: null,
                    };
                }
            }
        }

        updateLabels();
        var mLbl = ["2-Knob", "3-Knob", "5-Knob"][modeIdx] || "5-Knob";
        setStatus(detectedId + " (" + mLbl + (isHostMode ? " Host" : " VST") + ")");
        return true;
    } catch (e) {
        return false;
    }
}

function startupRetry() {
    if (scanTrack()) {
        if (retryTask) { retryTask.cancel(); retryTask = null; }
        return;
    }
    retryCount++;
    if (retryCount >= 20 && retryTask) {
        retryTask.cancel();
        retryTask = null;
        setStatus("No UJAM plugin on track");
    }
}

function init() {
    updateLabels();
    retryCount = 0;
    if (retryTask) retryTask.cancel();
    retryTask = new Task(startupRetry, this);
    retryTask.interval = 400;
    retryTask.repeat(21);
}

function loadbang() { init(); }
function refresh() { scanTrack(); }

function mode(m) {
    modeIdx = clamp(Math.round(Number(m)), 0, 2);
    updateLabels();
    if (detectedId) {
        var mLbl = ["2-Knob", "3-Knob", "5-Knob"][modeIdx] || "5-Knob";
        setStatus(detectedId + " (" + mLbl + (isHostMode ? " Host" : " VST") + ")");
    }
}

function setKnob(idx, val) {
    var v = Number(val);
    if (v > 1.0) v = v / 127.0;
    applyKnob(idx, clamp(v, 0.0, 1.0));
}

function k1(v) { setKnob(0, v); }
function k2(v) { setKnob(1, v); }
function k3(v) { setKnob(2, v); }
function k4(v) { setKnob(3, v); }
function k5(v) { setKnob(4, v); }
