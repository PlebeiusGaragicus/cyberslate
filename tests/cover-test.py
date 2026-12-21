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
import hashlib, os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import drive

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []


def check(n, g, detail=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g or not detail else f"   [{detail}]"))


tmp = tempfile.mkdtemp(prefix="cover-")
home, rdir = f"{tmp}/home", f"{tmp}/run"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True)
os.makedirs(rdir, exist_ok=True)
os.makedirs(f"{tmp}/sec", exist_ok=True)
log, hall, slept = f"{home}/logs/cyberslate.txt", f"{tmp}/hall_enable", f"{tmp}/slept"
open(hall, "w").write("1\n")
SCALE = 1680.0 / 1024.0
env = dict(
    os.environ,
    CYBERSLATE_HOME=home,
    CYBERSLATE_DIR=drive.cs_dir(root),
    CYBERSLATE_SECRETS=f"{tmp}/sec",
    CYBERSLATE_RUN_DIR=rdir,
    CYBERSLATE_STORAGE_TEST="1",
    CYBERSLATE_LOG=log,
    CYBERSLATE_SCREEN="1680x1264@300",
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
    p = subprocess.Popen(
        [host, app],
        env=dict(env, CYBERSLATE_INPUT=fifo, **(extra or {})),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    return p, open(fifo, "w")


cs = [99990000000]


def line(out, s, wait):
    cs[0] += 5
    out.write(f"{cs[0]} {s}\n")
    out.flush()
    time.sleep(wait)


def tap(out, x, y, wait=0.6):
    for what in ("down", "up"):
        line(out, f"{what} {round(x * SCALE)} {round(y * SCALE)} 0 0", 0.08)
    time.sleep(wait)


# 1. Settings › Display: Magnetic sleep cover switch at y = 362..428 on DH=758 (center 395)
p, out = run("display")
time.sleep(1.8)
tap(out, 512, 395)
check("Cover: saved, the sensor on", "cover=on" in conf() and open(hall).read().strip() == "1" and logged("cover: Cover"))
tap(out, 512, 395)
check("No cover: saved, the sensor off", "cover=off" in conf() and open(hall).read().strip() == "0"
      and logged("the magnet sensor off (No cover)"))
out.close()
p.terminate()
p.wait(5)

# 2. Cover on + default lock=none: cover wake wakes straight into Apps
open(f"{home}/config/startup.conf", "w").write("lock=none\ncover=on\n")
open(log, "w").close()
n0 = nslept()
p, out = run("apps")
time.sleep(1.8)
line(out, "power 1 0 0 0", 0.6)
line(out, "wakesrc 6 0 0 0", 0.1)
line(out, "power 0 0 0 0", 0.8)
check("Cover on (lock=none), cover wake: stays awake", logged("cover: woken by the cover") and nslept() == n0)
out.close()
p.terminate()
p.wait(5)

# 3. Cover on + lock=pattern: cover wake does NOT bypass Pattern lock
open(f"{tmp}/sec/unlock-pattern", "w").write("abc123 " + hashlib.sha256(b"abc123:0367").hexdigest() + "\n")
open(f"{home}/config/startup.conf", "w").write("lock=pattern\ncover=on\n")
open(log, "w").close()
p, out = run("apps")
time.sleep(1.8)
line(out, "power 1 0 0 0", 0.6)
line(out, "wakesrc 6 0 0 0", 0.1)
line(out, "power 0 0 0 0", 0.8)
check("Cover on (lock=pattern), cover wake: Pattern lock stays active",
      logged("armed for the wake") and not logged("lock: unlocked"))
out.close()
p.terminate()
p.wait(5)

# 4. Cover off: unexpected cover wake goes straight back to sleep; power-button wake stays awake
os.remove(f"{tmp}/sec/unlock-pattern")
open(f"{home}/config/startup.conf", "w").write("lock=none\ncover=off\n")
open(log, "w").close()
n0 = nslept()
p, out = run("apps")
time.sleep(1.8)
line(out, "power 1 0 0 0", 0.6)
line(out, "wakesrc 6 0 0 0", 0.1)
line(out, "power 0 0 0 0", 1.0)
check("No cover, a wake by the cover: back to sleep at once",
      logged("Settings › Display says No cover: back to sleep") and nslept() == n0 + 1)
line(out, "power 1 0 0 0", 0.6)
line(out, "wakesrc 1 0 0 0", 0.1)
line(out, "power 0 0 0 0", 1.0)
check("No cover, a wake by the power button: stays awake", nslept() == n0 + 1)
out.close()
p.terminate()
p.wait(5)

if not all(ok):
    print(open(log).read()[-2500:])
shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
