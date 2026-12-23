#!/usr/bin/env python3
"""
tests/headphones-test.py — the headphones' Play, on the Mac: cyberslate-host apps, started locked (a pattern lock),
with a last played (a seed episode) and Podcasts an app of its own (CYBERSLATE_ALL_APPS: otherwise it is a tab of
Audio); a Play while locked does nothing, Next does nothing, Play after the unlock opens Podcasts with the episode in
the player. With no headset there is no Play to hear: nothing makes a sound by itself. Usage: python3 -I tests/headphones-test.py [BUILD_DIR/cyberslate-host]
"""
import hashlib, os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate
host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n)
PLAY, PAUSE, NEXT = 0, 1, 3                    # the headphones' buttons, as the input's "hpbutton N"
def hp(s, n): s._line(f"hpbutton {n} 0 0 0")

FILES_PLAIN = {"config/lastplay": "podcasts\ta077d29a85bb69e5\tThe North Wall\tMosses\t\n"}
s = Slate("apps", host=host, env={"CYBERSLATE_PAUSE_SLEEP_CMD": "true", "CYBERSLATE_ALL_APPS": "1"}, files=FILES_PLAIN)
s.wait_log("loaded ", 6.0)
hp(s, PLAY)
check("no headset: a Play plays nothing", s.wait_log("the headphones' Play: no headset: nothing", 3) and not s.logged("the last played ("))
s.close()

s = Slate("apps", host=host, env={"CYBERSLATE_LOCK": "1", "CYBERSLATE_PAUSE_SLEEP_CMD": "true", "CYBERSLATE_ALL_APPS": "1",
                                  "CYBERSLATE_HEADSET": "60 100 1 6"}, files={
    "config/startup.conf": "start=apps\nlock=pattern\n",
    "config/lastplay": "podcasts\ta077d29a85bb69e5\tThe North Wall\tMosses\t\n",
    "../sec/unlock-pattern": "abc123 " + hashlib.sha256(b"abc123:0367").hexdigest() + "\n"})   # (the secrets' folder)
check("started locked", s.wait_log("lock: started locked", 3) and s.seen().screen == "lock")
hp(s, PLAY)
check("locked: the headphones' Play does nothing", s.wait_log("the lock is up: nothing", 2))
# the pattern drawn, a stroke through the grid's dots 0, 3, 6, 7 (lockscreen.c: its columns, its rows)
GX, GY = (386, 512, 638), (306, 432, 558)
s._touch("down", GX[0], GY[0]); time.sleep(0.08)
for d in (3, 6, 7): s._touch("move", GX[d % 3], GY[d // 3]); time.sleep(0.08)
s._touch("up", GX[1], GY[2])
check("unlocked", s.wait_log("lock: unlocked", 3))
hp(s, NEXT); time.sleep(0.4)
check("Next: nothing", not s.logged("the headphones' Play): podcasts"))
hp(s, PAUSE); time.sleep(0.4)
check("idle Pause: nothing", not s.logged("the headphones' Play): podcasts"))
hp(s, PLAY)
check("Play: the last played opened", s.wait_log("the last played (the headphones' Play): podcasts a077d29a85bb69e5", 3))
check("… Podcasts open, the episode in the player", s.wait_log("open audiobook", 3) and s.logged("open podcasts"))
s.close()

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
