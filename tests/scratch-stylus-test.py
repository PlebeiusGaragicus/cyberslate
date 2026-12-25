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


# Stylus tap on tool rail ("Pen" at x=47, y=190) switches tool to "pen" inside Scratch without drawing a stroke
send_pen(s, "down", 47, 190, 2800, 0)
send_pen(s, "up", 47, 190, 0, 0)
time.sleep(0.35)
pg = load_current_page()
check("stylus tap on Scratch rail creates no stroke", pg is not None and len(pg["strokes"]) == 0, pg)

# Draw a long 140-point stroke (>300 JSON tokens, <4000 bytes) to verify pa_draw_op_d never drops it on redraw
send_pen(s, "down", 180, 220, 900, 0)
for step in range(1, 140):
    px_ = 180 + (step * 4.5)
    py_ = 220 + ((step % 16) - 8) * 6.0
    send_pen(s, "move", px_, py_, 900 + (step % 20) * 140, 0)
send_pen(s, "up", 805, 220, 0, 0)
time.sleep(0.8)  # allow 0.55s zero-redraw settle
pg = load_current_page()
check("stylus rail tap switched to pen & long 140-pt stroke persisted",
      pg is not None and len(pg["strokes"]) == 1 and pg["strokes"][0]["t"] == "pen"
      and len(pg["strokes"][0]["p"]) >= 360,
      f"n={len(pg['strokes']) if pg else None} t={pg['strokes'][0]['t'] if pg and pg['strokes'] else None} npts={len(pg['strokes'][0]['p'])//3 if pg and pg['strokes'] else 0}")

# Switch back to Nib (x=47, y=126) by stylus tap and draw a curved fountain stroke
send_pen(s, "down", 47, 126, 2800, 0)
send_pen(s, "up", 47, 126, 0, 0)
time.sleep(0.3)
send_pen(s, "down", 220, 340, 700, 0)
for step in range(1, 12):
    send_pen(s, "move", 220 + step * 35, 340 + (step - 6) ** 2 * 2.2, 700 + step * 300, 0)
send_pen(s, "up", 605, 419, 0, 0)
time.sleep(0.75)
pg = load_current_page()
check("fountain stroke persisted with pressure variation",
      pg is not None and len(pg["strokes"]) == 2 and pg["strokes"][1]["t"] == "fountain"
      and max(pg["strokes"][1]["p"][2::3]) > min(pg["strokes"][1]["p"][2::3]),
      pg["strokes"][-1] if pg and pg["strokes"] else pg)

# Barrel button 1 (BTN_STYLUS, btns=1) draws a translucent yellow highlighter stroke
send_pen(s, "down", 220, 500, 2200, 1)
for step in range(1, 6):
    send_pen(s, "move", 220 + step * 55, 500, 2200, 1)
send_pen(s, "up", 495, 500, 0, 1)
time.sleep(0.75)
pg = load_current_page()
check("BTN_STYLUS draws translucent highlighter (mode=1)",
      pg is not None and len(pg["strokes"]) == 3
      and pg["strokes"][2]["t"] == "highlighter" and pg["strokes"][2]["m"] == 1,
      pg["strokes"][-1] if pg and pg["strokes"] else pg)

# Save a visual shot after a full redraw (Undo + Redo) to prove the 140-pt stroke survives full frame redraw!
s.tap(47, 650, 0.4)  # Undo highlighter
s.tap(47, 710, 0.5)  # Redo highlighter (forces full redraw of all 3 strokes including the 140-pt one)
shot_path = os.path.join(root, "..", ".build", "shots-scratch", "scratch-drawn.png")
os.makedirs(os.path.dirname(shot_path), exist_ok=True)
s.shot(shot_path)

# Barrel button 2 (BTN_STYLUS2, btns=2) erases the curved fountain stroke by swiping across it
send_pen(s, "down", 380, 310, 2000, 2)
send_pen(s, "move", 400, 370, 2000, 2)
send_pen(s, "move", 420, 420, 2000, 2)
send_pen(s, "up", 420, 420, 0, 2)
time.sleep(0.4)
pg = load_current_page()
check("BTN_STYLUS2 erases intersected stroke leaving pen & highlighter intact",
      pg is not None and len(pg["strokes"]) == 2 and pg["strokes"][0]["t"] == "pen" and pg["strokes"][1]["t"] == "highlighter",
      [x["t"] for x in pg["strokes"]] if pg else None)

