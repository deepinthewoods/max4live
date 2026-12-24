// tone-dial-follower.js — Hardware dial follower for Tone Mapper, Attack Override & UJAM Macro Morpher.
// Sits on the "control" track alongside [TN] Dial Follower (without modifying max4live!).
// Watches 9 control-track dials: M7, M8, B7, B8, T7 (2T7), T6, M6, B6:
//   M7  -> [TN] Tone Mapper -> D1
//   M8  -> [TN] Tone Mapper -> D2
//   T7  -> [TN] Attack Override -> Attack  (2T7 also aliased)
//   On tracks WITH [TN] UJAM Macro Morpher (2D Tone Map + 5-Knob UJAM setup):
//     B7 -> K1, B8 -> K2, T6 -> K3, M6 -> K4, B6 -> K5
//     (If Tone Mapper is switched back to a 4D mode [Mode < 4], B7/B8 drive D3/D4 & T6/M6/B6 drive K1/K2/K3!)
//   On standard 4D tracks (Operator, Synth1, Dexed, Surge XT, Vital):
//     B7 -> [TN] Tone Mapper -> D3
//     B8 -> [TN] Tone Mapper -> D4
autowatch = 1;
inlets = 1;
outlets = 2;
// outlet 0: dials found ("set ...")
// outlet 1: active track status ("set ...")

var WATCH_NAMES = {
    "M7": 1, "M8": 1, "B7": 1, "B8": 1,
    "T7": 1, "2T7": 1,
    "T6": 1, "M6": 1, "B6": 1,
};

var SETTLE_MS = 1800;
var STALL_MS = 1000;

var api = null;
var trackObs = null;
var dialObs = [];
var targets = {};
var pending = {};
var foundIds = {}; // temp map during scan: { tm_d1..d4, tm_mode, ao_att, um_k1..k5 }
var lastResolve = 0;
var ready = false;
var settleAt = 0;

var startTask = new Task(start, this);
var resolveTask = new Task(resolve, this);
var flushTask = new Task(flush, this);
var settleTask = new Task(settle, this);

