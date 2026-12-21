#!/usr/bin/env python3
"""
tests/studio-test.py — Settings › Studio (pyapps/studio: the Studio's queue, load, memory and heat) on the Mac against a
local server shaped like the Studio's GET /system/overview, through cyberslate (app.https with the key the system grants
it: SECRETS/grants/studio, llm.env's API_KEY as Bearer; the address from llm.env's STUDIO_URL):
  1. opening asks once, the key added by cyberslate and in no log; the answer is kept (overview.json) and drawn;
  2. the System tab shows the machine from the same answer: nothing more is asked;
  3. it never asks by itself; Refresh asks again, and what changed there is drawn;
  4. opened again with the Studio down: what it last heard is shown at once, and why there is nothing newer;
  5. a refused key (401): said, the kept answer still shown; without a grant nothing is sent.
Usage: python3 -I tests/studio-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server, json, os, shutil, sys, tempfile, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate, png_rows

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-500:]))

KEY = {"good": "k-123", "up": True}
seen = []
STATE = {"gpu": 95.0, "jobs": 1}


def overview():
    line = [10.0 + i for i in range(30)]
    return {
        "at": time.time(), "commit": "abc1234def",
        "machine": {"cpu": 12.0, "gpu": STATE["gpu"], "mem_used": 64 * 2**30, "mem_total": 128 * 2**30, "swap_used": 0, "w_total": 120.0, "t_cpu": 55.0,
                    "t_gpu": 70.0, "t_soc": 50.0, "t_max": 70.0, "fan": 1300.0, "thermal": "Nominal", "chip": "Apple M1 Ultra", "source": "mactop",
                    "uptime_s": 90000, "disk_free": 400e9, "disk_total": 2000e9, "energy_wh": 1200.0},
        "history": {"seconds": 3600, "cpu": line, "gpu": line, "mem": line, "watts": line, "temp": [None, *line[1:]]},
        "gpu": {"up": True, "holders": [{"who": "Owner", "via": "app", "kind": "image", "what": "a picture", "for_s": 12.0}], "waiting": []},
        "models": [{"name": "Qwen4 35B", "state": "loaded", "policy": "resident", "why": None, "resident": 24 * 2**30}],
        "queue": {"paused": False, "loaded": "fake", "loading": False, "waiting": False, "jobs": [
            {"id": "j%d" % i, "status": "running" if i == 0 else "queued", "phase": "generating", "engine": "fake", "op": "generate", "step": 3,
             "total_steps": 8, "take_index": 0, "take_count": 1, "width": 512, "height": 512, "who": "Owner", "mine": True, "title": "a red barn",
             "left_s": 20.0} for i in range(STATE["jobs"])]},
        "running": [],
        "finished": [{"kind": "text", "at": time.time() - 60, "who": "kindle (key)", "model": "qwen4", "title": "Why is the sky blue?", "seconds": 12.0,
                      "energy_wh": 0.4}],
    }


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def do_GET(self):
        a = self.headers.get("Authorization", "")
        seen.append((self.path, a))
        code, body = (401, b'{"error":"no"}') if a != "Bearer " + KEY["good"] else (200, json.dumps(overview()).encode()) \
            if self.path == "/system/overview" else (404, b"{}")
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
PORT = srv.server_address[1]
TMP = tempfile.mkdtemp(prefix="studio-test-")


_SEC_N = 0


def secrets(key, grant=True, port=PORT):
    global _SEC_N
    _SEC_N += 1
    sec = f"{TMP}/sec-{_SEC_N}"
    os.makedirs(f"{sec}/grants", mode=0o700, exist_ok=True)
    with open(f"{sec}/llm.env", "w") as f: f.write("STUDIO_URL=http://127.0.0.1:%d\nAPI_KEY=%s\n" % (port, key))
    os.chmod(f"{sec}/llm.env", 0o600)
    if grant:
        with open(f"{sec}/grants/studio", "w") as f: f.write("keys=llm.env:API_KEY llm.env:KEY voice.env:API_KEY\nhost=api.abvstudio.net 127.0.0.1\n")
    return sec


def applog(s):
    p = f"{s.home}/logs/pyapp-studio.txt"
    return open(p).read() if os.path.exists(p) else ""


def differ(a, b):
    ra, rb = png_rows(a), png_rows(b)
    return sum(1 for x, y in zip(ra, rb) if x != y)


def wait_for(fn, secs=10):
    t = time.time()
    while time.time() - t < secs:
        if fn(): return True
        time.sleep(0.2)
    return False


E = {"CYBERSLATE_FAKE_IP": "192.168.1.9"}
s = Slate("studio", host=host, env={**E, "CYBERSLATE_SECRETS": secrets("k-123")}, wait=2.5)
kept = f"{s.home}/studio/overview.json"
wait_for(lambda: os.path.exists(kept))
time.sleep(1.0)
check("1. opening asks once, the key added by cyberslate", seen == [("/system/overview", "Bearer k-123")], seen)
check("   … the answer kept (overview.json)", os.path.exists(kept) and json.load(open(kept))["overview"]["commit"] == "abc1234def")
check("   … and logged as heard", "answer: ok, 1 waiting or running, 1 finished" in applog(s), applog(s)[-300:])
check("   … the key in no log", "k-123" not in applog(s) + s.logtext())
s.shot(f"{TMP}/queue.png")
s.tap(440, 136, wait=1.0)   # (the System segment)
s.shot(f"{TMP}/system.png")
check("2. the System tab: another screen from the same answer, nothing more asked", differ(f"{TMP}/queue.png", f"{TMP}/system.png") > 200 and len(seen) == 1,
      (differ(f"{TMP}/queue.png", f"{TMP}/system.png"), seen))
time.sleep(4)
check("3. it never asks by itself", len(seen) == 1, seen)
STATE["gpu"] = 7.0
s.tap(648, 134, wait=0.3)   # (Refresh)
wait_for(lambda: len(seen) == 2)
time.sleep(3.0)   # (drawn once the screen has been still for two seconds)
s.shot(f"{TMP}/system2.png")
check("   … Refresh asks again, and what changed is drawn", len(seen) == 2 and differ(f"{TMP}/system.png", f"{TMP}/system2.png") > 20,
      (seen, differ(f"{TMP}/system.png", f"{TMP}/system2.png")))
home1 = f"{TMP}/h1"
shutil.copytree(s.home, home1, symlinks=True)
s.close()

n0 = len(seen)
s = Slate("studio", host=host, seed=home1, env={**E, "CYBERSLATE_SECRETS": secrets("k-123", port=9)}, wait=2.5)   # (nothing listens there)
wait_for(lambda: "isn't answering" in applog(s) or "can't be asked" in applog(s))
time.sleep(2.5)
s.shot(f"{TMP}/down.png")
check("4. the Studio down: what it last heard is shown, and why nothing newer", len(seen) == n0 and
      ("isn't answering" in applog(s) or "can't be asked" in applog(s)) and os.path.exists(f"{s.home}/studio/overview.json") and
      differ(f"{TMP}/system2.png", f"{TMP}/down.png") > 200, (applog(s)[-300:], differ(f"{TMP}/system2.png", f"{TMP}/down.png")))
s.close()

KEY["good"] = "k-new"   # (the server's key changed: ours is refused)
n0 = len(seen)
s = Slate("studio", host=host, seed=home1, env={**E, "CYBERSLATE_SECRETS": secrets("k-123")}, wait=2.5)
wait_for(lambda: "refused" in applog(s))
check("5. a refused key: said, the kept answer still there", ("refused the API key" in applog(s) or "refused this slate's key" in applog(s)) and len(seen) == n0 + 1 and
      json.load(open(f"{s.home}/studio/overview.json"))["overview"]["commit"] == "abc1234def", (applog(s)[-300:], seen[n0:]))
s.close()
n0 = len(seen)
s = Slate("studio", host=host, env={**E, "CYBERSLATE_SECRETS": secrets("k-new", grant=False)}, wait=2.5)
wait_for(lambda: "answer:" in applog(s), 6)
check("   … without a grant nothing is sent, and it says there is no key", len(seen) == n0 and ("No API key for ABVStudio" in applog(s) or "no key for the Studio" in applog(s)), (applog(s)[-300:], seen[n0:]))
s.close()
shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
