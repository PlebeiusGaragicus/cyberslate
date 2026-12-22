#!/usr/bin/env python3
"""
tests/todo-test.py — the To-do (cyberslate/pyapps/calendar/todo.py, Calendar's first tab) by real
touches on the Mac, on a small list of its own: the circle ticks an item (done today, to the end of the file, to be
synced) and a second tap undoes it; the star is today's and not synced; + then a title, Enter (on to the notes), notes,
Done: a new item, said; opened by its deep link it changes priority; Delete asks twice; Clear asks twice and keeps the
done ones in done.jsonl; a file changed by another process (a sync) shows by itself; Calendar's Day tab leaves for
Calendar; ✕ closes the app; its Settings (the server, the login kept by cyberslate).
Usage: python3 -I tests/todo-test.py [BUILD_DIR/cyberslate-host]
"""
import json, os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-500:]))

TODAY = time.strftime("%Y-%m-%d")
TMP = tempfile.mkdtemp(prefix="todo-test-")
SEED = f"{TMP}/seed"
shutil.copytree(f"{ROOT}/tools/shots-seed", SEED)
ITEMS = [{"title": "Alpha", "priority": "asap", "due": "2026-01-01", "created": "2026-01-01", "uid": "U1", "href": "/c/U1.ics", "etag": "e1"},
         {"title": "Beta", "priority": "asap", "created": "2026-01-02", "uid": "U2", "href": "/c/U2.ics", "etag": "e2"},
         {"title": "Gamma", "priority": "soon", "done": "2026-01-05", "created": "2026-01-03", "uid": "U3", "href": "/c/U3.ics", "etag": "e3"}]
with open(f"{SEED}/calendar/todo.jsonl", "w") as f:
    for t in ITEMS: f.write(json.dumps(t) + "\n")
for p in ("done.jsonl",):
    try: os.unlink(f"{SEED}/calendar/{p}")
    except OSError: pass

NEW, CHECK0, STAR0, BIN = 1, 100, 2000, 4     # todo.py's ids: the list's +, a row's circle and star (from these up), an item's bin


def on_row(s, title, base):
    """The middle of the control (ids from BASE up) on the row that has TITLE: a circle and a star have no words"""
    v = s.seen()
    y = v.where(title)[1]
    return next((x + w / 2, top + h / 2) for i, x, top, w, h, _ in v.hots if base <= i < base + 500 and top <= y < top + h)
def items(s):
    try: return [json.loads(l) for l in open(f"{s.home}/calendar/todo.jsonl") if l.strip()]
    except (OSError, ValueError): return []
def item(s, title): return next((t for t in items(s) if t.get("title") == title), None)
def pylog(s):
    try: return open(f"{s.home}/logs/pyapp-calendar.txt", errors="replace").read()
    except OSError: return ""


opened = []
def start(app, seed):
    opened.append(Slate(app, host=host, seed=seed, wait=2.5))
    return opened[-1]


