#!/usr/bin/env python3
"""
tests/transcript-test.py — the players' AI button and Blank Slate about a recording, on the Mac by presses of words,
against a stand-in for ABVStudio's transcripts (uploads in pieces, jobs, sentences: docs/abvstudio-voice-api.md) and
tests/fake_llm.py:
  Podcasts' player › AI: its card (Transcribe, Chats); + New chat: Blank Slate on a chat about the episode, which
  waits for the transcript (transcribe.sh: the file sent in pieces); once made, paper.md with a time a paragraph; Send
  then: the transcript in the instructions; a time in the answer ("[0:12]") a link: a tap plays the episode from
  there (Audio opened, its player behind the header's pill); the player's AI again: the card lists the chat, and its
  row takes it up again; the
  transcript read along: a sentence tapped plays from there, the transcript staying in
  front (the sentence playing underlined), ⏯ in its top bar.
Usage: python3 -I tests/transcript-test.py [BUILD_DIR/cyberslate-host] [SHOT_DIR]
"""
import glob, http.server, json, os, re, shutil, sys, tempfile, threading
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_llm
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else None
shots = sys.argv[2] if len(sys.argv) > 2 else None
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g or not why else "   " + str(why)[:700]))

STUDIO = {"uploads": {}, "jobs": {}, "seen": [], "pieces": 0}
SENTENCES = [{"start": 0.0, "end": 4.0, "text": "Welcome to the harbour."}, {"start": 12.0, "end": 15.0, "text": "The storm came at night."},
             {"start": 60.0, "end": 64.0, "text": "Pier four was gone by morning."}] + [
             {"start": 70.0 + 6 * i, "end": 75.0 + 6 * i, "text": "Sentence %d of the long part, where the keeper counts the boats that came back." % (i + 1)}
             for i in range(60)]   # (enough for pages)


class Studio(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def answer(self, code, obj=None):
        b = json.dumps(obj or {}).encode()
        self.send_response(code), self.send_header("Content-Type", "application/json"), self.send_header("Content-Length", str(len(b)))
        self.end_headers(), self.wfile.write(b)

    def route(self, method):
        n = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(n) if n else b""
        path = self.path.split("?")[0]
        STUDIO["seen"].append((method, path, self.headers.get("Authorization")))
        if self.headers.get("Authorization") != "Bearer test-key":
            return self.answer(401, {"error": "a key"})
        if method == "POST" and path == "/transcripts/uploads":
            b = json.loads(body)
            uid = "%016x" % (len(STUDIO["uploads"]) + 1)
            STUDIO["uploads"][uid] = {"id": uid, "size": b["size"], "got": 0, "data": b""}
            return self.answer(201, {"id": uid, "size": b["size"], "got": 0})
        m = re.match(r"^/transcripts/uploads/([0-9a-f]+)$", path)
        if m:
            up = STUDIO["uploads"].get(m.group(1))
            if not up: return self.answer(404)
            if method == "PUT":
                off = int(re.search(r"offset=(\d+)", self.path).group(1))
                if off != up["got"]: return self.answer(409, {"id": up["id"], "size": up["size"], "got": up["got"]})
                up["data"] += body
                up["got"] = len(up["data"])
                STUDIO["pieces"] += 1
            return self.answer(200, {"id": up["id"], "size": up["size"], "got": up["got"]})
        if method == "POST" and path == "/transcripts/jobs":
            b = json.loads(body)
            jid = "%016x" % (0x100 + len(STUDIO["jobs"]))
            if b.get("url"):   # (the episode's address can't be fetched here: the slate sends the file)
                STUDIO["jobs"][jid] = {"id": jid, "state": "failed", "progress": 0, "error": "the address answered 404", "url": b["url"]}
            else:
                STUDIO["jobs"][jid] = {"id": jid, "state": "transcribing", "progress": 50, "error": "", "upload": b["upload"], "polls": 0}
            return self.answer(202, {"id": jid, "state": "waiting", "progress": 0})
        m = re.match(r"^/transcripts/jobs/([0-9a-f]+)(/sentences)?$", path)
        if m:
            job = STUDIO["jobs"].get(m.group(1))
            if not job: return self.answer(404)
            if method == "DELETE":
                job["deleted"] = 1
                return self.answer(204)
            if m.group(2): return self.answer(200, {"seconds": 70, "sentences": SENTENCES})
            if job["state"] == "transcribing":
                job["polls"] += 1
                if job["polls"] >= 2: job["state"], job["progress"] = "done", 100
            return self.answer(200, {k: job[k] for k in ("id", "state", "progress", "error")})
        return self.answer(404)

    def do_GET(self): self.route("GET")
    def do_POST(self): self.route("POST")
    def do_PUT(self): self.route("PUT")
    def do_DELETE(self): self.route("DELETE")


studio = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Studio)
threading.Thread(target=studio.serve_forever, daemon=True).start()
tmp = tempfile.mkdtemp(); seed, sec = f"{tmp}/seed", f"{tmp}/sec"
shutil.copytree(f"{ROOT}/tools/shots-seed", seed); os.makedirs(sec)
srv = fake_llm.start()
a, b = srv.env_lines()
open(f"{sec}/llm.env", "w").write(a); open(f"{sec}/claude.env", "w").write(b)
open(f"{sec}/voice.env", "w").write(f"API_KEY=test-key\nTRANSCRIBE_URL=http://127.0.0.1:{studio.server_port}/v1/audio/transcriptions\n")
os.makedirs(f"{sec}/grants"); open(f"{sec}/grants/blankslate", "w").write("books=1\n")
s = Slate("podcasts", host=host, seed=seed, env=dict(CYBERSLATE_SECRETS=sec, CYBERSLATE_FAKE_IP="10.0.0.5", CYBERSLATE_WIFI_IF="lo0"), wait=2.5)
def shot(n):
    if shots: os.makedirs(shots, exist_ok=True); s.shot(f"{shots}/{n}.png")
