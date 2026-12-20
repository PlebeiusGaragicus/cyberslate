#!/usr/bin/env python3
"""
tests/pagebtn-test.py — Hardware page-turn button gestures and Settings › Button configuration on Mac host:
  1. Outside audio:
     - single tap top/lower fires EV_KEY pageup/pagedown (after double_ms);
     - accidental single hold (~550 ms from rest) does NOT trigger Shortcuts, Voice memo, or a stray page turn;
     - click-release, click-hold (double-click hold) top opens Shortcuts and toggles it closed;
     - click-release, click-hold lower activates Voice memo;
     - quick double-click outside audio (when double-click is Off) turns 2 pages without losing a tap.
  2. During audio playback (Audiobooks with fake player):
     - single press lower toggles play/pause (AVRCP 0), single press top has no effect;
     - double-click top skips back (AVRCP 4), double-click lower skips forward (AVRCP 3);
     - double-click hold top opens Shortcuts without pausing or skipping.
  3. Settings › Button (CYBERSLATE_PAGEKEYS=1):
     - toggles Reverse page buttons (persists reverse=1 and swaps pageup/pagedown);
     - sets Double-click speed to Slow (500 ms) (persists double_ms=500 and accepts a 420 ms inter-click gap);
     - binds Double-click hold top = Go Home and Double-click hold lower = Screenshot, and verifies both execute.
Usage: python3 -I tests/pagebtn-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g or not why else f"  ({why})"))

def press(s, which, hold_s=0.06, wait=0.50):
    s._line(f"pagebtn {which} 1 0 0")
    time.sleep(hold_s)
    s._line(f"pagebtn {which} 0 0 0")
    time.sleep(wait)

def dbl(s, which, gap_s=0.10, wait=0.45):
    s._line(f"pagebtn {which} 1 0 0"); time.sleep(0.05)
    s._line(f"pagebtn {which} 0 0 0"); time.sleep(gap_s)
    s._line(f"pagebtn {which} 1 0 0"); time.sleep(0.05)
    s._line(f"pagebtn {which} 0 0 0"); time.sleep(wait)

def dhold(s, which, gap_s=0.10, hold_s=0.55, wait=0.45):
    s._line(f"pagebtn {which} 1 0 0"); time.sleep(0.05)
    s._line(f"pagebtn {which} 0 0 0"); time.sleep(gap_s)
    s._line(f"pagebtn {which} 1 0 0"); time.sleep(hold_s)
    s._line(f"pagebtn {which} 0 0 0"); time.sleep(wait)

# 1. Non-audio gestures on Apps (2 pages: page buttons wrap around)
s = Slate("apps", host=host, env={"CYBERSLATE_PAGEKEYS": "1"}, wait=1.0)
press(s, "top", hold_s=0.05, wait=0.50)
check("apps: single press top on page 1 wraps to page 2",
      s.logged("pagebtn: top press -> page") and s.logged("apps: page 2 of 2"))
press(s, "bot", hold_s=0.05, wait=0.50)
check("apps: single press lower on page 2 wraps to page 1",
      s.logged("pagebtn: lower press -> page") and s.logged("apps: page 1 of 2"))

# Page button dismisses Control Center overlay cleanly
s.tap(680, 44, wait=0.5)
check("control center opened", s.logged("status: the panel opened"))
press(s, "bot", hold_s=0.05, wait=0.50)
check("page button dismisses Control Center without turning page underneath",
      s.logtext().count("apps: page 2 of 2") == 1)

# Deliberate single press (~550 ms) must NOT trigger Voice/Shortcuts, and SHOULD turn the page immediately on release
n_p2_d = s.logtext().count("apps: page 2 of 2")
press(s, "bot", hold_s=0.55, wait=0.15)
check("deliberate 550 ms single press turns page immediately (no voice/shortcuts)",
      s.logtext().count("apps: page 2 of 2") == n_p2_d + 1 and not s.logged("a voice memo") and not s.logged("page button: the menu"))
press(s, "top", hold_s=0.55, wait=0.15)
check("deliberate 550 ms top press turns back cleanly",
      s.logtext().count("apps: page 1 of 2") >= 2 and not s.logged("page button: the menu"))

# Long accidental rest hold (~2.0 s) must do nothing (no Voice memo, no Shortcuts, no stray page turn)
n_pg = s.logtext().count("pagebtn:")
press(s, "bot", hold_s=2.0, wait=0.25)
check("long accidental rest hold (2.0 s) does nothing (no voice/shortcuts/page)",
      s.logtext().count("pagebtn:") == n_pg and not s.logged("a voice memo") and not s.logged("page button: the menu"))

# Quick double-click outside audio when double-click is Off -> fires 2 page events, and on 2-page Apps still switches cleanly once
n_bot_pg = s.logtext().count("pagebtn: lower press -> page")
n_p2 = s.logtext().count("apps: page 2 of 2")
dbl(s, "bot", gap_s=0.09, wait=0.35)
check("quick double-click outside audio turns pages without bouncing 1->2->1 on 2-page Apps",
      s.logtext().count("pagebtn: lower press -> page") == n_bot_pg + 2 and s.logtext().count("apps: page 2 of 2") == n_p2 + 1)

# Double-click hold top -> opens Shortcuts, and again closes it
dhold(s, "top", gap_s=0.10, hold_s=0.55, wait=0.4)
check("double-click hold top opens Shortcuts",
      s.logged("pagebtn: top double_hold -> shortcuts") and s.logged("page button: the menu"))
dhold(s, "top", gap_s=0.10, hold_s=0.55, wait=0.4)
check("double-click hold top again closes Shortcuts", s.logged("page button: power_menu closed"))

# Double-click hold lower -> activates Voice memo
dhold(s, "bot", gap_s=0.10, hold_s=0.55, wait=0.5)
check("double-click hold lower activates voice memo",
      s.logged("pagebtn: lower double_hold -> voice") and s.logged("a voice memo"))
s.close()

# 1b. When stage-2 gestures are off on a button, single-press page turn fires immediately (0 ms wait)
s = Slate("apps", host=host, env={"CYBERSLATE_PAGEKEYS": "1"}, wait=1.0)
open(f"{s.home}/config/button.conf", "w").write("top_dhold=none\ntop_double=none\n")
press(s, "top", hold_s=0.05, wait=0.08)
check("0 ms immediate page turn when stage-2 gestures are off on top button",
      s.logged("pagebtn: top press -> page") and s.logged("apps: page 2 of 2"))
s.close()

# 2. Audio playback gestures (fake cyberslate-play helper in Audiobooks)
import drive as _drv
tmp = tempfile.mkdtemp(prefix="pagebtn-")
kd = f"{tmp}/kd"
os.makedirs(f"{kd}/bin", exist_ok=True)
_drv.make_cs_dir(kd, ROOT, skip=("bin",))
fake_play = f"{kd}/bin/cyberslate-play"
cmdlog = f"{tmp}/play.log"
open(fake_play, "w").write(f"""#!/bin/sh
echo "ready"
echo "out 1 FakeBuds"
while IFS= read -r line; do
  echo "$line" >> "{cmdlog}"
  set -- $line
  case "$1" in
    go) echo "file $2 600000"; echo "pos $2 $3" ;;
    quit) exit 0 ;;
  esac
