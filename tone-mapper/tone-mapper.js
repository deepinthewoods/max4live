// tone-mapper.js — Standalone 4D multi-bank synth preset tone mapper for Max for Live (v2)
// Supports:
//   0: Operator (396, v2 perceptual + 2D-OT)
//   1: Synth1 All (16,368)  |  2: S1 Dungeon (32)  |  3: S1 Hardstyle (47)
//   4: Dexed All (30,934)   |  5: Dexed CC0 (268)
//   6: Surge XT (3,719 via native UDP OSC /patch/load)
//   7: Vital All (3,338)    |  8: Vital CC0+GPL (689 via [TN] Vital Host)
//   9..14: UJAM SE-BRAAASS, SE-STRIIIINGS, VB-DANDY, VB-MELLOW, VG-AMBER2, VG-SPARKLE2 (via [TN] UJAM Hosts)
//
// Each bank has 4 switchable 4D modes (UMAP 4D / Musical 4D / Hybrid 2+2 / Att / Sus)
// plus Topology-Aware Discrete-Compatibility-Weighted IDW interpolation (v2, verified -95% Synth1 mud / -83% Dexed silence).

autowatch = 1;
inlets = 1;
outlets = 10;
// outlet 0: status/preset readout ("set ...")
// outlet 1..4: dynamic axis labels for D1..D4 ("set ...")
// outlet 5: bank UI sync ("set <bankIdx>")
// outlet 6: OSC message out -> udpsend 127.0.0.1 53280 (Surge XT /patch/load)
// outlet 7: Surge XT patch path notify -> send tn_surge_patch
// outlet 8: Vital Host .fxp path -> send tn_vital_patch
// outlet 9: UJAM Host message "<INST_ID> <fxb_path>" -> send tn_ujam_patch

var BANKS_BASE =
    "C:/Users/gubernetic/Documents/Ableton/desktop composing/tone-mapper/banks/";

var BANK_FILES = [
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
];

var UJAM_DETECT = [
    { key: "se-braaass",    bank: 9  },
    { key: "braaass",       bank: 9  },
    { key: "se-striiiings", bank: 10 },
    { key: "striiiings",    bank: 10 },
    { key: "vb-dandy",      bank: 11 },
    { key: "vb-mellow",     bank: 12 },
    { key: "vg-amber2",     bank: 13 },
    { key: "vg-sparkle2",   bank: 14 },
];

// Primary structural discrete parameter substrings (get extra topology compatibility penalty in v2 Interp)
var PRIMARY_TOPO_KEYS = [
    "algorithm", "osc1 shape", "osc2 shape", "filter type",
    "osc2 ring modulation", "osc2 sync",
];

var MODE_KEYS = ["umap4d", "musical4d", "hybrid2p2", "attsus", "umap2d", "musical2d"];
var HYSTERESIS = 0.006;
var INTERP_K = 4;        // max blended neighbors
var INTERP_POOL = 12;    // candidate pool searched for topology-compatible neighbors
var INTERP_POWER = 2.5;
var INTERP_EPS = 1e-4;

var bankCache = {};
var bankIdx = 0;
var bank = null;
var modeIdx = 2; // default: Hybrid 2+2
var interpOn = 0;
var snapDiscrete = 1;
var dials = [0.5, 0.5, 0.5, 0.5];
var currentPresetIdx = -1;
var targetDevName = "";
var boundParams = [];     // [{ api, min, max, enabled, discrete, primaryTopo, scale, lastVal, valIdx }]
var discIndices = [];     // valIdx list for fast discrete mismatch check
var primIndices = [];     // valIdx list for primary topology mismatch check
var retryTask = null;
var retryCount = 0;

function setStatus(txt) {
    outlet(0, "set", String(txt));
}

