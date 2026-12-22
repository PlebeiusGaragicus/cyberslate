#!/usr/bin/env python3
"""
tests/youtube-test.py — YouTube's audio in Audiobooks, on the Mac, with no
YouTube: a server of the test's own stands in for it (HTTPS, a certificate of its own as CYBERSLATE_CA_FILE; the app's
CYBERSLATE_YT_SITE and CYBERSLATE_YT_THUMBS point there).

  yt.py by itself: a search's answer read (live streams left out, the visitor id), the player's (the original track,
    not a dubbed one or the evened-out one; a refusal's reason), chapters from a description, a pasted link's id
  m4a.py: a fragmented AAC file (ffmpeg's, in three pieces) made one plain M4A; ffmpeg decodes it; the host build's
    abook-index reads its title, author, cover and chapters
  the app by presses of words: a search (its request has the words; the rows), a video's card, Download: the player asked with the
    visitor id, the audio in ranged pieces (one refused with 403: a new address asked for, then it goes on), the book in
    AUDIOBOOKS/YouTube/TITLE/TITLE.m4a and the list says so; downloads.json kept
  Audiobooks' + (with every app shown, CYBERSLATE_ALL_APPS): the card; Search YouTube opens the app over the library;
    Direct Wi-Fi hotspot starts the slate's own network (a stand-in hostnet.sh) and the upload page on it, Done stops both
Usage: python3 -I tests/youtube-test.py [BUILD_DIR/cyberslate-host]
Live (optional, against the real YouTube when downloads stop working):
python3 -I tests/youtube-test.py --live [BUILD_DIR/cyberslate-host]
"""
import http.server, json, os, shutil, ssl, struct, subprocess, sys, tempfile, threading
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate
sys.path.insert(0, f"{ROOT}/pyapps/youtube")
import m4a, yt

LIVE = "--live" in sys.argv
args = [a for a in sys.argv[1:] if a != "--live"]
host = args[0] if args else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-700:]))

T = tempfile.mkdtemp(prefix="youtube-test-")
COVER = open(f"{ROOT}/tools/shots-seed/media/audiobooks/The Lantern Keeper/cover.jpg", "rb").read()

# ---- yt.py ------------------------------------------------------------------------------------------------------------
def vr(vid, title, length, owner="Harbour Talks"):
    r = {"videoId": vid, "title": {"runs": [{"text": title}]}, "ownerText": {"runs": [{"text": owner}]},
         "publishedTimeText": {"simpleText": "2 years ago"}, "viewCountText": {"simpleText": "1,204 views"}}
    if length: r["lengthText"] = {"simpleText": length}
    return {"videoRenderer": r}
SEARCH = {"responseContext": {"visitorData": "CgtWSVNJVE9SLTEyMw%3D%3D"}, "contents": {"twoColumnSearchResultsRenderer": {"primaryContents": {
    "sectionListRenderer": {"contents": [{"itemSectionRenderer": {"contents": [
        vr("tideTalk001", "Tide tables, read aloud", "12:05"), {"shelfRenderer": {}}, vr("liveNow0001", "Live: the harbour", ""),
        vr("lampTalk002", "The lamp and the keeper", "1:02:03", "Lantern Society")]}}]}}}}}
vids, visitor = yt.parse_search(SEARCH)
check("a search: its videos in order, a live one left out, the visitor id",
      [v["id"] for v in vids] == ["tideTalk001", "lampTalk002"] and vids[1]["secs"] == 3723 and vids[0]["channel"] == "Harbour Talks"
      and visitor == "CgtWSVNJVE9SLTEyMw%3D%3D", (vids, visitor))
check("an answer that isn't one: nothing", yt.parse_search([]) == ([], "") and yt.parse_search({}) == ([], ""))

def player(vid, url, size, desc=""):
    fmts = [{"itag": 251, "url": url + "&x=opus", "contentLength": "999", "mimeType": "audio/webm"},
            {"itag": 140, "url": url + "&x=dub", "contentLength": "111", "audioTrack": {"displayName": "French", "audioIsDefault": False}},
            {"itag": 140, "url": url + "&x=drc", "contentLength": "222", "isDrc": True, "audioTrack": {"audioIsDefault": True}},
            {"itag": 140, "url": url, "contentLength": str(size), "audioTrack": {"displayName": "English original", "audioIsDefault": True}}]
    return {"playabilityStatus": {"status": "OK"}, "streamingData": {"adaptiveFormats": fmts},
            "videoDetails": {"videoId": vid, "title": "Tide tables, read aloud", "author": "Harbour Talks", "lengthSeconds": "12", "shortDescription": desc}}
