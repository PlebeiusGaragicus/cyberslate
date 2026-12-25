#!/usr/bin/env python3
"""
tests/pagebtn-test.py — the two front buttons awake, and from a player's standby dock (docs/device-contract.md, "The
front buttons"; src/shell/buttons.c). cyberslate-host with the buttons as input lines and a stand-in player.
  On Apps a press turns the page, swapped by Settings › Buttons' one switch; the right one held opens a quick
  note and held again puts it away; the left one held starts a voice memo.
  On a player's own screen left pauses and right plays, and pressed twice they skip without pausing; each is heard
  (the player's click); on its list a press is a page again, playing or not.
  In standby with that player the dock does the same, and its pressed-twice places are the skips.
  Awake a player's screen has that same dock, whole, and a finger on a place does what the button does. A screen
  with pages has the dock's marks (‹ Page, Page ›, Record at half the size, which answer no finger); a page turned is
  heard in the headset (the slate's own click to the Bluetooth daemon), and both buttons held 2 s take a screenshot,
  heard too. An app's screen gives a place a key of its own (Journal's memo: Share on the right one held). Every
  list has the marks: the toolkit's pager at a screen's foot, a Python app's list, Books' shelf, and a book's page.
Usage: python3 -I tests/pagebtn-test.py [BUILD_DIR/cyberslate-host]
"""
import json, os, shutil, socket, struct, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
sys.argv = [sys.argv[0], HOST]
sys.path.insert(0, os.path.join(ROOT, "tests"))
import drive
from mock_daemons import MockDaemons

from powerd_fixture import Powerd as MockPowerd, check, ok   # (the real power daemon over stand-in devices)
if not os.path.exists(HOST):
    print("no cyberslate-host: not run")
    sys.exit(0)


def button(which, secs=0.05, wait=0.7):
    s._line(f"pagebtn {which} 1 0 0"); time.sleep(secs); s._line(f"pagebtn {which} 0 0 0"); time.sleep(wait)


def twice(which, wait=0.8):   # (an unhurried pair: 0.24 s from letting go to pressing again)
    button(which, secs=0.12, wait=0.24); button(which, secs=0.12, wait=wait)


def since():
    return s.logtext()[n:]


