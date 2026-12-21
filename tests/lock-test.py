#!/usr/bin/env python3
"""lock-test.py — wake lock & Settings › Unlock (cyberslate/src/shell/lockscreen.c) on the Mac host (1680x1264@300).

  python3 -I tests/lock-test.py [BUILD_DIR/cyberslate-host]     (default .build/cyberslate/cyberslate-host)

Verifies:
  1. Default wake behavior (unset lock= or legacy lock=slide in startup.conf) with CYBERSLATE_LOCK=1 wakes straight
     into Apps with no swipe-to-unlock screen (L_NONE).
  2. Pattern lock (lock=pattern, stored 0-3-6-7): starts locked, blocks top-right Control Center swipe and top-edge
     Home swipe, rejects wrong pattern and 2-dot stroke, re-sleeps after 10 s idle on untouched wake, power button press
     over lock sleeps immediately without opening menu, and 0 -> 6 -> 7 (passing over middle dot 3) unlocks.
  3. Settings › Unlock (landscape 2-column picker: None, Pattern, PIN): tapping Pattern and drawing 0-1-2-5 twice saves
     salted SHA-256 hash and sets lock=pattern; tapping None asks for current pattern (wrong pattern keeps it; right
     pattern deletes hash and sets lock=none); any leftover pattern file under lock=none is deleted when Unlock opens.
"""
import hashlib, os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import drive

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
tmp = tempfile.mkdtemp(prefix="lock-test-")
home = f"{tmp}/home"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True)
os.makedirs(f"{tmp}/sec", exist_ok=True)
fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
SCALE = 1680.0 / 1024.0
env = dict(
    os.environ,
    CYBERSLATE_HOME=home,
    CYBERSLATE_DIR=drive.cs_dir(root),
    CYBERSLATE_SECRETS=f"{tmp}/sec",
    CYBERSLATE_STORAGE_TEST="1",
    CYBERSLATE_LOG=log,
    CYBERSLATE_INPUT=fifo,
    CYBERSLATE_SCREEN="1680x1264@300",
    CYBERSLATE_LOCK="1",
    CYBERSLATE_PAUSE_SLEEP_CMD=f"echo pressed >> {tmp}/slept",
)
cs, ok = [99990000000], []


def check(name, good, detail=""):
    ok.append(bool(good))
    print(f"{'ok  ' if good else 'FAIL'} {name}" + ("" if good or not detail else f"   [{detail}]"))


def logged(s):
    return os.path.exists(log) and s in open(log).read()


def send(out, what, x, y=0):
    cs[0] += 5
    out.write(f"{cs[0]} {what} {round(x * SCALE)} {round(y * SCALE)} 0 0\n")
    out.flush()
    time.sleep(0.08)


def drag(out, *pts):
    send(out, "down", *pts[0])
    for q in pts[1:-1]:
        send(out, "move", *q)
    send(out, "up", *pts[-1])
    time.sleep(0.45)


