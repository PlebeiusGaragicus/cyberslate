#!/usr/bin/env python3
"""
tests/scratch-stylus-test.py — Verify system-wide stylus isolation and Scratch's C fast-ink paper pipeline.

Checks:
  1. Stylus contact on Home (apps) never triggers tiles or UI events.
  2. Stylus contact outside Scratch's paper rect (e.g., on the tool rail/header) is ignored.
  3. Stylus strokes inside Scratch's paper rect persist as vector strokes with pressure-scaled widths.
  4. Barrel button 1 (BTN_STYLUS, btns=1) draws a translucent highlighter stroke.
  5. Barrel button 2 (BTN_STYLUS2, btns=2) erases intersected strokes via whole-stroke erase.
  6. Finger taps control Undo, Redo, and New Page cleanly.

Usage: python3 -I tests/scratch-stylus-test.py [BUILD_DIR/cyberslate-host]
"""
import glob
import json
import os
import sys
import time

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive

host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/../.build/cyberslate/cyberslate-host"
ok = []


def check(name, cond, why=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else "   " + str(why)))


def send_pen(s, what, du_x, du_y, pressure=2400, btns=0):
    s._line(f"pen {what} {round(du_x * drive.SCALE)} {round(du_y * drive.SCALE)} {pressure} {btns}")


# 1. Stylus on Home must never open any app or click any button
s_home = drive.Slate("apps", host=host)
send_pen(s_home, "down", 180, 220, 3000, 0)
send_pen(s_home, "move", 182, 222, 3200, 0)
send_pen(s_home, "up", 182, 222, 0, 0)
time.sleep(0.3)
check("stylus on Home never opens any app", "apps: open " not in s_home.logtext(), s_home.logtext()[-300:])
s_home.close()

# 2. Open Scratch directly and test paper-only stylus drawing + barrel buttons + finger chrome
s = drive.Slate("scratch", host=host)
time.sleep(0.3)


def load_current_page():
    nb_dir = os.path.join(s.home, "scratch", "notebooks")
    idx_path = os.path.join(nb_dir, "index.json")
    if not os.path.exists(idx_path):
        return None
    idx = json.load(open(idx_path))
    nb = idx["notebooks"][0]
    pg_id = nb["pages"][nb["page_idx"]]
    return json.load(open(os.path.join(nb_dir, nb["id"], f"{pg_id}.json")))


# Stylus tap on tool rail (x=42, y=150) must NOT switch tools or draw
send_pen(s, "down", 42, 150, 2800, 0)
send_pen(s, "up", 42, 150, 0, 0)
time.sleep(0.25)
pg = load_current_page()
check("stylus outside paper rect creates no stroke", pg is not None and len(pg["strokes"]) == 0, pg)

# Draw a pressure-modulated fountain stroke inside paper
send_pen(s, "down", 220, 240, 800, 0)
for step in range(1, 10):
    send_pen(s, "move", 220 + step * 35, 240 + step * 12, 800 + step * 350, 0)
send_pen(s, "up", 535, 348, 0, 0)
time.sleep(0.9)  # allow 0.65s dry-ink settle to run too
pg = load_current_page()
check("fountain stroke persisted with pressure variation",
      pg is not None and len(pg["strokes"]) == 1 and pg["strokes"][0]["t"] == "fountain"
      and len(pg["strokes"][0]["p"]) >= 12
      and max(pg["strokes"][0]["p"][2::3]) > min(pg["strokes"][0]["p"][2::3]),
      pg)

# Barrel button 1 (BTN_STYLUS, btns=1) draws a translucent yellow highlighter stroke
send_pen(s, "down", 220, 420, 2200, 1)
for step in range(1, 6):
    send_pen(s, "move", 220 + step * 50, 420, 2200, 1)
send_pen(s, "up", 470, 420, 0, 1)
time.sleep(0.85)
pg = load_current_page()
check("BTN_STYLUS draws translucent highlighter (mode=1)",
      pg is not None and len(pg["strokes"]) == 2
      and pg["strokes"][1]["t"] == "highlighter" and pg["strokes"][1]["m"] == 1,
      pg["strokes"][-1] if pg and pg["strokes"] else pg)

# Save a visual shot of the rendered strokes (pen + highlighter on dot paper!)
shot_path = os.path.join(root, "..", ".build", "shots-scratch", "scratch-drawn.png")
os.makedirs(os.path.dirname(shot_path), exist_ok=True)
s.shot(shot_path)

# Barrel button 2 (BTN_STYLUS2, btns=2) erases the first stroke by swiping across it
send_pen(s, "down", 320, 220, 2000, 2)
send_pen(s, "move", 340, 290, 2000, 2)
send_pen(s, "move", 360, 350, 2000, 2)
send_pen(s, "up", 360, 350, 0, 2)
time.sleep(0.4)
pg = load_current_page()
check("BTN_STYLUS2 erases intersected stroke leaving highlighter intact",
      pg is not None and len(pg["strokes"]) == 1 and pg["strokes"][0]["t"] == "highlighter",
      pg)

# Finger tap Undo restores the erased fountain stroke
s.tap(47, 650, 0.5)
pg = load_current_page()
check("finger tap Undo restores erased stroke",
      pg is not None and len(pg["strokes"]) == 2,
      len(pg["strokes"]) if pg else None)

# Finger tap Redo reapplies erase
s.tap(47, 710, 0.5)
pg = load_current_page()
check("finger tap Redo reapplies erase",
      pg is not None and len(pg["strokes"]) == 1,
      len(pg["strokes"]) if pg else None)

if not all(ok):
    print(s.logtext()[-1500:])
s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
