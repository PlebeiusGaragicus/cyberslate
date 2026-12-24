#!/usr/bin/env python3
"""
tests/apps-contract-test.py — what an app may ask, and what it never does (docs/device-contract.md, "Apps"), by a small
Python app of the test's own (Probe, planted as a vibe-coded one) under the shell, the real power daemon and stand-ins
for the two radios' daemons.
  1. Every line it could think of to set the light, switch a radio, or sleep, wake or lock the slate: nothing of it
     done; and asking for the network does not turn Wi-Fi on.
  2. A system key and another app's data, asked of the system: neither, though its own are given it. (What its process
     could open by itself is tests/jail-test.py's.)
  3. Its web request is a job: standby holds while it runs and its face says so, and is a sleep after it.
  4. No place is restored: left on its second page and opened again, its first one, ended or still at work; Books, left
     in a book, opens at its shelf.
  5. It crashes: a screen with what happened and where, a ticket filed, the log kept, Open it again; Back leaves.
Usage: python3 -I tests/apps-contract-test.py [BUILD_DIR/cyberslate-host]
"""
import atexit, http.server, json, os, shutil, sys, tempfile, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import drive
from drive import ROOT, Slate
host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-600:]))
def read(p): return open(p, errors="replace").read() if os.path.exists(p) else ""

tmp = tempfile.mkdtemp(prefix="apps-contract-")
atexit.register(shutil.rmtree, tmp, ignore_errors=True)
KD = drive.make_cs_dir(f"{tmp}/dir", ROOT, skip=("vibe", "examples"))
os.makedirs(f"{KD}/vibe/probe")
open(f"{KD}/vibe/probe/app.json", "w").write('{"name": "Probe"}\n')
open(f"{KD}/vibe/probe/main.py", "w").write('''
import json, os
import slate
from slate import *

NEVER = [{"c": c, **kw} for c in ("light", "light_set", "frontlight", "warmth", "led", "standby", "sleep", "suspend", "wake", "awake",
         "stay", "lock", "power", "poweroff", "reboot", "radio", "netd", "btd", "powerd", "bt", "bluetooth", "boondocking", "wifi")
         for kw in ({}, {"do": "off", "on": 0, "level": 1, "m": "off"}, {"do": "on", "on": 1, "level": 20, "m": "on"})]

class Second(Screen):
    name = "second"
    def draw(self, d):
        d.clear(WHITE); d.header("Probe"); d.text(SANS, 14, MARGIN, 200, BLACK, "The second page")
    def event(self, e):
        if e.type == "tap" and e.hot == HOT_BACK: self.app.pop()

class First(Screen):
    name, said = "first", ""
    def draw(self, d):
        d.clear(WHITE); d.header("Probe"); d.text(SANS, 14, MARGIN, 120, BLACK, "The first page")
        for i, w in enumerate(("Deeper", "Reach", "Network", "Look", "Work", "Crash")): d.button(i + 1, MARGIN, 180 + 80 * i, 300, 66, w)
        d.text(SANS, 14, 500, 200, BLACK, self.said)
        for i, p in enumerate(self.pictures()): d.image(p, 500, 300 + 160 * i, 200, 120, missing="No picture %d" % i)
    def theirs(self, p): return os.path.join(os.path.dirname(self.app.data), p)   # (another app's folder, beside its own)
    def pictures(self): return [os.path.join(self.app.data, "own.jpg"), self.theirs("photos/full/ph001.jpg")]
    def event(self, e):
        a = self.app
        if e.type != "tap": return
        if e.hot == HOT_BACK: a.pop()
        elif e.hot == 1: a.push(Second)
        elif e.hot == 2:
            a.keep_awake()
            for c in NEVER: a._send(c)
            self.said = "Reached"
        elif e.hot == 3: a.wifi_do("auto_on"); self.said = "Asked for the network"
        elif e.hot == 4: self.look()
        elif e.hot == 5: a.https(os.environ["PROBE_URL"], self.worked); self.said = "At work"
        elif e.hot == 6: return {}["the missing thing"]
        a.redraw(RD_FAST)
    def worked(self, r): self.said = "Done: " + r.text; self.app.redraw(RD_FAST)
    def look(self):
        a, feed = self.app, self.theirs("calendar/feeds/c1.ics")
        def got(r):
            with open(os.path.join(a.data, "look.json"), "w") as f:
                json.dump({"url": a.secret_env("llm.env", "LLM_URL"), "key": a.secret_env("llm.env", "API_KEY"),
                           "own_feed": len(a.ical([os.path.join(a.data, "own.ics")], 0, 4e9)), "feed": len(a.ical([feed], 0, 4e9)),
                           "own_picture": a.image_size(self.pictures()[0]), "picture": a.image_size(self.pictures()[1]),
                           "tickets": a._ask("tickets_read", [["all", 5]])[0]}, f)
            self.said = "Looked"; a.redraw(RD_FAST)
        a.https(os.environ["PROBE_URL"], got, auth="keys")

app = slate.App("probe", First)
''')

