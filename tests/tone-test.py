#!/usr/bin/env python3
"""
tests/tone-test.py — the instrument (slate.py's note_on, note, loop, tone_events) and each finger (Screen.fingers), by
scripted touches on the Mac. A test app (written here, in its own CYBERSLATE_DIR) plays a held note per finger
and a loop; a stand-in for cyberslate-tone (CYBERSLATE_TONE_CMD) writes every line it is sent and answers a loop with
"step 2" and a word "nohp" with "out 0":
  1. the screen's warm-up (tone_events) starts the instrument; two fingers each get their own held note, a move glides
     it, an up lets it go; the note lines are what slate.py says they are
  2. a loop's line: its tempo, its steps, a rest; the stand-in's "step 2" comes back to the app; "out 0" as an "err"
  3. off / hush sent with nothing sounding start nothing (the instrument stopped first: the app's ✕ … opened again)
  4. the app's ✕: the instrument stops (the stand-in sees its stdin end)
  5. a screen without fingers on gets no finger events; a bad wave name is the app's own error, never sent
Usage: python3 -I tests/tone-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT, SCALE, PANEL_H

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-600:]))

TMP = tempfile.mkdtemp(prefix="tone-test-")
KD = f"{TMP}/dir"
os.makedirs(f"{KD}/pyapps"); os.makedirs(f"{KD}/vibe/tonetest")
for d in ("fonts", "dict", "skills", "icons"): os.symlink(f"{ROOT}/device/{d}", f"{KD}/{d}")
os.symlink(f"{ROOT}/py", f"{KD}/py")
open(f"{KD}/vibe/tonetest/app.json", "w").write('{"name": "Tone test", "what": "tone-test.py"}\n')
open(f"{KD}/vibe/tonetest/main.py", "w").write('''
import kit
from slate import BLACK, SANS, WHITE, Draw, Ev, log, note_hz, scale_hz

class Home(kit.KitScreen):
    name = "home"
    fingers = True
    swipe_back = False
    def enter(self) -> None:
        self.app.tone_events(self.news)
    def news(self, what, v) -> None:
        log("news", what, v)
    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Tone test")
        d.button(1, 30, 640, 200, 80, "Loop")
        d.button(2, 260, 640, 200, 80, "Plain")
        d.button(3, 490, 640, 200, 80, "Bad")
    def other(self, e: Ev) -> None:
        if e.type == "finger_down" or e.type == "finger_move":
            self.app.note_on(e.finger, 200 + round(e.x), 0.5 + round(e.y) / 4000, "saw")
            log("got", e.type, e.finger, round(e.x), round(e.y))
        elif e.type == "finger_up":
            self.app.note_off(e.finger)
            log("got", e.type, e.finger)
    def tap(self, hot: int, e: Ev) -> None:
        if hot == 1:
            kick = {"hz": 0, "vol": 0.9, "wave": "kick", "ms": 200}
            self.app.loop([[kick, {"hz": note_hz("C3"), "vol": 0.5, "wave": "pluck", "ms": 150}], [],
                           [{"hz": scale_hz("A3", "minor", 3)[2], "vol": 0.4, "wave": "bell", "ms": 300}]], 125)
        elif hot == 2: self.app.push(Plain)
        elif hot == 3:
            try: self.app.note(440, wave="trumpet")
            except ValueError as x: log("refused:", x)

class Plain(kit.KitScreen):
    name = "plain"
    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Plain")
    def other(self, e: Ev) -> None:
        log("plain got", e.type)

class ToneTest(kit.App):
    id = "tonetest"
    home = Home

app = ToneTest()
''')
SENT = f"{TMP}/tone-lines.txt"
FAKE = f"{TMP}/fake-tone"
open(FAKE, "w").write(f'''#!/usr/bin/env python3 -I
import signal, sys
out = open({SENT!r}, "a", buffering=1)
def term(*a):
    out.write("EOF\\n"); sys.exit(0)
signal.signal(signal.SIGTERM, term)
print("ready", flush=True)
for l in sys.stdin:
    out.write(l)
    if l.startswith("loop "): print("step 2", flush=True)
    if l.startswith("note ") and " 999.00 " in l: print("out 0", flush=True)
out.write("EOF\\n")
''')
os.chmod(FAKE, 0o755)


def sent():
    try: return open(SENT).read().splitlines()
    except OSError: return []


def pylog(s):
    try: return open(f"{s.home}/logs/pyapp-tonetest.txt", errors="replace").read()
    except OSError: return ""


OY = (PANEL_H - 758 * SCALE) / 2   # the panel is a little taller than the design: the margin above it (draw.c's OY)
def finger(s, what, n, x, y, wait=0.15):
    """finger N down, moved or up at a place of the design: a touch that has no target, its place is what is checked"""
    s._line(f"finger {what} {n} {round(x * SCALE)} {round(OY + y * SCALE)}")
    time.sleep(wait)


s = Slate("tonetest", host=host, env={"CYBERSLATE_DIR": KD, "CYBERSLATE_TONE_CMD": FAKE}, wait=3.0)
check("1. the app opens", s.logged("pyapp tonetest: first frame"), s.logtext())
s.wait_for(lambda: sent()[:1] == ["warm"], 3)
check("1. the warm-up started the instrument", s.logged("tone: the instrument started") and sent()[:1] == ["warm"], sent())
finger(s, "down", 0, 300, 400)
finger(s, "down", 1, 500, 600)
finger(s, "move", 0, 340, 400)
finger(s, "up", 0, 340, 400)
finger(s, "up", 1, 500, 600, wait=0.5)
L = sent()
check("1. each finger its event", "got finger_down 0 300 400" in pylog(s) and "got finger_down 1 500 600" in pylog(s)
      and "got finger_move 0 340 400" in pylog(s) and "got finger_up 1" in pylog(s), pylog(s))
check("1. a held note a finger, glided, let go", L[1:6] == ["on 0 500.00 0.600 saw", "on 1 700.00 0.650 saw",
      "on 0 540.00 0.600 saw", "off 0", "off 1"], L)
s.press("Loop")
s.wait_for(lambda: "news step 2" in pylog(s), 3)
loops = [l for l in sent() if l.startswith("loop ")]
check("2. the loop's line", loops == ["loop 125 3|0.00:0.900:kick:200,130.81:0.500:pluck:150||261.63:0.400:bell:300"], loops)
check("2. its step comes back", "news step 2" in pylog(s), pylog(s))
s._line("finger down 0 10 10"); time.sleep(0.1); s._line("finger up 0 10 10")   # (nothing: just more lines)
s.press("Bad")
s.wait_for(lambda: "refused:" in pylog(s), 3)
check("5. a bad wave: the app's error, nothing sent", "refused: unknown wave 'trumpet'" in pylog(s)
      and not any("trumpet" in l for l in sent()), pylog(s))
s.press("Plain")
s.wait_for(lambda: s.seen().screen == "plain", 3)
finger(s, "down", 0, 300, 400)
finger(s, "up", 0, 300, 400, wait=0.5)
check("5. a screen without fingers gets none", "plain got finger" not in pylog(s), pylog(s))
s.back()                  # (Plain's ‹)
s.back()                  # (Home's ✕: the app closes)
s.wait_log("tone: stopped (the app left the front)", 4)
s.wait_for(lambda: sent()[-1:] == ["EOF"], 3)
check("4. the app's close stops the instrument", sent()[-1:] == ["EOF"] and s.logged("tone: stopped (the app left the front)"),
      (sent()[-3:], s.logtext()[-800:]))
s.close()

# 3. off/hush with nothing sounding start nothing; "out 0" comes as an err
os.remove(SENT)
open(f"{KD}/vibe/tonetest/main.py", "a").write('''
_enter = Home.enter
def enter2(self) -> None:
    self.app.note_off(3); self.app.hush(); self.app.loop_stop()
    log("quiet sent")
    self.app._tone = self.news
Home.enter = enter2
def tap2(self, hot, e):
    self.app.note(999, 100, 0.5, "sine")
Home.tap = tap2
''')
t = time.time() + 2
os.utime(f"{KD}/vibe/tonetest/main.py", (t, t))
s = Slate("tonetest", host=host, env={"CYBERSLATE_DIR": KD, "CYBERSLATE_TONE_CMD": FAKE}, wait=3.0)
s.wait_for(lambda: "quiet sent" in pylog(s), 3)
time.sleep(0.5)   # (long enough for an instrument to have started, had anything started one)
check("3. off, hush, unloop with nothing sounding start nothing", "quiet sent" in pylog(s) and sent() == []
      and not s.logged("tone: the instrument started"), (pylog(s)[-400:], sent()))
s.press("Loop")           # (any button: this Home's tap plays a note)
s.wait_for(lambda: "news err" in pylog(s), 3)
check("3. a note starts it", s.logged("tone: the instrument started") and sent()[:1] == ["note 999.00 0.500 sine 100 0"], sent())
check("2. no headphones: an err the app hears", "news err No headphones connected" in pylog(s), pylog(s))
s.close()

print("%d of %d passed" % (sum(ok), len(ok)))
sys.exit(0 if all(ok) else 1)
