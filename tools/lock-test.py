#!/usr/bin/env python3
"""lock-test.py — slide to unlock (rossini/src/system/lockscreen.c) driven on the Mac by scripted touches (2026-11-12).

  python3 -I tools/lock-test.py [BUILD_DIR/rossini-host]     (default .build/rossini/rossini-host)

rossini-host apps starts locked (ROSSINI_LOCK=1) in a copy of tools/shots-seed, in Apps mode. A tap, a short slide, a
vertical swipe, a swipe up from the bottom edge (Home on other screens) and a slide that doesn't start on the knob must
leave it locked; a full slide unlocks. Then power 1 arms
it again, and a wake left untouched asks for sleep after 10 s (ROSSINI_PAUSE_SLEEP_CMD: a file here, not powerd); the
power button's press over the lock sleeps it again (no shortcuts there).
Then the pattern (lock=pattern, a stored 0-3-6-7: the left column, then the bottom's middle): a wrong pattern and a
2-dot one stay locked; 0 → 6 → 7 unlocks (the middle dot 3, passed over, is taken as Android does). Last, Utilities ›
Unlock: Pattern with none stored opens the setting; 0-1-2-5 drawn twice is saved (its hash checked) and lock=pattern;
then Slide asks for the pattern (a wrong one keeps it; the right one deletes it, lock=slide), and a pattern file left
under lock=slide is deleted when Unlock opens (2026-11-13).
Touches go in as the panel's pixels (KAPPS_INPUT lines "CS down|move|up X Y 0 0"). Exit 0: all as expected.
"""
import hashlib, os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/rossini/rossini-host"
tmp = tempfile.mkdtemp()
home = f"{tmp}/home"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True)
open(f"{home}/config/startup.conf", "w").write("start=apps\n")
fifo, log = f"{tmp}/in", f"{home}/logs/kapps.txt"
os.mkfifo(fifo)
env = dict(os.environ, KAPPS_HOME=home, KAPPS_DIR=__import__("drive").kapps_dir(root), ROSSINI_SECRETS=f"{tmp}/sec", KAPPS_STORAGE_TEST="1",
           KAPPS_LOG=log, KAPPS_INPUT=fifo, KAPPS_SCREEN="1072x1448@300", ROSSINI_LOCK="1",
           ROSSINI_PAUSE_SLEEP_CMD=f"echo pressed >> {tmp}/slept")
