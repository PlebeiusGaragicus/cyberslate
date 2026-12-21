#!/usr/bin/env python3
"""
tests/todo-sync-test.py — the To-do's CalDAV sync (cyberslate/pyapps/calendar/caldav.py)
against a LOCAL Radicale, with urllib playing both the slate's requests and the iPhone (objects shaped like iOS
Reminders': VTIMEZONE, VALARM, X-APPLE-*, a DUE with a time). Then once end to end on the Mac build: `cyberslate sleep-sync
--force` runs the app's sync with no screen, its requests through cyberslate (https-once), the login from the app's secret.

Radicale: started here with uvx (its cache in .build/uv-cache), on a free port, a scratch folder, user kindle:testpw.
Without uv: says so and passes (the sync's logic is then untested here).
Usage: python3 -I tests/todo-sync-test.py [BUILD_DIR/cyberslate-host]
"""
import base64, json, os, re, shutil, socket, subprocess, sys, tempfile, time, urllib.error, urllib.request
os.environ["TZ"] = "PST8PDT,M3.2.0,M11.1.0"
time.tzset()
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{ROOT}/pyapps/calendar")
sys.path.insert(0, f"{ROOT}/tests")
import caldav, store as storemod

host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-600:]))

TMP = tempfile.mkdtemp(prefix="todo-sync-test-")
uvx = shutil.which("uvx")
if not uvx:
    print("ok   (skipped: no uvx here, so no Radicale; the sync's logic is untested)")
    sys.exit(0)
s = socket.socket(); s.bind(("127.0.0.1", 0)); PORT = s.getsockname()[1]; s.close()
os.makedirs(f"{TMP}/rad")
open(f"{TMP}/users", "w").write("kindle:testpw\n")
open(f"{TMP}/rad.conf", "w").write("[server]\nhosts = 127.0.0.1:%d\n[auth]\ntype = htpasswd\nhtpasswd_filename = %s/users\n"
                                   "htpasswd_encryption = plain\n[storage]\nfilesystem_folder = %s/rad\n[logging]\nlevel = info\n"
                                   % (PORT, TMP, TMP))
env = dict(os.environ, UV_CACHE_DIR=f"{ROOT}/.build/uv-cache", UV_TOOL_DIR=f"{ROOT}/.build/uv-tools")
rad = subprocess.Popen([uvx, "--from", "radicale==3.5.*", "radicale", "--config", f"{TMP}/rad.conf"], env=env,
                       stdout=open(f"{TMP}/rad.log", "w"), stderr=subprocess.STDOUT)
RAD = f"http://127.0.0.1:{PORT}"
COL = f"{RAD}/kindle/todo-test/"
AUTH = "Basic " + base64.b64encode(b"kindle:testpw").decode()


class Resp:
    def __init__(self, status, data=b"", headers=None):
        self.status, self.data, self.headers, self.refused = status, data, {k.lower(): v for k, v in (headers or {}).items()}, False


def http(method, url, headers=None, body=None, auth=AUTH):
    h = dict(headers or {})
    if auth: h["Authorization"] = auth
    rq = urllib.request.Request(url, data=body.encode() if isinstance(body, str) else body, method=method, headers=h)
    try:
        with urllib.request.urlopen(rq, timeout=20) as r: return Resp(r.status, r.read(), dict(r.headers))
    except urllib.error.HTTPError as e: return Resp(e.code, e.read(), dict(e.headers))
    except (urllib.error.URLError, OSError): return Resp(0)


for _ in range(120):
    if http("OPTIONS", RAD + "/").status: break
    time.sleep(0.5)
else: sys.exit("Radicale didn't start: " + open(f"{TMP}/rad.log").read()[-500:])
http("DELETE", COL)
mk = ('<?xml version="1.0" encoding="utf-8"?><C:mkcalendar xmlns:D="DAV:" xmlns:C="urn:ietf:params:xml:ns:caldav"><D:set><D:prop>'
      '<C:supported-calendar-component-set><C:comp name="VTODO"/></C:supported-calendar-component-set></D:prop></D:set></C:mkcalendar>')
if http("MKCALENDAR", COL, {"Content-Type": "application/xml"}, mk).status != 201: sys.exit("can't make the collection")

ST = storemod.Store(f"{TMP}/todo")
LOG = []


