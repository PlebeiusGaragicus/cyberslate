#!/usr/bin/env python3
"""
tests/example-test.py — the example app (cyberslate/src/apps/example/app_example.c, docs/writing-an-app.md) by real
touches on the Mac: + counts and saves, Reset asks first in a card (a tap outside it resets nothing), a command's
answer arrives off the loop, its Settings page changes the step. Also the pattern for a new app's own test:
tests/drive.py's Slate, pressing words and controls, never a place. Usage: python3 -I tests/example-test.py
[BUILD_DIR/cyberslate-host]
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate
host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-300:]))
def conf(s):
    try: return dict(l.strip().split("=", 1) for l in open(f"{s.home}/config/example.conf") if "=" in l)
    except OSError: return {}

LESS, MORE = 1, 2                              # app_example.c's ids for − and +, which have no words
s = Slate("example", host=host)
s.press_id(MORE); s.press_id(MORE); s.press_id(LESS)
check("+ + − : 1, saved, and shown", conf(s).get("count") == "1" and "1" in s.seen().words(), s.seen().words())
at = s.find("Reset")
s.tap(*at)
check("Reset asks first, in a card", s.seen().screen == "confirm" and s.sees("Reset count?"), s.seen().words())
s.tap(*at)                                     # the same place again: outside the card
check("… a tap outside it: nothing reset", conf(s).get("count") == "1" and not s.logged("example: reset") and s.seen().screen == "example")
s.press("Reset"); s.press("Reset", nth=1)      # the card's own Reset, drawn after the screen's
check("… its Reset: 0", conf(s).get("count") == "0" and s.logged("example: reset"), conf(s))
s.press("Ask the clock")
check("a command's answer comes off the loop, and is drawn", s.wait_for(lambda: any(w.count(":") == 2 for w in s.seen().words()), 4), s.seen().words())
s.press_id(MORE)
check("after the command: still counting", conf(s).get("count") == "1")
s.close()

s = Slate("apps:info:example", host=host)      # its Settings page: "Each tap adds" 1 | 5 | 10
s.press("10")
check("Settings: the step is 10", conf(s).get("step") == "10", conf(s))
s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
