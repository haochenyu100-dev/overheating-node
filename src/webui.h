#pragma once

// Board hosts its own AP so phones can connect directly. Whole page lives in flash; no internet or CDN required.
static const char WEBUI_HTML[] PROGMEM = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Overheat Warning Node</title>
<link rel="manifest" href="/manifest.json">
<link rel="icon" href="/icon.svg">
<meta name="theme-color" content="#0b0f14">
<meta name="apple-mobile-web-app-capable" content="yes">
<meta name="apple-mobile-web-app-status-bar-style" content="black-translucent">
<style>
:root{--bg:#0b0f14;--fg:#e6edf3;--dim:#8b98a5;--ok:#3fb950;--warn:#d29922;--bad:#f85149;--air:#4cc2ff;--con:#ff9f43}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--fg);font-family:system-ui,-apple-system,"Segoe UI",sans-serif;padding:14px;max-width:560px;margin:0 auto}
h1{font-size:13px;font-weight:600;margin:0 0 12px;color:var(--dim);letter-spacing:1px}
.card{background:#111820;border:1px solid #1d2733;border-radius:12px;padding:14px;margin-bottom:10px}
.big{font-size:58px;font-weight:700;line-height:1;letter-spacing:-2px;font-variant-numeric:tabular-nums}
.unit{font-size:18px;color:var(--dim);margin-left:4px}
.sub{color:var(--dim);font-size:13px;margin-top:6px}
.sub b{color:var(--fg);font-variant-numeric:tabular-nums}
.pill{display:inline-block;padding:3px 10px;border-radius:999px;font-size:12px;font-weight:700;margin-top:10px;background:#1d2733}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:12px 8px;margin-top:2px}
.k{color:var(--dim);font-size:11px;letter-spacing:.5px}
.v{font-size:17px;font-variant-numeric:tabular-nums;margin-top:2px}
button{width:100%;padding:13px;border-radius:10px;border:1px solid #263241;background:#16202b;color:var(--fg);font-size:15px;margin-top:8px}
button:active{background:#1d2a37}
canvas{width:100%;height:170px;display:block}
.legend{display:flex;gap:14px;font-size:12px;color:var(--dim);margin-top:6px}
.dot{display:inline-block;width:8px;height:8px;border-radius:50%;margin-right:5px;vertical-align:1px}
.act{display:flex;align-items:center;gap:8px;padding:9px 0;border-top:1px solid #1a2430}
.act:first-child{border-top:none}
.act .nm{width:86px;font-size:14px;white-space:nowrap}
.act .st{font-size:11px;color:#8b98a5;width:76px;white-space:nowrap}
.seg{display:flex;margin-left:auto;border:1px solid #263241;border-radius:9px;overflow:hidden}
.seg b{padding:7px 9px;font-size:12px;font-weight:600;color:#8b98a5;background:#111820;cursor:pointer;white-space:nowrap}
.seg b.on{background:#1f6feb;color:#fff}
.seg b.on.auto{background:#2ea043}
.seg b.on.off{background:#30363d;color:#e6edf3}
.tag{font-size:10px;padding:1px 5px;border-radius:6px;background:#1d2733;color:#8b98a5;margin-left:4px;white-space:nowrap}
</style></head><body>
<h1>OVERHEAT NODE · LAN Direct <span id="simtag" style="color:#d29922"></span></h1>

<div class="card">
  <div><span class="big" id="air">--.-</span><span class="unit">°C</span></div>
  <div class="sub">Air Temp · Probe <b id="con">--.-</b> °C · RH <b id="rh">--</b> %</div>
  <div><span class="pill" id="pill">Waiting for data</span></div>
  <div class="sub" id="sens" style="margin-top:10px;font-size:11px">Sensors --</div>
  <div class="sub" id="netinfo" style="margin-top:6px;font-size:11px;line-height:1.5">Fixed AP http://192.168.4.1 · LAN IP loading...</div>
</div>

<div class="card">
  <div class="sub" style="margin:0">Thermal Comfort</div>
  <div style="display:flex;align-items:baseline;gap:10px;margin-top:6px">
    <span id="cfz" style="font-size:30px;font-weight:700">--</span>
    <span class="sub" id="cfwhy" style="margin:0;font-size:12px">Waiting for data</span>
  </div>
</div>

<div class="card">
  <div class="grid">
    <div><div class="k">WBGT</div><div class="v" id="wbgt">--</div></div>
    <div><div class="k">Heat Index</div><div class="v" id="hi">--</div></div>
    <div><div class="k">Dew Point</div><div class="v" id="dew">--</div></div>
    <div><div class="k">Illuminance</div><div class="v" id="lux">--</div></div>
    <div><div class="k">Warming Rate</div><div class="v" id="sl">--</div></div>
    <div><div class="k">ETA to Threshold</div><div class="v" id="eta">--</div></div>
  </div>
</div>

<div class="card">
  <canvas id="c"></canvas>
  <div class="legend">
    <span><span class="dot" style="background:var(--air)"></span>Air</span>
    <span><span class="dot" style="background:var(--con)"></span>Probe</span>
    <span style="margin-left:auto" id="span">Last 10 min</span>
  </div>
</div>

<div class="card">
  <div class="k" style="margin-bottom:6px">Actuators · Device Control</div>
  <div id="acts"><div class="sub" style="margin:0;font-size:12px">Waiting for data</div></div>
  <div class="sub" id="actnote" style="margin-top:9px;font-size:11px;line-height:1.6">--</div>
</div>

<button id="btnMute">Toggle Buzzer</button>
<button id="btnPush">Test Mobile Push</button>

<details class="card" style="margin-top:10px">
  <summary style="cursor:pointer;color:var(--dim);font-size:12px;font-weight:600;list-style:none">▸ Live Demo &amp; Debug (Works Offline)</summary>
  <div class="sub" style="font-size:11px;margin-top:8px;line-height:1.5">No serial connection needed: toggle simulated heating, sensor FAIL injection, or full-channel alarm tests directly from your phone.</div>
  <button id="btnSim">Simulated Heating: OFF (Tap to Enable)</button>
  <button id="btnInj">Sensor Fault Injection: OFF (Tap to Simulate Drop)</button>
  <button id="btnPushAll" style="border-color:#5a2323;color:#ff9b96">Full-Channel Alarm Test (SMS / Voice)</button>
</details>

<script>
const CAP=600, A=[], C=[];   // 600 pts x 1 s = 10 min, matching the firmware slope window
let THW=27, THA=29.5;
let SL=null;   // Latest warming rate °C/min (computed by firmware; frontend only draws reference line)
const $=id=>document.getElementById(id);
const cv=$('c'), cx=cv.getContext('2d');

function fit(){
  const r=window.devicePixelRatio||1;
  cv.width=cv.clientWidth*r; cv.height=cv.clientHeight*r;
  cx.setTransform(r,0,0,r,0,0);
}
window.addEventListener('resize',()=>{fit();draw();});

function n(v,d=1){ return (v===null||v===undefined||isNaN(v))?'--':Number(v).toFixed(d); }

function draw(){
  const w=cv.clientWidth, h=cv.clientHeight;
  cx.clearRect(0,0,w,h);
  const all=[...A,...C].filter(v=>v!==null);
  let lo=Math.min(...all), hi=Math.max(...all);
  if(!all.length){ lo=20; hi=30; }
  if(hi-lo<2){ const m=(hi+lo)/2; lo=m-1; hi=m+1; }
  const pad=(hi-lo)*0.15; lo-=pad; hi+=pad;

  cx.strokeStyle='#1d2733'; cx.lineWidth=1;
  for(let i=0;i<=3;i++){
    const y=h*i/3;
    cx.beginPath(); cx.moveTo(0,y); cx.lineTo(w,y); cx.stroke();
    cx.fillStyle='#56606b'; cx.font='10px system-ui';
    cx.fillText((hi-(hi-lo)*i/3).toFixed(1),2,y+10);
  }

  // Dashed threshold lines: make "distance to alarm" immediately visible rather than a flat line
  function thr(label,val,color){
    if(val==null||val<lo||val>hi) return;
    const y=h*(hi-val)/(hi-lo);
    cx.save(); cx.setLineDash([4,4]); cx.strokeStyle=color; cx.lineWidth=1;
    cx.beginPath(); cx.moveTo(0,y); cx.lineTo(w,y); cx.stroke(); cx.restore();
    cx.fillStyle=color; cx.font='9px system-ui';
    cx.fillText(label, w-cx.measureText(label).width-2, y-3);
  }
  thr('WARN '+THW.toFixed(1), THW, '#d29922');
  thr('ALARM '+THA.toFixed(1), THA, '#f85149');

  function line(arr,color){
    const n=arr.length; if(!n) return;
    cx.strokeStyle=color; cx.lineWidth=2; cx.beginPath();
    let started=false, lx=0, ly=0;
    for(let i=0;i<n;i++){
      const v=arr[i]; if(v===null) continue;
      const x = n>1 ? w*i/(n-1) : w;
      const y = h*(hi-v)/(hi-lo);
      if(!started){ cx.moveTo(x,y); started=true; } else cx.lineTo(x,y);
      lx=x; ly=y;
    }
    if(started){
      cx.stroke();
      cx.fillStyle=color; cx.beginPath(); cx.arc(lx,ly,3,0,7); cx.fill();   // Dot at current value
    }
  }
  line(A,'#4cc2ff'); line(C,'#ff9f43');

  // Fitted reference line: drawn from firmware slope (10-min OLS).
  // Solves "the number above and the curve below don't seem to match" --
  // the number is this line's slope; curve hugging it means good fit, divergence means a recent turn.
  if(SL!=null && A.length>10){
    const n=A.length;
    let last=null; for(let i=n-1;i>=0;i--){ if(A[i]!==null){ last=A[i]; break; } }
    if(last!=null){
      const valAt=i=>last + SL*((i-(n-1))/60);   // Seconds from now at index i -> convert to minutes
      const y0=h*(hi-valAt(0))/(hi-lo), y1=h*(hi-valAt(n-1))/(hi-lo);
      cx.save(); cx.setLineDash([5,4]); cx.strokeStyle='#d29922'; cx.lineWidth=1.5;
      cx.beginPath(); cx.moveTo(0,y0); cx.lineTo(w,y1); cx.stroke(); cx.restore();
    }
  }
}

async function tick(){
  try{
    const d=await (await fetch('/data',{cache:'no-store'})).json();
    const big=$('air');
    if(d.t==null){ big.textContent='--'; big.style.fontSize='34px'; big.style.color='#8b98a5'; }
    else { big.textContent=d.t.toFixed(1); big.style.fontSize='58px'; big.style.color='#e6edf3'; }
    $('con').textContent = n(d.ext);
    $('rh').textContent  = n(d.rh,0);
    $('wbgt').textContent= n(d.wbgt)+' °C';
    $('hi').textContent  = n(d.hi)+' °C';
    $('dew').textContent = n(d.dew)+' °C';
    $('lux').textContent = n(d.lux,0)+' lx';
    $('sl').textContent  = (d.sl==null?'--':(d.sl>0?'+':'')+d.sl.toFixed(2))+' °C/min';
    SL = d.sl;
    $('eta').textContent = d.eta==null?'--':d.eta.toFixed(1)+' min';

    const p=$('pill'), m=d.mode||'--';
    // FAIL = air channel failed (not "room temp is fine"). Must use a distinct color from NORMAL,
    // otherwise a broken sensor would make the page look healthy.
    p.textContent = (m==='FAIL') ? 'SENSOR FAIL' : (d.t==null ? 'NO AIR SENSOR' : m);
    p.style.background = (m==='ALARM')?'#f85149':(m==='WARNING')?'#d29922'
                       :(m==='FAIL')?'#8957e5':(d.t==null?'#1d2733':'#2ea043');
    p.style.color = (d.t==null||d.mode==='NORMAL')?'#e6edf3':'#0b0f14';

    $('cfz').textContent = d.cfz || '--';
    $('cfwhy').textContent = (d.dew==null?'Dew --':'Dew '+d.dew.toFixed(1)+' °C')
      + ' · ' + (d.p==null?'Pressure --':d.p.toFixed(0)+' hPa')
      + ' · ' + (d.lux==null?'Lux --':d.lux.toFixed(0)+' lx');
    $('simtag').textContent = d.sim ? '· SIMULATED' : '';
    renderActs(d.act);
    $('btnMute').textContent = d.mute ? 'Buzzer: MUTED (Tap to Unmute)' : 'Buzzer: ACTIVE (Tap to Mute)';
    $('btnSim').textContent  = d.sim  ? 'Simulated Heating: ON [SIM] (Tap for Live)' : 'Simulated Heating: OFF (Tap to Enable)';
    $('btnInj').textContent  = d.inj  ? 'Sensor Fault Injection: ACTIVE (Tap to Restore)' : 'Sensor Fault Injection: OFF (Tap to Simulate Drop)';

    if(typeof d.warn==='number') THW=d.warn;
    if(typeof d.alarm==='number') THA=d.alarm;
    if(d.sens){
      const nm=[d.akind===2?'SHT40':'AHT20','BH1750','DS18B20','OLED'];
      $('sens').innerHTML = nm.map((k,i)=>
        '<span style="margin-right:11px;color:'+(d.sens[i]==='1'?'#3fb950':'#4a545f')+'">'
        +(d.sens[i]==='1'?'●':'○')+' '+k+'</span>').join('')
        // Cloud status shown separately: it's an uplink status, not a sensor
        + '<span style="color:'+(d.mqtt==='online'?'#3fb950':'#4a545f')+'">'
        + (d.mqtt==='online'?'☁ Cloud Online':'☁ Cloud Offline') + '</span>';
    }
    const ni=$('netinfo');
    if(ni){
      const ip=d.ip||'';
      const lanHtml=ip
        ? '<a href="http://'+ip+'" style="color:#4cc2ff;text-decoration:none">http://'+ip+'</a>'
        : '<span style="color:#56606b">No WAN Hotspot</span>';
      ni.innerHTML='Fixed AP <b style="color:#e6edf3">192.168.4.1</b> · LAN '+lanHtml
        + (typeof d.ntf==='number' ? ' · Sent <b>'+d.ntf+'</b>' : '');
    }

    A.push(d.t==null?null:d.t); C.push(d.ext==null?null:d.ext);
    if(A.length>CAP){A.shift();C.shift();}
    const secs=A.length;
    $('span').textContent='Last '+(secs<60?secs+' s':Math.floor(secs/60)+' m '+String(secs%60).padStart(2,'0')+' s');
    draw();
  }catch(e){}
}

/* ---- Actuator card ----------------------------------------------------------
   Three modes: OFF / AUTO / ON. AUTO is driven by the firmware state machine
   (fan on warning, AC on alarm, dehumidifier on dew point); UI only displays
   and sends intent without deciding for the board.
   Interlock: turning fan/AC from AUTO to OFF during alarm returns locked and
   requires a second confirmation click. */
const ACT_NAMES=['Fan','AC','Dehumidifier','Aux Relay'];
const ACT_PINS=[18,21,3,10];
let actPending={};
async function actSet(i,m,confirm){
  actPending['b'+i+m]=true; renderActsFromCache();
  try{
    const r=await fetch('/act?i='+i+'&m='+m+(confirm?'&c=1':''));
    const j=await r.json();
    if(j.r==='locked'){
      if(window.confirm('System is in ALARM state. Turning off '+ACT_NAMES[i]+' may expose occupants to high heat. Force OFF?')){
        await fetch('/act?i='+i+'&m='+m+'&c=1');
      }
    }
  }catch(e){}
  actPending={};
  tick();
}
function renderActs(a){
  if(!a) return;
  window.__act=a;
  renderActsFromCache();
}
function renderActsFromCache(){
  const a=window.__act; if(!a) return;
  const box=$('acts');
  box.innerHTML=a.map(s=>{
    const wired=s.e===1;
    const seg=[0,1,2].map(m=>{
      const lab=['OFF','AUTO','ON'][m];
      const cls='seg-b'+(s.m===m?' on'+(m===0?' off':(m===1?' auto':'')):'');
      return '<b class="'+cls+'" onclick="actSet('+s.i+','+m+',0)">'+lab+'</b>';
    }).join('');
    const st=(s.s?'ON':'OFF');
    return '<div class="act"><span class="nm">'+ACT_NAMES[s.i]+'</span>'
      +'<span class="st" style="color:'+(s.s?'#3fb950':'#8b98a5')+'">'+st+' · G'+ACT_PINS[s.i]+'</span>'
      +'<div class="seg">'+seg+'</div>'
      +(wired?'':'<span class="tag">Reserved</span>')
      +'</div>';
  }).join('');
  const anyWired=a.some(s=>s.e===1);
  $('actnote').innerHTML = anyWired
    ? 'Actuators connected (simulated): levels shown above reflect actual GPIO pin states.'
    : 'Actuators not installed: commands are sent to reserved pins; display reflects actual GPIO levels (currently LOW). '
      + 'Connect a relay module to drive real equipment.';
}
$('btnMute').onclick=async()=>{ try{ await fetch('/mute'); tick(); }catch(e){} };
$('btnPush').onclick=async()=>{
  const b=$('btnPush');
  b.textContent='Sending test push...';
  try{
    const j=await (await fetch('/notify/test',{cache:'no-store'})).json();
    b.textContent=j.queued ? 'Test push queued (check WeChat/App/Email)' : ('Push disabled ('+(j.cfg||'off')+')');
  }catch(e){ b.textContent='Push request failed, tap to retry'; }
  setTimeout(()=>{ b.textContent='Test Mobile Push'; tick(); }, 3500);
};
$('btnSim').onclick=async()=>{ try{ await fetch('/demo/sim',{cache:'no-store'}); tick(); }catch(e){} };
$('btnInj').onclick=async()=>{ try{ await fetch('/demo/fail',{cache:'no-store'}); tick(); }catch(e){} };
$('btnPushAll').onclick=async()=>{
  if(!window.confirm('This will trigger a full-channel alarm test (including SMS and voice call, consuming PushPlus credits). Send anyway?')) return;
  const b=$('btnPushAll');
  b.textContent='Full-channel alarm queued...';
  try{
    const j=await (await fetch('/notify/test?alarm=1',{cache:'no-store'})).json();
    b.textContent=j.queued ? 'Queued (check voice call / SMS)' : ('Push disabled ('+(j.cfg||'off')+')');
  }catch(e){ b.textContent='Request failed, tap to retry'; }
  setTimeout(()=>{ b.textContent='Full-Channel Alarm Test (SMS / Voice)'; tick(); }, 4500);
};

// Board has no RTC: send local time so it can timestamp CSV rows with wall-clock time.
// Sent once per page load (firmware replies ok); re-syncs on each refresh.
(async ()=>{ try{
  const r = await fetch('/time?e='+Math.floor(Date.now()/1000), {cache:'no-store'});
  const t = await r.text();
  const el = $('simtag');
  if(el && t==='ok') el.textContent = (el.textContent?el.textContent+' ':'')+'· Time Synced';
}catch(e){} })();

fit(); draw();
tick();
setInterval(tick,1000);

// PWA offline shell: only HTTPS / localhost is a secure context; LAN http is rejected
// by browsers, so fail silently here instead of spamming console errors.
if('serviceWorker' in navigator && isSecureContext){
  navigator.serviceWorker.register('/sw.js').catch(()=>{});
}
</script>
</body></html>)HTML";
