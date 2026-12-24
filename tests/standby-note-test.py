#!/usr/bin/env python3
"""
tests/standby-note-test.py — standby's quick note, and a player's face after a recording (docs/device-contract.md,
"Quick entry", "The front buttons"): cyberslate-host against the real cyberslate-powerd-host, the front buttons and
the pen as input lines.
  On a face the right button held opens a quick note: a fresh page of Scratch's notebook for them, shown in standby
  with no face over it. The pen draws on it and picks its tools; a finger does nothing. A press turns its pages; the
  right button held again saves it and the face is back, the app under it where it was. The next one is a fresh
  page. A note left alone is put away, and a sleep closes it. The power button on a note: awake, on that page, a
  finger answered again. Over a Scratch that was open the note leaves it on its own page. The left button held over
  a note records, and the note is back after.
  Awake the right button held opens the same note over any app, a memo that records included, and held again puts it
  away; ✕ closes it too.
  A player's face keeps Pause and Play after a recording was made over what it played or had paused.
Usage: python3 -I tests/standby-note-test.py [BUILD_DIR/cyberslate-host]
"""
import json, os, shutil, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
sys.argv = [sys.argv[0], HOST]
sys.path.insert(0, os.path.join(ROOT, "tests"))
import drive
from mock_daemons import MockDaemons

from powerd_fixture import Powerd as MockPowerd, check, ok   # (the real power daemon over stand-in devices)
if not os.path.exists(HOST):
    print("no cyberslate-host: not run")
    sys.exit(0)


def button(which, secs=0.05, wait=1.0):
    s._line(f"pagebtn {which} 1 0 0"); time.sleep(secs); s._line(f"pagebtn {which} 0 0 0"); time.sleep(wait)


def pen(what, x, y, p=2400): s._line(f"pen {what} {round(x * drive.SCALE)} {round(y * drive.SCALE)} {p} 0")


def pen_tap(x, y): pen("down", x, y); pen("up", x, y, 0); time.sleep(0.5)


def stroke(y):   # a line across the page
    pen("down", 200, y)
    for i in range(1, 12): pen("move", 200 + i * 40, y + (i % 3) * 4)
    pen("up", 640, y, 0); time.sleep(0.9)


def books():   # Scratch's notebooks as they are kept: (the quick one, its pages as their strokes)
    root = os.path.join(s.home, "scratch", "notebooks")
    try: idx = json.load(open(f"{root}/index.json"))
    except (OSError, ValueError): return None, []
    q = [nb for nb in idx["notebooks"] if nb.get("quick")]
    if not q: return None, []
    pages = []
    for p in q[0]["pages"]:
        try: pages.append(json.load(open(f"{root}/{q[0]['id']}/{p}.json"))["strokes"])
        except (OSError, ValueError): pages.append(None)
    return q[0], pages


