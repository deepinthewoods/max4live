// Dial Follower: one device, on the "control" track.
// Watches the T1..B8 devices beside it and passes dial moves to the selected
// track, finding the devices there by name. Edit LAYOUT to change the dials.
autowatch = 0;
inlets = 1;
outlets = 1;

// dial: list of controls it moves, each [part of the device name, parameter name, options]
// options: nth = which one if the name repeats, flip = reversed, whole = whole numbers only,
//          offAtZero = dial position 0 turns the device off, 1..127 turns it on and spans the range
var W = { whole: 1 }, OFF0 = { offAtZero: 1 }, F_OFF0 = { flip: 1, offAtZero: 1 };
var LAYOUT = {
    T1: [["Note Dropper", "Probability", OFF0]],      // 0 = off, 1..127 = on (0..100%)
    M1: [["Note Dropper", "Coarse", W]],
    B1: [["Note Dropper", "Fine", W]],
    T2: [["Mite", "RndDrop", F_OFF0]],                // 0 = off, 1..127 = on (flipped: up = more notes)
    M2: [["Mite", "Step", { nth: 2, flip: 1 }]],      // the 2nd "Step" is the tempo-synced one (flipped)
    B2: [["Mite", "Seed Coarse", W]],
    T3: [["MOLECULAR", "CycleA", W], ["Arpeggiator", "Transp. Steps", W], ["Auto Strum", "Strum Time"]],
    T4: [["MOLECULAR", "CycleB", W], ["Arpeggiator", "Transp. Dist.", W], ["Auto Strum", "Tension"]],
    M4: [["MOLECULAR", "Fader"], ["Arpeggiator", "Gate"], ["Auto Strum", "Crescendo"]],
    B3: [["Morphling", "Morph"], ["Arpeggiator", "Style"], ["Auto Strum", "Direction"]],
    B4: [["MOLECULAR", "Loop", W], ["Arpeggiator", "Offset", W], ["Auto Strum", "Looseness"]]
};
// The rate dial picks which of these is on (only one at a time) and sets its rate.
// Position 0 turns all three off; 1..upTo spans each zone. Both rates run slow to fast.
var RATE_DIAL = "M3";
var MODES = [
    { device: "MOLECULAR", upTo: 63, rate: "Rate", flip: 1 },       // "Rate sec" is the free-running one
    { device: "Arpeggiator", upTo: 121, rate: "Synced Rate", flip: 1 },
    { device: "Auto Strum", upTo: 127 }
];

var SETTLE_MS = 2000;  // quiet time after startup before dial changes take effect
var STALL_MS = 1000;   // reschedule settle if Live blocked the main thread longer than this

var api = null, trackObs = null, dialObs = [];
var targets = {};      // dial -> list matching LAYOUT, each {id, rack} or empty
var modes = [];        // matches MODES, each {on: id, rate: id} or empty
var pending = {};      // dial -> newest value, 0..1
var lastResolve = 0;
var ready = false, settleAt = 0;
var startTask = new Task(start, this);
var resolveTask = new Task(resolve, this);
var flushTask = new Task(flush, this);
var settleTask = new Task(settle, this);