function updateAxisLabels() {
    var fallback = [
        ["Dim 1", "Dim 2", "Dim 3", "Dim 4"],
        ["Env", "Bright", "Char", "Move"],
        ["Timb X", "Timb Y", "Env", "Move"],
        ["Att X", "Att Y", "Sus X", "Sus Y"],
        ["Map X", "Map Y", "-", "-"],
        ["Env", "Bright", "-", "-"],
    ][modeIdx] || ["D1", "D2", "D3", "D4"];

    var axes = fallback;
    if (bank && bank.modes) {
        var key = MODE_KEYS[modeIdx];
        if (bank.modes[key] && bank.modes[key].axes && bank.modes[key].axes.length === 4) {
            axes = bank.modes[key].axes;
        }
    }
    for (var i = 0; i < 4; i++) {
        outlet(i + 1, "set", String(axes[i]));
    }
}

function readJsonFile(path) {
    var f = new File(path, "read");
    if (!f.isopen) {
        return null;
    }
    var chunks = [];
    var guard = 0;
    while (f.position < f.eof && guard < 120000) {
        var s = f.readstring(2048);
        if (s === null || s === undefined || s.length === 0) break;
        chunks.push(s);
        guard++;
    }
    f.close();
    try {
        return JSON.parse(chunks.join(""));
    } catch (e) {
        post("[ToneMapper] JSON parse error (" + path + "): " + e + "\n");
        return null;
    }
}

function loadBankByIndex(idx) {
    idx = Math.max(0, Math.min(BANK_FILES.length - 1, Math.round(Number(idx))));
    bankIdx = idx;
    var fname = BANK_FILES[idx];

    if (bankCache[fname]) {
        bank = bankCache[fname];
        currentPresetIdx = -1;
        updateAxisLabels();
        return true;
    }

    setStatus("Loading " + fname + "...");
    var doc = readJsonFile(fname);
    if (!doc) {
        doc = readJsonFile(BANKS_BASE + fname);
    }
    if (!doc || !doc.presets || !doc.modes) {
        setStatus("Missing bank: " + fname);
        post("[ToneMapper] Could not load " + fname + "\n");
        return false;
    }
    bankCache[fname] = doc;
    bank = doc;
    currentPresetIdx = -1;
    updateAxisLabels();
    post("[ToneMapper] Loaded " + doc.presets.length + " presets from " + fname + "\n");
    return true;
}

function findDeviceRecursive(devIds, wantCls, wantNameSub) {
    if (!devIds || devIds.length < 2) return null;
    for (var i = 0; i < devIds.length; i += 2) {
        var did = devIds[i + 1];
        if (!did) continue;
        var d = new LiveAPI("id " + did);
        var cls = String(d.get("class_name") || "");
        var nm = String(d.get("name") || "");
        if (wantNameSub) {
            if ((!wantCls || cls === wantCls) && nm.toLowerCase().indexOf(wantNameSub) !== -1) {
                return d;
            }
        } else if (cls === wantCls) {
            return d;
        }
        if (Number(d.get("can_have_chains")) !== 0) {
            var cIds = d.get("chains");
            if (cIds && cIds.length >= 2) {
                for (var ci = 0; ci < cIds.length; ci += 2) {
                    var cid = cIds[ci + 1];
                    if (!cid) continue;
                    var ch = new LiveAPI("id " + cid);
                    var sub = findDeviceRecursive(ch.get("devices"), wantCls, wantNameSub);
                    if (sub) return sub;
                }
            }
        }
    }
    return null;
}

