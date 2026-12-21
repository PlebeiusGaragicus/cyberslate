#!/usr/bin/env python3
"""
tests/journal-voice-test.py — Journal's voice memos on the Mac by real taps, the
recorder and the player stood in for by scripts (CYBERSLATE_MIC_CMD, CYBERSLATE_PLAY_CMD) and ABVStudio's transcription by a
server here (voice.env's TRANSCRIBE_URL; Wi-Fi "online": CYBERSLATE_WIFI_IF=lo0):
  + (a new entry), a few words typed, Voice memo: the recording starts, the glyph moves with the voice (the layer's
  frames, A2, unwaited; none while the voice doesn't change); Stop: one flash, an entry with those words, its
  recording in audio/, its length; its words come and follow what was typed (heard); the list shows it; opened (a
  memo's own screen: no keyboard), Play plays it, its words open whole; the bin asks in a card, whose Delete takes
  the entry and its recording. The entry is in the file from the recording's start ("rec"); one left "rec" by a cut
  (a dead battery) is mended when Journal opens and its words fetched by themselves. The headset's voice button over
  another app records a memo; again: it is saved, with Wi-Fi or none, no card. The power button while a memo records: it stops and is saved.
Usage: python3 -I tests/journal-voice-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server, json, os, struct, sys, threading, time
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)

got = {}
class H(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        if got.get("delay"): time.sleep(got["delay"])
        got["auth"], got["wav"] = self.headers.get("Authorization", ""), b"RIFF" in body and b"WAVE" in body
        out = b"It was low tide and the herons were out.\n"
        if b'name="response_format"' in body and b"\r\n\r\nndjson" in body:   # (times asked for: Parakeet's JSON, a word every 0.2 s)
            got["times"] = got.get("times", 0) + 1
            ws = "It was low tide and the herons were out.".split()
            out = json.dumps({"text": " ".join(ws), "sentences": [{"text": " ".join(ws), "start": 0.1, "end": 0.1 + 0.2 * len(ws),
                              "tokens": [{"text": " " + w, "start": 0.1 + 0.2 * i, "end": 0.28 + 0.2 * i} for i, w in enumerate(ws)]}]}).encode()
        self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    def log_message(self, *a): pass
srv = http.server.HTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()

import shutil, tempfile
tmp = tempfile.mkdtemp(prefix="jv-")
os.makedirs(f"{tmp}/sec")
with open(f"{tmp}/sec/voice.env", "w") as f: f.write("API_KEY=test-key\nTRANSCRIBE_URL=http://127.0.0.1:%d/t\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n" % srv.server_port)   # (VOICE_URL: never the real Studio with a stand-in key)
mic, play = f"{tmp}/mic", f"{tmp}/play"
# (with MIC_WAVE, as the real one: a `wave` line every 0.18 s, a loud voice and a quiet one in turn for 5 s, then
# the same line over and over: a voice that doesn't change)
LOUD = "wave 99 8 6 16 30 43 54 89 93 51 71 96 99 77 54 26 20 16 7 6 3"
QUIET = "wave 19 13 10 11 19 11 18 17 13 12 14 12 15 13 15 13 10 9 13 18 13"
with open(mic, "w") as f: f.write('''#!/bin/sh
[ "$1" = record ] || exit 2
echo started >> '%s/mic-starts'
sleep 0.4; echo rec
[ -n "$MIC_PAUSED" ] && [ "$MIC_PAUSED" != 0 ] && echo paused
[ -n "$MIC_WAVE" ] && { { for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14; do echo "%s"; sleep 0.18; echo "%s"; sleep 0.18; done; while :; do echo "%s"; sleep 0.18; done; } & }
WPID=$!
while read l; do
	echo "cmd $l" >> '%s/mic-cmds'
	case "$l" in
		pause) echo paused ;;
		resume) echo resumed ;;
		stop) break ;;
	esac
done
[ -n "$MIC_WAVE" ] && kill $WPID 2>/dev/null
''' % (tmp, LOUD, QUIET, QUIET, tmp) + '''python3 -I -c "
import os, struct, sys
n = 32000
o = sys.argv[1]
f = os.fdopen(int(o[1:]), 'wb') if o[:1] == '@' else open(o, 'wb')   # (cyberslate hands it the file open: @FD)
f.write(b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))
if len(sys.argv) > 2:   # (the cleaned copy: the same length)
    o = sys.argv[2]
    f = os.fdopen(int(o[1:]), 'wb') if o[:1] == '@' else open(o, 'wb')
    f.write(b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))" "$2" $4
echo "done 2.0"
''')
with open(play, "w") as f: f.write('''#!/bin/sh
echo ready
while read a b c; do [ "$a" = go ] && { sleep 0.6; echo "pos 0 1000"; sleep 0.6; echo end; }; done
''')
os.chmod(mic, 0o755); os.chmod(play, 0o755)
s = drive.Slate("journal", host=host, env={"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": mic, "CYBERSLATE_PLAY_CMD": play,
                                           "CYBERSLATE_SECRETS": f"{tmp}/sec", "CYBERSLATE_WIFI_IF": "lo0"})
jf, ad = f"{s.home}/journal/journal.jsonl", f"{s.home}/journal/audio"
os.makedirs(f"{s.home}/journal", exist_ok=True)
open(f"{s.home}/journal/settings.conf", "w").write("brief=0\n")   # (no agent's brief here: tests/journal-brief-test.py has it)
def entries(): return [json.loads(l) for l in open(jf) if l.strip()]
open(f"{s.home}/touchlog", "w").close()   # (the touch recorder: every refresh in logs/touch.txt; looked for every 2 s)
time.sleep(2.2)
def upds():   # the refreshes so far: [waveform, ("flash",) "x,y", "WxH", …]
    try: return [l.split("upd #", 1)[1].split()[1:] for l in open(f"{s.home}/logs/touch.txt") if "upd #" in l]
    except OSError: return []
before = len(entries())
s.tap(534, 44, 1.2)                      # + : a new entry
s.type("by the river")
s.tap(460, 44, 1.2)                      # Voice memo (at the header's right) -> opens full-screen NotebookScreen in State A (Paused)
check("the recording starts", s.logged("record: listening"))
r = entries()[-1] if len(entries()) == before + 1 else {}
check("its entry is in the file from the start", r.get("rec") == 1 and r.get("text") == "by the river" and r.get("audio", "").endswith(".wav"))
# Toggle Continuous: On (Row 1 left pill at x=130, y=861) -> resumes warm SCO & shows living A2 glyph
s.tap(130, 861, 0.4)
time.sleep(2.8)                          # (no frame lands on the ink of what was typed: up to 2 s by ui.c's estimates)
a2 = [u for u in upds() if u[0] == "A2"]
check("the glyph moves with the voice: its dots alone, in A2 (%d frames)" % len(a2),
      len(a2) >= 3 and all(int(u[2].split("x")[0]) < 900 and int(u[2].split("x")[1]) < 320 for u in a2))
time.sleep(3.0)                          # (the voice the same from here on)
n1 = len([u for u in upds() if u[0] == "A2"])
time.sleep(1.2)
n2 = len([u for u in upds() if u[0] == "A2"])
check("a voice that doesn't change: no frames (%d, then %d)" % (n1, n2), n2 == n1)
s.shot(os.environ["JV_SHOTS"] + "/recording.png") if os.environ.get("JV_SHOTS") else None
# Tap Done (State C right button at x=649, y=950) -> pauses cleanly into State A without closing
s.tap(649, 950, 0.8)
cmds_txt = open(f"{tmp}/mic-cmds").read() if os.path.exists(f"{tmp}/mic-cmds") else ""
check("Done pauses warm SCO without closing", "cmd resume" in cmds_txt and "cmd pause" in cmds_txt and entries()[-1].get("rec") == 1)
# State A -> State B: press Push to talk and drag finger across the screen before lifting!
s.swipe(250, 950, 500, 300, 1.0, steps=6)
cmds_txt2 = open(f"{tmp}/mic-cmds").read() if os.path.exists(f"{tmp}/mic-cmds") else ""
check("PTT hold + screen-wide drag resumes and pauses on lift", cmds_txt2.count("cmd resume") >= 2 and cmds_txt2.count("cmd pause") >= 2)
# Tap ‹ Save (top-left header pill at x=80, y=44) -> stops, flashes, saves, and returns
s.tap(80, 44, 2.5)
u = upds()
last = max([i for i, x in enumerate(u) if x[0] == "A2"] or [0])
check("Save: one flash of the whole screen takes the glyph's traces", any(x[:2] == ["GC16", "flash"] and x[3] == "1072x1448" for x in u[last:]))
e = entries()
v = e[-1] if len(e) == before + 1 else {}
check("an entry with what was typed, its recording and its length", v.get("text", "").startswith("by the river") and v.get("audio", "").endswith(".wav") and v.get("secs") == 2.0)
check("the recording is in audio/, and its cleaned copy beside it (the recorder asked for one)", bool(v.get("audio")) and os.path.exists(f"{ad}/{v.get('audio')}")
      and os.path.getsize(f"{ad}/{v.get('audio', '?')[:-4]}.kindle.wav") == 44 + 64000)
check("no second entry of the typed words", sum(1 for x in e if x.get("text", "").startswith("by the river")) == 1)
t = time.time()
while time.time() - t < 8 and not entries()[-1].get("heard"): time.sleep(0.3)
v = entries()[-1]
check("its words came, after what was typed", v.get("heard") == 1 and v.get("text") == "by the river\nIt was low tide and the herons were out.")
check("the key went on the request, the recording with it", got.get("auth") == "Bearer test-key" and got.get("wav") is True)
mv = v.get("audio", "?")
wj = json.load(open(f"{ad}/{mv[:-4]}.words.json")) if os.path.exists(f"{ad}/{mv[:-4]}.words.json") else []
check("… its words' times asked for and kept (a sentence, nine words, ms)", got.get("times", 0) >= 1 and len(wj) == 1 and len(wj[0]["words"]) == 9
      and wj[0]["words"][6][0] == "herons" and wj[0]["words"][6][1] == 1300)
check("back in the list", s.logged("open journal") and not s.logged("CRASH"))
time.sleep(2.0)                          # (the note "Saved in Journal" gone: a tap on it only closes it)
s.tap(400, 180, 1.2)                     # the entry (the newest: the first row)
s.tap(594, 163, 0.9)                     # ⏯ (the compact player's)
check("it plays", s.logged("play: ") and s.logged("hold: playing on (a voice memo)"))
check("… its cleaned copy is what plays", s.logged(".kindle.wav"))
time.sleep(1.2)
s.shot(os.environ["JV_SHOTS"] + "/memo.png") if os.environ.get("JV_SHOTS") else None
time.sleep(1.5)
s.tap(379, 270, 1.2)                     # its words' box: they have times, so they open (Read along)
check("its words open to read along", s.logged("journal: its words, to read along"))
s.shot(os.environ["JV_SHOTS"] + "/words.png") if os.environ.get("JV_SHOTS") else None
s.tap(int(os.environ.get("JV_HX", 450)), int(os.environ.get("JV_HY", 208)), 1.2)   # "herons"
check("a word tapped: played from it (1.3 s, a breath before)", s.logged("journal: played from a word at 1.3 s"))
s.shot(os.environ["JV_SHOTS"] + "/words-playing.png") if os.environ.get("JV_SHOTS") else None
s.tap(40, 44, 1.0)                       # ‹ back to the memo
time.sleep(1.2)
s.tap(534, 44, 1.0); s.tap(534, 44, 1.0)   # the bin (in the header), and the same spot again (beside the card: it closes)
check("the bin twice in the same spot: nothing deleted", len(entries()) == before + 1 and sorted(os.listdir(ad)) == sorted([mv, mv[:-4] + ".kindle.wav", mv[:-4] + ".words.json"]))
s.tap(534, 44, 1.0); s.tap(519, 812, 1.2)   # the bin; the card's Delete
check("the card's Delete: the entry and its recording, its copy and its times", len(entries()) == before and not os.listdir(ad))
# a memo cut short (the slate died while it recorded): its entry still "rec", its header 2 s behind the file
n = 16000 * 3
with open(f"{ad}/V-20261130-090000.wav", "wb") as f:
    f.write(b"RIFF" + struct.pack("<I", 36 + 32000) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16)
            + b"data" + struct.pack("<I", 32000) + bytes(2 * n))
os.utime(f"{ad}/V-20261130-090000.wav", (time.time() - 60, time.time() - 60))
with open(jf, "a") as f: f.write(json.dumps({"date": "2026-11-30", "time": "09:00", "text": "", "audio": "V-20261130-090000.wav", "secs": 0, "rec": 1}) + "\n")
seed2 = f"{tmp}/seed2"
shutil.copytree(s.home, seed2, ignore=shutil.ignore_patterns("logs"))
print(s.logtext()[-1800:]) if not all(ok) else None
s.close()
s = drive.Slate("journal", host=host, seed=seed2, env={"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": mic, "CYBERSLATE_PLAY_CMD": play,
                                                       "CYBERSLATE_SECRETS": f"{tmp}/sec", "CYBERSLATE_WIFI_IF": "lo0"})
jf = f"{s.home}/journal/journal.jsonl"
t = time.time()
while time.time() - t < 8 and not any(x.get("heard") for x in entries() if x.get("audio") == "V-20261130-090000.wav"): time.sleep(0.3)
m = [x for x in entries() if x.get("audio") == "V-20261130-090000.wav"]
m = m[0] if m else {}
with open(f"{s.home}/journal/audio/V-20261130-090000.wav", "rb") as f: h = f.read(44)
check("mended as Journal opens: its length from the file, the header put right", not m.get("rec") and m.get("secs") == 3.0 and struct.unpack("<I", h[40:44])[0] == 2 * n)
check("and its words fetched by themselves (Wi-Fi up)", m.get("heard") == 1 and "herons" in m.get("text", ""))
print(s.logtext()[-1800:]) if not all(ok) else None
s.close()
# the headset's voice button over another app (Pink Noise): a memo recorded over it; the button again: saved, back there
s = drive.Slate("pinknoise", host=host, env={"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": mic, "CYBERSLATE_PLAY_CMD": play,
                                             "CYBERSLATE_SECRETS": f"{tmp}/sec", "CYBERSLATE_WIFI_IF": "lo0"})
jf = f"{s.home}/journal/journal.jsonl"
n0 = len(entries()) if os.path.exists(jf) else 0
def starts(): return open(f"{tmp}/mic-starts").read().count("started") if os.path.exists(f"{tmp}/mic-starts") else 0
m0 = starts()
s._line("headset 2"); time.sleep(2.0)
check("the headset's button: a voice memo, over what was in front", s.logged("journal: the headset's button") and s.logged("record: listening")
      and len(entries()) == n0 + 1 and entries()[-1].get("rec") == 1)
# (the recorder starts at the press, before Journal is up and asks; Journal's request takes it over)
lt = s.logtext()
i0, i1, i2 = lt.find("record: started at the press"), lt.find("journal: a voice memo: opening the microphone"), lt.find("record: taken over from the press")
check("… the recorder started at the press, before Journal asked; its request took that one over (one recorder, not two)",
      0 <= i0 < i1 < i2 and starts() == m0 + 1 and "record: started (" not in lt)
check("… and Journal was told it listens", lt.count("record: listening") == 1)
s._line("headset 2"); time.sleep(1.2)
check("2nd headset press pauses continuous capture without closing",
      s.logged("toggling capture") and entries()[-1].get("rec") == 1 and not s.logged("CRASH"))
s.tap(80, 44, 2.5)   # ‹ Save closes & returns to Pink Noise
h = entries()[-1] if os.path.exists(jf) else {}
check("‹ Save after pause: saved, and back to what was in front", not h.get("rec") and h.get("secs") == 2.0 and s.logged("record: 2.0 s written")
      and not s.logged("CRASH"))
wav = f"{s.home}/journal/audio/{h.get('audio', '?')}"
check("… the recording is under the name Journal gave it, whole, and nothing is left of the early file",
      os.path.exists(wav) and os.path.getsize(wav) == 44 + 64000 and not os.path.exists(f"{s.home}/journal/.early.wav")
      and os.path.getsize(wav[:-4] + ".kindle.wav") == 44 + 64000 and not os.path.exists(f"{s.home}/journal/.early-copy.wav"))
ok_shot = s.shot(f"{tmp}/after.png")
# the headset's button pressed again while Journal stayed up finishing the first memo's transcription: reopening a
# still-running app must honour its deep link (`goto record`) and take over the early press-recorder
got["delay"] = 2.5
s._line("headset 2"); time.sleep(1.8)
s.tap(80, 44, 0.8)   # ‹ Save closes NotebookScreen while transcribe is still in flight -> stays up
n_re = len(entries())
take_before = s.logtext().count("record: taken over from the press")
s._line("headset 2"); time.sleep(1.8)
lt = s.logtext()
check("reopened while staying up in background: headset button still opens voice memo and takes over the early recorder",
      "opened again (it was still running, goto record)" in lt
      and lt.count("record: taken over from the press") == take_before + 1
      and "no app asked for it" not in lt
      and len(entries()) == n_re + 1 and entries()[-1].get("rec") == 1)
got["delay"] = 0
s.tap(80, 44, 2.5)   # ‹ Save
h2 = entries()[-1] if os.path.exists(jf) else {}
check("… and the second memo saves cleanly too", not h2.get("rec") and h2.get("secs") == 2.0 and not s.logged("CRASH"))
print(s.logtext()[-2500:]) if not all(ok) else None
s.close()
# the same with no Wi-Fi: offline notebook saves cleanly on ‹ Save and closes back
s = drive.Slate("pinknoise", host=host, env={"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": mic, "CYBERSLATE_PLAY_CMD": play,
                                             "CYBERSLATE_SECRETS": f"{tmp}/sec"})
jf = f"{s.home}/journal/journal.jsonl"
n0 = len(entries()) if os.path.exists(jf) else 0
s._line("headset 2"); time.sleep(2.0)
s.tap(80, 44, 3.0)   # ‹ Save
h = entries()[-1] if os.path.exists(jf) and len(entries()) == n0 + 1 else {}
check("no Wi-Fi: saved on ‹ Save with no card, Journal closed again", not h.get("rec") and h.get("secs") == 2.0 and s.logged("open toast")
      and s.logged("pyapp journal: ended") and not s.logged("CRASH"))
print(s.logtext()[-2500:]) if not ok[-1] else None
# stray gestures while a memo records must never cancel recording: a swipe right and the swipe down home leave it recording
s._line("headset 2"); time.sleep(2.0)
n1 = len(entries())
s.swipe(200, 500, 650, 500, 0.8)
t0 = s.logtext().count("open toast")
s.swipe(379, 30, 379, 400, 0.4, steps=10)
if os.environ.get("SHOTS"): s.shot(os.environ["SHOTS"] + "/voice-swipe-up-note.png", wait=0.1)
check("…the swipe down says so: Recording in progress (a note, its words whole)", s.logtext().count("open toast") == t0 + 1)
time.sleep(2.8)   # (past the note)
h = entries()[-1]
check("a swipe right and the swipe down home: still recording", h.get("rec") == 1 and len(entries()) == n1
      and s.logged("a recording is on, it goes on") and not s.logged("home: a swipe down from the top edge over journal\n"))
# power button while recording: stops active capture (State C -> State A Paused) without opening Power Shortcuts!
s._line("powerkey 1 0 0 0"); time.sleep(1.2)
check("the power button while recording stops capture into Paused without opening Shortcuts",
      s.logged("power button: active capture stopped") and len(entries()) == n1 and entries()[-1].get("rec") == 1
      and not s.logged("power button: the menu") and not s.logged("CRASH"))
# tapping ‹ Save then saves cleanly and closes!
s.tap(80, 44, 2.5)
h = entries()[-1]
check("‹ Save after power-button pause saves cleanly", not h.get("rec") and h.get("secs") == 2.0 and len(entries()) == n1)
print(s.logtext()[-2500:]) if not all(ok[-3:]) else None
s.close()
# the press with a recorder that fails at once (no headset for calls): Journal gets the fault to show, whichever came
# first (its request taking the early recorder over, or the fault: then the early one is let go and Journal's own
# request starts another, which says the same), and no file is left
bad = f"{tmp}/mic-bad"
with open(bad, "w") as f: f.write("#!/bin/sh\necho started >> '%s/mic-starts'\necho 'err no headset connected for calls'\n" % tmp)
os.chmod(bad, 0o755)
s = drive.Slate("pinknoise", host=host, env={"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": bad, "CYBERSLATE_PLAY_CMD": play,
                                             "CYBERSLATE_SECRETS": f"{tmp}/sec"})
m0 = starts()
s._line("headset 2"); time.sleep(2.5)
lt = s.logtext()
took = "record: taken over from the press" in lt
check("the press, the recorder fails: Journal says why, nothing left behind",
      "record: started at the press" in lt and "journal: the voice memo: No headset connected for calls" in lt
      and starts() == m0 + (1 if took else 2) and (took or "is let go (err no headset connected for calls)" in lt)
      and not os.path.exists(f"{s.home}/journal/.early.wav") and not [f for f in os.listdir(f"{s.home}/journal/audio") if f.startswith(time.strftime("V-%Y%m%d-%H%M"))]
      and "CRASH" not in lt)
print(lt[-2500:]) if not ok[-1] else None
s.close()

# Live tap-to-play words while paused in NotebookScreen (SCO playback without Bluetooth teardown)
play_mic_log = f"{tmp}/play-mic.log"
play_mic = f"{tmp}/mic-play"
with open(play_mic, "w") as f:
    f.write(f'''#!/bin/sh
[ "$1" = record ] || exit 2
sleep 0.2; echo rec
echo "final 0 4200 First recorded thought about the firehouse chili. Second sentence plays when tapped."
while read l; do
    echo "CMD $l" >> "{play_mic_log}"
    case "$l" in
        pause) echo paused ;;
        resume) echo resumed ;;
        play\\ *)
            rest=${{l#play }}
            echo "play_pos ${{rest%% *}}"
            ;;
        play_stop) echo play_done ;;
        stop) break ;;
    esac
done
python3 -I -c "
import os, struct, sys
n = 32000
for o in sys.argv[1:]:
    f = os.fdopen(int(o[1:]), 'wb') if o[:1] == '@' else open(o, 'wb')
    f.write(b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))" "$2" $4
echo "done 2.0"
''')
os.chmod(play_mic, 0o755)
s = drive.Slate("journal", host=host, env={"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": play_mic, "CYBERSLATE_PLAY_CMD": play,
                                           "CYBERSLATE_SECRETS": f"{tmp}/sec", "CYBERSLATE_WIFI_IF": "lo0"})
s._line("headset 2"); time.sleep(2.0)
s._line("headset 2"); time.sleep(0.8)   # pause into State A (tap-to-play enabled)
s.tap(140, 125, 0.8)                   # tap sentence 0 inside bubble -> starts SCO playback bounded to bubble end
pm1 = open(play_mic_log).read() if os.path.exists(play_mic_log) else ""
p1_lines = [ln for ln in pm1.splitlines() if ln.startswith("CMD play ")]
p1_parts = p1_lines[0].split() if p1_lines else []
check("NotebookScreen paused: tapping a transcribed bubble starts SCO playback bounded to bubble end",
      len(p1_lines) == 1 and len(p1_parts) == 4 and int(p1_parts[3]) <= 4200 and s.logged("journal: live play bubble 0 sent 0 at"))
s.tap(360, 165, 0.8)                   # tapping another word while playing re-triggers from that word (never stops)
pm2 = open(play_mic_log).read() if os.path.exists(play_mic_log) else ""
check("NotebookScreen paused: tapping again while playing re-triggers playback at tapped sentence",
      pm2.count("CMD play ") == 2 and "CMD play_stop" not in pm2 and s.logged("journal: live play bubble 0 sent 1 at"))
s.tap(650, 860, 0.8)                   # tapping ■ Stop pill on Row 1 right stops SCO playback
pm3 = open(play_mic_log).read() if os.path.exists(play_mic_log) else ""
check("NotebookScreen paused: tapping ■ Stop pill stops SCO playback",
      pm3.count("CMD play_stop") == 1)
s.tap(140, 125, 0.8)                   # restart playback, then tap blank space below bubbles to stop
s.tap(360, 460, 0.8)
pm4 = open(play_mic_log).read() if os.path.exists(play_mic_log) else ""
check("NotebookScreen paused: tapping empty whitespace below bubbles stops SCO playback",
      pm4.count("CMD play ") == 3 and pm4.count("CMD play_stop") == 2)
s.tap(80, 44, 2.0)
# Without final_words, Pass 2 HTTP whole-WAV pass runs and upgrades e.text cleanly instead of discarding it
t = time.time()
while time.time() - t < 8:
    es = [json.loads(l) for l in open(f"{s.home}/journal/journal.jsonl") if l.strip()] if os.path.exists(f"{s.home}/journal/journal.jsonl") else []
    if es and es[-1].get("heard") == 1:
        break
    time.sleep(0.25)
es = [json.loads(l) for l in open(f"{s.home}/journal/journal.jsonl") if l.strip()] if os.path.exists(f"{s.home}/journal/journal.jsonl") else []
v_up = es[-1] if es else {}
check("fallback Pass 2 upgrades streamed draft to full-WAV transcript and clears redo/head",
      v_up.get("heard") == 1 and v_up.get("text") == "It was low tide and the herons were out."
      and "redo" not in v_up and "head" not in v_up)
s.close()

# Single-pass WS transcription with final_words: writes .words.json directly and skips any second HTTP upload
sp_mic = f"{tmp}/mic-singlepass"
sp_json = json.dumps({
    "type": "final", "seq": 1, "text": "Developing new user interface.",
    "sentences": [{
        "text": "Developing new user interface.", "start": 0.1, "end": 1.8,
        "tokens": [
            {"text": " Developing", "start": 0.1, "end": 0.6},
            {"text": " new", "start": 0.6, "end": 0.8},
            {"text": " user", "start": 0.9, "end": 1.2},
            {"text": " interface.", "start": 1.2, "end": 1.8},
        ]
    }]
}, separators=(",", ":"))
with open(sp_mic, "w") as f:
    f.write(f'''#!/bin/sh
[ "$1" = record ] || exit 2
sleep 0.2; echo rec; echo stream_on
while read l; do
    case "$l" in
        stop) break ;;
    esac
done
printf 'final_words 1000 %s\\n' '{sp_json}'
echo "final 1000 3200 Developing new user interface."
python3 -I -c "
import os, struct, sys
n = 32000
for o in sys.argv[1:]:
    f = os.fdopen(int(o[1:]), 'wb') if o[:1] == '@' else open(o, 'wb')
    f.write(b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))" "$2" $4
echo "done 2.0"
''')
os.chmod(sp_mic, 0o755)
times_before = got.get("times", 0)
s = drive.Slate("journal", host=host, env={"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": sp_mic, "CYBERSLATE_PLAY_CMD": play,
                                           "CYBERSLATE_SECRETS": f"{tmp}/sec", "CYBERSLATE_WIFI_IF": "lo0"})
s._line("headset 2"); time.sleep(1.5)
s.tap(80, 44, 1.8)   # ‹ Save triggers stop -> final_words + final -> done
es = [json.loads(l) for l in open(f"{s.home}/journal/journal.jsonl") if l.strip()] if os.path.exists(f"{s.home}/journal/journal.jsonl") else []
v_sp = es[-1] if es else {}
wp = f"{s.home}/journal/audio/{v_sp.get('audio', '')[:-4]}.words.json"
ws_data = json.load(open(wp)) if v_sp.get("audio") and os.path.exists(wp) else []
check("single-pass WS writes .words.json directly with offset timestamps",
      v_sp.get("heard") == 1 and v_sp.get("text") == "Developing new user interface."
      and "---" not in (v_sp.get("text") or "")
      and len(ws_data) == 1 and ws_data[0]["start"] == 1100 and ws_data[0]["words"][0][0] == "Developing")
check("single-pass WS skips redundant HTTP transcription upload",
      got.get("times", 0) == times_before)
s.close()

# Multi-segment PTT recording: exact Parakeet word timestamps on live tap, bubble-bounded end_ms, and '---' divider on save
ms_log = f"{tmp}/ms-mic.log"
ms_mic = f"{tmp}/mic-multiseg"
ms_j1 = json.dumps({
    "type": "final", "seq": 1, "text": "First morning idea.",
    "sentences": [{
        "text": "First morning idea.", "start": 0.2, "end": 1.6,
        "tokens": [
            {"text": " First", "start": 0.2, "end": 0.6},
            {"text": " morning", "start": 0.6, "end": 1.1},
            {"text": " idea.", "start": 1.1, "end": 1.6},
        ]
    }]
}, separators=(",", ":"))
ms_j2 = json.dumps({
    "type": "final", "seq": 2, "text": "Second trail thought.",
    "sentences": [{
        "text": "Second trail thought.", "start": 0.05, "end": 1.9,
        "tokens": [
            {"text": " Second", "start": 0.05, "end": 0.5},
            {"text": " trail", "start": 0.8, "end": 1.2},
            {"text": " thought.", "start": 1.4, "end": 1.9},
        ]
    }]
}, separators=(",", ":"))
with open(ms_mic, "w") as f:
    f.write(f'''#!/bin/sh
[ "$1" = record ] || exit 2
sleep 0.2; echo rec; echo stream_on
printf 'final_words 0 %s\\n' '{ms_j1}'
echo "final 0 3000 First morning idea."
printf 'final_words 3000 %s\\n' '{ms_j2}'
echo "final 3000 6200 Second trail thought."
while read l; do
    echo "CMD $l" >> "{ms_log}"
    case "$l" in
        pause) echo paused ;;
        resume) echo resumed ;;
        play\\ *)
            rest=${{l#play }}
            echo "play_pos ${{rest%% *}}"
            ;;
        play_stop) echo play_done ;;
        stop) break ;;
    esac
done
python3 -I -c "
import os, struct, sys
n = 32000
for o in sys.argv[1:]:
    f = os.fdopen(int(o[1:]), 'wb') if o[:1] == '@' else open(o, 'wb')
    f.write(b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))" "$2" $4
echo "done 6.2"
''')
os.chmod(ms_mic, 0o755)
s = drive.Slate("journal", host=host, env={"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": ms_mic, "CYBERSLATE_PLAY_CMD": play,
                                           "CYBERSLATE_SECRETS": f"{tmp}/sec", "CYBERSLATE_WIFI_IF": "lo0"})
s._line("headset 2"); time.sleep(2.0)
s._line("headset 2"); time.sleep(0.8)   # pause into State A
s.tap(80, 225, 0.8)                    # tap first word of bubble 1 ("Second" at 3050ms) -> clamped >= 3000ms
s.tap(270, 225, 0.8)                   # tap third word of bubble 1 ("thought." at 4400ms) -> exact 4250ms re-trigger
ms_cmds = [ln for ln in (open(ms_log).read().splitlines() if os.path.exists(ms_log) else []) if ln.startswith("CMD play ")]
ms_p0 = ms_cmds[0].split() if len(ms_cmds) > 0 else []
ms_p1 = ms_cmds[1].split() if len(ms_cmds) > 1 else []
check("multi-segment tap clamps start to segment boundary and lands on exact Parakeet word timestamp",
      len(ms_p0) == 4 and int(ms_p0[2]) == 3000 and 4900 <= int(ms_p0[3]) <= 6200
      and len(ms_p1) == 4 and int(ms_p1[2]) == 4250 and int(ms_p1[3]) == int(ms_p0[3]))
s.tap(80, 44, 1.8)                     # ‹ Save
es = [json.loads(l) for l in open(f"{s.home}/journal/journal.jsonl") if l.strip()] if os.path.exists(f"{s.home}/journal/journal.jsonl") else []
v_ms = es[-1] if es else {}
check("multi-segment PTT recording saves '---' horizontal divider between segments",
      v_ms.get("heard") == 1 and v_ms.get("text") == "First morning idea.\n---\nSecond trail thought.")
s.close()

# Trash -> Discard on NotebookScreen sends immediate `abort` (no 15 s commit wait) and deletes entry + WAV
ab_log = f"{tmp}/abort-mic.log"
ab_mic = f"{tmp}/mic-abort"
with open(ab_mic, "w") as f:
    f.write(f'''#!/bin/sh
[ "$1" = record ] || exit 2
sleep 0.2; echo rec; echo stream_on
while read l; do
    echo "CMD $l" >> "{ab_log}"
    case "$l" in
        pause) echo paused ;;
        abort) echo "done 0.0"; exit 0 ;;
        stop|sent) echo "done 1.0"; exit 0 ;;
    esac
done
''')
os.chmod(ab_mic, 0o755)
s = drive.Slate("journal", host=host, env={"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": ab_mic, "CYBERSLATE_PLAY_CMD": play,
                                           "CYBERSLATE_SECRETS": f"{tmp}/sec", "CYBERSLATE_WIFI_IF": "lo0"})
j_before = len([l for l in open(f"{s.home}/journal/journal.jsonl") if l.strip()]) if os.path.exists(f"{s.home}/journal/journal.jsonl") else 0
last_before = open(f"{s.home}/journal/last").read().strip() if os.path.exists(f"{s.home}/journal/last") else ""
s._line("headset 2"); time.sleep(1.5)
s.tap(534, 44, 1.0)   # top-right Trash icon -> blurred Confirm card
s.tap(519, 812, 1.2)  # Discard button on Confirm card
ab_cmds = open(ab_log).read() if os.path.exists(ab_log) else ""
ab_entries = [json.loads(l) for l in open(f"{s.home}/journal/journal.jsonl") if l.strip()] if os.path.exists(f"{s.home}/journal/journal.jsonl") else []
last_after = open(f"{s.home}/journal/last").read().strip() if os.path.exists(f"{s.home}/journal/last") else ""
check("NotebookScreen Discard sends immediate abort to recorder and removes entry without burning #N",
      "CMD abort" in ab_cmds and len(ab_entries) == j_before and not any(x.get("audio") for x in ab_entries) and last_after == last_before)
s.close()

# Online silent Continuous entry: empty `final` shows ephemeral `(no words heard)` bubble; `‹ Save` auto-discards (no ghost memo!)
sil_mic = f"{tmp}/mic-silent"
with open(sil_mic, "w") as f:
    f.write('''#!/bin/sh
[ "$1" = record ] || exit 2
sleep 0.2; echo rec; echo stream_on
while read l; do
    case "$l" in
        pause) echo "final 0 0 "; echo paused ;;
        resume) echo resumed ;;
        stop) break ;;
    esac
done
python3 -I -c "
import os, struct, sys
n = 32000
for o in sys.argv[1:]:
    f = os.fdopen(int(o[1:]), 'wb') if o[:1] == '@' else open(o, 'wb')
    f.write(b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))" "$2" $4
echo "done 2.5"
''')
os.chmod(sil_mic, 0o755)
times_before_sil = got.get("times", 0)
s = drive.Slate("journal", host=host, env={"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": sil_mic, "CYBERSLATE_PLAY_CMD": play,
                                           "CYBERSLATE_SECRETS": f"{tmp}/sec", "CYBERSLATE_WIFI_IF": "lo0"})
j_before_sil = len([l for l in open(f"{s.home}/journal/journal.jsonl") if l.strip()]) if os.path.exists(f"{s.home}/journal/journal.jsonl") else 0
s._line("headset 2"); time.sleep(1.5)
s._line("headset 2"); time.sleep(0.8)   # pause -> empty `final 0 0 ` -> ephemeral `(no words heard)` bubble
s.tap(619, 950, 0.5)                    # Send to Assistant must stay disabled on placeholder bubble
s.tap(80, 44, 1.5)                      # ‹ Save -> online silent entry auto-discarded cleanly
sil_entries = [json.loads(l) for l in open(f"{s.home}/journal/journal.jsonl") if l.strip()] if os.path.exists(f"{s.home}/journal/journal.jsonl") else []
sil_wavs = [fn for fn in os.listdir(f"{s.home}/journal/audio") if fn.endswith(".wav")] if os.path.isdir(f"{s.home}/journal/audio") else []
check("Online silent entry with `(no words heard)` auto-discards on ‹ Save with no ghost entry or HTTP upload",
      len(sil_entries) == j_before_sil and not sil_wavs and got.get("times", 0) == times_before_sil and not s.logged("open assistant"))
s.close(); srv.shutdown(); shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
