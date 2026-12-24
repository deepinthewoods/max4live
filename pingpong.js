// DEPRECATED: Archived ping-pong pitch experiment (no longer maintained)
autowatch = 1;
inlets = 1;
outlets = 1;

var live_api = null;
var live_path = "live_set";
var running = false;
var recordingActive = false;

var hostIndex = -1, partnerIndex = -1;
var hostPath = "", partnerPath = "";

var slotA = -1, slotB = -1;
var tA = 0, tB = 0, cntA = 0, cntB = 0;

var taskA = null, taskB = null, taskBInit = null;
var transportPoll = null, lastIsPlaying = -1;

var recordBars = 8;
var DBG = 1;

var lastKeptFile = "";
var cuePos = 0.0;
var cueHeld = 0;

function log(){try{var a=[].slice.call(arguments).join(" ");post("[pingpong] "+a+"\n");}catch(e){}}
function dlog(){if(!DBG)return;try{var a=[].slice.call(arguments).join(" ");post("[pingpong][dbg] "+a+"\n");}catch(e){}}

function sp(p){
    try{
        if(!live_api) return false;
        live_api.path = p;
        var id = live_api.id;
        return !(id===null||id===undefined||(typeof id==="string"?id==="0":id===0));
    }catch(e){ return false; }
}
function getInt(prop){
    try{
        var v = live_api.get(prop);
        if(Array.isArray(v)) v = v[v.length-1];
        if(typeof v==="string"){ var parts = v.trim().split(/\s+/); v = parts[parts.length-1]; }
        var n = parseInt(v,10);
        return isNaN(n)?null:n;
    }catch(e){ return null; }
}
function getFloat(prop){
    try{
        var v = live_api.get(prop);
        if(Array.isArray(v)) v = v[v.length-1];
        if(typeof v==="string"){ var parts = v.trim().split(/\s+/); v = parts[parts.length-1]; }
        var n = parseFloat(v);
        return isNaN(n)?null:n;
    }catch(e){ return null; }
}
function getStr(prop){
    try{
        var v = live_api.get(prop);
        if(Array.isArray(v)){
            if(v.length>=2 && (""+v[0]).toLowerCase().indexOf("name")!==-1) return (""+v.slice(1).join(" "));
            if(v.length>=2 && (""+v[0]).toLowerCase().indexOf("file_path")!==-1) return (""+v.slice(1).join(" "));
            return (""+v.join(" "));
        }
        return (""+v);
    }catch(e){ return ""; }
}
function getId(prop){
    try{
        var v = live_api.get(prop);
        if(Array.isArray(v)) v = v[v.length-1];
        if(typeof v==="number") return v|0;
        if(typeof v==="string"){
            var m = v.match(/id\s+(\d+)/i);
            if(m) return parseInt(m[1],10)|0;
            var n = parseInt(v,10);
            if(!isNaN(n)) return n|0;
        }
        return 0;
    }catch(e){ return 0; }
}
function setSafe(prop,val){
    try{
        if(val===null||typeof val==="undefined") return;
        if(typeof val==="boolean") val = val?1:0;
        if(typeof val==="number"&&isNaN(val)) return;
        live_api.set(prop,val);
    }catch(e){}
}
function callSafe(msg){ try{ live_api.call(msg); }catch(e){} }

function countChildren(basePath, collection, max){
    var limit = Math.max(1, (max|0) || 512);
    var c = 0;
    for(; c<limit; c++){
        if(!sp(basePath + " " + collection + " " + c)) break;
    }
    sp(basePath);
    return c;
}

