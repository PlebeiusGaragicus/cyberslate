#!/usr/bin/env python3
"""
tests/pagebtn-test.py — Hardware page-turn button gestures and Settings › Button configuration on Mac host:
  1. Outside audio: single tap top/lower fires EV_KEY pageup/pagedown immediately; hold top (~450 ms) opens Shortcuts
     (power_menu) and holding again closes it; hold lower (~450 ms) opens Journal voice memo.
  2. During audio playback (Audiobooks with fake player): single press lower toggles play/pause (AVRCP 0),
     single press top has no effect, double press top skips back (AVRCP 4), double press lower skips forward (AVRCP 3).
  3. Settings › Button (CYBERSLATE_PAGEKEYS=1): defaults tap=kindle (Power button sleeps), allows configuring
     gestures via the picker popup and persists to config/button.conf (e.g., binding Double press top to Shortcuts).
Usage: python3 -I tests/pagebtn-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n)

def press(s, which, hold_s=0.06, wait=0.45):
    s._line(f"pagebtn {which} 1 0 0")
    time.sleep(hold_s)
    s._line(f"pagebtn {which} 0 0 0")
    time.sleep(wait)

def dbl(s, which, wait=0.5):
    s._line(f"pagebtn {which} 1 0 0"); time.sleep(0.05)
    s._line(f"pagebtn {which} 0 0 0"); time.sleep(0.10)
    s._line(f"pagebtn {which} 1 0 0"); time.sleep(0.05)
    s._line(f"pagebtn {which} 0 0 0"); time.sleep(wait)

# 1. Non-audio gestures on Apps: single tap switches Apps pages, hold top toggles Shortcuts, hold lower triggers voice memo.
s = Slate("apps", host=host, env={"CYBERSLATE_PAGEKEYS": "1"}, wait=1.0)
press(s, "bot", hold_s=0.05, wait=0.3)
check("reading/apps: single press lower -> pagedown", s.logged("pagebtn: lower press -> page"))
press(s, "top", hold_s=0.05, wait=0.3)
check("reading/apps: single press top -> pageup", s.logged("pagebtn: top press -> page"))

press(s, "top", hold_s=0.55, wait=0.4)
check("hold top (~450 ms) opens Shortcuts", s.logged("pagebtn: top hold -> shortcuts") and s.logged("page button: the menu"))
press(s, "top", hold_s=0.55, wait=0.4)
check("hold top again closes Shortcuts", s.logged("page button: power_menu closed"))

press(s, "bot", hold_s=0.55, wait=0.5)
check("hold lower (~450 ms) activates voice memo", s.logged("pagebtn: lower hold -> voice") and s.logged("a voice memo"))
s.close()

# 2. Audio playback gestures (fake cyberslate-play helper in Audiobooks).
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
s.tap(200, 220, wait=1.2)   # first audiobook cassette -> plays
check("audio setup: audiobook playing", s.logged("audiobooks: playing"))

# Single press top -> no effect
n_btn_before = s.logtext().count("audiobooks: headphone button")
press(s, "top", hold_s=0.05, wait=0.5)
check("audio: single press top -> no effect", s.logged("pagebtn: top press -> none")
      and s.logtext().count("audiobooks: headphone button") == n_btn_before)

# Single press lower -> play/pause (AVRCP 0)
press(s, "bot", hold_s=0.05, wait=0.5)
check("audio: single press lower -> play/pause (pause)", s.logged("pagebtn: lower press -> play")
      and s.logged("audiobooks: headphone button 0"))
# Single press lower while paused on player screen -> resumes cleanly!
n0 = s.logtext().count("audiobooks: headphone button 0")
press(s, "bot", hold_s=0.05, wait=0.5)
check("audio: single press lower while paused -> resumes", s.logtext().count("audiobooks: headphone button 0") == n0 + 1)

# Double press top -> skip back (AVRCP 4)
dbl(s, "top", wait=0.4)
check("audio: double press top -> skip back", s.logged("pagebtn: top double -> back")
      and s.logged("audiobooks: headphone button 4"))

# Double press lower -> skip forward (AVRCP 3)
dbl(s, "bot", wait=0.4)
check("audio: double press lower -> skip forward", s.logged("pagebtn: lower double -> fwd")
      and s.logged("audiobooks: headphone button 3"))
s.close()

# 3. Settings › Button UI: configure Double press top = Shortcuts and verify it fires outside audio!
s = Slate("button", host=host, env={"CYBERSLATE_PAGEKEYS": "1"}, wait=1.0)
# Tap "Double press top" row (y = 88+6+32+52+78+52 + 2*64 + 32 = 468)
s.tap(379, 468, wait=0.4)
# Picker options for top_double: Off (0), Shortcuts (1), Voice memo (2), Sleep (3); card centered (h=408, y0=308, opt1 at 308+96+70+34=508)
s.tap(379, 508, wait=0.4)
conf = open(f"{s.home}/config/button.conf").read() if os.path.exists(f"{s.home}/config/button.conf") else ""
check("Settings › Button: saved top_double=shortcuts", "top_double=shortcuts" in conf)
dbl(s, "top", wait=0.4)
check("configured double press top -> opens Shortcuts", s.logged("pagebtn: top double -> shortcuts")
      and s.logged("page button: the menu"))
s.close()

import shutil
shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else f"{ok.count(False)} FAILED")
sys.exit(0 if all(ok) else 1)
