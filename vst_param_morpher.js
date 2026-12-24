// DEPRECATED: Early 3-slot morpher prototype, superseded by [TN] Morphling.amxd (morpher.js) & TN Morphling.vst3
autowatch = 1;

/*
  VST Parameter Morpher (Max 8/9) — adjacent device finder (no loops, no getcount)
  Strategy:
    - Track = this_device canonical_parent   (official method)
    - Self index = parse from our own unquoted path "... devices N"
    - Neighbor = track.get("devices", N+1) else track.get("devices", N-1)
    - Scan parameters with getcount if available, else small capped probe

  Messages in:
    find
    save 1 | save 2 | save 3
    morph <0..1>
    debug 0|1
    write_delay <ms>
    write_chunk <n>

  Outlet 0: status text (to [prepend text] -> [live.text])
*/

// ----------------------------- Config & State -----------------------------

var EXCLUDE_RE = /(device\s*on|bypass|power|program|preset|load|save|compare|midi|nav|browse)/i;
var STORE_NAME = "vst_morpher_store";
var store = new Dict(STORE_NAME);

// write throttling
var WRITE_CHUNK = 48;
var WRITE_DELAY_MS = 2;

var DEBUG = 0;

var thisDevice = new LiveAPI("this_device");
var linked = false;

var plugin = {
  id: -1,
  name: "",
  path: "",
  paramObjs: [],
  meta: [],    // {name,min,max,isq}
  count: 0
};

var snapshots = { 1:null, 2:null, 3:null };

var pendingValues = null;
var writeIndex = 0;
var writeVersion = 0;
var writeTask = new Task(writeChunk, this);

// ----------------------------- Utils -----------------------------

function dpost(){ if (DEBUG) { post.apply(this, arguments); post("\n"); } }
function status(s){ outlet(0, s); }
function clamp(v,a,b){ return Math.max(a, Math.min(b, v)); }
function num(x){ return parseFloat(x); }
function lerp(a,b,t){ return a + (b-a)*t; }
function isDef(x){ return x !== null && x !== undefined; }
function _tryAPI(ref){ try { return new LiveAPI(ref); } catch(e){ return null; } }

function safeGetcount(api, prop){
  try { var n = Number(api.getcount(prop)); return isNaN(n) ? -1 : n; }
  catch(e){ return -1; }
}

// Self path: prefer unquotedpath; re-open by id if needed
function getSelfPath(){
  var p = thisDevice.unquotedpath || thisDevice.path;
  if (p && typeof p === "string") return p.replace(/^"+|"+$/g, "");
  try {
    var id = Number(thisDevice.id);
    if (id > 0){
      var me = new LiveAPI("id " + id);
      var p2 = me.unquotedpath || me.path;
      if (p2 && typeof p2 === "string") return p2.replace(/^"+|"+$/g, "");
    }
  } catch(e){}
  return null;
}

// Parse final "... devices N" index from a path
function selfIndexFromPath(p){
  if (!p) return -1;
  var m = p.match(/devices\s(\d+)$/);
  return m ? Number(m[1]) : -1;
}

// Track (top-level, official method)
function resolveTrack(){
  try {
    var tr = new LiveAPI();
    tr.path = "this_device canonical_parent"; // docs: perfect way to get own track
    // sanity ping (but don't loop)
    try { tr.get("devices", 0); } catch(e){}
    return tr;
  } catch(e){
    return null;
  }
}

// Robust parameter scan: prefer getcount; else small, capped probe
function scanParameters(deviceApi){
  var out = [];
  var n = safeGetcount(deviceApi, "parameters");
  if (n > 0 && n <= 2048){
    for (var i=0; i<n; i++){
      try {
        var entry = deviceApi.get("parameters", i);
        var pid = Number(Array.isArray(entry) ? entry[1] : entry);
        if (!isNaN(pid)) out.push(pid);
      } catch(e){ break; }
    }
  } else {
    // fallback: try first 64 indices; stop at first failure
    for (var k=0; k<64; k++){
      try {
        var e2 = deviceApi.get("parameters", k);
        if (e2 === null || typeof e2 === "undefined") break;
        var pid2 = Number(Array.isArray(e2) ? e2[1] : e2);
        if (isNaN(pid2)) break;
        out.push(pid2);
      } catch(e){ break; }
    }
  }
  return out;
}

