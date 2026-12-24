// id75-led-tap.js — Post-MIDI-FX Playback LED Tap for ID75 Rev1
// Sends encoded Note-On/Note-Off LED feedback via localhost UDP OSC (/id75 trackIdx status d1 d2)
// to ID75_Controller on port 17575 (avoiding Windows single-client USB MIDI port conflicts).
// Never touches audio/MIDI pass-through ([midiin] -> [midiout] is direct in the patcher).

autowatch = 1;
inlets = 1;
outlets = 2;
// outlet 0: "/id75" trackIdx status d1 d2 -> [udpsend 127.0.0.1 17575]
// outlet 1: status label text ("set ...")

var mode = 1;          // 0=Off, 1=Root, 2=All Notes, 3=Root + Dim
var exactOctave = 0;   // 0=All Octaves (+64), 1=Exact Octave (+0)
var trackIdx = -1;     // 0..11 visible track index
var trackName = "";
var tracksObserver = null;

var heldCount = [];
var sentVel = [];
for (var i = 0; i < 128; i++) {
    heldCount[i] = 0;
    sentVel[i] = 0;
}

function setStatus(txt) {
    outlet(1, "set", String(txt));
}

function emitMidi(status, d1, d2) {
    if (trackIdx < 0 || trackIdx >= 12) return;
    outlet(0, "/id75", trackIdx, status & 0xFF, d1 & 0x7F, d2 & 0x7F);
}

function clearAllSent() {
    var hadAny = false;
    for (var i = 0; i < 128; i++) {
        if (sentVel[i] !== 0) {
            sentVel[i] = 0;
            hadAny = true;
        }
    }
    if (hadAny && trackIdx >= 0 && trackIdx < 12) {
        emitMidi(0xB0 | (1 + trackIdx), 123, 0);
    }
}

function refreshTrackIndex() {
    var oldIdx = trackIdx;
    var found = -1;
    var tName = "";
    try {
        var parentApi = new LiveAPI("this_device canonical_parent");
        var parentId = String(parentApi.id);
        tName = String(parentApi.get("name") || "");

        var songApi = new LiveAPI("live_set");
        var vt = songApi.get("visible_tracks");
        // LiveAPI returns ["id", id0, "id", id1, ...]
        var idx = 0;
        for (var i = 0; i < vt.length; i += 2) {
            if (vt[i] === "id" && i + 1 < vt.length) {
                if (String(vt[i + 1]) === parentId) {
                    found = idx;
                    break;
                }
                idx++;
            }
        }
    } catch (e) {
        found = -1;
    }

    if (oldIdx !== found && oldIdx >= 0 && oldIdx < 12) {
        clearAllSent();
    }
    trackIdx = found;
    trackName = tName;

    if (trackIdx >= 0 && trackIdx < 12) {
        setStatus("Trk " + (trackIdx + 1) + " (Ch " + (trackIdx + 2) + ") " + trackName);
    } else if (trackIdx >= 12) {
        setStatus("Trk " + (trackIdx + 1) + " (>12, inactive)");
    } else {
        setStatus("Track not found — click Sync");
    }
}

function setupObserver() {
    try {
        if (tracksObserver === null) {
            tracksObserver = new LiveAPI(function(args) {
                if (args && args.length > 0 && args[0] === "visible_tracks") {
                    refreshTrackIndex();
                }
            }, "live_set");
            tracksObserver.property = "visible_tracks";
        }
    } catch (e) {}
}

function recomputeAndSend() {
    if (trackIdx < 0 || trackIdx >= 12) return;
    if (mode === 0) {
        clearAllSent();
        return;
    }

    var octFlag = exactOctave ? 0 : 64;
    var brightVel = 63 + octFlag; // 127 (All Oct) or 63 (Exact Oct)
    var dimVel = 22 + octFlag;    // 86 (All Oct) or 22 (Exact Oct)

    var lowest = -1;
    for (var i = 0; i < 128; i++) {
        if (heldCount[i] > 0) {
            lowest = i;
            break;
        }
    }

    var ch = 1 + trackIdx; // 0-indexed Ch 1..12 = MIDI Ch 2..13
    for (var p = 0; p < 128; p++) {
        var target = 0;
        if (heldCount[p] > 0) {
            if (mode === 1) {
                target = (p === lowest) ? brightVel : 0;
            } else if (mode === 2) {
                target = brightVel;
            } else if (mode === 3) {
                target = (p === lowest) ? brightVel : dimVel;
            }
        }
        if (target !== sentVel[p]) {
            if (target === 0) {
                emitMidi(0x80 | ch, p, 0);
            } else {
                emitMidi(0x90 | ch, p, target);
            }
            sentVel[p] = target;
        }
    }
}

// --- Max message handlers ---

function init() {
    refreshTrackIndex();
    setupObserver();
}

function sync() {
    refreshTrackIndex();
    recomputeAndSend();
}

function set_mode(m) {
    mode = Math.max(0, Math.min(3, parseInt(m, 10) || 0));
    recomputeAndSend();
}

function set_oct(o) {
    exactOctave = (parseInt(o, 10) || 0) ? 1 : 0;
    recomputeAndSend();
}

function note(pitch, vel) {
    var p = parseInt(pitch, 10);
    var v = parseInt(vel, 10);
    if (isNaN(p) || p < 0 || p > 127) return;
    if (v > 0) {
        heldCount[p] = heldCount[p] + 1;
    } else {
        heldCount[p] = Math.max(0, heldCount[p] - 1);
    }
    recomputeAndSend();
}

function cc(num, val) {
    var n = parseInt(num, 10);
    if (n === 123 || n === 120) {
        for (var i = 0; i < 128; i++) heldCount[i] = 0;
        clearAllSent();
    }
}

function notifydeleted() {
    clearAllSent();
    tracksObserver = null;
}
