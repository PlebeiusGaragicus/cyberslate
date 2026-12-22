#!/usr/bin/env python3
"""
tests/localsend-ui-test.py — LocalSend on the slate (src/system/localsend.c, localsend_serve.c) on the Mac by presses of
its words, the phone's LocalSend app stood in for by this test (its requests, as protocol v2 makes them):
  the LocalSend app (Settings) › Receive: the card, its receiver started (and only now), Wi-Fi asked for;
  a send: nothing answered and nothing written until the slate's card (who, how many, how big) is answered;
  Decline: 403, nothing kept; Accept: the files come, each to where it belongs (a book to the Reader's folder, an
  audio file to Audiobooks as a book of its own, a picture to Images' inbox, a file of no kind to `received`, a "book"
  that isn't one to `received` too, a name already there kept beside it), the list says so; a text: in the list, To Journal
  files it as an entry (Journal's inbox); Done: the receiver gone, the spool empty;
  Cancel with nothing sent: nothing changed.
Audiobooks › + › From the LocalSend app: the card asks for audio; of a book and two audio files the two are taken,
  filed as one book (the sender's name and the day), and the library has it. Books › +: books only; the book is in
  the Reader's folder and in the library when the card closes.
A Python app (Quizme, in the test's copy only) asks for pictures, two at most (app.localsend): the card says who wants
  what; of a book and three pictures only two pictures are offered a place; they land in the app's own
  inbox/localsend/ and its `localsend` event names them; nothing went to Books.
  In a check's run (`cyberslate app-check`, the sandbox): no card and no receiver; two sample pictures arrive at once in
  the check's own folder.
Usage: python3 -I tests/localsend-ui-test.py [BUILD_DIR/cyberslate-host]
"""
import http.client, json, os, shutil, socket, subprocess, sys, tempfile, threading, time
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-600:]))

def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p
tmp = tempfile.mkdtemp(prefix="ls-ui-")
port = free_port()
s = drive.Slate("localsend", host=host, env={"CYBERSLATE_LOCALSEND_PORT": str(port), "CYBERSLATE_LOCALSEND_IF": "none", "CYBERSLATE_FAKE_IP": "127.0.0.1",
                                             "CYBERSLATE_RECEIVED": f"{tmp}/received"})