function pluginSummary(){
  return linked ? (plugin.name + " — " + plugin.count + " params") : "No plugin linked";
}

// ----------------------------- Public API -----------------------------

function debug(on){
  DEBUG = Number(on) ? 1 : 0;
  status("Debug " + (DEBUG ? "ON" : "OFF"));
}

function loadbang(){
  linked = false;
  status("Ready. Click Find Instrument.");
}

function find(){
  try {
    // 1) Track
    var track = resolveTrack();
    if (!track){
      linked = false;
      status("Could not resolve track from device");
      dpost("this_device.id:", Number(thisDevice.id));
      return;
    }

    // 2) Self index from our path
    var sp = getSelfPath();
    var idxSelf = selfIndexFromPath(sp);
    if (idxSelf < 0){
      linked = false;
      status("Could not parse device index from path");
      dpost("Self path:", sp);
      return;
    }
    dpost("Self path:", sp, "| idx:", idxSelf);

    // 3) Neighbor: try NEXT (idx+1); if fails, try PREVIOUS (idx-1)
    var neighborIdx = idxSelf + 1;
    var neighborId = null;

    try {
      var entry = track.get("devices", neighborIdx);
      neighborId = Number(Array.isArray(entry) ? entry[1] : entry);
      if (isNaN(neighborId)) neighborId = null;
    } catch(e){ neighborId = null; }

    var relation = "next";

    if (neighborId === null){
      neighborIdx = idxSelf - 1;
      if (neighborIdx >= 0){
        try {
          var entry2 = track.get("devices", neighborIdx);
          neighborId = Number(Array.isArray(entry2) ? entry2[1] : entry2);
          if (isNaN(neighborId)) neighborId = null;
          else relation = "previous";
        } catch(e2){ neighborId = null; }
      }
    }

    if (neighborId === null){
      linked = false;
      status("No adjacent device found (ensure Morpher and target are neighbors)");
      dpost("Neighbor fetch failed. Tried indices:", (idxSelf+1), "and", (idxSelf-1));
      return;
    }

    var dev = _tryAPI("id " + neighborId);
    if (!dev || !dev.id){
      linked = false; status("Failed to open neighbor device"); return;
    }

    // 4) Cache target + scan params
    plugin.id = Number(dev.id);
    var label = (dev.get("name") || [""])[0];
    if (!label || label === ""){
      var cls = (dev.get("class_display_name") || [""])[0];
      label = (cls && cls !== "") ? cls : "(Unnamed Device)";
    }
    plugin.name = label;
    plugin.path = dev.unquotedpath || dev.path || "";
    plugin.paramObjs = [];
    plugin.meta = [];
    plugin.count = 0;

    var pids = scanParameters(dev);
    for (var i=0; i<pids.length; i++){
      var pobj = _tryAPI("id " + pids[i]);
      if (!pobj) continue;

      var pname = (pobj.get("name") || [""])[0] + "";
      if (EXCLUDE_RE.test(pname)) continue;

      var mn = num((pobj.get("min") || [0])[0]);
      var mx = num((pobj.get("max") || [1])[0]);
      var isq = Number((pobj.get("is_quantized") || [0])[0]) === 1;

      plugin.paramObjs.push(pobj);
      plugin.meta.push({name:pname, min:mn, max:mx, isq:isq});
    }
    plugin.count = plugin.paramObjs.length;

    // 5) Reset runtime + persist
    pendingValues = null;
    writeIndex = 0;
    writeVersion = 0;
    linked = true;

    store.replace("plugin_id", plugin.id);
    store.replace("plugin_name", plugin.name);
    store.replace("param_count", plugin.count);

    status("Linked (" + relation + "): " + plugin.name + " — " + plugin.count + " params");
    dpost("Neighbor id:", plugin.id, "| neighborIdx:", neighborIdx);

  } catch (e) {
    linked = false;
    status("Find error: " + e);
    dpost("Find exception:", e);
  }
}

function save(which){
  if (!linked) { status("No plugin linked"); return; }
  which = Number(which);
  if (!(which===1 || which===2 || which===3)) { status("Use: save 1|2|3"); return; }

  var N = plugin.count;
  var arr = new Array(N);
  for (var i=0; i<N; i++){
    var v = (plugin.paramObjs[i].get("value") || [0])[0];
    arr[i] = num(v);
  }
  snapshots[which] = arr;
  store.replace("sets::" + which, arr);

  status("Set " + which + " saved (" + N + " params)");
}