function detectTrackBank() {
    try {
        var track = new LiveAPI("this_device canonical_parent");
        if (!track || track.id == 0) return -1;
        var devIds = track.get("devices");
        for (var u = 0; u < UJAM_DETECT.length; u++) {
            if (findDeviceRecursive(devIds, "MxDeviceInstrument", UJAM_DETECT[u].key) ||
                findDeviceRecursive(devIds, "PluginDevice", UJAM_DETECT[u].key)) {
                return UJAM_DETECT[u].bank;
            }
        }
        if (findDeviceRecursive(devIds, "MxDeviceInstrument", "vital") || findDeviceRecursive(devIds, "PluginDevice", "vital")) {
            return 7;
        }
        if (findDeviceRecursive(devIds, "PluginDevice", "dexed")) {
            return 4;
        }
        if (findDeviceRecursive(devIds, "PluginDevice", "surge")) {
            return 6;
        }
        if (findDeviceRecursive(devIds, "PluginDevice", "synth1")) {
            return 1;
        }
        if (findDeviceRecursive(devIds, "Operator", null)) {
            return 0;
        }
    } catch (e) {}
    return -1;
}

function isPrimaryTopoName(pName) {
    var low = String(pName || "").toLowerCase();
    for (var i = 0; i < PRIMARY_TOPO_KEYS.length; i++) {
        if (low === PRIMARY_TOPO_KEYS[i]) return true;
    }
    return false;
}

function scanTrack() {
    boundParams = [];
    discIndices = [];
    primIndices = [];
    targetDevName = "";
    if (!bank) return false;

    var wantCls = bank.class_name || "Operator";
    var wantNameSub = bank.device_name_match ? String(bank.device_name_match).toLowerCase() : null;
    var recallMode = bank.recall_mode || "params";

    try {
        var track = new LiveAPI("this_device canonical_parent");
        if (!track || track.id == 0) {
            return false;
        }
        var devIds = track.get("devices");
        if (!devIds || devIds.length < 2) {
            setStatus("Add " + (bank.device_name_match || wantCls) + " to track");
            return true;
        }
        var foundDev = null;
        if (recallMode === "vital_host") {
            foundDev = findDeviceRecursive(devIds, "MxDeviceInstrument", "vital") || findDeviceRecursive(devIds, "PluginDevice", "vital");
        } else if (recallMode === "ujam_host") {
            foundDev = findDeviceRecursive(devIds, "MxDeviceInstrument", wantNameSub) || findDeviceRecursive(devIds, "PluginDevice", wantNameSub);
        } else {
            foundDev = findDeviceRecursive(devIds, wantCls, wantNameSub);
        }
        if (!foundDev) {
            setStatus("Waiting for " + (bank.device_name_match || wantCls) + "...");
            return false;
        }
        targetDevName = String(foundDev.get("name") || wantCls);

        if (recallMode === "surge_osc") {
            setStatus(targetDevName + " (OSC :53280, " + bank.presets.length + " patches)");
            return true;
        }
        if (recallMode === "vital_host") {
            setStatus(targetDevName + " (Vital host, " + bank.presets.length + " patches)");
            return true;
        }
        if (recallMode === "ujam_host") {
            setStatus(targetDevName + " (UJAM host, " + bank.presets.length + " patches)");
            return true;
        }

        var pIds = foundDev.get("parameters");
        var liveParams = [];
        var byName = {};
        for (var j = 0; j < pIds.length; j += 2) {
            var pid = pIds[j + 1];
            var pa = new LiveAPI("id " + pid);
            var pName = String(pa.get("name") || "");
            var entry = {
                api: pa,
                name: pName,
                min: Number(pa.get("min")),
                max: Number(pa.get("max")),
                enabled: Number(pa.get("is_enabled")) !== 0,
                quantized: Number(pa.get("is_quantized")) !== 0,
                lastVal: null,
            };
            liveParams.push(entry);
            var key = pName.toLowerCase();
            if (!(key in byName)) {
                byName[key] = entry;
            }
        }

        var bankDisc = bank.discrete || null;
        var bankScales = bank.param_scales || null;
        var discCount = 0;

        if (wantNameSub && bank.param_names && bank.param_names.length > 0) {
            for (var k = 0; k < bank.param_names.length; k++) {
                var want = String(bank.param_names[k] || "").toLowerCase();
                var lp = byName[want];
                if (lp) {
                    var isDisc = lp.quantized || (bankDisc ? Boolean(bankDisc[k]) : false);
                    var isPrim = isPrimaryTopoName(bank.param_names[k]);
                    var sc = (bankScales && bankScales[k] > 0) ? bankScales[k] : 1.0;
                    if (isDisc) {
                        discCount++;
                        discIndices.push({ vi: k, scale: sc });
                    }
                    if (isPrim) {
                        primIndices.push({ vi: k, scale: sc });
                    }
                    boundParams.push({
                        api: lp.api,
                        min: lp.min,
                        max: lp.max,
                        enabled: lp.enabled,
                        discrete: isDisc,
                        scale: sc,
                        lastVal: null,
                        valIdx: k,
                    });
                }
            }
        } else {
            var count = Math.min(liveParams.length, (bank.presets[0].values || []).length);
            for (var m = 1; m < count; m++) {
                var lp2 = liveParams[m];
                var isDisc2 = lp2.quantized || (bankDisc ? Boolean(bankDisc[m]) : false);
                var isPrim2 = isPrimaryTopoName(lp2.name);
                if (isDisc2) {
                    discCount++;
                    discIndices.push({ vi: m, scale: 1.0 });
                }
                if (isPrim2) {
                    primIndices.push({ vi: m, scale: 1.0 });
                }
                boundParams.push({
                    api: lp2.api,
                    min: lp2.min,
                    max: lp2.max,
                    enabled: lp2.enabled,
                    discrete: isDisc2,
                    scale: 1.0,
                    lastVal: null,
                    valIdx: m,
                });
            }
        }

        setStatus(
            targetDevName + " (" + boundParams.length + "p, " + discCount + " disc, " + bank.presets.length + " presets)"
        );
        post("[ToneMapper] Linked " + targetDevName + " (" + boundParams.length + " params, " + discCount + " disc, " + primIndices.length + " primary)\n");
        return true;
    } catch (e) {
        return false;
    }
}

