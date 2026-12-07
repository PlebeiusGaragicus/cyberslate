#!/usr/bin/env python3
"""
tools/dictate-test.py — the keyboard's dictation on the Mac by taps (dictate.c), the recorder and ABVStudio's
transcription stood in for. The user's two reports of 2026-11-30 (13:41, 13:43): dictation went on after the text it
was started in was closed, and its words were dumped into the next one.
  the microphone key: a card over the screen (Listening…, Done, Cancel);
  under the card nothing can be tapped: the header's ‹ doesn't close the note while it listens;
  the card's Done: the words go into the note, the card gone;
  Cancel while it listens: nothing goes in, the card gone, the note still open;
  the voice on its plate (2026-12-02): while it listens the recorder's `wave` lines move the rays, their square alone
  refreshed in A2 (the touch recorder's `upd` lines); when the listening ends, the whole screen flashes once;
  the power button while it listens (2026-12-02): dictation ends with nothing typed, no card left behind;
  a headset connecting or leaving while the keyboard is up (2026-12-05): the keyboard drawn again, the key with it.
Usage: python3 -I tools/dictate-test.py [BUILD_DIR/rossini-host] [SHOTS_DIR]
"""
import http.server, os, shutil, sys, tempfile, threading
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tools")
import drive
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/rossini/rossini-host"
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
# rossini-mic: before it closes the headset, which takes a moment more)
LOUD = "wave 99 8 6 16 30 43 54 89 93 51 71 96 99 77 54 26 20 16 7 6 3"
QUIET = "wave 19 13 10 11 19 11 18 17 13 12 14 12 15 13 15 13 10 9 13 18 13"
with open(f"{tmp}/mic", "w") as f: f.write('#!/bin/sh\n[ "$1" = record ] || exit 2\nprintf RIFF > "$2"\necho rec\n'
    '[ -n "$MIC_WAVE" ] && { while :; do echo "%s"; sleep 0.18; echo "%s"; sleep 0.18; done & }\n'
    'read l\n[ -n "$MIC_WAVE" ] && kill $!\necho "done 2.0"\nsleep 0.5\n' % (LOUD, QUIET))
os.chmod(f"{tmp}/mic", 0o755)

NEW, DONE, MIC = (534, 44), (40, 44), (230, 965)         # Journal's +, the note's ‹ (it keeps what was typed), the keyboard's microphone key
CARD_DONE, CARD_CANCEL = (379, 810), (379, 912)           # the card's two buttons
s = drive.Slate("journal", host=host, env={"KAPPS_HEADSET": "60 100 1 6", "ROSSINI_MIC_CMD": f"{tmp}/mic",
                                           "ROSSINI_SECRETS": f"{tmp}/sec", "KAPPS_WIFI_IF": "lo0"})
def shot(name):
    if shots: os.makedirs(shots, exist_ok=True); s.shot(f"{shots}/{name}.png")
open(f"{s.home}/touchlog", "w").close()   # (the touch recorder: every refresh in logs/touch.txt; looked for every 2 s)
s.wait(2.2)
def upds():
    try: return [l.split("upd #", 1)[1].split()[1:] for l in open(f"{s.home}/logs/touch.txt") if "upd #" in l]
    except OSError: return []

s.tap(*NEW, wait=1.0)
s.type("Before")
s.tap(*MIC, wait=2.0)
check("the microphone key: listening", s.logged("dictate: listening"))
shot("dictate-card")
a2 = [u for u in upds() if u[0] == "A2"]
check("the voice moves the glyph: its box alone, in A2 (%d frames)" % len(a2),   # (628 x 208 units on the plate)
      len(a2) >= 3 and len({" ".join(u[1:3]) for u in a2}) == 1 and 880 <= int(a2[0][2].split("x")[0]) <= 896 and 288 <= int(a2[0][2].split("x")[1]) <= 300)
s.tap(*DONE, wait=0.8)   # (the note's ‹, under the card: nothing)
check("the note's ‹ under the card does nothing: still listening, the note not saved",
      not s.logged("heard") and not s.logged("Saved in Journal") and asked["n"] == 0)
s.tap(*CARD_DONE, wait=2.0)
check("the card's Done: the recording sent for its words", asked["n"] == 1 and s.logged("dictate: 26 characters"))
u = upds()
last = max(i for i, x in enumerate(u) if x[0] == "A2")
check("the listening over: no more frames, and one flash of the whole screen",
      len([x for x in u if x[0] == "A2"]) < len(a2) + 12 and any(x[:2] == ["GC16", "flash"] and x[3] == "1072x1448" for x in u[last:]))
