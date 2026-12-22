#!/usr/bin/env python3
"""
tests/dictate-test.py — the keyboard's dictation on the Mac by presses (dictate.c), the recorder and ABVStudio's
transcription stood in for:
  the microphone key: a card over the screen (Listening…, Done, Cancel);
  under the card nothing can be tapped: the header's ‹ doesn't close the note while it listens, so dictation cannot
  continue after its target closes or dump words into the next text;
  the card's Done: the words go into the note, the card gone;
  Cancel while it listens: nothing goes in, the card gone, the note still open;
  the voice on its plate: while it listens the recorder's `wave` lines move the rays, their square alone refreshed in
  A2 (the touch recorder's `upd` lines); when the listening ends, the whole screen flashes once;
  the power button while it listens: dictation ends with nothing typed, no card left behind;
  a headset connecting or leaving while the keyboard is up: the keyboard is drawn again, the key with it.
Usage: python3 -I tests/dictate-test.py [BUILD_DIR/cyberslate-host] [SHOTS_DIR]
"""
import http.server, os, shutil, sys, tempfile, threading
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
from drive import Slate, PANEL_W, PANEL_H, SCALE, TOP
host = sys.argv[1] if len(sys.argv) > 1 else None
shots = sys.argv[2] if len(sys.argv) > 2 else None
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)

