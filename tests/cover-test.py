#!/usr/bin/env python3
"""
tests/cover-test.py — Settings › Display Magnetic sleep cover (cover.c) on the Mac by real taps and power events:
the choice saved (startup.conf cover=on|off) and optional hall sysfs switch written (CYBERSLATE_HALL);
then with the slide lock:
  - Cover on + cover wake (`wakesrc 6`): unlocks straight away
  - Cover on + power-button wake (`wakesrc 1`): lock stays
  - Cover off + cover wake (`wakesrc 6`): back to sleep at once
  - Cover off + power-button wake (`wakesrc 1`): awake, locked
Usage: python3 -I tests/cover-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import drive

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n)

tmp = tempfile.mkdtemp(prefix="cover-")
home, rdir = f"{tmp}/home", f"{tmp}/run"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True)
os.makedirs(rdir, exist_ok=True)
log, hall, slept = f"{home}/logs/cyberslate.txt", f"{tmp}/hall_enable", f"{tmp}/slept"
open(hall, "w").write("1\n")
env = dict(
    os.environ,
    CYBERSLATE_HOME=home,
    CYBERSLATE_DIR=drive.cs_dir(root),
    CYBERSLATE_SECRETS=f"{tmp}/sec",
    CYBERSLATE_RUN_DIR=rdir,
    CYBERSLATE_STORAGE_TEST="1",
    CYBERSLATE_LOG=log,
    CYBERSLATE_SCREEN="1072x1448@300",
    CYBERSLATE_HALL=hall,
    CYBERSLATE_PAUSE_SLEEP_CMD=f"echo pressed >> {slept}",
)
def conf():
    f = f"{home}/config/startup.conf"
    return open(f).read() if os.path.exists(f) else ""
def logged(s):
    return os.path.exists(log) and s in open(log).read()
def nslept():
    return open(slept).read().count("pressed") if os.path.exists(slept) else 0

runs = [0]
def run(app, extra=None):
    runs[0] += 1
    fifo = f"{tmp}/in-{runs[0]}"
    os.mkfifo(fifo)
    p = subprocess.Popen([host, app], env=dict(env, CYBERSLATE_INPUT=fifo, **(extra or {})),
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return p, open(fifo, "w")

cs = [99990000000]
def line(out, s, wait):
    cs[0] += 5
    out.write(f"{cs[0]} {s}\n")
    out.flush()
    time.sleep(wait)

def tap(out, x, y, wait=0.6):
    for what in ("down", "up"):
        line(out, f"{what} {round(x * 1072 / 758)} {round(y * 1072 / 758)} 0 0", 0.08)
    time.sleep(wait)

# Settings › Display: Magnetic sleep cover switch at y = 434..512 (center 473)
p, out = run("display")
time.sleep(2)
tap(out, 379, 473)
check("Cover: saved, the sensor on", "cover=on" in conf() and open(hall).read().strip() == "1" and logged("cover: Cover"))
tap(out, 379, 473)
check("No cover: saved, the sensor off", "cover=off" in conf() and open(hall).read().strip() == "0"
      and logged("the magnet sensor off (No cover)"))
out.close()
p.terminate()
p.wait(5)

# Slide lock with Cover on
open(f"{home}/config/startup.conf", "w").write("lock=slide\ncover=on\n")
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
out.close()
p.terminate()
p.wait(5)

# Slide lock with Cover off
open(f"{home}/config/startup.conf", "w").write("lock=slide\ncover=off\n")
n0 = nslept()
p, out = run("apps")
time.sleep(2)
line(out, "power 1 0 0 0", 0.6)
line(out, "wakesrc 6 0 0 0", 0.1)
line(out, "power 0 0 0 0", 1.0)
check("No cover, a wake by the cover: back to sleep at once", logged("Settings › Display says No cover: back to sleep")
      and nslept() == n0 + 1)
line(out, "power 1 0 0 0", 0.6)
line(out, "wakesrc 1 0 0 0", 0.1)
line(out, "power 0 0 0 0", 1.0)
check("No cover, a wake by the power button: awake, locked", nslept() == n0 + 1
      and open(log).read().count("lock: unlocked") == 1)
out.close()
p.terminate()
p.wait(5)

if not all(ok):
    print(open(log).read()[-2500:])
shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
