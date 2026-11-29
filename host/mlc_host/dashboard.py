"""Live link-health dashboard: `mlc dashboard --port COM4`, then open http://localhost:8765

One worker thread owns the link (keepalives, optional echo traffic, one health/stats sample per
second); a small stdlib HTTP server serves the page and its JSON. The page can switch traffic on
and off and tell the STM32 bridge to inject bit flips, so DEGRADED / UP can be shown live.
Everything is local: no external scripts, fonts or network access.
"""
from __future__ import annotations

import json
import queue
import threading
import sys
import time
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Callable, Deque, Dict, Optional

from . import mgmt
from .bridge import Bridge

HISTORY = 180          # samples kept (one per second)
PAYLOAD = 59


class Monitor(threading.Thread):
    def __init__(self, br: Bridge, make_endpoint: Callable[[], mgmt.Endpoint], period_s: float = 1.0) -> None:
        super().__init__(daemon=True)
        self.br, self.make_endpoint, self.period = br, make_endpoint, period_s
        self.cmds: "queue.Queue[dict]" = queue.Queue()
        self.samples: Deque[dict] = deque(maxlen=HISTORY)
        self.lock = threading.Lock()
        self.load = False
        self.flip_ppm = 0
        self.error: Optional[str] = None
        self.info: Dict[str, object] = {}
        self._stop_evt = threading.Event()
        self.ready = threading.Event()

    # ---- control (any thread) ----
    def command(self, cmd: dict) -> None:
        self.cmds.put(cmd)

    def stop(self) -> None:
        self._stop_evt.set()

    def snapshot(self) -> dict:
        with self.lock:
            return {"samples": list(self.samples), "load": self.load, "flip_ppm": self.flip_ppm,
                    "error": self.error, "info": dict(self.info)}

    # ---- worker ----
    def _apply(self, ep: mgmt.Endpoint, cmd: dict) -> None:
        if "load" in cmd:
            self.load = bool(cmd["load"])
        if "flip_ppm" in cmd:
            self.flip_ppm = max(0, min(20000, int(cmd["flip_ppm"])))
            self.br.set_faults(self.flip_ppm, 0, 7)
        if "window" in cmd:
            cfg = ep.get_config()
            cfg.window = int(cmd["window"])
            ep.set_config(cfg)

    def run(self) -> None:
        try:
            ep = self.make_endpoint()
            ep.timeout_s = 10.0
            ep.connect(timeout_s=5.0)
            ep.timeout_s = 3.0                       # keep the page live on a very noisy line
            v = ep.version()
            cfg = ep.get_config()
            with self.lock:
                self.info = {"api": f"{v['major']}.{v['minor']}.{v['patch']}", "arq": "SR" if cfg.arq else "GBN",
                             "board_window": cfg.window, "host_window": ep.link.window}
            self.ready.set()
            seq, echoed, t_next = 0, 0, time.monotonic() + self.period
            prev = ep.stats()
            b_prev = self.br.stats()
            while not self._stop_evt.is_set():
                try:
                    while not self.cmds.empty():
                        self._apply(ep, self.cmds.get())
                except TimeoutError as e:            # e.g. a window change on a very noisy line
                    with self.lock:
                        self.error = "command not acknowledged yet: " + str(e)
                while self.load and ep.link.window_free() > 0:
                    ep.link.send(bytes([mgmt.CHAN_DATA]) + seq.to_bytes(4, "little") + bytes(PAYLOAD), ep.now())
                    seq += 1
                if not ep.pump():
                    time.sleep(0.0005)
                for q in (ep.rx, ep.data):
                    while q:
                        m = q.pop(0)
                        if m and m[0] == mgmt.CHAN_DATA:
                            echoed += 1
                now = time.monotonic()
                if now >= t_next:
                    dt = now - (t_next - self.period)
                    t_next = now + self.period
                    try:
                        h = ep.health()
                        st = ep.stats()
                        b = self.br.stats()
                    except TimeoutError:
                        # Too noisy for a reply within the timeout: keep the link and the page
                        # running and record the gap instead of stopping.
                        with self.lock:
                            self.error = "no answer from the board in this period (very noisy line) - still trying"
                            self.samples.append({"t": round(time.time(), 1), "state": "NO REPLY", "goodput_kBps": 0.0,
                                                 "frame_err_pct": 0.0, "retx_pct": 0.0, "rtt_ms": 0, "board_retx": 0,
                                                 "board_crc": 0, "rx_busy": 0, "dropped": 0,
                                                 "host_rto_ms": ep.link.rto_cur, "injected": 0})
                        echoed = 0
                        continue
                    d = {k: st[k] - prev[k] for k in ("tx_retx", "rx_crc_err", "rx_busy", "msg_dropped")}
                    sample = {"t": round(time.time(), 1), "state": h.state,
                              "goodput_kBps": round(echoed * PAYLOAD / dt / 1000, 2),
                              "frame_err_pct": h.frame_err_ppm / 10000, "retx_pct": h.retx_ppm / 10000,
                              "rtt_ms": h.rtt_avg_ms, "board_retx": d["tx_retx"], "board_crc": d["rx_crc_err"],
                              "rx_busy": d["rx_busy"], "dropped": d["msg_dropped"],
                              "host_rto_ms": ep.link.rto_cur,
                              "injected": (b.to_fpga.flips + b.to_pc.flips) - (b_prev.to_fpga.flips + b_prev.to_pc.flips)}
                    prev, b_prev, echoed = st, b, 0
                    with self.lock:
                        self.samples.append(sample)
                        self.error = None
        except Exception as e:                       # shown on the page instead of a silent stop
            with self.lock:
                self.error = f"{type(e).__name__}: {e}"
            self.ready.set()
        finally:
            try:
                self.br.set_faults(0, 0, 7)
            except Exception:
                pass


