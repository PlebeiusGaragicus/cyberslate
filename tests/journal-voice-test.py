#!/usr/bin/env python3
"""
tests/journal-voice-test.py — Journal's voice memo awake, by a finger (pyapps/journal/main.py: NotebookScreen,
VoiceEntryScreen, WordsScreen). The recorder and the player are stood in for by scripts (CYBERSLATE_MIC_CMD,
CYBERSLATE_PLAY_CMD) and the Studio's transcription by a server here (voice.env's TRANSCRIBE_URL).
  A memo cut short (the slate died as it recorded) is mended as Journal opens.
  From a note (+, a few words, Voice memo): the recorder starts with its microphone shut and the entry is in the file
  from then; the Continuous switch and Push to talk open and shut it, the words shown as they are said; ‹ Save keeps
  it at once with what was typed and the words so far, and then its words come again from the whole recording, a
  time to each, under what was typed. Opened, it plays its cleaned copy; Read along has its words whole and plays
  from a word tapped; the bin's Delete takes the entry and every file of the recording.
  Paused, a bubble tapped is played back through the recorder, until Stop or a tap beside the words; pieces that
  came with their words' times are saved with no second pass; Discard aborts the recorder and keeps nothing; a
  recording no words were heard in as it was said is kept as one made with no Wi-Fi is, and its words come from the
  whole recording; a microphone that won't open says why, and Try again opens it.
  Begun by the headset's button over another app: a swipe, and the swipe down that goes Home, leave it recording;
  with no Wi-Fi the dock's action is Save note, and the app is in front again; with Wi-Fi, the button again while
  Journal is still up behind, fetching the last memo's words, begins another.
The rest of a voice memo is held by tests/standby-voice-test.py (standby, the front buttons, the Agent),
tests/sound-test.py (the headset's hold, no microphone), tests/journal-offrecord-test.py (off the record),
tests/voice-capture-test.py (the words at each pause, the player's dock) and tests/journal-brief-test.py (the brief).
Usage: python3 -I tests/journal-voice-test.py [BUILD_DIR/cyberslate-host]
"""
import atexit, http.server, json, os, shutil, struct, sys, tempfile, threading, time
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{ROOT}/tests")
from drive import Slate
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-700:]))
read = lambda p: open(p, errors="replace").read() if os.path.exists(p) else ""