def sync(url=COL, auth=AUTH, stop_after_put=False, during=None):
    """One sync through urllib (as app.https would): its status and counts."""
    g = caldav.sync(ST, url)
    r, n = None, 0
    try:
        while True:
            q = g.send(r)
            n += 1
            if during and n == 2: during()   # (an edit made here while it runs)
            r = http(q["method"], q["url"], q.get("headers"), q.get("body"), auth)
            if stop_after_put and q["method"] == "PUT" and 200 <= r.status < 300: g.close(); return "cut", None
    except StopIteration as e:
        status, R = e.value
        LOG.extend(R.log)
        return status, (R.n_down, R.n_up, R.n_del, R.n_gone)


def items():
    with ST: return [dict(t) for t in ST.items]
def row(title): return next((t for t in items() if t.get("title") == title), None)
def change(_title, **kw):
    with ST:
        t = next(t for t in ST.items if t.get("title") == _title)
        for k, v in kw.items():
            if v is None: t.pop(k, None)
            else: t[k] = v
        ST.touch(t)
        ST.save()
def add(title, priority="soon", due=None, notes=""):
    with ST:
        t = ST.add()
        t.update(title=title, priority=priority, notes=notes)
        if due: t["due"] = due
        ST.save()
def delete(title):
    with ST:
        ST.delete(next(t for t in ST.items if t.get("title") == title))
        ST.save()
def kget(title):
    t = row(title)
    return http("GET", RAD + t["href"]).data.decode() if t and t.get("href") else ""
def pget(uid): return http("GET", f"{COL}{uid}.ics").data.decode()
def pput(uid, text): return http("PUT", f"{COL}{uid}.ics", {"Content-Type": "text/calendar"}, text.replace("\r\n", "\n").replace("\n", "\r\n")).status
def pdel(uid): return http("DELETE", f"{COL}{uid}.ics").status
def code(uid): return http("GET", f"{COL}{uid}.ics").status

TZBLOCK = """BEGIN:VTIMEZONE
TZID:America/Los_Angeles
BEGIN:DAYLIGHT
TZOFFSETFROM:-0800
RRULE:FREQ=YEARLY;BYMONTH=3;BYDAY=2SU
DTSTART:20070311T020000
TZNAME:PDT
TZOFFSETTO:-0700
END:DAYLIGHT
BEGIN:STANDARD
TZOFFSETFROM:-0700
RRULE:FREQ=YEARLY;BYMONTH=11;BYDAY=1SU
DTSTART:20071104T020000
TZNAME:PST
TZOFFSETTO:-0800
END:STANDARD
END:VTIMEZONE"""
PHONE = {}
def phone(uid, summary, extra):   # an iOS-style reminder
    PHONE[uid] = ("BEGIN:VCALENDAR\nVERSION:2.0\nPRODID:-//Apple Inc.//iPhone OS 18.1//EN\nCALSCALE:GREGORIAN\n%s\nBEGIN:VTODO\n"
                  "CREATED:20261103T180000Z\nDTSTAMP:20261103T180500Z\nLAST-MODIFIED:20261103T180500Z\nSEQUENCE:0\nSUMMARY:%s\n"
                  "UID:%s\nX-APPLE-SORT-ORDER:752344500\n%s\nEND:VTODO\nEND:VCALENDAR\n" % (TZBLOCK, summary, uid, extra))
    return pput(uid, PHONE[uid])
def lines(t): return [l for l in t.replace("\r", "").split("\n")]
def diff_names(a, b):
    la, lb = set(lines(a)), set(lines(b))
    return sorted({("<", l.split(":")[0].split(";")[0]) for l in la - lb} | {(">", l.split(":")[0].split(";")[0]) for l in lb - la})

print("1. a todo.jsonl from before the sync")
os.makedirs(ST.dir, exist_ok=True)
old = ['{"title":"Old ASAP","priority":"asap","due":"2026-11-05","created":"2026-10-29"}',
       '{"title":"Old notes","notes":"a, b; c \\\\ d\\nline 2 🎂","priority":"priority","created":"2026-10-30"}',
       '{"title":"Old done","priority":"soon","done":"2026-11-01","created":"2026-10-20"}',
       '{"title":"Old no priority","created":"2026-10-21"}']
