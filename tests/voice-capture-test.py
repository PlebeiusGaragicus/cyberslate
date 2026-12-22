#!/usr/bin/env python3
"""
tests/voice-capture-test.py — voice capture on the Mac, with the recorder, the player and ABVStudio's transcription
stood in for:
  a recording that grows as it is made (a tone 1.5 s, quiet 2 s, …) is sent in pieces at its pauses while it records;
  "stop recording" said in a piece stops it, the phrase left out of the words; the pieces' words are the entry's text;
  after Stop (Wi-Fi up) no card: saved, a note says so; the memo's Share (its dock): a Blank Slate chat about it;
  a voice entry plays with its dock's controls (Play, 15 s on, Pause); a long recording
  (6 minutes) is transcribed in pieces and joined.
Usage: python3 -I tests/voice-capture-test.py [BUILD_DIR/cyberslate-host] [SHOTS_DIR]
"""
import http.server, json, os, shutil, struct, sys, tempfile, threading, time
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
shots = sys.argv[2] if len(sys.argv) > 2 else None
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)

said = {"n": 0, "lens": []}
answers = []
class H(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        said["n"] += 1
        k = body.find(b"data")
        said["lens"].append(len(body))
        text = answers.pop(0) if answers else "Piece %d." % said["n"]
        out = text.encode()
        if b'name="response_format"' in body and b"\r\n\r\nndjson" in body:   # (word timestamps requested: Parakeet's JSON, a word every 0.2 s)
            ws = text.split()
            out = json.dumps({"text": text, "sentences": [{"text": text, "start": 0.1, "end": 0.1 + 0.2 * len(ws),
                              "tokens": [{"text": " " + w, "start": 0.1 + 0.2 * i, "end": 0.28 + 0.2 * i} for i, w in enumerate(ws)]}]}).encode()
        self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    def log_message(self, *a): pass
srv = http.server.HTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()

tmp = tempfile.mkdtemp(prefix="vc-")
os.makedirs(f"{tmp}/sec")
with open(f"{tmp}/sec/voice.env", "w") as f: f.write("API_KEY=test-key\nTRANSCRIBE_URL=http://127.0.0.1:%d/t\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n" % srv.server_port)   # (VOICE_URL: never the real Studio with a stand-in key)
# the recorder: a WAV that grows as it records (a tone 1.5 s, quiet 2 s, again), "done" at stop
with open(f"{tmp}/mic.py", "w") as f: f.write('''
import math, os, select, struct, sys, time
fd = int(sys.argv[2][1:])
f = os.fdopen(fd, "wb")
def head(n):
    f.seek(0); f.write(b"RIFF" + struct.pack("<I", 36 + 2 * n) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16) + b"data" + struct.pack("<I", 2 * n)); f.seek(0, 2); f.flush()
head(0)
time.sleep(0.3); print("rec", flush=True)
n, t0 = 0, time.monotonic()
tone = struct.pack("<1600h", *(int(8000 * math.sin(2 * math.pi * 300 * i / 16000)) for i in range(1600)))
quiet = bytes(3200)
while True:
    r, _, _ = select.select([sys.stdin], [], [], 0)
    if r and sys.stdin.readline().strip() in ("stop", ""): break
    while n < (time.monotonic() - t0) * 16000:
        f.write(tone if (n / 16000.0) % 3.5 < 1.5 else quiet); n += 1600
    f.flush(); time.sleep(0.05)
head(n); f.close()
print("done %.1f" % (n / 16000.0), flush=True)
''')
with open(f"{tmp}/mic", "w") as f: f.write('#!/bin/sh\n[ "$1" = record ] || exit 2\nexec python3 -I "%s/mic.py" "$@"\n' % tmp)
with open(f"{tmp}/play", "w") as f: f.write('#!/bin/sh\necho ready\nwhile read l; do echo "$l" >> "%s/played"; case "$l" in go*) echo "pos 0 15000";; esac; done\n' % tmp)
os.chmod(f"{tmp}/mic", 0o755); os.chmod(f"{tmp}/play", 0o755)
env = {"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": f"{tmp}/mic", "CYBERSLATE_PLAY_CMD": f"{tmp}/play",
       "CYBERSLATE_SECRETS": f"{tmp}/sec", "CYBERSLATE_WIFI_IF": "lo0"}
NEWEST = 9201   # the list's first entry (kit's HOT_ROW0 + 1, under its date's line): a row's words are seen above where they are
def shot(s, name):
    if shots: os.makedirs(shots, exist_ok=True); s.shot(f"{shots}/{name}.png")

# 1. the words at each pause; "stop recording" said stops it
s = drive.Slate("journal", host=host, env=env)
jf = f"{s.home}/journal/journal.jsonl"
def entries(): return [json.loads(l) for l in open(jf) if l.strip()] if os.path.exists(jf) else []
answers[:] = ["One.", "Two.", "Okay, stop recording.", "Tail."]
s._line("headset 2")
t = time.time()
while time.time() - t < 20 and said["n"] < 2: time.sleep(0.2)
time.sleep(1.0)
shot(s, "vc-recording")   # (two pieces' words: one bubble, the pause between them short)
while time.time() - t < 25 and not s.logged("record: ") or (time.time() - t < 25 and not s.logged("s written")): time.sleep(0.3)
shot(s, "vc-saved")
e = entries()[-1] if entries() else {}
check("pieces sent while it recorded (%d)" % said["n"], said["n"] >= 3 and s.logged("came in"))
check('"stop recording" said: it stopped by itself', s.logged('"stop recording" said') and not e.get("rec"))
check("the pieces' words are its text, the phrase left out", e.get("text", "").startswith("One. Two. Okay") and "stop recording" not in e.get("text", "").lower() and e.get("heard") == 1)
# 2. no card after Stop, Wi-Fi up or not: saved, the sheet gone, a note says so
time.sleep(1.0)
check("after Stop (Wi-Fi up): saved, no card, a note says so", len(entries()) >= 1 and not entries()[-1].get("rec")
      and s.logged("open toast") and not s.logged("journal_save"))
print(s.logtext()[-3000:]) if not all(ok) else None
s.close()

# 3. a voice entry plays with the players' controls
s = drive.Slate("journal", host=host, env=env)
jf = f"{s.home}/journal/journal.jsonl"
n = 16000 * 60
os.makedirs(f"{s.home}/journal/audio", exist_ok=True)
with open(f"{s.home}/journal/audio/V-20261130-120000.wav", "wb") as f:
    f.write(b"RIFF" + struct.pack("<I", 36 + 2 * n) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16) + b"data" + struct.pack("<I", 2 * n) + bytes(2 * n))
