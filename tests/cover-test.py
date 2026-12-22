#!/usr/bin/env python3
"""
tests/cover-test.py — Settings › Display Magnetic sleep cover (cover.c) on the Mac by real taps and power events:
  - Choice saved in startup.conf (`cover=on|off`) and optional hall sysfs switch written (`CYBERSLATE_HALL`).
  - Cover on + cover wake (`wakesrc 6`) with default `lock=none`: wakes straight into Apps.
  - Cover on + cover wake (`wakesrc 6`) with `lock=pattern`: wakes onto Pattern lock (magnet never bypasses secret).
  - Cover off + cover wake (`wakesrc 6`): goes straight back to sleep at once.
  - Cover off + power-button wake (`wakesrc 1`): stays awake.
Usage: python3 -I tests/cover-test.py [BUILD_DIR/cyberslate-host]
"""
import hashlib, os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate
host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, detail=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g or not detail else f"   [{detail}]"))

HOT_COVER = 311   # app_display.c's switch, which has no words of its own
tmp = tempfile.mkdtemp(prefix="cover-")
sec, hall, slept = f"{tmp}/sec", f"{tmp}/hall_enable", f"{tmp}/slept"
os.makedirs(sec)
open(hall, "w").write("1\n")
def start(app, startup=None):
    return Slate(app, host=host, wait=1.8, files={"config/startup.conf": startup} if startup else None,
                 env=dict(CYBERSLATE_SECRETS=sec, CYBERSLATE_HALL=hall, CYBERSLATE_PAUSE_SLEEP_CMD=f"echo pressed >> {slept}"))
def conf(s):
    f = f"{s.home}/config/startup.conf"
    return open(f).read() if os.path.exists(f) else ""
def nslept(): return open(slept).read().count("pressed") if os.path.exists(slept) else 0
def sleep_wake(s, src, wait):
    """The power daemon's sleep, then its wake by SRC (6 the cover, 1 the power button)"""
    s._line("power 1 0 0 0"); time.sleep(0.6)
    s._line(f"wakesrc {src} 0 0 0"); time.sleep(0.1)
    s._line("power 0 0 0 0"); time.sleep(wait)
def done(s):
    if not all(ok): print(s.logtext()[-2500:])
    s.close()

s = start("display")
s.press_id(HOT_COVER)
check("Cover: saved, the sensor on", "cover=on" in conf(s) and open(hall).read().strip() == "1" and s.logged("cover: Cover"))
s.press_id(HOT_COVER)
check("No cover: saved, the sensor off", "cover=off" in conf(s) and open(hall).read().strip() == "0"
      and s.logged("the magnet sensor off (No cover)"))
done(s)

s = start("apps", "lock=none\ncover=on\n")
n0 = nslept()
sleep_wake(s, 6, 0.8)
check("Cover on (lock=none), cover wake: stays awake", s.logged("cover: woken by the cover") and nslept() == n0)
done(s)

open(f"{sec}/unlock-pattern", "w").write("abc123 " + hashlib.sha256(b"abc123:0367").hexdigest() + "\n")
s = start("apps", "lock=pattern\ncover=on\n")
sleep_wake(s, 6, 0.8)
check("Cover on (lock=pattern), cover wake: Pattern lock stays active",
      s.logged("armed for the wake") and not s.logged("lock: unlocked"))
done(s)

os.remove(f"{sec}/unlock-pattern")
s = start("apps", "lock=none\ncover=off\n")
n0 = nslept()
sleep_wake(s, 6, 1.0)
check("No cover, a wake by the cover: back to sleep at once",
      s.logged("Settings › Display says No cover: back to sleep") and nslept() == n0 + 1)
sleep_wake(s, 1, 1.0)
check("No cover, a wake by the power button: stays awake", nslept() == n0 + 1)
done(s)

shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
