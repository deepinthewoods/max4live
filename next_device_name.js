autowatch = 1;
inlets = 1;
outlets = 1;

// ---------- logging helpers ----------
function log()  { try { post("[NextDeviceName] ", Array.prototype.join.call(arguments, " "), "\n"); } catch(e){} }
function warn() { try { post("[NextDeviceName][WARN] ", Array.prototype.join.call(arguments, " "), "\n"); } catch(e){} }
function err()  { try { post("[NextDeviceName][ERROR] ", Array.prototype.join.call(arguments, " "), "\n"); } catch(e){} }

// Normalize LiveAPI ids (number, "id 123", ["id",123], "123")
function parseId(v) {
    try {
        if (Array.isArray(v)) {
            for (var i = 0; i < v.length; i++) {
                if (typeof v[i] === "number") return String(v[i]);
                if (typeof v[i] === "string" && /^\d+$/.test(v[i])) return v[i];
            }
            return null;
        }
        if (typeof v === "number") return String(v);
        if (typeof v === "string") {
            var parts = v.split(" ");
            if (parts.length === 2 && parts[0] === "id") return parts[1];
            if (/^\d+$/.test(v)) return v;
            return v;
        }
        return null;
    } catch (e) {
        err("parseId threw:", e);
        return null;
    }
}

// Parse parent path + our device index from unquotedpath
// e.g. "live_set tracks 3 devices 0" -> parent "live_set tracks 3", index 0
// e.g. "live_set tracks 1 devices 3 chains 0 devices 2" -> parent "live_set tracks 1 devices 3 chains 0", index 2
function parseParentAndIndexFromPath(unquotedPath) {
    try {
        var toks = (unquotedPath || "").trim().split(/\s+/);
        var lastDevicesIdx = -1;
        for (var i = 0; i < toks.length - 1; i++) {
            if (toks[i] === "devices" && /^\d+$/.test(toks[i+1])) lastDevicesIdx = i;
        }
        if (lastDevicesIdx < 0) return null;
        var idx = parseInt(toks[lastDevicesIdx + 1], 10);
        var parentPath = toks.slice(0, lastDevicesIdx).join(" ").trim();
        return { parentPath: parentPath, index: idx };
    } catch (e) {
        err("parseParentAndIndexFromPath threw:", e);
        return null;
    }
}

// Get device count for a parent path. Prefer getcount("devices"), but fall back to probing paths.
function getDeviceCountForParentPath(parentPath) {
    var count = 0;
    try {
        var parent = new LiveAPI();
        parent.path = parentPath;
        var gc = parent.getcount("devices");
        if (typeof gc === "number" && isFinite(gc)) {
            log("getcount('devices') =", gc, "for", parentPath);
            return gc;
        }
    } catch (e) {
        warn("getcount('devices') failed for", parentPath, "->", e);
    }
    // Fallback: probe sequential paths until invalid
    try {
        for (var i = 0; i < 256; i++) { // generous cap
            var dev = new LiveAPI();
            dev.path = parentPath + " devices " + i;
            if (!dev || dev.id === 0) break;
            count++;
        }
        log("Probed device count =", count, "for", parentPath);
    } catch (e2) {
        err("Probing device count threw:", e2);
    }
    return count;
}

// Enumerate by building concrete device paths
function listDevicesForParentPath(parentPath, count) {
    var out = [];
    for (var i = 0; i < count; i++) {
        try {
            var dev = new LiveAPI();
            dev.path = parentPath + " devices " + i;
            var id = dev.id;
            var nm = dev.getstring ? dev.getstring("name") : dev.get("name");
            log("  [", i, "] path=", dev.unquotedpath || dev.path, "id=", id, "name=", nm);
            out.push({ index: i, id: id, name: nm, path: dev.unquotedpath || dev.path });
        } catch (e) {
            warn("  [", i, "] failed to read device:", e);
            out.push({ index: i, id: 0, name: "(error)", path: parentPath + " devices " + i });
        }
    }
    return out;
}

function doIt() {
    try {
        var me = new LiveAPI("this_device");
        log("--- bang ---");
        log("me.id =", me.id, "type =", me.type);
        log("me.path =", me.path, "me.unquotedpath =", me.unquotedpath);

        var parsed = parseParentAndIndexFromPath(me.unquotedpath);
        if (!parsed) {
            outlet(0, "Could not parse device path.");
            warn("parseParentAndIndexFromPath returned null.");
            return;
        }

        var parentPath = parsed.parentPath;
        var myIndex = parsed.index;
        log("Parsed OK. parentPath =", parentPath, "myIndex =", myIndex);

        var count = getDeviceCountForParentPath(parentPath);
        log("Parent device count =", count);

        // Log all siblings
        var siblings = listDevicesForParentPath(parentPath, count);

        var nextIndex = myIndex + 1;
        if (nextIndex >= count) {
            warn("No device to the right (nextIndex", nextIndex, ">= count", count, ")");
            outlet(0, "No device to the right.");
            return;
        }

        var nextPath = parentPath + " devices " + nextIndex;
        var nextDev = new LiveAPI();
        nextDev.path = nextPath;

        if (!nextDev || nextDev.id === 0) {
            warn("Next device path invalid:", nextPath);
            outlet(0, "No device to the right.");
            return;
        }

        var name = nextDev.getstring ? nextDev.getstring("name") : nextDev.get("name");
        if (!name || name === " ") name = "(unnamed device)";
        log("Next device index =", nextIndex, "path =", nextDev.unquotedpath || nextPath, "id =", nextDev.id, "name =", name);
        outlet(0, name);

    } catch (e) {
        err("Top-level error:", e);
        outlet(0, "Error: " + e);
    }
}

// live.button bangs directly; also accept an int 1 just in case
function bang() { doIt(); }
function msg_int(v) { if (v) doIt(); }
