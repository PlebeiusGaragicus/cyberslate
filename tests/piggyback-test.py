#!/usr/bin/env python3
"""
tests/piggyback-test.py — Piggyback (src/runtime/piggyback.c and piggyback_serve.c: a phone's mobile data carries a
voice memo out to be put into words), on the Mac, the slate with no Wi-Fi. Stood in for, all on 127.0.0.1:
hostnet.sh by a script (CYBERSLATE_HOSTNET, HOSTNET_RUN), the phone's browser by this test's own requests and then by
the page's own script under Node (tools/piggyback-page.js), ABVStudio's transcription by a server here (voice.env).
  Start asks for the slate's own network with no router; the page is served at its token's address only; a lease is a
  device joined, by name. A browser's hello puts up the card that says what asks, and until Allow it is given
  nothing; then Journal's memo that waited is handed to it (the address, the key, the fields, the file whole) and to
  no other, and the answer posted back is the memo's words. The control center's Wi-Fi tile says Piggyback and its
  switch opens this screen. A page that stops polling is not linked; back, the apps sync again; an answer the server
  refused leaves the memo without words. Stop asks for the network's stop; a new start has a new token, and the
  page's own script carries the memo; the network gone by itself is said. The shell ended while Piggyback is up: the
  page's server ends with it, with no request made of it, and its port is free.
Usage: python3 -I tests/piggyback-test.py [BUILD_DIR/cyberslate-host]
"""
import atexit, http.server, json, os, shutil, socket, struct, subprocess, sys, tempfile, threading, time, urllib.error, urllib.request
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{ROOT}/tests")
from drive import Slate
host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-400:]))

# ABVStudio's stand-in: a recording posted with the key is answered with its words (ndjson: the sentences, their tokens' times)
WORDS = "The tide was out and the phone carried this."
ANSWER = json.dumps({"text": WORDS, "sentences": [{"text": WORDS, "start": 0.1, "end": 1.9, "tokens": [
    {"text": " " + w, "start": 0.1 + 0.2 * i, "end": 0.28 + 0.2 * i} for i, w in enumerate(WORDS.split())]}]}).encode()
got = []
class Studio(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        got.append((self.headers.get("Authorization", ""), b"RIFF" in body and b"WAVE" in body, b'name="response_format"\r\n\r\nndjson' in body))
        self.send_response(200); self.send_header("Content-Length", str(len(ANSWER))); self.end_headers(); self.wfile.write(ANSWER)
    def log_message(self, *a): pass
studio = http.server.HTTPServer(("127.0.0.1", 0), Studio)
threading.Thread(target=studio.serve_forever, daemon=True).start()
URL = "http://127.0.0.1:%d/t" % studio.server_port

tmp = tempfile.mkdtemp(prefix="piggyback-")
run, seed = f"{tmp}/run", f"{tmp}/seed"
os.mkdir(run)
open(f"{tmp}/hostnet.sh", "w").write(f"""#!/bin/sh
echo "$*" >> {tmp}/hostnet.calls
case "$1" in
start) echo up > {run}/state; printf '\\0\\0\\0\\0\\0\\0\\0\\0' > {run}/udhcpd.leases; echo "on CyberSlate-TEST k7mq2xh9ra 127.0.0.1" ;;
stop) rm -f {run}/state; echo off ;;
esac
""")
def calls(): return open(f"{tmp}/hostnet.calls").read().splitlines() if os.path.exists(f"{tmp}/hostnet.calls") else []
# the home: the seed's, Journal with a voice memo whose words never came
WAV = b"RIFF" + struct.pack("<I", 36 + 64000) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16) + b"data" + struct.pack("<I", 64000) + bytes(64000)
def memo_add(home, name, at):
    os.makedirs(f"{home}/journal/audio", exist_ok=True)
    open(f"{home}/journal/audio/{name}", "wb").write(WAV)
    with open(f"{home}/journal/journal.jsonl", "a") as f: f.write(json.dumps({"date": "2026-11-12", "time": at, "text": "", "audio": name, "secs": 2.0}) + "\n")
shutil.copytree(f"{ROOT}/tools/shots-seed", seed)
N1, N2 = "V-20261112-0901.wav", "V-20261112-0902.wav"
memo_add(seed, N1, "09:01")
k = socket.socket(); k.bind(("127.0.0.1", 0)); port = k.getsockname()[1]; k.close()
s = Slate("piggyback", host=host, seed=seed, env={"CYBERSLATE_HOSTNET": f"{tmp}/hostnet.sh", "HOSTNET_RUN": run, "CYBERSLATE_PIGGYBACK_PORT": str(port)},
          files={"journal/settings.conf": "brief=0\n",   # (no brief of the memo: that is the agent's, and another test's)
                 "pyapps/journal.caps": "face=0\nsync=0\nbg=1\n",   # (what Journal says of itself once it has run: a sync of its own)
                 "../sec/voice.env": f"API_KEY=test-key\nTRANSCRIBE_URL={URL}\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n"})
