import sys,json
from py_mini_racer import MiniRacer
c=MiniRacer()
c.eval("""
var clock=1000;Date.prototype.getTime=function(){return clock};var log=[];
var tasks=[],out=[];function outlet(){out.push([].slice.call(arguments,1).join(' '))}
function Task(f){this.schedule=function(ms){this.cancel();tasks.push({f:f,at:clock+(ms||0)})};this.cancel=function(){tasks=tasks.filter(function(t){return t.f!==f})}}
function step(){if(!tasks.length)return false;tasks.sort(function(a,b){return a.at-b.at});var t=tasks.shift();if(t.at>clock)clock=t.at;t.f();return true}
function run(until){while(tasks.length){tasks.sort(function(a,b){return a.at-b.at});if(until!==undefined&&tasks[0].at>until)break;step()}}
var obs=[],nid=1,VIEW={id:nid++};
function dv(name,ps,x){return Object.assign({id:nid++,name:name,can_have_chains:0,chains:0,ps:[['Device On',0,1,1,1]].concat(ps).map(function(p){return {id:nid++,name:p[0],min:p[1],max:p[2],value:p[3]||0,is_quantized:p[4]||0,dev:name}})},x||{})}
var saved={T1:1,M1:0,B1:64,T2:0,M2:0,B2:100,T3:60,M3:34,B3:64,T4:77,M4:90,B4:100,T8:0};
var C=['T1','M1','B1','T2','M2','B2','T3','M3','B3','T4','M4','B4','T8'].map(function(n){var d=dv(n,[['Input',0,127,saved[n]]]);return d});C.push(dv('[TN] Dial Follower',[]));
var nd=dv('[TN] Note Dropper',[['Probability',0,100,100],['Coarse',0,8],['Fine',0,127]]),mi=dv('[TN] Mite',[['RndDrop',0,100],['Seed Fine',0,127],['Seed Coarse',0,8],['Step',50,1000,50],['Step',0,11,4,1]]),
mo=dv('[TN] Morphling MIDI',[['Morph',0,127]]),mol=dv('MOLECULAR 1.1',[['CycleA',1,32,4],['CycleB',1,32,3],['Fader',0,100,100],['Loop',0,6,1],['Rate sec',0,1,1],['Rate',0,13,6,1]]),
arp=dv('Arpeggiator',[['Style',0,17,0,1],['Offset',-8,8],['Synced Rate',0,13,6,0],['Gate',1,200,50],['Transp. Steps',0,8],['Transp. Dist.',-24,24,12]]),
as=dv('[TN] Auto Strum',[['Crescendo',-100,100],['Direction',0,3,0,1],['Looseness',0,40],['Strum Time',0,400,80],['Tension',-100,100]]),
pm=dv('[TN] Instrument Rack Power Manager',[['instrument_selector',0,127]]),rk=dv('Instrument Rack',[],{can_have_chains:1,chains:68}),mol2=dv('MOLECULAR 1.1',[['CycleA',1,32,4],['Rate',0,13,6,1]]);
var TR=[{id:nid++,name:'control',d:C},{id:nid++,name:'INSTRUMENT',d:[nd,mi,mo,mol,arp,as,pm,rk]},{id:nid++,name:'old',d:[mol2]}],sel=1;
function res(p){var m;if(p==='this_device')p='live_set tracks 0 devices '+(C.length-1);if(p==='live_set view')return VIEW;if(p==='live_set view selected_track')return TR[sel];
 if(m=/^id (\\d+)$/.exec(p))return byId(+m[1]);if(!(m=/^live_set tracks (\\d+)(?: devices (\\d+)(?: parameters (\\d+))?)?$/.exec(p)))return null;var t=TR[+m[1]];if(!t||m[2]===undefined)return t;var d=t.d[+m[2]];if(!d||m[3]===undefined)return d;return d.ps[+m[3]]}
function each(f){TR.forEach(function(t,i){f(t,'live_set tracks '+i);t.d.forEach(function(d,j){f(d,'live_set tracks '+i+' devices '+j);d.ps.forEach(function(q,k){f(q,'live_set tracks '+i+' devices '+j+' parameters '+k)})})})}
function byId(i){var r=null;each(function(o){if(o.id===i)r=o});return r} function pathOf(x){var r='';each(function(o,p){if(o===x)r=p});return r}
function LiveAPI(cb,path){var s=this,o=null;Object.defineProperty(s,'path',{set:function(p){o=res(p)||null}});Object.defineProperty(s,'id',{set:function(i){o=byId(+i)},get:function(){return o?String(o.id):'0'}});Object.defineProperty(s,'unquotedpath',{get:function(){return pathOf(o)}});
 Object.defineProperty(s,'property',{set:function(p){if(p){obs.push({o:o,cb:cb,p:p});cb([p,o.value||0])}}});s.get=function(k){return [o[k]]};s.getcount=function(k){return k==='devices'?o.d.length:k==='parameters'?o.ps.length:(o.chains||0)};s.set=function(k,v){log.push(o.dev+':'+o.name+'='+v);o[k]=v};if(path)s.path=path}
function emit(n,v){var q=C.filter(function(d){return d.name===n})[0].ps[1];q.value=v;obs.forEach(function(x){if(x.o===q)x.cb(['value',v])})}
function turn(n,v){clock+=1000;emit(n,v);run()}
function P(d,n){return d.ps.filter(function(q){return q.name===n})[0].value} function on(){return [mol,arp,as].map(function(d){return P(d,'Device On')}).join('')}
""")
c.eval(open(sys.argv[1],encoding='utf-8').read()); c.eval("bang();run(1600)"); bad=[]
def ck(n,e,w):
    a=c.eval(e); print('ok ' if a==w else 'BAD',n,a); a==w or bad.append(n)