open(ST.path, "w").write("\n".join(old) + "\n")
with ST: pass
L = items()
check("every item kept, each with a uid, all dirty", len(L) == 4 and all(t.get("uid") and t.get("dirty") for t in L), L)
check("fields unchanged", [t["title"] for t in L] == ["Old ASAP", "Old notes", "Old done", "Old no priority"] and
      L[1]["notes"] == "a, b; c \\ d\nline 2 🎂" and L[3]["priority"] == "soon", L)
st, n = sync()
check("first sync uploads all 4", st == "ok" and n == (0, 4, 0, 0) and not any(t.get("dirty") for t in items()), (st, n, LOG[-3:]))
check("notes survive the round trip", "DESCRIPTION:a\\, b\\; c \\\\ d\\nline 2 🎂" in kget("Old notes"), kget("Old notes"))
st, n = sync()
check("a second sync changes nothing", st == "ok" and n == (0, 0, 0, 0), (st, n))

print("2. made on the slate → the server")
add("Kindle made", "priority", "2026-11-10", "Notes, with; specials \\ and\na second line 😀")
sync()
k = lines(kget("Kindle made"))
check("PRIORITY:5", "PRIORITY:5" in k, k)
check("DUE;VALUE=DATE:20261110", "DUE;VALUE=DATE:20261110" in k)
check("notes escaped", "DESCRIPTION:Notes\\, with\\; specials \\\\ and\\na second line 😀" in kget("Kindle made").replace("\r\n ", ""))
check("STATUS:NEEDS-ACTION, no COMPLETED", "STATUS:NEEDS-ACTION" in k and not any(l.startswith("COMPLETED") for l in k))
check("UID, DTSTAMP, LAST-MODIFIED, CREATED, VERSION, PRODID", all(any(l.startswith(p + ":") for l in k) for p in
                                                                    ("UID", "DTSTAMP", "LAST-MODIFIED", "CREATED", "VERSION", "PRODID")))

print("3. made on the iPhone → the right section and date")
phone("p-asap", "Phone !!!", "PRIORITY:1\nSTATUS:NEEDS-ACTION")
phone("p-pri", "Phone !!", "PRIORITY:5\nSTATUS:NEEDS-ACTION\nDUE;VALUE=DATE:20261112\nDTSTART;VALUE=DATE:20261112")
phone("p-low", "Phone !", "PRIORITY:9\nSTATUS:NEEDS-ACTION")
phone("p-none0", "Phone none 0", "PRIORITY:0\nSTATUS:NEEDS-ACTION")
phone("p-nopri", "Phone no PRIORITY", "STATUS:NEEDS-ACTION")
phone("p-p3", "Phone 3", "PRIORITY:3")
phone("p-tz", "Phone 9am", "PRIORITY:0\nSTATUS:NEEDS-ACTION\nDUE;TZID=America/Los_Angeles:20261106T090000\n"
      "DTSTART;TZID=America/Los_Angeles:20261106T090000\nBEGIN:VALARM\nACTION:DISPLAY\nDESCRIPTION:Reminder\n"
      "TRIGGER;VALUE=DATE-TIME:20261106T170000Z\nUID:ALARM-1\nX-WR-ALARMUID:ALARM-1\nEND:VALARM")
phone("p-utc", "Phone UTC late", "DUE:20261107T060000Z")
phone("p-float", "Phone floating", "DUE:20261108T233000")
phone("p-notes", "Phone notes", "DESCRIPTION:one\\, two\\; three \\\\ four\\Nfive\\nsix 🎉\nURL;VALUE=URI:https://example.com/x")
sync()
g = lambda t, k: (row(t) or {}).get(k, "")
check("PRIORITY 1 → asap", g("Phone !!!", "priority") == "asap")
check("PRIORITY 3 → asap", g("Phone 3", "priority") == "asap")
check("PRIORITY 5 → priority, its date", g("Phone !!", "priority") == "priority" and g("Phone !!", "due") == "2026-11-12")
check("PRIORITY 9 → soon", g("Phone !", "priority") == "soon")
check("PRIORITY 0 → soon", g("Phone none 0", "priority") == "soon")
check("no PRIORITY → soon", g("Phone no PRIORITY", "priority") == "soon")
check("TZID 9am → 2026-11-06", g("Phone 9am", "due") == "2026-11-06")
check("UTC 06:00Z → the local day before (2026-11-06)", g("Phone UTC late", "due") == "2026-11-06", g("Phone UTC late", "due"))
check("floating → its own date", g("Phone floating", "due") == "2026-11-08")
check("notes unescaped (\\N too)", g("Phone notes", "notes") == "one, two; three \\ four\nfive\nsix 🎉", g("Phone notes", "notes"))
check("created from CREATED (local date)", g("Phone !!!", "created") == "2026-11-03")