def listen_dir():
    d = glob.glob(f"{s.home}/cache/books/listen-*")
    return d[0] if d else ""

MINI, MINI_PLAY = 60, 61   # src/apps/audio/abook.h: the header's pill (the player), its ⏯: no words
AI, CHAT0 = 82, 100        # app_audiobooks.c HOT_AI: the player's AI glyph; ab_ai.c HOT_AI_CHAT0: the card's first chat row
def link(): s.press("0:12", 3.5)   # the time in the answer, a link of its own

try:
    s.press_id(MINI, 2.0)                     # the header pill: the player
    shot("tr-1-player")
    s.press_id(AI, 1.8)                       # its AI button: always opens the popup card (Transcribe + Chats)
    check("AI (before transcript): always opens popup card", s.logged("open audiobook_ai") and not s.logged("open blankslate"))
    shot("tr-1b-popup-empty")
    s.press("Transcribe", 1.5)                # inside the popup (it stays, with live progress)
    d = listen_dir()
    meta = open(f"{d}/meta").read() if d else ""
    check("…Transcribe starts transcript in place: kind=transcript, key, url, files",
          "kind=transcript" in meta and "key=podcast:" in meta and "\nurl=http" in meta and os.path.exists(f"{d}/files"), meta)
    shot("tr-1c-popup-progress")
    s.press("+ New chat")                     # inside the popup
    check("…+ New chat opens Blank Slate about the episode", s.wait_log("open blankslate", 5) and s.logged("audiobooks: AI:") and s.logged("chat: about listen-"))
    shot("tr-2-chat")
    s.wait_for(lambda: d and os.path.exists(f"{d}/paper.md"), 30)
    paper = open(f"{d}/paper.md").read() if d and os.path.exists(f"{d}/paper.md") else ""
    check("the local podcast file was uploaded in pieces directly (no URL DAI mismatch)",
          not any("url" in j for j in STUDIO["jobs"].values()) and STUDIO["pieces"] >= 1
          and any(j.get("upload") for j in STUDIO["jobs"].values()), STUDIO["seen"][-12:])
    check("the key in a header only (never on a command line: the log has no key)", all(a == "Bearer test-key" for _, _, a in STUDIO["seen"])
          and "test-key" not in s.logtext())
    check("made: paper.md, a paragraph led by its time", "[0:00] Welcome to the harbour. The storm came at night." in paper and "[1:00] Pier four" in paper, paper)
    check("…the job deleted at the Studio once fetched", all(j.get("deleted") for j in STUDIO["jobs"].values() if j.get("upload")))
    s.wait_log("about: listen-", 8)           # (the chat asks again every 3 s, then begins)
    shot("tr-3-made")
    n = len(srv.requests)
    s.type("Where is [0:12] said?"); s.press("Send")   # (typing opens the keyboard; Send is beside the words)
    s.wait_for(lambda: len(srv.requests) > n and s.sees("said:"), 8)
    r = [x for x in srv.requests if "chat/completions" in x["path"]]
    sysm = [m for m in r[-1]["body"]["messages"] if m["role"] == "system"][0]["content"] if r else ""
    check("Send: the transcript in the instructions, times and all", "<transcript>" in sysm and "[1:00] Pier four was gone by morning." in sysm
          and "like [12:34]" in sysm, sysm[:300])
    shot("tr-4-answer")                      # (the answer: "You said: Where is [0:12] said?", its time a link)
    link()
    check("a time in the answer tapped: Podcasts opened, the episode from there", s.logged("about_open: listen-") and s.logged("from 12 s")
          and s.logged("podcasts: a bookmark:") and "from 12 s" in s.logtext().split("podcasts: a bookmark:")[-1][:200], s.logtext()[-900:])
    shot("tr-5-played")
    s.press_id(MINI, 1.5)                     # the player
    s.press_id(AI, 2.0)                       # the AI button again: Read transcript, Redo, and the chat's row
    check("…the AI again, transcript made: popup with chats", s.logtext().count("open audiobook_ai") >= 2)
    shot("tr-6-card")
    s.press_id(CHAT0, 2.5)                    # the chat's row: that thread again
    check("…tapping existing chat row reopens that thread", s.logged(", thread ") and s.logged("chat: held taken up") and s.logtext().count("open blankslate") >= 2, s.logtext()[-900:])
    shot("tr-6b-reopened-chat")
    link()                                    # back to the episode by the time's link
    s.press_id(MINI, 1.5)
    s.press_id(AI, 2.0)
    s.press("Read transcript", 2.0)
    shot("tr-7-transcript")
    check("the transcript, a paragraph a time", s.logged("open audiobook_transcript"))
    s.press("Pier", 2.0)                      # its second paragraph ([1:00])
    check("…a sentence tapped: played from there, the transcript still in front (read along)", s.logged("audiobooks: the transcript: from 60 s")
          and s.logtext().rstrip().splitlines()[-1].find("open audiobook\n") < 0 and not s.logtext().split("the transcript: from 60 s")[-1].count("open audiobook "))
    shot("tr-7b-reading")
    s.press("3", 1.5)                         # "Sentence 3", mid-paragraph, mid-line
    check("…a sentence in a paragraph's middle tapped: from its own start", s.logged("audiobooks: the transcript: from 82 s"))
    n0 = s.logtext().count("audiobooks: playing") + s.logtext().count("audiobooks: player: pause")
    s.press_id(MINI_PLAY, 1.5)                # ⏯ in the top bar (the Mac's player stops at once: ⏯ plays again)
    check("…⏯ in the top bar: the player toggled, the transcript still in front", s.logtext().count("audiobooks: playing") + s.logtext().count("audiobooks: player: pause") > n0
          and not s.logtext().split("the transcript: from 60 s")[-1].count("open audiobook "), s.logtext()[-600:])
    shot("tr-7c-paused")
finally:
    s.close(); srv.stop(); studio.shutdown(); shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