with open(jf, "a") as f: f.write(json.dumps({"date": "2099-01-01", "time": "12:00", "text": "A minute of quiet by the river, thinking about herons and the tide.", "audio": "V-20261130-120000.wav", "secs": 60.0, "heard": 1}) + "\n")
seed = f"{tmp}/seed"
shutil.copytree(s.home, seed, ignore=shutil.ignore_patterns("logs"))
s.close()
s = drive.Slate("journal", host=host, env=env, seed=seed)
s.press_id(NEWEST, 1.5)
shot(s, "vc-player")
def played(): return open(f"{tmp}/played").read() if os.path.exists(f"{tmp}/played") else ""
s.press("Play"); s.wait_for(lambda: "go 0 0" in played())            # the dock's Play, its 15s on, its Pause
s.press("15s", nth=1); s.wait_for(lambda: "go 0 30000" in played())
s.press("Pause"); s.wait_for(lambda: "pause" in played())
played = played()
check("played from the start, 15 s on, paused", "go 0 0" in played and "go 0 30000" in played and "pause" in played)
print(played) if not ok[-1] else None
s.close()

# 5. a memo's Share: a new Blank Slate chat about it (its words kept as an article, told to the model whole)
os.makedirs(f"{tmp}/sec/grants", exist_ok=True); open(f"{tmp}/sec/grants/blankslate", "w").write("books=1\n")
open(f"{seed}/journal/settings.conf", "w").write("brief=0\n")   # (Agent brief off)
s = drive.Slate("journal", host=host, env=env, seed=seed)
os.unlink(f"{seed}/journal/settings.conf")
s.press_id(NEWEST, 1.5)
s.press("Share"); s.wait_log("about: article-")   # the dock's right hold, by a finger on its place
shot(s, "vc-chat")
tsv = open(f"{s.home}/blankslate/chats.tsv").read() if os.path.exists(f"{s.home}/blankslate/chats.tsv") else ""
arts = [d for d in os.listdir(f"{s.home}/cache/books") if d.startswith("article-")]
check("Share with Agent (Agent brief off): Blank Slate opens on a chat about the memo, its words kept for the model",
      s.logged("shared with Blank Slate") and s.logged("chat: about article-") and s.logged("open blankslate") and s.logged("about: article-") and len(arts) >= 1)