function num(v) { return parseFloat(v instanceof Array ? v[v.length - 1] : v) || 0; }
function str(v) { return String(v instanceof Array ? v[0] : v).replace(/"/g, ""); }
function go(path) { api.path = path; return parseInt(api.id, 10) || 0; }
function showDials(t) { outlet(0, "set", String(t)); }
function showStatus(t) { outlet(1, "set", String(t)); }

function bang() { startTask.schedule(400); }
function init() { startTask.schedule(400); }
function loadbang() { startTask.schedule(400); }

function start() {
    if (trackObs) return;
    api = new LiveAPI();
    if (!go("this_device")) { startTask.schedule(400); return; }
    var m = /^(live_set tracks \d+) /.exec(str(api.unquotedpath) + " ");
    if (!m) { showStatus("Put on control track"); return; }
    ready = false;
    watchDials(m[1]);
    trackObs = new LiveAPI(function (a) {
        if (a[0] === "selected_track") {
            if (!ready) armSettle();
            resolveTask.schedule(30);
        }
    }, "live_set view");
    trackObs.property = "selected_track";
    armSettle();
    resolveTask.schedule(30);
}

startTask.schedule(300);

function armSettle() {
    settleAt = new Date().getTime();
    settleTask.cancel();
    settleTask.schedule(SETTLE_MS);
}

function settle() {
    var elapsed = new Date().getTime() - settleAt;
    if (elapsed > SETTLE_MS + STALL_MS) { armSettle(); return; }
    ready = true;
    resolve();
}

function watchDials(track) {
    go(track);
    var count = num(api.getcount("devices"));
    var n = 0;
    for (var i = 0; i < count; i++) {
        if (!go(track + " devices " + i)) continue;
        var name = str(api.get("name")).trim();
        if (WATCH_NAMES.hasOwnProperty(name)) {
            var id = findParam(track + " devices " + i, "Input");
            if (id) {
                dialObs.push(watchOne(name, id));
                n++;
            }
        }
    }
    showDials(n + "/9 dials (Col 6 + M7/8,B7/8,T7)");
    return n;
}

function watchOne(name, id) {
    var last = null;
    var o = new LiveAPI(function (a) {
        if (a[0] !== "value") return;
        var v = num(a[1]);
        if (last === null) { last = v; return; }
        if (Math.abs(v - last) < 1e-6) return;
        last = v;
        if (!ready) { armSettle(); return; }
        pending[name] = v / 127.0;
        flushTask.schedule(10);
    }, "id " + id);
    o.property = "value";
    return o;
}

function findParam(device, pName) {
    go(device);
    var count = num(api.getcount("parameters"));
    for (var i = 0; i < count; i++) {
        var id = go(device + " parameters " + i);
        if (id && str(api.get("name")) === pName) return id;
    }
    return 0;
}

function resolve() {
    targets = {};
    foundIds = {};
    lastResolve = new Date().getTime();
    if (!go("live_set view selected_track")) return;
    var track = str(api.unquotedpath);
    var tName = str(api.get("name"));
    if (tName.toLowerCase() !== "control") {
        scan(track, 0);
    }

    // Core Tone Mapper D1/D2 & Attack Override
    if (foundIds.tm_d1) targets["M7"] = foundIds.tm_d1;
    if (foundIds.tm_d2) targets["M8"] = foundIds.tm_d2;
    if (foundIds.ao_att) {
        targets["T7"] = foundIds.ao_att;
        targets["2T7"] = foundIds.ao_att;
    }

    var hasMorpher = Boolean(foundIds.um_k1);
    var tmIs2D = true;
    if (foundIds.tm_mode && alive(foundIds.tm_mode)) {
        tmIs2D = (Math.round(num(api.get("value"))) >= 4);
    }

    var tag = "";
    if (hasMorpher && (!foundIds.tm_d3 || tmIs2D)) {
        // 2D Tone Map (M7/M8) + 5-Knob UJAM Macro Morpher (B7,B8,T6,M6,B6 -> K1..K5)
        if (foundIds.um_k1) targets["B7"] = foundIds.um_k1;
        if (foundIds.um_k2) targets["B8"] = foundIds.um_k2;
        if (foundIds.um_k3) targets["T6"] = foundIds.um_k3;
        if (foundIds.um_k4) targets["M6"] = foundIds.um_k4;
        if (foundIds.um_k5) targets["B6"] = foundIds.um_k5;
        tag = "2D + 5-Knob UJAM";
    } else if (hasMorpher) {
        // 4D Tone Map (M7/M8/B7/B8) + 3-Knob UJAM Morpher on Col 6 (T6/M6/B6 -> K1..K3)
        if (foundIds.tm_d3) targets["B7"] = foundIds.tm_d3;
        if (foundIds.tm_d4) targets["B8"] = foundIds.tm_d4;
        if (foundIds.um_k1) targets["T6"] = foundIds.um_k1;
        if (foundIds.um_k2) targets["M6"] = foundIds.um_k2;
        if (foundIds.um_k3) targets["B6"] = foundIds.um_k3;
        tag = "4D + 3-Knob UJAM";
    } else {
        // Standard 4D Tone Map track (Operator, Synth1, Dexed, Surge XT, Vital)
        if (foundIds.tm_d3) targets["B7"] = foundIds.tm_d3;
        if (foundIds.tm_d4) targets["B8"] = foundIds.tm_d4;
        tag = "4D Tone + Att";
    }

    var n = 0;
    for (var k in targets) {
        if (k !== "2T7" && targets[k]) n++;
    }
    showStatus(tName + ": " + (n ? n + " active (" + tag + ")" : "no Tone / UJAM"));
}

function scan(parent, depth) {
    go(parent);
    var count = num(api.getcount("devices"));
    for (var i = 0; i < count; i++) {
        var dev = parent + " devices " + i;
        if (!go(dev)) continue;
        var dName = str(api.get("name"));
        var rack = num(api.get("can_have_chains")) === 1;

        if (dName.indexOf("Tone Mapper") >= 0) {
            if (!foundIds.tm_d1) foundIds.tm_d1 = findParam(dev, "D1");
            if (!foundIds.tm_d2) foundIds.tm_d2 = findParam(dev, "D2");
            if (!foundIds.tm_d3) foundIds.tm_d3 = findParam(dev, "D3");
            if (!foundIds.tm_d4) foundIds.tm_d4 = findParam(dev, "D4");
            if (!foundIds.tm_mode) foundIds.tm_mode = findParam(dev, "Mode");
        }
        if (dName.indexOf("Attack Override") >= 0) {
            if (!foundIds.ao_att) foundIds.ao_att = findParam(dev, "Attack");
        }
        if (dName.indexOf("UJAM Macro Morpher") >= 0) {
            if (!foundIds.um_k1) foundIds.um_k1 = findParam(dev, "K1");
            if (!foundIds.um_k2) foundIds.um_k2 = findParam(dev, "K2");
            if (!foundIds.um_k3) foundIds.um_k3 = findParam(dev, "K3");
            if (!foundIds.um_k4) foundIds.um_k4 = findParam(dev, "K4");
            if (!foundIds.um_k5) foundIds.um_k5 = findParam(dev, "K5");
        }
        if (rack && depth < 2) {
            go(dev);
            var chains = num(api.getcount("chains"));
            if (chains > 0 && chains <= 4) scan(dev + " chains 0", depth + 1);
        }
    }
}

function alive(id) {
    api.id = id;
    return (parseInt(api.id, 10) || 0) !== 0;
}

function flush() {
    var todo = pending;
    pending = {};
    // Re-check Mode if user toggled 2D/4D on the same track
    if (new Date().getTime() - lastResolve >= 1200) resolve();
    for (var k in todo) {
        if (!WATCH_NAMES[k]) continue;
        if (!targets[k] || !alive(targets[k])) {
            if (new Date().getTime() - lastResolve >= 400) resolve();
        }
        var id = targets[k];
        if (!id || !alive(id)) continue;
        var lo = num(api.get("min"));
        var hi = num(api.get("max"));
        var v = lo + todo[k] * (hi - lo);
        if (num(api.get("is_quantized")) === 1) v = Math.round(v);
        if (Math.abs(v - num(api.get("value"))) > 1e-5) {
            api.set("value", v);
        }
    }
}

function refresh() {
    resolve();
}

function notifydeleted() {
    startTask.cancel();
    resolveTask.cancel();
    flushTask.cancel();
    settleTask.cancel();
    if (trackObs) trackObs.property = "";
    for (var i = 0; i < dialObs.length; i++) dialObs[i].property = "";
}
