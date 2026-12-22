#!/usr/bin/env python3
"""
tests/pagebtn-test.py — the two front buttons awake, and from a player's standby dock (docs/device-contract.md, "The
front buttons"; src/shell/buttons.c). cyberslate-host with the buttons as input lines and a stand-in player.
  On Apps a press turns the page, swapped by Settings › Buttons' one switch; the right one held opens the control
  center and held again shuts it; the left one held starts a voice memo.
  On a player's own screen left pauses and right plays, and pressed twice they skip without pausing; each is heard
  (the player's click); on its list a press is a page again, playing or not.
  In standby with that player the dock does the same, and its pressed-twice places are the skips.
Usage: python3 -I tests/pagebtn-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
sys.argv = [sys.argv[0], HOST]
sys.path.insert(0, os.path.join(ROOT, "tests"))
import drive

src = open(os.path.join(ROOT, "tests/powerd-test.py")).read()   # (the daemon's stand-in device: powerd-test.py's)
ns = {"__name__": "powerd_fixture", "__file__": os.path.join(ROOT, "tests/powerd-test.py")}
exec(compile(src[:src.index("# ---- Run all tests ----")], "powerd-test.py", "exec"), ns)
MockPowerd, check, ok = ns["MockPowerd"], ns["check"], ns["ok"]
if not os.path.exists(HOST):
    print("no cyberslate-host: not run")
    sys.exit(0)


def button(which, secs=0.05, wait=0.7):
    s._line(f"pagebtn {which} 1 0 0"); time.sleep(secs); s._line(f"pagebtn {which} 0 0 0"); time.sleep(wait)


def twice(which, wait=0.8):   # (an unhurried pair: 0.24 s from letting go to pressing again)
    button(which, secs=0.12, wait=0.24); button(which, secs=0.12, wait=wait)


def since():
    return s.logtext()[n:]


# ---- awake, on Apps ----
s = drive.Slate("apps", host=HOST, env={"CYBERSLATE_PAGEKEYS": "1"}, wait=1.5)
try:
    n = len(s.logtext())
    button("right"); button("left")
    check("1. a press is the screen's: right the next page of Apps, left the one before",
          since().count("apps: page ") == 2 and "the right one: pagedown" in since() and "the left one: pageup" in since(), since()[-300:])
    n = len(s.logtext())
    button("right", secs=0.8)
    opened = "the right one held: the control center" in since() and "open status" in since() and "apps: page " not in since()
    button("right", secs=0.8)
    check("2. the right one held: the control center, and held again it shuts", opened and "closed" in since(), since()[-300:])
    n = len(s.logtext())
    button("left", secs=0.8, wait=3.0)
    check("3. the left one held: a voice memo", "the left one held: a voice memo" in since() and "open journal" in since(), since()[-300:])
finally:
    s.close()

s = drive.Slate("journal", host=HOST, env={"CYBERSLATE_PAGEKEYS": "1"}, wait=2.5)
try:
    button("right", secs=0.8)            # the control center, over Journal's list …
    s.tap(788, 58, wait=1.0)             # … its Wi-Fi ›: a Settings page over Journal
    n = len(s.logtext())
    button("left", secs=0.8, wait=3.0)
    check("3b. a voice memo asked for over a screen that covers Journal: that screen closes for the notebook",
          "open wifi" in s.logtext() and "open under wifi, which closes for record" in since() and "not opened" not in since(), since()[-400:])
finally:
    s.close()

s = drive.Slate("button", host=HOST, env={"CYBERSLATE_PAGEKEYS": "1"}, wait=1.5)
try:
    s.tap(950, 540, wait=0.6)   # (Swap the pages, the page's one switch)
    conf = open(f"{s.home}/config/button.conf").read() if os.path.exists(f"{s.home}/config/button.conf") else ""
    n = len(s.logtext())
    button("left")
    check("4. Settings › Buttons' switch: the left one turns to the next page", "reverse=1" in conf and "the left one: pagedown" in since(), conf + since()[-200:])
finally:
    s.close()

# ---- a player (a stand-in for cyberslate-play: it says where it is, and writes down what it is told) ----
tmp = tempfile.mkdtemp(prefix="pagebtn-")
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
os.chmod(f"{kd}/bin/cyberslate-play", 0o755)
told = lambda: open(f"{tmp}/play.log").read() if os.path.exists(f"{tmp}/play.log") else ""
d = MockPowerd(extra_env={"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000"})
s = drive.Slate("audiobooks", host=HOST, wait=2.0, env={"CYBERSLATE_PAGEKEYS": "1", "CYBERSLATE_DIR": kd,
                                                        "CYBERSLATE_PLAY_CMD": f"{kd}/bin/cyberslate-play", "CYBERSLATE_POWERD_SOCK": d.sock_path})
try:
    s.tap(200, 220, wait=1.5)   # (the first book: it plays, in its player)
    up = s.logged("open audiobook\n") and s.logged("audiobooks: playing")
    n = len(s.logtext())
    button("left")
    paused = "the left one: pause" in since() and "headphone button 1" in since()
    button("right")
    check("5. on a player's own screen: left pauses, right plays, and each is heard",
          up and paused and "the right one: play" in since() and "headphone button 5" in since()
          and "click pause" in told() and "click play" in told(), since()[-300:] + told()[-200:])
    n = len(s.logtext())
    button("right"); button("right")
    silent = told().count("click play") == 1
    button("left"); button("left")
    check("5b. Play while it plays and Pause while it is paused change nothing, and make no sound",
          since().count("the right one: play") == 2 and since().count("the left one: pause") == 2 and silent
          and told().count("click pause") == 2 and told().count("click play") == 1, told()[-300:])
    button("right")
    n = len(s.logtext())
    twice("right"); twice("left")
    check("6. pressed twice, unhurried: a skip forward, a skip back, heard, and neither pauses nor plays",
          "the right one twice: skip forward" in since() and "headphone button 6" in since() and "the left one twice: skip back" in since()
          and "headphone button 7" in since() and "headphone button 1" not in since() and "headphone button 5" not in since()
          and "click fwd" in told() and "click back" in told(), since()[-400:] + told()[-200:])
    n = len(s.logtext())
    s._line("powerkey 1 0 0"); time.sleep(1.2)
    button("left"); twice("right")
    check("7. in standby the player's dock does the same: Pause, and its skip pressed twice",
          "open standby\n" in since() and "standby: the left button: Pause" in since() and "headphone button 1" in since()
          and "standby: the right button twice: " in since() and "headphone button 6" in since(), since()[-400:])
    s._line("powerkey 1 0 0"); time.sleep(1.2)
    s.tap(60, 44, wait=1.0)   # (‹: its list, the player still loaded)
    n = len(s.logtext())
    button("right")
    check("8. on the player's list a press is a page again", "the right one: pagedown" in since() and "headphone button" not in since(), since()[-300:])
finally:
    s.close(); d.close()
    shutil.rmtree(tmp, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