function getClipTrigQuant(){ if(!sp(live_path)) return null; return getInt("clip_trigger_quantization"); }
function setClipTrigQuant(v){ if(!sp(live_path)) return; setSafe("clip_trigger_quantization", v); }
var _qtStack = 0, _qtSaved = null;
function pushNoQuant(){
    if(!sp(live_path)) return;
    if(_qtStack===0){
        _qtSaved = { ctq: getClipTrigQuant() };
        setClipTrigQuant(0);
    }
    _qtStack++;
}
function popNoQuant(){
    if(!sp(live_path)) return;
    _qtStack = Math.max(0,_qtStack-1);
    if(_qtStack===0 && _qtSaved){
        if(_qtSaved.ctq!==null) setClipTrigQuant(_qtSaved.ctq);
        _qtSaved = null;
    }
}
function push_then(fn){
    pushNoQuant();
    try { fn(); } catch (e) { log("push_then error:", e); }
    finally { var t = new Task(function(){ popNoQuant(); }, this); t.schedule(50); }
}

function getTempo(){ try{ if(!sp(live_path))return 120.0; var t=getFloat("tempo"); return (t&&t>0)?t:120.0; }catch(e){ return 120.0; } }
function getSigNum(){ try{ if(!sp(live_path))return 4; var n=getInt("signature_numerator"); return n||4; }catch(e){ return 4; } }
function getSigDen(){ try{ if(!sp(live_path))return 4; var d=getInt("signature_denominator"); return d||4; }catch(e){ return 4; } }
function ms_per_bar(){
    var tempo=getTempo();
    var num=getSigNum();
    var den=getSigDen();
    var beatsPerBar = num*(4.0/den);
    var secPerBeat = 60.0/tempo;
    var secPerBar  = secPerBeat*beatsPerBar;
    return Math.max(1, Math.round(secPerBar*1000.0));
}
function clampBars(b){ b=(b|0); if(b<1)b=1; if(b>32)b=32; return b; }
function get_record_ms(){ return Math.max(1, Math.round(ms_per_bar()*clampBars(recordBars))); }
function clamp01(x){ x=parseFloat(x); if(isNaN(x)) return 0.0; return x<0?0:(x>1?1:x); }

function init(){
    if(!live_api) live_api = new LiveAPI();
    if(!live_api) return;
    lastKeptFile = "";
    outlet(0,"mapped",0);
    outlet(0,"mapping",0);
    outlet(0,"mapped_name","—");
    log("init","tempo",getTempo(),"sig",getSigNum()+"/"+getSigDen(),"bars",recordBars);
}
function record(v){ v=v|0; if(v===1) start(); else stop_and_delete(); }
function bars(v){
    var nv = clampBars(v|0);
    recordBars = nv;
    if(running && recordingActive){
        if(taskA){ taskA.cancel(); taskA=null; }
        if(taskB){ taskB.cancel(); taskB=null; }
        if(taskBInit){ taskBInit.cancel(); taskBInit=null; }
        scheduleA(get_record_ms());
        scheduleBInit(Math.max(1, Math.round(get_record_ms()/2)));
    }
}
function keep(){
    if(!running) return;
    if (slotA < 0 && slotB < 0) return;
    if (slotA < 0) { keep_on("B"); return; }
    if (slotB < 0) { keep_on("A"); return; }
    var now=Date.now();
    var aAge=now-tA, bAge=now-tB;
    keep_on(aAge>=bAge?"A":"B");
}
function send_cue_pos(){
    var ms = Math.max(0, Math.round(cuePos * get_record_ms()));
    try { messnamed("cue_ctl","pos", ms); } catch(e){}
}
function cuepos(v){
    cuePos = clamp01(v);
    if(cueHeld) send_cue_pos();
}
function cue(v){
    v = (v|0);
    if(v===1){
        if(!lastKeptFile){ log("cue: no kept file yet"); return; }
        cueHeld = 1;
        try{ messnamed("cue_ctl","file", lastKeptFile); }catch(e){ log("cue error", e); return; }
        var t = new Task(function(){ send_cue_pos(); }, this);
        t.schedule(200);
    }else{
        cueHeld = 0;
        try{ messnamed("cue_ctl","stop"); }catch(e){}
    }
}

