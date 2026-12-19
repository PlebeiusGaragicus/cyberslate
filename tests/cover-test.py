#!/usr/bin/env python3
"""
tests/cover-test.py — Utilities › Cover (cover.c) on the Mac by real taps and the power watcher's lines:
the choice saved (startup.conf cover=on|off) and the magnet sensor's switch written (CYBERSLATE_HALL: a file here, not
/sys); then in Apps mode with the slide lock, a wake by the cover (`wakesrc 6`) with Cover opens the lock at once,
with No cover goes back to sleep at once (CYBERSLATE_PAUSE_SLEEP_CMD: a file here, not powerd), and a wake by the power
button (`wakesrc 1`) keeps the lock either way, and so does a cover's number out of hibernation (No cover). Usage: python3 -I tests/cover-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
tmp = tempfile.mkdtemp(); home = f"{tmp}/home"; rdir = f"{tmp}/run"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True); os.makedirs(rdir, exist_ok=True)
log, hall, slept = f"{home}/logs/cyberslate.txt", f"{tmp}/hall_enable", f"{tmp}/slept"
open(hall, "w").write("1\n")
env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=__import__("drive").cs_dir(root), CYBERSLATE_SECRETS=f"{tmp}/sec",
           CYBERSLATE_RUN_DIR=rdir, CYBERSLATE_STORAGE_TEST="1",
           CYBERSLATE_LOG=log, CYBERSLATE_SCREEN="1072x1448@300", CYBERSLATE_HALL=hall, CYBERSLATE_PAUSE_SLEEP_CMD=f"echo pressed >> {slept}")
def conf(): f = f"{home}/config/startup.conf"; return open(f).read() if os.path.exists(f) else ""
def logged(s): return s in open(log).read() if os.path.exists(log) else False
def nslept(): return open(slept).read().count("pressed") if os.path.exists(slept) else 0

runs = [0]
def run(app, extra=None):
    runs[0] += 1; fifo = f"{tmp}/in-{runs[0]}"
    os.mkfifo(fifo)
    p = subprocess.Popen([host, app], env=dict(env, CYBERSLATE_INPUT=fifo, **(extra or {})),
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return p, open(fifo, "w")
cs = [99990000000]
def line(out, s, wait):
    cs[0] += 5; out.write(f"{cs[0]} {s}\n"); out.flush(); time.sleep(wait)
def tap(out, x, y, wait=0.6):   # design units (758 wide), sent as the panel's pixels
    for what in ("down", "up"): line(out, f"{what} {round(x*1072/758)} {round(y*1072/758)} 0 0", 0.08)
    time.sleep(wait)

# the screen: cards from HEADER_H + 96, 190 high, 20 apart
CARD = lambda i: 88 + 96 + i * 210 + 95
p, out = run("cover")
time.sleep(2)
tap(out, 379, CARD(1))
check("Cover: saved, the sensor on", "cover=on" in conf() and open(hall).read().strip() == "1" and logged("cover: Cover"))
tap(out, 379, CARD(0))
check("No cover: saved, the sensor off", "cover=off" in conf() and open(hall).read().strip() == "0"
      and logged("the magnet sensor off (No cover)"))
p.terminate(); p.wait()

# the wake: Apps mode, the slide lock
c = conf().replace("cover=off", "")
open(f"{home}/config/startup.conf", "w").write(c + "start=apps\nlock=slide\ncover=on\n")
p, out = run("apps")
time.sleep(2)
line(out, "power 1 0 0 0", 0.6)
line(out, "wakesrc 6 0 0 0", 0.1)
line(out, "power 0 0 0 0", 0.8)
check("Cover, a wake by the cover: the lock opened at once", logged("lock: opened without unlocking: the cover opened"))
line(out, "power 1 0 0 0", 0.6)
line(out, "wakesrc 1 0 0 0", 0.1)
line(out, "power 0 0 0 0", 0.8)
check("Cover, a wake by the power button: the lock stays", open(log).read().count("lock: unlocked") == 1
      and open(log).read().count("armed for the wake") >= 2)
p.terminate(); p.wait()

c = conf().replace("cover=on", "cover=off")
open(f"{home}/config/startup.conf", "w").write(c)
n0 = nslept()
p, out = run("apps")
time.sleep(2)
line(out, "power 1 0 0 0", 0.6)
line(out, "wakesrc 6 0 0 0", 0.1)
line(out, "power 0 0 0 0", 1.0)
check("No cover, a wake by the cover: back to sleep at once", logged("Settings › Cover says No cover: back to sleep")
      and nslept() == n0 + 1)
line(out, "power 1 0 0 0", 0.6)
line(out, "wakesrc 1 0 0 0", 0.1)
line(out, "power 0 0 0 0", 1.0)
check("No cover, a wake by the power button: awake, locked", nslept() == n0 + 1
      and open(log).read().count("lock: unlocked") == 1)
line(out, "power 1 0 0 0", 0.6)
open(f"{rdir}/hibernated", "w").close()   # (sleepscreen.c's mark: this sleep went to disk)
line(out, "wakesrc 6 0 0 0", 0.1)
line(out, "power 0 0 0 0", 1.0)
check("No cover, a cover's number out of hibernation: awake, locked (taken as the power button)", nslept() == n0 + 1
      and logged("out of hibernation, and No cover: taken as the power button")
      and not os.path.exists(f"{rdir}/hibernated"))
p.terminate(); p.wait()
print(open(log).read()[-2500:]) if not all(ok) else None
shutil.rmtree(tmp) if all(ok) else print("kept", tmp)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
