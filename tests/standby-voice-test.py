#!/usr/bin/env python3
"""
tests/standby-voice-test.py — a whole voice exchange in standby, by the front buttons alone (docs/device-contract.md,
"Quick entry"): cyberslate-host against the real cyberslate-powerd-host, a stand-in Bluetooth daemon with a headset
connected, and the recorder, the transcriber and the call each stood in for by a script here.
  left held on the face: Journal's notebook records, shown in standby, no face over it, and the dock shows Done
  alone; right: the turn ends (the recorder paused), and the dock shows Send and Hang up; right again: sent to the
  Assistant, whose call begins with those words, still in standby; left while it answers: interrupted, a turn asked
  for; right twice, quickly: ended and sent; the headset gone: the call ends; right held: hung up, both closed,
  the face again.
Usage: python3 -I tests/standby-voice-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server, os, shutil, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
sys.argv = [sys.argv[0], HOST]
sys.path.insert(0, os.path.join(ROOT, "tests"))
import drive
from mock_daemons import MockDaemons

src = open(os.path.join(ROOT, "tests/powerd-test.py")).read()   # (the daemon's stand-in device: powerd-test.py's)
ns = {"__name__": "powerd_fixture", "__file__": os.path.join(ROOT, "tests/powerd-test.py")}
exec(compile(src[:src.index("# ---- Run all tests ----")], "powerd-test.py", "exec"), ns)
MockPowerd, check, ok = ns["MockPowerd"], ns["check"], ns["ok"]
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
# the recorder: it hears a few words, is paused and resumed, and writes its two files when stopped or sent
open(f"{tmp}/mic", "w").write('''#!/bin/sh
[ "$1" = record ] || exit 2
sleep 0.3; echo rec
sleep 0.5; echo "partial It was low tide and the herons were out"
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
''' % tmp)
# the call: it answers what it is first given at some length, hears a turn when asked for one, and answers a send
open(f"{tmp}/call.py", "w").write('''
import sys, threading
log = open(sys.argv[1], "a")
def say(l): print(l, flush=True)
while True:
    l = sys.stdin.readline()
    if not l: break
    log.write(l); log.flush()
    l = l.strip()
    if l == "end": break
    if l.startswith("first "):
        say("state thinking"); say("state speaking"); say("agent Low tide is a good time for herons.")
        threading.Timer(8.0, lambda: say("state listening")).start()   # (still speaking when it is interrupted)
    if l == "talk": say("state hearing"); say("partial and then the rain")
    if l == "pause": say("heard and then the rain came"); say("state listening")
    if l == "send": say("state thinking"); say("state speaking"); say("agent And the rain brings the frogs out."); say("state listening")
say("ended")
''')
open(f"{tmp}/call", "w").write('#!/bin/sh\nexec python3 -I "%s/call.py" "%s/call.log" "$@"\n' % (tmp, tmp))
for f in ("mic", "call"): os.chmod(f"{tmp}/{f}", 0o755)
called = lambda: open(f"{tmp}/call.log").read() if os.path.exists(f"{tmp}/call.log") else ""
mic_cmds = lambda: open(f"{tmp}/mic-cmds").read() if os.path.exists(f"{tmp}/mic-cmds") else ""

md = MockDaemons(f"{tmp}/socks", bt_state=2,
                 bt_slots=[{"addr": "AA:BB:CC:DD:EE:FF", "conn": 1, "a2dp": 1, "hfp": 1, "vol": 60, "batt": 80, "name": "Test Buds"}])


def slate():
    d = MockPowerd(extra_env={"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "600000", "CYBERSLATE_POWERD_STANDBY_LIGHT_MS": "600000"})
    s = drive.Slate("apps", host=HOST, wait=4.0, env=dict(
        md.env(), CYBERSLATE_POWERD_SOCK=d.sock_path, CYBERSLATE_PAGEKEYS="1", CYBERSLATE_HEADSET="60 100 1 6",
        CYBERSLATE_MIC_CMD=f"{tmp}/mic", CYBERSLATE_SECRETS=f"{tmp}/sec", CYBERSLATE_WIFI_IF="lo0", CYBERSLATE_FAKE_IP="10.0.0.5",
        CYBERSLATE_CALL_CMD=f"{tmp}/call"))
    os.makedirs(f"{s.home}/journal", exist_ok=True)
    open(f"{s.home}/journal/settings.conf", "w").write("brief=0\n")   # (no agent's brief of the memo here)
    return d, s


def button(which, secs=0.05, wait=1.0):
    s._line(f"pagebtn {which} 1 0 0"); time.sleep(secs); s._line(f"pagebtn {which} 0 0 0"); time.sleep(wait)


d, s = slate()
try:
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    n = len(s.logtext())
    since = lambda: s.logtext()[n:]
    button("left", secs=0.9, wait=3.0)
    check("1. left held on the face: Journal's notebook records, shown in standby with no face over it",
          "standby: the left button held: Record" in since() and "record: listening" in since() and "open standby\n" not in since()
          and "a session's dock: recording" in since(), since()[-400:])
    button("right", wait=1.5)
    check("2. right: the turn ends, the recorder paused and nothing sent, and the dock now has Send",
          "standby: the right button: Done" in since() and "pause" in mic_cmds() and "sent to Assistant" not in since()
          and "a session's dock: paused, to Send" in since(), mic_cmds() + since()[-300:])
    button("right", wait=3.5)
    check("3. right again: sent to the Assistant, whose call begins with the words, the slate in standby throughout",
          "standby: the right button: Send" in since() and "journal: sent to Assistant" in since() and "first It was low tide and the herons were out" in called()
          and "open standby\n" not in since() and "awake again" not in since() and "state=standby " in d.cmd("status")
          and "a session's dock: the agent answering" in since().split("open assistant")[-1],   # (drawn as standby's from its start)
          since()[-400:] + called())
    button("left", wait=2.0)
    check("4. left while it answers: interrupted, a turn asked for", "talk" in called(), called())
    button("right", wait=0.12); button("right", wait=2.5)   # (the second before the dock could be drawn again)
    check("5. right twice, quickly: the turn ended and sent", called().count("pause") == 1 and "send" in called().split("pause")[-1], called())
    with md.lock:
        md.bt_slots[0]["conn"], md.bt_state = 0, 1
    s._line("radio 401")   # (the daemon's `event state ON`: on, and nothing connected)
    time.sleep(3.0)
    check("6. the headset goes while the call is on: the call ends (it has no voice and no microphone without it)",
          "call: the headset has gone: the call ends" in since() and "call: ended (Assistant)" in since(), since()[-400:])
    with md.lock:
        md.bt_slots[0]["conn"], md.bt_state = 1, 2
    s._line("radio 402")
    button("left", wait=3.0)
    check("7. the headset back, left on the chat whose call ended: the same chat goes on in a new call",
          since().count("call: Assistant (") == 2 and since().count("open assistant") == 1, since()[-400:])
    button("right", secs=0.9, wait=2.5)
    check("8. right held: hung up, the chat and the recording under it both closed, standby's face again",
          "standby: the right button held: Hang up" in since() and "pyapp assistant: ended" in since()
          and "pyapp journal: ended" in since() and "open standby\n" in since(), since()[-400:])
finally:
    s.close(); d.close()

# ---- the headset's own button, and a session begun awake that goes into standby and comes out ----
d, s = slate()
try:
    s._line("headset 2"); time.sleep(3.0)
    check("9. awake, the headset's button held: Journal's notebook records", s.logged("record: listening") and not s.logged("a session's dock"), s.logtext()[-300:])
    n = len(s.logtext())
    since = lambda: s.logtext()[n:]
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    check("10. a tap of the power button: the session stays in front, drawn as standby's",
          "standby: the power button" in since() and "a session's dock: recording" in since() and "open standby\n" not in since(), since()[-300:])
    s._line("headset 2"); time.sleep(1.5)
    check("11. the headset's button in standby: its turn ends, and the slate stays in standby",
          "a session's dock: paused" in since() and "awake again" not in since() and "state=standby " in d.cmd("status"), since()[-300:])
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    n2 = len(s.logtext())
    s.tap(60, 44, 2.0)   # (‹ Save, the header's: a finger works again)
    check("12. a tap of the power button: awake, and a finger works on the session again",
          "standby: awake again" in since() and "state=active " in d.cmd("status") and "a voice memo saved" in s.logtext()[n2:], s.logtext()[n2:][-300:])
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    n = len(s.logtext())
    s._line("headset 2"); time.sleep(3.0)
    check("13. on standby's face, the headset's button held: a recording, shown in standby",
          "record: listening" in since() and "a session's dock: recording" in since() and "awake again" not in since()
          and "open standby\n" not in since(), since()[-300:])
    button("right", secs=0.9, wait=1.5)   # (while it records the dock has Done alone: a long press is a press)
    button("right", secs=0.9, wait=3.0)
    check("14. right, then right held: the turn ended, then hung up, the memo saved, the face again",
          "standby: the right button: Done" in since() and "standby: the right button held: Hang up" in since()
          and "a voice memo saved" in since() and "open standby\n" in since(), since()[-400:])
finally:
    s.close(); d.close(); md.close()
    shutil.rmtree(tmp, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