// Allow "save 1" via symbol+arg
function anything(){
  var a = arrayfromargs(messagename, arguments);
  if (a.length > 0 && a[0] === "save") save(a[1]);
}

function morph(x){
  if (!linked) { status("No plugin linked"); return; }
  x = clamp(num(x), 0.0, 1.0);

  // ensure snapshots present (load from dict if needed)
  for (var k=1; k<=3; k++){
    if (!snapshots[k]){
      var s = store.get("sets::" + k);
      if (s && s.length) snapshots[k] = s.slice(0);
    }
  }

  var s1 = snapshots[1], s2 = snapshots[2], s3 = snapshots[3];
  var N = plugin.count; if (!N) return;

  var values = new Array(N);

  if (s2 && s1 && s3){
    if (x <= 0.5){
      var t = x / 0.5;
      for (var i=0; i<N; i++) values[i] = interpIndex(i, s1, s2, t);
    } else {
      var t2 = (x - 0.5) / 0.5;
      for (var j=0; j<N; j++) values[j] = interpIndex(j, s2, s3, t2);
    }
  } else if (!s2 && s1 && s3){
    for (var i2=0; i2<N; i2++) values[i2] = interpIndex(i2, s1, s3, x);
  } else {
    if (x <= 0.5){
      if (s1 && s2){
        var tA = x / 0.5;
        for (var k1=0; k1<N; k1++) values[k1] = interpIndex(k1, s1, s2, tA);
      } else if (s1){
        for (var k2=0; k2<N; k2++) values[k2] = s1[k2];
      } else if (s2){
        for (var k3=0; k3<N; k3++) values[k3] = s2[k3];
      } else { status("No sets saved yet"); return; }
    } else {
      if (s2 && s3){
        var tB = (x - 0.5) / 0.5;
        for (var m1=0; m1<N; m1++) values[m1] = interpIndex(m1, s2, s3, tB);
      } else if (s3){
        for (var m2=0; m2<N; m2++) values[m2] = s3[m2];
      } else if (s2){
        for (var m3=0; m3<N; m3++) values[m3] = s2[m3];
      } else { status("No sets saved yet"); return; }
    }
  }

  // queue throttled write
  pendingValues = values;
  writeIndex = 0;
  writeVersion++;
  writeTask.cancel();
  writeTask.schedule(0);
}

function interpIndex(i, A, B, t){
  var meta = plugin.meta[i];
  var a = isDef(A) ? A[i] : null;
  var b = isDef(B) ? B[i] : null;
  if (!isDef(a) && isDef(b)) return b;
  if (!isDef(b) && isDef(a)) return a;
  if (!isDef(a) && !isDef(b)) return 0.0;
  var v = lerp(a, b, t);
  v = clamp(v, meta.min, meta.max);
  if (meta.isq) v = Math.round(v);
  return v;
}

// ----------------------------- Throttled writer -----------------------------

function writeChunk(){
  if (!pendingValues) return;
  var localVersion = writeVersion;

  var N = plugin.count;
  var end = Math.min(writeIndex + WRITE_CHUNK, N);

  for (var i=writeIndex; i<end; i++){
    if (localVersion !== writeVersion) return; // aborted by new morph
    var v = pendingValues[i];
    var meta = plugin.meta[i];
    v = clamp(v, meta.min, meta.max);
    if (meta.isq) v = Math.round(v);
    try { plugin.paramObjs[i].set("value", v); } catch(e){}
  }

  writeIndex = end;
  if (writeIndex < N && localVersion === writeVersion){
    writeTask.schedule(WRITE_DELAY_MS);
  }
}

// ----------------------------- Tunables -----------------------------

function write_delay(ms){
  WRITE_DELAY_MS = Math.max(0, parseInt(ms,10)||0);
  status("Write delay = " + WRITE_DELAY_MS + "ms");
}
function write_chunk(n){
  WRITE_CHUNK = Math.max(1, parseInt(n,10)||1);
  status("Write chunk = " + WRITE_CHUNK);
}
