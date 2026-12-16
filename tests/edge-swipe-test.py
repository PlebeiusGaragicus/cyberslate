#!/usr/bin/env python3
"""
tests/edge-swipe-test.py — the screen's edge gestures (ui.c), by real touches on the Mac. A swipe down starting on the
control center's header button opens the control center; a swipe down from the top edge outside it (at least
HOME_SWIPE_H down) goes Home (Apps) from any app (ui.c's ui_home, cyberslate.c's home_swipe), whether opened from Apps
or on its own (Journal, which Apps then replaces). A swipe down starting below the top edge, a short top-edge swipe,
or a swipe up from the bottom edge stays the screen's own (scrolling lists never trigger Home). With the keyboard up
Home is disabled, and player pseudo-sleep screens (.no_home) ignore both top-down and bottom-up swipes. The lock's side
is in tests/lock-test.py.
Usage: python3 -I tests/edge-swipe-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + why))
def homes(s): return s.logtext().count("home: a swipe down")
def edge_down(s, x=379, wait=1.2): s.swipe(x, 30, x, 400, wait=wait, steps=10)   # top edge down (outside control center)
def edge_up(s, wait=1.0): s.swipe(379, 1016, 379, 120, wait=wait, steps=12)      # bottom edge up (must not go Home)

s = Slate("apps", host=host)
edge_down(s)
check("over Apps itself: nothing", homes(s) == 0, s.logtext()[-300:])
s.tap(292, 148, wait=1.5)                       # the first page's second tile
opened = [l.split("apps: open ")[1] for l in s.logtext().splitlines() if "apps: open " in l]
check("a tile opens an app", len(opened) == 1, s.logtext()[-300:])
def panels(s_): return s_.logtext().count("status: the panel opened")
s.swipe(735, 30, 735, 400, wait=1.2)
check("a swipe down from the control center button: the panel, not Home", panels(s) == 1 and homes(s) == 0, s.logtext()[-300:])
s.tap(379, 900, wait=1.0)                       # (below the panel: closes it)
s.swipe(379, 150, 379, 600)
check("a swipe down from below the top edge: the app's, not Home", homes(s) == 0)
s.swipe(379, 30, 379, 170)
check("a short swipe down from the top edge: not Home", homes(s) == 0)
edge_up(s)
check("a swipe up from the bottom edge: the app's, not Home", homes(s) == 0)
edge_down(s, x=520)
check("a swipe down from the header left of the control center button: Home, not panel",
      homes(s) == 1 and panels(s) == 1, s.logtext()[-300:])
s.tap(292, 148, wait=1.5)
check("… and Apps is in front (the same tile opens it again)", s.logtext().count("apps: open ") == 2, s.logtext()[-300:])
s.close()

# blockclock uses d.status_slot() without header(): top-right swipe down still opens Control Center, left/middle goes Home
s = Slate("blockclock", host=host, wait=2.0)
s.swipe(700, 30, 700, 400, wait=1.2)
check("blockclock: swipe down on status slot opens Control Center, not Home",
      panels(s) == 1 and homes(s) == 0, s.logtext()[-300:])
s.tap(379, 900, wait=1.0)
edge_down(s, x=300, wait=1.5)
check("blockclock: swipe down left of status slot goes Home", homes(s) == 1, s.logtext()[-300:])
s.close()

# player pseudo-sleep screen (ab_doze_screen): neither swipe up nor swipe down leaves it
s = Slate("audiobooks", host=host, env={"CYBERSLATE_PREVIEW": "1", "CYBERSLATE_DOZE_OPEN": "1", "CYBERSLATE_DOZE_PLAYING": "1"}, wait=2.0)
s.tap(190, 260, wait=1.8)   # first audiobook opens player -> pushes podcast_sleep on tick
check("player pseudo-sleep screen opened", s.logged("open podcast_sleep"), s.logtext()[-300:])
edge_up(s)
edge_down(s)
check("player pseudo-sleep screen ignores swipe up and swipe down",
      homes(s) == 0 and panels(s) == 0 and not s.logged("the sleep screen: over"), s.logtext()[-300:])
s.close()

PLUS, DONE = (534, 44), (40, 44)   # (+; the note's ‹, which keeps it)
s = Slate("journal", host=host, wait=2.5)
s.tap(*PLUS, wait=1.0)
s.type("not yet")
edge_down(s)
check("with the keyboard up: not Home", homes(s) == 0, s.logtext()[-300:])
s.tap(*DONE, wait=2.2)
s.tap(379, 600, wait=0.6)                       # (the toast)
edge_down(s, wait=2.0)
check("Journal opened on its own: Home", homes(s) == 1, s.logtext()[-400:])
s.tap(292, 148, wait=1.5)
check("… Apps in its place (a tile opens)", s.logged("apps: open "), s.logtext()[-400:])
s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