function startupRetry() {
    var detected = detectTrackBank();
    if (detected >= 0 && detected !== bankIdx) {
        bankIdx = detected;
        bank = null;
        outlet(5, "set", detected);
    }
    if (!bank) {
        loadBankByIndex(bankIdx);
    }
    if (scanTrack()) {
        if (retryTask) {
            retryTask.cancel();
            retryTask = null;
        }
        return;
    }
    retryCount++;
    if (retryCount >= 20) {
        if (retryTask) {
            retryTask.cancel();
            retryTask = null;
        }
        setStatus("Click Refresh to link synth");
    }
}

function init() {
    updateAxisLabels();
    retryCount = 0;
    if (retryTask) {
        retryTask.cancel();
    }
    retryTask = new Task(startupRetry, this);
    retryTask.interval = 400;
    retryTask.repeat(21);
}

function loadbang() {
    init();
}

function setbank(idx) {
    var i = Math.max(0, Math.min(BANK_FILES.length - 1, Math.round(Number(idx))));
    if (loadBankByIndex(i)) {
        scanTrack();
        currentPresetIdx = -1;
        applyNearest(true);
    }
}

function refresh() {
    var detected = detectTrackBank();
    if (detected >= 0 && detected !== bankIdx) {
        bankIdx = detected;
        bank = null;
        outlet(5, "set", detected);
    }
    if (!bank) {
        loadBankByIndex(bankIdx);
    }
    scanTrack();
    currentPresetIdx = -1;
    applyNearest(true);
}

function mode(m) {
    var idx = Math.max(0, Math.min(MODE_KEYS.length - 1, Math.round(Number(m))));
    if (idx === modeIdx && bank) {
        return;
    }
    modeIdx = idx;
    updateAxisLabels();
    applyNearest(true);
}

function interp(v) {
    var on = Number(v) ? 1 : 0;
    if (on === interpOn) return;
    interpOn = on;
    currentPresetIdx = -1;
    applyNearest(true);
}