shot("dictate-words")
s.tap(*DONE, wait=2.2)   # (the card is gone: the note's ‹ saves it; its "Saved" toast goes by itself)
with open(f"{s.home}/journal/journal.jsonl") as f: last = f.read().strip().split("\n")[-1]
check("the words went into the note it was started in", "Before These words were dictated." in last)

s.tap(*NEW, wait=1.0)
s.type("Kept")
s.tap(*MIC, wait=1.0)
s.tap(*CARD_CANCEL, wait=1.0)
check("Cancel: nothing sent", asked["n"] == 1 and s.logged("dictate: cancelled"))
s.tap(*DONE, wait=1.0)
with open(f"{s.home}/journal/journal.jsonl") as f: last = f.read().strip().split("\n")[-1]
check("…and the note is as it was typed", '"text":"Kept"' in last)
# the power button while it listens (the user, 2026-12-02: the shortcuts, a screenshot and a ticket came over the
# dictation, its words went into the ticket and its card was stuck in Journal): dictation ends there, nothing typed
def power(wait=0.9): s._line("powerkey 1 0 0 0"); s.wait(wait)
s.wait(1.6)                              # (the note's "Saved" toast goes by itself)
s.tap(*NEW, wait=1.0)
s.type("Pressed")
s.tap(*MIC, wait=1.5)
n = asked["n"]
power()
check("the power button while it listens: dictation ends, nothing sent, the shortcuts come",
      s.logged("dictate: the power button: it ends, nothing typed") and asked["n"] == n and s.logged("power button: the menu"))
power()                                  # (the shortcuts closed)
shot("dictate-after-power")
starts = s.logtext().count("dictate: start")
s.type("!")
s.tap(*MIC, wait=1.5)
check("back in the note: no card left over it, the microphone key starts a new dictation", s.logtext().count("dictate: start") == starts + 1)
s.tap(*CARD_CANCEL, wait=1.0)
s.tap(*DONE, wait=1.5)
with open(f"{s.home}/journal/journal.jsonl") as f: last = f.read().strip().split("\n")[-1]
check("…and the note has what was typed, nothing dictated",   # (the microphone key puts a space before what it will bring)
      '"text":"Pressed !"' in last and asked["n"] == n)
if not all(ok): print(s.logtext()[-1500:])
s.close()

# a headset connects while the keyboard is up (the user's ticket, 2026-12-05 16:37: "it didn't refresh the keyboard to
# show that button once the Bluetooth headset was connected. It only appeared when I touched where the button should
# have been"): the keyboard is drawn again at once with its microphone key; and drawn again without it when it goes
hs = f"{tmp}/headset"
with open(hs, "w") as f: f.write("60 100 0 6\n")
s = drive.Slate("journal", host=host, env={"KAPPS_HEADSET": "@" + hs, "ROSSINI_MIC_CMD": f"{tmp}/mic",
                                           "ROSSINI_SECRETS": f"{tmp}/sec", "KAPPS_WIFI_IF": "lo0"})
open(f"{s.home}/touchlog", "w").close()
s.wait(2.2)
s.tap(*NEW, wait=1.0)
shot("dictate-no-headset")
def kb_draws(): return [u for u in upds() if u[0] == "GL16" and u[2].startswith("1072x") and 555 <= int(u[2].split("x")[1]) <= 570]
n0 = len(kb_draws())
with open(hs, "w") as f: f.write("60 100 1 6\n")
s._line("headset 1"); s.wait(2.2)
check("a headset connects under the keyboard: the keyboard drawn again at once", len(kb_draws()) == n0 + 1)
shot("dictate-headset-came")
starts = s.logtext().count("dictate: start")
s.tap(*MIC, wait=1.0)
check("…its microphone key there to tap", s.logtext().count("dictate: start") == starts + 1)
s.tap(*CARD_CANCEL, wait=1.0)
n1 = len(kb_draws())
with open(hs, "w") as f: f.write("60 100 0 6\n")
s._line("headset 1"); s.wait(2.2)
check("the headset goes: the keyboard drawn again, without the key", len(kb_draws()) == n1 + 1)
s._line("headset 1"); s.wait(2.2)
check("…and an event that changes nothing draws nothing", len(kb_draws()) == n1 + 1)
if not all(ok): print(s.logtext()[-1500:])
s.close()
shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