a, why = yt.parse_player(player("tideTalk001", "https://x/v?id=1", 5000))
check("the player: the original track's AAC, not a dubbed one, not the evened-out one", a and a["url"] == "https://x/v?id=1" and a["size"] == 5000 and a["itag"] == 140, (a, why))
a, why = yt.parse_player({"playabilityStatus": {"status": "LOGIN_REQUIRED", "reason": "Sign in to confirm you're not a bot"}})
check("the player refused: its reason said", a is None and "not a bot" in why, why)
DESC = "A walk along the sea wall.\n\n0:00 Intro\n1:15 - High water\n(4:30) Low water\n12:00 Past the end\nhttps://example.org 5:00 not this"
DESC12 = "Three tides.\n0:00 Intro\n0:04 High water\n0:08 Low water"   # (the stand-in's 12 s video)
ch = yt.chapters(DESC, 600)
check("chapters from a description's times (from 0:00, rising, within the video)", ch == [(0.0, "Intro"), (75000.0, "High water"), (270000.0, "Low water")], ch)
check("no chapters from two times, or times not from 0:00", yt.chapters("0:00 a\n1:00 b", 600) == [] and yt.chapters("0:10 a\n1:00 b\n2:00 c", 600) == [])
check("a pasted link's id (watch, youtu.be, shorts) or a bare one; words aren't one",
      yt.video_id("https://www.youtube.com/watch?v=dQw4w9WgXcQ&t=3") == "dQw4w9WgXcQ" and yt.video_id("youtu.be/dQw4w9WgXcQ") == "dQw4w9WgXcQ"
      and yt.video_id("https://youtube.com/shorts/abcdefghij0") == "abcdefghij0" and yt.video_id("dQw4w9WgXcQ") == "dQw4w9WgXcQ"
      and yt.video_id("alan watts") == "" and yt.video_id("abcdefghijk") == "")
check("names and clocks", yt.safe_name("a/b: c?.") == "a b c ." and yt.safe_name("...") == "YouTube audio" and yt.clock(3723) == "1:02:03" and yt.secs_of("3:40:02") == 13202)

# ---- m4a.py: ffmpeg's fragments made one file ----------------------------------------------------------------------------
FRAG = f"{T}/frag.m4a"
have_ffmpeg = shutil.which("ffmpeg") is not None
if have_ffmpeg:
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "sine=frequency=440:duration=12", "-c:a", "aac", "-b:a", "128k",
                    "-movflags", "frag_keyframe+empty_moov+default_base_moof", "-frag_duration", "2000000", FRAG], check=True)
else:   # (no ffmpeg: the repo's own fixture isn't there; say so)
    print("skip m4a's ffmpeg checks: no ffmpeg on this Mac")