try:
    s = start("todo", SEED)
    check("opens (its first frame)", s.logged("pyapp calendar: first frame"), s.logtext()[-300:])
    circle = on_row(s, "Beta", CHECK0)
    s.tap(*circle, wait=0.8)
    b = item(s, "Beta")
    check("the circle: done today, to the end of the file, to be synced", b and b.get("done") == TODAY and items(s)[-1].get("title") == "Beta"
          and b.get("dirty", 0) > 0, items(s))
    s.tap(*circle, wait=0.8)            # (in place until a pause: the same row)
    b = item(s, "Beta")
    check("… tapped again (before the list sorts itself): open again", b and not b.get("done"), b)
    s.tap(*on_row(s, "Alpha", STAR0), wait=0.8)
    a = item(s, "Alpha")
    check("the star: today's, not to be synced", a and a.get("star") == TODAY and not a.get("dirty"), a)
    s.tap(*on_row(s, "Alpha", STAR0), wait=0.8)
    check("… again: gone", not item(s, "Alpha").get("star"), item(s, "Alpha"))

    s.press_id(NEW, wait=1.0)
    s.type("Buy milk")
    s.key("enter", wait=0.6)
    s.type("two litres")
    s.press("Done", wait=1.0)
    m = item(s, "Buy milk")
    check("+, a title, Enter, notes, Done: a new item", m and m.get("notes") == "two litres" and m.get("priority") == "soon"
          and m.get("created") == TODAY and m.get("dirty", 0) > 0 and m.get("uid"), items(s))
    check("… said (Saved in To-do)", s.logged("open toast"), s.logtext()[-300:])

    # a sync's change (another process writes the file): the list shows it by itself
    L = items(s)
    L.insert(0, {"title": "From the phone", "priority": "asap", "created": "2026-01-04", "uid": "U9", "href": "/c/U9.ics", "etag": "e9"})
    with open(f"{s.home}/calendar/todo.jsonl.tmp", "w") as f:
        for t in L: f.write(json.dumps(t) + "\n")
    os.rename(f"{s.home}/calendar/todo.jsonl.tmp", f"{s.home}/calendar/todo.jsonl")
    check("a file changed by a sync: read again by itself", s.wait_for(lambda: "the file changed under us" in pylog(s), 6), pylog(s)[-300:])
    n = next((i for i, t in enumerate(items(s)) if t.get("title") == "Buy milk"), 0)
    shutil.copytree(s.home, f"{TMP}/h1", symlinks=True)   # (a session's home goes with it)
    s.close()

    s2 = start(f"todo:item:{n}", f"{TMP}/h1")
    s2.press("ASAP", wait=0.6)
    s2.press("Done", wait=1.0)
    check("todo:N opens item N; its priority changed", (item(s2, "Buy milk") or {}).get("priority") == "asap", item(s2, "Buy milk"))
    n = next((i for i, t in enumerate(items(s2)) if t.get("title") == "Buy milk"), 0)
    shutil.copytree(s2.home, f"{TMP}/h2", symlinks=True)
    s2.close()
    s3 = start(f"todo:item:{n}", f"{TMP}/h2")
    s3.press_id(BIN, wait=0.6)
    check("Delete once: kept", item(s3, "Buy milk"))
    s3.press("Delete", wait=1.0)             # the card's own
    check("Delete confirm: gone", not item(s3, "Buy milk"), items(s3))
    s3.close()

    s4 = start("todo", SEED)                 # (the small list again)
    s4.press("Clear 1 done", wait=0.6)
    check("Clear once: kept", item(s4, "Gamma"))
    s4.press("Clear", wait=1.0)              # the card's own
    done = open(f"{s4.home}/calendar/done.jsonl").read() if os.path.exists(f"{s4.home}/calendar/done.jsonl") else ""
    check("Clear confirm: the done ones gone, kept in done.jsonl", not item(s4, "Gamma") and "Gamma" in done, (items(s4), done))
    s4.press("Day", wait=1.5)                # Calendar's Day tab
    check("Calendar's Day tab: the calendar there, the same app", "events in" in pylog(s4) and pylog(s4).count("started ") == 1 and "CRASH" not in pylog(s4),
          pylog(s4)[-300:] + s4.logtext()[-300:])
    s4.close()

    s5 = start("todo", SEED)
    s5.back(wait=1.5)                         # ✕
    check("✕ closes the app", s5.logged("apps: close") or s5.logged("pyapp calendar: ended") or "closed" in pylog(s5), s5.logtext()[-400:])
    check("no crash", "CRASH" not in pylog(s5), pylog(s5)[-500:])
    s5.close()

    # its settings (rows on Calendar's page: Server, Username, Password):
    # the server (caldav.conf in its data folder), the login (the app's secret, kept by cyberslate: root's, never read back)
    s6 = start("todo:settings", SEED)
    s6.press("Server", wait=1.0); [s6.key(c, wait=0.2) for c in ("https://dav.", "example.org/me", "/todo/")]   # (a typed word: 15 characters at most)
    s6.wait(1.0); s6.press("Done", wait=1.0)
    s6.press("Username", wait=1.0); s6.type("kindle", wait=1.5); s6.press("Done", wait=1.0)
    s6.press("Password", wait=1.0); s6.type("s3cret-pw", wait=1.5); s6.press("Done", wait=1.0)
    conf = open(f"{s6.home}/calendar/caldav.conf").read() if os.path.exists(f"{s6.home}/calendar/caldav.conf") else ""
    nf = f"{s6.env['CYBERSLATE_SECRETS']}/pyapps/calendar/caldav.netrc"
    net = open(nf).read() if os.path.exists(nf) else ""
    check("Settings: the server kept", "https://dav.example.org/me/todo/" in conf, conf)
    check("… the login kept by cyberslate for that host (0600)", net == 'machine "dav.example.org" login "kindle" password "s3cret-pw"\n'
          and oct(os.stat(nf).st_mode & 0o777) == "0o600", net)
    s6.shot(f"{TMP}/settings.png")
    check("… the password in no log", "s3cret-pw" not in pylog(s6) + s6.logtext())
    s6.close()
finally:
    for x in opened: x.close()
    shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
