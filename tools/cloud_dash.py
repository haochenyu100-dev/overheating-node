#!/usr/bin/env python3
"""Cloud dashboard: subscribe to MQTT and serve a large-screen web page locally.

    python tools/cloud_dash.py --port 8080
    Open http://127.0.0.1:8080 in a browser

Purpose: live demo of the "device -> cloud -> dashboard" pipeline and screenshots for the report.
Subscribe-only, sends no commands; disconnecting or closing it does not affect the board (edge-first bypass principle).
"""
import argparse
import json
import threading
import time
from collections import deque
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import paho.mqtt.client as mqtt

STATE = {
    "last": None,          # Latest message
    "wall": None,          # Receive timestamp
    "count": 0,
    "hist": deque(maxlen=240),   # (epoch, t, mode)
    "connected": False,
}
LOCK = threading.Lock()

PAGE = """<!doctype html><html lang="en"><head><meta charset="utf-8">
<title>Cloud Dashboard · Overheat Warning Node</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>
:root{--bg:#070a0f;--card:#101822;--fg:#e6edf3;--dim:#7f8b99;--ok:#3fb950;--warn:#d29922;--bad:#f85149;--air:#4cc2ff}
*{box-sizing:border-box}body{margin:0;background:radial-gradient(1200px 600px at 20% -10%,#12202e,#070a0f);color:var(--fg);
font-family:system-ui,-apple-system,"Segoe UI",sans-serif;padding:26px;max-width:1080px;margin:0 auto}
h1{font-size:14px;letter-spacing:2px;color:var(--dim);margin:0 0 18px}
.badge{float:right;font-size:12px;padding:4px 12px;border-radius:999px;background:#16202b;border:1px solid #23303f}
.grid{display:grid;grid-template-columns:1.1fr 1fr;gap:16px}
.card{background:linear-gradient(180deg,#111a24,#0d141d);border:1px solid #1c2733;border-radius:16px;padding:18px}
.big{font-size:86px;font-weight:800;line-height:.95;letter-spacing:-4px;font-variant-numeric:tabular-nums}
.unit{font-size:24px;color:var(--dim);margin-left:6px}
.pill{display:inline-block;padding:5px 14px;border-radius:999px;font-size:13px;font-weight:700;margin-top:14px}
.kv{display:grid;grid-template-columns:1fr 1fr;gap:14px 10px;margin-top:4px}
.k{color:var(--dim);font-size:11px;letter-spacing:1px}.v{font-size:22px;font-variant-numeric:tabular-nums}
canvas{width:100%;height:210px;display:block;margin-top:6px}
.foot{color:var(--dim);font-size:12px;margin-top:14px}
</style></head><body>
<h1>CLOUD DASHBOARD · OVERHEAT WARNING NODE <span class="badge" id="link">Connecting…</span></h1>
<div class="grid">
  <div class="card">
    <div><span class="big" id="t">--.-</span><span class="unit">°C</span></div>
    <div class="foot">Air Temp (AHT20) · Humidity <b id="rh">--</b> % · Comfort <b id="cfz">--</b></div>
    <div><span class="pill" id="mode">Waiting for data</span></div>
    <canvas id="chart"></canvas>
    <div class="foot" id="span">Last 0 pts</div>
  </div>
  <div class="card">
    <div class="kv">
      <div><div class="k">WBGT</div><div class="v" id="wbgt">--</div></div>
      <div><div class="k">Heat Index HI</div><div class="v" id="hi">--</div></div>
      <div><div class="k">Dew Point</div><div class="v" id="dew">--</div></div>
      <div><div class="k">Pressure hPa</div><div class="v" id="p">--</div></div>
      <div><div class="k">Illuminance lx</div><div class="v" id="lux">--</div></div>
      <div><div class="k">Heating Rate</div><div class="v" id="sl">--</div></div>
      <div><div class="k">Predicted ETA</div><div class="v" id="eta">--</div></div>
      <div><div class="k">Contact Probe</div><div class="v" id="ext">--</div></div>
    </div>
    <div class="foot">Sensors <span id="sens">----</span></div>
    <div class="foot">Messages <b id="cnt">0</b> · Uptime <b id="up">--</b> s</div>
  </div>
</div>
<script>
const $=i=>document.getElementById(i);
const C={air:'#4cc2ff',warn:'#d29922',bad:'#f85149',ok:'#3fb950',grid:'#22303f',dim:'#7f8b99'};
const cv=$('chart'),cx=cv.getContext('2d');
function fit(){const r=window.devicePixelRatio||1;cv.width=cv.clientWidth*r;cv.height=cv.clientHeight*r;cx.setTransform(r,0,0,r,0,0);}
window.addEventListener('resize',()=>{fit();draw(0);});
let H=[];
function draw(now){
  const w=cv.clientWidth,h=cv.clientHeight;cx.clearRect(0,0,w,h);
  cx.strokeStyle=C.grid;cx.lineWidth=1;
  for(let i=0;i<=4;i++){const y=(h-18)*i/4+6;cx.beginPath();cx.moveTo(0,y);cx.lineTo(w,y);cx.stroke();}
  if(H.length<2)return;
  const vals=H.map(p=>p[1]),mn=Math.min(...vals)-0.15,mx=Math.max(...vals)+0.15;
  const x=i=>i*(w/(H.length-1)), y=v=>h-18-((v-mn)/(mx-mn||1))*(h-26);
  cx.beginPath();H.forEach((p,i)=>{i?cx.lineTo(x(i),y(p[1])):cx.moveTo(x(i),y(p[1]))});
  cx.strokeStyle=C.air;cx.lineWidth=2.2;cx.stroke();
  const last=H[H.length-1];
  cx.fillStyle=new Date()%1?C.air:C.air;cx.beginPath();cx.arc(x(H.length-1),y(last[1]),4,0,7);cx.fill();
  cx.fillStyle=C.dim;cx.font='11px system-ui';
  cx.fillText(mx.toFixed(2)+'°',4,y(mx)+12);cx.fillText(mn.toFixed(2)+'°',4,y(mn)-4);
}
async function tick(){
  try{
    const r=await fetch('/api.json',{cache:'no-store'});const s=await r.json();
    if(!s.last){return;}
    const d=s.last;
    $('t').textContent=d.t==null?'--.-':d.t.toFixed(1);
    $('rh').textContent=d.rh==null?'--':d.rh.toFixed(0);
    $('cfz').textContent=d.cfz||'--';
    $('wbgt').textContent=d.wbgt==null?'--':d.wbgt.toFixed(1)+' °C';
    $('hi').textContent=d.hi==null?'--':d.hi.toFixed(1)+' °C';
    $('dew').textContent=d.dew==null?'--':d.dew.toFixed(1)+' °C';
    $('p').textContent=d.p==null?'--':d.p.toFixed(0);
    $('lux').textContent=d.lux==null?'--':d.lux.toFixed(0);
    $('sl').textContent=d.sl==null?'--':(d.sl>0?'+':'')+d.sl.toFixed(2)+' °C/min';
    $('eta').textContent=d.eta==null?'--':d.eta.toFixed(1)+' min';
    $('ext').textContent=d.ext==null?'--':d.ext.toFixed(1)+' °C';
    $('sens').textContent=d.sens||'----';
    $('cnt').textContent=s.count;$('up').textContent=d.up;
    const m=d.mode||'--';
    const pill=$('mode');pill.textContent=(m==='FAIL')?'Sensor Fault':m;
    pill.style.background=(m==='ALARM')?'#4a1f1f':(m==='WARN'||m==='WARNING')?'#4a3a15':(m==='FAIL')?'#2f2140':'#15301c';
    pill.style.color=(m==='ALARM')?C.bad:(m==='WARN'||m==='WARNING')?C.warn:(m==='FAIL')?'#a371f7':C.ok;
    $('link').textContent = s.connected ? '☁ Broker connected' : '☁ Disconnected';
    $('link').style.color = s.connected ? C.ok : C.bad;
    H=s.hist.map(p=>[p[0],p[1]]);draw();
    $('span').textContent='Last '+H.length+' pts (5 s interval)';
  }catch(e){ $('link').textContent='Dashboard offline'; $('link').style.color=C.bad; }
}
fit();tick();setInterval(tick,2000);
</script></body></html>"""


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path.startswith("/api.json"):
            with LOCK:
                body = json.dumps({
                    "last": STATE["last"], "count": STATE["count"],
                    "connected": STATE["connected"],
                    "hist": list(STATE["hist"]),
                    "wall": STATE["wall"],
                }, ensure_ascii=False).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        body = PAGE.encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *a):      # Silence HTTP logs to avoid flooding the terminal
        return