print("4. the alarm and the 9am stay when the slate edits the title")
before = pget("p-tz")
change("Phone 9am", title="Phone 9am (edited on the slate)")
st, n = sync()
after = pget("p-tz")
check("uploaded", st == "ok" and n == (0, 1, 0, 0), (st, n))
check("only SUMMARY, DTSTAMP, LAST-MODIFIED differ", diff_names(before, after) == [("<", "DTSTAMP"), ("<", "LAST-MODIFIED"), ("<", "SUMMARY"),
                                                                                     (">", "DTSTAMP"), (">", "LAST-MODIFIED"), (">", "SUMMARY")],
      diff_names(before, after))
check("VALARM, DUE with its time, DTSTART, X-APPLE kept", "TRIGGER;VALUE=DATE-TIME:20261106T170000Z" in after and
      "DUE;TZID=America/Los_Angeles:20261106T090000" in after and "X-APPLE-SORT-ORDER" in after)
before = pget("p-notes")
change("Phone notes", priority="asap")
sync()
after = pget("p-notes")
check("a priority change: PRIORITY added, DTSTAMP, LAST-MODIFIED: nothing else differs",
      diff_names(before, after) == [("<", "DTSTAMP"), ("<", "LAST-MODIFIED"), (">", "DTSTAMP"), (">", "LAST-MODIFIED"), (">", "PRIORITY")]
      and "PRIORITY:1" in after and "URL" in after, diff_names(before, after))

print("5. edits on each side")
pput("p-low", PHONE["p-low"].replace("SUMMARY:Phone !\n", "SUMMARY:Phone ! renamed on the phone\n"))
sync()
check("a phone edit arrives", row("Phone ! renamed on the phone"))
change("Kindle made", notes="changed on the slate", due="2026-11-20")
sync()
check("a Kindle edit arrives (notes, due)", "DESCRIPTION:changed on the slate" in kget("Kindle made") and "DUE;VALUE=DATE:20261120" in kget("Kindle made"))
change("Phone !!", due="2026-11-15")
sync()
check("a new date on an iPhone item: DUE as a date, its old DTSTART gone", "DUE;VALUE=DATE:20261115" in pget("p-pri") and "DTSTART;VALUE=DATE" not in pget("p-pri"))
change("Phone !!", due=None)
sync()
check("no date: DUE removed", "\nDUE" not in pget("p-pri").replace("\r", ""))

print("6. done and not done, on each side")
change("Kindle made", done=storemod.today())
sync()
k = lines(kget("Kindle made"))
check("Kindle ticks: STATUS:COMPLETED + COMPLETED (UTC) + PERCENT-COMPLETE:100", "STATUS:COMPLETED" in k and
      any(re.match(r"^COMPLETED:\d{8}T\d{6}Z$", l) for l in k) and "PERCENT-COMPLETE:100" in k, k)
change("Kindle made", done=None)
sync()
k = lines(kget("Kindle made"))
check("Kindle unticks: NEEDS-ACTION, no COMPLETED or PERCENT-COMPLETE", "STATUS:NEEDS-ACTION" in k and
      not any(l.startswith("COMPLETED") or l.startswith("PERCENT") for l in k), k)
cur = pget("p-asap").replace("\r", "")
pput("p-asap", cur.replace("STATUS:NEEDS-ACTION", "STATUS:COMPLETED\nCOMPLETED:20261103T070000Z\nPERCENT-COMPLETE:100"))
sync()
check("phone ticks → done, COMPLETED's local date (07:00Z = Nov 2 Pacific)", g("Phone !!!", "done") == "2026-11-02", row("Phone !!!"))
cur = pget("p-asap").replace("\r", "")
pput("p-asap", "\n".join(l for l in cur.replace("STATUS:COMPLETED", "STATUS:NEEDS-ACTION").split("\n")
                         if not l.startswith("COMPLETED:") and not l.startswith("PERCENT-COMPLETE")))
sync()
check("phone unticks → open", not g("Phone !!!", "done"))

