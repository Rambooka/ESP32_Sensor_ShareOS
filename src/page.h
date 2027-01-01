// Part of main.cpp (included there once): the page a browser gets at
// http://<board>/. It only shows things: the values, the board, and on ESP32
// boards the rules and what they did. The page fetches /info, /rules and
// /rules/log from the board it came from; nothing is loaded from elsewhere.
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
@media(max-width:560px){#rules-card thead{display:none}#rules tr{display:block;padding:8px 0;border-bottom:1px solid var(--line)}#rules tr:last-child{border-bottom:0}#rules td{display:block;border:0;padding:2px 0}}
</style></head><body><main>
<header><h1 id="room">Sensor</h1><span id="line" class="muted">asking the board…</span></header>
<div class="tiles" id="tiles"></div>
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
const WHAT={rules:'new rules',started:'rule started',ended:'rule ended',set:'device switched',already:'device was already so',failed:'failed',would:'would have switched',test:'tried from the app'};
const num=(v)=>String(Math.round(v*100)/100);
const hhmm=(m)=>String(Math.floor(m/60)).padStart(2,'0')+':'+String(m%60).padStart(2,'0');
const clock=(t)=>new Date(t*1000).toLocaleTimeString([],{hour:'2-digit',minute:'2-digit',second:'2-digit'});
function span(s){return s<90?Math.round(s)+' s':s<5400?Math.round(s/60)+' min':s<172800?Math.round(s/3600)+' h':Math.round(s/86400)+' days';}
const badge=(cls,text)=>'<span class="badge '+cls+'">'+esc(text)+'</span>';
async function get(path){const r=await fetch(path,{cache:'no-store'});if(!r.ok)throw new Error(r.status);return r.json();}
function action(a,devices){
  const d=devices[a.dev],keys=Object.keys(a.dps||{});
  const what=keys.length===1&&a.dps[keys[0]]===true?'on':keys.length===1&&a.dps[keys[0]]===false?'off':'set to '+JSON.stringify(a.dps);
  return (d?d.name:'device')+' '+what;
}
function sentence(r,devices){
  const k=KINDS[r.value]||[r.value,''],up=r.op==='above';
  let s='When the '+k[0].toLowerCase()+' '+(up?'goes above':'falls below')+' '+num(r.limit)+' '+k[1];
  if(r.for)s+=' for '+span(r.for);
  s+=': '+(r.then.map((a)=>action(a,devices)).join(', ')||'nothing')+'. ';
  s+=(r.after.length?r.after.map((a)=>action(a,devices)).join(', '):'Ends')+' when it is back '+(up?'below':'above')+' '+num(r.back)+' '+k[1];
  s+=r.from>=0?', or at '+hhmm(r.to)+'. Only between '+hhmm(r.from)+' and '+hhmm(r.to)+'.':'.';
  return s;
}
function state(r){
  const k=KINDS[r.value]||['',''];
  let b=!r.enabled?badge('','switched off'):r.failing?badge('err','device not reached'):r.state==='active'?badge('ok','active'+(r.since==null?'':' for '+span(r.since)))
    :r.state==='waiting'||r.state==='outside its hours'?badge('',r.state):badge('warn',r.state);
  if(r.dry)b+=' '+badge('warn','dry run');
  return b+(r.now==null?'':'<span class="sub">now '+num(r.now)+' '+esc(k[1])+'</span>');
}
function showInfo(i){
  document.title=i.room+' – sensor';
  $('room').textContent=i.room;
  const tiles=['temperature','humidity','dewpoint','pressure'].filter((k)=>i[k]!=null).map((k)=>[KINDS[k][0],num(i[k])+' '+KINDS[k][1]]);
  tiles.push(['WiFi signal',i.rssi+' dBm']);
  $('tiles').innerHTML=tiles.map((t)=>'<div class="card tile"><b>'+esc(t[1])+'</b><span>'+esc(t[0])+'</span></div>').join('');
  const facts=[['Firmware',i.version+' ('+i.type+', '+i.build+' build)'],['Chip and sensor',i.chip+', '+i.sensor],['Address',i.ip+' · '+i.mac],
    ['Running for',span(i.uptime)],['MQTT broker',i.mqtt?'connected':'not connected'],['Free memory',Math.round(i.heap/1024)+' KB']];
  if(i.clock!=null)facts.push(['Clock',i.clock?'set':'not set yet']);
  $('board').innerHTML=facts.map((f)=>'<dt>'+esc(f[0])+'</dt><dd>'+esc(f[1])+'</dd>').join('');
}
function showRules(j){
  $('rules-card').hidden=false;
  $('rules-title').innerHTML='Rules'+(j.paused?' '+badge('warn','paused: nothing is switched'):'');
  $('rules').innerHTML=j.rules.length?j.rules.map((r)=>'<tr><td><strong>'+esc(r.name)+'</strong><span class="sub">'+esc(sentence(r,j.devices))+'</span></td><td>'+state(r)+'</td><td>'+esc(r.note)+'</td></tr>').join('')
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
    if(info.rules!=null){
      const rules=await get('/rules'),names={};
      rules.rules.forEach((r)=>{names[r.id]=r.name;});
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
document.addEventListener('visibilitychange',refresh);
</script></body></html>
)HTML";
