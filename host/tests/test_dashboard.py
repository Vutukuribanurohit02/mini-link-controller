"""Dashboard: the monitor thread against the software twin, and the HTTP API it serves."""
import json
import threading
import time
import urllib.error
import urllib.request

from mlc_host import dashboard, mgmt
from mlc_host.bridge import Bridge
from test_hil import TwinPort
from test_mgmt_e2e import devlib  # noqa: F401  (fixture)


def _get(url):
    with urllib.request.urlopen(url, timeout=5) as r:
        return r.status, r.read()


def _post(url, obj):
    req = urllib.request.Request(url, data=json.dumps(obj).encode(), headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=5) as r:
        return r.status


def test_dashboard_serves_live_health(devlib):  # noqa: F811
    br = Bridge(TwinPort(devlib))
    mon = dashboard.Monitor(br, lambda: mgmt.Endpoint(br.write, br.read_available, window=16, rto_ms=60, arq=1),
                            period_s=0.5)
    mon.start()
    srv = dashboard.serve(mon, port=0)
    port = srv.server_address[1]
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    base = f"http://127.0.0.1:{port}"
    try:
        assert mon.ready.wait(15) and mon.error is None, mon.error
        st, page = _get(base + "/")
        assert st == 200 and b"live link health" in page
        assert b"src=\"http" not in page and b"href=\"http" not in page          # fully local page
        assert _post(base + "/api/cmd", {"load": True}) == 200
        deadline = time.monotonic() + 15
        while True:
            d = json.loads(_get(base + "/api/samples")[1])
            if (d["samples"] and d["samples"][-1]["goodput_kBps"] > 0) or time.monotonic() > deadline:
                break
            time.sleep(0.3)
        assert d["load"] and d["info"]["arq"] == "SR" and d["info"]["api"] == "1.1.0", d
        assert d["samples"] and d["samples"][-1]["goodput_kBps"] > 0, d["samples"]
        n0 = len(d["samples"])
        assert _post(base + "/api/cmd", {"flip_ppm": 10000}) == 200
        deadline = time.monotonic() + 15                # a slow CI runner may need several periods
        while True:
            d = json.loads(_get(base + "/api/samples")[1])
            new = d["samples"][n0:]
            if any(s["state"] == "DEGRADED" and s["injected"] > 0 for s in new) or time.monotonic() > deadline:
                break
            time.sleep(0.5)
        assert d["flip_ppm"] == 10000
        assert any(s["state"] == "DEGRADED" and s["injected"] > 0 for s in new), new
        assert all(s["dropped"] == 0 for s in d["samples"])
        try:
            _get(base + "/nope")
            raise AssertionError("expected 404")
        except urllib.error.HTTPError as e:
            assert e.code == 404
    finally:
        srv.shutdown()
        mon.stop()
        mon.join(timeout=5)
        br.close()


def test_dashboard_survives_a_line_too_noisy_to_answer(devlib):  # noqa: F811
    """At very high error rates management replies time out; the page must keep updating and
    accept commands, then recover when the faults stop (found on the board at 1 % bit flips)."""
    br = Bridge(TwinPort(devlib))
    mon = dashboard.Monitor(br, lambda: mgmt.Endpoint(br.write, br.read_available, window=16, rto_ms=60, arq=1),
                            period_s=0.5)
    mon.start()
    try:
        assert mon.ready.wait(15) and mon.error is None, mon.error
        mon.command({"load": True, "flip_ppm": 20000})          # 2 % of bytes flipped
        time.sleep(8)
        assert mon.is_alive()
        mon.command({"flip_ppm": 0})
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            snap = mon.snapshot()
            if snap["samples"] and snap["samples"][-1]["state"] in ("UP", "DEGRADED") and snap["flip_ppm"] == 0 \
                    and snap["samples"][-1]["goodput_kBps"] > 0:
                break
            time.sleep(0.5)
        snap = mon.snapshot()
        assert mon.is_alive() and snap["flip_ppm"] == 0
        assert snap["samples"][-1]["goodput_kBps"] > 0, snap["samples"][-5:]
        assert all(s["dropped"] == 0 for s in snap["samples"])
    finally:
        mon.stop()
        mon.join(timeout=10)
        br.close()