function start(){
    if(!live_api) init();
    running=true; recordingActive=false;
    if(!resolve_tracks_safely()){ log("resolve_tracks failed"); running=false; return; }
    slotA=-1; slotB=-1; cntA=0; cntB=0; tA=0; tB=0;
    start_transport_watch();
    if(get_is_playing()===1) onTransportStarted();
}
function stop_and_delete(){
    try{
        cancel_all_tasks();
        recordingActive = false;
        if(slotA>=0){ var spA = hostPath+" clip_slots "+slotA; if(sp(spA)){ callSafe("stop"); var hcA=getInt("has_clip")|0; if(hcA===1) callSafe("delete_clip"); } }
        if(slotB>=0){ var spB = partnerPath+" clip_slots "+slotB; if(sp(spB)){ callSafe("stop"); var hcB=getInt("has_clip")|0; if(hcB===1) callSafe("delete_clip"); } }
        slotA = -1; slotB = -1; tA = 0; tB = 0; cntA = 0; cntB = 0;
        running = false;
        stop_transport_watch();
        log("stopped and deleted temp clips");
    }catch(e){ log("stop_and_delete error", e); }
}
function abort_failure(reason){ log("abort_failure:", reason?reason:"unknown"); stop_and_delete(); }

function get_is_playing(){ try{ return (sp(live_path)?(getInt("is_playing")|0):0); }catch(e){ return 0; } }
function start_transport_watch(){
    if(transportPoll) return;
    lastIsPlaying = get_is_playing();
    transportPoll = new Task(function(){
        var p = get_is_playing();
        if(p!==lastIsPlaying){
            lastIsPlaying=p;
            if(!running){} else if(p===1){ onTransportStarted(); } else { onTransportStopped(); }
        }
        if(running){ transportPoll.schedule(100); } else { transportPoll=null; }
    }, this);
    transportPoll.schedule(1);
}
function stop_transport_watch(){ if(transportPoll){ transportPoll.cancel(); transportPoll=null; } }
function onTransportStarted(){
    if(!running || recordingActive) return;
    recordingActive=true;
    relaunch_same_slot("A");
    relaunch_same_slot("B");
    scheduleBInit(Math.max(1,Math.round(get_record_ms()/2)));
    scheduleA(get_record_ms());
}
function onTransportStopped(){
    if(!running) return;
    if(slotA>=0 && sp(hostPath+" clip_slots "+slotA)) { sp(hostPath+" clip_slots "+slotA); callSafe("stop"); }
    if(slotB>=0 && sp(partnerPath+" clip_slots "+slotB)) { sp(partnerPath+" clip_slots "+slotB); callSafe("stop"); }
    recordingActive=false;
    cancel_all_tasks();
}

function resolve_tracks_safely(){
    try{
        var dev = new LiveAPI("this_device");
        var devId = dev.id|0;
        var nTracks = countChildren(live_path, "tracks", 1024);
        var hostIdx = -1;
        for (var i = 0; i < nTracks; i++) {
            var tp = live_path + " tracks " + i;
            var nDev = countChildren(tp, "devices", 256);
            for (var d = 0; d < nDev; d++) {
                var dp = tp + " devices " + d;
                if (!sp(dp)) continue;
                if ((live_api.id|0) === devId) { hostIdx = i; break; }
            }
            if (hostIdx !== -1) break;
        }
        if (hostIdx === -1) { return false; }
        var pick = [];
        for (var j = hostIdx+1; j < nTracks && pick.length<2; j++){
            var tp2 = live_path + " tracks " + j;
            if(!sp(tp2)) continue;
            var cba = getInt("can_be_armed")|0;
            if(cba!==1) continue;
            var ok = true;
            try{ setSafe("arm",1); }catch(e){ ok=false; }
            if(!ok) continue;
            var slots = countChildren(tp2, "clip_slots", 4096);
            if(slots===0){ ensure_at_least_one_scene(); slots = countChildren(tp2, "clip_slots", 4096); }
            var nm = getStr("name"); if(!nm) nm = "Track "+j;
            pick.push({index:j, path:tp2, name:nm});
        }
        if (pick.length < 2) { return false; }
        hostIndex   = pick[0].index;
        partnerIndex= pick[1].index;
        hostPath    = pick[0].path;
        partnerPath = pick[1].path;
        log("resolved host="+hostIndex+'("'+pick[0].name+'"), partner='+partnerIndex+'("'+pick[1].name+'")');
        return true;
    }catch(e){
        return false;
    }
}
function ensure_at_least_one_scene(){
    try{
        if(!sp(live_path)) return;
        var scenes = countChildren(live_path, "scenes", 8192);
        if(scenes===0) callSafe("create_scene");
    }catch(e){}
}