c.eval("clock=2000;emit('T1',1);emit('T2',0);emit('T3',60);emit('B3',64);emit('T1',5);clock=2100;emit('T1',1);run(3000)")
ck('ignores loading bursts before settle',"log.length===0 && P(nd,'Probability')===100",True)
c.eval("clock=7500;step();clock=7600;emit('T1',2);clock=7700;emit('T1',1);run(8000)")
ck('stall delays settle and still ignores dial updates',"log.length===0 && P(nd,'Probability')===100",True)
c.eval("run()")
ck('starts without changing anything',"log.length",0); ck('status',"out[out.length-1]",'status INSTRUMENT: 12 dials active')
c.eval("turn('T1',1);turn('T2',0);turn('T3',60);turn('B3',64)")
ck('ignores unchanged dial reports after settle',"log.length===0 && P(nd,'Probability')===100",True)
c.eval("turn('T1',127);turn('T1',0);turn('T1',127)")
ck('real moves work after settle',"P(nd,'Probability')===100 && P(nd,'Device On')===1",True)
c.eval("turn('T1',0)")
ck('T1=0 disables Note Dropper',"P(nd,'Device On')",0)
c.eval("turn('T1',1)")
ck('T1=1 enables Note Dropper at 0%',"P(nd,'Device On')===1 && P(nd,'Probability')===0",True)
c.eval("turn('T2',1);turn('T2',0)")
ck('T2=0 disables Mite',"P(mi,'Device On')",0)
c.eval("turn('T2',1)")
ck('T2=1 enables Mite at RndDrop 100%',"P(mi,'Device On')===1 && P(mi,'RndDrop')===100",True)
for v,o,m,a in((0,'000',6,6),(1,'100',13,6),(63,'100',0,6),(64,'010',0,13),(121,'010',0,0),(122,'001',0,0),(127,'001',0,0),(0,'000',0,0),(100,'010',0,5),(30,'100',7,5)):
    c.eval(f"log=[];turn('M3',{v})"); ck(f'rate {v}',f"on()+' '+P(mol,'Rate')+' '+P(arp,'Synced Rate')",f'{o} {m} {a}')
ck('M3=0 status',"turn('M3',0);out[out.length-1]",'status Playing: Off')
ck('old one is off before new one is on',"turn('M3',30);log=[];turn('M3',127);log.filter(function(x){return /Device On/.test(x)}).join('|')",'MOLECULAR 1.1:Device On=0|[TN] Auto Strum:Device On=1')
for d,v in(('T3',127),('T4',0),('M4',127),('B3',127),('B4',127),('T1',1),('T2',127),('M2',127),('B2',127)): c.eval(f"turn('{d}',{v})")
ck('MOLECULAR',"[P(mol,'CycleA'),P(mol,'CycleB'),P(mol,'Fader'),P(mo,'Morph'),P(mol,'Loop')].join()",'32,1,100,127,6')
ck('Arpeggiator',"[P(arp,'Transp. Steps'),P(arp,'Transp. Dist.'),P(arp,'Gate'),P(arp,'Style'),P(arp,'Offset')].join()",'8,-24,200,17,8')
ck('Auto Strum',"[P(as,'Strum Time'),P(as,'Tension'),P(as,'Crescendo'),P(as,'Direction'),P(as,'Looseness')].join()",'400,-100,100,3,40')
ck('columns 1 and 2',"[P(nd,'Probability'),P(nd,'Device On'),P(mi,'RndDrop'),P(mi,'Device On'),mi.ps[5].value,mi.ps[4].value,P(mi,'Seed Coarse')].join()",'0,1,0,1,0,50,8')
ck('M2=0 sets Mite Step to 11',"turn('M2',0);mi.ps[5].value",11)
c.eval("sel=2;obs.forEach(function(x){if(x.p==='selected_track')x.cb(['selected_track'])});run();turn('M3',127)"); ck('track without the arps is not switched off',"P(mol2,'Device On')",1)
c.eval("turn('M3',0)"); ck('M3=0 turns off mol2 on old track',"P(mol2,'Device On')",0)
c.eval("turn('M3',63)"); ck('but its rate still works',"P(mol2,'Device On')===1 && P(mol2,'Rate')===0",True); ck('and the other track is untouched',"on()",'001')
print('FAILED' if bad else 'ALL PASSED',bad)
