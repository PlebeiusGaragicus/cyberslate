#!/usr/bin/env python3
"""
tests/evdev-test.py — end-to-end host tests for direct framebuffer + evdev touch mode
(src/system/evdev_input.c, CYBERSLATE_EVDEV=1, direct /dev/fb0 dark mode).

Feeds genuine 16-byte ARMv7 Linux struct input_event packets into a live cyberslate-host process
via CYBERSLATE_TOUCH=<fifo> with zero X11 and verifies:
  1. Multi-Touch Protocol B tap on Apps tile opens the app.
  2. Multi-Touch Protocol B top-down Home swipe returns to Apps.
  3. Multi-Touch Protocol B horizontal swipe turns Apps pages (Page 1 -> Page 2 -> Page 1).
  4. Multi-finger guard: a second finger does not hijack coordinates or trigger a phantom tap on release.
  5. Direct dark mode (Control Center Dark/Light toggle under CYBERSLATE_EVDEV=1) calls rb_dark_set directly.
  6. Sensor scaling (CYBERSLATE_TOUCH_MAX=4095x4095) and 180-deg rotation (CYBERSLATE_TOUCH_ROT=2).
  7. Single-touch Protocol A fallback (BTN_TOUCH + ABS_X/ABS_Y).

Usage: python3 -I tests/evdev-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, struct, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import drive

HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
DEV_W, DEV_H = 1072, 1448
DES_W, DES_H = 758.0, 1024.0

EV_SYN, SYN_REPORT = 0x00, 0x00
EV_KEY, BTN_TOUCH = 0x01, 0x14A
EV_ABS = 0x03
ABS_X, ABS_Y = 0x00, 0x01
ABS_MT_SLOT = 0x2F
ABS_MT_POSITION_X = 0x35
ABS_MT_POSITION_Y = 0x36
ABS_MT_TRACKING_ID = 0x39

ok = []


def check(name, cond, detail=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond or not detail else f"   [{detail}]"))


def pack_ev(sec, usec, typ, code, val):
    return struct.pack("<IIHHi", sec, usec, typ, code, val)


def d2p(x, y):
    return round(x * DEV_W / DES_W), round(y * DEV_H / DES_H)


class EvdevSlate:
    def __init__(self, app="apps", env=None, touch_max=(1071, 1447)):
        self.tmp = tempfile.mkdtemp(prefix="evdev-test-")
        self.home = os.path.join(self.tmp, "home")
        shutil.copytree(os.path.join(ROOT, "tools/shots-seed"), self.home)
        os.makedirs(os.path.join(self.home, "logs"), exist_ok=True)
        self.log = os.path.join(self.home, "logs/cyberslate.txt")
        self.fifo = os.path.join(self.tmp, "touch.ev")
        os.mkfifo(self.fifo)
        self.t_ms = 10000
        self.tid = 100
        self.mx, self.my = touch_max

        e = dict(
            os.environ,
            CYBERSLATE_HOME=self.home,
            CYBERSLATE_DIR=drive.cs_dir(ROOT),
            CYBERSLATE_SECRETS=os.path.join(self.tmp, "sec"),
            CYBERSLATE_STORAGE_TEST="1",
            CYBERSLATE_LOG=self.log,
            CYBERSLATE_SCREEN=f"{DEV_W}x{DEV_H}@300",
            CYBERSLATE_EVDEV="1",
            CYBERSLATE_EVDEV_EOF_EXIT="1",
            CYBERSLATE_TOUCH=self.fifo,
        )
        if env:
            e.update(env)
        self.p = subprocess.Popen([HOST, app], env=e, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        # Open write end (blocks until evdev_input_main opens read end)
        self.fd = os.open(self.fifo, os.O_WRONLY)
        self.wait_log("evdev: reading", secs=5.0)
        time.sleep(0.4)

    def logtext(self):
        try:
            return open(self.log, errors="replace").read()
        except OSError:
            return ""

    def wait_log(self, needle, secs=4.0, start=0):
        end = time.time() + secs
        while time.time() < end:
            if needle in self.logtext()[start:]:
                return True
            time.sleep(0.08)
        return needle in self.logtext()[start:]

    def send(self, events):
        buf = bytearray()
        for typ, code, val in events:
            sec, usec = divmod(self.t_ms, 1000)
            buf.extend(pack_ev(sec, usec * 1000, typ, code, val))
        os.write(self.fd, bytes(buf))

    def _raw(self, dx, dy):
        px, py = d2p(dx, dy)
        rx = round(px * self.mx / (DEV_W - 1))
        ry = round(py * self.my / (DEV_H - 1))
        return rx, ry

    def mt_tap(self, dx, dy, hold_s=0.06, wait_s=0.5):
        rx, ry = self._raw(dx, dy)
        self.tid += 1
        self.t_ms += 40
        self.send([
            (EV_ABS, ABS_MT_SLOT, 0),
            (EV_ABS, ABS_MT_TRACKING_ID, self.tid),
            (EV_ABS, ABS_MT_POSITION_X, rx),
            (EV_ABS, ABS_MT_POSITION_Y, ry),
            (EV_SYN, SYN_REPORT, 0),
        ])
        time.sleep(hold_s)
        self.t_ms += int(hold_s * 1000)
        self.send([
            (EV_ABS, ABS_MT_SLOT, 0),
            (EV_ABS, ABS_MT_TRACKING_ID, -1),
            (EV_SYN, SYN_REPORT, 0),
        ])
        time.sleep(wait_s)

    def mt_swipe(self, x0, y0, x1, y1, steps=6, step_s=0.03, wait_s=0.6):
        rx0, ry0 = self._raw(x0, y0)
        rx1, ry1 = self._raw(x1, y1)
        self.tid += 1
        self.t_ms += 40
        self.send([
            (EV_ABS, ABS_MT_SLOT, 0),
            (EV_ABS, ABS_MT_TRACKING_ID, self.tid),
            (EV_ABS, ABS_MT_POSITION_X, rx0),
            (EV_ABS, ABS_MT_POSITION_Y, ry0),
            (EV_SYN, SYN_REPORT, 0),
        ])
        for i in range(1, steps + 1):
            time.sleep(step_s)
            self.t_ms += int(step_s * 1000)
            rx = round(rx0 + (rx1 - rx0) * i / steps)
            ry = round(ry0 + (ry1 - ry0) * i / steps)
            self.send([
                (EV_ABS, ABS_MT_SLOT, 0),
                (EV_ABS, ABS_MT_POSITION_X, rx),
                (EV_ABS, ABS_MT_POSITION_Y, ry),
                (EV_SYN, SYN_REPORT, 0),
            ])
        time.sleep(step_s)
        self.t_ms += int(step_s * 1000)
        self.send([
            (EV_ABS, ABS_MT_SLOT, 0),
            (EV_ABS, ABS_MT_TRACKING_ID, -1),
            (EV_SYN, SYN_REPORT, 0),
        ])
        time.sleep(wait_s)

    def st_tap(self, dx, dy, hold_s=0.06, wait_s=0.5):
        rx, ry = self._raw(dx, dy)
        self.t_ms += 40
        self.send([
            (EV_KEY, BTN_TOUCH, 1),
            (EV_ABS, ABS_X, rx),
            (EV_ABS, ABS_Y, ry),
            (EV_SYN, SYN_REPORT, 0),
        ])
        time.sleep(hold_s)
        self.t_ms += int(hold_s * 1000)
        self.send([
            (EV_KEY, BTN_TOUCH, 0),
            (EV_SYN, SYN_REPORT, 0),
        ])
        time.sleep(wait_s)

    def close(self, expect_eof_exit=False):
        try:
            os.close(self.fd)
        except OSError:
            pass
        if expect_eof_exit:
            try:
                self.p.wait(timeout=4.0)
                exited = True
            except subprocess.TimeoutExpired:
                exited = False
                self.p.terminate()
                self.p.wait(timeout=3.0)
        else:
            exited = False
            self.p.terminate()
            try:
                self.p.wait(timeout=3.0)
            except subprocess.TimeoutExpired:
                self.p.kill()
                self.p.wait()
        shutil.rmtree(self.tmp, ignore_errors=True)
        return exited


# ---- 1–5: MT Protocol B tap, Home swipe, page swipe, multi-finger guard, direct dark mode ----
s = EvdevSlate("apps")

# Row 0 Col 3 = Read Along (4x4 page 1: Agent, Calendar, Journal, Read Along)
n0 = len(s.logtext())
s.mt_tap(641, 148, wait_s=0.7)
check("1. MT Protocol B tap opens Read Along with zero X11",
      s.wait_log("apps: open reader", secs=2.5, start=n0), s.logtext()[n0:][-300:])

# Top-down Home swipe (left of control center slot) returns to Apps
n1 = len(s.logtext())
s.mt_swipe(250, 20, 250, 320, wait_s=0.8)
check("2. MT Protocol B top-down swipe returns Home to Apps",
      s.wait_log("home: a swipe down from the top edge", secs=2.5, start=n1), s.logtext()[n1:][-300:])

# Horizontal swipe left goes to Apps Page 2 (Vibe code is slot 0 = 117, 148)
n2 = len(s.logtext())
s.mt_swipe(620, 500, 140, 500, wait_s=0.7)
s.mt_tap(117, 148, wait_s=0.8)
check("3. MT Protocol B horizontal swipe turns to Page 2 (Vibe code opens)",
      s.wait_log("apps: open vibecoder", secs=2.5, start=n2), s.logtext()[n2:][-300:])

# Return to Apps Page 1
s.mt_swipe(250, 20, 250, 320, wait_s=0.7)
s.mt_swipe(140, 500, 620, 500, wait_s=0.7)

# Multi-finger guard: finger 0 down on blank margin (10, 900), finger 1 down on Read Along (641, 148),
# finger 0 lifts first, then finger 1 lifts -> Read Along MUST NOT open!
n3 = len(s.logtext())
rx0, ry0 = s._raw(10, 900)
rx1, ry1 = s._raw(641, 148)
s.t_ms += 60
s.send([
    (EV_ABS, ABS_MT_SLOT, 0), (EV_ABS, ABS_MT_TRACKING_ID, 501),
    (EV_ABS, ABS_MT_POSITION_X, rx0), (EV_ABS, ABS_MT_POSITION_Y, ry0),
    (EV_SYN, SYN_REPORT, 0),
])
time.sleep(0.05)
s.t_ms += 50
s.send([
    (EV_ABS, ABS_MT_SLOT, 1), (EV_ABS, ABS_MT_TRACKING_ID, 502),
    (EV_ABS, ABS_MT_POSITION_X, rx1), (EV_ABS, ABS_MT_POSITION_Y, ry1),
    (EV_SYN, SYN_REPORT, 0),
])
time.sleep(0.05)
s.t_ms += 50
s.send([
    (EV_ABS, ABS_MT_SLOT, 0), (EV_ABS, ABS_MT_TRACKING_ID, -1),
    (EV_SYN, SYN_REPORT, 0),
])
time.sleep(0.05)
s.t_ms += 50
s.send([
    (EV_ABS, ABS_MT_SLOT, 1), (EV_ABS, ABS_MT_TRACKING_ID, -1),
    (EV_SYN, SYN_REPORT, 0),
])
time.sleep(0.5)
check("4. Multi-finger guard ignores secondary finger and emits no phantom tap on staggered release",
      "apps: open" not in s.logtext()[n3:], s.logtext()[n3:][-300:])

# Direct dark mode toggle: open Control Center (status slot top right) and tap Dark toggle
n4 = len(s.logtext())
s.mt_tap(680, 44, wait_s=0.7)    # opens Control Center panel
# Dark/Light button in status.c: PX=6, PY=6, LIGHT_Y=16, LIGHT_H=96, LB=64 -> center (60, 64)
s.mt_tap(60, 64, wait_s=0.6)
dark_ok = s.wait_log("fb: direct dark mode on", secs=2.0, start=n4)
if dark_ok:
    s.mt_tap(60, 64, wait_s=0.6)
    dark_off = s.wait_log("fb: direct dark mode off", secs=2.0, start=n4)
else:
    dark_off = False
check("5b. Direct /dev/fb0 dark mode toggles on and off without winmgr/X11",
      dark_ok and dark_off, s.logtext()[n4:][-400:])

eof_exited = s.close(expect_eof_exit=True)
check("5c. Closing evdev stream exits app cleanly on EOF", eof_exited)

# ---- 6: Non-1:1 sensor scaling (4095x4095) + 180-deg rotation ----
s2 = EvdevSlate("apps", env={"CYBERSLATE_TOUCH_MAX": "4095x4095", "CYBERSLATE_TOUCH_ROT": "2"}, touch_max=(4095, 4095))
# Under 180-deg rotation, raw point corresponding to (DES_W - 641, DES_H - 148) maps to (641, 148) = Read Along!
n5 = len(s2.logtext())
s2.mt_tap(DES_W - 641, DES_H - 148, wait_s=0.8)
check("6. 4095x4095 sensor scaling + 180-deg rotation maps accurately to Read Along",
      s2.wait_log("apps: open reader", secs=2.5, start=n5), s2.logtext()[n5:][-300:])
s2.close()

# ---- 7: Single-touch Protocol A fallback (BTN_TOUCH + ABS_X/ABS_Y) ----
s3 = EvdevSlate("apps")
n6 = len(s3.logtext())
s3.st_tap(641, 148, wait_s=0.8)
check("7. Single-touch Protocol A fallback (BTN_TOUCH + ABS_X/Y) opens Read Along",
      s3.wait_log("apps: open reader", secs=2.5, start=n6), s3.logtext()[n6:][-300:])
s3.close()

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