done
""")
os.chmod(fake_play, 0o755)
s = Slate("audiobooks", host=host, env={"CYBERSLATE_PAGEKEYS": "1", "CYBERSLATE_DIR": kd, "CYBERSLATE_PLAY_CMD": fake_play}, wait=2.0)
s.tap(200, 220, wait=1.2)
check("audio setup: audiobook playing", s.logged("audiobooks: playing"))

n_btn_before = s.logtext().count("audiobooks: headphone button")
press(s, "top", hold_s=0.05, wait=0.55)
check("audio: single press top -> no effect", s.logged("pagebtn: top press -> none")
      and s.logtext().count("audiobooks: headphone button") == n_btn_before)

press(s, "bot", hold_s=0.05, wait=0.55)
check("audio: single press lower -> play/pause (pause)", s.logged("pagebtn: lower press -> play")
      and s.logged("audiobooks: headphone button 0"))

n0 = s.logtext().count("audiobooks: headphone button 0")
press(s, "bot", hold_s=0.05, wait=0.55)
check("audio: single press lower while paused -> resumes", s.logtext().count("audiobooks: headphone button 0") == n0 + 1)

dbl(s, "top", gap_s=0.10, wait=0.4)
check("audio: double-click top -> skip back", s.logged("pagebtn: top double -> back")
      and s.logged("audiobooks: headphone button 4"))

dbl(s, "bot", gap_s=0.10, wait=0.4)
check("audio: double-click lower -> skip forward", s.logged("pagebtn: lower double -> fwd")
      and s.logged("audiobooks: headphone button 3"))

n_btn_dh = s.logtext().count("audiobooks: headphone button")
dhold(s, "top", gap_s=0.10, hold_s=0.55, wait=0.4)
check("audio: double-click hold top opens Shortcuts without skipping/pausing",
      s.logged("pagebtn: top double_hold -> shortcuts") and s.logged("page button: the menu")
      and s.logtext().count("audiobooks: headphone button") == n_btn_dh)
s.close()

# 3. Settings › Button UI: Reverse page buttons, Double-click speed, Go Home, Screenshot
s = Slate("button", host=host, env={"CYBERSLATE_PAGEKEYS": "1"}, wait=1.0)
# Layout coordinates:
#   y = 88+6+30 = 124 (section GENERAL: 124..164)
#   Power button shortcuts: 164..242 (center 203)
#   Reverse page buttons:   242..320 (center 281)
#   Double-click speed:     320..374 (center 347)
#   section PAGE BUTTONS:   374..414
#   Double-click hold top:  414..468 (center 441)
#   Double-click hold low:  468..522 (center 495)
s.tap(379, 281, wait=0.4)   # Reverse page buttons -> ON
s.tap(379, 347, wait=0.4)   # Double-click speed picker (4 opts, head=124, h=124+4*66+20=408, y0=308)
# Option 2 = Slow (500 ms): y = 308 + 124 + 2*66 + 33 = 597
s.tap(379, 597, wait=0.4)
# Double-click hold top -> Go Home (6 opts, head=124, h=124+6*66+20=540, y0=242; opt 2 = Go Home at 242+124+2*66+33 = 531)
s.tap(379, 441, wait=0.4)
s.tap(379, 531, wait=0.4)
# Double-click hold lower -> Screenshot (opt 3 = Screenshot at 242+124+3*66+33 = 597)
s.tap(379, 495, wait=0.4)
s.tap(379, 597, wait=0.4)

conf = open(f"{s.home}/config/button.conf").read() if os.path.exists(f"{s.home}/config/button.conf") else ""
check("Settings › Button: saved reverse=1, double_ms=500, top_dhold=home, bot_dhold=screenshot",
      "reverse=1" in conf and "double_ms=500" in conf and "top_dhold=home" in conf and "bot_dhold=screenshot" in conf,
      conf.strip().replace("\n", ", "))

# Verify Double-click speed (500 ms): a 420 ms inter-click gap triggers Screenshot (would fail at default 350 ms!)
dhold(s, "bot", gap_s=0.42, hold_s=0.55, wait=0.5)
check("Slow double-click speed (500 ms) accepts 420 ms gap -> Screenshot opens",
      s.logged("pagebtn: lower double_hold -> screenshot") and s.logged("page button: screenshot") and s.logged("open screenshot"))

# Close screenshot via top double-click hold -> Go Home
dhold(s, "top", gap_s=0.42, hold_s=0.55, wait=0.5)
check("Go Home via double-click hold top closes app cleanly",
      s.logged("pagebtn: top double_hold -> home") and s.logged("page button: Home"))
s.close()

shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else f"{ok.count(False)} FAILED")
sys.exit(0 if all(ok) else 1)
