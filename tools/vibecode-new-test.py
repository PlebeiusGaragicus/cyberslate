#!/usr/bin/env python3
"""
tools/vibecode-new-test.py — Vibe code's new ticket (its own screen since 2026-11-14, tickets #22/#23) on the Mac by real
taps: + in the list, "hi" typed on the keyboard ("Hi": its shift is on at the start), Save: a ticket filed with that text, numbered after the seed's.
Usage: python3 -I tools/vibecode-new-test.py [BUILD_DIR/rossini-host]
"""
import glob, os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/rossini/rossini-host"
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
tmp = tempfile.mkdtemp(); home = f"{tmp}/home"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True)
fifo, log = f"{tmp}/in", f"{home}/logs/kapps.txt"
os.mkfifo(fifo)
env = dict(os.environ, KAPPS_HOME=home, KAPPS_DIR=__import__("drive").kapps_dir(root), ROSSINI_SECRETS=f"{tmp}/sec", KAPPS_STORAGE_TEST="1",
           KAPPS_LOG=log, KAPPS_INPUT=fifo, KAPPS_SCREEN="1072x1448@300")
before = set(glob.glob(f"{home}/vibecode/*.txt"))
p = subprocess.Popen([host, "vibecode"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out, cs = open(fifo, "w"), [99990000000]
def tap(x, y, wait=0.6):
    for what in ("down", "up"):
        cs[0] += 5; out.write(f"{cs[0]} {what} {round(x*1072/758)} {round(y*1072/758)} 0 0\n"); out.flush(); time.sleep(0.08)
    time.sleep(wait)
time.sleep(2)
tap(532, 44, 1.5)                        # + (the list's header)
check("the new ticket's screen", "open vibecode_new" in open(log).read())
tap(452, 772); tap(564, 676)             # h, i (the keyboard's rows: shots' vibecode-new)
tap(510, 44, 1.2)                        # Save
new = set(glob.glob(f"{home}/vibecode/*.txt")) - before
txt = open(new.pop()).read() if len(new) == 1 else ""
check("filed, its text", txt.rstrip().lower().endswith("\nhi") and "number: " in txt)
p.terminate(); p.wait()
print(open(log).read()[-1200:]) if not all(ok) else None
shutil.rmtree(tmp)
print("all as expected" if all(ok) else "NOT as expected")
