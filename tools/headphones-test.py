#!/usr/bin/env python3
"""
tools/headphones-test.py — the headphones' Play (2026-11-13), on the Mac: rossini-host apps, started locked, with a
last played (a seed episode); a Play while locked does nothing, Next does nothing, Play after the unlock opens Podcasts
with the episode in the player. Usage: python3 -I tools/headphones-test.py [BUILD_DIR/rossini-host]
"""
import os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/rossini/rossini-host"
tmp = tempfile.mkdtemp(); home = f"{tmp}/home"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True)
open(f"{home}/config/startup.conf", "w").write("start=apps\n")
open(f"{home}/config/lastplay", "w").write("podcasts\ta077d29a85bb69e5\tThe North Wall\tMosses\t\n")
fifo, log = f"{tmp}/in", f"{home}/logs/kapps.txt"
os.mkfifo(fifo)
env = dict(os.environ, KAPPS_HOME=home, KAPPS_DIR=__import__("drive").kapps_dir(root), ROSSINI_SECRETS=f"{tmp}/sec", KAPPS_STORAGE_TEST="1",
           KAPPS_LOG=log, KAPPS_INPUT=fifo, KAPPS_SCREEN="1072x1448@300", ROSSINI_LOCK="1",
           PODCASTS_DIR=f"{home}/media/podcasts", AUDIOBOOKS_DIR=f"{home}/media/audiobooks", ROSSINI_PAUSE_SLEEP_CMD="true")
p = subprocess.Popen([host, "apps"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out, cs = open(fifo, "w"), [99990000000]
def send(what, x=0, y=0):
    cs[0] += 5; out.write(f"{cs[0]} {what} {round(x*1072/758)} {round(y*1072/758)} 0 0\n"); out.flush(); time.sleep(0.08)
def logged(s): return s in open(log).read()
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
time.sleep(2)
send("hpbutton", 0); time.sleep(0.5)
check("locked: the headphones' Play does nothing", logged("the lock is up: nothing"))
for q in [(114, 872), (250, 872), (400, 872), (550, 872)]: send("down" if q[0] == 114 else "move", *q)
send("up", 660, 872); time.sleep(0.6)
check("unlocked", logged("lock: unlocked"))
send("hpbutton", 3); time.sleep(0.4)
check("Next: nothing", not logged("the headphones' Play): podcasts"))
send("hpbutton", 0); time.sleep(1.5)
check("Play: the last played opened", logged("the last played (the headphones' Play): podcasts a077d29a85bb69e5"))
check("… Podcasts open, the episode in the player", logged("open podcasts") and logged("open audiobook"))
p.terminate(); p.wait()

print("all as expected" if all(ok) else "NOT as expected")
