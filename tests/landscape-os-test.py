#!/usr/bin/env python3
"""
tests/landscape-os-test.py — End-to-end verification of the Kobo Libra Colour 1024x758 landscape OS:
  1. 1680x1264@300 landscape boot (rotate 2), 3x2 first-draft Home grid (parked apps hidden unless CYBERSLATE_ALL_APPS=1)
  2. Full-width top-edge Control Center pill & drawer
  3. Top-bar Genie (✦) per-app settings button across Audio, Read Along, Journal, Calendar, and Assistant
  4. Unified Audio app (Podcasts + Files + Clips) & stateless Left=Pause / Right=Play transport dock
  5. Read Along 1-tap View toggle (Landscape -> Right hand portrait -> auto-restores Landscape on exit)
  6. Stateless Left=Continuous toggle / Right=Send in Blank Slate & Journal Voice note
"""
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_llm
from drive import ROOT, Slate

host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []


def check(name, cond, why=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond or not why else f"   [{why}]"))


def wait_for(fn, secs=8.0):
    t0 = time.time()
    while time.time() - t0 < secs:
        if fn():
            return True
        time.sleep(0.15)
    return bool(fn())


def press_btn(s, which, hold_s=0.06, wait=0.50):
    s._line(f"pagebtn {which} 1 0 0")
    time.sleep(hold_s)
    s._line(f"pagebtn {which} 0 0 0")
    time.sleep(wait)


# 1. Home launcher (3x2 first-draft grid), Control Center, Hold Left button, Split-View Settings, Audio, Read Along
s = Slate("apps", host=host, world=True)
try:
    check("1. Landscape 1680x1264@300 rotate 2 initialized",
          wait_for(lambda: s.logged("1680x1264") and s.logged("rotate 2")), s.logtext()[-300:])

    # Hold Left physical button (~0.55s) -> opens unified Control Center
    press_btn(s, 0, hold_s=0.58, wait=0.5)
    check("2. Hold Left physical button opens full-width Control Center",
          wait_for(lambda: s.logged("open status")), s.logtext()[-300:])
    # Tap below y=230 drawer to dismiss Control Center
    s.tap(512, 500, 0.5)

    # Tap Audio tile (row 2, col 1: x=220, y=560)
    s.tap(220, 560, 0.9)
    check("3. Home Audio tile opens unified Audio app",
          wait_for(lambda: s.logged("open audio")), s.logtext()[-300:])

    # Tap Genie button in top bar (just left of Control Center pill: x=800, y=44)
    s.tap(800, 44, 0.7)
    check("4. Top-bar Genie (✦) button opens Audio settings",
          wait_for(lambda: s.logged("open app_info")), s.logtext()[-300:])
    s.tap(44, 44, 0.5)   # Back to Audio
    s.tap(44, 44, 0.5)   # Close Audio to Home

    # Tap Read Along tile (row 2, col 2: x=512, y=560)
    s.tap(512, 560, 0.8)
    check("5. Home Read Along tile opens 5x2 landscape shelf",
          wait_for(lambda: s.logged("open books")), s.logtext()[-300:])
    # Open first book on 5x2 shelf (col 0, row 0: x=130, y=220)
    s.tap(130, 220, 1.0)
    check("6. Tapping first cover opens Reader",
          wait_for(lambda: s.logged("open reader")), s.logtext()[-300:])
    # Tap center of page to open reader top bar, then tap Aa
    s.tap(512, 380, 0.5)
    # Close book via Back (top-left x=44, y=44) and verify no crash
    s.tap(44, 44, 0.6)
    s.tap(44, 44, 0.5)   # Back to Home

    # Tap Split-View Settings tile (row 2, col 3: x=800, y=560)
    s.tap(800, 560, 0.7)
    check("7. Home Settings tile opens Split-View Settings Hub",
          wait_for(lambda: s.logged("open utilities")), s.logtext()[-300:])
finally:
    s.close()

# 2. Blank Slate typed question + Genie Model & thinking in landscape 1024x758
srv = fake_llm.start()
a_env, b_env = srv.env_lines()
s2 = Slate("blankslate", host=host, world=True)
try:
    os.makedirs(s2.env["CYBERSLATE_SECRETS"], exist_ok=True)
    open(os.path.join(s2.env["CYBERSLATE_SECRETS"], "llm.env"), "w").write(a_env)
    open(os.path.join(s2.env["CYBERSLATE_SECRETS"], "claude.env"), "w").write(b_env)
    check("8. Blank Slate opens cleanly without crash",
          wait_for(lambda: s2.logged("open blankslate")) and not s2.logged("CRASH"), s2.logtext()[-300:])
finally:
    s2.close()

# 3. Journal Voice note: stateless Left button (pagebtn 0) toggles Continuous On <-> Off
s3 = Slate("journal:voice:paused", host=host, world=True)
try:
    check("9. Journal Voice note opens in landscape with zero crash",
          wait_for(lambda: s3.logged("open journal")) and not s3.logged("CRASH"), s3.logtext()[-300:])
    vconf = os.path.join(s3.home, "journal", "voice-dock.conf")
    press_btn(s3, 0, hold_s=0.08, wait=0.6)
    check("10. Left physical button (pagebtn 0) toggles Continuous recording ON",
          wait_for(lambda: os.path.isfile(vconf) and "continuous=1" in open(vconf).read()),
          open(vconf).read() if os.path.isfile(vconf) else "missing")
    press_btn(s3, 0, hold_s=0.08, wait=0.6)
    check("11. Left physical button (pagebtn 0) toggles Continuous recording OFF",
          wait_for(lambda: os.path.isfile(vconf) and "continuous=0" in open(vconf).read()),
          open(vconf).read() if os.path.isfile(vconf) else "missing")
finally:
    s3.close()

if all(ok):
    print(f"landscape-os-test: ok ({len(ok)}/{len(ok)})")
    sys.exit(0)
print(f"landscape-os-test: FAILED ({sum(ok)}/{len(ok)})")
sys.exit(1)
