// attack-override.js — Universal Synth-Aware Attack Override for Max for Live
// Standalone device: sits on any MIDI track ahead of Operator, Dexed, Synth1, Surge XT,
// Vital, Drift, Wavetable, Analog, or any VST with exposed envelope parameters.
//
// Dial behavior (0..127):
//   0 .. 124   -> Logarithmic attack time override: 1 ms (snappy) .. 4,000 ms (long pad)
//   125 .. 127 -> PRESET (Bypass): restores the current preset's exact original envelope!
//
// Features:
//   - FM carrier-aware for Operator (11 algorithms) & Dexed (32 DX7 algorithms):
//     modifies ONLY carrier envelopes so the FM timbre/vibe stays intact!
//   - Pad Assist toggle: when pushing into slow-pad range (>250 ms), lifts Amp Sustain &
//     Decay on plucks/bells so they actually bloom into pads instead of vanishing.
//   - Filter toggle: gently tracks Filter Envelope Attack (~60% of amp attack) on subtractive synths.
//   - Auto-baseline tracking: detects external preset changes (manual or via Tone Mapper),
//     snapshots the new preset's true defaults, and re-applies your active override automatically.

autowatch = 1;
inlets = 1;
outlets = 6;
// outlet 0: status/readout comment ("set ...")
// outlet 1: formatted time display ("set ...")
// outlet 2: OSC message out -> udpsend 127.0.0.1 53280 (for Surge XT)
// outlet 3: Vital Host param message -> send tn_vital_param ("<1-based idx> <norm>")
// outlet 4: Vital Host preset restore -> send tn_vital_patch ("<fxp path>")
// outlet 5: UJAM Host onset swell -> send tn_ujam_attack ("<INST_ID> <ms or -1>")

var PRESET_THRESH = 124.5; // >= 125 (full right) = Preset Default bypass
var MIN_MS = 1.0;
var MAX_MS = 4000.0;
var PAD_ASSIST_START_MS = 250.0;

// Exact Ableton Operator 11 algorithms (0..10) -> active carrier letters
var OPERATOR_CARRIERS = [
    ["A"],                  // 0: D->C->B->A
    ["A"],                  // 1: D->B->A, C->A
    ["A", "B"],             // 2: D->C->B + A
    ["A", "B"],             // 3: D->B, C->A
    ["A", "C"],             // 4: D->C + B->A
    ["A", "B", "C"],        // 5: D->(A,B,C)
    ["A", "B", "C"],        // 6: D->C, B, A
    ["A"],                  // 7: D->(B,C)->A
    ["A", "B"],             // 8: D->C->A + B
    ["A"],                  // 9: D->C->A + B->A
    ["A", "B", "C", "D"],   // 10: A, B, C, D parallel
];

// Exact Yamaha DX7 / Dexed 32 algorithms (index 0..31 = Alg 1..32) -> 1-based carrier OP numbers
var DX7_CARRIERS = [
    [1, 3], [1, 3], [1, 4], [1, 4],
    [1, 3, 5], [1, 3, 5], [1, 3], [1, 3],
    [1, 3], [1, 4], [1, 4], [1, 3],
    [1, 3], [1, 3], [1, 3], [1],
    [1], [1], [1, 4, 5], [1, 2, 4],
    [1, 2, 4, 5], [1, 3, 4, 5], [1, 2, 4, 5], [1, 2, 3, 4, 5],
    [1, 2, 3, 4, 5], [1, 2, 4], [1, 2, 4], [1, 3, 6],
    [1, 2, 3, 5], [1, 2, 3, 6], [1, 2, 3, 4, 5], [1, 2, 3, 4, 5, 6],
];

var dialRaw = 127.0;      // default: full right = Preset Default
var padAssistOn = 1;
var trackFilterOn = 1;
var bypassActive = true;

var synthType = "none";   // "operator" | "dexed" | "synth1" | "surge" | "vital_host" | "ujam_host" | "generic" | "none"
var synthName = "";
var ujamInstId = "";
var UJAM_IDS = ["SE-BRAAASS", "SE-STRIIIINGS", "VB-DANDY", "VB-MELLOW", "VG-AMBER2", "VG-SPARKLE2"];
var tracked = {};         // key -> { api, name, min, max, baseVal, lastWritten, isQuant }
var algParam = null;      // LiveAPI for Algorithm (Operator / Dexed)
var lastAlgVal = -1;
var lastSurgePatch = "";
var lastVitalPatch = "";
var surgeOscBase = {};    // oscAddr -> float (if Surge OSC Out is enabled on 53281)

var watchTask = null;
var retryTask = null;
var surgeDelayTask = null;
var vitalDelayTask = null;
var retryCount = 0;