PAGE = """<!doctype html><html lang="en"><head><meta charset="utf-8"><title>Mini Link Controller - live health</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>
:root{--bg:#0f1419;--panel:#171d24;--line:#2a333d;--text:#e6e9ec;--dim:#8b96a3;--up:#3fb950;--deg:#d29922;--down:#f85149;--a:#58a6ff;--b:#bc8cff}
*{box-sizing:border-box}body{margin:0;font:14px/1.4 system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--text)}
header{display:flex;align-items:center;gap:16px;padding:16px 24px;border-bottom:1px solid var(--line);flex-wrap:wrap}
h1{font-size:17px;margin:0;font-weight:600}.meta{color:var(--dim)}
#state{font-weight:700;padding:6px 14px;border-radius:6px;font-size:15px;min-width:110px;text-align:center}
main{display:grid;grid-template-columns:repeat(auto-fit,minmax(420px,1fr));gap:16px;padding:16px 24px}
.card{background:var(--panel);border:1px solid var(--line);border-radius:8px;padding:12px 14px}
.card h2{font-size:13px;font-weight:600;margin:0 0 6px;color:var(--dim);display:flex;justify-content:space-between}
.card h2 b{color:var(--text);font-size:15px}canvas{width:100%;height:150px;display:block}
.controls{display:flex;gap:10px;align-items:center;flex-wrap:wrap;padding:0 24px 8px}
button{background:#21262d;color:var(--text);border:1px solid var(--line);border-radius:6px;padding:7px 12px;cursor:pointer;font:inherit}
button.on{border-color:var(--a);color:var(--a)}#err{color:var(--down);padding:0 24px}
.legend{font-size:12px;color:var(--dim)}.legend i{display:inline-block;width:10px;height:3px;margin:0 4px 2px 8px}
</style></head><body>
<header><h1>Mini Link Controller &middot; live link health</h1><span id="state">&hellip;</span><span class="meta" id="info"></span></header>
<div class="controls">
<button id="load">Traffic: off</button>
<span class="meta">Bridge fault injection:</span>
<button data-f="0">no faults</button><button data-f="1000">0.1 % bit flips</button><button data-f="3000">0.3 % bit flips</button><button data-f="10000">1 % bit flips</button>
</div><div id="err"></div>
<div class="card" style="margin:8px 24px 0"><h2>Health over time<span class="legend"><i style="background:var(--up)"></i>UP<i style="background:var(--deg)"></i>DEGRADED<i style="background:var(--down)"></i>DOWN<i style="background:var(--dim)"></i>no reply</span></h2><canvas id="c_state" style="height:26px"></canvas></div>
<main>
<div class="card"><h2>Goodput (echoed payload)<b id="v_gp"></b></h2><canvas id="c_gp"></canvas></div>
<div class="card"><h2>Bad frames at the board / retransmitted<b id="v_err"></b></h2><canvas id="c_err"></canvas>
<div class="legend"><i style="background:var(--down)"></i>bad frames %<i style="background:var(--b)"></i>retransmits %</div></div>
<div class="card"><h2>Round-trip time<b id="v_rtt"></b></h2><canvas id="c_rtt"></canvas></div>
<div class="card"><h2>Flow control and faults per second<b id="v_busy"></b></h2><canvas id="c_busy"></canvas>
<div class="legend"><i style="background:var(--a)"></i>injected bit flips<i style="background:var(--deg)"></i>frames held back (rx busy)<i style="background:var(--down)"></i>messages lost</div></div>
</main>
<script>
const C={UP:'var(--up)',DEGRADED:'var(--deg)',DOWN:'var(--down)','NO REPLY':'var(--dim)'};
const css=v=>getComputedStyle(document.documentElement).getPropertyValue(v.slice(4,-1)).trim();
function draw(id,series,colors,unit,minMax){const cv=document.getElementById(id),r=devicePixelRatio||1;
 cv.width=cv.clientWidth*r;cv.height=cv.clientHeight*r;const g=cv.getContext('2d');g.scale(r,r);
 const W=cv.clientWidth,H=cv.clientHeight,n=Math.max(...series.map(s=>s.length),2);
 let mx=Math.max(minMax||1,...series.flat());mx*=1.1;g.strokeStyle=css('var(--line)');g.fillStyle=css('var(--dim)');g.font='11px system-ui';
 for(let k=0;k<=2;k++){const y=4+(H-18)*(1-k/2);g.beginPath();g.moveTo(34,y);g.lineTo(W,y);g.stroke();g.fillText((mx*k/2).toFixed(mx<10?1:0),0,y+4)}
 series.forEach((s,i)=>{g.strokeStyle=css(colors[i]);g.lineWidth=2;g.beginPath();
  s.forEach((v,j)=>{const x=34+(W-36)*j/(n-1),y=4+(H-18)*(1-v/mx);j?g.lineTo(x,y):g.moveTo(x,y)});g.stroke()});
 g.fillStyle=css('var(--dim)');g.fillText(unit+'  (last '+n+' s)',40,H-2)}
async function tick(){try{const d=await (await fetch('api/samples')).json();const s=d.samples,last=s[s.length-1];
 document.getElementById('err').textContent=d.error||'';
 if(d.info.api)document.getElementById('info').textContent='API '+d.info.api+' · '+d.info.arq+' · board window '+d.info.board_window+' · laptop window '+d.info.host_window;
 document.getElementById('load').textContent='Traffic: '+(d.load?'on':'off');document.getElementById('load').classList.toggle('on',d.load);
 document.querySelectorAll('[data-f]').forEach(b=>b.classList.toggle('on',+b.dataset.f===d.flip_ppm));
 if(last){const st=document.getElementById('state');st.textContent=last.state;st.style.background=C[last.state];st.style.color='#0f1419';
  document.getElementById('v_gp').textContent=last.goodput_kBps.toFixed(1)+' kB/s';
  document.getElementById('v_err').textContent=last.frame_err_pct.toFixed(2)+' % / '+last.retx_pct.toFixed(1)+' %';
  document.getElementById('v_rtt').textContent=last.rtt_ms+' ms';
  document.getElementById('v_busy').textContent=last.injected+' flips · '+last.dropped+' lost';}
 {const cv=document.getElementById('c_state'),r=devicePixelRatio||1;cv.width=cv.clientWidth*r;cv.height=cv.clientHeight*r;
  const g=cv.getContext('2d');g.scale(r,r);const W=cv.clientWidth,n=Math.max(s.length,1);
  s.forEach((x,j)=>{g.fillStyle=css(C[x.state]);g.fillRect(W*j/n,0,Math.ceil(W/n)+1,cv.clientHeight)})}
 draw('c_gp',[s.map(x=>x.goodput_kBps)],['var(--a)'],'kB/s',10);
 draw('c_err',[s.map(x=>x.frame_err_pct),s.map(x=>x.retx_pct)],['var(--down)','var(--b)'],'%',2);
 draw('c_rtt',[s.map(x=>x.rtt_ms)],['var(--a)'],'ms',10);
 draw('c_busy',[s.map(x=>x.injected),s.map(x=>x.rx_busy),s.map(x=>x.dropped)],['var(--a)','var(--deg)','var(--down)'],'per second',5);
}catch(e){document.getElementById('err').textContent='dashboard server not reachable'}}
const post=b=>fetch('api/cmd',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(b)}).then(tick);
document.getElementById('load').onclick=()=>post({load:!document.getElementById('load').classList.contains('on')});
document.querySelectorAll('[data-f]').forEach(b=>b.onclick=()=>post({flip_ppm:+b.dataset.f}));
tick();setInterval(tick,1000);
</script></body></html>
"""


