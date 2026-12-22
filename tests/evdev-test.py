#!/usr/bin/env python3
"""
tests/evdev-test.py — the touchscreen's own events (src/boot/evdev_input.c, CYBERSLATE_EVDEV=1) on the Mac: 16-byte
Linux struct input_event packets written to the shell's touch fifo (drive.py's Slate, evdev=True), no X11:
  1. A Multi-Touch Protocol B tap on a tile opens the app.
  2. A Protocol B swipe down from the top edge goes Home, to Apps.
  3. A Protocol B swipe sideways turns Apps' pages (to the second, and back).
  4. Two fingers: the second neither takes the first's place nor taps when they lift one after the other.
  5. Dark mode (the Control Center's toggle) is set on the framebuffer directly, on and off; the stream's end ends the
     shell (CYBERSLATE_EVDEV_EOF_EXIT).
  6. A sensor of another size (CYBERSLATE_TOUCH_MAX=4095x4095) turned half round (CYBERSLATE_TOUCH_ROT=2) lands on the
     same tile.
  7. Single-touch Protocol A (BTN_TOUCH + ABS_X/ABS_Y) taps too.
Usage: python3 -I tests/evdev-test.py [BUILD_DIR/cyberslate-host]
"""
import os, struct, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, SCALE, PANEL_W, PANEL_H

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(name, cond, detail=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond or not detail else f"   [{str(detail)[-300:]}]"))

SYN, KEY, ABS = 0x00, 0x01, 0x03
BTN_TOUCH, ABS_X, ABS_Y = 0x14A, 0x00, 0x01
SLOT, MT_X, MT_Y, TRACKING_ID = 0x2F, 0x35, 0x36, 0x39
STATUS = 9003                                  # the header's status slot (ui.h's HOT_HEADER_EXTRA), which has no words
OY = (PANEL_H - 758 * SCALE) / 2               # the margin above the design on the panel (draw.c's OY)


def send(s, *events):
    """one report: those (type, code, value) events and its SYN_REPORT, as the kernel's packets"""
    t = time.time()
    os.write(s._tfd, b"".join(struct.pack("<IIHHi", int(t) & 0xFFFFFFFF, int(t % 1 * 1e6), a, c, v)
                              for a, c, v in events + ((SYN, 0, 0),)))
    time.sleep(0.05)


def panel(x, y): return round(x * SCALE), round(OY + y * SCALE)   # a place of the design, in the panel's pixels


# ---- 1 to 5: Protocol B (drive.py's own touches), two fingers, dark mode, the stream's end
s = Slate("apps", host=host, evdev=True, env={"CYBERSLATE_EVDEV_EOF_EXIT": "1"})
s.mark(); s.press("Books")
check("1. MT Protocol B tap opens Books with zero X11", s.wait_log("apps: open reader", 2.5, since=True), s.since())

s.mark(); s.swipe(250, 20, 250, 320)           # (a swipe down from the top edge, left of the status slot)
check("2. MT Protocol B top-down swipe returns Home to Apps",
      s.wait_log("home: a swipe down from the top edge", 2.5, since=True), s.since())

s.mark(); s.swipe(620, 400, 140, 400)          # (a swipe to the left across Apps: its next page)
s.press("Vibe app")
check("3. MT Protocol B horizontal swipe turns to Page 2 (Vibe code opens)",
      s.wait_log("apps: open vibecoder", 2.5, since=True), s.since())
s.swipe(250, 20, 250, 320)                     # (Home again …
s.swipe(140, 400, 620, 400)                    # … and a swipe to the right: the first page)

bx, by = panel(*s.find("Books"))
mx, my = panel(20, 400)                        # (the blank margin left of the tiles: nothing to tap)
s.mark()
send(s, (ABS, SLOT, 0), (ABS, TRACKING_ID, 501), (ABS, MT_X, mx), (ABS, MT_Y, my))
send(s, (ABS, SLOT, 1), (ABS, TRACKING_ID, 502), (ABS, MT_X, bx), (ABS, MT_Y, by))
send(s, (ABS, SLOT, 0), (ABS, TRACKING_ID, -1))
send(s, (ABS, SLOT, 1), (ABS, TRACKING_ID, -1))
time.sleep(0.5)
check("4. Multi-finger guard ignores secondary finger and emits no phantom tap on staggered release",
      "apps: open" not in s.since(), s.since())

s.mark(); s.press_id(STATUS)                   # (the Control Center)
s.press("Dark mode")
dark_ok = s.wait_log("fb: direct dark mode on", 2.0, since=True)
if dark_ok: s.press("Dark mode")
check("5b. Direct /dev/fb0 dark mode toggles on and off without winmgr/X11",
      dark_ok and s.wait_log("fb: direct dark mode off", 2.0, since=True), s.since())

os.close(s._tfd); s._tfd = None
try: s.p.wait(timeout=4.0); exited = True
except subprocess.TimeoutExpired: exited = False
check("5c. Closing evdev stream exits app cleanly on EOF", exited)
s.close()

# ---- 6: a 4095 x 4095 sensor, turned half round: the place opposite, in the sensor's own units
s = Slate("apps", host=host, evdev=True, env={"CYBERSLATE_TOUCH_MAX": "4095x4095", "CYBERSLATE_TOUCH_ROT": "2"})
bx, by = panel(*s.find("Books"))
rx, ry = round((PANEL_W - 1 - bx) * 4095 / (PANEL_W - 1)), round((PANEL_H - 1 - by) * 4095 / (PANEL_H - 1))
s.mark()
send(s, (ABS, SLOT, 0), (ABS, TRACKING_ID, 101), (ABS, MT_X, rx), (ABS, MT_Y, ry))
send(s, (ABS, SLOT, 0), (ABS, TRACKING_ID, -1))
check("6. 4095x4095 sensor scaling + 180-deg rotation maps accurately to Books",
      s.wait_log("apps: open reader", 2.5, since=True), s.since())
s.close()

# ---- 7: Protocol A
s = Slate("apps", host=host, evdev=True)
bx, by = panel(*s.find("Books"))
s.mark()
send(s, (KEY, BTN_TOUCH, 1), (ABS, ABS_X, bx), (ABS, ABS_Y, by))
send(s, (KEY, BTN_TOUCH, 0))
check("7. Single-touch Protocol A fallback (BTN_TOUCH + ABS_X/Y) opens Books",
      s.wait_log("apps: open reader", 2.5, since=True), s.since())
s.close()

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