atexit.register(lambda: (s.close(), shutil.rmtree(tmp, ignore_errors=True)))
def memo(name): return [e for e in (json.loads(l) for l in open(f"{s.home}/journal/journal.jsonl") if l.strip()) if e.get("audio") == name][0]
def on(screen, secs=6): return s.wait_for(lambda: s.seen().screen == screen, secs)
PHONE = "Mozilla/5.0 (iPhone; CPU iPhone OS 18_7 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/27.0.1 Mobile/15E148 Safari/604.1"
def req(path, data=None):   # a request of the phone's browser: (the status, the body; JSON read)
    r = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=data, headers={"User-Agent": PHONE})
    try:
        with urllib.request.urlopen(r, timeout=5) as a: st, body = a.status, a.read()
    except urllib.error.HTTPError as e: st, body = e.code, e.read()
    except OSError as e: return 0, str(e).encode()
    try: return st, json.loads(body)
    except ValueError: return st, body
def server():   # the page's server, by its command line: (its process, its token: the page's address is drawn as a QR code only)
    for l in subprocess.run(["ps", "-Ao", "pid,args"], capture_output=True, text=True).stdout.splitlines():
        a = l.split()
        if "piggyback-serve" in a and str(port) in a: return int(a[0]), a[a.index("piggyback-serve") + 2]
    return 0, ""
def token(): return server()[1]

nothing = not calls() and s.sees("Start")
s.press("Start", wait=0.2)
check("Start: the slate's own network asked for, with no router; step 1 names it",
      nothing and s.wait_for(lambda: [c.split()[::2] for c in calls()] == [["start", "local"]], 8) and s.wait_sees("1. Join")
      and s.sees("CyberSlate-TEST · password"), f"{calls()} {s.seen().words()}")
up = s.wait_log("piggyback: the page is up", 8)
tok = token()
check("its page is served at its token's address, 32 characters, and nowhere else",
      up and len(tok) == 32 and req(f"/{tok}/")[0] == 200 and b"CyberSlate Piggyback" in req(f"/{tok}/")[1] and req("/")[0] == 404
      and req("/" + "0" * 32 + "/")[0] == 404, f"{up} {tok!r} {req('/' + tok + '/')[0]}")
# a device joins: udhcpd's leases (8 bytes, then 36 a lease: expires, ip, mac, hostname[20], pad)
open(f"{run}/udhcpd.leases", "wb").write(bytes(8) + struct.pack(">I", 3600) + bytes([10, 42, 0, 10]) + bytes(6) + b"Test-iPhone".ljust(20, b"\0") + bytes(2))
check("a lease: a device joined, by its name; step 2", s.wait_sees("2. Open", 8) and s.sees("Test-iPhone joined"), s.seen().words())
st, j = req(f"/{tok}/hello", b"sid=")
sid = j.get("sid", "") if st == 200 else ""
check("a browser's hello: a session that waits, and the slate's card says what asks, and from where",
      len(sid) == 32 and j.get("state") == "wait" and on("piggyback_ask") and all(s.sees(w) for w in ("Allow this phone?", "iPhone · Safari · iOS 18.7", "127.0.0.1 · Test-iPhone")),
      f"{st} {j} {s.seen().words()}")
check("not allowed yet: it waits, no file is given it, and no other browser is answered; Journal's memo has not gone",
      req(f"/{tok}/next?sid={sid}") == (200, {"state": "wait"}) and req(f"/{tok}/file/1?sid={sid}")[0] == 403 and req(f"/{tok}/next?sid=" + "f" * 32)[0] == 403
      and req(f"/{tok}/next")[0] == 403 and not memo(N1).get("heard") and not s.logged("to go through the phone"), req(f"/{tok}/next?sid={sid}"))
s.press("Allow", wait=0.2)

jobs, quiet = [], threading.Event()   # the page from here on: it polls, and takes what it is handed
def page():
    while not quiet.is_set():
        j = req(f"/{tok}/next?sid={sid}")[1]
        if isinstance(j, dict) and j.get("job"): jobs.append(j["job"])
        time.sleep(0.3)
def poll():
    quiet.clear(); t = threading.Thread(target=page, daemon=True); t.start(); return t
th = poll()
linked = s.wait_log("piggyback: linked", 8) and s.wait_for(lambda: len(jobs) == 1, 20)
job = jobs[0] if jobs else {}
check("Allow: linked, and Journal's memo is handed to the page: ABVStudio's address, the key, the form's fields, the file's name",
      linked and {k: job.get(k) for k in ("url", "auth", "fields", "name")} == {"url": URL, "auth": "Bearer test-key", "fields": {"response_format": "ndjson"}, "name": N1},
      f"{job} {s.logtext()[-600:]}")
check("its file comes from the slate, whole, and to that browser alone",
      req(f"/{tok}/{job.get('file')}?sid={sid}") == (200, WAV) and req(f"/{tok}/{job.get('file')}?sid=" + "f" * 32)[0] == 403)