try:
    books, audio, recv, spool = f"{s.home}/media/books", f"{s.home}/media/audiobooks", f"{tmp}/received", f"{s.home}/localsend/spool"
    API = "/api/localsend/v2/"
    def req(method, path, body=None):
        c = http.client.HTTPConnection("127.0.0.1", port, timeout=20)
        try:
            c.request(method, API + path, body=body)
            r = c.getresponse()
            return r.status, r.read()
        except OSError as e: return 0, str(e).encode()
        finally: c.close()
    def wait(f, secs=8.0): return s.wait_for(f, secs)
    def serving(): return any("localsend-serve" in l and str(port) in l for l in subprocess.run(["ps", "-Ao", "args"], capture_output=True, text=True).stdout.splitlines())
    def tree(d): return sorted(os.path.relpath(os.path.join(r, f), d) for r, _, fs in os.walk(d) for f in fs) if os.path.isdir(d) else []

    BOOKS_ADD, AUDIO_ADD = 2, 62   # the header's + in Books (app_books.c: HOT_LOCALSEND) and in Audiobooks (app_audiobooks.c: HOT_ADD), which have no words
    NOWHERE = (512, 500)           # a place in Quizme's list where nothing is: a tap on no control
    check("the app opens with nothing listening", not serving() and req("GET", "info")[0] == 0)
    b0, a0 = tree(books), tree(audio)
    s.press("Receive", 1.5)
    check("Receive: the card, its receiver up, who it is", wait(serving) and wait(lambda: req("GET", "info")[0] == 200) and s.logged("localsend: listening as"))
    s.shot(f"{tmp}/card.png")

    EPUB, JPG, M4B = b"PK\x03\x04" + bytes(200), b"\xff\xd8\xff\xe0" + bytes(300), bytes(4) + b"ftypM4B " + bytes(400)
    FILES = {"e": ("The Odyssey.epub", EPUB), "f": ("fake.epub", b"not a zip at all"), "p": ("IMG_1.PNG", JPG), "a": ("Walden.m4b", M4B),
             "h": ("IMG_2.HEIC", bytes(50)), "d": ("The Odyssey.epub", EPUB + b"2")}
    def offer(alias="Ana's iPhone"):
        return json.dumps({"info": {"alias": alias, "deviceModel": "iPhone", "version": "2.2"},
                           "files": {k: {"id": k, "fileName": n, "size": len(b), "fileType": "application/octet-stream"} for k, (n, b) in FILES.items()}})
    res = {}
    def ask(key): res[key] = req("POST", "prepare-upload", offer())
    th = threading.Thread(target=ask, args=("no",)); th.start()
    check("a send: the slate's card asks, the sender waits, nothing written",
          wait(lambda: s.logged("Ana's iPhone asks to send 6 files")) and th.is_alive() and tree(spool) == [])
    s.shot(f"{tmp}/ask.png")
    s.press("Decline", 1.0); th.join(8)
    check("Decline: 403, nothing kept", res.get("no", (0,))[0] == 403 and s.logged("Ana's iPhone's send declined") and tree(spool) == [], res.get("no"))

    th = threading.Thread(target=ask, args=("yes",)); th.start()
    wait(lambda: s.logtext().count("asks to send 6 files") == 2)
    s.press("Accept", 1.0); th.join(8)
    st, body = res.get("yes", (0, b""))
    ses = json.loads(body) if st == 200 else {}
    up = [req("POST", "upload?sessionId=%s&fileId=%s&token=%s" % (ses.get("sessionId"), k, ses.get("files", {}).get(k)), FILES[k][1])[0] for k in FILES]
    check("Accept: every file comes", st == 200 and up == [200] * 6 and wait(lambda: s.logged("a send from Ana's iPhone is in (6 files so far)")), (st, up))
    st, _ = req("POST", "prepare-upload", json.dumps({"info": {"alias": "Ana's iPhone"}, "files": {
        "m": {"id": "m", "fileName": "m.txt", "size": 20, "fileType": "text/plain", "preview": "Read this:\nhttps://example.com/a"}}}))
    check("a text: taken at once (204)", st == 204 and wait(lambda: s.logged("a text from Ana's iPhone")), st)
    s.shot(f"{tmp}/got.png")
    s.press("Done", 1.5)
    nb, na = [f for f in tree(books) if f not in b0], [f for f in tree(audio) if f not in a0]
    check("Done: a book to the Reader's folder (a second of its name beside it), audio to Audiobooks as its own book",
          nb == ["The Odyssey (2).epub", "The Odyssey.epub"] and na == ["Walden/Walden.m4b"]
          and open(f"{books}/The Odyssey (2).epub", "rb").read() == EPUB + b"2", (nb, na))
    check("a file of no kind and a book that isn't one: the `received` folder", tree(recv) == ["IMG_2.HEIC", "fake.epub"], tree(recv))
    inbox = f"{s.home}/photos/inbox"
    items = [json.load(open(f"{inbox}/{f}")) for f in sorted(os.listdir(inbox)) if f.endswith(".json")] if os.path.isdir(inbox) else []
    check("a picture: handed to Images (its inbox: the file, and an item naming it)",
          items == [{"kind": "localsend", "files": ["IMG_1.PNG"]}] and open(f"{inbox}/localsend/IMG_1.PNG", "rb").read() == JPG, (items, tree(inbox)))
    check("the receiver is gone, the spool empty", wait(lambda: not serving()) and tree(spool) == [] and s.logged("localsend: closed (done, 7 things)"), tree(spool))
    s.shot(f"{tmp}/list.png")
    hist = open(f"{s.home}/localsend/received.tsv").read()
    check("the list: what came, from whom, where it went", hist.count("\n") == 7 and "\tThe Odyssey.epub\tBooks" in hist and "\tWalden.m4b\tAudiobooks" in hist
          and "\tIMG_2.HEIC\treceived" in hist and "\tIMG_1.PNG\tImages" in hist and "Read this: https://example.com/a" in hist, hist)
    inbox = f"{s.home}/journal/inbox"
    n0 = len(os.listdir(inbox)) if os.path.isdir(inbox) else 0
    s.press("To Journal", 1.5)   # (the newest row's: the text)
    items = [json.load(open(f"{inbox}/{f}")) for f in sorted(os.listdir(inbox)) if f.endswith(".json")] if os.path.isdir(inbox) else []
    check("To Journal: the text, whole, as an entry in Journal's inbox; ours gone",
          len(items) == n0 + 1 and items[-1] == {"kind": "entry", "text": "Read this:\nhttps://example.com/a"} and tree(f"{s.home}/localsend/texts") == [], items[-1:])
    time.sleep(2.0)   # (the toast goes by itself)
    s.press("Receive", 1.5)
    wait(serving)
    s.press("Cancel", 1.5)
    check("Cancel with nothing sent: the receiver gone, nothing changed", wait(lambda: not serving()) and s.logged("localsend: closed (cancel, 0 things)")
          and [f for f in tree(books) if f not in b0] == nb)
    s.close()

    # ---- Audiobooks' + and Books' +: the card for their kind
    import re
    def session(app):
        global port, s
        port = free_port()
        s = drive.Slate(app, host=host, env={"CYBERSLATE_LOCALSEND_PORT": str(port), "CYBERSLATE_LOCALSEND_IF": "none", "CYBERSLATE_FAKE_IP": "127.0.0.1",
                                             "CYBERSLATE_RECEIVED": f"{tmp}/received-{app}"}, wait=2.5)
    def send(key, n_asked):
        th = threading.Thread(target=ask, args=(key,)); th.start()
        wait(lambda: s.logged("asks to send %d files" % n_asked))
        s.press("Accept", 1.0); th.join(8)
        st, body = res.get(key, (0, b""))
        ses = json.loads(body) if st == 200 else {}
        toks = ses.get("files", {})
        up = [req("POST", "upload?sessionId=%s&fileId=%s&token=%s" % (ses.get("sessionId"), k, toks[k]), FILES[k][1])[0] for k in toks]
        wait(lambda: s.logged("is in (%d files so far)" % n_asked))
        s.press("Done", 2.5)
        return sorted(toks), up
    MP3 = b"ID3" + bytes(300)
    MOBI = bytes(60) + b"BOOKMOBI" + bytes(40)
    FILES = {"e": ("The Odyssey.epub", EPUB), "m": ("Old.mobi", MOBI), "a": ("Walden 1.m4b", M4B), "b": ("Walden 2.mp3", MP3), "p": ("a.jpg", JPG)}
    session("audiobooks")
    audio, books = f"{s.home}/media/audiobooks", f"{s.home}/media/books"
    a0, b0 = tree(audio), tree(books)
    s.press_id(AUDIO_ADD, 1.2)
    s.shot(f"{tmp}/ab-source.png")
    s.press("From the LocalSend app", 1.5)
    check("Audiobooks' + › From the LocalSend app: the card, for audio", wait(serving) and s.logged("for Audiobooks: audio"), s.logtext()[-300:])
    toks, up = send("ab", 2)
    na = [f for f in tree(audio) if f not in a0]
    day = time.strftime("%Y-%m-%d")
    check("of a book, two audio files and a picture: the two audio files, as one book; the library looks again; Books untouched",
          toks == ["a", "b"] and up == [200, 200] and na == [f"Ana's iPhone {day}/Walden 1.m4b", f"Ana's iPhone {day}/Walden 2.mp3"]
          and tree(books) == b0 and not os.path.exists(f"{tmp}/received-audiobooks") and wait(lambda: not serving()), (toks, up, na))
    s.shot(f"{tmp}/ab-after.png")
    check("the new book is in Audiobooks' index", wait(lambda: "Ana's iPhone" in open(f"{s.home}/cache/audiobooks/index.tsv").read(), 10))
    s.close()
    session("reader")
    books = f"{s.home}/media/books"
    b0 = tree(books)
    def nbooks():
        m = re.findall(r"books: (\d+) \(", s.logtext())
        return int(m[-1]) if m else -1
    n0 = nbooks()
    s.press_id(BOOKS_ADD, 1.5)
    check("Books' +: the card, for books", wait(serving) and s.logged("for Books: book"), s.logtext()[-300:])
    toks, up = send("rd", 1)
    nb = [f for f in tree(books) if f not in b0]
    check("only the book is taken, into the Reader's folder; the library has one more", toks == ["e"] and up == [200] and nb == ["The Odyssey.epub"]
          and wait(lambda: nbooks() == n0 + 1) and wait(lambda: not serving()), (toks, up, nb, n0, nbooks()))
    s.close()

    # ---- a Python app asks: Quizme's copy, at a tap on nothing
    KD = f"{tmp}/dir"
    os.makedirs(KD)
    for d in ("fonts", "dict", "skills", "icons"): os.symlink(f"{root}/device/{d}", f"{KD}/{d}")
    os.symlink(f"{root}/py", f"{KD}/py")
    shutil.copytree(f"{root}/pyapps", f"{KD}/pyapps", ignore=shutil.ignore_patterns("__pycache__"))
    shutil.copytree(f"{root}/vibe", f"{KD}/vibe", ignore=shutil.ignore_patterns("__pycache__"))
    with open(f"{KD}/vibe/quizme/main.py", "a") as f:
        f.write('''

# ---- (tests/localsend-ui-test.py) ----
_event0 = Decks.event
def _event(self, e):
    if e.type == "localsend":
        with open(os.path.join(app.data, "ls.json"), "w") as o:
            json.dump({"why": e.data["why"], "files": e.data["files"], "texts": e.data["texts"],
                       "there": [os.path.isfile(p) for p in e.data["files"]], "inbox": app.inbox_items()}, o)
        return
    if e.type == "tap" and e.hot == -1: app.localsend(kinds=["image"], max_files=2); return
    return _event0(self, e)
Decks.event = _event
''')
    port = free_port()
    s = drive.Slate("quizme", host=host, env={"CYBERSLATE_DIR": KD, "CYBERSLATE_LOCALSEND_PORT": str(port), "CYBERSLATE_LOCALSEND_IF": "none",
                                              "CYBERSLATE_FAKE_IP": "127.0.0.1", "CYBERSLATE_CHILD_STDERR": "1"}, wait=2.5)
    books = f"{s.home}/media/books"
    b0 = tree(books)
    s.tap(*NOWHERE, 1.5)   # (a tap on nothing: the copy asks)
    check("a Python app asks: the card for it, its receiver up", wait(serving) and wait(lambda: req("GET", "info")[0] == 200)
          and s.logged("the receiver started") and s.logged("for Quizme: image"), s.logtext()[-400:])
    s.shot(f"{tmp}/py-card.png")
    FILES = {"e": ("The Odyssey.epub", EPUB), "p": ("a.jpg", JPG), "q": ("b.png", JPG), "r": ("c.jpg", JPG), "j": ("0000000000000-0001.json", b'{"kind":"entry","text":"x"}')}
    th = threading.Thread(target=ask, args=("py",)); th.start()
    wait(lambda: s.logged("asks to send 2 files"))
    check("of a book, three pictures and a file named like an inbox item: two pictures are asked about, three left out",
          s.logged("Ana's iPhone asks to send 2 files") and s.logged("; 3 left out)"), s.logtext()[-300:])
    s.press("Accept", 1.0); th.join(8)
    st, body = res.get("py", (0, b""))
    ses = json.loads(body) if st == 200 else {}
    toks = ses.get("files", {})
    up = [req("POST", "upload?sessionId=%s&fileId=%s&token=%s" % (ses.get("sessionId"), k, toks[k]), FILES[k][1])[0] for k in toks]
    wait(lambda: s.logged("is in (2 files so far)"))
    s.press("Done", 2.0)
    lj = f"{s.home}/quizme/ls.json"
    wait(lambda: os.path.exists(lj))
    r = json.load(open(lj)) if os.path.exists(lj) else {}
    want = [f"{s.home}/quizme/inbox/localsend/a.jpg", f"{s.home}/quizme/inbox/localsend/b.png"]
    check("its event: done, the two pictures in its own inbox/localsend/, there; nothing an inbox item; Books untouched",
          sorted(toks) == ["p", "q"] and up == [200, 200] and r.get("why") == "done" and [os.path.realpath(p) for p in r.get("files", [])] == [os.path.realpath(p) for p in want]
          and r.get("there") == [True, True] and r.get("inbox") == [] and r.get("texts") == [] and tree(books) == b0, (toks, up, r))
    check("the receiver is gone", wait(lambda: not serving()))
    s.close()
    home = f"{tmp}/check-home"
    os.makedirs(home)
    r = subprocess.run([host, "app-check", "quizme", "%d,%d" % NOWHERE], capture_output=True, text=True, timeout=60,
                       env=dict(os.environ, CYBERSLATE_DIR=KD, CYBERSLATE_HOME=home, CYBERSLATE_SCREEN=f"{drive.PANEL_W}x{drive.PANEL_H}@300", CYBERSLATE_LOCALSEND_PORT=str(port)))
    cj = f"{home}/.check/quizme/ls.json"
    c = json.load(open(cj)) if os.path.exists(cj) else {}
    check("a check's run: no receiver; two sample pictures in the check's own folder, its event says done",
          c.get("why") == "done" and [os.path.basename(p) for p in c.get("files", [])] == ["sample-1.png", "sample-2.png"]
          and c.get("there") == [True, True] and all("/.check/quizme/inbox/localsend/" in p for p in c.get("files", [])) and not serving()
          and '"ok":1' in r.stdout, (c, r.stdout[-300:], r.stderr[-200:]))
finally:
    s.close()
if all(ok): shutil.rmtree(tmp, ignore_errors=True)
else: print("its pictures:", tmp)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
