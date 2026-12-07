#!/usr/bin/env python3
"""light-sleep-test.py — the light stays out while the Kindle sleeps, and a wake whose `power 0` never came
(2026-11-17, the user: "it went to sleep again with the front light on"; rossini/src/system/light.c, shell.c).

  python3 -I tools/light-sleep-test.py [BUILD_DIR/rossini-host]     (default .build/rossini/rossini-host)

rossini-host apps in Apps mode (start=apps, lock=none) with faked lipc-get-prop / lipc-set-prop on its PATH (powerd
`active`, every set written to a file). After `power 1` the control center's sun asks for the full light: nothing is
written to flIntensity till `power 0`, then that level is. Then a sleep whose wake is only the `wake` line (X's Expose;
no `power 0`, as 4 of 190 wakes on the Kindle): 1.5 s later the app asks powerd, finds it active and does the wake's
work itself; with powerd still in screenSaver it doesn't. Exit 0: all as expected.
"""
import os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/rossini/rossini-host"
tmp = tempfile.mkdtemp()
home, fake = f"{tmp}/home", f"{tmp}/bin"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True), os.makedirs(fake)
open(f"{home}/config/startup.conf", "w").write("start=apps\nlock=none\n")
sets, state = f"{tmp}/sets", f"{tmp}/state"
open(sets, "w").close(), open(state, "w").write("active\n")
open(f"{fake}/lipc-set-prop", "w").write(f'#!/bin/sh\necho "$@" >> {sets}\n')
open(f"{fake}/lipc-get-prop", "w").write(
    f'#!/bin/sh\nfor a; do p=$a; done\ncase "$p" in state) cat {state} ;; flIntensity) echo 5 ;; flMaxIntensity) echo 24 ;; *) exit 1 ;; esac\n')
os.chmod(f"{fake}/lipc-set-prop", 0o755), os.chmod(f"{fake}/lipc-get-prop", 0o755)
fifo, log = f"{tmp}/in", f"{home}/logs/kapps.txt"
os.mkfifo(fifo)
env = dict(os.environ, PATH=f"{fake}:{os.environ['PATH']}", KAPPS_HOME=home, KAPPS_DIR=__import__("drive").kapps_dir(root),
           ROSSINI_SECRETS=f"{tmp}/sec", KAPPS_STORAGE_TEST="1", KAPPS_LOG=log, KAPPS_INPUT=fifo,
           KAPPS_SCREEN="1072x1448@300", ROSSINI_PAUSE_SLEEP_CMD="true")
p = subprocess.Popen([host, "apps"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out, cs, ok = open(fifo, "w"), [99990000000], []


def line(s, wait=0.6):
    cs[0] += 5
    out.write(f"{cs[0]} {s}\n"), out.flush(), time.sleep(wait)


def tap(x, y):   # design units (758 wide), sent as the panel's pixels
    px, py = round(x * 1072 / 758), round(y * 1072 / 758)
    line(f"down {px} {py} 0 0", 0.08), line(f"up {px} {py} 0 0", 0.7)


def logged(s): return s in open(log).read()
def light_sets(): return [l for l in open(sets).read().splitlines() if "flIntensity" in l]
def check(name, good):
    ok.append(good)
    print(f"{'ok  ' if good else 'FAIL'} {name}")


time.sleep(2)
line("power 1 0 0 0")
check("power 1: staying", logged("power 1: staying"))
n0 = len(light_sets())
tap(690, 44)   # the control center
tap(694, 64)   # its sun: the full light
time.sleep(1)
check("asleep: the sun's level waits for the wake", logged("light: asleep: the level 24 waits for the wake"))
check("asleep: nothing written to flIntensity", len(light_sets()) == n0)
line("power 0 0 0 0", 1.0)
check("power 0: the level set", light_sets()[n0:] == ["com.lab126.powerd flIntensity 24"])

# a wake with no power 0: powerd still asleep (an Expose under the sleep screen), then active
line("power 1 0 0 0")
open(state, "w").write("screenSaver\n")
line("wake", 2.8)
check("a wake line, powerd in screenSaver: still asleep", logged("no power 0, and powerd is screenSaver"))
check("… no wake's work", not logged("power 0 never came"))
open(state, "w").write("active\n")   # (the same sleep: the real wake's line after it)
line("wake", 2.8)
check("a wake line, no power 0, powerd active: the wake's work", logged("power 0 never came") and
      open(log).read().count("power 0: awake") == 2)
line("power 1 0 0 0")
line("power 0 0 0 0", 0.3)
line("wake", 2.8)
check("a wake with its power 0: nothing more", open(log).read().count("power 0 never came") == 1)

out.close()
p.terminate()
try: p.wait(3)
except subprocess.TimeoutExpired: p.kill()
shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