def mqtt_worker(broker: str) -> None:
    def on_connect(c, u, f, rc):
        with LOCK:
            STATE["connected"] = True
        c.subscribe("overheat/+/state")
        print(f"[mqtt] connected rc={rc}", flush=True)

    def on_disconnect(c, u, rc):
        with LOCK:
            STATE["connected"] = False
        print(f"[mqtt] disconnected rc={rc}", flush=True)

    def on_message(c, u, m):
        try:
            d = json.loads(m.payload.decode("utf-8", "replace"))
        except Exception:
            return
        if "t" not in d:                 # Ignore power-on handshake messages
            return
        with LOCK:
            STATE["last"] = d
            STATE["count"] += 1
            STATE["wall"] = datetime.now().strftime("%H:%M:%S")
            if d.get("t") is not None:
                STATE["hist"].append((time.time(), float(d["t"]), d.get("mode")))

    cli = mqtt.Client(client_id=f"overheat-dash-{int(time.time())}")
    cli.on_connect, cli.on_message, cli.on_disconnect = on_connect, on_message, on_disconnect
    cli.connect(broker, 1883, 30)
    cli.loop_forever()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--broker", default="broker.emqx.io")
    args = ap.parse_args()

    threading.Thread(target=mqtt_worker, args=(args.broker,), daemon=True).start()
    srv = ThreadingHTTPServer(("0.0.0.0", args.port), Handler)
    print(f"[ok] Cloud dashboard http://127.0.0.1:{args.port}  (Ctrl+C to quit)", flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\n[stop]")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