st = req(f"/{tok}/result/{job.get('id')}?sid={sid}&status=200", ANSWER)[0]
check("the answer posted back: the memo has its words, and the screen counts it",
      st == 200 and s.wait_for(lambda: memo(N1).get("heard") == 1 and memo(N1).get("text") == WORDS, 10) and s.wait_sees("Carried so far: 1")
      and s.sees("Linked") and got == [], f"{st} {memo(N1)} {s.seen().words()}")
s.press_id(9003, wait=0.3); tile = s.wait_sees("Piggyback ·")   # the header's status: the control center
s.press_id(1, wait=0.3)                                        # … its Wi-Fi tile's switch (status.c's HOT_P_WIFI)
check("the control center's Wi-Fi tile says Piggyback, and its switch opens this screen: the network is left alone",
      tile and on("piggyback") and s.sees("Linked") and os.path.exists(f"{run}/state") and len(calls()) == 1, s.seen().words())
check("a second browser while one is linked: busy", req(f"/{tok}/hello", b"sid=") == (200, {"state": "busy"}))

def synced(n): return s.wait_for(lambda: s.logtext().count("pyapp journal: its background sync ") == n, 10)   # (Journal's Nth sync is over)
done = synced(1)   # (a memo can be put in its file)
memo_add(s.home, N2, "09:02")
quiet.set(); th.join()
silent = s.wait_log("piggyback: the phone's page stopped answering", 12) and s.wait_sees("The phone's page isn't answering")
th = poll()
again = s.wait_for(lambda: len(jobs) == 2, 20) and s.logtext().count("piggyback: linked") == 2
st = req(f"/{tok}/result/{jobs[-1]['id']}?sid={sid}&status=503", b"busy")[0] if again else 0
check("the page silent: not linked; back: linked, the apps sync again; an answer the server refused leaves the memo without words",
      done and silent and again and jobs[-1]["name"] == N2 and st == 200 and s.wait_log("The server answered 503 (through the phone)", 8)
      and synced(2) and not memo(N2).get("heard"), f"{done} {silent} {again} {st} {s.logtext()[-600:]}")
s.mark(); s.press("Stop: back to Wi-Fi", wait=0.2); quiet.set(); th.join()
check("Stop: the network's stop asked for, the page gone, Start again on the screen",
      s.wait_for(lambda: [c.split()[0] for c in calls()] == ["start", "stop"], 8) and s.wait_for(lambda: req(f"/{tok}/")[0] == 0, 8) and s.wait_sees("Start"),
      f"{calls()} {s.seen().words()}")

# the page itself (device/pages/piggyback.html's script, under Node): a new start, it asks, is allowed, and carries the memo
node = shutil.which("node")
s.press("Start", wait=0.2)
s.wait_for(lambda: token() not in ("", tok), 8)
tok2 = token()
check("a new start, a new token", len(tok2) == 32 and tok2 != tok and [c.split()[0] for c in calls()] == ["start", "stop", "start"], f"{tok2!r} {calls()}")
if node:
    pg = subprocess.Popen([node, f"{ROOT}/tools/piggyback-page.js", f"{ROOT}/device/pages/piggyback.html", f"http://127.0.0.1:{port}/{tok2}", "60"],
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    atexit.register(pg.kill)
    asks = on("piggyback_ask", 15) and s.sees("A device · a browser")
    if asks: s.press("Allow", wait=0.2)
    carried = s.wait_for(lambda: memo(N2).get("heard") == 1 and memo(N2).get("text") == WORDS, 30)
    pg.terminate()
    out = pg.communicate()[0]
    check("the page's own script asks as what it is and, allowed, carries the memo: ABVStudio got the recording, the key and the format, and Journal the words",
          asks and carried and got == [("Bearer test-key", True, True)], f"{asks} {carried} {got} {memo(N2)} {s.since()[-600:]}")
    check("… and says so: waiting, linked, the answer back", all(w in out for w in ("state: Waiting for", "state: Linked", "answer back to")), out[-400:])
else: print("(no node here: the page's own script not run)")
os.unlink(f"{run}/state")   # the network gone by itself (hostnet.sh's guard: the slate slept, 30 minutes)
check("the network gone by itself: the screen says so, and it is off", s.wait_sees("The slate's network stopped", 8) and s.sees("Start"), s.seen().words())

# the shell gone while Piggyback is up (a crash, a deploy): its page's server goes with it, whether or not a page asks
s.mark(); s.press("Start", wait=0.2)
up = s.wait_log("piggyback: the page is up", 8, since=True) and server()[0] != 0
s.p.kill(); s.p.wait()
gone = s.wait_for(lambda: server()[0] == 0, 2)
def free():   # the port can be listened on again: a page's server started on it says it is ready
    sv = subprocess.Popen([s.host, "piggyback-serve", str(port), "f" * 32, tmp], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=s.env)
    said = sv.stdout.readline().strip()
    sv.stdin.close()
    try: sv.wait(5)
    except subprocess.TimeoutExpired: sv.kill()
    return said == f"ready {port}"
check("the shell ended while Piggyback is up: the page's server ends within two seconds, no request made of it, and its port is free",
      up and gone and free(), f"{up} {gone} server: {server()}")
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