# 1. Retired Slide lock: unset lock= and legacy lock=slide both resolve to L_NONE (no lock on wake)
for conf_body, label in (("start=apps\n", "default (unset lock=)"), ("start=apps\nlock=slide\n", "legacy lock=slide")):
    open(f"{home}/config/startup.conf", "w").write(conf_body)
    open(log, "w").close()
    if os.path.exists(fifo):
        os.remove(fifo)
    os.mkfifo(fifo)
    p = subprocess.Popen([host, "apps"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    out = open(fifo, "w")
    time.sleep(1.6)
    check(f"{label}: wakes straight to Apps (no swipe lock)", not logged("started locked") and logged("open apps"))
    out.close()
    p.terminate()
    p.wait()

# 2. Pattern lock (lock=pattern, stored 0-3-6-7): full lock lifecycle, idle re-sleep, powerkey over lock, and unlock
open(f"{home}/config/startup.conf", "w").write("start=apps\nlock=pattern\n")
open(f"{tmp}/sec/unlock-pattern", "w").write("abc123 " + hashlib.sha256(b"abc123:0367").hexdigest() + "\n")
open(log, "w").close()
os.remove(fifo)
os.mkfifo(fifo)
p = subprocess.Popen([host, "apps"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out = open(fifo, "w")
# On 1024x758 landscape: PLATE_Y = 186, GRID_GAP = 126 -> grid_cy = 186 + 80 + 126 + 40 = 432
GX, GY = (386, 512, 638), (306, 432, 558)


def dots(*ds):
    drag(out, *[(GX[d % 3], GY[d // 3]) for d in ds])


time.sleep(1.8)
check("pattern: started locked", logged("started locked"))
drag(out, (920, 10), (920, 100), (920, 250))
check("a swipe down from top right: no Control Center", not logged("panel opened"))
drag(out, (512, 20), (512, 200), (512, 380))
check("a swipe down from top edge: stays locked", not logged("lock: unlocked") and not logged("home: a swipe down"))
dots(0, 1, 2, 5)
check("pattern: wrong pattern stays locked", not logged("lock: unlocked") and logged("a wrong pattern"))
dots(0, 1)
check("pattern: 2 dots stays locked", not logged("lock: unlocked"))
dots(0, 6, 7)
check("pattern: 0 -> 6 -> 7 (passing over 3) unlocks", logged("lock: unlocked"))

# Arm again on sleep (power 1), then wake untouched -> re-sleeps in 10 s
cs[0] += 10
out.write(f"{cs[0]} power 1 0 0 0\n")
out.flush()
time.sleep(0.6)
check("sleep (power 1): armed again", logged("armed for the wake"))
cs[0] += 10
out.write(f"{cs[0]} power 0 0 0 0\n")
out.flush()
time.sleep(12)
check("a wake left alone: back to sleep in 10 s", os.path.exists(f"{tmp}/slept"))

# Power button press over lock: wake's own press ignored; subsequent press sleeps immediately without menu
cs[0] += 20
out.write(f"{cs[0]} power 1 0 0 0\n")
out.flush()
time.sleep(0.5)
out.write(f"{cs[0] + 5} power 0 0 0 0\n")
out.flush()
time.sleep(0.3)
out.write(f"{cs[0] + 10} powerkey 1 0 0 0\n")
out.flush()
time.sleep(0.5)
check("the press that woke it: no menu", logged("the press that woke it") and not logged("power button: the menu"))
time.sleep(2.4)
n0 = open(f"{tmp}/slept").read().count("pressed")
out.write(f"{cs[0] + 15} powerkey 1 0 0 0\n")
out.flush()
time.sleep(1.0)
check("a press over the lock: sleeps again (no shortcuts)",
      logged("a press over the lock: the Kindle sleeps")
      and not logged("power button: the menu")
      and open(f"{tmp}/slept").read().count("pressed") == n0 + 1)
out.close()
p.terminate()
p.wait()

# 3. Settings › Unlock: 2-column landscape cards (0=None at col 0 row 0, 1=Pattern at col 1 row 0, 2=PIN at col 0 row 1)
os.remove(f"{tmp}/sec/unlock-pattern")
open(f"{home}/config/startup.conf", "w").write("start=apps\nlock=none\n")
open(log, "w").close()
os.remove(fifo)
os.mkfifo(fifo)
env.pop("CYBERSLATE_LOCK", None)
p = subprocess.Popen([host, "unlock"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out = open(fifo, "w")
time.sleep(1.8)
# Tap Pattern card (col 1, row 0: center x=755, y=240)
send(out, "down", 755, 240)
send(out, "up", 755, 240)
time.sleep(0.6)
# On unlock_set_screen (DH=758): HEADER_H(94) + 84 + 44 + 126 + 16 = 364
GY = (238, 364, 490)
dots(0, 1, 2, 5)
dots(0, 1, 2, 5)
time.sleep(0.5)
st = open(f"{tmp}/sec/unlock-pattern").read().split() if os.path.exists(f"{tmp}/sec/unlock-pattern") else ["", ""]
check("Unlock › Pattern, drawn twice: saved",
      len(st) == 2 and hashlib.sha256((st[0] + ":0125").encode()).hexdigest() == st[1])
check("... and lock=pattern", "lock=pattern" in open(f"{home}/config/startup.conf").read())

# Tapping None (col 0, row 0: center x=269, y=240) asks for current pattern first
send(out, "down", 269, 240)
send(out, "up", 269, 240)
time.sleep(0.6)
dots(3, 4, 5, 8)
time.sleep(0.4)
check("Unlock › None, wrong pattern: kept, still Pattern",
      os.path.exists(f"{tmp}/sec/unlock-pattern")
      and "lock=pattern" in open(f"{home}/config/startup.conf").read())
dots(0, 1, 2, 5)
time.sleep(0.5)
check("... right pattern: deleted, lock=none",
      not os.path.exists(f"{tmp}/sec/unlock-pattern")
      and "lock=none" in open(f"{home}/config/startup.conf").read())
out.close()
p.terminate()
p.wait()

# 4. Stale pattern file left while lock=none is cleaned up when Unlock opens
open(f"{tmp}/sec/unlock-pattern", "w").write("abc123 " + hashlib.sha256(b"abc123:0367").hexdigest() + "\n")
os.remove(fifo)
os.mkfifo(fifo)
p = subprocess.Popen([host, "unlock"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out = open(fifo, "w")
time.sleep(1.8)
check("stale pattern file under lock=none: deleted at Unlock", not os.path.exists(f"{tmp}/sec/unlock-pattern"))
out.close()
p.terminate()
p.wait()

shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "FAILED")
sys.exit(0 if all(ok) else 1)