# ---- awake, on Apps (a headset connected, and a stand-in for the daemon's sound socket: what clicks it is sent) ----
tmp0 = tempfile.mkdtemp(prefix="pagebtn-snd-")
clicks = []
srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
srv.bind(f"{tmp0}/a2dp.pcm"); srv.listen(2)
def heard():
    while True:
        try: c, _ = srv.accept()
        except OSError: return
        while True:
            h = c.recv(8, socket.MSG_WAITALL)
            if len(h) < 8: break
            cmd, ln = struct.unpack("<II", h)
            got = 0
            while got < ln:
                b = c.recv(min(65536, ln - got))
                if not b: break
                got += len(b)
            clicks.append((cmd, ln // 4))   # (the command, and how many frames of 48 kHz stereo)
threading.Thread(target=heard, daemon=True).start()
md = MockDaemons(f"{tmp0}/socks", bt_state=2,
                 bt_slots=[{"addr": "AA:BB:CC:DD:EE:FF", "conn": 1, "a2dp": 1, "hfp": 1, "vol": 60, "batt": 80, "name": "Test Buds"}])
s = drive.Slate("apps", host=HOST, env=dict(md.env(), CYBERSLATE_PAGEKEYS="1", CYBERSLATE_HEADSET="60 100 1 6", CYBERSLATE_BTD_PCM=f"{tmp0}/a2dp.pcm"), wait=2.5)
try:
    n = len(s.logtext())
    button("right"); button("left")
    check("1. a press is the screen's: right the next page of Apps, left the one before, each heard",
          since().count("apps: page ") == 2 and "the right one: pagedown" in since() and "the left one: pageup" in since()
          and [c[0] for c in clicks] == [5, 5], since()[-300:] + str(clicks))
    n = len(s.logtext())
    s.tap(634, 736, wait=0.8)   # (a finger on the mark Page ›)
    check("1b. the pages' marks are not buttons: a finger on one turns nothing", "pagedown" not in since() and "apps: page " not in since(), since()[-300:])
    n, k = len(s.logtext()), len(clicks)
    s._line("pagebtn left 1 0 0"); s._line("pagebtn right 1 0 0"); time.sleep(2.4)
    s._line("pagebtn left 0 0 0"); s._line("pagebtn right 0 0 0"); time.sleep(1.0)
    check("1c. both held 2 s: a screenshot, heard, and neither a memo nor the control center",
          "both held: a screenshot" in since() and "open screenshot" in since() and "a voice memo" not in since() and "open status" not in since()
          and len(clicks) == k + 1 and clicks[-1][1] > clicks[0][1], since()[-300:] + str(clicks))
    s.tap(40, 44, wait=0.8)
    n = len(s.logtext())
    button("right", secs=0.7); button("left")
    check("1d. a button let go within a second is a press, not a hold",
          "the right one: pagedown" in since() and "held" not in since() and "open status" not in since(), since()[-300:])
    n = len(s.logtext())
    button("right", secs=1.4)
    opened = "the right one held: a quick note" in since() and s.wait_log("open scratch") and "open status" not in since() and "apps: page " not in since()
    button("right", secs=1.4)
    check("2. the right one held: a quick note, and held again it is put away",
          opened and "a quick note: put away" in since() and s.seen().screen == "apps", since()[-300:])
    n = len(s.logtext())
    button("left", secs=1.4, wait=3.0)
    check("3. the left one held: a voice memo", "the left one held: a voice memo" in since() and "open journal" in since(), since()[-300:])
finally:
    s.close(); md.close(); srv.close()
    shutil.rmtree(tmp0, ignore_errors=True)

s = drive.Slate("journal", host=HOST, env={"CYBERSLATE_PAGEKEYS": "1", "CYBERSLATE_HEADSET": "60 100 1 6"}, wait=2.5)   # (a headset: a microphone)
try:
    s.press_id(9003, wait=1.0)           # (the header's slot) the control center, over Journal's list …
    s.press("Wi-Fi", wait=1.0)           # … its Wi-Fi ›: a Settings page over Journal
    n = len(s.logtext())
    button("left", secs=1.4, wait=3.0)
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
    s.tap(394, 715, wait=0.8); s.tap(630, 715, wait=0.8)   # (a finger on the dock's Pause, then on its Play)
    check("6b. the player's dock is whole awake: a finger on a place does what the button does",
          "the left one: pause" in since() and "the right one: play" in since(), since()[-300:])
    n = len(s.logtext())
    s._line("powerkey 1 0 0"); time.sleep(1.2)
    button("left"); twice("right")
    check("7. in standby the player's dock does the same: Pause, and its skip pressed twice",
          "open standby\n" in since() and "standby: the left button: Pause" in since() and "headphone button 1" in since()
          and "standby: the right button twice: " in since() and "headphone button 6" in since(), since()[-400:])
    n = len(s.logtext())
    s._line("pagebtn left 1 0 0"); s._line("pagebtn right 1 0 0"); time.sleep(2.4)
    s._line("pagebtn left 0 0 0"); s._line("pagebtn right 0 0 0"); time.sleep(0.8)
    check("7b. in standby both held 2 s: a screenshot kept in Images, and no recording begun",
          "both held: a screenshot" in since() and "screenshot: in Photos" in since() and "Record" not in since(), since()[-300:])
    s._line("powerkey 1 0 0"); time.sleep(1.2)
    s.tap(60, 44, wait=1.0)   # (‹: its list, the player still loaded)
    n = len(s.logtext())
    button("right")
    check("8. on the player's list a press is a page again", "the right one: pagedown" in since() and "headphone button" not in since(), since()[-300:])
finally:
    s.close(); d.close()
    shutil.rmtree(tmp, ignore_errors=True)

# ---- an app's own dock: Journal's voice memo (its Pause, Play and skips, + New, Share) ----
seed = tempfile.mkdtemp(prefix="pagebtn-seed-")
shutil.rmtree(seed); shutil.copytree(os.path.join(ROOT, "tools/shots-seed"), seed)
os.makedirs(f"{seed}/journal/audio")
frames = 16000 * 40
open(f"{seed}/journal/audio/V-20261112-101500.wav", "wb").write(
    b"RIFF" + struct.pack("<I", 36 + 2 * frames) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16)
    + b"data" + struct.pack("<I", 2 * frames) + bytes(2 * frames))
memo = {"n": 99, "date": "2026-11-12", "time": "10:15", "text": "It was low tide and the herons were out.", "audio": "V-20261112-101500.wav", "secs": 40.0, "heard": 1}
old = open(f"{seed}/journal/journal.jsonl").read()
open(f"{seed}/journal/journal.jsonl", "w").write(json.dumps(memo) + "\n" + old)
s = drive.Slate("journal", host=HOST, seed=seed, env={"CYBERSLATE_PAGEKEYS": "1"}, wait=3.0)
try:
    s.tap(500, 185, wait=1.5)   # (the memo, the newest of the list)
    n = len(s.logtext())
    button("right"); button("right", secs=1.4, wait=1.5)
    check("9. Journal's memo: its dock's places are its own (Play by the right button; held, the memo goes to the Agent)",
          "the right one: Play (dock_play)" in since() and "the right one held: Share (dock_share)" in since()
          and "journal: shared with Blank Slate" in since() and "open status" not in since(), since()[-500:])
finally:
    s.close(); shutil.rmtree(seed, ignore_errors=True)

# ---- every list: the toolkit's pager at a screen's foot is the dock (Papers), and so is a Python list's (Journal) ----
seed = tempfile.mkdtemp(prefix="pagebtn-seed-")
shutil.rmtree(seed); shutil.copytree(os.path.join(ROOT, "tools/shots-seed"), seed)
def look(name):
    f = os.path.join(seed, name); s.shot(f)
    return open(f, "rb").read()
for app, what in (("papers", "10. Papers' list"), ("journal", "11. Journal's list"), ("reader", "12. Books' shelf")):
    s = drive.Slate(app, host=HOST, seed=seed, env={"CYBERSLATE_PAGEKEYS": "1"}, wait=3.0)
    try:
        n = len(s.logtext())
        a = look("a.png"); button("right", wait=1.0); b = look("b.png")
        button("left", wait=1.0); c = look("c.png")
        check(what + ": the right button turns its page and the left one turns it back",
              "the right one: pagedown" in since() and "the left one: pageup" in since() and a != b and c == a, since()[-300:])
        if app == "papers":   # (the toolkit's pager: a finger on either half of the marks' strip is its tap as ever)
            s.tap(700, 740, wait=1.0); d = look("d.png")
            check("10b. … and a finger on the right half of the strip under it turns it too", d == b, "")
        if app == "reader":
            n = len(s.logtext())
            s.tap(120, 250, wait=1.5); s.press("Read", wait=4.0)   # (the first book's card, and its Read: the book's page)
            button("right", wait=1.0)
            check("13. a book's page: the right button is its next page", "open reader" in since() and "the right one: pagedown" in since(), since()[-300:])
    finally:
        s.close()
shutil.rmtree(seed, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