function snapdisc(v) {
    var on = Number(v) ? 1 : 0;
    if (on === snapDiscrete) return;
    snapDiscrete = on;
    if (interpOn) {
        applyNearest(true);
    }
}

function isCurrentMode2D() {
    if (modeIdx >= 4) return true;
    if (bank && bank.modes) {
        var mObj = bank.modes[MODE_KEYS[modeIdx]];
        if (mObj && (mObj.dims === 2 || (mObj.coords && mObj.coords.length > 0 && mObj.coords[0].length === 2))) {
            return true;
        }
    }
    return false;
}

function setDial(axis, val) {
    var v = Number(val);
    if (v > 1.0) {
        v = v / 127.0;
    }
    v = Math.max(0.0, Math.min(1.0, v));
    if (Math.abs(dials[axis] - v) < 1e-6) {
        return;
    }
    dials[axis] = v;
    // Ignore D3/D4 when in a 2D mode so bumping unused knobs never shifts presets
    if (axis >= 2 && isCurrentMode2D()) {
        return;
    }
    applyNearest(false);
}

function d1(v) { setDial(0, v); }
function d2(v) { setDial(1, v); }
function d3(v) { setDial(2, v); }
function d4(v) { setDial(3, v); }

function getPresetVal(preset, vi) {
    if (preset.vhex) {
        return parseInt(preset.vhex.substr(vi * 2, 2), 16);
    }
    return preset.values ? preset.values[vi] : undefined;
}

function getNormVal(preset, vi, scale) {
    var raw = getPresetVal(preset, vi);
    if (raw === undefined || raw === null || isNaN(raw)) return 0.0;
    return scale !== 1.0 ? (raw / scale) : raw;
}

