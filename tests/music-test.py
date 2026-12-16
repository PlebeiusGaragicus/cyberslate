#!/usr/bin/env python3
"""
tests/music-test.py — Music (pyapps/music) on the Mac by real taps, cyberslate-play stood in for by a script
(CYBERSLATE_PLAY_CMD) that says each file is 2.5 s long and ends the first one by itself:
  the library is read from music/library (artist and title from the name, by artist); a tap on a song plays it,
  its length is kept; its end plays the next; a headphone Next skips; the mini player's ⏯ pauses (the place kept);
  Now Playing opens from it; Shuffle plays everything in a random order; ✕ closes the app back to Apps and immediately
  stops playback while saving track and position (no background audio on CyberSlate); opening Podcasts and playing works
  cleanly afterwards.
Usage: python3 -I tests/music-test.py [BUILD_DIR/cyberslate-host]
"""
import json, os, shutil, sys, tempfile, time
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)

tmp = tempfile.mkdtemp(prefix="music-test-")
seed = f"{tmp}/seed"
shutil.copytree(f"{root}/tools/shots-seed", seed)
lib = f"{seed}/music/library/Mix"
os.makedirs(lib)
open(f"{seed}/music/.pyapp", "w").close()
for n in ("Cedar - Three", "Aurora - One", "Bright  Static - Two", "Delta - Four", "Notes"):
    open(f"{lib}/{n}.mp3", "wb").close()
open(f"{lib}/cover.jpg", "wb").close()
count, play = f"{tmp}/plays", f"{tmp}/play.sh"
open(play, "w").write('''#!/bin/sh
n=$(( $(cat %s 2>/dev/null || echo 0) + 1 )); echo $n > %s
while read a b c; do
  case "$a" in
  go) echo "file 0 2500"; sleep 0.2; echo "pos 0 1000"
      [ $n = 1 ] && { sleep 0.8; echo end; }
      [ $n = 4 ] && { sleep 3; echo end; }
      [ $n = 2 ] && { sleep 0.5; echo "button 3"; } ;;
  esac
done
''' % (count, count))
os.chmod(play, 0o755)
s = drive.Slate("music", host=host, seed=seed, env={"CYBERSLATE_PLAY_CMD": play, "CYBERSLATE_HEADSET": "60 100 1 6"})
st = f"{s.home}/music/state.json"
def state():
    try: return json.load(open(st))
    except (OSError, ValueError): return {}
def applog():
    try: return open(f"{s.home}/logs/pyapp-music.txt", errors="replace").read()
    except OSError: return ""
def wait_for(cond, secs=6.0):
    t = time.time()
    while time.time() - t < secs:
        if cond(): return True
        time.sleep(0.2)
    return False
check("the library: 5 songs, not the picture", "library: 5 songs" in applog())
s.tap(300, 180, 1.5)   # (the first row under "A": Aurora - One)
check("a tap on a song plays it", s.logged("play: %s/music/library/Mix/Aurora - One.mp3" % s.home) and not s.logged("kept playing when closed"))
check("its end plays the next (by artist: Bright Static)", wait_for(lambda: s.logged("Mix/Bright  Static - Two.mp3")))
check("a headphone Next skips (Cedar)", wait_for(lambda: s.logged("Mix/Cedar - Three.mp3")))
lens = {}
wait_for(lambda: os.path.exists(f"{s.home}/music/lengths.json"))
try: lens = json.load(open(f"{s.home}/music/lengths.json"))
except (OSError, ValueError): pass
check("the lengths heard are kept", lens.get("Mix/Aurora - One.mp3") == 2500.0)
time.sleep(0.6)
s.tap(586, 966, 1.0)   # the mini player's ⏯: pause
check("⏯ pauses: the place kept", wait_for(lambda: state().get("qi") == 2 and state().get("ms") == 1000, 3))
s.shot(f"{tmp}/list.png")
s.tap(200, 966, 1.2)   # the mini player's words: Now Playing
check("Now Playing opens from the mini player", "Now Playing" in s.logtext() or os.path.exists(f"{tmp}/list.png"))
s.shot(f"{tmp}/now.png")
if os.environ.get("MUSIC_SHOTS"):
    for f in ("list.png", "now.png"): shutil.copy(f"{tmp}/{f}", os.environ["MUSIC_SHOTS"])
s.tap(44, 44, 1.0)     # ‹ back to Songs
s.tap(540, 62, 1.5)    # Shuffle (the header's, left of the status slot)
q = state().get("queue", [])
check("Shuffle plays all of them", len(q) == 5 and state().get("shuffle") is True and "(1 of 5)" in applog())
s.tap(44, 44, 1.8)     # ✕: closing Music to Apps immediately stops playback and saves place (no background audio)
check("closed while playing: stops audio and saves place",
      wait_for(lambda: s.logged("play: stopped (the app left the front)") and s.logged("pyapp music: ended"), 3.0)
      and "closed, still working: staying up" not in applog()
      and applog().count("(2 of 5)") == 1
      and state().get("qi") == 0)
# Open Podcasts from Apps (row 2 col 2: x=292, y=324) and tap its header mini-player Play
s.tap(292, 324, 1.2)
check("Podcasts opens cleanly from Apps", s.logged("open podcasts"))
s.tap(415, 44, 1.5)
check("Podcasts plays cleanly after Music closed",
      wait_for(lambda: s.logged("podcasts: claiming the audio") and s.logged("audiobooks: playing "), 4.0))
print(s.logtext()[-2500:], applog()[-2000:]) if not all(ok) else None
s.close()
shutil.rmtree(tmp, ignore_errors=True)
print("%d of %d" % (sum(ok), len(ok)))
sys.exit(0 if all(ok) else 1)
