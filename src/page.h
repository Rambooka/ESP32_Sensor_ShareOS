// Part of main.cpp (included there once): the page a browser gets at
// http://<board>/. It only shows things: the values, the last two hours, the
// board, and on ESP32 boards the rules and what they did. The page fetches
// /info, /history, /rules and /rules/log from the board it came from; nothing
// is loaded from elsewhere.
// Rules are set up in the SensorBoard Logic app on the NAS, not here.

static const char PAGE_HTML[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Sensor</title>
<style>
:root{color-scheme:light dark;--bg:#f3f4f6;--card:#fff;--line:#d8dce2;--text:#1b1f24;--muted:#5f6b7a;--ok:#1a7f37;--warn:#9a6700;--err:#cf222e}
@media(prefers-color-scheme:dark){:root{--bg:#0d1117;--card:#161b22;--line:#30363d;--text:#e6edf3;--muted:#8b949e;--ok:#3fb950;--warn:#d29922;--err:#f85149}}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--text);font:15px/1.45 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
main{max-width:860px;margin:0 auto;padding:16px;display:grid;gap:14px}
header{display:flex;flex-wrap:wrap;align-items:baseline;gap:6px 14px}
h1{font-size:22px;margin:0}
h2{font-size:14px;margin:0 0 8px;color:var(--muted);font-weight:600}
.card{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:12px 14px;min-width:0}
.tiles{display:grid;grid-template-columns:repeat(auto-fit,minmax(130px,1fr));gap:10px}
.tile b{display:block;font-size:26px;font-weight:600;font-variant-numeric:tabular-nums}
.tile span,.muted{color:var(--muted);font-size:13px}
dl{display:grid;grid-template-columns:auto 1fr;gap:3px 16px;margin:0}
dt{color:var(--muted);font-size:13px}
dd{margin:0;overflow-wrap:anywhere}
.scroll{overflow-x:auto}
table{width:100%;border-collapse:collapse}
th,td{text-align:left;padding:7px 12px 7px 0;border-bottom:1px solid var(--line);vertical-align:top}
th{color:var(--muted);font-size:12px;font-weight:500;white-space:nowrap}
tr:last-child td{border-bottom:0}
td.t{white-space:nowrap;font-variant-numeric:tabular-nums}
.badge{display:inline-block;padding:0 8px;border-radius:999px;border:1px solid currentColor;font-size:12px;font-weight:600;white-space:nowrap;color:var(--muted)}
.ok{color:var(--ok)}.warn{color:var(--warn)}.err{color:var(--err)}
.sub{display:block;color:var(--muted);font-size:13px}
.bars{display:inline-flex;align-items:flex-end;gap:2px;height:14px;margin-right:6px;vertical-align:-1px}
.bars i{width:4px;background:var(--line);border-radius:1px}
.bars i.on{background:var(--ok)}
.graphs{display:grid;grid-template-columns:repeat(auto-fit,minmax(260px,1fr));gap:6px 18px}
.graphs svg{display:block;width:100%;height:auto}
.graphs polyline{fill:none;stroke:var(--ok);stroke-width:2;stroke-linejoin:round;stroke-linecap:round}
.graphs line{stroke:var(--line)}
.graphs text{fill:var(--muted);font-size:11px}
@media(max-width:560px){#rules-card thead{display:none}#rules tr{display:block;padding:8px 0;border-bottom:1px solid var(--line)}#rules tr:last-child{border-bottom:0}#rules td{display:block;border:0;padding:2px 0}}
</style></head><body><main>
<header><h1 id="room">Sensor</h1><span id="line" class="muted">asking the board…</span></header>
<div class="tiles" id="tiles"></div>
<p class="muted" id="comfort" hidden></p>
<div class="card" id="graph-card" hidden><h2 id="graph-title">The last two hours</h2><div class="graphs" id="graphs"></div></div>
<div class="card" id="rules-card" hidden><h2 id="rules-title">Rules</h2><div class="scroll"><table>
<thead><tr><th>Rule</th><th>State</th><th>Last at the device</th></tr></thead><tbody id="rules"></tbody></table></div></div>
<div class="card" id="log-card" hidden><h2>What the rules did since the board started</h2><div class="scroll"><table>
<thead><tr><th>When</th><th>Rule</th><th>What</th><th>Value</th><th>Details</th></tr></thead><tbody id="log"></tbody></table></div></div>
<div class="card"><h2>Board</h2><dl id="board"></dl></div>
<p class="muted" id="foot">This page only shows things and refreshes every 15 seconds.</p>
</main><script>
'use strict';
const $=(id)=>document.getElementById(id);
const esc=(s)=>String(s==null?'':s).replace(/[&<>'"]/g,(c)=>'&#'+c.charCodeAt(0)+';');
const KINDS={temperature:['Temperature','°C'],humidity:['Humidity','%'],dewpoint:['Dew point','°C'],pressure:['Air pressure','hPa'],rssi:['WiFi signal','dBm']};
const WHAT={rules:'new rules',started:'rule started',ended:'rule ended',set:'device switched',already:'device was already so',failed:'failed',would:'would have switched',test:'tried from the app',hold:'held by hand'};
const num=(v)=>String(Math.round(v*100)/100);
const hhmm=(m)=>String(Math.floor(m/60)).padStart(2,'0')+':'+String(m%60).padStart(2,'0');
const DAYS=['Sun','Mon','Tue','Wed','Thu','Fri','Sat'];
function days(mask){
  if(mask==null||mask===127)return '';
  if(mask===62)return 'Mon to Fri';
  if(mask===65)return 'Sat and Sun';
  return DAYS.filter((d,i)=>mask>>i&1).join(', ');
}
// one end of a rule's hours: a time, or sunrise / sunset with minutes before or after
function edge(r,side,sun){
  const kind=r[side+'_sun'],off=r[side+'_off']||0;
  if(!kind)return hhmm(r[side]);
  const at=kind==='rise'?sun.sunrise:sun.sunset;
  return (off?Math.abs(off)+' min '+(off<0?'before ':'after '):'')+(kind==='rise'?'sunrise':'sunset')+(at==null?'':' ('+hhmm(((at+off)%1440+1440)%1440)+' today)');
}
const clock=(t)=>new Date(t*1000).toLocaleTimeString([],{hour:'2-digit',minute:'2-digit',second:'2-digit'});
function span(s){return s<90?Math.round(s)+' s':s<5400?Math.round(s/60)+' min':s<172800?Math.round(s/3600)+' h':Math.round(s/86400)+' days';}
const badge=(cls,text)=>'<span class="badge '+cls+'">'+esc(text)+'</span>';
async function get(path){const r=await fetch(path,{cache:'no-store'});if(!r.ok)throw new Error(r.status);return r.json();}
function action(a,devices){
  const d=devices[a.dev],keys=Object.keys(a.dps||{});
  const what=keys.length===1&&a.dps[keys[0]]===true?'on':keys.length===1&&a.dps[keys[0]]===false?'off':'set to '+JSON.stringify(a.dps);
  return (d?d.name:'device')+' '+what;
}
function sentence(r,devices,sun){
  const k=KINDS[r.value]||[r.value,''],up=r.op==='above';
  let s='When the '+k[0].toLowerCase()+' '+(up?'goes above':'falls below')+' '+num(r.limit)+' '+k[1];
  if(r.for)s+=' for '+span(r.for);
  s+=': '+(r.then.map((a)=>action(a,devices)).join(', ')||'nothing')+'. ';
  s+=(r.after.length?r.after.map((a)=>action(a,devices)).join(', '):'Ends')+' when it is back '+(up?'below':'above')+' '+num(r.back)+' '+k[1];
  s+=r.from>=0?', or at '+edge(r,'to',sun)+'. Only between '+edge(r,'from',sun)+' and '+edge(r,'to',sun)+'.':'.';
  if(days(r.days))s+=' Only on '+days(r.days)+'.';
  return s;
}
const mmss=(s)=>Math.floor(s/60)+':'+String(Math.floor(s%60)).padStart(2,'0');
// what a rule is waiting for, as far as the board can tell
function waits(r,k){
  if(!r.enabled||r.hold)return '';
  const side=r.op==='above'?'above':'below';
  if(r.state==='active'&&r.since!=null&&r.since<r.min_on)return 'stays on at least '+span(r.min_on-r.since)+' more';
  if(r.state==='waiting'&&r.past!=null){
    const left=Math.max(r.for-r.past,r.since==null?0:r.min_off-r.since);
    return left>0?'starts in '+span(left)+' if it stays '+side+' '+num(r.limit)+' '+k[1]:'starting';
  }
  return '';
}
function state(r){
  const k=KINDS[r.value]||['',''];
  let b=!r.enabled?badge('','switched off'):r.failing?badge('err','device not reached'):r.state==='active'?badge('ok','active'+(r.since==null?'':' for '+span(r.since)))
    :r.state==='waiting'||r.state==='outside its hours'?badge('',r.state):badge('warn',r.state);
  if(r.hold)b+=' '+badge('warn','held '+(r.hold==='then'?'as at its start':'as at its end')+' for '+span(r.hold_left));
  if(r.dry)b+=' '+badge('warn','dry run');
  const w=waits(r,k);
  return b+(r.now==null?'':'<span class="sub">now '+num(r.now)+' '+esc(k[1])+'</span>')+(w?'<span class="sub">'+esc(w)+'</span>':'');
}
// one small graph of the board's own memory: a line, lowest and highest at the side
function graph(name,unit,values,step,age){
  const pts=values.map((v,i)=>[i,v]).filter((p)=>p[1]!=null);
  if(pts.length<2)return '';
  const W=320,H=90,L=4,R=46,T=8,B=16;
  let lo=Math.min(...pts.map((p)=>p[1])),hi=Math.max(...pts.map((p)=>p[1]));
  if(hi-lo<1){const mid=(hi+lo)/2;lo=mid-0.5;hi=mid+0.5;}
  const n=values.length-1,x=(i)=>L+(n?i/n:0)*(W-L-R),y=(v)=>T+(hi-v)/(hi-lo)*(H-T-B);
  // a gap where the sensor gave nothing
  const runs=[];let last=-2;
  pts.forEach((p)=>{if(p[0]!==last+1)runs.push([]);runs[runs.length-1].push(x(p[0]).toFixed(1)+','+y(p[1]).toFixed(1));last=p[0];});
  const mins=Math.round((n*step+age)/60);
  return '<div><span class="muted">'+esc(name)+'</span><svg viewBox="0 0 '+W+' '+H+'" role="img" aria-label="'+esc(name+' of the last '+mins+' minutes')+'">'
    +'<line x1="'+L+'" x2="'+(W-R)+'" y1="'+(H-B)+'" y2="'+(H-B)+'"/>'
    +runs.map((r)=>'<polyline points="'+r.join(' ')+'"/>').join('')
    +'<text x="'+(W-R+6)+'" y="'+(T+4)+'">'+esc(num(hi))+' '+esc(unit)+'</text><text x="'+(W-R+6)+'" y="'+(H-B)+'">'+esc(num(lo))+' '+esc(unit)+'</text>'
    +'<text x="'+L+'" y="'+(H-3)+'">'+mins+' min ago</text><text x="'+(W-R)+'" y="'+(H-3)+'" text-anchor="end">now</text></svg></div>';
}
function showHistory(h){
  const html=graph('Temperature','°C',h.temperature,h.step,h.age)+graph('Humidity','%',h.humidity,h.step,h.age);
  $('graph-card').hidden=!html;
  $('graphs').innerHTML=html;
  const mins=Math.round(((h.temperature.length-1)*h.step+h.age)/60);
  $('graph-title').textContent=mins>=115?'The last two hours':'Since the board started ('+mins+' min); it keeps two hours';
}
// the time until the values next go to the broker, counted down here between two reads
let publishAt=null;
function showPublish(){
  const el=$('publish');
  if(!el)return;
  if(publishAt==null){el.textContent='not connected to the broker';return;}
  const left=Math.max(0,Math.round((publishAt-Date.now())/1000));
  el.textContent=left?'in '+mmss(left):'now';
}
// how the air feels, by its dew point; damp air for long lets mould grow
function comfort(i){
  if(i.dewpoint==null)return '';
  const d=i.dewpoint,word=d<8?'dry air':d<16?'comfortable':d<19?'a little humid':d<22?'muggy':'very muggy';
  return 'The air is '+word+' (dew point '+num(d)+' °C).'+(i.humidity>=70?' At '+num(i.humidity)+' % humidity mould can grow if it stays so for hours.':'');
}
function bars(rssi){
  const n=rssi>=-60?4:rssi>=-70?3:rssi>=-80?2:rssi>=-90?1:0;
  return '<span class="bars" title="'+n+' of 4">'+[5,8,11,14].map((h,k)=>'<i style="height:'+h+'px"'+(k<n?' class="on"':'')+'></i>').join('')+'</span>';
}
let sun=null;   // sunrise and sunset of today, from /rules
function showInfo(i){
  document.title=i.room+' – sensor';
  $('room').textContent=i.room;
  const range=(lo,hi,unit)=>lo==null?'':(i.today?'today ':'since the start ')+num(lo)+' to '+num(hi)+' '+unit;
  const tiles=['temperature','humidity','dewpoint','pressure'].filter((k)=>i[k]!=null).map((k)=>[KINDS[k][0],num(i[k])+' '+KINDS[k][1],
    k==='temperature'?range(i.t_low,i.t_high,'°C'):k==='humidity'?range(i.h_low,i.h_high,'%'):'']);
  tiles.push(['WiFi signal',i.rssi+' dBm','']);
  $('tiles').innerHTML=tiles.map((t)=>'<div class="card tile"><b>'+esc(t[1])+'</b><span>'+esc(t[0])+'</span>'+(t[2]?'<span class="sub">'+esc(t[2])+'</span>':'')+'</div>').join('');
  $('comfort').textContent=comfort(i);
  $('comfort').hidden=!comfort(i);
  const facts=[['Firmware',i.version+' ('+i.type+', '+i.build+' build)'],['Chip and sensor',i.chip+', '+i.sensor],['Address',i.ip+' · '+i.mac],
    ['Running for',span(i.uptime)],['MQTT broker',i.mqtt?'connected':'not connected'],['Free memory',Math.round(i.heap/1024)+' KB']];
  if(i.clock!=null)facts.push(['Clock',i.clock?'set':'not set yet']);
  if(sun&&sun.sunrise!=null)facts.push(['Sun today','rises '+hhmm(sun.sunrise)+', sets '+hhmm(sun.sunset)]);
  if(i.reads!=null){
    facts.push(['Sensor',i.read_errors?i.read_errors+' of '+i.reads+' readings failed since the start':'every reading since the start worked ('+i.reads+')']);
    facts.push(['Last start',i.reset]);
  }
  $('board').innerHTML=facts.map((f)=>'<dt>'+esc(f[0])+'</dt><dd>'+esc(f[1])+'</dd>').join('')
    +'<dt>WiFi</dt><dd>'+bars(i.rssi)+esc(i.rssi+' dBm')+(i.wifi_drops==null?'':esc(i.wifi_drops?', lost '+i.wifi_drops+' time'+(i.wifi_drops===1?'':'s')+' since the start':', never lost since the start'))+'</dd>'
    +(i.publish_every?'<dt>Next values to the broker</dt><dd><span id="publish"></span> <span class="muted">(every '+esc(mmss(i.publish_every))+' min)</span></dd>':'');
  publishAt=i.publish_in==null?null:Date.now()+i.publish_in*1000;
  showPublish();
}
function showRules(j){
  $('rules-card').hidden=false;
  $('rules-title').innerHTML='Rules'+(j.paused?' '+badge('warn','paused: nothing is switched'):'');
  $('rules').innerHTML=j.rules.length?j.rules.map((r)=>'<tr><td><strong>'+esc(r.name)+'</strong><span class="sub">'+esc(sentence(r,j.devices,j))+'</span></td><td>'+state(r)+'</td><td>'+esc(r.note)+'</td></tr>').join('')
    :'<tr><td colspan="3" class="muted">No rules on this board. They are set up in the SensorBoard Logic app on the NAS.</td></tr>';
}
function showLog(j,names){
  $('log-card').hidden=!j.events.length;
  $('log').innerHTML=j.events.slice().reverse().map((e)=>'<tr><td class="t">'+(e.time?esc(clock(e.time)):'after '+esc(span(e.up)))+'</td><td>'+esc(names[e.rule]||e.rule)+'</td><td>'
    +badge(e.what==='failed'?'err':e.what==='would'?'warn':e.what==='started'||e.what==='set'?'ok':'',WHAT[e.what]||e.what)+'</td><td class="t">'+(e.value==null?'':esc(num(e.value)))+'</td><td>'+esc(e.note)+'</td></tr>').join('');
}
let busy=false;
async function refresh(){
  if(busy||document.hidden)return;
  busy=true;
  try{
    // one request after the other: the board serves one caller at a time
    const info=await get('/info');
    showInfo(info);
    if(info.publish_every)showHistory(await get('/history'));
    if(info.rules!=null){
      const rules=await get('/rules'),names={};
      rules.rules.forEach((r)=>{names[r.id]=r.name;});
      sun=rules;
      showRules(rules);
      showLog(await get('/rules/log'),names);
    }
    $('line').textContent='read at '+new Date().toLocaleTimeString();
    $('line').className='muted';
  }catch(e){
    $('line').textContent='the board does not answer';
    $('line').className='err';
  }
  busy=false;
}
refresh();
setInterval(refresh,15000);
setInterval(showPublish,1000);
document.addEventListener('visibilitychange',refresh);
</script></body></html>
)HTML";