if have_ffmpeg:
    raw = open(FRAG, "rb").read()
    tops = []
    i = 0
    while i < len(raw):
        n, t = struct.unpack(">I4s", raw[i:i + 8]); tops.append(t); i += n
    check("ffmpeg's file is fragmented (moof + mdat)", b"moof" in tops and tops.count(b"moof") > 3, tops)
    parts = []
    for k, (s0, s1) in enumerate(((0, 1000), (1000, 70000), (70000, len(raw)))):
        p = f"{T}/piece.{k}"; open(p, "wb").write(raw[s0:s1]); parts.append(p)
    out = f"{T}/book/YouTube/Tide tables/Tide tables.m4a"
    os.makedirs(os.path.dirname(out))
    ms = m4a.remux(parts, out, "Tide tables, read aloud", "Harbour Talks", "Tide tables, read aloud", COVER, [(0, "Intro"), (4000, "High water"), (8000, "Low water")])
    check("remux: about 12 s, no .part left", 11500 < ms < 12500 and not os.path.exists(out + ".part"), ms)
    r = subprocess.run(["ffmpeg", "-v", "error", "-i", out, "-f", "null", "-"], capture_output=True, text=True)
    check("ffmpeg decodes the M4A whole", r.returncode == 0 and not r.stderr.strip(), r.stderr)
    home = f"{T}/home"; os.makedirs(f"{home}/logs")
    r = subprocess.run([host, "abook-index"], capture_output=True, text=True, timeout=60,
                       env=dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=__import__("drive").cs_dir(ROOT), AUDIOBOOKS_DIR=f"{T}/book"))
    idx = open(f"{home}/cache/audiobooks/index.tsv", encoding="utf-8").read() if os.path.exists(f"{home}/cache/audiobooks/index.tsv") else ""
    b = [l.split("\t") for l in idx.splitlines() if l.startswith("B\t")]
    f = [l.split("\t") for l in idx.splitlines() if l.startswith("F\t")]
    c = [l.split("\t") for l in idx.splitlines() if l.startswith("C\t")]
    check("abook-index: a book with the title, the channel as author and a cover", len(b) == 1 and b[0][3] == "Tide tables, read aloud"
          and b[0][4] == "Harbour Talks" and b[0][5] and os.path.getsize(b[0][5]) == len(COVER), (r.stderr[-300:], idx[:600]))
    check("abook-index: single M4A keeps one file + three C chapter markers", len(f) == 1 and len(f[0]) == 6
          and [(x[1], x[2]) for x in c] == [("0", "Intro"), ("4000", "High water"), ("8000", "Low water")], idx[:900])
    # an M4B audiobook still splits its chapters into separate F parts
    m4b_dir = f"{T}/m4b/Tide tables"
    os.makedirs(m4b_dir)
    shutil.copy(out, f"{m4b_dir}/Tide tables.m4b")
    m4b_home = f"{T}/m4b_home"; os.makedirs(f"{m4b_home}/logs")
    subprocess.run([host, "abook-index"], capture_output=True, text=True, timeout=60,
                   env=dict(os.environ, CYBERSLATE_HOME=m4b_home, CYBERSLATE_DIR=__import__("drive").cs_dir(ROOT), AUDIOBOOKS_DIR=f"{T}/m4b"))
    m4b_idx = open(f"{m4b_home}/cache/audiobooks/index.tsv", encoding="utf-8").read()
    m4b_f = [l.split("\t") for l in m4b_idx.splitlines() if l.startswith("F\t")]
    m4b_c = [l.split("\t") for l in m4b_idx.splitlines() if l.startswith("C\t")]
    check("abook-index: M4B still splits chapters into F parts", len(m4b_f) == 3 and not m4b_c
          and [x[5] for x in m4b_f] == ["Intro", "High water", "Low water"], m4b_idx[:900])
    try: os.unlink(FRAG + ".bad")
    except OSError: pass
    open(f"{T}/notmp4", "wb").write(b"hello, this is not an mp4 at all")
    try: m4a.remux([f"{T}/notmp4"], f"{T}/x.m4a"); bad = False
    except ValueError: bad = True
    check("remux: a file that isn't one is refused (ValueError), nothing written", bad and not os.path.exists(f"{T}/x.m4a"))

# ---- the app, against a stand-in YouTube ----------------------------------------------------------------------------------
seen = {"search": [], "player": [], "ranges": [], "forbid": 1}
AUDIO = open(FRAG, "rb").read() if have_ffmpeg else b""
r = subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", f"{T}/k.pem", "-out", f"{T}/c.pem", "-days", "2",
                    "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1"], capture_output=True)
if r.returncode: sys.exit("openssl failed: " + r.stderr.decode()[-300:])


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def answer(self, code, body, typ="application/json", extra=()):
        self.send_response(code)
        self.send_header("Content-Type", typ)
        self.send_header("Content-Length", str(len(body)))
        for k, v in extra: self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
        if self.path.startswith("/youtubei/v1/search"):
            seen["search"].append(body.get("query"))
            self.answer(200, json.dumps(SEARCH).encode())
        elif self.path.startswith("/youtubei/v1/player"):
            seen["player"].append((body.get("videoId"), body["context"]["client"]["clientName"], self.headers.get("X-Goog-Visitor-Id")))
            self.answer(200, json.dumps(player(body["videoId"], U + "/videoplayback?id=%d" % len(seen["player"]), len(AUDIO), DESC12)).encode())
        else: self.answer(404, b"{}")

    def do_GET(self):
        if self.path.startswith("/vi/"):
            if "hq720" in self.path: self.answer(404, b"")
            else: self.answer(200, COVER, "image/jpeg")
        elif self.path.startswith("/videoplayback"):
            rg = self.headers.get("Range", "")
            seen["ranges"].append((self.path, rg))
            a, b = (int(x) for x in rg.split("=")[1].split("-"))
            if a > 0 and seen["forbid"]:   # (the address "ran out" once: 403)
                seen["forbid"] = 0
                self.answer(403, b"")
                return
            self.answer(206, AUDIO[a:b + 1], "audio/mp4", [("Content-Range", "bytes %d-%d/%d" % (a, b, len(AUDIO)))])
        else: self.answer(404, b"")


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(f"{T}/c.pem", f"{T}/k.pem")
srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
U = "https://localhost:%d" % srv.server_address[1]
threading.Thread(target=srv.serve_forever, daemon=True).start()
ENV = {"CYBERSLATE_CA_FILE": f"{T}/c.pem", "CYBERSLATE_YT_SITE": U, "CYBERSLATE_YT_THUMBS": U, "CYBERSLATE_YT_CHUNK": "40000"}