def slate(app="apps", **env):
    d = MockPowerd(extra_env={"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "600000"})
    return d, drive.Slate(app, host=HOST, wait=3.0, env=dict(env, CYBERSLATE_POWERD_SOCK=d.sock_path, CYBERSLATE_PAGEKEYS="1"))


# ---- 1. the quick note, from the face and back ----
d, s = slate()
try:
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    n = len(s.logtext())
    since = lambda: s.logtext()[n:]
    check("1. the face's dock has the hold at the right: Note", "Note" in " ".join(s.seen().words()), s.seen().words()[-12:])
    stroke(300)
    check("1b. the pen on the face does nothing", "open" not in since() and books() == (None, []), since()[-300:])
    button("right", secs=1.4, wait=3.0)
    nb, pages = books()
    check("2. the right button held on the face: a fresh page of Scratch, shown in standby with no face over it",
          "standby: the right button held: Note" in since() and "open scratch" in since() and "a quick note: page 1 of 1" in since()
          and "open standby" not in since() and "state=standby " in d.cmd("status") and nb and pages == [[]],
          since()[-400:] + d.cmd("status"))
    words = " ".join(s.seen().words())
    check("3. its dock: the presses turn its pages, the right one held saves it; nothing of it is a finger's",
          "Save" in words and "Page" in words and "Record" in words and "page 1 of 1" in words, words[-300:])
    n = len(s.logtext())
    button("right", wait=1.0); button("left", secs=1.4, wait=1.5)
    nb, pages = books()
    said = "No microphone connected" in " ".join(s.seen().words())
    time.sleep(4.5)
    check("3b. a press with no page to turn to turns none, and the left one held with no headset says so on the note",
          pages == [[]] and nb["page_idx"] == 0 and said and "No microphone connected" not in " ".join(s.seen().words())
          and "Save" in s.seen().words(), (pages, said, s.seen().words()[-8:]))
    s.tap(47, 190, wait=0.5)   # (a finger on the rail's Pen: nothing)
    stroke(300)
    nb, pages = books()
    check("4. in standby a finger does nothing on it, and the pen draws", len(pages) == 1 and pages[0] and len(pages[0]) == 1 and pages[0][0]["t"] == "fountain",
          pages)
    check("4b. … and a note being drawn is told as work, which keeps the standby from a sleep",
          "standby: stayed by job" in s.logtext().split("standby: a quick note")[-1] and "stayed by job" not in s.logtext().split("standby: a quick note")[0],
          s.logtext()[-300:])
    pen_tap(47, 190)   # (the pen on the rail's Pen: that tool)
    stroke(400)
    nb, pages = books()
    check("5. the pen picks a tool of the page", len(pages) == 1 and pages[0] and len(pages[0]) == 2 and pages[0][1]["t"] == "pen", pages)
    pen("down", 500, 20); pen("move", 500, 200); pen("move", 500, 420); pen("up", 500, 420, 0); time.sleep(0.8)   # (the header, pulled down)
    check("5b. a swipe of the pen from the top edge opens nothing", "home:" not in since() and "state=standby " in d.cmd("status"), since()[-300:])
    n = len(s.logtext())
    button("right", wait=1.2)
    nb, pages = books()
    check("6. a press of the right button: the next page, a new one after a page drawn on",
          "standby: the right button: Page" in since() and nb and len(pages) == 2 and nb["page_idx"] == 1 and pages[1] == [], (since()[-300:], nb))
    button("left", wait=1.2)
    nb, pages = books()
    check("7. … and of the left one: the page before", "standby: the left button: Page" in since() and nb and nb["page_idx"] == 0, (since()[-300:], nb))
    n = len(s.logtext())
    button("right", secs=1.4, wait=2.5)
    nb, pages = books()
    check("8. the right button held again: saved, the face back and Scratch closed under it",
          "standby: the right button held: Save" in since() and "open standby\n" in since() and "pyapp scratch: ended" in since()
          and "state=standby " in d.cmd("status") and len(pages) == 2 and pages[0] and len(pages[0]) == 2, since()[-400:])
    stroke(500)
    nb, pages = books()
    check("8b. … and the pen is no longer answered", len(pages) == 2 and len(pages[0]) == 2 and pages[1] == [], pages)
    n = len(s.logtext())
    button("right", secs=1.4, wait=3.0)
    nb, pages = books()
    check("9. the next quick note is the page nothing was drawn on, not one more", "a quick note: page 2 of 2" in since() and len(pages) == 2, since()[-300:])
    stroke(300)
    n = len(s.logtext())
    s._line("powerkey 1 0 0"); time.sleep(2.0)
    s.tap(47, 190, wait=0.5)   # (awake: a finger on the rail's Pen)
    stroke(400)
    nb, pages = books()
    check("10. the power button on a note: awake on that page, its tools a finger's again",
          "standby: awake again" in since() and "state=active " in d.cmd("status") and "open standby" not in since()
          and len(pages) == 2 and pages[1] and [x["t"] for x in pages[1]] == ["fountain", "pen"], (since()[-300:], pages[1:]))
finally:
    s.close(); d.close()

# ---- 2. a note left alone is put away; one taken over an app leaves the app where it was ----
d, s = slate(app="demo", CYBERSLATE_NOTE_IDLE_MS="5000")
try:
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    n = len(s.logtext())
    button("right", secs=1.4, wait=3.0)
    up = "open scratch" in since() and "open standby" not in since()
    stroke(300)
    time.sleep(8.0)
    nb, pages = books()
    check("11. a note not touched is put away, saved: the face again, over the app it was taken over",
          up and "the quick note untouched for 5 s: put away" in since() and "open standby\n" in since()
          and "pyapp demo: ended" not in since() and pages and pages[-1] and len(pages[-1]) == 1, since()[-400:])
    n = len(s.logtext())
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    check("12. … and the wake finds that app", "standby: awake again" in since() and s.seen().screen == "demo", since()[-300:] + " | " + str(s.seen().screen))
finally:
    s.close(); d.close()

# ---- 2b. a sleep closes the note ----
d, s = slate()
try:
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    n = len(s.logtext())
    button("right", secs=1.4, wait=3.0)
    stroke(300)
    s._line("power 1 0 0"); time.sleep(2.0)   # (the daemon's line, as the slate sleeps)
    nb, pages = books()
    check("12b. the slate's sleep closes the note, what was drawn kept",
          "open scratch" in since() and "standby: the slate sleeps" in since() and "pyapp scratch: ended" in since()
          and pages and pages[-1] and len(pages[-1]) == 1, since()[-400:])
finally:
    s.close(); d.close()

# ---- 3. a player's face keeps its buttons after a recording over what it had paused ----
tmp = tempfile.mkdtemp(prefix="standby-note-")
try:
    kd = f"{tmp}/kd"
    os.makedirs(f"{kd}/bin")
    drive.make_cs_dir(kd, ROOT, skip=("bin",))
    open(f"{kd}/bin/cyberslate-play", "w").write(f"""#!/bin/sh
echo "ready"
echo "out 1 FakeBuds"
while IFS= read -r line; do
  echo "$line" >> "{tmp}/play.log"
  set -- $line
  case "$1" in
    go) echo "file $2 600000"; echo "pos $2 $3" ;;
    quit) exit 0 ;;
  esac
done
""")
    open(f"{tmp}/mic", "w").write('''#!/bin/sh
[ "$1" = record ] || exit 2
sleep 0.3; echo rec
while read l; do case "$l" in pause) echo paused ;; resume) echo resumed ;; stop|sent) break ;; esac; done
python3 -I -c "
import os, struct, sys
n = 32000
for o in sys.argv[1:3]:
    f = os.fdopen(int(o[1:]), 'wb') if o[:1] == '@' else open(o, 'wb')
    f.write(b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))" "$2" $4
echo "done 2.0"
''')
    for f in (f"{kd}/bin/cyberslate-play", f"{tmp}/mic"): os.chmod(f, 0o755)
    md = MockDaemons(f"{tmp}/socks", bt_state=2,
                     bt_slots=[{"addr": "AA:BB:CC:DD:EE:FF", "conn": 1, "a2dp": 1, "hfp": 1, "vol": 60, "batt": 80, "name": "Test Buds"}])
    d, s = slate(app="audiobooks", **dict(md.env(), CYBERSLATE_DIR=kd, CYBERSLATE_PLAY_CMD=f"{kd}/bin/cyberslate-play",
                                         CYBERSLATE_HEADSET="60 100 1 6", CYBERSLATE_MIC_CMD=f"{tmp}/mic"))
    try:
        s.tap(200, 220, wait=1.5)   # (the first book: it plays, in its player)
        up = s.logged("audiobooks: playing")
        s._line("powerkey 1 0 0"); time.sleep(1.5)
        button("left")   # (Pause)
        n = len(s.logtext())
        button("left", secs=1.4, wait=3.0)   # (a recording, over what is paused …)
        button("right", secs=1.4, wait=3.0)   # (… put away)
        words = s.seen().words()
        back = "standby: the left button held: Record" in since() and "standby: the right button held: Close" in since() and "open standby\n" in since()
        check("13. after a recording over a paused player its face has Pause and Play still", up and back and "Play" in words and "Pause" in words,
              since()[-400:] + " ".join(words)[-200:])
        n = len(s.logtext())
        button("right", wait=1.5)
        check("14. … and Play plays what was in it", "standby: the right button: Play" in since() and "audiobooks: playing" in since(), since()[-300:])
        n = len(s.logtext())
        button("left", secs=1.4, wait=3.0); button("right", secs=1.4, wait=3.0)   # (a recording over what plays, put away)
        words = s.seen().words()
        check("15. a recording over a player that plays: it plays on after, its face and buttons back",
              "standby: the right button held: Close" in since() and "what was playing plays on" in since() and "open standby\n" in since()
              and "Play" in words and "Pause" in words, since()[-400:] + " ".join(words)[-200:])
    finally:
        s.close(); d.close()

    # ---- 4. a note over a Scratch that was open: a recording over the note; put away, Scratch is on its own page ----
    d, s = slate(app="scratch", **dict(md.env(), CYBERSLATE_HEADSET="60 100 1 6", CYBERSLATE_MIC_CMD=f"{tmp}/mic"))
    try:
        def index(): return json.load(open(os.path.join(s.home, "scratch", "notebooks", "index.json")))
        stroke(300)   # (awake, on the notebook Scratch opens with)
        own = index()["current_nb"]
        s._line("powerkey 1 0 0"); time.sleep(1.5)
        n = len(s.logtext())
        button("right", secs=1.4, wait=3.0)
        stroke(400)
        nb, pages = books()
        check("16. a note over a Scratch that was open: a fresh page of the quick notebook, the one it had open still its current one",
              "its app is open already" in since() and "a quick note: page 1 of 1" in since() and pages == [pages[0]] and len(pages[0]) == 1
              and index()["current_nb"] == own and nb["id"] != own and index()["notebooks"][-1]["id"] == nb["id"], (since()[-300:], pages))
        n = len(s.logtext())
        button("left", secs=1.4, wait=3.0)
        rec = "standby: the left button held: Record" in since() and "open journal" in since()
        stroke(500)   # (over the recording the pen is nobody's)
        button("right", secs=1.4, wait=3.0)
        words = s.seen().words()
        nb, pages = books()
        check("17. the left one held over a note records; put away, the note is in front again, and the pen drew nothing meanwhile",
              rec and "standby: the right button held: Close" in since() and "open standby" not in since() and "Save" in words and "Page" in words
              and len(pages[0]) == 1, (since()[-400:], words[-8:], pages))
        n = len(s.logtext())
        button("right", secs=1.4, wait=2.5)
        s._line("powerkey 1 0 0"); time.sleep(2.0)
        check("18. the note put away: Scratch is left open, on the page it was on, and the wake finds it there",
              "standby: the right button held: Save" in since() and "the quick note put away: back on page 1 of" in since()
              and "pyapp scratch: ended" not in since() and index()["current_nb"] == own and s.seen().screen == "scratch"
              and "page 1 of" not in " ".join(s.seen().words()), since()[-400:] + " | " + str(s.seen().screen))
    finally:
        s.close(); d.close(); md.close()
finally:
    shutil.rmtree(tmp, ignore_errors=True)

# ---- the same note awake: the right button held, over any app ----
d, s = slate("demo", CYBERSLATE_HEADSET="60 100 1 6", CYBERSLATE_MIC_CMD=f"{ROOT}/tests/fake-mic.sh")
try:
    n = len(s.logtext())
    s.press_id(9003, wait=1.0)               # (the control center is up)
    menu = s.seen().screen == "status"
    button("right", secs=1.4, wait=3.0)
    check("19. awake, the right button held: a quick note over the app, a control center that was up closed first",
          menu and "status closed" in since() and s.seen().screen == "scratch" and "state=active " in d.cmd("status"), since()[-300:])
    stroke(300)
    nb, pages = books()
    check("20. … the pen draws on it", len(pages) == 1 and len(pages[0] or []) == 1, pages)
    button("right", secs=1.4)
    check("21. held again: put away, the app in front again", "a quick note: put away" in since() and s.seen().screen == "demo", since()[-300:])
    button("right", secs=1.4, wait=3.0)
    nb, pages = books()
    fresh = len(pages) == 2 and s.seen().screen == "scratch"
    s.back(); time.sleep(1.2)
    closed = s.seen().screen == "demo"
    button("right", secs=1.4, wait=3.0)
    again = s.seen().screen == "scratch"
    button("right", secs=1.4)
    check("22. the next is a fresh page; closed by its ✕ the hold opens one again, and does not close what is not there",
          fresh and closed and again and s.seen().screen == "demo", (fresh, closed, again, s.seen().screen))
    n = len(s.logtext())
    button("left", secs=1.4, wait=3.5)
    rec = "the microphone is hot" in since() or "journal" == s.seen().screen
    m = len(s.logtext())
    button("right", secs=1.4, wait=3.0)
    over = s.seen().screen == "scratch"
    time.sleep(1.5)
    quiet = "led: off" not in s.logtext()[m:] and "ended" not in s.logtext()[m:]
    button("right", secs=1.4, wait=1.5)
    check("23. a note taken while a memo records: the memo goes on under it and is there again after",
          rec and over and quiet and s.seen().screen == "journal", (rec, over, quiet, s.seen().screen, s.logtext()[m:][-500:]))
finally:
    s.close(); d.close()

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
