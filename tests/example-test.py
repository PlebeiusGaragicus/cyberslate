#!/usr/bin/env python3
"""
tests/example-test.py — the example app (cyberslate/src/apps/example/app_example.c, docs/writing-an-app.md) by real taps
on the Mac: + counts and saves, its Settings page changes the step, Reset needs two taps (one, then a tap elsewhere,
resets nothing), a command's answer arrives off the loop. Also the pattern for a new app's own test: tests/drive.py's
Slate. Usage: python3 -I tests/example-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate
host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
def conf(s):
    try: return dict(l.strip().split("=", 1) for l in open(f"{s.home}/config/example.conf") if "=" in l)
    except OSError: return {}

MINUS, PLUS, CLOCK, RESET = (249, 520), (509, 520), (379, 722), (379, 942)   # app_example.c's ex_draw
s = Slate("example", host=host)
s.tap(*PLUS); s.tap(*PLUS); s.tap(*MINUS)
check("+ + − : 1, saved", conf(s).get("count") == "1")
s.tap(*RESET); s.tap(*RESET)                   # confirm card in upper half; second tap in same spot cancels
check("Reset once, then same spot: nothing reset", conf(s).get("count") == "1" and not s.logged("example: reset"))
s.tap(*RESET); s.tap(519, 502)                 # confirm card's Reset button
check("Reset via confirm card: 0", conf(s).get("count") == "0" and s.logged("example: reset"))
s.tap(*CLOCK, wait=1.5)
s.tap(*PLUS)
check("after the command: still counting", conf(s).get("count") == "1")
s.close()

s = Slate("apps:info:example", host=host)      # its Settings page: "Each tap adds" 1 | 5 | 10
s.tap(379 + 228, 88 + 30 + 150 + 64 + 52 + 32)   # the third choice
check("Settings: the step is 10", conf(s).get("step") == "10")
s.close()
print("all as expected" if all(ok) else "NOT as expected")