function setStatus(txt) {
    outlet(0, "set", String(txt));
}

function setReadout(txt) {
    outlet(1, "set", String(txt));
}

function clamp(v, lo, hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

function dialToMs(raw) {
    var norm = clamp(raw / 124.0, 0.0, 1.0);
    return MIN_MS * Math.pow(MAX_MS / MIN_MS, norm);
}

function formatMs(ms) {
    if (ms < 10.0) return ms.toFixed(1) + " ms";
    if (ms < 1000.0) return Math.round(ms) + " ms";
    return (ms / 1000.0).toFixed(2) + " s";
}

// --- Synth-specific ms -> normalized parameter curves ---
function msToOperatorNorm(ms) {
    // Exact Ableton Operator Ae/Be/Ce/De/Fe Attack curve (0 ms .. 20,000 ms):
    // verified 4-decimal match: 0.5753 == 112 ms, 0.8188 == 2.19 s, 0.8681 == 4.00 s
    if (ms <= 1.05) return 0.0;
    return clamp(Math.log(ms / 0.1 + 1.0) / Math.log(200000.0 + 1.0), 0.0, 1.0);
}

function msToDexedRate1Norm(ms) {
    // Acoustically calibrated Yamaha DX7 / Dexed EG Rate 1 (verified across 12 points):
    // Every -6 steps doubles rise time: R=55 -> 54ms, R=38 -> 387ms, R=32 -> 770ms, R=26 -> 1544ms, R=20 -> 3084ms
    if (ms <= 2.0) return 1.0;
    var lg = Math.log(ms) / Math.LN10;
    var r1 = clamp(89.6 - 19.93 * lg, 17.0, 99.0);
    return r1 / 99.0;
}

function msToSynth1Norm(ms) {
    // Acoustically calibrated Synth1 amp/filter attack (every +0.1 triples rise time:
    // 0.3 -> 11ms, 0.5 -> 103ms, 0.7 -> 864ms, 0.8 -> 2611ms, 0.834 -> 4000ms)
    if (ms <= 2.0) return 0.0;
    var lg = Math.log(ms) / Math.LN10;
    return clamp(0.0785 + 0.2096 * lg, 0.0, 0.88);
}

function msToSurgeNorm(ms) {
    // Surge XT ct_envtime: seconds = 2^(-8 + 13 * norm) => norm = (log2(sec) + 8) / 13
    var sec = clamp(ms / 1000.0, 0.0039, 32.0);
    var log2s = Math.log(sec) / Math.LN2;
    return clamp((log2s + 8.0) / 13.0, 0.0, 1.0);
}

function msToVitalNorm(ms) {
    // Exact calibrated Vital.dll curve: seconds = 32.0 * norm^4 => norm = (ms / 32000)^0.25
    if (ms <= 1.05) return 0.0;
    return clamp(Math.pow(clamp(ms / 32000.0, 0.0, 1.0), 0.25), 0.0, 1.0);
}

function msToGenericNorm(ms, pMin, pMax) {
    // Generic normalized or ms-ranged synth attack
    if (pMax > 50.0) {
        return clamp(ms, pMin, pMax);
    }
    if (pMax > 2.0) {
        return clamp(ms / 1000.0, pMin, pMax);
    }
    var lg = Math.log(Math.max(1.0, ms)) / Math.log(8000.0);
    return clamp(pMin + lg * (pMax - pMin), pMin, pMax);
}

// --- Device discovery (including inside 1-chain Instrument Racks) ---
function collectDevices(devIds, acc) {
    if (!devIds || devIds.length < 2) return;
    for (var i = 0; i < devIds.length; i += 2) {
        var did = devIds[i + 1];
        if (!did) continue;
        var d = new LiveAPI("id " + did);
        var cls = String(d.get("class_name") || "");
        var nm = String(d.get("name") || "");
        acc.push({ api: d, cls: cls, name: nm });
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

function addTracked(key, lp) {
    if (!lp) return;
    var cur = Number(lp.api.get("value"));
    tracked[key] = {
        api: lp.api,
        name: lp.name,
        min: lp.min,
        max: lp.max,
        enabled: lp.enabled,
        baseVal: cur,
        lastWritten: null,
    };
}

function writeParam(key, val) {
    var t = tracked[key];
    if (!t || !t.enabled) return;
    var v = clamp(val, t.min, t.max);
    if (t.lastWritten !== null && Math.abs(t.lastWritten - v) < 1e-5) return;
    try {
        t.api.set("value", v);
        t.lastWritten = v;
    } catch (e) {}
}

function restoreAllTracked() {
    for (var k in tracked) {
        if (!tracked.hasOwnProperty(k)) continue;
        var t = tracked[k];
        if (!t.enabled || t.lastWritten === null) continue;
        try {
            t.api.set("value", clamp(t.baseVal, t.min, t.max));
        } catch (e) {}
        t.lastWritten = null;
    }
    if (synthType === "surge") {
        // Restore Surge XT defaults: reload last known patch if available, else restore cached OSC values
        if (lastSurgePatch && lastSurgePatch.length > 0) {
            outlet(2, "/patch/load", lastSurgePatch);
        } else {
            for (var addr in surgeOscBase) {
                if (surgeOscBase.hasOwnProperty(addr)) {
                    outlet(2, addr, surgeOscBase[addr]);
                }
            }
        }
    }
    if (synthType === "vital_host" && lastVitalPatch && lastVitalPatch.length > 0) {
        outlet(4, lastVitalPatch);
    }
    if (synthType === "ujam_host" && ujamInstId) {
        outlet(5, ujamInstId, -1.0);
    }
}

function scanTrack() {
    tracked = {};
    algParam = null;
    lastAlgVal = -1;
    synthType = "none";
    synthName = "";
    ujamInstId = "";

    try {
        var track = new LiveAPI("this_device canonical_parent");
        if (!track || track.id == 0) return false;
        var devs = [];
        collectDevices(track.get("devices"), devs);

        var target = null;
        // Priority 1: Known synths
        for (var i = 0; i < devs.length; i++) {
            var d = devs[i];
            var lo = d.name.toLowerCase();
            if (d.cls === "Operator") {
                target = d; synthType = "operator"; break;
            }
            if (d.cls === "PluginDevice" && lo.indexOf("dexed") !== -1) {
                target = d; synthType = "dexed"; break;
            }
            if (d.cls === "PluginDevice" && lo.indexOf("synth1") !== -1) {
                target = d; synthType = "synth1"; break;
            }
            if (d.cls === "MxDeviceInstrument" && lo.indexOf("vital") !== -1) {
                target = d; synthType = "vital_host"; break;
            }
            if (d.cls === "MxDeviceInstrument") {
                for (var ui = 0; ui < UJAM_IDS.length; ui++) {
                    if (lo.indexOf(UJAM_IDS[ui].toLowerCase()) !== -1) {
                        target = d; synthType = "ujam_host"; ujamInstId = UJAM_IDS[ui]; break;
                    }
                }
                if (target) break;
            }
            if (d.cls === "PluginDevice" && lo.indexOf("surge") !== -1) {
                target = d; synthType = "surge"; break;
            }
        }
        // Priority 2: Any other Ableton native synth or VST PluginDevice (skipping M4L devices)
        if (!target) {
            for (var j = 0; j < devs.length; j++) {
                var d2 = devs[j];
                if (
                    d2.cls === "PluginDevice" ||
                    d2.cls === "InstrumentVector" ||
                    d2.cls === "Drift" ||
                    d2.cls === "UltraAnalog" ||
                    d2.cls === "LoungeLizard" ||
                    d2.cls === "MultiSampler" ||
                    d2.cls === "OriginalSimpler"
                ) {
                    target = d2;
                    synthType = "generic";
                    break;
                }
            }
        }

        if (!target) {
            setStatus("Waiting for synth...");
            return false;
        }
        synthName = target.name || target.cls;

        if (synthType === "surge") {
            setStatus("Surge XT (OSC :53280 AEG/FEG)");
            post("[AttackOverride] Linked Surge XT via OSC :53280\n");
            return true;
        }
        if (synthType === "vital_host") {
            setStatus("Vital Host (Env 1 + Env 2)");
            post("[AttackOverride] Linked Vital Host via tn_vital_param\n");
            return true;
        }
        if (synthType === "ujam_host") {
            setStatus("UJAM " + ujamInstId + " (Onset Swell)");
            post("[AttackOverride] Linked UJAM " + ujamInstId + " via tn_ujam_attack\n");
            return true;
        }

        // Index all parameters of target device by lowercase name
        var pIds = target.api.get("parameters");
        var byName = {};
        var allP = [];
        for (var p = 0; p < pIds.length; p += 2) {
            var pid = pIds[p + 1];
            var pa = new LiveAPI("id " + pid);
            var nm = String(pa.get("name") || "");
            var entry = {
                api: pa,
                name: nm,
                low: nm.toLowerCase(),
                min: Number(pa.get("min")),
                max: Number(pa.get("max")),
                enabled: Number(pa.get("is_enabled")) !== 0,
            };
            allP.push(entry);
            if (!(entry.low in byName)) byName[entry.low] = entry;
        }

        if (synthType === "operator") {
            if (byName["algorithm"]) algParam = byName["algorithm"].api;
            var oscs = ["A", "B", "C", "D"];
            for (var oi = 0; oi < oscs.length; oi++) {
                var L = oscs[oi];
                var lp = L.toLowerCase();
                addTracked("att_" + L, byName[lp + "e attack"]);
                addTracked("dec_" + L, byName[lp + "e decay"]);
                addTracked("sus_" + L, byName[lp + "e sustain"]);
                addTracked("ini_" + L, byName[lp + "e init"]);
            }
            addTracked("f_att", byName["fe attack"]);
            addTracked("f_dec", byName["fe decay"]);
            addTracked("f_sus", byName["fe sustain"]);
            setStatus("Operator (FM carrier-aware v2)");
            post("[AttackOverride] Linked Operator (FM carrier-aware v2)\n");
            return true;
        }

        if (synthType === "dexed") {
            if (byName["algorithm"]) algParam = byName["algorithm"].api;
            var foundOps = 0;
            for (var op = 1; op <= 6; op++) {
                var r1 = byName["op" + op + " eg rate1"];
                if (r1) {
                    foundOps++;
                    addTracked("r1_" + op, r1);
                    addTracked("l1_" + op, byName["op" + op + " eg level1"]);
                    addTracked("r2_" + op, byName["op" + op + " eg rate2"]);
                    addTracked("l2_" + op, byName["op" + op + " eg level2"]);
                    addTracked("r3_" + op, byName["op" + op + " eg rate3"]);
                    addTracked("l3_" + op, byName["op" + op + " eg level3"]);
                    addTracked("l4_" + op, byName["op" + op + " eg level4"]);
                }
            }
            if (foundOps === 0) {
                setStatus("Dexed: use Dexed (Tone Mapper Ready).adg");
            } else {
                setStatus("Dexed (" + foundOps + " OPs, DX7 v2)");
            }
            post("[AttackOverride] Linked Dexed (" + foundOps + " OPs, v2)\n");
            return true;
        }

        if (synthType === "synth1") {
            addTracked("a_att", byName["amp attack"]);
            addTracked("a_dec", byName["amp decay"]);
            addTracked("a_sus", byName["amp sustain"]);
            addTracked("f_att", byName["filter attack"]);
            addTracked("f_dec", byName["filter decay"]);
            addTracked("f_sus", byName["filter sustain"]);
            if (!tracked["a_att"]) {
                setStatus("Synth1: use Synth1 (Tone Mapper Ready).adg");
            } else {
                setStatus("Synth1 (Amp + Filter v2)");
            }
            return true;
        }

        // Generic auto-heuristic discovery (Vital, Drift, Wavetable, Analog, any VST!)
        var aAtt = null, aDec = null, aSus = null, fAtt = null;
        for (var g = 0; g < allP.length; g++) {
            var e = allP[g];
            var n = e.low;
            if (!aAtt && (n === "env 1 attack" || n === "amp attack" || n === "aeg attack" || n === "amp env attack" || n === "volume attack" || n === "a attack" || n === "ve attack")) {
                aAtt = e;
            }
            if (!aDec && (n === "env 1 decay" || n === "amp decay" || n === "aeg decay" || n === "amp env decay" || n === "volume decay" || n === "ve decay")) {
                aDec = e;
            }
            if (!aSus && (n === "env 1 sustain" || n === "amp sustain" || n === "aeg sustain" || n === "amp env sustain" || n === "volume sustain" || n === "ve sustain")) {
                aSus = e;
            }
            if (!fAtt && (n === "filter attack" || n === "feg attack" || n === "env 2 attack" || n === "filt env attack" || n === "fe attack")) {
                fAtt = e;
            }
        }
        // Broader fallback if exact names didn't match
        if (!aAtt) {
            for (var g2 = 0; g2 < allP.length; g2++) {
                var e2 = allP[g2];
                var n2 = e2.low;
                if (n2.indexOf("attack") !== -1 && n2.indexOf("filter") === -1 && n2.indexOf("feg") === -1 && n2.indexOf("pitch") === -1 && n2.indexOf("lfo") === -1 && n2.indexOf("mod") === -1) {
                    aAtt = e2; break;
                }
            }
        }
        if (!aSus) {
            for (var g3 = 0; g3 < allP.length; g3++) {
                var e3 = allP[g3];
                var n3 = e3.low;
                if (n3.indexOf("sustain") !== -1 && n3.indexOf("filter") === -1 && n3.indexOf("feg") === -1 && n3.indexOf("pedal") === -1) {
                    aSus = e3; break;
                }
            }
        }
        if (!aDec) {
            for (var g4 = 0; g4 < allP.length; g4++) {
                var e4 = allP[g4];
                var n4 = e4.low;
                if (n4.indexOf("decay") !== -1 && n4.indexOf("filter") === -1 && n4.indexOf("feg") === -1 && n4.indexOf("pitch") === -1) {
                    aDec = e4; break;
                }
            }
        }
        addTracked("a_att", aAtt);
        addTracked("a_dec", aDec);
        addTracked("a_sus", aSus);
        addTracked("f_att", fAtt);

        if (aAtt) {
            setStatus(synthName + " -> " + aAtt.name + (fAtt ? " + " + fAtt.name : ""));
        } else {
            setStatus(synthName + ": no exposed Attack param");
        }
        return true;
    } catch (e) {
        return false;
    }
}

// Detect external preset switches (e.g. Tone Mapper or manual preset click)
function pollBaseline() {
    if (synthType === "none" || synthType === "surge" || synthType === "vital_host") return;

    var extChanged = false;
    if (algParam) {
        try {
            var av = Number(algParam.get("value"));
            if (lastAlgVal >= 0 && Math.abs(av - lastAlgVal) > 1e-4) {
                extChanged = true;
            }
            lastAlgVal = av;
        } catch (e) {}
    }

    for (var k in tracked) {
        if (!tracked.hasOwnProperty(k)) continue;
        var t = tracked[k];
        if (!t.enabled) continue;
        try {
            var cur = Number(t.api.get("value"));
            if (bypassActive || t.lastWritten === null) {
                // In bypass mode, always keep baseline fresh with the live preset
                t.baseVal = cur;
            } else if (Math.abs(cur - t.lastWritten) > 0.008) {
                // Something external (Tone Mapper or user) changed this parameter!
                t.baseVal = cur;
                t.lastWritten = null;
                extChanged = true;
            }
        } catch (e) {}
    }

    if (extChanged && !bypassActive) {
        // Snapshot ALL remaining tracked params from the newly loaded preset, then re-apply override
        for (var k2 in tracked) {
            if (!tracked.hasOwnProperty(k2)) continue;
            var t2 = tracked[k2];
            if (t2.lastWritten !== null) {
                try {
                    var c2 = Number(t2.api.get("value"));
                    if (Math.abs(c2 - t2.lastWritten) > 0.002) {
                        t2.baseVal = c2;
                    }
                } catch (e) {}
                t2.lastWritten = null;
            }
        }
        applyOverride();
    }
}

function applyOverride() {
    if (dialRaw >= PRESET_THRESH) {
        bypassActive = true;
        setReadout("PRESET");
        restoreAllTracked();
        return;
    }

    bypassActive = false;
    var ms = dialToMs(dialRaw);
    setReadout(formatMs(ms));

    if (synthType === "none") {
        scanTrack();
        if (synthType === "none") return;
    }

    // Pad Assist intensity (0.0 for <= 250ms, ramps smoothly 0..1 from 250ms to 4000ms)
    var padAmt = 0.0;
    if (padAssistOn && ms > PAD_ASSIST_START_MS) {
        padAmt = clamp(
            (Math.log(ms / PAD_ASSIST_START_MS) / Math.LN10) /
            (Math.log(MAX_MS / PAD_ASSIST_START_MS) / Math.LN10),
            0.0, 1.0
        );
    }
    var filtMs = Math.max(MIN_MS, ms * 0.6);

    if (synthType === "operator") {
        var algIdx = 0;
        if (algParam) {
            try { algIdx = clamp(Math.round(Number(algParam.get("value"))), 0, 10); } catch (e) {}
            lastAlgVal = algIdx;
        }
        var carriers = OPERATOR_CARRIERS[algIdx] || ["A"];
        var carrierSet = {};
        for (var ci = 0; ci < carriers.length; ci++) carrierSet[carriers[ci]] = true;

        var attNorm = msToOperatorNorm(ms);
        var allOsc = ["A", "B", "C", "D"];
        for (var oi = 0; oi < allOsc.length; oi++) {
            var L = allOsc[oi];
            if (carrierSet[L]) {
                writeParam("att_" + L, attNorm);
                if (padAmt > 0.01) {
                    if (tracked["ini_" + L]) writeParam("ini_" + L, 0.0);
                    var tSus = tracked["sus_" + L];
                    if (tSus) writeParam("sus_" + L, tSus.baseVal + padAmt * Math.max(0.0, 0.88 - tSus.baseVal));
                    var tDec = tracked["dec_" + L];
                    if (tDec) writeParam("dec_" + L, tDec.baseVal + padAmt * Math.max(0.0, 0.70 - tDec.baseVal));
                } else {
                    var crKeys = ["ini_" + L, "sus_" + L, "dec_" + L];
                    for (var cr = 0; cr < crKeys.length; cr++) {
                        if (tracked[crKeys[cr]] && tracked[crKeys[cr]].lastWritten !== null) {
                            writeParam(crKeys[cr], tracked[crKeys[cr]].baseVal);
                            tracked[crKeys[cr]].lastWritten = null;
                        }
                    }
                }
            } else {
                // Non-carrier modulator: on fast side (<35ms), speed up slow modulators so pads snap crisply!
                var mAtt = tracked["att_" + L];
                if (ms < 35.0 && mAtt && mAtt.baseVal > attNorm) {
                    writeParam("att_" + L, attNorm);
                } else if (mAtt && mAtt.lastWritten !== null) {
                    writeParam("att_" + L, mAtt.baseVal);
                    mAtt.lastWritten = null;
                }
                var mRest = ["ini_" + L, "sus_" + L, "dec_" + L];
                for (var kk = 0; kk < mRest.length; kk++) {
                    var tm = tracked[mRest[kk]];
                    if (tm && tm.lastWritten !== null) {
                        writeParam(mRest[kk], tm.baseVal);
                        tm.lastWritten = null;
                    }
                }
            }
        }
        if (trackFilterOn && tracked["f_att"]) {
            writeParam("f_att", msToOperatorNorm(filtMs));
        } else if (tracked["f_att"] && tracked["f_att"].lastWritten !== null) {
            writeParam("f_att", tracked["f_att"].baseVal);
            tracked["f_att"].lastWritten = null;
        }
        // Filter-Closed Pluck Fix on Operator
        if (padAmt > 0.01) {
            if (tracked["f_sus"]) writeParam("f_sus", tracked["f_sus"].baseVal + padAmt * Math.max(0.0, 0.65 - tracked["f_sus"].baseVal));
            if (tracked["f_dec"]) writeParam("f_dec", tracked["f_dec"].baseVal + padAmt * Math.max(0.0, 0.68 - tracked["f_dec"].baseVal));
        } else {
            for (var fk = 0; fk < 2; fk++) {
                var fnm = fk === 0 ? "f_sus" : "f_dec";
                if (tracked[fnm] && tracked[fnm].lastWritten !== null) {
                    writeParam(fnm, tracked[fnm].baseVal);
                    tracked[fnm].lastWritten = null;
                }
            }
        }
        return;
    }

    if (synthType === "dexed") {
        var dxAlg = 0;
        if (algParam) {
            try {
                var rawA = Number(algParam.get("value"));
                dxAlg = clamp(Math.round(rawA * 31.0), 0, 31);
                lastAlgVal = rawA;
            } catch (e) {}
        }
        var dxCarriers = DX7_CARRIERS[dxAlg] || [1];
        var dxSet = {};
        for (var di = 0; di < dxCarriers.length; di++) dxSet[dxCarriers[di]] = true;

        var r1Norm = msToDexedRate1Norm(ms);
        // DX7 0..99 levels are exponential (~0.75dB/step): use fast knee so plucks reach audible -10dB quickly
        var dxLvlLift = padAmt > 0.01 ? Math.pow(padAmt, 0.35) : 0.0;
        for (var op = 1; op <= 6; op++) {
            if (dxSet[op]) {
                writeParam("r1_" + op, r1Norm);
                if (padAmt > 0.01) {
                    if (tracked["l4_" + op]) writeParam("l4_" + op, 0.0);
                    var tl1 = tracked["l1_" + op];
                    var tl2 = tracked["l2_" + op];
                    var tl3 = tracked["l3_" + op];
                    if (tl1) writeParam("l1_" + op, tl1.baseVal + dxLvlLift * Math.max(0.0, 0.96 - tl1.baseVal));
                    if (tl2) writeParam("l2_" + op, tl2.baseVal + dxLvlLift * Math.max(0.0, 0.93 - tl2.baseVal));
                    if (tl3) writeParam("l3_" + op, tl3.baseVal + dxLvlLift * Math.max(0.0, 0.91 - tl3.baseVal));
                } else {
                    var rkeys = ["l1_" + op, "l2_" + op, "l3_" + op, "l4_" + op, "r2_" + op, "r3_" + op];
                    for (var rk = 0; rk < rkeys.length; rk++) {
                        var tr = tracked[rkeys[rk]];
                        if (tr && tr.lastWritten !== null) {
                            writeParam(rkeys[rk], tr.baseVal);
                            tr.lastWritten = null;
                        }
                    }
                }
            } else {
                // Modulator intelligence:
                // 1) Fast side (<35ms): speed up slow modulators so FM pads snap cleanly
                // 2) Slow-pad side: preserve percussive modulator decay so FM harmonics stay rich during carrier swell
                var mr1 = tracked["r1_" + op];
                if (ms < 35.0 && mr1 && mr1.baseVal < r1Norm) {
                    writeParam("r1_" + op, r1Norm);
                } else if (mr1 && mr1.lastWritten !== null) {
                    writeParam("r1_" + op, mr1.baseVal);
                    mr1.lastWritten = null;
                }
                if (padAmt > 0.05) {
                    var mr2 = tracked["r2_" + op], mr3 = tracked["r3_" + op];
                    var ml2 = tracked["l2_" + op], ml3 = tracked["l3_" + op];
                    if (mr2 && mr2.baseVal > 0.42) writeParam("r2_" + op, mr2.baseVal - padAmt * 0.55 * (mr2.baseVal - 0.34));
                    if (mr3 && mr3.baseVal > 0.42) writeParam("r3_" + op, mr3.baseVal - padAmt * 0.55 * (mr3.baseVal - 0.34));
                    if (ml2 && ml2.baseVal < 0.80) writeParam("l2_" + op, ml2.baseVal + dxLvlLift * 0.45 * (0.80 - ml2.baseVal));
                    if (ml3 && ml3.baseVal < 0.80) writeParam("l3_" + op, ml3.baseVal + dxLvlLift * 0.45 * (0.80 - ml3.baseVal));
                } else {
                    var mkeys = ["r2_" + op, "r3_" + op, "l1_" + op, "l2_" + op, "l3_" + op, "l4_" + op];
                    for (var mk = 0; mk < mkeys.length; mk++) {
                        var tm2 = tracked[mkeys[mk]];
                        if (tm2 && tm2.lastWritten !== null) {
                            writeParam(mkeys[mk], tm2.baseVal);
                            tm2.lastWritten = null;
                        }
                    }
                }
            }
        }
        return;
    }

    if (synthType === "surge") {
        var sn = msToSurgeNorm(ms);
        outlet(2, "/param/a/aeg/attack", sn);
        outlet(2, "/param/b/aeg/attack", sn);
        outlet(2, "/param/a/aeg/attack_shape", 0.5);
        outlet(2, "/param/b/aeg/attack_shape", 0.5);
        if (padAmt > 0.01) {
            var wantSusS = 0.40 + padAmt * 0.48;
            var wantDecS = 0.58 + padAmt * 0.24;
            outlet(2, "/param/a/aeg/sustain", wantSusS);
            outlet(2, "/param/b/aeg/sustain", wantSusS);
            outlet(2, "/param/a/aeg/decay", wantDecS);
            outlet(2, "/param/b/aeg/decay", wantDecS);
            // Filter-Closed Pluck Fix on Surge XT
            outlet(2, "/param/a/feg/sustain", 0.35 + padAmt * 0.35);
            outlet(2, "/param/b/feg/sustain", 0.35 + padAmt * 0.35);
            outlet(2, "/param/a/feg/decay", 0.55 + padAmt * 0.25);
            outlet(2, "/param/b/feg/decay", 0.55 + padAmt * 0.25);
        }
        if (trackFilterOn) {
            var sfn = msToSurgeNorm(filtMs);
            outlet(2, "/param/a/feg/attack", sfn);
            outlet(2, "/param/b/feg/attack", sfn);
        }
        return;
    }

    if (synthType === "vital_host") {
        // Vital VST2 1-based [vst~] params:
        // 49=Env1 Att, 50=Env1 Att Power, 51=Env1 Dec, 55=Env1 Sus, 56=Env2 Att, 58=Env2 Dec, 62=Env2 Sus
        outlet(3, 49, msToVitalNorm(ms));
        outlet(3, 50, 0.5); // linear attack power so curved plucks don't snap or mute!
        if (padAmt > 0.01) {
            outlet(3, 55, 0.40 + padAmt * 0.48);
            outlet(3, 51, 0.44 + padAmt * 0.26);
            outlet(3, 62, 0.35 + padAmt * 0.35);
            outlet(3, 58, 0.42 + padAmt * 0.25);
        }
        if (trackFilterOn) {
            outlet(3, 56, msToVitalNorm(filtMs));
        }
        return;
    }

    if (synthType === "ujam_host" && ujamInstId) {
        outlet(5, ujamInstId, ms);
        return;
    }

    // Synth1 & Generic subtractive synths
    var aAtt = tracked["a_att"];
    if (aAtt) {
        var valAtt = (synthType === "synth1")
            ? msToSynth1Norm(ms)
            : msToGenericNorm(ms, aAtt.min, aAtt.max);
        writeParam("a_att", valAtt);
    }
    if (padAmt > 0.01) {
        var aSus = tracked["a_sus"];
        if (aSus) {
            var targetSus = aSus.min + 0.85 * (aSus.max - aSus.min);
            writeParam("a_sus", aSus.baseVal + padAmt * Math.max(0.0, targetSus - aSus.baseVal));
        }
        var aDec = tracked["a_dec"];
        if (aDec) {
            var targetDec = aDec.min + 0.72 * (aDec.max - aDec.min);
            writeParam("a_dec", aDec.baseVal + padAmt * Math.max(0.0, targetDec - aDec.baseVal));
        }
        // Filter-Closed Pluck Fix on Synth1 / subtractive synths
        var fSus = tracked["f_sus"];
        if (fSus) {
            var tgtFS = fSus.min + 0.65 * (fSus.max - fSus.min);
            writeParam("f_sus", fSus.baseVal + padAmt * Math.max(0.0, tgtFS - fSus.baseVal));
        }
        var fDec = tracked["f_dec"];
        if (fDec) {
            var tgtFD = fDec.min + 0.68 * (fDec.max - fDec.min);
            writeParam("f_dec", fDec.baseVal + padAmt * Math.max(0.0, tgtFD - fDec.baseVal));
        }
    } else {
        var rSub = ["a_sus", "a_dec", "f_sus", "f_dec"];
        for (var rs = 0; rs < rSub.length; rs++) {
            var ts = tracked[rSub[rs]];
            if (ts && ts.lastWritten !== null) {
                writeParam(rSub[rs], ts.baseVal);
                ts.lastWritten = null;
            }
        }
    }
    if (trackFilterOn && tracked["f_att"]) {
        var fAtt = tracked["f_att"];
        var valFilt = (synthType === "synth1")
            ? msToSynth1Norm(filtMs)
            : msToGenericNorm(filtMs, fAtt.min, fAtt.max);
        writeParam("f_att", valFilt);
    } else if (tracked["f_att"] && tracked["f_att"].lastWritten !== null) {
        writeParam("f_att", tracked["f_att"].baseVal);
        tracked["f_att"].lastWritten = null;
    }
}

// --- Message handlers ---
function attack(v) {
    dialRaw = clamp(Number(v), 0.0, 127.0);
    applyOverride();
}

function padassist(v) {
    padAssistOn = Number(v) ? 1 : 0;
    if (!bypassActive) applyOverride();
}

function trackfilter(v) {
    trackFilterOn = Number(v) ? 1 : 0;
    if (!bypassActive) applyOverride();
}

function surgepatch(path) {
    lastSurgePatch = String(path || "");
    if (synthType === "surge" && !bypassActive) {
        // Re-apply attack override shortly after Surge XT finishes loading the new .fxp patch
        if (surgeDelayTask) surgeDelayTask.cancel();
        surgeDelayTask = new Task(function () {
            applyOverride();
        }, this);
        surgeDelayTask.schedule(140);
    }
}

function vitalpatch(path) {
    var p = String(path || "");
    if (p === lastVitalPatch && bypassActive) return; // avoid loop when PRESET restore triggers reload
    lastVitalPatch = p;
    if (synthType === "vital_host" && !bypassActive) {
        if (vitalDelayTask) vitalDelayTask.cancel();
        vitalDelayTask = new Task(function () {
            applyOverride();
        }, this);
        vitalDelayTask.schedule(110);
    }
}

function oscin(addr, val) {
    if (bypassActive && typeof addr === "string" && addr.indexOf("/param/") === 0) {
        surgeOscBase[addr] = Number(val);
    }
}

function refresh() {
    restoreAllTracked();
    scanTrack();
    applyOverride();
}

function startupRetry() {
    if (scanTrack()) {
        if (retryTask) {
            retryTask.cancel();
            retryTask = null;
        }
        applyOverride();
        if (!watchTask) {
            watchTask = new Task(pollBaseline, this);
            watchTask.interval = 250;
            watchTask.repeat();
        }
        return;
    }
    retryCount++;
    if (retryCount >= 15 && retryTask) {
        retryTask.cancel();
        retryTask = null;
        setStatus("Click Refresh to link synth");
    }
}

function init() {
    setReadout(dialRaw >= PRESET_THRESH ? "PRESET" : formatMs(dialToMs(dialRaw)));
    retryCount = 0;
    if (retryTask) retryTask.cancel();
    retryTask = new Task(startupRetry, this);
    retryTask.interval = 400;
    retryTask.repeat(16);
}

function loadbang() {
    init();
}