print(s.logtext()[-2500:], tsv) if not ok[-1] else None
s.close()

# 4. a 6-minute recording: transcribed in pieces, joined
s = drive.Slate("journal", host=host, env=env)
jf = f"{s.home}/journal/journal.jsonl"
n = 16000 * 360
os.makedirs(f"{s.home}/journal/audio", exist_ok=True)
import math
blk = struct.pack("<1600h", *(int(8000 * math.sin(2 * math.pi * 300 * i / 16000)) for i in range(1600)))
with open(f"{s.home}/journal/audio/V-20261130-130000.wav", "wb") as f:
    f.write(b"RIFF" + struct.pack("<I", 36 + 2 * n) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16) + b"data" + struct.pack("<I", 2 * n))
    for k in range(n // 1600): f.write(blk if k % 35 < 25 else bytes(3200))
with open(jf, "a") as f: f.write(json.dumps({"date": "2099-01-02", "time": "13:00", "text": "", "audio": "V-20261130-130000.wav", "secs": 360.0}) + "\n")
shutil.rmtree(seed); shutil.copytree(s.home, seed, ignore=shutil.ignore_patterns("logs"))
s.close()
said["n"], answers[:] = 0, []
s = drive.Slate("journal", host=host, env=env, seed=seed)
jf = f"{s.home}/journal/journal.jsonl"
t = time.time()
while time.time() - t < 20 and not any(x.get("heard") for x in entries() if x.get("audio") == "V-20261130-130000.wav"): time.sleep(0.3)
m = [x for x in entries() if x.get("audio") == "V-20261130-130000.wav"]
m = m[0] if m else {}
check("6 minutes: %d pieces, their words joined" % said["n"], said["n"] == 2 and m.get("text") == "Piece 1. Piece 2.")
print(s.logtext()[-2000:]) if not ok[-1] else None
s.close()

# 5. a memo with no words in it (noise): marked empty so Journal does not re-send it on every open
s = drive.Slate("journal", host=host, env=env)
jf = f"{s.home}/journal/journal.jsonl"
os.makedirs(f"{s.home}/journal/audio", exist_ok=True)
n = 16000 * 5
with open(f"{s.home}/journal/audio/V-20261130-140000.wav", "wb") as f:
    f.write(b"RIFF" + struct.pack("<I", 36 + 2 * n) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16) + b"data" + struct.pack("<I", 2 * n))
    for k in range(n // 1600): f.write(blk)
with open(jf, "a") as f: f.write(json.dumps({"date": "2099-01-03", "time": "14:00", "text": "", "audio": "V-20261130-140000.wav", "secs": 5.0}) + "\n")
shutil.rmtree(seed); shutil.copytree(s.home, seed, ignore=shutil.ignore_patterns("logs"))
s.close()
said["n"], answers[:] = 0, [""]
s = drive.Slate("journal", host=host, env=env, seed=seed)
jf = f"{s.home}/journal/journal.jsonl"
t = time.time()
while time.time() - t < 10 and not any(x.get("blank") for x in entries()): time.sleep(0.3)
m = [x for x in entries() if x.get("audio") == "V-20261130-140000.wav"]
check("no words heard in a memo: marked blank", said["n"] == 1 and bool(m) and m[0].get("blank") == 1 and not m[0].get("heard"))
shutil.rmtree(seed); shutil.copytree(s.home, seed, ignore=shutil.ignore_patterns("logs"))
s.close()
s = drive.Slate("journal", host=host, env=env, seed=seed)
time.sleep(2.0)
check("…and not sent again when Journal next opens", said["n"] == 1 and not s.logged("to transcribe"))
print(s.logtext()[-2000:]) if not all(ok[-2:]) else None
s.close()
srv.shutdown(); shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