# the transcriber: the recording's words, with a time to each when they are asked for (a word every 0.2 s). While
# `hold` is clear it keeps its answer back.
SAID = "It was low tide and the herons were out."
got, hold = {"n": 0, "times": 0}, threading.Event()
class Transcriber(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        got.update(n=got["n"] + 1, auth=self.headers.get("Authorization", ""), wav=b"RIFF" in body and b"WAVE" in body)
        hold.wait(20)
        out, ws = SAID.encode(), SAID.split()
        if b'name="response_format"' in body and b"\r\n\r\nndjson" in body:
            got["times"] += 1
            out = json.dumps({"text": SAID, "sentences": [{"text": SAID, "start": 0.1, "end": 0.1 + 0.2 * len(ws),
                              "tokens": [{"text": " " + w, "start": 0.1 + 0.2 * i, "end": 0.28 + 0.2 * i} for i, w in enumerate(ws)]}]}).encode()
        self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    def log_message(self, *a): pass
srv = http.server.HTTPServer(("127.0.0.1", 0), Transcriber)
threading.Thread(target=srv.serve_forever, daemon=True).start()

tmp = tempfile.mkdtemp(prefix="jv-")
atexit.register(shutil.rmtree, tmp, ignore_errors=True)
os.makedirs(f"{tmp}/sec")
open(f"{tmp}/sec/voice.env", "w").write(   # (VOICE_URL: nowhere, never the real Studio with a made-up key)
    "API_KEY=test-key\nTRANSCRIBE_URL=http://127.0.0.1:%d/t\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n" % srv.server_port)
# the recorder, as cyberslate-mic speaks: `rec` once it listens (`paused`, started so), an answer to each line it is
# told, and at stop its two files (2 s each) and `done`. What it hears is what say() puts in on-start, on-resume and
# on-pause; with on-fail it says that and ends. How it was started and every line it is told go in mic-cmds.
open(f"{tmp}/mic", "w").write('''#!/bin/sh
[ "$1" = record ] || exit 2
cd '%s'
echo "record ${MIC_PAUSED:-0}" >> mic-cmds
[ -f on-fail ] && { cat on-fail; exit 0; }
sleep 0.3; echo rec
[ "${MIC_PAUSED:-0}" != 0 ] && echo paused
[ -f on-start ] && cat on-start
while read l; do
	echo "$l" >> mic-cmds
	case "$l" in
		pause) [ -f on-pause ] && cat on-pause; echo paused ;;
		resume) echo resumed; [ -f on-resume ] && cat on-resume ;;
		play\\ *) r=${l#play }; echo "play_pos ${r%%%% *}" ;;
		play_stop) echo play_done ;;
		abort) echo "done 0.0"; exit 0 ;;
		stop|sent) break ;;
	esac
done
python3 -I -c "
import os, struct, sys
n = 32000
for o in sys.argv[1:3]:
    f = os.fdopen(int(o[1:]), 'wb') if o[:1] == '@' else open(o, 'wb')   # (cyberslate hands it the file open: @FD)
    f.write(b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))" "$2" $4
echo "done 2.0"
''' % tmp)
open(f"{tmp}/play", "w").write('#!/bin/sh\necho ready\nwhile read l; do echo "$l" >> \'%s/played\'; case "$l" in go*) echo "pos 0 1000" ;; esac; done\n' % tmp)
for f in ("mic", "play"): os.chmod(f"{tmp}/{f}", 0o755)

def say(**on):
    """What the recorder says from here on: say(start=…, resume=…, pause=…, fail=…), its lines; nothing for the others"""
    for k in ("start", "resume", "pause", "fail"):
        if k in on: open(f"{tmp}/on-{k}", "w").write(on[k])
        elif os.path.exists(f"{tmp}/on-{k}"): os.unlink(f"{tmp}/on-{k}")
def piece(at, end, words):
    """The recorder's lines for the recording's piece from AT to END ms: its WORDS, each (word, from, to) in seconds from the piece's start, then its text"""
    text = " ".join(w for w, _, _ in words)
    j = {"text": text, "sentences": [{"text": text, "start": words[0][1], "end": words[-1][2],
                                      "tokens": [{"text": " " + w, "start": a, "end": b} for w, a, b in words]}]}
    return "final_words %d %s\nfinal %d %d %s\n" % (at, json.dumps(j, separators=(",", ":")), at, end, text)
cmds = lambda: read(f"{tmp}/mic-cmds").split("\n")[:-1]
played = lambda: read(f"{tmp}/played").split("\n")
entries = lambda: [json.loads(l) for l in read(f"{s.home}/journal/journal.jsonl").split("\n") if l.strip()]
audio = lambda: sorted(os.listdir(ad)) if os.path.isdir(ad) else []
words_of = lambda name: json.loads(read(f"{ad}/{name[:-4]}.words.json") or "[]")

NEW, BIN = 1, 3            # pyapps/journal/main.py's ids for the list's + and the bin, which have no words
BUB0, BESIDE = 200, 198    # … a bubble of the notebook (BUB0 + n), and the room beside the words while one plays
SEND = 9581                # the voice dock's action (py/kit_audio.py HOT_DOCK_ACTION): there when it can be pressed
def start(app, online=True, seed=None):
    """A slate with a headset that has a microphone, the stand-ins, no agent's brief; Wi-Fi up unless not ONLINE"""
    global s, ad
    say(); hold.set()
    for f in ("mic-cmds", "played"): open(f"{tmp}/{f}", "w").close()
    env = {"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": f"{tmp}/mic", "CYBERSLATE_PLAY_CMD": f"{tmp}/play", "CYBERSLATE_SECRETS": f"{tmp}/sec"}
    if online: env["CYBERSLATE_WIFI_IF"] = "lo0"
    s = Slate(app, host=host, env=env, seed=seed, wait=2.5, files={"journal/settings.conf": "brief=0\n"})
    ad = f"{s.home}/journal/audio"
def on_list(): v = s.seen(); return v.screen == "journal" and v.has("+ New") and v.hot(NEW) is not None
def memo(typed=""):
    """From Journal's list: +, TYPED, Voice memo. The recorder's lines are counted from here."""
    s.wait_for(on_list, 6)   # (a note that says Saved or Discarded has gone: a tap on it only closes it)
    open(f"{tmp}/mic-cmds", "w").close()
    s.press_id(NEW, 1.0)
    if typed: s.type(typed)
    s.mark(); s.press("Voice memo", 0.2)

# ---- in Journal: a memo cut short; one made from a note, saved, played, deleted; the notebook's other ends ----
seed, CUT, n = f"{tmp}/seed", "V-20261130-090000.wav", 16000 * 3   # (three seconds in the file; its header says one, as a cut leaves it)
shutil.copytree(f"{ROOT}/tools/shots-seed", seed)
os.makedirs(f"{seed}/journal/audio")
with open(f"{seed}/journal/audio/{CUT}", "wb") as f:
    f.write(b"RIFF" + struct.pack("<I", 36 + 32000) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16) + b"data" + struct.pack("<I", 32000) + bytes(2 * n))