p = subprocess.Popen([host, "apps"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out, cs, ok = open(fifo, "w"), [99990000000], []


def send(what, x, y=0):   # X, Y in design units (758 wide), sent as the panel's pixels
    cs[0] += 5
    out.write(f"{cs[0]} {what} {round(x * 1072 / 758)} {round(y * 1072 / 758)} 0 0\n")
    out.flush()
    time.sleep(0.08)


def drag(*pts):
    send("down", *pts[0])
    for q in pts[1:-1]:
        send("move", *q)
    send("up", *pts[-1])
    time.sleep(0.4)


def logged(s):
    return s in open(log).read()


def check(name, good):
    ok.append(good)
    print(f"{'ok  ' if good else 'FAIL'} {name}")


time.sleep(2)
check("started locked", logged("started locked"))
drag((700, 10), (700, 100), (700, 250));                check("a swipe down from the top right: no panel", not logged("panel opened"))
drag((400, 872), (400, 872));                           check("a tap on the track: locked", not logged("lock: unlocked"))
drag((114, 872), (200, 872), (300, 872));               check("a short slide: locked", not logged("lock: unlocked"))
drag((114, 872), (114, 700), (114, 500));               check("a vertical swipe: locked", not logged("lock: unlocked"))
drag((379, 1015), (379, 600), (379, 120));              check("a full swipe up from the bottom edge (Home elsewhere): locked", not logged("lock: unlocked") and not logged("home: a swipe up"))
drag((600, 872), (700, 872), (740, 872));               check("a slide not from the knob: locked", not logged("lock: unlocked"))
drag((114, 872), (250, 872), (400, 872), (550, 872), (660, 872)); check("a full slide: unlocked", logged("lock: unlocked"))
out.write(f"{cs[0] + 5} power 1 0 0 0\n"), out.flush(), time.sleep(0.6)
check("sleep (power 1): armed again", logged("armed for the wake"))
out.write(f"{cs[0] + 10} power 0 0 0 0\n"), out.flush(), time.sleep(12)
check("a wake left alone: back to sleep in 10 s", os.path.exists(f"{tmp}/slept"))
# the power button, ours all the time (powermenu.c, 2026-11-16): the wake's own press is no tap; a tap after it is the
# power menu over the lock, without Home and without the control center; a card is chosen, the slide down sleeps
cs[0] += 20
out.write(f"{cs[0]} power 1 0 0 0\n"), out.flush(), time.sleep(0.5)
out.write(f"{cs[0] + 5} power 0 0 0 0\n"), out.flush(), time.sleep(0.3)
out.write(f"{cs[0] + 10} powerkey 1 0 0 0\n"), out.flush(), time.sleep(0.5)
check("the press that woke it: no menu", logged("the press that woke it") and not logged("power button: the menu"))
time.sleep(2.4)
n0 = open(f"{tmp}/slept").read().count("pressed")
out.write(f"{cs[0] + 15} powerkey 1 0 0 0\n"), out.flush(), time.sleep(1.0)
check("a press over the lock: the Kindle sleeps again (no shortcuts)", logged("a press over the lock: the Kindle sleeps")
      and not logged("power button: the menu") and open(f"{tmp}/slept").read().count("pressed") == n0 + 1)
unl = open(log).read().count("lock: unlocked")
drag((114, 872), (250, 872), (400, 872), (550, 872), (660, 872))
check("… the lock on top again (a slide unlocks it)", open(log).read().count("lock: unlocked") > unl)
p.terminate(), p.wait()

# the pattern: a second run, lock=pattern, 0-3-6-7 stored as the app stores it (SALT SHA256(SALT:0367))
open(f"{home}/config/startup.conf", "w").write("start=apps\nlock=pattern\n")
os.makedirs(f"{tmp}/sec", exist_ok=True)
open(f"{tmp}/sec/unlock-pattern", "w").write("abc123 " + hashlib.sha256(b"abc123:0367").hexdigest() + "\n")
open(log, "w").close()
os.remove(fifo), os.mkfifo(fifo)
p = subprocess.Popen([host, "apps"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out = open(fifo, "w")
GX, GY = (214, 379, 544), (420, 585, 750)   # (lockscreen.c: the dots' centres, design units)
def dots(*ds):
    drag(*[(GX[d % 3], GY[d // 3]) for d in ds])
time.sleep(2)
dots(0, 1, 2, 5);  check("pattern: a wrong one: locked", not logged("lock: unlocked") and logged("a wrong pattern"))
dots(0, 1);        check("pattern: 2 dots: locked", not logged("lock: unlocked"))
dots(0, 6, 7);     check("pattern: 0 → 6 → 7 (3 passed over): unlocked", logged("lock: unlocked"))
p.terminate(), p.wait()

# setting one: Utilities › Unlock, no pattern stored, lock=slide
os.remove(f"{tmp}/sec/unlock-pattern")
open(f"{home}/config/startup.conf", "w").write("start=apps\nlock=slide\n")
os.remove(fifo), os.mkfifo(fifo)
env.pop("ROSSINI_LOCK", None)
p = subprocess.Popen([host, "unlock"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out = open(fifo, "w")
time.sleep(2)
send("down", 379, 600), send("up", 379, 600)   # (the Pattern card: CARD_Y + 2 × (150 + 18) …)
time.sleep(0.6)
GY = (328, 493, 658)   # (the setting's grid: HEADER_H + 140 + 60 + 165 + 40 = 493 in the middle)
dots(0, 1, 2, 5)
dots(0, 1, 2, 5)
time.sleep(0.5)
st = open(f"{tmp}/sec/unlock-pattern").read().split() if os.path.exists(f"{tmp}/sec/unlock-pattern") else ["", ""]
check("Unlock › Pattern, drawn twice: saved", len(st) == 2 and hashlib.sha256((st[0] + ":0125").encode()).hexdigest() == st[1])
check("… and lock=pattern", "lock=pattern" in open(f"{home}/config/startup.conf").read())
# leaving Pattern (2026-11-13): Slide asks for the pattern; a wrong one keeps it, the right one deletes it
send("down", 379, 432), send("up", 379, 432)   # (the Slide card: one card up)
time.sleep(0.6)
dots(3, 4, 5, 8)
time.sleep(0.4)
check("Unlock › Slide, a wrong pattern: kept, still Pattern", os.path.exists(f"{tmp}/sec/unlock-pattern")
      and "lock=pattern" in open(f"{home}/config/startup.conf").read())
dots(0, 1, 2, 5)
time.sleep(0.4)
check("… the right one: deleted, lock=slide", not os.path.exists(f"{tmp}/sec/unlock-pattern")
      and "lock=slide" in open(f"{home}/config/startup.conf").read())
p.terminate(), p.wait()

# a pattern left behind while Pattern is off: deleted when Unlock opens
open(f"{tmp}/sec/unlock-pattern", "w").write("abc123 " + hashlib.sha256(b"abc123:0367").hexdigest() + "\n")
os.remove(fifo), os.mkfifo(fifo)
p = subprocess.Popen([host, "unlock"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out = open(fifo, "w")
time.sleep(2)
check("a pattern kept under lock=slide: deleted at Unlock", not os.path.exists(f"{tmp}/sec/unlock-pattern"))
p.terminate(), p.wait()
shutil.rmtree(tmp)
print("all as expected" if all(ok) else "FAILED")
sys.exit(0 if all(ok) else 1)