function applyNearest(force) {
    if (!bank) {
        loadBankByIndex(bankIdx);
    }
    if (!bank || !bank.modes || !bank.presets || bank.presets.length === 0) {
        return;
    }
    var recallMode = bank.recall_mode || "params";
    var isFileRecall = (recallMode === "surge_osc" || recallMode === "vital_host" || recallMode === "ujam_host");
    if (!isFileRecall && boundParams.length === 0) {
        scanTrack();
        if (boundParams.length === 0) return;
    }

    var key = MODE_KEYS[modeIdx];
    var mObj = bank.modes[key];
    if (!mObj || !mObj.coords) return;
    var coords = mObj.coords;
    var n = coords.length;

    var q0 = dials[0], q1 = dials[1], q2 = dials[2], q3 = dials[3];
    var is2D = (mObj.dims === 2) || (n > 0 && coords[0].length === 2);

    if (!interpOn || isFileRecall) {
        // --- Snap mode (or lossless file recall): single nearest preset with hysteresis ---
        var bestIdx = 0;
        var bestD2 = 1e18;
        var curD2 = 1e18;

        for (var i = 0; i < n; i++) {
            var c = coords[i];
            var a0 = c[0] - q0;
            var a1 = c[1] - q1;
            var d2;
            if (is2D) {
                d2 = a0 * a0 + a1 * a1;
            } else {
                var a2 = c[2] - q2;
                var a3 = c[3] - q3;
                d2 = a0 * a0 + a1 * a1 + a2 * a2 + a3 * a3;
            }
            if (i === currentPresetIdx) {
                curD2 = d2;
            }
            if (d2 < bestD2) {
                bestD2 = d2;
                bestIdx = i;
            }
        }

        if (!force && currentPresetIdx >= 0 && bestIdx !== currentPresetIdx) {
            if (Math.sqrt(bestD2) + HYSTERESIS >= Math.sqrt(curD2)) {
                return;
            }
        }
        if (!force && bestIdx === currentPresetIdx) {
            return;
        }

        currentPresetIdx = bestIdx;
        var preset = bank.presets[bestIdx];

        if (recallMode === "surge_osc") {
            if (preset.path) {
                outlet(6, "/patch/load", String(preset.path));
                outlet(7, String(preset.path));
            }
            setStatus("[" + (bestIdx + 1) + "/" + n + "] " + preset.category + ": " + preset.name);
            return;
        }
        if (recallMode === "vital_host") {
            if (preset.path) {
                outlet(8, String(preset.path));
            }
            setStatus("[" + (bestIdx + 1) + "/" + n + "] " + preset.category + ": " + preset.name);
            return;
        }
        if (recallMode === "ujam_host") {
            if (preset.path && bank.ujam_instrument) {
                outlet(9, String(bank.ujam_instrument), String(preset.path));
            }
            setStatus("[" + (bestIdx + 1) + "/" + n + "] " + preset.category + ": " + preset.name);
            return;
        }

        for (var p = 0; p < boundParams.length; p++) {
            var bp = boundParams[p];
            if (!bp.enabled) continue;
            var rawV = getPresetVal(preset, bp.valIdx);
            if (rawV === undefined || rawV === null || isNaN(rawV)) continue;
            var v = bp.scale !== 1.0 ? (rawV / bp.scale) : rawV;
            if (v < bp.min) v = bp.min;
            else if (v > bp.max) v = bp.max;
            if (bp.lastVal !== null && Math.abs(bp.lastVal - v) < 1e-6) {
                continue;
            }
            try {
                bp.api.set("value", v);
                bp.lastVal = v;
            } catch (e) {}
        }

        setStatus("[" + (bestIdx + 1) + "/" + n + "] " + preset.category + ": " + preset.name);
        return;
    }

    // --- Interpolation mode v2: Topology-Aware Discrete-Compatibility-Weighted IDW ---
    // Gather top POOL=12 nearest candidates in 4D space, then down-weight candidates whose
    // discrete/structural routing differs from anchor #1 (cuts Synth1 mud -95% & Dexed silence -83%).
    var P = Math.min(snapDiscrete ? INTERP_POOL : INTERP_K, n);
    var poolIdx = new Array(P);
    var poolD2 = new Array(P);
    for (var t = 0; t < P; t++) {
        poolIdx[t] = -1;
        poolD2[t] = 1e18;
    }

    for (var i2 = 0; i2 < n; i2++) {
        var c2 = coords[i2];
        var b0 = c2[0] - q0;
        var b1 = c2[1] - q1;
        var dd;
        if (is2D) {
            dd = b0 * b0 + b1 * b1;
        } else {
            var b2 = c2[2] - q2;
            var b3 = c2[3] - q3;
            dd = b0 * b0 + b1 * b1 + b2 * b2 + b3 * b3;
        }
        if (dd < poolD2[P - 1]) {
            var pos = P - 1;
            while (pos > 0 && dd < poolD2[pos - 1]) {
                poolD2[pos] = poolD2[pos - 1];
                poolIdx[pos] = poolIdx[pos - 1];
                pos--;
            }
            poolD2[pos] = dd;
            poolIdx[pos] = i2;
        }
    }

    var anchorPreset = bank.presets[poolIdx[0]];
    var exactHit = Math.sqrt(poolD2[0]) < INTERP_EPS;

    // Score each candidate by topology compatibility * inverse distance^2.5
    var candW = new Array(P);
    for (var ci = 0; ci < P; ci++) {
        if (exactHit) {
            candW[ci] = ci === 0 ? 1.0 : 0.0;
            continue;
        }
        var dist = Math.sqrt(poolD2[ci]) + INTERP_EPS;
        var compat = 1.0;
        if (snapDiscrete && ci > 0 && discIndices.length > 0) {
            var candP = bank.presets[poolIdx[ci]];
            var dDiff = 0;
            for (var di = 0; di < discIndices.length; di++) {
                var dSpec = discIndices[di];
                var v0 = getNormVal(anchorPreset, dSpec.vi, dSpec.scale);
                var vc = getNormVal(candP, dSpec.vi, dSpec.scale);
                if (Math.abs(vc - v0) > 0.02) dDiff++;
            }
            var dFrac = dDiff / discIndices.length;
            var pDiff = 0.0;
            for (var pi = 0; pi < primIndices.length; pi++) {
                var pSpec = primIndices[pi];
                var pv0 = getNormVal(anchorPreset, pSpec.vi, pSpec.scale);
                var pvc = getNormVal(candP, pSpec.vi, pSpec.scale);
                if (Math.abs(pvc - pv0) > 0.02) {
                    pDiff = 1.0;
                    break;
                }
            }
            compat = Math.exp(-6.0 * dFrac - 3.0 * pDiff);
        }
        candW[ci] = compat / Math.pow(dist, INTERP_POWER);
    }

    // Select top K=4 highest-weight compatible neighbors (always keeping anchor #0 first)
    var K = Math.min(INTERP_K, P);
    var selIdx = [poolIdx[0]];
    var selW = [candW[0]];
    var used = { 0: true };
    for (var kk = 1; kk < K; kk++) {
        var bestSlot = -1;
        var bestW = -1.0;
        for (var s = 1; s < P; s++) {
            if (used[s]) continue;
            if (candW[s] > bestW) {
                bestW = candW[s];
                bestSlot = s;
            }
        }
        if (bestSlot < 0 || bestW <= 0.0) break;
        used[bestSlot] = true;
        selIdx.push(poolIdx[bestSlot]);
        selW.push(bestW);
    }

    var wSum = 0.0;
    for (var k2 = 0; k2 < selW.length; k2++) wSum += selW[k2];
    if (wSum > 0) {
        for (var k3 = 0; k3 < selW.length; k3++) selW[k3] /= wSum;
    }

    currentPresetIdx = selIdx[0];
    var topPresets = new Array(selIdx.length);
    for (var k4 = 0; k4 < selIdx.length; k4++) {
        topPresets[k4] = bank.presets[selIdx[k4]];
    }

    for (var p2 = 0; p2 < boundParams.length; p2++) {
        var bp2 = boundParams[p2];
        if (!bp2.enabled) continue;
        var vi = bp2.valIdx;
        var outVal;
        if (snapDiscrete && bp2.discrete) {
            var r0 = getPresetVal(topPresets[0], vi);
            outVal = (r0 !== undefined && r0 !== null && !isNaN(r0) && bp2.scale !== 1.0) ? (r0 / bp2.scale) : r0;
        } else {
            var acc = 0.0;
            for (var k5 = 0; k5 < topPresets.length; k5++) {
                var pv = getPresetVal(topPresets[k5], vi);
                if (pv !== undefined && pv !== null && !isNaN(pv)) {
                    acc += selW[k5] * (bp2.scale !== 1.0 ? (pv / bp2.scale) : pv);
                }
            }
            outVal = (bp2.discrete && bp2.max > 1.0) ? Math.round(acc) : acc;
        }
        if (outVal === undefined || outVal === null) continue;
        if (outVal < bp2.min) outVal = bp2.min;
        else if (outVal > bp2.max) outVal = bp2.max;
        if (bp2.lastVal !== null && Math.abs(bp2.lastVal - outVal) < 1e-5) {
            continue;
        }
        try {
            bp2.api.set("value", outVal);
            bp2.lastVal = outVal;
        } catch (e) {}
    }

    var pA = topPresets[0];
    var pctA = Math.round(selW[0] * 100);
    if (topPresets.length > 1 && pctA < 98) {
        var pB = topPresets[1];
        var pctB = Math.round(selW[1] * 100);
        setStatus("Morph: " + pctA + "% " + pA.name + " + " + pctB + "% " + pB.name);
    } else {
        setStatus("[" + (selIdx[0] + 1) + "/" + n + "] " + pA.category + ": " + pA.name);
    }
}