function scheduleA(ms){
    if(taskA) taskA.cancel();
    var delay = (typeof ms==="number"&&ms>0)?ms:get_record_ms();
    taskA = new Task(function(){ if(!running||!recordingActive) return; relaunch_same_slot("A"); scheduleA(get_record_ms()); }, this);
    taskA.schedule(delay);
}
function scheduleB(ms){
    if(taskB) taskB.cancel();
    var delay = (typeof ms==="number"&&ms>0)?ms:get_record_ms();
    taskB = new Task(function(){ if(!running||!recordingActive) return; relaunch_same_slot("B"); scheduleB(get_record_ms()); }, this);
    taskB.schedule(delay);
}
function scheduleBInit(ms){
    if(taskBInit) taskBInit.cancel();
    var delay = (typeof ms==="number"&&ms>0)?ms:Math.max(1,Math.round(get_record_ms()/2));
    taskBInit = new Task(function(){ if(!running||!recordingActive) return; relaunch_same_slot("B"); scheduleB(get_record_ms()); }, this);
    taskBInit.schedule(delay);
}

function ensure_armed(tp){
    try{
        if(!sp(tp)) return;
        var cba = getInt("can_be_armed");
        if(cba===1 && getInt("arm")===0){ setSafe("arm",1); }
    }catch(e){}
}
function next_empty_slot(tp){
    try{
        if(!sp(tp)) return -1;
        var n = countChildren(tp, "clip_slots", 4096);
        for(var i=0;i<n;i++){
            var spath = tp+" clip_slots "+i;
            if(!sp(spath)) continue;
            var hc = getInt("has_clip");
            if(hc===0) return i;
        }
    }catch(e){}
    return -1;
}
function make_sure_slot_exists(tp){
    var idx = next_empty_slot(tp);
    if(idx>=0) return idx;
    ensure_at_least_one_scene();
    try{ if(sp(live_path)) callSafe("create_scene"); }catch(e){}
    return next_empty_slot(tp);
}

function relaunch_same_slot(which){
    var tp = (which==="A")?hostPath:partnerPath;
    ensure_armed(tp);
    var idx = (which==="A")?slotA:slotB;
    if(idx<0){
        var nidx = make_sure_slot_exists(tp);
        if(nidx<0){ abort_failure("no clip slot available"); return; }
        var spath = tp+" clip_slots "+nidx;
        fire_now(spath,which);
        if(which==="A"){ slotA=nidx; tA=Date.now(); cntA+=1; tag_clip(spath,"A",cntA); }
        else           { slotB=nidx; tB=Date.now(); cntB+=1; tag_clip(spath,"B",cntB); }
        return;
    }
    var spath2 = tp+" clip_slots "+idx;
    if(sp(spath2)){
        sp(spath2); callSafe("stop");
        sp(spath2); var hc = getInt("has_clip")|0;
        if(hc===1){ sp(spath2); callSafe("delete_clip"); }
    }
    fire_now(spath2,which);
    if(which==="A"){ tA=Date.now(); cntA+=1; tag_clip(spath2,"A",cntA); }
    else           { tB=Date.now(); cntB+=1; tag_clip(spath2,"B",cntB); }
}