# a server of the test's: each request's Authorization, answered once `go` is set
asked, go = [], threading.Event()
class Server(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        asked.append(self.headers.get("Authorization"))
        go.wait(60)
        self.send_response(200); self.send_header("Content-Length", "5"); self.end_headers(); self.wfile.write(b"ready")
    def log_message(self, *a): pass
srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Server)
threading.Thread(target=srv.serve_forever, daemon=True).start()

SEED = f"{ROOT}/tools/shots-seed"
PICTURE = "photos/full/ph001.jpg"
def slate(app="probe", files=None, sleep_ms=60000, **kw):
    s = Slate(app, host=host, powerd="real", evdev=True, files=files, powerd_env={"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": str(sleep_ms)},
              env={"CYBERSLATE_DIR": KD, "CYBERSLATE_SSH_PID": "/nonexistent/no-sshd.pid", "PROBE_URL": "http://127.0.0.1:%d/" % srv.server_port}, **kw)
    s.wait_log("standby: stayed by", 3.0)   # (the shell's first telling of what stays it)
    return s
def home(s): s.swipe(500, 10, 500, 400, steps=10)   # the swipe down from the top edge
def open_probe(s):                                  # its tile: on the vibe-coded apps' page
    if not s.sees("Probe"): s.swipe(850, 400, 200, 400)
    s.press("Probe", wait=1.0)

def radios(s): return [c for c in s.md.netd_cmds + s.md.btd_cmds if c.split()[0] not in ("status", "subscribe", "dump")]

# ---- 1. the light, the radios, the slate's state: not an app's ----
s = slate(daemons={"wifi_radio": 0, "bt_state": 1})
try:
    s.d.cmd("light set 12")
    was = s.d.cmd("status")
    s.mark(); s.press("Reach"); said = s.wait_sees("Reached"); time.sleep(1.0)
    check("1a. every line an app could think of: the light, the state and what stays it as they were, neither radio's daemon told a thing, no lock",
          said and "state=active light=12 " in was and s.d.cmd("status") == was and not radios(s) and s.seen().screen == "probe"
          and not any(w in s.since() for w in ("standby:", "sleeps", "lock:")), (was, s.d.cmd("status"), radios(s), s.since()))
    before = radios(s); s.press("Network"); said = s.wait_sees("Asked for the network"); time.sleep(1.0)
    check("1b. the network asked for with Wi-Fi off: it stays off", said and radios(s) == before, radios(s))
finally:
    s.close()

# ---- 2. a system key, another app's data ----
s = slate(files={"probe/.pyapp": "", "probe/own.ics": read(f"{SEED}/calendar/feeds/c1.ics")})
try:
    shutil.copy(f"{SEED}/{PICTURE}", f"{s.home}/probe/own.jpg")
    go.set(); s.press("Look"); s.wait_sees("Looked", 8)
    try: r = json.loads(read(f"{s.home}/probe/look.json"))
    except ValueError: r = {}
    check("2a. a system key: not its address, not the key, and a request that wants one is not sent", r.get("url") == "" and r.get("key") == ""
          and "seed-not-a-key" in read(f"{s.tmp}/sec/llm.env") and not asked, (r, asked))
    check("2b. Calendar's feed and Photos' picture: none of either, its own read and drawn; the owner's tickets not listed",
          r.get("feed") == 0 and r.get("own_feed", 0) > 0 and r.get("picture") is None and r.get("own_picture") and "error" in (r.get("tickets") or {})
          and s.sees("No picture 1") and not s.sees("No picture 0"), (r, s.seen().words()))
    os.makedirs(f"{s.tmp}/sec/grants", exist_ok=True)
    def granted(to):
        with open(f"{s.tmp}/sec/grants/probe", "w") as f: f.write(f"keys=llm.env:API_KEY\nhost={to}\n")
        os.unlink(f"{s.home}/probe/look.json")
        s.press("Look"); s.wait_for(lambda: read(f"{s.home}/probe/look.json").endswith("}"), 8)
        return json.loads(read(f"{s.home}/probe/look.json") or "{}")
    r = granted("api.example.org"); none = not asked
    granted("127.0.0.1")
    check("2c. granted that key: told its address and still never the key, which the system sends for it, and to no host but the grant's",
          r.get("url") == "https://llm.invalid/v1" and r.get("key") == "" and none and asked == ["Bearer seed-not-a-key"], (r, none, asked))