os.utime(f"{seed}/journal/audio/{CUT}", (time.time() - 60,) * 2)   # (nothing is writing it now)
with open(f"{seed}/journal/journal.jsonl", "a") as f:
    f.write(json.dumps({"date": "2026-11-30", "time": "09:00", "text": "", "audio": CUT, "secs": 0, "rec": 1}) + "\n")
start("journal", seed=seed)
try:
    cut = lambda: next((x for x in entries() if x.get("audio") == CUT), {})
    came = s.wait_for(lambda: cut().get("heard") == 1, 10); m = cut()
    check("1. a memo cut short is mended as Journal opens: its length from the file, the header put right, numbered, and its words fetched",
          came and "rec" not in m and m.get("secs") == 3.0 and m.get("n", 0) > 0 and m.get("text") == SAID
          and struct.unpack("<I", open(f"{ad}/{CUT}", "rb").read(44)[40:44])[0] == 2 * n, (m, s.logtext()[-300:]))
    n0, files, asked = len(entries()), audio(), got["times"]
    say(resume="partial It was low\ttied\n", pause="final 0 2000 It was low tied and the herons\n")
    memo("by the river")
    up = s.wait_log("record: listening", 6, since=True)
    e = entries()[-1] if len(entries()) == n0 + 1 else {}
    check("2. +, a few words, Voice memo: the recorder starts with its microphone shut, and the entry is in the file from then",
          up and cmds() == ["record 1"] and e.get("rec") == 1 and e.get("text") == "by the river" and e.get("audio", "").endswith(".wav")
          and s.sees("Push to talk") and s.sees("Note: by the river"), (cmds(), e, s.seen().words()))
    s.press("Continuous: Off", 0.2)                # the switch, to On
    heard = s.wait_sees("It was low") and s.sees("Recording")
    s.press("Continuous: On", 0.2)                 # … and to Off
    check("3. Continuous on: the recorder goes on, and the words show as they are said; off: paused, the words in a bubble, to send, the memo open and unsaved",
          heard and s.wait_sees("It was low tied and the herons") and s.wait_sees("Paused") and s.seen().hot(SEND) is not None
          and cmds()[1:] == ["resume", "pause"] and entries()[-1].get("rec") == 1, (cmds(), s.seen().words()))
    say()                                          # (nothing more is heard)
    hand = threading.Thread(target=s.stroke, args=([s.find("Push to talk"), (500, 400), (700, 200)],), kwargs={"dwell": 0.8, "step": 0.8})
    t0 = time.time(); hand.start()                 # held; the finger goes up the screen, off the button at 0.8 s, and lifts at 2.4 s
    opened = s.wait_for(lambda: cmds()[3:] == ["resume"], 1.0)
    time.sleep(max(0.0, t0 + 1.4 - time.time()))
    still = cmds()[3:] == ["resume"]               # (the finger is off the button, and still down)
    hand.join()
    check("4. Push to talk held: the microphone is open while the finger is down, wherever it goes, and shut when it lifts",
          opened and still and s.wait_for(lambda: cmds()[3:] == ["resume", "pause"]) and entries()[-1].get("rec") == 1, cmds())
    hold.clear(); s.mark(); s.back(0.2)            # ‹ Save, the transcriber keeping its answer back
    saved = s.wait_log("a voice memo saved", 6, since=True)
    e = entries()[-1] if len(entries()) == n0 + 1 else {}; name = e.get("audio", "?.wav")
    check("5. ‹ Save: kept at once and said so, one entry of what was typed and the words so far, numbered, its recording and the cleaned copy in audio/",
          saved and s.wait_sees("Saved in Journal") and e.get("text") == "by the river\nIt was low tied and the herons" and e.get("secs") == 2.0
          and "rec" not in e and e.get("n", 0) > 0 and audio() == sorted(files + [name, name[:-4] + ".kindle.wav"])
          and os.path.getsize(f"{ad}/{name[:-4]}.kindle.wav") == 44 + 64000, (e, audio(), s.since()[-300:]))
    hold.set(); came = s.wait_for(lambda: entries()[-1].get("heard") == 1, 10)
    e, wj = entries()[-1], words_of(name)
    check("6. then its words come again from the whole recording, sent with the key, and go under what was typed; each word's time is kept beside it",
          came and e.get("text") == "by the river\n" + SAID and "redo" not in e and "head" not in e and got.get("auth") == "Bearer test-key"
          and got.get("wav") is True and got["times"] == asked + 1 and len(wj) == 1 and len(wj[0]["words"]) == 9 and wj[0]["words"][6][:2] == ["herons", 1300], (e, got, wj))
    s.wait_for(on_list, 6); s.press("by the river", 1.0)   # its row in the list: the memo's own screen
    s.press("Play", 0.2)
    check("7. opened, Play: its cleaned copy is what plays",
          s.wait_for(lambda: any(l.startswith("add ") and l.endswith(f"/journal/audio/{name[:-4]}.kindle.wav") for l in played()) and "go 0 0" in played()), played())
    s.mark(); s.press("Read along", 0.2)           # the words' bubble: all of them, on a page
    along = s.wait_log("journal: its words, to read along", 5, since=True)
    s.press("herons", 0.2)
    check("8. Read along: its words whole, and a word tapped is played from (its time, a breath before it)",
          along and s.wait_log("journal: played from a word at 1.3 s", 5, since=True) and s.wait_for(lambda: "go 0 1150" in played()), (s.since()[-300:], played()))
    s.back(); s.press_id(BIN); s.press("Delete", 0.2)   # ‹ to the memo; its bin, whose card asks
    check("9. the bin's Delete: the entry goes, and with it the recording, its copy and its words' times",
          s.wait_for(lambda: len(entries()) == n0 and audio() == files, 5) and s.logged("journal: deleted"), (len(entries()) - n0, audio()))
    # two pieces of a recording, each come from the recorder with its words' times: the second 3 s in
    say(start="stream_on\n" + piece(0, 3000, [("First", 0.2, 0.6), ("morning", 0.6, 1.1), ("idea.", 1.1, 1.6)])
        + piece(3000, 6200, [("Second", 0.05, 0.5), ("trail", 0.8, 1.2), ("thought.", 1.4, 1.9)]))
    memo(); s.wait_sees("Second trail thought.")
    s.press_id(BUB0 + 1, 0.2)                      # the second bubble, at its middle: past its last word
    one = s.wait_for(lambda: cmds()[1:] == ["play 4250 5250"])
    s.press_id(BUB0, 0.2)                          # the first, while that plays
    check("10. paused, a bubble tapped is played back by the recorder from the word nearest the finger (a breath before it) to the bubble's end; another tapped meanwhile plays, nothing stopped",
          one and s.wait_for(lambda: cmds()[1:] == ["play 4250 5250", "play 950 1950"]), cmds())
    s.press("Stop", 0.2)                           # the pill that is there while it plays
    stopped = s.wait_for(lambda: cmds()[3:] == ["play_stop"])
    s.press_id(BUB0, 0.2); s.wait_for(lambda: len(cmds()) == 5); s.press_id(BESIDE, 0.2)
    check("11. Stop ends the playing, and so does a tap beside the words", stopped and s.wait_for(lambda: cmds()[4:] == ["play 950 1950", "play_stop"]), cmds())
    g0 = got["n"]; s.mark(); s.back(0.2)
    saved = s.wait_log("a voice memo saved", 6, since=True); e = entries()[-1]; wj = words_of(e.get("audio", "?.wav"))
    check("12. ‹ Save, every piece having come with its words' times: the pieces are its text, a rule between them, the times kept from the recording's start, nothing sent to be written out again",
          saved and e.get("text") == "First morning idea.\n---\nSecond trail thought." and e.get("heard") == 1
          and [(x["start"], x["words"][0]) for x in wj] == [(200, ["First", 200, 600]), (3050, ["Second", 3050, 3500])]
          and not s.wait_for(lambda: got["n"] > g0, 1.0), (e, wj, got))
    say(start="stream_on\n")
    n0, last, files = len(entries()), read(f"{s.home}/journal/last"), audio()
    memo()
    there = s.wait_log("record: listening", 6, since=True) and len(entries()) == n0 + 1
    s.press_id(BIN); s.press("Discard", 0.2)       # the bin while it records: a card asks
    check("13. the bin's Discard: the recorder is told to abort, the entry and its recording go, and no number is used",
          there and s.wait_for(lambda: cmds()[-1:] == ["abort"] and len(entries()) == n0, 5) and s.wait_sees("Discarded") and audio() == files
          and last.strip() and read(f"{s.home}/journal/last") == last, (cmds(), len(entries()) - n0, audio()))
    say(start="stream_on\n", pause="final 0 0 \n")   # (written out as it is said, and what was said comes back with no words in it)
    memo()
    s.press("Continuous: Off", 0.2); s.wait_for(lambda: cmds()[1:] == ["resume"]); s.press("Continuous: On", 0.2)
    none = s.wait_sees("(no words heard)") and s.seen().hot(SEND) is None
    g0 = got["n"]; hold.clear(); s.mark(); s.back(0.2)   # ‹ Save, the transcriber keeping its answer back
    saved = s.wait_log("a voice memo saved", 6, since=True) and s.wait_sees("Saved in Journal")
    e = entries()[-1] if len(entries()) == n0 + 1 else {}; name = e.get("audio", "?.wav")
    check("14. Wi-Fi on and no words heard in it as it was said: said so, with nothing to send; ‹ Save keeps it all the same, as one made with no Wi-Fi is kept: numbered, its recording and the copy in audio/, its words still to come",
          none and saved and cmds()[-1:] == ["stop"] and "rec" not in e and e.get("n", 0) > 0 and e.get("secs") == 2.0 and e.get("text") == ""
          and "heard" not in e and "blank" not in e and audio() == sorted(files + [name, name[:-4] + ".kindle.wav"])
          and os.path.getsize(f"{ad}/{name}") == 44 + 64000, (cmds(), e, audio(), s.seen().words(), s.since()[-300:]))
    sent = s.wait_for(lambda: got["n"] == g0 + 1, 5)   # (the whole recording, once: it is out while the answer is kept back)
    hold.set(); came = s.wait_for(lambda: entries()[-1].get("heard") == 1, 10)
    e, wj = entries()[-1], words_of(name)
    check("15. then its words come from the whole recording, sent once by itself, a time to each: the transcriber that heard nothing as it was said is not the last word on it",
          sent and came and e.get("audio") == name and e.get("text") == SAID and "blank" not in e and got.get("wav") is True and got["n"] == g0 + 1
          and len(wj) == 1 and len(wj[0]["words"]) == 9, (sent, came, e, got, wj, s.logtext()[-300:]))
    say(fail="err no headset connected for calls\n"); n0, files = len(entries()), audio()
    memo("kept words")
    why = s.wait_sees("No headset connected for calls") and s.sees("Try again") and s.sees("Note: kept words")
    gone = len(entries()) == n0 and audio() == files
    say(); s.mark(); s.press("Try again", 0.2)
    check("16. a microphone that will not open: the notebook says why, and no entry and no file is left; Try again: it records, what was typed with it",
          why and gone and s.wait_log("record: listening", 6, since=True) and entries()[-1].get("rec") == 1 and entries()[-1].get("text") == "kept words",
          (why, gone, entries()[-1], s.since()[-300:]))