function fire_now(slotPath,which){
    try{
        if(!sp(slotPath)) return;
        push_then(function(){
            if(!sp(slotPath)) return;
            callSafe("fire");
            var verify = new Task(function(){
                if(!sp(slotPath)) return;
                sp(slotPath);
                var rec = getInt("is_recording");
                var hc  = getInt("has_clip");
                if(rec!==1 && hc===0){
                    push_then(function(){ if(sp(slotPath)) callSafe("fire"); });
                }
            }, this);
            verify.schedule(40);
        });
    }catch(e){}
}

function tag_clip(slotPath,which,count){
    var tries=0;
    var t = new Task(function(){
        try{
            if(!sp(slotPath)) return;
            var hc  = getInt("has_clip");
            var rec = getInt("is_recording");
            if(hc===1 && sp(slotPath+" clip")){
                var nm=(which==="A"?"Ping A ":"Ping B ")+("000"+count).slice(-3);
                setSafe("name", nm);
                if(rec===0 || rec===null){ setSafe("looping", 0); return; }
            }
            tries+=1;
            if(tries<80) t.schedule(50);
        }catch(e){}
    }, this);
    t.schedule(50);
}

function keep_on(which){
    try{
        var tp  = (which === "A") ? hostPath : partnerPath;
        var idx = (which === "A") ? slotA    : slotB;
        if (idx < 0) return;
        var slotPath = tp + " clip_slots " + idx;
        push_then(function(){ if (sp(slotPath)) callSafe("stop"); });
        update_last_kept_from_slot(slotPath);
        var nidx = make_sure_slot_exists(tp);
        if (nidx < 0) { abort_failure("no empty slot after keep"); return; }
        var newPath = tp + " clip_slots " + nidx;
        fire_now(newPath, which);
        if (which === "A") { slotA = nidx; tA = Date.now(); cntA += 1; tag_clip(newPath, "A", cntA); }
        else { slotB = nidx; tB = Date.now(); cntB += 1; tag_clip(newPath, "B", cntB); }
        var half = Math.max(1, Math.round(get_record_ms()/2));
        cancel_all_tasks();
        if (which === "A") { scheduleA(get_record_ms()); scheduleBInit(half); }
        else {
            scheduleB(get_record_ms());
            var t = new Task(function(){ relaunch_same_slot("A"); scheduleA(get_record_ms()); }, this);
            t.schedule(half);
        }
    } catch(e) { log("keep_on error", e); }
}

function update_last_kept_from_slot(slotPath){
    try{
        var tries=0;
        var poll=new Task(function(){
            try{
                if(!sp(slotPath)) return;
                var hc=getInt("has_clip");
                var rec=getInt("is_recording");
                if(hc!==1 || rec===1){ tries++; if(tries<240) poll.schedule(50); return; }
                var cp=slotPath+" clip";
                if(!sp(cp)){ tries++; if(tries<240) poll.schedule(50); return; }
                sp(cp);
                var isAudio = getInt("is_audio_clip")|0;
                if(isAudio!==1){ lastKeptFile=""; return; }
                var p = getStr("file_path");
                if(!p || p.length<3){ tries++; if(tries<240) poll.schedule(50); return; }
                lastKeptFile = p;
                dlog("lastKeptFile:", lastKeptFile);
            }catch(e){}
        }, this);
        poll.schedule(60);
    }catch(e){}
}

function cancel_all_tasks(){ if(taskA){ taskA.cancel(); taskA=null; } if(taskB){ taskB.cancel(); taskB=null; } if(taskBInit){ taskBInit.cancel(); taskBInit=null; } }
function debug(v){ v=(v|0); DBG=v?1:0; }
function status(){
    log("status","running",running,"recordingActive",recordingActive,"bars",recordBars);
    log("host",hostIndex,"partner",partnerIndex,"slotA",slotA,"slotB",slotB);
    log("lastKeptFile", lastKeptFile?lastKeptFile:"(none)");
}
