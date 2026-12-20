#!/usr/bin/env python3
"""
tests/bt-icon-test.py — the header's Bluetooth rune follows what is connected, at once (status.c's slot),
on the Mac via MockDaemons (btd.sock) and radio events (`radio 400|401|402`):
  - on -> connected -> on: the rune's two dots come and go within half a second, nothing else touched (Apps & Journal)
  - Bluetooth off -> dots gone
Usage: python3 -I tests/bt-icon-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, png_rows, SCALE
from mock_daemons import MockDaemons

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
tmp = tempfile.mkdtemp(prefix="bticon-")
ok = []
def check(n, g):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n)


def slot(s, name):
    p = f"{tmp}/{name}.png"
    s.shot(p, wait=0.1)
    rows = png_rows(p)
    b = len(rows[0]) // 1072
    return [r[int((758 - 190) * SCALE) * b:] for r in rows[:int(92 * SCALE)]]


def differ(a, b):
    return sum(1 for r1, r2 in zip(a, b) for i in range(len(r1)) if r1[i] != r2[i])


def tell(s, line, wait=0.5):
    s._line(line + " 0 0 0")
    s.wait(wait)


with MockDaemons(f"{tmp}/s", bt_state=1) as md:
    for app in ("apps", "journal"):
        md.bt_state = 1
        md.bt_slots[0]["conn"] = 0
        s = Slate(app, host=host, env=md.env(), wait=2.5)
        tell(s, "radio 401", 1.0)
        on = slot(s, f"{app}-on")
        md.bt_state = 2
        md.bt_slots[0].update(addr="B8:84:11:08:47:8A", conn=1, a2dp=1, name="Shokz")
        tell(s, "radio 402")
        conn = slot(s, f"{app}-connected")
        n = differ(on, conn)
        check(f"{app}: btd says connected: the rune's dots within half a second ({n} pixels)", 20 < n < 600)
        check("… and it is said in the log", s.logged("bluetooth: btd says connected (it was 1)"))
        md.bt_state = 1
        md.bt_slots[0]["conn"] = 0
        tell(s, "radio 401")
        check("… on again: the dots go", differ(slot(s, f"{app}-on2"), on) == 0)
        md.bt_state = 0
        tell(s, "radio 400")
        check("… off: dots stay gone", differ(slot(s, f"{app}-off"), conn) > 20)
        s.close()

shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else f"{ok.count(False)} FAILED")
sys.exit(0 if all(ok) else 1)
