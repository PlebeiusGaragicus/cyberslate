#!/usr/bin/env python3
"""
tools/eyeball-test.py — Eyeball (rossini/pyapps/eyeball, Python since 2026-11-29) by real touches on the Mac: Start
draws a puzzle, a drag moves the square through the layer (rossini's drag frames: the app hears their times), the
lift flashes once, Done scores it, Next goes on, a whole game of 21 ends in the results with the best kept.
Usage: python3 -I tools/eyeball-test.py [BUILD_DIR/rossini-host]
"""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + why))
def pylog(s):
    try: return open(f"{s.home}/logs/pyapp-eyeball.txt", errors="replace").read()
    except OSError: return ""

START, MAIN = (379, 919), (379, 954)   # Start (above the footer note), then Done / Next / Results / Play again
s = Slate("eyeball", host=host, wait=2.5)
check("opens (its first frame)", s.logged("pyapp eyeball: first frame"), s.logtext()[-300:])
s.tap(*START, wait=1.0)
check("Start: turn 1, a parallelogram", "turn 1: Parallelogram" in pylog(s), pylog(s)[-300:])
s.swipe(200, 400, 420, 560, wait=1.5, steps=16)
log = pylog(s)
check("a drag: the square moved, its frames timed", re.search(r"drag: \d+ frames", log) is not None, log[-400:])
s.tap(*MAIN, wait=1.0)
check("Done: the error scored", re.search(r"turn 1: Parallelogram error [\d.]+ px", pylog(s)) is not None, pylog(s)[-300:])
for i in range(20):   # Next, Done … to the last (a new puzzle flashes: taps paced past it)
    s.tap(*MAIN, wait=1.2)
    s.tap(*MAIN, wait=0.6)
s.tap(*MAIN, wait=1.5)   # Results
log = pylog(s)
check("21 turns, then the results", "turn 21: Convergence error" in log and "game over: average" in log, log[-400:])
check("the best kept", os.path.exists(f"{s.home}/eyeball/best"))
check("no crash", "CRASH" not in log and not s.logged("STOPPED"), log[-400:])
s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
