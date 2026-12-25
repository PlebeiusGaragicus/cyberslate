#!/usr/bin/env python3
"""
tests/standby-face-test.py — Python SDK StandbyFace (app.standby_face over os.h StandbyFace):
  1. A Python app calling app.standby_face(draw_fn, look=...) supplies the standby face in place of the system's
     default STANDBY card, without showing Pause/Play in the dock when nothing plays.
  2. Calling app.standby_face(...) again while in standby (e.g. on an app.after() timer tick) repaints the face live.
  3. Calling app.standby_face(None) while in standby reverts to the system's default STANDBY card.
  4. Waking from standby returns cleanly to the app's awake screen.
Usage: python3 -I tests/standby-face-test.py [BUILD_DIR/cyberslate-host]
"""
import json, os, shutil, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT, make_cs_dir

HOST = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []

def check(name, good, why=""):
    ok.append(bool(good))
    print(("ok   " if good else "FAIL ") + name + ("" if good or not why else "   " + str(why)[:400]))

tmp = tempfile.mkdtemp(prefix="sbface-")
try:
    csdir = make_cs_dir(f"{tmp}/dir", skip=("pyapps",))
    os.makedirs(f"{csdir}/pyapps")
    for name in os.listdir(f"{ROOT}/pyapps"):
        os.symlink(f"{ROOT}/pyapps/{name}", f"{csdir}/pyapps/{name}")

    appdir = f"{csdir}/pyapps/pomo"
    os.makedirs(appdir)
    open(f"{appdir}/app.json", "w").write(json.dumps({"name": "Pomo", "what": "Timer test", "tile": 0}))
    open(f"{appdir}/main.py", "w").write("""
from slate import App, Screen, BOLD, SEMI, CENTRE, BLACK, DARK, WHITE, DW, STANDBY_FACE_H, MARGIN, HEADER_H, RD_FAST

class PomoScreen(Screen):
    name = "pomo"
    def __init__(self, a):
        super().__init__(a)
        self.step = 0
        self.running = False

    def enter(self):
        self.running = True
        self.step = 1
        self._push_face()

    def _push_face(self):
        step = self.step
        def draw_sb(d):
            d.text_box(SEMI, 12, MARGIN, 120, DW - 2 * MARGIN, 40, CENTRE, DARK, "POMODORO")
            d.text_box(BOLD, 48, MARGIN, 200, DW - 2 * MARGIN, 140, CENTRE, BLACK, "STEP %d" % step)
            d.text_box(SEMI, 10, MARGIN, STANDBY_FACE_H - 60, DW - 2 * MARGIN, 40, CENTRE, DARK, "FOCUS")
        self.app.standby_face(draw_sb, look=step)

    def _tick(self):
        if not self.running: return
        self.step += 1
        if self.step == 2:
            self._push_face()
            self.app.after(0.8, self._tick)
        elif self.step == 3:
            self.running = False
            self.app.standby_face(None)

    def draw(self, d):
        d.clear(WHITE)
        d.header("Pomo")
        d.text_box(BOLD, 24, MARGIN, HEADER_H + 120, DW - 2 * MARGIN, 80, CENTRE, BLACK, "AWAKE %d" % self.step)
        d.button(10, MARGIN, HEADER_H + 240, 260, 72, "Arm")

    def event(self, e):
        if e.type == "tap" and e.hot == 10:
            self.app.after(0.6, self._tick)
            self.app.redraw(RD_FAST)

app = App("pomo", PomoScreen)
""")

    s = Slate("pomo", host=HOST, powerd="real", evdev=True, env={"CYBERSLATE_DIR": csdir},
              powerd_env={"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000"})
    try:
        check("1. app opens awake with its screen", s.wait_sees("AWAKE 1", 6.0), s.seen().words())
        s.press("Arm", 0.1)
        s.power(wait=0.2)
        check("2. standby shows Python app's custom StandbyFace (no STANDBY card, no bogus Pause/Play)",
              s.wait_sees("POMODORO", 4.0) and s.sees("STEP 1") and s.sees("FOCUS")
              and not s.sees("STANDBY") and not s.sees("Pause") and not s.sees("Play")
              and s.sees("Journal") and s.sees("Scratch"), s.seen().words())
        check("3. live standby_face update from Python timer repaints while in standby",
              s.wait_sees("STEP 2", 4.0) and s.sees("POMODORO"), s.seen().words())
        check("4. standby_face(None) reverts cleanly to the system's STANDBY card",
              s.wait_sees("STANDBY", 4.0) and not s.sees("POMODORO"), s.seen().words())
        s.power(wait=0.2)
        check("5. waking returns to the Python app's awake screen",
              s.wait_sees("AWAKE", 4.0) and not s.sees("STANDBY"), s.seen().words())
    finally:
        s.close()
finally:
    shutil.rmtree(tmp, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