asked = {"n": 0}
class H(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length", 0)))
        asked["n"] += 1
        out = b"These words were dictated."
        self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    def log_message(self, *a): pass
srv = http.server.HTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()

tmp = tempfile.mkdtemp(prefix="dict-")
os.makedirs(f"{tmp}/sec")
with open(f"{tmp}/sec/voice.env", "w") as f: f.write("API_KEY=test-key\nTRANSCRIBE_URL=http://127.0.0.1:%d/t\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n" % srv.server_port)   # (VOICE_URL: never the real Studio with a stand-in key: its VPS bans the address after five 401s)
# the recorder: `rec`, a `wave` line every 0.18 s (a loud voice and a quiet one in turn), then `done` at `stop` (as
# cyberslate-mic: before it closes the headset, which takes a moment more)
LOUD = "wave 99 8 6 16 30 43 54 89 93 51 71 96 99 77 54 26 20 16 7 6 3"
QUIET = "wave 19 13 10 11 19 11 18 17 13 12 14 12 15 13 15 13 10 9 13 18 13"
with open(f"{tmp}/mic", "w") as f: f.write('#!/bin/sh\n[ "$1" = record ] || exit 2\nprintf RIFF > "$2"\necho rec\n'
    '[ -n "$MIC_WAVE" ] && { while kill -0 $$ 2>/dev/null; do echo "%s" || exit 0; sleep 0.18; echo "%s" || exit 0; sleep 0.18; done & }\n'
    'trap \'kill $! 2>/dev/null\' EXIT TERM HUP\n'   # (the rays' loop ends with this script, however it ends: none left running)
    'read l\n[ -n "$MIC_WAVE" ] && kill $!\necho "done 2.0"\nsleep 0.5\n' % (LOUD, QUIET))
os.chmod(f"{tmp}/mic", 0o755)

NEW = 1                                   # pyapps/journal: the header's + (no words)
ENV = {"CYBERSLATE_MIC_CMD": f"{tmp}/mic", "CYBERSLATE_SECRETS": f"{tmp}/sec", "CYBERSLATE_WIFI_IF": "lo0"}
def shot(name):
    if shots: os.makedirs(shots, exist_ok=True); s.shot(f"{shots}/{name}.png")
def upds():
    try: return [l.split("upd #", 1)[1].split()[1:] for l in open(f"{s.home}/logs/touch.txt") if "upd #" in l]
    except OSError: return []
def mic(wait):
    """The keyboard's microphone key, which has neither words nor an id: the key left of the comma, a key's width from it"""
    x, y = s.find(",")
    s.tap(x - (s.find("X")[0] - s.find("Z")[0]), s.find("space")[1], wait)
def last_note():
    with open(f"{s.home}/journal/journal.jsonl") as f: return f.read().strip().split("\n")[-1]

# (touchlog: the touch recorder, every refresh in logs/touch.txt)
s = Slate("journal", host=host, env=dict(ENV, CYBERSLATE_HEADSET="60 100 1 6"), files={"touchlog": ""}, wait=2.5)
try:
    s.press_id(NEW, 1.0)
    s.type("Before")
    mic(2.0)
    check("the microphone key: listening", s.logged("dictate: listening") and s.sees("Listening…"))
    shot("dictate-card")
    a2 = [u for u in upds() if u[0] == "A2"]
    w, h = [int(v) / SCALE for v in a2[0][2].split("x")] if a2 else (0, 0)
    check("the voice moves the glyph: its box alone, in A2 (%d frames)" % len(a2),   # (628 x 208 units on the plate)
          len(a2) >= 3 and len({" ".join(u[1:3]) for u in a2}) == 1 and 622 <= w <= 634 and 203 <= h <= 213)
    s.back()   # (the note's ‹, under the card: nothing)
    check("the note's ‹ under the card does nothing: still listening, the note not saved",
          not s.logged("heard") and not s.logged("Saved in Journal") and asked["n"] == 0)
    s.press("Done")
    check("the card's Done: the recording sent for its words", s.wait_log("dictate: 26 characters", 4) and asked["n"] == 1)
    s.wait(0.6)
    u = upds()
    last = max([i for i, x in enumerate(u) if x[0] == "A2"] or [0])
    check("the listening over: no more frames, and one flash of the whole screen",
          len([x for x in u if x[0] == "A2"]) < len(a2) + 12 and any(x[:2] == ["GC16", "flash"] and x[3] == f"{PANEL_W}x{PANEL_H}" for x in u[last:]))
    shot("dictate-words")
    s.back(2.2)   # (the card is gone: the note's ‹ saves it; its "Saved" toast goes by itself)
    check("the words went into the note it was started in", "Before These words were dictated." in last_note())

    s.press_id(NEW, 1.0)
    s.type("Kept")
    mic(1.0)
    s.press("Cancel", 1.0)
    check("Cancel: nothing sent", asked["n"] == 1 and s.logged("dictate: cancelled"))
    s.back(1.0)
    check("…and the note is as it was typed", '"text":"Kept"' in last_note())
    # the power button while it listens: dictation ends at once with nothing typed and no card left behind
    s.wait(1.6)                              # (the note's "Saved" toast goes by itself)
    s.press_id(NEW, 1.0)
    s.type("Pressed")
    mic(1.5)
    n = asked["n"]
    s.line("powerkey 1 0 0 0", 0.9)
    check("the power button while it listens: dictation ends, nothing sent",
          s.logged("dictate: the power button: it ends, nothing typed") and asked["n"] == n)
    shot("dictate-after-power")
    starts = s.logtext().count("dictate: start")
    s.type("!")
    mic(1.5)
    check("back in the note: no card left over it, the microphone key starts a new dictation", s.logtext().count("dictate: start") == starts + 1)
    s.press("Cancel", 1.0)
    s.back(1.5)
    check("…and the note has what was typed, nothing dictated",   # (the microphone key puts a space before what it will bring)
          '"text":"Pressed !"' in last_note() and asked["n"] == n)
    if not all(ok): print(s.logtext()[-1500:])
finally:
    s.close()

# a headset connects while the keyboard is up: the keyboard is drawn again at once with its microphone key, and drawn
# again without it when the headset disconnects
hs = f"{tmp}/headset"
with open(hs, "w") as f: f.write("60 100 0 6\n")
s = Slate("journal", host=host, env=dict(ENV, CYBERSLATE_HEADSET="@" + hs), files={"touchlog": ""}, wait=2.5)
def kb_draws():   # the keyboard's own refresh: the panel's width, from the keyboard's top edge to the design's foot
    return [u for u in upds() if u[0] == "GL16" and u[2].startswith(f"{PANEL_W}x") and u[1].startswith("0,")
            and int(u[1].split(",")[1]) > PANEL_H / 3 and abs(int(u[1].split(",")[1]) + int(u[2].split("x")[1]) - (PANEL_H - TOP)) <= 2]
try:
    s.press_id(NEW, 1.0)
    shot("dictate-no-headset")
    n0 = len(kb_draws())
    with open(hs, "w") as f: f.write("60 100 1 6\n")
    s.line("headset 1", 2.2)
    check("a headset connects under the keyboard: the keyboard drawn again at once", len(kb_draws()) == n0 + 1)
    shot("dictate-headset-came")
    starts = s.logtext().count("dictate: start")
    mic(1.0)
    check("…its microphone key there to tap", s.logtext().count("dictate: start") == starts + 1)
    s.press("Cancel", 1.0)
    n1 = len(kb_draws())
    with open(hs, "w") as f: f.write("60 100 0 6\n")
    s.line("headset 1", 2.2)
    check("the headset goes: the keyboard drawn again, without the key", len(kb_draws()) == n1 + 1)
    s.line("headset 1", 2.2)
    check("…and an event that changes nothing draws nothing", len(kb_draws()) == n1 + 1)
    if not all(ok): print(s.logtext()[-1500:], upds()[-12:])
finally:
    s.close()
    shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
