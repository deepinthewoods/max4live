/*
 * Instrument Switcher
 * Toggles Device On for instruments in the immediately following Instrument Rack.
 * Auto-initializes after Live finishes loading (no manual Refresh required),
 * stores parameter IDs so track/device moves don't break switching, and supports
 * 0-based selection (0 .. chains-1) matching Dial Follower.
 */

autowatch = 0;
inlets = 1;
outlets = 1;

var live_api = null;
var live_observer = null;
var rackId = 0;
var selectedInstrument = -1;
var hasSyncedPower = false;
var totalInstruments = 0;
var instruments = []; // each: { index, paramIds: [Device On param id, ...] }
var maxObj = null;
var isRefreshing = false;

var initTask = new Task(initOnce, this);
var refreshTask = new Task(doRefresh, this);

function num(v) { return parseFloat(v instanceof Array ? v[v.length - 1] : v) || 0; }
function str(v) { return String(v instanceof Array ? v[0] : v).replace(/"/g, ""); }

function alive(id) {
    if (!id) return false;
    live_api.id = id;
    return (parseInt(live_api.id, 10) || 0) !== 0;
}

function go(path) {
    live_api.path = path;
    return parseInt(live_api.id, 10) || 0;
}

function displayStatus(msg) {
    post("InstrumentSwitcher: " + msg + "\n");
    if (!maxObj) {
        try { maxObj = this.patcher.getnamed("status_display"); } catch (e) {}
    }
    if (maxObj) {
        try { maxObj.message("set", msg); } catch (e) {}
    }
}

function ensureApi() {
    if (!live_api) live_api = new LiveAPI();
    return !!live_api;
}

function loadbang() {
    try { maxObj = this.patcher.getnamed("status_display"); } catch (e) {}
    displayStatus("Starting...");
    initTask.cancel();
    initTask.schedule(500);
}

function initOnce() {
    if (!ensureApi()) { initTask.schedule(500); return; }
    var ok = false;
    try {
        ok = setupRackControl();
    } catch (e) {
        ok = false;
    }
    if (!ok) {
        initTask.schedule(500);
        return;
    }
    refreshRack(false);
}

function liveApiCallback(args) {
    if (!args || args[0] === "id" || args[0] === "path") return;
    if (!isRefreshing) {
        refreshTask.cancel();
        refreshTask.schedule(150);
    }
}

function doRefresh() {
    if (setupRackControl()) refreshRack(false);
}

function bang() {
    if (!ensureApi()) return;
    if (setupRackControl()) refreshRack(true);
}

function anything() {
    var a = arrayfromargs(messagename, arguments);
    if (!ensureApi()) return;

    if (a[0] === "getpath" && a[1] === "this_device") {
        initTask.cancel();
        initTask.schedule(500);
        return;
    }
    if (a[0] === "select" && a.length > 1) {
        var idx = parseInt(a[1], 10);
        if (!isNaN(idx) && idx >= 0) selectInstrument(idx);
        return;
    }
    // Refresh button press or any other trigger
    if (setupRackControl()) refreshRack(true);
}

function setupRackControl() {
    if (!ensureApi()) return false;
    if (!go("this_device")) return false;
    var devPath = str(live_api.unquotedpath);
    var m = /^(.* devices )(\d+)$/.exec(devPath);
    if (!m) {
        displayStatus("Error: Could not resolve device index");
        return false;
    }
    var nextPath = m[1] + (parseInt(m[2], 10) + 1);
    var nextId = go(nextPath);
    if (!nextId) {
        displayStatus("Error: Place directly before an Instrument Rack");
        return false;
    }
    var canHaveChains = num(live_api.get("can_have_chains")) === 1;
    var cls = str(live_api.get("class_name"));
    if (!canHaveChains && cls !== "InstrumentGroupDevice" && cls !== "RackDevice" && cls !== "InstrumentRack") {
        displayStatus("Error: Next device is not an Instrument Rack");
        return false;
    }

    if (rackId !== nextId) {
        rackId = nextId;
        setupRackObserver(nextPath);
    }
    return true;
}

function setupRackObserver(rackPath) {
    if (live_observer) {
        try { live_observer.property = ""; } catch (e) {}
        live_observer = null;
    }
    try {
        live_observer = new LiveAPI(liveApiCallback, rackPath);
        live_observer.property = "chains";
    } catch (e) {
        post("InstrumentSwitcher observer error: " + e.message + "\n");
    }
}

function readSelectorValue() {
    try {
        var box = this.patcher.getnamed("instrument_selector") || this.patcher.getnamed("obj-selector");
        if (box) {
            var v = box.getvalueof();
            var n = parseInt(v instanceof Array ? v[0] : v, 10);
            if (!isNaN(n) && n >= 0) return n;
        }
    } catch (e) {}
    return 0;
}

function findDeviceOnParam(devPath) {
    if (!go(devPath)) return 0;
    var pCount = num(live_api.getcount("parameters"));
    for (var k = 0; k < pCount; k++) {
        var pid = go(devPath + " parameters " + k);
        if (pid && str(live_api.get("name")) === "Device On") return pid;
    }
    return 0;
}

function refreshRack(applyPower) {
    if (!rackId || !alive(rackId)) {
        if (!setupRackControl()) return;
        if (!alive(rackId)) return;
    }
    if (isRefreshing) return;
    isRefreshing = true;

    try {
        var rackPath = str(live_api.unquotedpath);
        var chainCount = num(live_api.getcount("chains"));
        instruments = [];
        totalInstruments = chainCount;

        for (var i = 0; i < chainCount; i++) {
            var chainPath = rackPath + " chains " + i;
            if (!go(chainPath)) {
                instruments.push({ index: i, paramIds: [] });
                continue;
            }
            var devCount = num(live_api.getcount("devices"));
            var paramIds = [];
            for (var j = 0; j < devCount; j++) {
                var pid = findDeviceOnParam(chainPath + " devices " + j);
                if (pid) paramIds.push(pid);
            }
            instruments.push({ index: i, paramIds: paramIds });
        }

        if (totalInstruments > 0) {
            outlet(0, "count", totalInstruments - 1);
            if (selectedInstrument < 0 || selectedInstrument >= totalInstruments) {
                selectedInstrument = readSelectorValue();
                if (selectedInstrument < 0 || selectedInstrument >= totalInstruments) selectedInstrument = 0;
            }
            if (applyPower) {
                applyExclusive(selectedInstrument);
                hasSyncedPower = true;
            }
            displayStatus("Ready: " + totalInstruments + " instruments (active: " + (selectedInstrument + 1) + ")");
        } else {
            displayStatus("No instruments found in rack");
        }
    } catch (e) {
        displayStatus("Refresh error: " + e.message);
    }

    isRefreshing = false;
}

function setChainPower(index, on) {
    if (index < 0 || index >= instruments.length) return true;
    var pids = instruments[index].paramIds;
    var val = on ? 1 : 0;
    for (var j = 0; j < pids.length; j++) {
        if (!alive(pids[j])) return false; // stale, caller should refresh
        if (num(live_api.get("value")) !== val) live_api.set("value", val);
    }
    return true;
}

function applyExclusive(target) {
    for (var i = 0; i < instruments.length; i++) {
        if (i !== target) setChainPower(i, false);
    }
    setChainPower(target, true);
}

function selectInstrument(index) {
    if (!rackId || !alive(rackId) || totalInstruments === 0) {
        if (!setupRackControl()) return;
        refreshRack(false);
    }
    if (totalInstruments === 0) return;
    if (index < 0) index = 0;
    if (index >= totalInstruments) index = totalInstruments - 1;

    var prev = selectedInstrument;
    selectedInstrument = index;

    if (!hasSyncedPower || prev < 0 || prev >= totalInstruments) {
        // First switch since load: enforce single active chain cleanly
        applyExclusive(index);
        hasSyncedPower = true;
    } else if (prev !== index) {
        var ok1 = setChainPower(prev, false);
        var ok2 = setChainPower(index, true);
        if (!ok1 || !ok2) {
            refreshRack(false);
            if (index >= totalInstruments) index = totalInstruments - 1;
            selectedInstrument = index;
            applyExclusive(index);
            hasSyncedPower = true;
        }
    } else {
        // Same index requested: ensure it's actually powered on
        if (!setChainPower(index, true)) {
            refreshRack(false);
            applyExclusive(index);
            hasSyncedPower = true;
        }
    }
    displayStatus("Instrument " + (selectedInstrument + 1) + " of " + totalInstruments + " active");
}

function notifydeleted() {
    initTask.cancel();
    refreshTask.cancel();
    if (live_observer) {
        try { live_observer.property = ""; } catch (e) {}
        live_observer = null;
    }
}

loadbang();
