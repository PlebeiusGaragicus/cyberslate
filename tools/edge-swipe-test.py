#!/usr/bin/env python3
"""
tools/edge-swipe-test.py — the screen's edge gestures (ui.c), by real touches on the Mac. The swipe down that opens the
control center starts only on its header button (the user, 2026-12-04: "only when the swipe is initiated right over the
control center shortcut"; the header's right half before). A full swipe up, the bottom edge to the top, goes Home (Apps) from any app (ui.c's ui_home,
cyberslate.c's home_swipe; the user, 2026-12-04: "I'd like a 'swipe up to go home' gesture"), by real touches on the
Mac: from an app opened from Apps, and from one opened on its own (Journal, Apps then takes its place); a swipe up that
starts higher, or stops short of the top (2026-12-04: "smaller swipes up act like normal"), is the screen's own (Journal's list scrolls), and with the keyboard up the edge is the keyboard's
(Journal's new entry stays). The lock's side is in tools/lock-test.py.
Usage: python3 -I tools/edge-swipe-test.py [BUILD_DIR/rossini-host]
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + why))
def homes(s): return s.logtext().count("home: a swipe up")
def edge_up(s, wait=1.2): s.swipe(379, 1016, 379, 120, wait=wait, steps=12)   # the bottom edge to the top

s = Slate("apps", host=host)
edge_up(s)
check("over Apps itself: nothing", homes(s) == 0, s.logtext()[-300:])
s.tap(292, 148, wait=1.5)                       # the first page's second tile
opened = [l.split("apps: open ")[1] for l in s.logtext().splitlines() if "apps: open " in l]
check("a tile opens an app", len(opened) == 1, s.logtext()[-300:])
def panels(): return s.logtext().count("status: the panel opened")
s.swipe(520, 30, 520, 400)
check("a swipe down from the header's right half, left of the control center's button: no panel", panels() == 0)
s.swipe(735, 30, 735, 400, wait=1.2)
check("… from the button: the panel", panels() == 1, s.logtext()[-300:])
s.tap(379, 900, wait=1.0)                       # (below the panel: closes it)
s.swipe(379, 800, 379, 300)
check("a swipe up from mid-screen: the app's, not Home", homes(s) == 0)
s.swipe(379, 1016, 379, 450)
check("a swipe up from the bottom edge that stops short of the top: the app's, not Home", homes(s) == 0)
edge_up(s)
check("a full swipe up, the bottom edge to the top: Home", homes(s) == 1, s.logtext()[-300:])
s.tap(292, 148, wait=1.5)
check("… and Apps is in front (the same tile opens it again)", s.logtext().count("apps: open ") == 2, s.logtext()[-300:])
s.close()

PLUS, DONE = (534, 44), (40, 44)   # (+; the note's ‹, which keeps it)
s = Slate("journal", host=host, wait=2.5)
s.tap(*PLUS, wait=1.0)
s.type("not yet")
edge_up(s)
check("with the keyboard up: the keyboard's, not Home", homes(s) == 0, s.logtext()[-300:])
s.tap(*DONE, wait=2.2)
s.tap(379, 600, wait=0.6)                       # (the toast)
edge_up(s, wait=2.0)
check("Journal opened on its own: Home", homes(s) == 1, s.logtext()[-400:])
s.tap(292, 148, wait=1.5)
check("… Apps in its place (a tile opens)", s.logged("apps: open "), s.logtext()[-400:])
s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
