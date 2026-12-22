#!/usr/bin/env python3
"""
tests/blockclock-test.py — Bitcoin (vibe/blockclock) by real touches on the Mac, in
the shots' world (the seed's numbers and four years of closes): it opens with them; a hold on the mountain shows a day
(the layer: the numbers band and the marker redrawn as the finger slides, A2), lifting brings the price now back;
Refresh asks for a fetch; ✕ closes it.
Usage: python3 -I tests/blockclock-test.py [BUILD_DIR/cyberslate-host]
"""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, png_rows

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + why))
def pylog(s):
    try: return open(f"{s.home}/logs/pyapp-blockclock.txt", errors="replace").read()
    except OSError: return ""

CLOSE = 1                                  # main.py's id for ✕ (HOT_CLOSE), which has no words
MX, MX2, MY = 300, 160, 650                # a place on the mountain, and where the finger slides to: no words there
s = Slate("blockclock", host=host, world=True, wait=2.5)
check("opens (its first frame)", s.logged("pyapp blockclock: first frame"), s.logtext()[-300:])
s.shot(f"{s.tmp}/a.png")
s._touch("down", MX, MY); s.wait(1.2)      # a hold on the mountain
for x in range(MX, MX2, -20): s._touch("move", x, MY); s.wait(0.12)
s.shot(f"{s.tmp}/held.png")
s._touch("up", MX2, MY)
SCRUB = r"scrub: (\d+) frames, let go at (\d{4}-\d\d-\d\d)"
s.wait_for(lambda: re.search(SCRUB, pylog(s)), 4); s.wait(0.8)   # let go, and the price now drawn again
s.shot(f"{s.tmp}/b.png")
log = pylog(s)
m = re.search(SCRUB, log)
check("a hold and a slide: the held day drawn (layer frames)", m is not None and int(m.group(1)) >= 2, log[-400:])
held, a, b = (png_rows(f"{s.tmp}/{n}.png")[130:] for n in ("held", "a", "b"))   # (below the status slot: its edge
check("… shown while held", held != a)                                          # flickers between shots)
check("… and the price now back after", a == b)
s.press("Refresh")
check("Refresh: asked", s.wait_for(lambda: "blockclock: refresh" in s.logtext() + pylog(s), 3), s.logtext()[-300:])
s.press_id(CLOSE)
check("✕ closes it", s.wait_for(lambda: s.logged("open apps") or s.logged("pyapp blockclock: ended"), 3), s.logtext()[-300:])
check("no crash", "CRASH" not in pylog(s) and not s.logged("STOPPED"), pylog(s)[-500:])
s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
