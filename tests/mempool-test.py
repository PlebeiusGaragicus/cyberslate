#!/usr/bin/env python3
"""
tests/mempool-test.py — Mempool vibe app (`vibe/mempool`) interactive, sleep face, and cold-start sync test.

1. Interactive `vibe/mempool` launch on `shots-seed` world: renders without crash, Refresh logs a fetch, ✕ closes.
2. Sleep face `cyberslate sleepscreen mempool --png` renders edge-to-edge cleanly (> 1000 bytes PNG).
3. Cold-start manifest `.caps` + empty-cache `sleep-sync --force`:
   - On a fresh home with NO `pyapps/mempool.caps` and NO `mempool/cache/` (never opened once),
     `cyberslate sleep-sync --force` with `mode=mempool` discovers `sleep_sync` from `app.json`,
     fetches all 6 endpoints from a local mock mempool.space server (`settings.conf api=...`),
     writes the atomic cache files, and `cyberslate sleepscreen mempool --png` renders the freshly synced data.

Usage: python3 -I tests/mempool-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate

host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok: list[bool] = []


def check(name: str, cond: bool, detail: str = "") -> None:
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else f" ({detail})"))


def pylog(home: str) -> str:
    try:
        return open(f"{home}/logs/pyapp-mempool.txt", errors="replace").read()
    except OSError:
        return ""


# 1. Interactive launch, Refresh pressed, ✕ close
CLOSE = 1   # main.py's id for ✕ (HOT_CLOSE), which has no words
s = Slate("mempool", host=host, world=True, wait=2.2)
try:
    check("mempool opens (first frame)", s.logged("pyapp mempool: first frame"), s.logtext()[-300:])
    shot_int = f"{s.tmp}/mempool-int.png"
    check("mempool interactive shot renders", s.shot(shot_int) and os.path.getsize(shot_int) > 1000)
    s.press("Refresh")
    check("Refresh triggers fetch", s.wait_for(lambda: "mempool: refresh" in s.logtext() + pylog(s.home), 3), s.logtext()[-300:])
    s.press_id(CLOSE)
    check("✕ closes mempool cleanly", s.wait_for(lambda: s.logged("open apps") or s.logged("pyapp mempool: ended"), 3), s.logtext()[-300:])
    check("no crash or Python traceback", "CRASH" not in pylog(s.home) and "Traceback" not in pylog(s.home), pylog(s.home)[-300:])
finally:
    s.close()

# 2 & 3. Cold-start manifest `.caps` + empty-cache `sleep-sync --force` + sleep face render
TMP = tempfile.mkdtemp(prefix="mempool-test-")
try:
    r = subprocess.run([f"{ROOT}/tools/shots.sh", "--env", f"{TMP}/w"], capture_output=True, text=True,
                       env=dict(os.environ, BUILD_DIR=os.path.dirname(host)))
    if r.returncode != 0:
        sys.exit("shots.sh --env failed: " + r.stderr[-300:])
    ENV = dict(os.environ, **dict(l.split("=", 1) for l in r.stdout.splitlines() if "=" in l and not l.startswith("SEED_BOOK")))
    H = ENV["CYBERSLATE_HOME"]
    # Remove any seeded mempool cache and ensure no pyapps/mempool.caps exists (true cold start!)
    shutil.rmtree(f"{H}/mempool/cache", ignore_errors=True)
    for f in (f"{H}/pyapps/mempool.caps", f"{H}/pyapps/mempool.face"):
        if os.path.exists(f):
            os.unlink(f)
    os.makedirs(f"{H}/config", exist_ok=True)
    with open(f"{H}/config/screensaver.conf", "w") as f:
        f.write("mode=mempool\n")

    # Local mock mempool.space API server
    payloads = {
        "/api/v1/fees/recommended": json.dumps({"fastestFee": 22, "halfHourFee": 17, "hourFee": 12, "economyFee": 6, "minimumFee": 1}).encode(),
        "/api/mempool": json.dumps({"count": 61234, "vsize": 42000000}).encode(),
        "/api/v1/fees/mempool-blocks": json.dumps([
            {"blockVSize": 995000, "nTx": 3100, "medianFee": 22.4, "feeRange": [18.0, 22.4, 40.0]},
            {"blockVSize": 992000, "nTx": 2800, "medianFee": 16.5, "feeRange": [13.0, 16.5, 18.0]},
        ]).encode(),
        "/api/v1/difficulty-adjustment": json.dumps({"progressPercent": 72.5, "difficultyChange": -1.85, "remainingBlocks": 554, "estimatedRetargetDate": 1794902400000}).encode(),
        "/api/blocks/tip/height": b"930123",
        "/api/v1/prices": json.dumps({"time": 1794506400, "USD": 91500}).encode(),
    }

    class MockMempool(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            b = payloads.get(self.path)
            self.send_response(200 if b is not None else 404)
            self.send_header("Content-Length", str(len(b or b"")))
            self.end_headers()
            self.wfile.write(b or b"")

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), MockMempool)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    try:
        os.makedirs(f"{H}/mempool", exist_ok=True)
        open(f"{H}/mempool/.pyapp", "w").close()
        with open(f"{H}/mempool/settings.conf", "w") as f:
            f.write(f"api=http://127.0.0.1:{srv.server_address[1]}/api\n")

        from mock_daemons import MockDaemons
        with MockDaemons(f"{TMP}/s", wifi_radio=1, wifi_state="CONNECTED") as md:
            e = dict(ENV, **md.env(), CYBERSLATE_HOME=H, CYBERSLATE_LOG=f"{H}/logs/sleep.txt", CYBERSLATE_FAKE_IP="192.168.1.9")
            r_sync = subprocess.run([host, "sleep-sync", "--force"], env=e, capture_output=True, text=True, timeout=60)
        sleep_log = open(f"{H}/logs/sleep.txt", errors="replace").read() if os.path.exists(f"{H}/logs/sleep.txt") else r_sync.stderr
        check("cold-start sleep-sync runs without prior .caps", "mempool synced" in sleep_log, sleep_log[-400:])
        check("cold-start sleep-sync wrote height cache",
              os.path.exists(f"{H}/mempool/cache/height") and open(f"{H}/mempool/cache/height").read().strip() == "930123")
        check("cold-start sleep-sync wrote fees & prices cache",
              os.path.exists(f"{H}/mempool/cache/fees.json") and os.path.exists(f"{H}/mempool/cache/prices.json"))

        out_png = f"{TMP}/sleep-mempool.png"
        r_sl = subprocess.run([host, "sleepscreen", "mempool", "--png", out_png], env=e, capture_output=True, text=True, timeout=60)
        check("mempool sleep face renders freshly synced data",
              r_sl.returncode == 0 and os.path.exists(out_png) and os.path.getsize(out_png) > 1000)
        check("mempool sleep face wrote pyapps/mempool.caps",
              os.path.exists(f"{H}/pyapps/mempool.caps") and "sync=1" in open(f"{H}/pyapps/mempool.caps").read())
    finally:
        srv.shutdown()
finally:
    shutil.rmtree(TMP, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
