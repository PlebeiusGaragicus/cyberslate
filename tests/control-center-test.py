#!/usr/bin/env python3
"""
tests/control-center-test.py — Control Center audio group layout & visibility (status.c, headset.c).

Verifies:
  1. Bluetooth off (with lastplay present): neither Now Playing nor Headphones row is shown (tapping below closes panel).
  2. Bluetooth on, no headphones connected (with lastplay present): neither row is shown.
  3. Bluetooth connected (with lastplay + ANC): Now Playing sits above the Headphones row, with ANC pills below it;
     volume + and ANC pills answer at their expected lower positions, and tapping Now Playing opens its app.
  4. Dynamic shrink while open: dropping Bluetooth shrinks the panel cleanly without leaving old row pixels behind.

Usage: python3 -I tests/control-center-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + why))

tmp = tempfile.mkdtemp()
def make_poll(state, name=""):
    p = os.path.join(tmp, f"poll-{state}-{len(ok)}.sh")
    with open(p, "w") as f:
        f.write(f"#!/bin/sh\necho {state}\n" + (f"echo '{name}'\n" if state == 2 else ""))
    os.chmod(p, 0o755)
    return p

# Layout constants matching status.c (design units, status_batt_first=1, no warmth):
# LIGHT_Y=16 + LIGHT_H=96 + 4 = TILE_Y=116; + TILE_H=176 = 292; batt = 300 (+96+4=400);
# row2 = 400 (+84+8=492); play = 496 (96 high -> 592); head = 596 (92 top + 56 ANC pills -> 762).
# Without audio group: panel ends around y=506 (PY=6 + h=500).
# With audio group + ANC: panel ends around y=774 (Now Playing y=496..592, Headphone y=596..688, ANC y=692..748).

LASTPLAY = "podcasts\ta077d29a85bb69e5\tThe North Wall\tMosses\t\n"

# 1. BT off with lastplay: neither row shown -> tapping y=550 is outside panel and closes it
s = Slate("apps", host=host, env={"BT_POLL": f"sh {make_poll(0)}", "SHOT_BT": "0"}, wait=2.0)
open(os.path.join(s.home, "config", "lastplay"), "w").write(LASTPLAY)
s.tap(700, 44, wait=1.0)
s.tap(379, 550, wait=0.8)   # would be inside Now Playing if it were shown; must close panel
s.tap(292, 148, wait=1.2)   # if panel closed, this tile opens an app
check("BT off: neither Now Playing nor Headphones shown (tap at y=550 closes panel)",
      s.logged("apps: open "), s.logtext()[-300:])
s.close()

# 2. BT on, not connected, with lastplay: neither row shown
s = Slate("apps", host=host, env={"BT_POLL": f"sh {make_poll(1)}", "SHOT_BT": "1"}, wait=2.0)
open(os.path.join(s.home, "config", "lastplay"), "w").write(LASTPLAY)
s.tap(700, 44, wait=1.0)
s.tap(379, 550, wait=0.8)
s.tap(292, 148, wait=1.2)
check("BT on (not connected): neither Now Playing nor Headphones shown",
      s.logged("apps: open "), s.logtext()[-300:])
s.close()

# 3. BT connected with lastplay + ANC: Now Playing above Headphones above ANC
hs_file = os.path.join(tmp, "hs.txt")
open(hs_file, "w").write("64 71 1 6 2 0\n")
poll2 = make_poll(2, "BLUEBABY")
s = Slate("apps", host=host, env={"BT_POLL": f"sh {poll2}", "SHOT_BT": "2", "CYBERSLATE_HEADSET": "@" + hs_file}, wait=2.0)
open(os.path.join(s.home, "config", "lastplay"), "w").write(LASTPLAY)
s.tap(700, 44, wait=1.0)
# Tap Transparency pill (middle pill in ANC row at bottom, around x=450, y=720)
s.tap(450, 720, wait=0.8)
check("ANC Transparency pill responds below Headphone row", s.logged("headset: anc 3"), s.logtext()[-300:])
# Tap middle of Volume bars (between - and +, around x=572, y=640): must NOT close Control Center
s.tap(572, 640, wait=0.8)
# Tap Volume + on Headphone row (right end of headset row, around x=695, y=640) -> proves panel stayed open
s.tap(695, 640, wait=0.8)
check("Tapping middle volume bars keeps Control Center open and volume + still responds",
      s.logged("headset: slot 1 volume ") and not s.logged("apps: open "), s.logtext()[-300:])
# Tap Now Playing row (above Headphone row, around x=380, y=544) -> opens Podcasts
s.tap(380, 544, wait=1.5)
check("Now Playing row sits above Headphone row and opens Podcasts",
      s.logged("the last played (the control center): podcasts"), s.logtext()[-400:])
s.close()

# 4. Dynamic shrink while open: open with BT connected + ANC, then drop BT -> panel shrinks cleanly
open(hs_file, "w").write("64 71 1 6 2 0\n")
s = Slate("apps", host=host, env={"BT_POLL": f"sh {poll2}", "SHOT_BT": "2", "CYBERSLATE_HEADSET": "@" + hs_file}, wait=2.0)
open(os.path.join(s.home, "config", "lastplay"), "w").write(LASTPLAY)
s.tap(700, 44, wait=1.0)
open(hs_file, "w").write("-1 -1 0 0 -1 0\n")
s._line("radio 400")
s._line("headset 1")
time.sleep(0.8)
# Now panel should have shrunk; tapping y=560 should be outside and close panel (not hit anything in audio group)
s.tap(379, 560, wait=0.8)
s.tap(292, 148, wait=1.2)
check("Dynamic shrink: disconnecting BT hides both rows while panel is open",
      s.logged("apps: open ") and not s.logged("the last played"), s.logtext()[-400:])
s.close()

shutil.rmtree(tmp)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