# Stylus tap Undo restores the erased fountain stroke
send_pen(s, "down", 47, 650, 2600, 0)
send_pen(s, "up", 47, 650, 0, 0)
time.sleep(0.45)
pg = load_current_page()
check("stylus tap Undo restores erased stroke",
      pg is not None and len(pg["strokes"]) == 3,
      len(pg["strokes"]) if pg else None)

# Finger tap Redo reapplies erase
s.tap(47, 710, 0.5)
pg = load_current_page()
check("finger tap Redo reapplies erase",
      pg is not None and len(pg["strokes"]) == 2,
      len(pg["strokes"]) if pg else None)

# 7. Select iPad textured Pencil (HOT_TOOL_BASE+2 = 22) via finger tap and draw graphite + red colored pencil strokes
s.press_id(22, wait=0.3)
send_pen(s, "down", 180, 260, 1800, 0)
for step in range(1, 10):
    send_pen(s, "move", 180 + step * 30, 260, 1800, 0)
send_pen(s, "up", 450, 260, 0, 0)
time.sleep(0.7)
s.press_id(30, wait=0.35)   # Style swatch dot -> BrushSheet
s.press("Red", wait=0.25)
s.press("Done", wait=0.3)
send_pen(s, "down", 180, 310, 2200, 0)
for step in range(1, 10):
    send_pen(s, "move", 180 + step * 30, 310, 2200, 0)
send_pen(s, "up", 450, 310, 0, 0)
time.sleep(0.7)
pg = load_current_page()
check("textured graphite & colored pencil strokes persist with mode=2",
      pg is not None and any(x["t"] == "pencil" and x["m"] == 2 and x["c"] == [0, 0, 0] for x in pg["strokes"])
      and any(x["t"] == "pencil" and x["m"] == 2 and x["c"] == [198, 12, 48] for x in pg["strokes"]),
      [(x["t"], x["m"], x["c"]) for x in pg["strokes"]] if pg else None)

# 8. Duck UI into ultra-minimal icon-only corner pill (no word "Tools") and draw where the left rail used to be
s.press_id(15, wait=0.35)   # HOT_DUCK
check("UI ducks to icon-only corner pill without text",
      s.seen().hot(15) is not None and not s.sees("Tools") and not s.sees("Scratchpad"), s.seen().words()[:20])
n_before = len(load_current_page()["strokes"])
send_pen(s, "down", 40, 360, 2400, 0)
send_pen(s, "move", 40, 480, 2400, 0)
send_pen(s, "up", 40, 480, 0, 0)
time.sleep(0.7)
check("ducked full-bleed canvas accepts pen strokes over former tool rail area",
      len(load_current_page()["strokes"]) == n_before + 1,
      len(load_current_page()["strokes"]))

# 9. Expand UI via icon-only corner pill and verify Lasso selection + Copy
s.press_id(15, wait=0.35)
s.press_id(26, wait=0.3)    # HOT_TOOL_BASE+6 = Lasso
send_pen(s, "down", 150, 230, 2000, 0)
for px_, py_ in ((500, 230), (500, 340), (150, 340), (150, 230)):
    send_pen(s, "move", px_, py_, 2000, 0)
send_pen(s, "up", 150, 230, 0, 0)
time.sleep(0.45)
n_pre_copy = len(load_current_page()["strokes"])
lasso_ok = s.sees("Color") and s.sees("Copy") and s.sees("Del")
if lasso_ok:
    s.press("Copy", wait=0.4)
check("Lasso selects strokes and Copy duplicates them",
      lasso_ok and len(load_current_page()["strokes"]) > n_pre_copy,
      f"bar={lasso_ok} before={n_pre_copy} after={len(load_current_page()['strokes'])}")

if not all(ok):
    print(s.logtext()[-1500:])
s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