print("7. deleted on each side")
delete("Phone 3")
check("a tombstone waits", any(b.get("uid") == "p-p3" for b in ST.tombs()))
sync()
check("Kindle delete → gone from the server, tombstone done", code("p-p3") == 404 and not any(b.get("uid") == "p-p3" for b in ST.tombs()))
pdel("p-nopri")
sync()
check("phone delete → gone here", not row("Phone no PRIORITY"))

print("8. Clear")
change("Phone none 0", done=storemod.today()); change("Phone floating", done=storemod.today())
sync()
with ST: ST.clear_done(); ST.save()
done = open(f"{ST.dir}/done.jsonl").read()
check("done.jsonl has them", "Phone none 0" in done and "Phone floating" in done and "Old done" in done)
sync()
check("and the server doesn't", code("p-none0") == 404 and code("p-float") == 404 and not row("Old done"))

print("9. offline: changes wait, then go")
OFF = "http://127.0.0.1:1/kindle/todo-test/"
add("Made offline", "asap")
change("Old ASAP", title="Old ASAP edited offline")
delete("Phone UTC late")
st, n = sync(OFF)
check("no network: status net, nothing lost", st == "net" and g("Made offline", "dirty") and g("Old ASAP edited offline", "dirty")
      and any(b.get("uid") == "p-utc" for b in ST.tombs()), (st, n))
st, n = sync()
check("back online: all three reach the server", st == "ok" and n == (0, 2, 1, 0) and "PRIORITY:1" in kget("Made offline") and
      code("p-utc") == 404, (st, n))

print("10. the same item changed on both sides: the server wins")
change("Phone ! renamed on the phone", title="Kindle's version")
pput("p-low", pget("p-low").replace("\r", "").replace("SUMMARY:Phone ! renamed on the phone", "SUMMARY:Phone version wins"))
sync()
check("the phone's title, logged", row("Phone version wins") and not row("Kindle's version") and any("copy wins" in l for l in LOG))
delete("Phone version wins")
pput("p-low", pget("p-low").replace("\r", "").replace("SUMMARY:Phone version wins", "SUMMARY:Edited on the phone after the slate deleted it"))
sync()
check("deleted here, edited there: it comes back", row("Edited on the phone after the slate deleted it") and
      not any(b.get("uid") == "p-low" for b in ST.tombs()))

print("10b. the server's copy changed, but nothing the slate shows: the slate's edit is kept")
phone("p-sort", "Phone sorted", "STATUS:NEEDS-ACTION")
sync()
change("Phone sorted", title="Kindle edit beside a re-sort")
pput("p-sort", re.sub(r"X-APPLE-SORT-ORDER:\d+", "X-APPLE-SORT-ORDER:111", pget("p-sort").replace("\r", "")))
LOG.clear()
sync()
check("iOS re-sorts it: the slate's title goes, the new order stays", "SUMMARY:Kindle edit beside a re-sort" in pget("p-sort") and
      "X-APPLE-SORT-ORDER:111" in pget("p-sort") and not g("Kindle edit beside a re-sort", "dirty") and not any("copy wins" in l for l in LOG))
add("Made, then the app closed mid-sync")
sync(stop_after_put=True)   # (the upload went; its answer was never applied)
change("Made, then the app closed mid-sync", notes="edited at the next open, offline")
sync()
check("an upload whose answer was lost, then edited: the edit reaches the server",
      "DESCRIPTION:edited at the next open" in kget("Made, then the app closed mid-sync") and not g("Made, then the app closed mid-sync", "dirty")
      and not any("copy wins" in l for l in LOG))
change("Kindle edit beside a re-sort", title="Kindle title, phone title next")
pput("p-sort", re.sub(r"SUMMARY:.*", "SUMMARY:Phone title wins", pget("p-sort").replace("\r", "")))
sync()
check("a real change on the phone still wins", row("Phone title wins") and any("copy wins" in l for l in LOG))

print("11. a long title (folding) and text both ways")
long = "A very long title that will need folding: " + "ünïcødé😀 " * 12 + "end"
add(long, notes="semi; colon, comma \\ back\nnewline 🎈")
sync()
raw = kget(long)
check("every line ≤ 75 octets", all(len(l.encode()) <= 75 for l in raw.split("\r\n")))
check("folded, and it unfolds to the same title", "\r\n " in raw and ("SUMMARY:" + long) in raw.replace("\r\n ", ""))
check("no UTF-8 sequence split at a fold", raw.encode().decode("utf-8") == raw)
st, n = sync()
check("it comes back the same (nothing to sync)", not g(long, "dirty") and g(long, "notes") == "semi; colon, comma \\ back\nnewline 🎈" and n == (0, 0, 0, 0), n)