finally:
    hold.set(); s.close()

# ---- begun by the headset's button over another app, with no Wi-Fi ----
start("pinknoise", online=False)
try:
    s.mark(); s.line("headset 2")                  # (the button held: the Bluetooth daemon's `button voice`)
    up = s.wait_log("record: listening", 6, since=True) and s.wait_sees("Recording (offline)")
    s.swipe(200, 400, 650, 400)                    # a swipe across the notebook
    s.swipe(500, 10, 500, 400, 0.2, steps=10)      # the swipe down from the top edge, which goes Home
    told = s.wait_sees("Recording in progress")
    check("17. a swipe, and the swipe down that goes Home, while it records: it goes on recording, in front, and the swipe down says so",
          up and told and s.wait_for(lambda: s.seen().screen == "journal", 6) and s.sees("Recording (offline)") and cmds() == ["record 0"]
          and entries()[-1].get("rec") == 1, (cmds(), entries()[-1:], s.seen().screen, s.since()[-300:]))
    s.wait_for(lambda: s.seen().hot(SEND) is not None, 6)   # (the dock's action is there once a second is recorded)
    s.mark(); s.press("Save note", 0.2)
    saved = s.wait_log("a voice memo saved", 6, since=True); e = entries()[-1]
    check("18. no Wi-Fi, the dock's Save note: saved whole under the name Journal gave it, its words still to come, and the app it was begun over is in front again",
          saved and "rec" not in e and e.get("secs") == 2.0 and "heard" not in e and os.path.getsize(f"{ad}/{e.get('audio')}") == 44 + 64000
          and not os.path.exists(f"{s.home}/journal/.early.wav") and s.wait_for(lambda: s.seen().screen == "pinknoise", 6)
          and s.wait_log("pyapp journal: ended", 6, since=True), (e, audio(), s.seen().screen, s.since()[-300:]))
