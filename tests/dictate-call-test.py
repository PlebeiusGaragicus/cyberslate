#!/usr/bin/env python3
"""
tests/dictate-call-test.py — a session's call (Blank Slate, a headset on): Send while thinking, and keyboard
dictation over the active call, tested on the Mac by presses of words:
  1. Holding the glyph and tapping Send sends once: Send is off while the model thinks.
  2. Opening the header's status panel › Screenshot › Ticket while the call is still thinking, then tapping the keyboard microphone
     key, borrows the active call's SCO link (`dictate` / `dictate_stop` / `dictate_cancel` to cyberslate-call) instead
     of spawning a competing cyberslate-mic: logs `dictate: listening`, animates the dictation glyph in A2, transcribes
     the WAV into the ticket editor on Done, and cancels cleanly on Cancel.
  3. Closing the ticket returns to the still-live call with its mic glyph responsive; the headset's Play there is
     Talk, then Send; ✕ ends the call cleanly.
Usage: python3 -I tests/dictate-call-test.py [BUILD_DIR/cyberslate-host] [SHOTS_DIR]
"""
import glob, http.server, os, re, shutil, sys, tempfile, threading
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
from drive import Slate, make_cs_dir

host = sys.argv[1] if len(sys.argv) > 1 else None
shots = sys.argv[2] if len(sys.argv) > 2 else None
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)

asked = {"n": 0}
class H(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length", 0)))
        asked["n"] += 1
        out = b"Fix the send indicator."
        self.send_response(200)
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)
    def log_message(self, *a): pass

srv = http.server.HTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()

tmp = tempfile.mkdtemp(prefix="dictcall-")
seed, kd, sec = f"{tmp}/seed", f"{tmp}/kd", f"{tmp}/sec"
shutil.copytree(f"{root}/tools/shots-seed", seed)
os.makedirs(f"{kd}/bin", exist_ok=True)
os.makedirs(sec, exist_ok=True)
make_cs_dir(kd, root, skip=("bin",))

# VOICE_URL points at Mac discard port so nothing reaches real api.abvstudio.net
voice_env = (
    "API_KEY=test-key\n"
    f"TRANSCRIBE_URL=http://127.0.0.1:{srv.server_port}/t\n"
    "VOICE_URL=http://127.0.0.1:9/v1/audio/speech\n"
)
open(f"{seed}/config/voice.env", "w").write(voice_env)
open(f"{sec}/voice.env", "w").write(voice_env)
shutil.rmtree(f"{seed}/blankslate")   # (a fresh chat)

call_log = f"{tmp}/call.log"
mic_log = f"{tmp}/mic.log"

# Stand-in cyberslate-mic: must NEVER be called while a voice call is active
open(f"{kd}/bin/cyberslate-mic", "w").write(f"""#!/bin/sh
echo "CALLED $*" >> '{mic_log}'
exit 1
""")
os.chmod(f"{kd}/bin/cyberslate-mic", 0o755)

# Stand-in cyberslate-call: supports PTT + in-call dictation protocol (dictate / dictate_stop / dictate_cancel)
LOUD = "wave 99 8 6 16 30 43 54 89 93 51 71 96 99 77 54 26 20 16 7 6 3"
QUIET = "wave 19 13 10 11 19 11 18 17 13 12 14 12 15 13 15 13 10 9 13 18 13"
open(f"{tmp}/call.py", "w").write(f"""
import os, sys, threading, time
log = open({call_log!r}, "a")
def say(s):
    sys.stdout.write(s + "\\n")
    sys.stdout.flush()
def rec_log(s):
    log.write(s + "\\n")
    log.flush()

dictating = threading.Event()
stop_all = threading.Event()
dict_path = [None]
LOUD = {LOUD!r}
QUIET = {QUIET!r}

def wave_loop():
    flip = False
    while not stop_all.is_set():
        w = LOUD if flip else QUIET
        flip = not flip
        if dictating.is_set():
            say("dict " + w)
        else:
            say(w)
        time.sleep(0.18)

threading.Thread(target=wave_loop, daemon=True).start()
say("state listening")
n = 0
for raw in sys.stdin:
    l = raw.strip()
    rec_log("in " + l)
    if l == "end":
        break
    elif l == "talk":
        say("state hearing")
    elif l == "cut":
        say("cut")
        say("state listening")
    elif l == "pause":
        n += 1
        say("state listening")
        say("holding 0")
        say(f"heard Please find the Appendix A reference ({{n}}).")
    elif l == "send":
        say("state thinking")
        say('tool t1 web_search {{"query":"Appendix A court analysis"}}')
    elif l.startswith("dictate "):
        parts = l.split()
        dict_path[0] = parts[1]
        with open(dict_path[0], "wb") as f:
            f.write(b"RIFF\\x24\\x00\\x00\\x00WAVEfmt ")
        dictating.set()
        say("dict rec")
    elif l == "dictate_stop":
        dictating.clear()
        say("dict done 2.0")
    elif l == "dictate_cancel":
        dictating.clear()
        if dict_path[0] and os.path.exists(dict_path[0]):
            os.unlink(dict_path[0])
stop_all.set()
say("ended")
""")
open(f"{kd}/bin/cyberslate-call", "w").write(f'#!/bin/sh\nexec python3 -I "{tmp}/call.py" "$@"\n')
os.chmod(f"{kd}/bin/cyberslate-call", 0o755)

def read(p): return open(p).read() if os.path.exists(p) else ""