def make_handler(mon: Monitor):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *a):                   # keep the terminal clean
            pass

        def _send(self, code: int, body: bytes, ctype: str) -> None:
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            if self.path in ("/", "/index.html"):
                self._send(200, PAGE.encode(), "text/html; charset=utf-8")
            elif self.path == "/api/samples":
                self._send(200, json.dumps(mon.snapshot()).encode(), "application/json")
            else:
                self._send(404, b"not found", "text/plain")

        def do_POST(self):
            if self.path != "/api/cmd":
                return self._send(404, b"not found", "text/plain")
            try:
                n = int(self.headers.get("Content-Length", "0"))
                cmd = json.loads(self.rfile.read(n) or b"{}")
                if not isinstance(cmd, dict):
                    raise ValueError
            except ValueError:
                return self._send(400, b"bad json", "text/plain")
            mon.command({k: cmd[k] for k in ("load", "flip_ppm", "window") if k in cmd})
            self._send(200, b"{}", "application/json")
    return Handler


class _Server(ThreadingHTTPServer):
    # On Windows, SO_REUSEADDR lets a second dashboard bind a port an old one still holds, and the
    # browser keeps talking to the old one. Fail loudly instead.
    allow_reuse_address = sys.platform != "win32"


def serve(mon: Monitor, host: str = "127.0.0.1", port: int = 8765) -> ThreadingHTTPServer:
    try:
        return _Server((host, port), make_handler(mon))
    except OSError as e:
        raise OSError(f"port {port} is already in use - another dashboard is probably still running "
                      f"(close it, or use --http-port): {e}") from e
