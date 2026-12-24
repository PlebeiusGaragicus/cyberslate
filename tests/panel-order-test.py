#!/usr/bin/env python3
"""
tests/panel-order-test.py — nothing drawn is left off the panel when screens follow one another fast. The slate's panel
may leave out a refresh that lands on one still being drawn, and the old picture stays there; src/toolkit/ui.c (update)
sends what is free at once and the rest as it comes free (a press's black and white is waited for by none). A stand-in panel (host_fbink.c, CYBERSLATE_HOST_PANEL) says
when each refresh was sent and is done, and every refresh's picture is kept: pasted together, each where it was
sent, they must make the screen as it is at the end.
Usage: python3 -I tests/panel-order-test.py [BUILD_DIR/cyberslate-host]
"""
import os, re, shutil, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
sys.path.insert(0, os.path.join(ROOT, "tests"))
from drive import Slate
BW = (1, 4)   # FBInk's WFM_DU and WFM_A2
ok = []


def check(name, good, detail=""):
    ok.append(bool(good)); print(("ok   " if good else "FAIL ") + name + ("" if good else f"   [{detail}]"))


def pgm(p):
    d = open(p, "rb").read()
    m = re.match(rb"P5\s+(\d+)\s+(\d+)\s+255\s", d)
    return int(m[1]), int(m[2]), d[m.end():]


T = tempfile.mkdtemp(prefix="panel-order-")
try:
    s = Slate("apps", host=HOST, wait=2.0, env={"CYBERSLATE_PAGEKEYS": "1", "CYBERSLATE_HOST_PANEL": f"{T}/sent", "CYBERSLATE_HOST_PANEL_ALL": "1", "CYBERSLATE_DUMP_DIR": T,
                                                "CYBERSLATE_COLOR": "1"})
    opened = []
    try:
        for name in ("Settings", "Journal", "Audio"):   # opened, its pages turned and closed, each before the last is shown
            for _ in range(4):
                if s.sees(name): break
                s.button("left", wait=0.6)
            for _ in range(4):   # (one made before Home is shown is dropped: it is made again)
                s.mark(); s.press(name, 0.45)
                if "open " in s.since(): opened.append(name); break
            for w in ("right", "left", "right"): s.button(w, secs=0.05, wait=0.12)
            s.wait_for(lambda: s.seen().screen != "apps", 3.0)
            for _ in range(8):
                if s.seen().screen == "apps": break
                s.back(0.4)
        for w in ("right", "left", "right", "left"): s.button(w, secs=0.05, wait=0.15)
        time.sleep(2.5)
    finally:
        s.close()
    sent = [[float(v) for v in m] for m in re.findall(r"^([\d.]+) #\d+ wfm (\d+) (\d+)x(\d+)\+(\d+)\+(\d+) onto .*ends in (\d+)", open(f"{T}/sent").read(), re.M)]
    L = [re.match(r"(\d+) (\d+)x(\d+)\+(\d+)\+(\d+) wfm (\d+)", l) for l in open(f"{T}/refreshes.txt").read().splitlines()]
    L = [tuple(int(v) for v in m.groups()) for m in L if m]
    W, H, last = pgm(f"{T}/{L[-1][0]:03d}.pgm")
    panel = bytearray(b"\x80" * (W * H))
    for n, ww, hh, x, y, _ in L:
        _, _, px = pgm(f"{T}/{n:03d}.pgm")
        for r in range(y, min(H, y + hh)): panel[r * W + x:r * W + min(W, x + ww)] = px[r * W + x:r * W + min(W, x + ww)]
    bad = [i for i in range(0, W * H, 7) if panel[i] != last[i]]
    check(f"1. {len(L)} refreshes in quick order, pasted together, are the screen as it ends: nothing was left off",
          len(L) > 12 and len(opened) == 3 and not bad, f"{len(bad)} of {W * H // 7} points differ, the first at {(bad[0] % W, bad[0] // W) if bad else None}")
    pics = [p for p in sent if p[1] not in BW]
    onto = [(b, a) for i, b in enumerate(pics) for a in pics[max(0, i - 30):i]
            if a[0] + a[6] > b[0] and a[4] < b[4] + b[2] and b[4] < a[4] + a[2] and a[5] < b[5] + b[3] and b[5] < a[5] + a[3]]
    check("2. no picture is ever sent onto one still being drawn", len(pics) > 10 and not onto, (len(sent), len(pics), onto[:2]))
finally:
    shutil.rmtree(T, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
