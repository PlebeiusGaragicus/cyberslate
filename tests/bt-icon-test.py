#!/usr/bin/env python3
"""
tests/bt-icon-test.py — the header's Bluetooth rune follows what is connected, at once (status.c's slot),
on the Mac: cyberslate-host with btfd's events sent as the radio watcher sends them (`radio 400|401|402`) and the headset's
as our own stack's watcher does (`headset 1`, CYBERSLATE_HEADSET standing in for its state file).
  on → connected → on: the rune's two dots come and go within half a second, nothing else touched (Apps, a Python app);
  a headset our stack has for calls while btfd says "on" (it ended the music's link, its 20-minute power save): the
  dots stay; Bluetooth off: gone.
Usage: python3 -I tests/bt-icon-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, png_rows, SCALE
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
tmp = tempfile.mkdtemp(prefix="bticon-")
ok = []
def check(n, g): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n)
open(f"{tmp}/poll.sh", "w").write("echo s=1\n")   # (btfd asked: on, nothing connected, no list)

def slot(s, name):
    """the header's slot (its box at the right of the header) as the screen has it now"""
    p = f"{tmp}/{name}.png"
    s.shot(p, wait=0.1)
    rows = png_rows(p)
    b = len(rows[0]) // 1072
    return [r[int((758 - 190) * SCALE) * b:] for r in rows[:int(92 * SCALE)]]
def differ(a, b): return sum(1 for r1, r2 in zip(a, b) for i in range(len(r1)) if r1[i] != r2[i])
def tell(s, line, wait=0.5): s._line(line + " 0 0 0"); s.wait(wait)

for app in ("apps", "journal"):
    s = Slate(app, host=host, env={"BT_POLL": f"sh {tmp}/poll.sh"}, wait=3.0)
    tell(s, "radio 401", 1.5)
    on = slot(s, f"{app}-on")
    tell(s, "radio 402")
    conn = slot(s, f"{app}-connected")
    n = differ(on, conn)
    check(f"{app}: btfd says connected: the rune's dots within half a second ({n} pixels)", 20 < n < 600)
    check("… and it is said in the log", s.logged("bluetooth: btfd says connected (it was 1)"))
    tell(s, "radio 401")
    check("… on again: the dots go", differ(slot(s, f"{app}-on2"), on) == 0)
    s.close()

s = Slate("apps", host=host, env={"BT_POLL": f"sh {tmp}/poll.sh", "CYBERSLATE_HEADSET": "60 80 1 6"}, wait=3.0)
tell(s, "radio 402", 1.5)
conn = slot(s, "hs-connected")
tell(s, "radio 401")
check("a headset here for calls, btfd says on (the music's link ended): the dots stay", differ(slot(s, "hs-on"), conn) == 0)
tell(s, "headset 1")
check("… and after an event of the headset's", differ(slot(s, "hs-on2"), conn) == 0)
tell(s, "radio 400")
off = slot(s, "hs-off")
check("Bluetooth off: the dots go with it", differ(off, conn) > 20)
tell(s, "radio 401")
check("… on again, the headset back: the dots", differ(slot(s, "hs-on3"), conn) == 0)
s.close()
print("all as expected" if all(ok) else f"{ok.count(False)} FAILED")
sys.exit(0 if all(ok) else 1)
