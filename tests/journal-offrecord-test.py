#!/usr/bin/env python3
"""
tests/journal-offrecord-test.py — Journal's voice memo off the record, on the Mac by real taps, the recorder stood in
for by a script that says what cyberslate-mic says (CYBERSLATE_MIC_CMD) and the Studio's transcription by a server here:
  the recorder is asked to obey "off the record"; at its `off` the gap is kept beside the recording from the cut on;
  On the record sends the recorder back, and its `on` closes the gap; the Continuous switch off pauses; Save: the entry's
  words have the gap's line between what was said before and after; the words fetched again from the recording (which
  has no trace of the gap) get the line back, at the place the recording was cut; the gap's file is the memo's.
Usage: python3 -I tests/journal-offrecord-test.py [BUILD_DIR/cyberslate-host]     (JO_SHOTS=DIR: pictures on the way)
"""
import http.server, json, os, re, shutil, sys, tempfile, threading, time
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
shots = os.environ.get("JO_SHOTS")
ok = []
def check(n, g, why=""):
    ok.append(g); print(("ok   " if g else "FAIL ") + n + ("" if g else f"   {why}"))

# the recording whole, as the transcriber hears it afterwards: the gap is not in it, the words run on (cut at 3.3 s)
HEARD = [("We", 0.4), ("agreed", 0.8), ("on", 1.2), ("the", 1.5), ("budget.", 1.9), ("Okay", 2.8), ("Next", 3.5), ("item", 3.9), ("is", 4.2), ("lunch.", 4.5)]
got = {"n": 0}
class H(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length", 0)))
        got["n"] += 1
        text = " ".join(w for w, _ in HEARD)
        out = json.dumps({"text": text, "sentences": [{"text": text, "start": HEARD[0][1], "end": HEARD[-1][1] + 0.3,
                          "tokens": [{"text": " " + w, "start": t, "end": t + 0.25} for w, t in HEARD]}]}).encode()
        self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    def log_message(self, *a): pass
srv = http.server.HTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()

tmp = tempfile.mkdtemp(prefix="jo-")
os.makedirs(f"{tmp}/sec")
with open(f"{tmp}/sec/voice.env", "w") as f: f.write("API_KEY=test-key\nTRANSCRIBE_URL=http://127.0.0.1:%d/t\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n" % srv.server_port)   # (never the real Studio with a stand-in key)
mic = f"{tmp}/mic"
# the recorder's lines, as cyberslate-mic says them: at `resume` the words before, `off`, the final cut before the
# phrase, `cut`; at `onrecord` `on` and the words after; at `pause` their final; at `stop` the files and `done`
with open(mic, "w") as f: f.write('''#!/bin/sh
[ "$1" = record ] || exit 2
echo "env offrecord=$MIC_OFFRECORD stream=$MIC_STREAM rec=$MIC_SAY_REC off=$MIC_SAY_OFF" >> '%s/mic-env'
sleep 0.3; echo rec; echo stream_on
[ -n "$MIC_PAUSED" ] && [ "$MIC_PAUSED" != 0 ] && echo paused
while read l; do
	echo "cmd $l" >> '%s/mic-cmds'
	case "$l" in
		resume) echo resumed; sleep 0.3; printf 'partial We agreed on\\tthe budget.\\n'; sleep 0.5
			printf 'partial We agreed on the budget. Okay\\toff the\\n'; sleep 0.5
			echo off; sleep 0.2; echo stream_miss; echo "final 0 3300 We agreed on the budget. Okay"; echo "cut 3300" ;;
		onrecord) echo on; sleep 0.3; printf 'partial Next item\\tis\\n' ;;
		pause) echo "final 3300 5000 Next item is lunch."; echo paused ;;
		stop) break ;;
	esac
done
''' % (tmp, tmp) + '''python3 -I -c "
import os, struct, sys
n = 80000
for o in sys.argv[1:]:
    f = os.fdopen(int(o[1:]), 'wb') if o[:1] == '@' else open(o, 'wb')
    f.write(b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))" "$2" $4
echo "done 5.0"
''')
os.chmod(mic, 0o755)
s = drive.Slate("journal", host=host, env={"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": mic, "CYBERSLATE_SECRETS": f"{tmp}/sec", "CYBERSLATE_WIFI_IF": "lo0"},
                files={"journal/settings.conf": "brief=0\n"})   # (no agent's brief here: tests/journal-brief-test.py has it)
jf, ad = f"{s.home}/journal/journal.jsonl", f"{s.home}/journal/audio"
def entries(): return [json.loads(l) for l in open(jf) if l.strip()]
def read(p):
    try: return open(p).read()
    except OSError: return ""
def gaps():
    fs = [f for f in os.listdir(ad) if f.endswith(".gaps.json")] if os.path.isdir(ad) else []
    return json.load(open(f"{ad}/{fs[0]}")) if fs else None
NEW = 1                                  # pyapps/journal/main.py's id for the list's +, which has no words
try:
    before = len(entries()) if os.path.exists(jf) else 0
    s.press_id(NEW, 1.2)                     # + : a new entry
    s.press("Voice memo", 1.5)               # the recording's screen, paused
    check("the recorder is asked to obey off the record, with the clips it answers by", re.search(r"offrecord=1 stream=1 rec=\S+/spoken/recording\.wav off=\S+/spoken/off-the-record\.wav", read(f"{tmp}/mic-env")) is not None, read(f"{tmp}/mic-env"))
    s.press("Continuous: Off", 0.4)          # the switch, to On -> the recorder says its lines
    check("off the record is noted", s.wait_log("journal: off the record", 6))
    check("… and the cut: the gap is kept beside the recording at once, still open", s.wait_for(lambda: gaps() == [{"at": 3300, "from": gaps()[0]["from"], "to": ""}] if gaps() else False, 6), gaps())
    time.sleep(0.8)
    if shots: s.shot(f"{shots}/off.png")
    s.press("On the record", 1.2)            # (under the bar, at the right)
    check("On the record sends the recorder back", "cmd onrecord" in read(f"{tmp}/mic-cmds"), read(f"{tmp}/mic-cmds"))
    check("… and its `on` closes the gap", s.wait_for(lambda: bool(gaps()) and re.fullmatch(r"\d\d:\d\d", gaps()[0].get("to", "")) is not None, 6), gaps())
    if shots: s.shot(f"{shots}/on.png")
    s.press("Continuous: On", 0.8)           # the switch, to Off: paused, the words after it final
    s.back(2.5)                              # ‹ Save
    e = entries()
    v = e[-1] if len(e) == before + 1 else {}
    LINE = r"■■ OFF THE RECORD · \d+:\d\d(–\d+:\d\d)? [AP]M ■■"
    check("the entry's words have the gap's line between what was said before and after",
          re.fullmatch(r"We agreed on the budget\. Okay\n---\n" + LINE + r"\n---\nNext item is lunch\.", v.get("text", "")) is not None, v.get("text"))
    check("its words are fetched again from the recording (their times), and the line is put back where it was cut",
          s.wait_for(lambda: entries()[-1].get("heard") == 1 and got["n"] >= 1, 10) and
          re.fullmatch(r"We agreed on the budget\. Okay\n---\n" + LINE + r"\n---\nNext item is lunch\.", entries()[-1].get("text", "")) is not None, (got, entries()[-1]))
    mv = entries()[-1].get("audio", "?")
    check("the gap's file is the memo's", os.path.exists(f"{ad}/{mv[:-4]}.gaps.json") and os.path.exists(f"{ad}/{mv[:-4]}.words.json"))
    time.sleep(1.0)
    if shots: s.shot(f"{shots}/list.png")
    check("nothing crashed", not s.logged("CRASH") and not s.logged("Traceback"), s.logtext()[-600:])
finally:
    s.close()
    shutil.rmtree(tmp, ignore_errors=True)
print("journal-offrecord-test:", "ok" if all(ok) else "FAILED")
sys.exit(0 if all(ok) else 1)
