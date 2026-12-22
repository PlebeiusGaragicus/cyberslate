#!/usr/bin/env python3
"""
tests/bt-pair-test.py — Bluetooth pairing with 4 devices already paired, over stand-in daemons (btd.sock):
  1. 4 paired devices: "+ Pair" is on the PAIRED bar; pressing it starts the search and shows the device found
     ("BLUEBABY") with its own "Pair" button.
  2. That "Pair" sends `pair F8:73:DF:E0:EE:88` to btd and, once bonded and connected, the screen is the PAIRED list
     again: 5 devices, the new one's row drawn, "+ Pair" still there.
Usage: python3 -I tests/bt-pair-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-400:]))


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

s = Slate("bluetooth", host=host, daemons=dict(bt_state=2, bt_paired=paired, bt_found=found, bt_slots=slots))
check("4 paired devices: + Pair button visible at top right", s.sees("PAIRED · 4") and "+ Pair" in s.seen().words(), s.seen().words())

s.press("+ Pair")
check("search started", s.wait_log("bluetooth: searching", 3))
check("BLUEBABY row drawn with 4 paired devices", s.wait_sees("BLUEBABY", 3), s.seen().words())
check("Pair button drawn on BLUEBABY row", "Pair" in s.seen().words(), s.seen().words())

s.press("Pair")                                # (the found device's own: "+ Pair" is Cancel while searching)
check("Pair tapped logs BLUEBABY", s.wait_log("bluetooth: pair BLUEBABY (F8:73:DF:E0:EE:88)", 3))
s.wait_sees("PAIRED · 5", 7)
w = s.seen().words()
check("btd received pair F8:73:DF:E0:EE:88", "pair F8:73:DF:E0:EE:88" in s.md.btd_cmds, s.md.btd_cmds)
check("After pairing: returned to PAIRED with 5th row drawn", "PAIRED · 5" in w and "BLUEBABY" in w, w)
check("After pairing: + Pair button still visible at top right", "+ Pair" in w, w)
s.close()

print("all as expected" if all(ok) else f"{ok.count(False)} FAILED")
sys.exit(0 if all(ok) else 1)