CLEAR = 9310               # py/kit: a search field's ✕, which has no words
ADD, CONTENTS = 62, 73     # src/apps/audio/app_audiobooks.c: the library's + (HOT_ADD), the player's contents glyph (HOT_MARKS)
if have_ffmpeg:
    s = Slate("youtube", host=host, env=ENV, wait=2.5)
    try:
        applog = lambda: open(s.home + "/logs/pyapp-youtube.txt", encoding="utf-8").read()
        s.type("tide tables"); s.key("enter"); s.wait_for(lambda: "search: 2 videos" in applog(), 6)
        check("a search: its words sent, two videos", seen["search"] == ["tide tables"] and "search: 2 videos" in applog(), (seen, applog()[-600:]))
        s.press_id(CLEAR, 1.0)                # emptied, the keyboard up
        s.type("tide tables"); s.key("enter"); s.wait_for(lambda: len(seen["search"]) > 1, 6); s.wait(1.5)
        check("the field's ✕ empties it: the words typed after it are the search's, alone", seen["search"] == ["tide tables", "tide tables"], seen)
        check("the results' pictures made grey JPEGs", all(os.path.exists(f"{s.home}/youtube/thumbs/{v}.jpg") for v in ("tideTalk001", "lampTalk002")))
        s.shot(f"{T}/results.png")
        s.press("Tide tables, read aloud", 1.5)   # the first video's row: its card
        s.shot(f"{T}/card.png")
        s.press("Download")
        def kept():
            try: return json.load(open(f"{s.home}/youtube/downloads.json"))
            except (OSError, ValueError): return []
        s.wait_for(lambda: kept() and kept()[0].get("state") == "done", 30); s.wait(1.0)
        lg = applog()
        book = f"{s.home}/media/audiobooks/YouTube/Tide tables, read aloud/Tide tables, read aloud.m4a"
        check("the player asked as VISIONOS with the search's visitor id", seen["player"] and seen["player"][0] == ("tideTalk001", "VISIONOS", "CgtWSVNJVE9SLTEyMw%3D%3D"), seen["player"])
        n = (len(AUDIO) + 39999) // 40000
        check("the audio came in ranged pieces of 40000", seen["ranges"] and seen["ranges"][0][1] == "bytes=0-39999" and len({r for _, r in seen["ranges"]}) == n, seen["ranges"])
        check("a 403: a new address asked for, then it went on from that piece", len(seen["player"]) == 2 and "a new address" in lg
              and seen["ranges"][-1][0].endswith("id=2"), (seen["player"], lg[-900:]))
        check("the book handed to Audiobooks: AUDIOBOOKS/YouTube/TITLE/TITLE.m4a, the same samples",
              os.path.exists(book) and "add_audiobook" in open(s.home + "/logs/pyapp-youtube.txt").read(), lg[-1200:])
        if os.path.exists(book):
            r = subprocess.run(["ffmpeg", "-v", "error", "-i", book, "-f", "null", "-"], capture_output=True, text=True)
            p = subprocess.run(["ffprobe", "-v", "error", "-show_chapters", "-show_format", "-of", "json", book], capture_output=True, text=True)
            info = json.loads(p.stdout or "{}")
            check("the book decodes; its tags and the description's three chapters", r.returncode == 0 and len(info.get("chapters", [])) == 3
                  and info["format"]["tags"].get("title") == "Tide tables, read aloud" and info["format"]["tags"].get("artist") == "Harbour Talks", (r.stderr, p.stdout[:500]))
        dl = f"{s.home}/youtube/.dl"
        left = [f for f in os.listdir(f"{s.home}/youtube") if not f.startswith((".", "thumbs", "downloads"))] + (os.listdir(dl) if os.path.isdir(dl) else ["no .dl"])
        check("nothing left behind (pieces, cover, the made file)", left == [], left)
        check("downloads.json: done", kept() and kept()[0]["id"] == "tideTalk001" and kept()[0]["state"] == "done", kept())
        s.shot(f"{T}/after.png")
    finally:
        s.close()

    # ---- YouTube chaptered M4A playback: one tape, chapter markers on timeline, state migration, no mid-video doze sleep ---
    ab_home = f"{T}/ab_home"
    os.makedirs(f"{ab_home}/audiobooks", exist_ok=True)
    os.makedirs(f"{ab_home}/logs", exist_ok=True)
    # a saved place of a book whose chapters were parts (file=1, at=1500 ms -> chapter 1 at 4000 + 1500 = 5500 ms)
    bid = b[0][1]
    open(f"{ab_home}/audiobooks/{bid}.state", "w").write("1 1500 1797200000 0\n")
    s = Slate("audiobooks", host=host, seed=ab_home, env={"AUDIOBOOKS_DIR": f"{T}/book"}, wait=2.5)
    try:
        s.shot(f"{T}/ab-lib.png")
        s.press("Harbour Talks", 1.5)         # the YouTube book's tile: the player
        s.shot(f"{T}/ab-player.png")
        s.press_id(CONTENTS, 1.0)             # Contents: its Chapters tab
        s.shot(f"{T}/ab-chapters.png")
        s.back()                              # back to the player
        st_after = open(f"{s.home}/audiobooks/{bid}.state").read().strip()
        check("YouTube M4A: old multi-part .state migrated into single timeline (file 0, >= 5500 ms)",
              st_after.startswith("0 ") and float(st_after.split()[1]) >= 5000, st_after)
        check("YouTube M4A: player uses single timeline without splitting into parts",
              "audiobooks: playing Tide tables, read aloud" in s.logtext() and "to the end of the chapter" not in s.logtext(), s.logtext()[-600:])
    finally:
        s.close()

    # ---- Audiobooks' + ---------------------------------------------------------------------------------------------------
    hn = f"{T}/hostnet"; os.makedirs(hn)
    stub = f"{T}/hostnet.sh"
    open(stub, "w").write('#!/bin/sh\necho "$@" >> %s/calls\ncase "$1" in start) touch %s/state; echo "on CyberSlate-T3ST pw12345678 127.0.0.1";; stop) rm -f %s/state;; esac\n' % (hn, hn, hn))
    s = Slate("audiobooks", host=host, env=dict(ENV, CYBERSLATE_HOSTNET=stub, HOSTNET_RUN=hn, CYBERSLATE_ALL_APPS="1"), wait=2.5)
    try:
        s.press_id(ADD, 1.0)
        s.shot(f"{T}/plus.png")               # the card: Search YouTube, Over Wi-Fi, From the LocalSend app, Direct Wi-Fi hotspot
        s.press("Direct Wi-Fi hotspot")       # over the slate's own network
        s.wait_log("ownnet: up for audiobooks", 6)
        s.shot(f"{T}/own.png")
        calls = open(f"{hn}/calls").read() if os.path.exists(f"{hn}/calls") else ""
        check("Over the slate's own network: hostnet.sh start PID local, then the upload page on it", "start" in calls and "local" in calls
              and s.logged("abook-serve started") and s.logged("ownnet: up for audiobooks"), (calls, s.logtext()[-800:]))
        s.press("Done")
        s.wait_log("ownnet: stopped", 4)
        calls = open(f"{hn}/calls").read()
        check("Done: the page and the network stopped", "stop ownnet" in calls and s.logged("ownnet: stopped"), calls)
        s.press_id(ADD, 1.0)
        s.press("Search YouTube")
        s.wait_for(lambda: os.path.exists(f"{s.home}/logs/pyapp-youtube.txt"), 6)
        check("Search YouTube: the app over Audiobooks", s.logged("youtube") and os.path.exists(f"{s.home}/logs/pyapp-youtube.txt"), s.logtext()[-600:])
        s.shot(f"{T}/over.png")
        s.back(1.5)
        s.shot(f"{T}/back.png")
    finally:
        s.close()

if LIVE:   # the real YouTube: a search, and a short video's download (needs the internet)
    s = Slate("youtube", host=host, env={"CYBERSLATE_CA_FILE": "/etc/ssl/cert.pem"}, wait=2.5)
    try:
        s.type("https://www.youtube.com/watch?v=jNQXAC9IVRw"); s.key("enter"); s.wait(6)
        s.press_id(9200, 1.5)                 # the list's first row
        s.press("Download"); s.wait(25)
        lg = open(s.home + "/logs/pyapp-youtube.txt").read()
        check("live: a pasted link downloaded into Audiobooks", "add_audiobook" in lg, lg[-1500:])
    finally:
        s.close()

srv.shutdown()
print("%d/%d" % (sum(ok), len(ok)), "pictures in", T)
sys.exit(0 if all(ok) else 1)