print("12. an edit made while a sync runs stays")
change("Kindle made", title="Kindle made v2")
sync(during=lambda: change("Kindle made v2", title="Kindle made v3"))
check("still dirty after the sync's answer", g("Kindle made v3", "dirty"))
sync()
check("and the next sync sends it", "SUMMARY:Kindle made v3" in kget("Kindle made v3") and not g("Kindle made v3", "dirty"))

print("13. a wrong password: status auth, the change kept")
change("Kindle made v3", notes="waiting for the password")
st, n = sync(auth="Basic " + base64.b64encode(b"kindle:wrong").decode())
check("status auth, the change kept", st == "auth" and g("Kindle made v3", "dirty"), (st, n))

print("14. end to end on the Mac build: `cyberslate sleep-sync --force` runs the app's sync, no screen, its login cyberslate's")
if os.path.exists(host):
    r = subprocess.run([f"{ROOT}/tools/shots.sh", "--env", f"{TMP}/w"], capture_output=True, text=True,
                       env=dict(os.environ, BUILD_DIR=os.path.dirname(host)))
    E = dict(os.environ, **dict(l.split("=", 1) for l in r.stdout.splitlines() if "=" in l and not l.startswith("SEED_BOOK")))
    H = f"{TMP}/home"
    shutil.copytree(E["CYBERSLATE_HOME"], H, symlinks=True)
    sec = f"{TMP}/secrets"
    os.makedirs(f"{sec}/pyapps/calendar", mode=0o700)
    open(f"{sec}/pyapps/calendar/caldav.netrc", "w").write("machine 127.0.0.1 login kindle password testpw\n")
    T2 = f"{H}/calendar"   # (the app's data folder: the seed's, marked; its list replaced)
    shutil.rmtree(f"{T2}/caldav", ignore_errors=True)
    open(f"{T2}/caldav.conf", "w").write(COL + "\n")
    open(f"{T2}/todo.jsonl", "w").write('{"title":"Made on the Mac build","priority":"asap","created":"2026-11-20","uid":"MAC-1","dirty":1}\n')
    os.makedirs(f"{H}/pyapps", exist_ok=True)
    open(f"{H}/pyapps/calendar.caps", "w").write("face=1\nsync=0\nbg=1\n")
    from mock_daemons import MockDaemons
    E.update(CYBERSLATE_FAKE_IP="192.168.1.9", CYBERSLATE_HOME=H, CYBERSLATE_LOG=f"{H}/logs/sleep.txt", CYBERSLATE_SECRETS=sec, CYBERSLATE_DIR=__import__("drive").cs_dir(ROOT))
    with MockDaemons(f"{TMP}/s", wifi_radio=1, wifi_state="CONNECTED") as md:
        E.update(md.env())
        subprocess.run([host, "sleep-sync", "--force"], env=E, capture_output=True, timeout=200)
    sl = open(f"{H}/logs/sleep.txt", errors="replace").read() if os.path.exists(f"{H}/logs/sleep.txt") else ""
    pl = open(f"{H}/logs/pyapp-calendar.txt", errors="replace").read() if os.path.exists(f"{H}/logs/pyapp-calendar.txt") else ""
    t2 = [json.loads(l) for l in open(f"{T2}/todo.jsonl")]
    mac = next((t for t in t2 if t["title"] == "Made on the Mac build"), {})
    check("the app's sync ran with no screen: its item uploaded, the phone's items here", mac.get("href") and not mac.get("dirty")
          and any(t["title"] == "Phone !!!" for t in t2) and "SUMMARY:Made on the Mac build" in pget("MAC-1"), sl[-400:] + pl[-600:])
    check("the password is in no log, list or object", "testpw" not in sl + pl + open(f"{T2}/todo.jsonl").read() and
          not any("testpw" in open(os.path.join(dp, f), errors="replace").read() for dp, _, fs in os.walk(T2) for f in fs))
else: print("  (no Mac build: skipped)")

rad.terminate()
shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