finally:
    s.close()

# ---- … and with Wi-Fi: the button again while Journal, behind, still fetches the last memo's words ----
start("pinknoise")
try:
    hold.clear()
    s.mark(); s.line("headset 2"); s.wait_log("record: listening", 6, since=True)
    s.back(0.2)                                    # ‹ Save
    behind = s.wait_log("a voice memo saved", 6, since=True) and s.wait_for(lambda: s.seen().screen == "pinknoise", 6) and "pyapp journal: ended" not in s.since()
    n0 = len(entries()); s.mark(); s.line("headset 2")
    check("19. the headset's button again while Journal is still up behind, fetching the last memo's words: another memo all the same, one recorder for it",
          behind and s.wait_log("record: listening", 6, since=True) and "opened again (it was still running, goto record)" in s.since()
          and cmds().count("record 0") == 2 and len(entries()) == n0 + 1 and entries()[-1].get("rec") == 1 and s.sees("Voice note"),
          (behind, cmds(), len(entries()) - n0, s.since()[-400:]))
finally:
    hold.set(); s.close()

# ---- sent to the Assistant: what was said is Journal's entry all the same ----
start("journal")
try:
    n0 = len(entries())
    say(resume="partial It was low\ttied\n", pause="final 0 2000 It was low tied and the herons\n")
    memo("by the river")
    s.wait_log("record: listening", 6, since=True)
    s.press("Continuous: Off", 0.2); s.wait_sees("It was low"); s.press("Continuous: On", 0.2)
    offered = s.wait_sees("Paused") and s.wait_for(lambda: s.seen().hot(SEND) is not None, 4)
    s.mark(); s.press_id(SEND, 0.2)
    sent = s.wait_log("journal: sent to Assistant", 8, since=True)
    e = entries()[-1] if len(entries()) == n0 + 1 else {}
    check("20. Send: the words go to the Assistant, and the memo is Journal's entry all the same, whole: numbered, its length, the words that were sent",
          offered and sent and cmds()[-1:] == ["sent"] and "rec" not in e and e.get("n", 0) > 0 and e.get("secs", 0) > 0
          and e.get("text") == "by the river\nIt was low tied and the herons" and e.get("heard") == 1 and e.get("audio") in audio(),
          (cmds(), e, s.since()[-300:]))
finally:
    hold.set(); s.close()
srv.shutdown()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