function num(v) { return parseFloat(v instanceof Array ? v[v.length - 1] : v) || 0; }
function str(v) { return String(v instanceof Array ? v[0] : v).replace(/"/g, ""); }
function go(path) { api.path = path; return parseInt(api.id, 10) || 0; }
function show(name, text) { outlet(0, name, text); }

function bang() { startTask.schedule(500); }

function start() {
    if (trackObs) return;
    api = new LiveAPI();
    if (!go("this_device")) { startTask.schedule(500); return; }
    var m = /^(live_set tracks \d+) /.exec(str(api.unquotedpath) + " ");
    if (!m) { show("status", "Put this on the control track"); return; }
    ready = false;
    var n = watchDials(m[1]);
    trackObs = new LiveAPI(function (a) {
        if (a[0] === "selected_track") {
            if (!ready) armSettle();
            resolveTask.schedule(30);
        }
    }, "live_set view");
    trackObs.property = "selected_track";
    show("dials", n + " dials found");
    armSettle();
    resolveTask.schedule(30);
}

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
    var count = num(api.getcount("devices")), n = 0;
    for (var i = 0; i < count; i++) {
        if (!go(track + " devices " + i)) continue;
        var name = str(api.get("name"));
        if (!/^[TMB][1-8]$/.test(name)) continue;
        var id = param(track + " devices " + i, "Input", 1);
        if (id) { dialObs.push(watch(name, id)); n++; }
    }
    return n;
}

function watch(name, id) {
    var last = null;
    var o = new LiveAPI(function (a) {
        if (a[0] !== "value") return;
        var v = num(a[1]);
        if (last === null) { last = v; return; }   // only reports where the dial already is
        if (Math.abs(v - last) < 1e-6) return;     // ignore duplicate reports of the same value
        last = v;
        if (!ready) { armSettle(); return; }       // still loading: record baseline, wait to settle
        pending[name] = v / 127;
        flushTask.schedule(10);                    // Live refuses changes made inside a notification
    }, "id " + id);
    o.property = "value";
    return o;
}

function param(device, name, nth) {
    go(device);
    var count = num(api.getcount("parameters"));
    for (var i = 0; i < count; i++) {
        var id = go(device + " parameters " + i);
        if (id && str(api.get("name")) === name && --nth === 0) return id;
    }
    return 0;
}

// ---- find the layout's devices on the selected track ----
function resolve() {
    var k, i, n = 0;
    targets = {}; modes = [];
    for (k in LAYOUT) targets[k] = [];
    lastResolve = new Date().getTime();
    if (!go("live_set view selected_track")) return;
    var track = str(api.unquotedpath), name = str(api.get("name"));
    if (name.toLowerCase() !== "control") scan(track, 0);
    for (k in LAYOUT) for (i = 0; i < LAYOUT[k].length; i++) if (targets[k][i]) { n++; break; }
    for (i = 0; i < MODES.length; i++) if (modes[i]) { n++; break; }
    show("status", name + ": " + (n ? n + " dials active" : "nothing to control"));
}

function scan(parent, depth) {
    go(parent);
    var count = num(api.getcount("devices"));
    for (var i = 0; i < count; i++) {
        var dev = parent + " devices " + i;
        if (!go(dev)) continue;
        var name = str(api.get("name")), rack = num(api.get("can_have_chains")) === 1, k, j, id;
        for (k in LAYOUT) for (j = 0; j < LAYOUT[k].length; j++) {
            var want = LAYOUT[k][j], opt = want[2] || {};
            if (targets[k][j] || name.indexOf(want[0]) < 0) continue;
            id = param(dev, want[1], opt.nth || 1);
            if (id) targets[k][j] = {
                id: id,
                on: opt.offAtZero ? param(dev, "Device On", 1) : 0,
                rack: want[0] === "Power Manager"
            };
        }
        for (j = 0; j < MODES.length; j++) {
            if (modes[j] || name.indexOf(MODES[j].device) < 0) continue;
            id = param(dev, "Device On", 1);
            if (id) modes[j] = { on: id, rate: MODES[j].rate ? param(dev, MODES[j].rate, 1) : 0 };
        }
        // a saved preset may wrap the whole track in a rack; skip big instrument racks
        if (rack && depth < 2) {
            go(dev);
            var chains = num(api.getcount("chains"));
            if (chains > 0 && chains <= 4) scan(dev + " chains 0", depth + 1);
        }
    }
}

// ---- pass dial moves on ----
function flush() {
    var todo = pending; pending = {};
    for (var k in todo) {
        if (k !== RATE_DIAL && !LAYOUT[k]) continue;
        if (stale(k)) {                              // devices were added or removed
            if (new Date().getTime() - lastResolve >= 500) resolve();
        }
        if (k === RATE_DIAL) pickMode(todo[k]);
        else for (var i = 0; i < LAYOUT[k].length; i++) if (targets[k] && targets[k][i]) move(targets[k][i], LAYOUT[k][i][2] || {}, todo[k]);
    }
}

function stale(k) {
    var i, list = k === RATE_DIAL ? modes : targets[k], want = k === RATE_DIAL ? MODES : LAYOUT[k];
    if (!list) return true;
    for (i = 0; i < want.length; i++) if (!list[i] || !alive(list[i].on || list[i].id)) return true;
    return false;
}

function move(t, opt, v) {
    if (opt.offAtZero && t.on) {
        var pos = Math.round(v * 127);
        if (pos <= 0) { power(t.on, 0); return; }
        v = (pos - 1) / 126;
    }
    if (!alive(t.id)) return;
    var lo = num(api.get("min")), hi = num(api.get("max"));
    var whole = opt.whole || num(api.get("is_quantized")) === 1;
    if (t.rack) {
        // look the rack up each time: it moves when devices are added or reordered
        var m = /^(.* devices )(\d+) parameters \d+$/.exec(str(api.unquotedpath));
        hi = -1;
        if (m && go(m[1] + (parseInt(m[2], 10) + 1)) && num(api.get("can_have_chains")) === 1) hi = num(api.getcount("chains")) - 1;
        if (hi < lo) return;
        whole = true;
        alive(t.id);
    }
    if (opt.flip) v = 1 - v;
    var x = lo + v * (hi - lo);
    if (whole) x = Math.round(x);
    if (x !== num(api.get("value"))) api.set("value", x);
    if (opt.offAtZero && t.on) power(t.on, 1);
}

function power(id, on) { if (alive(id) && num(api.get("value")) !== on) api.set("value", on); }

function pickMode(v) {
    var pos = Math.round(v * 127), from = 1, z = 0, i;
    if (pos <= 0) {
        var any = false;
        for (i = 0; i < MODES.length; i++) if (modes[i]) { power(modes[i].on, 0); any = true; }
        if (any) show("status", "Playing: Off");
        return;
    }
    while (z < MODES.length - 1 && pos > MODES[z].upTo) { from = MODES[z].upTo + 1; z++; }
    if (!modes[z]) return;                           // that device is not on this track: change nothing
    if (modes[z].rate) move({ id: modes[z].rate }, { flip: MODES[z].flip, whole: 1 }, (pos - from) / (MODES[z].upTo - from));
    for (i = 0; i < MODES.length; i++) if (i !== z && modes[i]) power(modes[i].on, 0);
    power(modes[z].on, 1);
    show("status", "Playing: " + MODES[z].device);
}

function alive(id) { api.id = id; return (parseInt(api.id, 10) || 0) !== 0; }

function notifydeleted() {
    startTask.cancel(); resolveTask.cancel(); flushTask.cancel(); settleTask.cancel();
    if (trackObs) trackObs.property = "";
    for (var i = 0; i < dialObs.length; i++) dialObs[i].property = "";
}