finally:
    s.close()

# ---- 3. a job holds standby for as long as it runs ----
s = slate(sleep_ms=700)
try:
    go.clear(); s.mark()
    s.press("Work"); on = s.wait_log("hold: job on (an app is fetching)", 5, since=True)
    s.power(wait=0); s.wait_state("standby")
    time.sleep(3.0)
    check("3a. a request running: standby holds, four times its time and more", on and s.wait_state("standby", 0.1), s.d.cmd("status") + s.since()[-300:])
    check("3b. … and its face says so, and what comes after", "Working: an app is fetching. Then it sleeps" in " ".join(s.seen().words()), s.seen().words())
    go.set()
    check("3c. the request over: standby is a sleep", s.wait_log("standby: the slate sleeps", 45, since=True) and "hold: job off" in s.since(),
          s.d.cmd("status") + s.since()[-400:])
finally:
    go.set(); s.close()

# ---- 4. no place is restored ----
s = slate()
try:
    s.press("Deeper"); deep = s.sees("The second page")
    s.mark(); home(s); s.wait_for(lambda: s.seen().screen != "probe"); ended = s.wait_log("pyapp probe: ended", 4, since=True)
    open_probe(s)
    check("4a. left on its second page and opened again: its first", deep and ended and s.wait_sees("The first page"), s.seen().words())
    go.clear(); s.press("Work"); s.press("Deeper"); deep = s.sees("The second page")
    s.mark(); home(s); s.wait_for(lambda: s.seen().screen != "probe"); open_probe(s)
    check("4b. … and left at work, so that it was still running: its first page too", deep and s.wait_log("opened again (it was still running", since=True)
          and s.wait_sees("The first page"), (s.seen().words(), s.since()[-300:]))
finally:
    go.set(); s.close()
s = slate("books")
try:
    s.press("Glaze"); s.press("Read", wait=1.5); read_ = s.seen().screen
    home(s); s.wait_for(lambda: s.seen().screen == "apps"); s.press("Books", wait=1.0)
    check("4c. Books, left in a book: opens at its shelf", read_ == "reader" and s.seen().screen == "books", (read_, s.seen().screen))
finally:
    s.close()

# ---- 5. a crash ----
s = slate()
try:
    s.mark(); s.press("Crash")
    up = s.wait_sees("Probe stopped")
    check("5a. it crashes: a screen with what happened, where, and the log's name", up and s.sees("KeyError") and s.sees("the missing thing")
          and s.sees("main.py") and s.sees("logs/pyapp-probe.txt"), s.seen().words())
    d = f"{s.home}/vibecode"
    def mine(): return [t for t in (read(f"{d}/{f}") for f in os.listdir(d) if f.startswith("T-") and f.endswith(".txt")) if "from: probe" in t]
    t = mine()
    check("5b. a ticket filed and said: open, with the error, the line and the screen as it was; the traceback kept in the app's log",
          len(t) == 1 and all(w in t[0] for w in ("status: open", "probe crashed: KeyError", "Traceback", "main.py", "screenshot: ")) and s.logged("open toast")
          and "Traceback" in read(f"{s.home}/logs/pyapp-probe.txt"), (t, s.since()[-400:]))
    s.wait_for(lambda: s.seen().screen == "probe", 8)   # (the note gone: a finger on it would only put it away)
    s.press("Open it again", wait=1.0)
    check("5c. Open it again: it runs, from its first page", s.wait_sees("The first page") and not s.sees("Probe stopped"), s.seen().words())
    s.press("Crash"); s.wait_sees("Probe stopped"); s.back()
    check("5d. crashed again: no second ticket for it, and Back leaves to Apps", len(mine()) == 1 and s.wait_for(lambda: s.seen().screen in ("apps", "vibeapps")), (len(mine()), s.seen().screen))
finally:
    s.close()
srv.shutdown()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
