#!/usr/bin/env python3
"""
tests/calendar-test.py — Calendar (cyberslate/pyapps/calendar) by real touches on the Mac, against a local server that
stands for the calendars' feeds
and the Google script:
  1. it opens on the tab kept (data/view), its events read by cyberslate (app.ical)
  2. as it opens with feeds an hour old it fetches them, each by its secret address's name (never the address):
     a feed that changed is shown; one that isn't an iCalendar file leaves the kept one; the arrows say so
  3. no address in the app's data folder or the logs
  4. Settings: a calendar hidden (kept in calendars.json: still synced, not shown)
  5. … a calendar added: its address goes to cyberslate (root's, 0600), its feed is fetched
  6. New event: sent to the script with the granted token in the body (the app wrote {{KEY}}), shown at once
     (added-events.jsonl), Basil (editable)
  7. Edit it (calendar:event:UID, Edit): only what changed is sent; Delete: two taps
  8. the tabs: To-do, and back; the control center's shortcuts by name (todo, day, today)
  9. `cyberslate sleep-sync --force`: both of its syncs with no screen
Usage: python3 -I tests/calendar-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server, json, os, shutil, subprocess, sys, tempfile, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate

host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-500:]))

TMP = tempfile.mkdtemp(prefix="calendar-test-")
got, posts = [], []
FEED = "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:VEVENT\r\nUID:f-1\r\nSUMMARY:%s\r\nDTSTART;VALUE=DATE:%s\r\nDTEND;VALUE=DATE:%s\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n"
def day(n=0): return time.strftime("%Y%m%d", time.localtime(time.time() + n * 86400))
script_answer = {"ok": True, "id": "EV-1"}


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def send(self, code, b, typ="text/calendar"):
        self.send_response(code); self.send_header("Content-Type", typ); self.send_header("Content-Length", str(len(b))); self.end_headers()
        self.wfile.write(b)

    def do_GET(self):
        got.append(self.path)
        if self.path.startswith("/secret-a/home.ics"): self.send(200, (FEED % ("Fetched event", day(), day(1))).encode())
        elif self.path.startswith("/secret-b/work.ics"): self.send(200, (FEED % ("Work thing", day(), day(1))).encode())
        elif self.path.startswith("/secret-c/garden.ics"): self.send(200, b"<html>sign in</html>", "text/html")
        elif self.path.startswith("/secret-d/dock.ics"): self.send(200, (FEED % ("Dock day", day(1), day(2))).encode())
        else: self.send(404, b"no")

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        try: j = json.loads(body)
        except ValueError: j = {"bad": body[:100].decode("latin-1")}
        posts.append(j)
        a = {"ids": ["EV-1", "f-1"]} if j.get("action") == "basil" else {"ok": True, "deleted": True} if j.get("action") == "delete" else script_answer
        self.send(200, json.dumps(a).encode(), "application/json")


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
U = "http://127.0.0.1:%d" % srv.server_address[1]

SEC = f"{TMP}/sec"
os.makedirs(f"{SEC}/pyapps/calendar", mode=0o700)
os.makedirs(f"{SEC}/grants", mode=0o700)
for cid, path in (("c1", "/secret-a/home.ics?t=tok-aaa"), ("c2", "/secret-b/work.ics"), ("c3", "/secret-c/garden.ics")):
    with open(f"{SEC}/pyapps/calendar/cal-{cid}.url", "w") as f: f.write(U + path + "\n")
with open(f"{SEC}/add-event.env", "w") as f: f.write("URL=%s/script\nTOKEN=tok-script-1\n" % U)
with open(f"{SEC}/grants/calendar", "w") as f: f.write("keys=add-event.env:TOKEN\nhost=127.0.0.1\n")
SEED = f"{TMP}/seed"
shutil.copytree(f"{ROOT}/tools/shots-seed", SEED)
C = f"{SEED}/calendar"
with open(f"{C}/view", "w") as f: f.write("week\n")
with open(f"{C}/add-event.json", "w") as f: json.dump({"calendar": "Home"}, f)
ENV = {"CYBERSLATE_SECRETS": SEC, "CYBERSLATE_FAKE_IP": "192.168.1.9"}
def plog(s):
    try: return open(f"{s.home}/logs/pyapp-calendar.txt", errors="replace").read()
    except OSError: return ""
def wait(fn, secs=12):
    t = time.time()
    while time.time() - t < secs:
        if fn(): return True
        time.sleep(0.25)
    return False
def cals(s): return json.load(open(f"{s.home}/calendar/calendars.json"))
def typed(s, text):   # (the harness's typed word is 15 characters at most: a long one in pieces)
    for k, w in enumerate(text.split(" ")):
        if k: s._line("type space")
        for i in range(0, len(w), 12): s._line(f"type {w[i:i + 12]}")
    time.sleep(0.8)

# ---- 1, 2, 3: it opens, fetches
s = Slate("calendar", host=host, seed=SEED, env=ENV, wait=2.5)
D = f"{s.home}/calendar"
check("1 it opens (a Python app's first frame), its events read", "first frame" in plog(s) and "events in 3 calendars" in plog(s), plog(s)[-400:])
wait(lambda: "calendars fetched" in s.logtext() + plog(s))
log = s.logtext() + plog(s)
check("2 the feeds fetched as it opens: each asked for once", sorted(p.split("?")[0] for p in got) ==
      ["/secret-a/home.ics", "/secret-b/work.ics", "/secret-c/garden.ics"], got)
check("2 … a changed feed kept, one that isn't iCalendar not", "Fetched event" in open(f"{D}/feeds/c1.ics").read()
      and "BEGIN:VCALENDAR" in open(f"{D}/feeds/c3.ics").read() and "2 of 3 calendars fetched" in log, log[-300:])
wait(lambda: "Fetched event" in "".join(l for l in plog(s).splitlines()[-1:]) or True, 1)
alltext = ""
for dp, _, fs in os.walk(D):
    for f in fs: alltext += open(os.path.join(dp, f), errors="replace").read()
check("3 no address in its data folder or the logs", "secret-a" not in alltext and "tok-aaa" not in alltext and "tok-aaa" not in log
      and "secret-a" not in log, [l for l in log.splitlines() if "secret-" in l][:3])
s.close()

# ---- 4, 5: Settings
got.clear()
s = Slate("calendar:settings", host=host, seed=SEED, env=ENV, wait=2.5)
D = f"{s.home}/calendar"
s.tap(680, 747, wait=0.8)   # Work's switch (the page's rows from 268: the To-do's heading and three rows, the calendars' heading, Home, Work)
check("4 a calendar hidden: kept", [c.get("hidden") for c in cals(s)] == [None, 1, None], cals(s))
s.tap(300, 903, wait=1.0)   # Add a calendar
typed(s, "Dock %s/secret-d/dock.ics" % U)
s.key("enter", wait=1.5)
wait(lambda: os.path.exists(f"{D}/feeds/c4.ics"))
uf = f"{SEC}/pyapps/calendar/cal-c4.url"
check("5 a calendar added: in calendars.json by name only", [c["name"] for c in cals(s)] == ["Home", "Work", "Garden-club", "Dock"]
      and "secret-d" not in open(f"{D}/calendars.json").read(), cals(s))
check("5 … its address cyberslate's (0600)", os.path.exists(uf) and oct(os.stat(uf).st_mode & 0o777) == "0o600" and "secret-d/dock.ics" in open(uf).read(), uf)
check("5 … its feed fetched", os.path.exists(f"{D}/feeds/c4.ics") and "Dock day" in open(f"{D}/feeds/c4.ics").read(), (got, plog(s)[-300:]))
s.close()
os.unlink(uf)

# ---- 6, 7: New event, Edit, Delete
posts.clear()
s = Slate("calendar", host=host, seed=SEED, env=ENV, wait=3.0)
D = f"{s.home}/calendar"
wait(lambda: "calendars fetched" in plog(s) + s.logtext())
time.sleep(1.0)
s.tap(465, 44, wait=1.2)                # +
s.type("Tea with Ada", wait=0.6)
s.tap(510, 44, wait=0.5)                # Save
wait(lambda: any("title" in p for p in posts))
time.sleep(1.5)
new = next((p for p in posts if p.get("title")), {})
check("6 New event: sent with the granted token in the body", new.get("token") == "tok-script-1" and new.get("title") == "Tea with Ada"
      and isinstance(new.get("start"), int) and new.get("end", 0) - new.get("start", 0) == 3600, posts)
added = open(f"{D}/added-events.jsonl").read() if os.path.exists(f"{D}/added-events.jsonl") else ""
check("6 … kept to show at once, Basil", '"id":"EV-1"' in added and "Tea with Ada" in added
      and "EV-1" in open(f"{D}/basil-events.txt").read(), added)
check("6 … the token in no log or file of the app's", "tok-script-1" not in plog(s) + s.logtext() + added, "")
check("6 … back on the calendar, read again", s.logged("pyapp calendar") and plog(s).count("events in") >= 2, plog(s)[-300:])
s.close()

# ---- 7: Edit, Delete (a Basil event of the feed's)
SEED7 = f"{TMP}/seed7"
shutil.copytree(SEED, SEED7)
with open(f"{SEED7}/calendar/feeds/c1.ics", "w") as f: f.write(FEED % ("Edit me", day(), day(1)))
with open(f"{SEED7}/calendar/feeds/synced", "w") as f: f.write("%d\n" % time.time())
with open(f"{SEED7}/calendar/basil-events.txt", "w") as f: f.write("f-1\n")
posts.clear()
s = Slate("calendar:event:f-1", host=host, seed=SEED7, env=ENV, wait=3.0)
s.tap(510, 44, wait=1.2)                # Edit
s.tap(300, 130, wait=0.8)               # its title: the keyboard
s.type("again", wait=0.6)
s.tap(510, 44, wait=0.5)                # Save
wait(lambda: any(p.get("id") == "f-1" for p in posts))
ed = next((p for p in posts if p.get("id") == "f-1"), {})
check("7 Edit: only what changed is sent, by its id", ed.get("token") == "tok-script-1" and list(ed.get("set", {})) == ["title"]
      and ed["set"]["title"].startswith("Edit me") and ed["set"]["title"] != "Edit me", (posts, plog(s)[-300:]))
s.close()
posts.clear()
s = Slate("calendar:event:f-1", host=host, seed=SEED7, env=ENV, wait=3.0)
D = f"{s.home}/calendar"
s.tap(510, 44, wait=1.2)                # Edit
s.tap(380, 945, wait=0.8)               # Delete this event -> confirm card in upper half
check("7 Delete once: nothing sent", not posts, posts)
s.tap(519, 502, wait=0.5)               # confirm card's Delete
wait(lambda: any(p.get("action") == "delete" for p in posts))
time.sleep(1.0)
added = open(f"{D}/added-events.jsonl").read() if os.path.exists(f"{D}/added-events.jsonl") else ""
check("7 Delete confirm: sent, hidden at once", any(p == {"token": "tok-script-1", "id": "f-1", "action": "delete"} for p in posts)
      and '"deleted":1' in added, (posts, added))
s.close()
shutil.rmtree(TMP, ignore_errors=True)

# ---- 8: the names the system opens it by
TMP = tempfile.mkdtemp(prefix="calendar-test-")
for name, want in (("todo", "todo"), ("day", "calendar"), ("today", "today"), ("todo:item:1", "todo_item")):
    s = Slate(name, host=host, wait=2.5)
    lg = plog(s)
    check(f"8 `cyberslate {name}`: Calendar's own screen", "first frame" in lg and "CRASH" not in lg and "no screen" not in lg, lg[-300:])
    s.close()
s = Slate("calendar", host=host, wait=2.5)
s.tap(112, 125, wait=1.0)   # the To-do tab
s.tap(468, 125, wait=1.0)   # Week
lg = plog(s)
check("8 the tabs: To-do and back, one process", lg.count("started ") == 1 and "CRASH" not in lg and lg.count("events in") >= 2, lg[-400:])
s.close()

# ---- 9: both syncs with no screen
got.clear()
SEC = f"{TMP}/sec"
os.makedirs(f"{SEC}/pyapps/calendar", mode=0o700)
with open(f"{SEC}/pyapps/calendar/cal-c1.url", "w") as f: f.write(U + "/secret-a/home.ics\n")
r = subprocess.run([f"{ROOT}/tools/shots.sh", "--env", f"{TMP}/w"], capture_output=True, text=True, env=dict(os.environ, BUILD_DIR=os.path.dirname(host)))
E = dict(os.environ, **dict(l.split("=", 1) for l in r.stdout.splitlines() if "=" in l and not l.startswith("SEED_BOOK")))
Hm = E["CYBERSLATE_HOME"]
os.makedirs(f"{Hm}/pyapps", exist_ok=True)
with open(f"{Hm}/pyapps/calendar.caps", "w") as f: f.write("face=1\nsync=0\nbg=1\n")
E.update(CYBERSLATE_FAKE_IP="192.168.1.9", CYBERSLATE_LOG=f"{Hm}/logs/sleep.txt", CYBERSLATE_SECRETS=SEC, CYBERSLATE_DIR=__import__("drive").cs_dir(ROOT))
E.pop("CYBERSLATE_PREVIEW", None)
from mock_daemons import MockDaemons
with MockDaemons(f"{TMP}/s", wifi_radio=1, wifi_state="CONNECTED") as md:
    E.update(md.env())
    subprocess.run([host, "sleep-sync", "--force"], env=E, capture_output=True, timeout=200)
sl = open(f"{Hm}/logs/sleep.txt", errors="replace").read() if os.path.exists(f"{Hm}/logs/sleep.txt") else ""
check("9 sleep-sync: the app's sync run with no screen, a feed fetched", "/secret-a/home.ics" in got and "Fetched event" in open(f"{Hm}/calendar/feeds/c1.ics").read(), (got, sl[-400:]))
shutil.rmtree(TMP, ignore_errors=True)
print("%d of %d passed" % (sum(ok), len(ok)))
sys.exit(0 if all(ok) else 1)
