#!/usr/bin/env python3
"""
tests/bt-pair-test.py — Bluetooth pairing flow with 4+ already-paired devices via MockDaemons (btd.sock):
  1. 4 paired devices + "+ Pair" opens PK_CHOOSE with both "Headphones or speaker" and "Keyboard" on-screen.
  2. Tapping "Headphones or speaker" hides PAIRED DEVICES and shows discovered device ("BLUEBABY") with a tappable
     "Pair" button while scanning.
  3. Tapping "Pair" sends `pair F8:73:DF:E0:EE:88` to btd, shows pairing progress, and returns cleanly to
     PAIRED DEVICES once bonded & connected (5 paired devices fitting above "+ Pair").
Usage: python3 -I tests/bt-pair-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, png_rows, SCALE
from mock_daemons import MockDaemons

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
tmp = tempfile.mkdtemp(prefix="btpair-")
ok = []
def check(n, g):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n)


def dark_pixels(path, x, y, w, h):
    """count dark pixels inside design-unit rect (x, y, w, h)"""
    rows = png_rows(path)
    b = len(rows[0]) // 1072
    x0, x1 = int(x * SCALE), int((x + w) * SCALE)
    y0, y1 = int(y * SCALE), int((y + h) * SCALE)
    n = 0
    for r in rows[y0:y1]:
        for px in range(x0, x1):
            if r[px * b] < 180:
                n += 1
    return n


paired = [
    {"addr": "C0:86:B3:BA:B8:1D", "name": "OpenMove by Shokz", "conn": 0, "slot": 0, "cod": 0x240404, "hid": 0},
    {"addr": "34:88:5D:BF:EC:B8", "name": "Keys-To-Go", "conn": 0, "slot": 0, "cod": 0x002540, "hid": 1},
    {"addr": "CC:BF:0C:2F:18:CB", "name": "Insignia NS-BTSTG", "conn": 0, "slot": 0, "cod": 0x240404, "hid": 0},
    {"addr": "B8:84:11:08:47:8A", "name": "OpenRun by Shokz", "conn": 1, "slot": 1, "cod": 0x240404, "hid": 0},
]
found = [
    {"addr": "F8:73:DF:E0:EE:88", "name": "BLUEBABY", "rssi": -50, "cod": 0x240404},
]
slots = [
    {"addr": "B8:84:11:08:47:8A", "conn": 1, "a2dp": 1, "hfp": 1, "vol": 80, "batt": 90, "chg": 0, "pin": "-", "name": "OpenRun by Shokz"},
]

with MockDaemons(f"{tmp}/s", bt_state=2, bt_paired=paired, bt_found=found, bt_slots=slots) as md:
    s = Slate("bluetooth", host=host, env=md.env(), wait=2.0)
    s.shot(f"{tmp}/01-paired4.png", wait=0.3)

    # 1. With 4 paired devices, "+ Pair" sits at the top right of the PAIRED bar: x=560..728, y=232..284.
    check("4 paired devices: + Pair button visible at top right", dark_pixels(f"{tmp}/01-paired4.png", 560, 232, 168, 52) > 400)
    s.tap(644, 258, wait=0.5)
    s.shot(f"{tmp}/02-choose.png", wait=0.2)

    # 2. PK_CHOOSE starts at SEC_Y=228 -> y=296; "Headphones or speaker" at 358..440, "Keyboard" at 454..536.
    check("PK_CHOOSE: Headphones or speaker button visible", dark_pixels(f"{tmp}/02-choose.png", 30, 358, 698, 82) > 1000)
    check("PK_CHOOSE: Keyboard button visible on screen", dark_pixels(f"{tmp}/02-choose.png", 30, 454, 698, 82) > 1000)

    # 3. Tap "Headphones or speaker" -> PK_AUDIO searching, BLUEBABY appears at y = 404..496, Pair button at x=544..728, y=422..478.
    s.tap(379, 399, wait=1.5)
    s.shot(f"{tmp}/03-found.png", wait=0.2)
    check("PK_AUDIO: search started", s.logged("bluetooth: searching"))
    check("PK_AUDIO: BLUEBABY row drawn with 4 paired devices", dark_pixels(f"{tmp}/03-found.png", 30, 404, 480, 92) > 400)
    check("PK_AUDIO: Pair button drawn on BLUEBABY row", dark_pixels(f"{tmp}/03-found.png", 544, 422, 184, 56) > 1500)

    # 4. Tap "Pair" on BLUEBABY -> sends `pair F8:73:DF:E0:EE:88` to btd, returns to PAIRED · 5.
    s.tap(636, 450, wait=0.5)
    check("PK_AUDIO: Pair tapped logs BLUEBABY", s.logged("bluetooth: pair BLUEBABY (F8:73:DF:E0:EE:88)"))
    for _ in range(16):
        s.wait(0.4)
        s.shot(f"{tmp}/05-paired5.png", wait=0.1)
        if dark_pixels(f"{tmp}/05-paired5.png", 30, 664, 480, 92) > 400:
            break
    check("btd received pair F8:73:DF:E0:EE:88", "pair F8:73:DF:E0:EE:88" in md.btd_cmds)
    check("After pairing: returned to PAIRED with 5th row drawn", dark_pixels(f"{tmp}/05-paired5.png", 30, 664, 480, 92) > 400)
    check("After pairing: + Pair button still visible at top right", dark_pixels(f"{tmp}/05-paired5.png", 560, 232, 168, 52) > 400)

    s.close()

shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else f"{ok.count(False)} FAILED")
sys.exit(0 if all(ok) else 1)