STATUS = 9003   # src/toolkit/ui.h HOT_HEADER_EXTRA: the header's status pill (icons, no words)
s = Slate(
    "blankslate",
    host=host,
    seed=seed,
    wait=2.5,
    files={"touchlog": ""},   # (the touch recorder: every refresh in logs/touch.txt)
    env={
        "CYBERSLATE_DIR": kd,
        "CYBERSLATE_HEADSET": "60 100 1 6",
        "CYBERSLATE_MIC_CMD": f"{kd}/bin/cyberslate-mic",
        "CYBERSLATE_CALL_CMD": f"{kd}/bin/cyberslate-call",
        "CYBERSLATE_SECRETS": sec,
        "CYBERSLATE_WIFI_IF": "lo0",
        "CYBERSLATE_FAKE_IP": "10.0.0.5",
    },
)
def shot(name):
    if shots:
        os.makedirs(shots, exist_ok=True)
        s.shot(f"{shots}/{name}.png")

def upds():
    try: return [l.split("upd #", 1)[1].split()[1:] for l in open(f"{s.home}/logs/touch.txt") if "upd #" in l]
    except OSError: return []

def mic(wait):
    """The keyboard's microphone key, which has neither words nor an id: the key left of the comma, a key's width from it"""
    x, y = s.find(",")
    s.tap(x - (s.find("X")[0] - s.find("Z")[0]), s.find("space")[1], wait)

def called(line, n=1, secs=3.0): return s.wait_for(lambda: read(call_log).count(line) >= n, secs)

try:
    # 1. Blank Slate with a headset on: the call at once
    check("the call opened", s.logged("open blankslate") and os.path.exists(call_log))
    shot("1-ptt-idle")

    # 2. Hold the glyph -> release -> Send
    s.hold(*s.find("Push to talk"), 0.8, 1.2)
    check("held phrase heard", "in talk" in read(call_log) and "in pause" in read(call_log))
    shot("2-ptt-held")

    s.press("Send", 1.2)
    check("Send sent to call helper", "in send" in read(call_log))
    shot("3-ptt-thinking")

    # Send again while thinking does nothing (the button is off)
    send_count = read(call_log).count("in send")
    s.press("Send")
    check("Send disabled while thinking (second tap ignored)", read(call_log).count("in send") == send_count)

    # 3. The status panel -> Screenshot -> Ticket while the call is still thinking
    s.press_id(STATUS, 1.0)
    s.press("Screenshot", 1.0)
    check("Screenshot screen opened", s.logged("open screenshot"))
    s.press("Ticket", 1.0)
    check("New ticket screen opened over active call", s.logged("open vibecode_new"))

    # 4. The keyboard's microphone key borrows the active call's mic
    u0 = len(upds())
    mic(2.0)
    check("Dictation borrowed active call (no cyberslate-mic spawned)",
          not os.path.exists(mic_log) and bool(re.search(rf"in dictate {re.escape(s.env['CYBERSLATE_RUN_DIR'])}/dictate-\d+\.wav 120", read(call_log))))
    check("Dictation started and listening",
          s.logged("dictate: sharing the call's microphone") and s.logged("dictate: listening"))
    shot("4-dictate-over-call")

    a2_dict = [u for u in upds()[u0:] if u[0] == "A2"]
    check("Dictation glyph animated in A2 (%d frames)" % len(a2_dict), len(a2_dict) >= 3)

    # 5. The card's Done -> transcribed words land in the ticket's editor
    s.press("Done")
    check("Done stopped call-backed dictation and transcribed",
          s.wait_log("dictate: 23 characters", 4) and "in dictate_stop" in read(call_log) and asked["n"] == 1)
    shot("5-ticket-dictated")

    # 6. Dictation again and Cancel -> the call stays alive, nothing sent to STT
    mic(1.5)
    s.press("Cancel", 1.0)
    check("Cancel sent dictate_cancel without touching STT",
          "in dictate_cancel" in read(call_log) and asked["n"] == 1 and s.logged("dictate: cancelled"))

    # 7. Save the ticket -> back in the still-live (still thinking) call: Interrupt, then hold Push to talk
    s.press("Save")
    s.wait_for(lambda: s.seen().screen == "blankslate", 6)   # (the "filed" toast goes by itself)
    s.press("Interrupt")                                     # the still-thinking reply, back to Paused
    check("Back in the call: Interrupt stops thinking reply (`cut`)", called("in cut"))
    u1 = len(upds())
    s.hold(*s.find("Push to talk"), 2.8, 0.8)                # the full-width glyph comes in and moves in A2
    a2_call = [u for u in upds()[u1:] if u[0] == "A2"]
    check("Back in the call: its mic glyph still responsive (%d frames)" % len(a2_call), len(a2_call) >= 2)

    tks = sorted(glob.glob(f"{s.home}/vibecode/T-*.txt"))
    check("Ticket saved with dictated words", bool(tks) and "Fix the send indicator." in read(tks[-1]))

    # 7b. The headset's Play in the call: Talk, then Send (not the call's end)
    t0, s0 = read(call_log).count("in talk"), read(call_log).count("in send")
    s.line("hpbutton 0", 1.0)
    check("the headset's Play in the call: Talk", read(call_log).count("in talk") == t0 + 1 and "in end" not in read(call_log))
    s.line("hpbutton 0", 1.0)
    check("… and again: Send", read(call_log).count("in send") == s0 + 1 and "in end" not in read(call_log))

    # 8. The header's close ends the call cleanly
    s.back(2.0)
    check("Call ended cleanly after returning", "in end" in read(call_log) and s.logged("call: ended"))

    if not all(ok):
        print("--- the log's tail ---")
        print(s.logtext()[-2500:])
        print("--- call.log ---")
        print(read(call_log))
finally:
    s.close()
    srv.shutdown()
    shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
