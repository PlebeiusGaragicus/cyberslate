#!/usr/bin/env python3
"""
tests/standby-voice-test.py — a whole voice exchange in standby, by the front buttons alone (docs/device-contract.md,
"Quick entry"): cyberslate-host against the real cyberslate-powerd-host, a stand-in Bluetooth daemon with a headset
connected, and the recorder, the transcriber and the call each stood in for by a script here.
  Each button has one job. Left is the microphone: held on the face, Journal's notebook records, shown in standby
  with no face over it; pressed, it mutes and unmutes. Right is what becomes of what was said: pressed, the turn
  ends, the memo is saved and stays on the screen. Left then speaks on with the Agent, in a call begun with its
  microphone open; right sends the turn; left while it answers interrupts; the headset gone, the call ends, and left
  takes the same chat up again; right held puts the whole exchange away. Left held over a session: a new recording,
  the one before it kept. An exchange nobody speaks in puts itself away, a muted memo saved as it goes. With the
  agent's brief on (tests/fake_llm.py as the Studio's model): the brief comes onto the saved memo's screen, and left
  then begins the Agent's chat with the memo and the brief as its first exchange.
Usage: python3 -I tests/standby-voice-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server, json, os, shutil, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
sys.argv = [sys.argv[0], HOST]
sys.path.insert(0, os.path.join(ROOT, "tests"))
import drive
from mock_daemons import MockDaemons

from powerd_fixture import Powerd as MockPowerd, check, ok   # (the real power daemon over stand-in devices)
if not os.path.exists(HOST):
    print("no cyberslate-host: not run")
    sys.exit(0)


class Transcriber(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length", 0)))
        out = b"It was low tide and the herons were out.\n"
        self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)

    def log_message(self, *a): pass


srv = http.server.HTTPServer(("127.0.0.1", 0), Transcriber)
threading.Thread(target=srv.serve_forever, daemon=True).start()
tmp = tempfile.mkdtemp(prefix="standby-voice-")
os.makedirs(f"{tmp}/sec")
open(f"{tmp}/sec/voice.env", "w").write(   # (VOICE_URL: nowhere, never the real Studio with a made-up key)
    "API_KEY=test-key\nTRANSCRIBE_URL=http://127.0.0.1:%d/t\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n" % srv.server_port)
# the recorder: it hears a few words (those of the file `say`), is paused and resumed, and writes its two files when
# stopped or sent
open(f"{tmp}/say", "w").write("It was low tide and the herons were out\n")
open(f"{tmp}/mic", "w").write('''#!/bin/sh
[ "$1" = record ] || exit 2
sleep 0.3; echo rec
sleep 0.5; echo "partial $(cat '%s/say')"
while read l; do
	echo "$l" >> '%s/mic-cmds'
	case "$l" in pause) echo paused ;; resume) echo resumed ;; stop|sent) break ;; esac
done
python3 -I -c "
import os, struct, sys
n = 32000
for o in sys.argv[1:3]:
    f = os.fdopen(int(o[1:]), 'wb') if o[:1] == '@' else open(o, 'wb')
    f.write(b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))" "$2" $4
echo "done 2.0"
''' % (tmp, tmp))
# the call: it listens from its start, hears a turn when asked for one, and answers a send at some length
open(f"{tmp}/call.py", "w").write('''
import sys, threading
log = open(sys.argv[1], "a")
def say(l): print(l, flush=True)
later = [None]
say("state listening")
while True:
    l = sys.stdin.readline()
    if not l: break
    log.write(l); log.flush()
    l = l.strip()
    if l == "end": break
    if l == "talk":
        if later[0]: later[0].cancel(); later[0] = None
        say("state hearing"); say("partial and then the rain")
    if l == "pause": say("heard and then the rain came"); say("state listening")
    if l == "send":
        say("state thinking"); say("state speaking"); say("agent And the rain brings the frogs out.")
        later[0] = threading.Timer(8.0, lambda: say("state listening")); later[0].start()   # (still speaking when it is interrupted)
if later[0]: later[0].cancel()
say("ended")
''')
open(f"{tmp}/call", "w").write('#!/bin/sh\nexec python3 -I "%s/call.py" "%s/call.log" "$@"\n' % (tmp, tmp))
for f in ("mic", "call"): os.chmod(f"{tmp}/{f}", 0o755)
called = lambda: open(f"{tmp}/call.log").read() if os.path.exists(f"{tmp}/call.log") else ""
mic_cmds = lambda: open(f"{tmp}/mic-cmds").read() if os.path.exists(f"{tmp}/mic-cmds") else ""

md = MockDaemons(f"{tmp}/socks", bt_state=2,
                 bt_slots=[{"addr": "AA:BB:CC:DD:EE:FF", "conn": 1, "a2dp": 1, "hfp": 1, "vol": 60, "batt": 80, "name": "Test Buds"}])


def slate(idle_ms=0, brief=False, app="apps", online=True):
    d = MockPowerd(extra_env={"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "600000"})
    env = dict(
        md.env(), CYBERSLATE_POWERD_SOCK=d.sock_path, CYBERSLATE_PAGEKEYS="1", CYBERSLATE_HEADSET="60 100 1 6",
        CYBERSLATE_MIC_CMD=f"{tmp}/mic", CYBERSLATE_SECRETS=f"{tmp}/sec", CYBERSLATE_CALL_CMD=f"{tmp}/call")
    if online: env.update(CYBERSLATE_WIFI_IF="lo0", CYBERSLATE_FAKE_IP="10.0.0.5")
    if idle_ms: env["CYBERSLATE_SESSION_IDLE_MS"] = str(idle_ms)
    s = drive.Slate(app, host=HOST, wait=4.0, env=env)
    os.makedirs(f"{s.home}/journal", exist_ok=True)
    if not brief: open(f"{s.home}/journal/settings.conf", "w").write("brief=0\n")   # (no agent's brief of the memo here)
    return d, s


def button(which, secs=0.05, wait=1.0):
    s._line(f"pagebtn {which} 1 0 0"); time.sleep(secs); s._line(f"pagebtn {which} 0 0 0"); time.sleep(wait)


d, s = slate()
try:
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    n = len(s.logtext())
    since = lambda: s.logtext()[n:]
    button("left", secs=3.3, wait=3.0)
    check("1. left held on the face: Journal's notebook records, shown in standby with no face over it, the dock's right press Save",
          "standby: the left button held: Record" in since() and "record: listening" in since() and "open standby\n" not in since()
          and "a session's dock: recording, to Save" in since(), since()[-400:])
    button("left", wait=1.5)
    check("2. left: muted, the recorder paused, nothing saved or sent",
          "standby: the left button: Mute" in since() and "pause" in mic_cmds() and "a session's dock: muted, to Save" in since()
          and "a voice memo saved" not in since(), mic_cmds() + since()[-300:])
    button("left", wait=1.5)
    check("3. left again: unmuted, the same recording goes on",
          "standby: the left button: Unmute" in since() and "resume" in mic_cmds() and since().count("a session's dock: recording, to Save") == 2,
          mic_cmds() + since()[-300:])
    button("right", wait=3.0)
    check("4. right: the turn ends in one press, the memo saved and still on the screen, nothing sent to an agent",
          "standby: the right button: Save" in since() and "a voice memo saved" in since() and "open standby\n" not in since()
          and "pyapp journal: ended" not in since() and "a session's dock: the owner's turn" in since() and called() == ""
          and s.sees("Saved in Journal")
          and "state=standby " in d.cmd("status"), since()[-400:] + called())
    button("left", wait=4.0)
    check("5. left on the saved memo: the exchange goes on with the Agent, its call begun with the microphone open, in standby throughout",
          "standby: the left button: Speak" in since() and "journal: shared with Blank Slate" in since() and since().count("call: Blank Slate (") == 1
          and "talk" in called() and "open standby\n" not in since() and "awake again" not in since() and "state=standby " in d.cmd("status")
          and "a session's dock: recording, to Send" in since().split("open blankslate")[-1], since()[-500:] + called())
    button("right", wait=2.5)
    check("6. right: the turn ended and sent in one press",
          "standby: the right button: Send" in since() and called().count("pause") == 1 and "send" in called().split("pause")[-1]
          and "a session's dock: the agent answering" in since(), since()[-300:] + called())
    button("left", wait=2.0)
    check("7. left while it answers: interrupted, the microphone open again",
          "standby: the left button: Interrupt" in since() and called().count("talk") == 2, since()[-300:] + called())
    with md.lock:
        md.bt_slots[0]["conn"], md.bt_state = 0, 1
    s._line("radio 401")   # (the daemon's `event state ON`: on, and nothing connected)
    time.sleep(3.0)
    check("8. the headset goes while the call is on: the call ends (it has no voice and no microphone without it)",
          "call: the headset has gone: the call ends" in since() and "call: ended (Blank Slate)" in since(), since()[-400:])
    with md.lock:
        md.bt_slots[0]["conn"], md.bt_state = 1, 2
    s._line("radio 402")
    button("left", wait=3.0)
    check("9. the headset back, left on the chat whose call ended: the same chat goes on in a new call",
          since().count("call: Blank Slate (") == 2 and since().count("open blankslate") == 1, since()[-400:])
    button("right", secs=3.3, wait=2.5)
    check("10. right held: the exchange put away, the chat and the memo under it both closed, standby's face again",
          "standby: the right button held: Close" in since() and "pyapp blankslate: ended" in since()
          and "pyapp journal: ended" in since() and "open standby\n" in since(), since()[-400:])
    n = len(s.logtext())
    button("left", secs=3.3, wait=3.0)
    button("left", secs=3.3, wait=5.0)
    check("11. left held over a recording: a new recording, the one before it saved",
          "standby: the left button held: New" in since() and since().count("a voice memo saved") == 1 and since().count("record: listening") == 2
          and "a session's dock: recording" in since().split("a voice memo saved")[-1] and "state=standby " in d.cmd("status"), since()[-500:])
finally:
    s.close(); d.close()

# ---- the headset's own button, a session begun awake that goes into standby and comes out, and one left alone ----
d, s = slate(idle_ms=8000)
try:
    s._line("headset 2"); time.sleep(3.0)
    check("12. awake, the headset's button held: Journal's notebook records", s.logged("record: listening") and not s.logged("a session's dock"), s.logtext()[-300:])
    n = len(s.logtext())
    since = lambda: s.logtext()[n:]
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    check("13. a tap of the power button: the session stays in front, drawn as standby's",
          "standby: the power button" in since() and "a session's dock: recording" in since() and "open standby\n" not in since(), since()[-300:])
    s._line("headset 2"); time.sleep(1.5)
    check("14. the headset's button in standby: muted, as the left button mutes, and the slate stays in standby",
          "a session's dock: muted" in since() and "awake again" not in since() and "state=standby " in d.cmd("status"), since()[-300:])
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    n2 = len(s.logtext())
    s.tap(60, 44, 2.0)   # (‹ Save, the header's: a finger works again)
    check("15. a tap of the power button: awake, and a finger works on the session again",
          "standby: awake again" in since() and "state=active " in d.cmd("status") and "a voice memo saved" in s.logtext()[n2:], s.logtext()[n2:][-300:])
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    n = len(s.logtext())
    s._line("headset 2"); time.sleep(3.0)
    check("16. on standby's face, the headset's button held: a recording, shown in standby",
          "record: listening" in since() and "a session's dock: recording" in since() and "awake again" not in since()
          and "open standby\n" not in since(), since()[-300:])
    button("right", secs=3.3, wait=3.0)
    check("17. right held while it records: put away, the memo saved, the face again",
          "standby: the right button held: Close" in since() and "a voice memo saved" in since() and "open standby\n" in since(), since()[-400:])
    n = len(s.logtext())
    button("left", secs=3.3, wait=3.0)
    button("left", wait=11.0)
    check("18. a muted memo left alone: saved and put away by itself, the face again",
          "a session's dock: muted" in since() and "nothing said in the exchange" in since() and "a voice memo saved" in since()
          and "open standby\n" in since(), since()[-400:])
    n = len(s.logtext())
    button("left", secs=3.3, wait=3.0)
    button("right", wait=2.0)
    s._line("powerkey 1 0 0"); time.sleep(2.0)
    check("19. awake again on a saved memo: the memo's own screen, with its player",
          "a voice memo saved" in since() and "standby: awake again" in since() and "open standby\n" not in since()
          and "its face is under" not in since() and s.sees("Share") and not s.sees("Saved in Journal"), since()[-300:] + " | " + " ".join(s.seen().words())[:200])
finally:
    s.close(); d.close()

# ---- the agent's brief of the memo, as its first turn: shown on the saved memo, and what the chat begins with ----
import fake_llm
llm = fake_llm.start()
a, b = llm.env_lines()
open(f"{tmp}/sec/llm.env", "w").write(a); open(f"{tmp}/sec/claude.env", "w").write(b)
open(f"{tmp}/say", "w").write("It was low tide and the herons were out, use tool: file_brief {}\n")   # (the stand-in model files an empty brief: a note, "Voice memo")
d, s = slate(brief=True)
try:
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    n = len(s.logtext())
    since = lambda: s.logtext()[n:]
    button("left", secs=3.3, wait=3.0)
    button("right", wait=1.0)
    s.wait_for(lambda: "'s brief: note" in since(), 15)
    time.sleep(1.0)
    check("20. right, with the agent's brief on: the memo saved, and its brief comes onto its screen, still in standby",
          "a voice memo saved" in since() and "'s brief: note, \"Voice memo\"" in since() and "Note · Voice memo" in " ".join(s.seen().words())
          and "open standby\n" not in since()
          and since().rstrip().split("a session's dock: ")[-1].startswith("the owner's turn") and "state=standby " in d.cmd("status"),
          since()[-500:] + " | " + " ".join(s.seen().words())[:200])
    button("left", wait=4.0)
    try: h = json.load(open(f"{s.home}/blankslate/held.json"))
    except (OSError, ValueError): h = {}
    c = h.get("llm_hist") or []
    check("21. left: the Agent's chat begun with the memo as the first message and the brief as its answer, the microphone open",
          "journal: continued with the Agent" in since() and "open blankslate" in since() and len(c) == 2 and "herons" in c[0]["content"]
          and "Voice memo" in c[1]["content"] and "talk" in called().split("ended")[-1], since()[-400:] + str(c)[:300])
finally:
    s.close(); d.close(); llm.stop()

# ---- with no Wi-Fi, over an app: a memo saved before its words have come, and the app it was begun over ----
open(f"{tmp}/say", "w").write("\n")   # (nothing is written out as it is said)
d, s = slate(app="demo", online=False)
try:
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    n = len(s.logtext())
    since = lambda: s.logtext()[n:]
    button("left", secs=3.3, wait=3.0)
    button("right", wait=3.0)
    check("22. no Wi-Fi: right saves the memo with its words still to come, and its screen says so",
          "a voice memo saved" in since() and s.sees("Its words come when Wi-Fi is on") and "open standby\n" not in since(),
          since()[-300:] + " | " + " ".join(s.seen().words())[:200])
    button("left", wait=3.0)
    check("23. left on a saved memo with no words to begin a chat with: the microphone opens all the same, on a new recording",
          since().count("record: listening") == 2 and "open blankslate" not in since()
          and since().rstrip().split("a session's dock: ")[-1].startswith("recording"), since()[-400:])
    button("right", secs=3.3, wait=3.0)
    s._line("powerkey 1 0 0"); time.sleep(2.0)
    check("24. right held over a recording begun over an app: the recording is put away and kept, and the app is where it was",
          "standby: the right button held: Close" in since() and since().count("a voice memo saved") == 2
          and "pyapp demo: ended" not in s.logtext() and s.seen().screen == "demo", since()[-400:] + " | " + str(s.seen().screen))
finally:
    s.close(); d.close(); md.close()
    shutil.rmtree(tmp, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
