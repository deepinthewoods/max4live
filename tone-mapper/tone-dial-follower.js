// tone-dial-follower.js — Standalone hardware dial follower for Tone Mapper & Attack Override.
// Sits on the "control" track alongside [TN] Dial Follower (without modifying max4live!).
// Watches M7, M8, B7, B8, T7 (and 2T7) on the control track and routes them to the selected track:
//   M7  -> [TN] Tone Mapper -> D1
//   M8  -> [TN] Tone Mapper -> D2
//   B7  -> [TN] Tone Mapper -> D3
//   B8  -> [TN] Tone Mapper -> D4
//   T7  -> [TN] Attack Override -> Attack  (2T7 also aliased)
autowatch = 1;
inlets = 1;
outlets = 2;
// outlet 0: dials found ("set ...")
// outlet 1: active track status ("set ...")

var LAYOUT = {
    "M7":  ["Tone Mapper", "D1"],
    "M8":  ["Tone Mapper", "D2"],
    "B7":  ["Tone Mapper", "D3"],
    "B8":  ["Tone Mapper", "D4"],
    "T7":  ["Attack Override", "Attack"],
    "2T7": ["Attack Override", "Attack"],
};

var SETTLE_MS = 1800;
var STALL_MS = 1000;

var api = null;
var trackObs = null;
var dialObs = [];
var targets = {};
var pending = {};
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
    var n = watchDials(m[1]);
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
        if (LAYOUT.hasOwnProperty(name)) {
            var id = findParam(track + " devices " + i, "Input");
            if (id) {
                dialObs.push(watchOne(name, id));
                n++;
            }
        }
    }
    showDials(n + "/6 dials (M7,M8,B7,B8,T7,2T7)");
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
    lastResolve = new Date().getTime();
    if (!go("live_set view selected_track")) return;
    var track = str(api.unquotedpath);
    var tName = str(api.get("name"));
    if (tName.toLowerCase() !== "control") {
        scan(track, 0);
    }
    var n = 0;
    for (var k in LAYOUT) {
        if (targets[k]) n++;
    }
    showStatus(tName + ": " + (n ? n + "/5 active" : "no Tone Mapper / Attack"));
}

function scan(parent, depth) {
    go(parent);
    var count = num(api.getcount("devices"));
    for (var i = 0; i < count; i++) {
        var dev = parent + " devices " + i;
        if (!go(dev)) continue;
        var dName = str(api.get("name"));
        var rack = num(api.get("can_have_chains")) === 1;
        for (var k in LAYOUT) {
            if (targets[k]) continue;
            var want = LAYOUT[k];
            if (dName.indexOf(want[0]) >= 0) {
                var id = findParam(dev, want[1]);
                if (id) targets[k] = id;
            }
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
    for (var k in todo) {
        if (!LAYOUT[k]) continue;
        if (!targets[k] || !alive(targets[k])) {
            if (new Date().getTime() - lastResolve >= 500) resolve();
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
