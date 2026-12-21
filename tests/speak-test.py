#!/usr/bin/env python3
"""
tests/speak-test.py — a Python app's app.speak (pyapp.c's {"c":"speak"}) on the Mac by real taps, the voice
program stood in for by tests/fake-tts.py (CYBERSLATE_TTS_CMD):
  1. Say: Markdown reaches the voice as plain sentences, one `say` each, the first voice of the slate; "end" comes
     once all of it was said.
  2. Say again while it talks: the first is stopped (`stop`), the new text is said; one "end".
  3. Stop: `stop` goes, no "end" or "err" comes for it.
  4. No headphones (the voice program says `out 0`): "err" with "No headphones connected", nothing kept waiting.
  5. No voice program: "err" at once.
An app of its own in a CYBERSLATE_DIR made here (cyberslate's py/ and fonts linked), never the repo's.
Usage: python3 -I tests/speak-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)))

TMP = tempfile.mkdtemp(prefix="speak-test-")
KD = f"{TMP}/dir"
os.makedirs(f"{KD}/pyapps"); os.makedirs(f"{KD}/vibe/talker")
for d in ("fonts", "dict", "skills", "icons"): os.symlink(f"{ROOT}/device/{d}", f"{KD}/{d}")
os.symlink(f"{ROOT}/py", f"{KD}/py")
with open(f"{KD}/vibe/talker/app.json", "w") as f: f.write('{"name": "Talker"}')
with open(f"{KD}/vibe/talker/main.py", "w") as f: f.write('''"""Talker — says a text aloud (the speak test's app)."""
import kit
from slate import DW, MARGIN, RD_FAST, WHITE, Draw, Ev, log

HOT_SAY, HOT_OTHER, HOT_STOP = 1, 2, 3


class Home(kit.KitScreen):
    name = "talker"

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Talker")
        d.button(HOT_SAY, MARGIN, 200, DW - 2 * MARGIN, 90, "Say")
        d.button(HOT_OTHER, MARGIN, 320, DW - 2 * MARGIN, 90, "Say another")
        d.button(HOT_STOP, MARGIN, 440, DW - 2 * MARGIN, 90, "Stop")

    def heard(self, what: str, v: object) -> None:
        log("heard %s %s (speaking %s)" % (what, v, self.app.speaking()))

    def tap(self, hot: int, e: Ev) -> None:
        a = self.app
        if hot == HOT_SAY: a.speak("**The Fool.** A new road, taken _lightly_.\\n\\n- Trust the first step.\\n- Pack little.", self.heard)
        elif hot == HOT_OTHER: a.speak("The Tower. What was built on sand comes down.", self.heard, rate=1.5)
        elif hot == HOT_STOP: a.speak_stop()
        if hot > 0: log("tapped %d (speaking %s)" % (hot, a.speaking()))
        a.redraw(RD_FAST)


class Talker(kit.App):
    id = "talker"
    home = Home


app = Talker()
''')
SAY, OTHER, STOP = (379, 245), (379, 365), (379, 485)


def run(env, word_s="0.05"):
    log = f"{TMP}/tts-{len(ok)}.log"
    e = {"CYBERSLATE_DIR": KD, "FAKE_TTS_LOG": log, "FAKE_TTS_WORD_S": word_s}
    e.update(env)
    return Slate("talker", host=host, env=e, wait=2.5), log


def lines(p):
    try: return [l.rstrip("\n") for l in open(p)]
    except OSError: return []


def pylog(s):
    try: return open(f"{s.home}/logs/pyapp-talker.txt", errors="replace").read()
    except OSError: return ""


FAKE = f"{ROOT}/tests/fake-tts.py"

# 1. the text as plain sentences, then "end"
s, tl = run({"CYBERSLATE_TTS_CMD": FAKE})
s.tap(*SAY, 2.5)
said = [l.split(" ", 2)[2] for l in lines(tl) if l.startswith("say ")]
check("Markdown is said as plain sentences", said == ["The Fool.", "A new road, taken lightly.", "Trust the first step.", "Pack little."], said)
check("\"end\" once all of it was said", pylog(s).count("heard end") == 1 and "heard end 0 (speaking False)" in pylog(s), pylog(s)[-400:])
check("the app's log says what happened", "speak: 4 sentences" in pylog(s) and "speak: said" in pylog(s))
s.close()

# 2. a new text takes the first one's place; 3. Stop
s, tl = run({"CYBERSLATE_TTS_CMD": FAKE}, word_s="0.4")
s.tap(*SAY, 0.8)
s.tap(*OTHER, 0.5)
l = lines(tl)
check("a new text stops the one being said", "stop" in l and l.index("stop") < max(i for i, x in enumerate(l) if x.startswith("say ")), l)
check("…and is said at its rate", "rate 1.50" in l and any("The Tower." in x for x in l), l)
check("no \"end\" for the text it replaced", "heard end" not in pylog(s), pylog(s)[-300:])
s.tap(*STOP, 1.0)
check("Stop stops it", lines(tl)[-1] == "stop" and "tapped 3 (speaking False)" in pylog(s), lines(tl)[-3:])
s.wait(4.0)
check("…and nothing is heard of it after", "heard" not in pylog(s), pylog(s)[-300:])
s.close()

# 4. no headphones
deaf = f"{TMP}/deaf-tts"
with open(deaf, "w") as f: f.write("#!/bin/sh\necho 'ready 0.67 4.00 0 0'\necho 'out 0'\nwhile read l; do :; done\n")
os.chmod(deaf, 0o755)
s, tl = run({"CYBERSLATE_TTS_CMD": deaf})
s.tap(*SAY, 2.0)
check("no headphones: \"err\" says so", "heard err No headphones connected (speaking False)" in pylog(s), pylog(s)[-300:])
s.close()

# 5. no voice program at all
s, tl = run({})
s.tap(*SAY, 1.5)
check("no voice program: \"err\" at once", "heard err No voice on this slate" in pylog(s), pylog(s)[-300:])
s.close()

print("%d of %d" % (sum(ok), len(ok)))
sys.exit(0 if all(ok) else 1)
