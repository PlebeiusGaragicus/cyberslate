#!/usr/bin/env python3
"""
tests/images-received-test.py — Images' Received album (pyapps/photos) on the Mac by presses of its words, a phone's
LocalSend app stood in for by this test and ABVStudio by a server here:
  1. pictures the LocalSend app (Settings) handed over while Images was closed (its inbox: a file in inbox/localsend/
     and an item naming it) are in Received when it opens: kept as they came (received/orig/) and as a grey JPEG
     beside (app.image_shrink), listed in received/index.json; the inbox left empty;
  2. Received › + Receive: the LocalSend card, for pictures; of two pictures and a "jpg" that isn't one, the two are
     kept and the third dropped, nothing of it left;
  3. a picture opened, Use: its file as it came is sent to ABVStudio (POST /photos/studio/uploads, the key on it, the
     bytes the same), the take it became is kept, and Create opens with it as a reference;
  4. Use again: not sent twice;
  5. Delete asks first; Delete: the picture, its original and its line are gone.
Usage: python3 -I tests/images-received-test.py [BUILD_DIR/cyberslate-host]
"""
import http.client, http.server, json, os, shutil, socket, subprocess, sys, tempfile, threading, time, urllib.parse
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate

host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-600:]))

PICS = [open(f"{ROOT}/tools/shots-seed/photos/grid/ph00%d.jpg" % i, "rb").read() for i in (1, 2, 3)]
KEY = "k-received-test"
HOT_LOCALSEND, HOT_CARD0, HOT_V_CLOSE = 901, 100, 6   # pyapps/photos/main.py: the top bar's LocalSend glyph; an album's first picture; the viewer's ‹
calls, uploads = [], []
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def answer(self, code, body, typ="application/json"):
        if not isinstance(body, bytes): body = json.dumps(body).encode()
        self.send_response(code); self.send_header("Content-Type", typ); self.send_header("Content-Length", str(len(body)))
        self.end_headers(); self.wfile.write(body)
    def do_GET(self):
        p = self.path
        calls.append(("GET", p))
        if p.startswith("/photos/albums.tsv"): self.answer(200, b"", "text/plain")
        elif p.startswith("/photos/studio/capabilities"): self.answer(200, {"engines": [], "styles": [], "templates": [], "queue": {}})
        elif p.startswith("/photos/studio/"): self.answer(200, {"items": [], "batches": []})
        else: self.answer(404, b"no", "text/plain")
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        calls.append(("POST", self.path))
        if self.path.startswith("/photos/studio/uploads"):
            name = urllib.parse.parse_qs(urllib.parse.urlsplit(self.path).query).get("name", [""])[0]
            uploads.append({"name": name, "body": body, "auth": self.headers.get("Authorization", "")})
            self.answer(201, {"take_id": "t-up-%d" % len(uploads), "project_id": "p-kindle", "width": 300, "height": 400})
        else: self.answer(200, {})
srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()

tmp = tempfile.mkdtemp(prefix="img-recv-")
sec = f"{tmp}/sec"
os.makedirs(f"{sec}/grants", mode=0o700)
open(f"{sec}/photos.env", "w").write(f"PHOTOS_URL=http://127.0.0.1:{srv.server_port}/photos\nPHOTOS_KEY={KEY}\n")
open(f"{sec}/grants/photos", "w").write("keys=photos.env:PHOTOS_KEY\nhost=127.0.0.1\n")
seed = f"{tmp}/seed"
shutil.copytree(f"{ROOT}/tools/shots-seed", seed)
os.makedirs(f"{seed}/photos/inbox/localsend")   # (what the LocalSend app left while Images was closed)
open(f"{seed}/photos/inbox/localsend/From Ana.jpg", "wb").write(PICS[2])
json.dump({"kind": "localsend", "files": ["From Ana.jpg"]}, open(f"{seed}/photos/inbox/0000000000001-0001.json", "w"))
s0 = socket.socket(); s0.bind(("127.0.0.1", 0)); port = s0.getsockname()[1]; s0.close()
s = Slate("photos:album:received", host=host, seed=seed, wait=3.0,
          env={"CYBERSLATE_FAKE_IP": "192.168.1.9", "CYBERSLATE_SECRETS": sec, "CYBERSLATE_LOCALSEND_PORT": str(port), "CYBERSLATE_LOCALSEND_IF": "none"})
wait = s.wait_for
try:
    P = f"{s.home}/photos"
    def index():
        try: return json.load(open(f"{P}/received/index.json"))
        except (OSError, ValueError): return {}
    def tree(d): return sorted(os.path.relpath(os.path.join(r, f), d) for r, _, fs in os.walk(d) for f in fs) if os.path.isdir(d) else []
    def log(): return s.logtext() + (open(f"{s.home}/logs/pyapp-photos.txt").read() if os.path.exists(f"{s.home}/logs/pyapp-photos.txt") else "")

    wait(lambda: len(index()) == 1, 10)
    ix = index()
    pid0 = next(iter(ix), "")
    check("1. a picture handed over while Images was closed is in Received: as it came, and a grey JPEG beside; the inbox empty",
          len(ix) == 1 and pid0.startswith("recv-") and ix[pid0]["name"] == "From Ana.jpg" and ix[pid0]["w"] > 0
          and open(f"{P}/received/orig/{ix[pid0]['orig']}", "rb").read() == PICS[2] and os.path.getsize(f"{P}/received/{pid0}.jpg") > 0
          and tree(f"{P}/inbox") == [], (ix, tree(f"{P}/received"), tree(f"{P}/inbox"), log()[-400:]))
    s.shot(f"{tmp}/album-1.png")

    API = "/api/localsend/v2/"
    def req(path, body=None):
        c = http.client.HTTPConnection("127.0.0.1", port, timeout=20)
        try:
            c.request("POST", API + path, body=body); r = c.getresponse(); return r.status, r.read()
        except OSError as e: return 0, str(e).encode()
        finally: c.close()
    def serving(): return any("localsend-serve" in l and str(port) in l for l in subprocess.run(["ps", "-Ao", "args"], capture_output=True, text=True).stdout.splitlines())
    s.press("+ Receive", 2.0)
    check("2a. + Receive: the LocalSend card, for pictures", wait(serving, 10) and wait(lambda: "for Images: image" in log(), 10), log()[-300:])
    s.shot(f"{tmp}/card.png")
    FILES = {"a": ("IMG_1.JPG", PICS[0]), "b": ("b.png", PICS[1]), "x": ("bad.jpg", b"\xff\xd8\xff\xe0" + bytes(500)), "e": ("book.epub", b"PK\x03\x04")}
    res = {}
    def ask(): res["r"] = req("prepare-upload", json.dumps({"info": {"alias": "Ana's iPhone", "deviceModel": "iPhone"}, "files": {
        k: {"id": k, "fileName": n, "size": len(b), "fileType": "image/jpeg"} for k, (n, b) in FILES.items()}}))
    th = threading.Thread(target=ask); th.start()
    wait(lambda: "asks to send 3 files" in log(), 10)
    s.press("Accept", 1.0); th.join(8)
    st, body = res.get("r", (0, b""))
    ses = json.loads(body) if st == 200 else {}
    up = [req("upload?sessionId=%s&fileId=%s&token=%s" % (ses.get("sessionId"), k, t), FILES[k][1])[0] for k, t in ses.get("files", {}).items()]
    wait(lambda: "is in (3 files so far)" in log(), 10)
    s.press("Done", 2.0)
    wait(lambda: len(index()) == 3 and "bad.jpg isn't a picture" in log(), 10)
    ix = index()
    names = sorted(v["name"] for v in ix.values())
    check("2b. two pictures kept, a jpg that isn't one dropped whole, a book never taken; the album has three now",
          sorted(ses.get("files", {})) == ["a", "b", "x"] and up == [200, 200, 200] and names == ["From Ana.jpg", "IMG_1.JPG", "b.png"]
          and len(tree(f"{P}/received")) == 7 and tree(f"{P}/inbox") == [] and not serving(), (up, names, tree(f"{P}/received"), log()[-500:]))
    time.sleep(1.5)
    s.shot(f"{tmp}/album-3.png")

    newest = sorted(ix)[-1]
    s.press_id(HOT_CARD0, 2.0)   # the first picture (the newest)
    s.shot(f"{tmp}/view.png")
    s.press("Use", 3.0)
    wait(lambda: len(uploads) == 1 and index().get(newest, {}).get("take_id") == "t-up-1", 10)
    check("3. Use: the picture as it came goes to ABVStudio with the key, its take is kept, Create opens with it",
          len(uploads) == 1 and uploads[0]["auth"] == "Bearer " + KEY and uploads[0]["name"] == ix[newest]["name"]
          and uploads[0]["body"] == dict((n, b) for n, b in FILES.values())[ix[newest]["name"]] and index()[newest]["take_id"] == "t-up-1"
          and "is take t-up-1 at ABVStudio" in log(), (len(uploads), index().get(newest), log()[-400:]))
    s.shot(f"{tmp}/create.png")
    s.back(2.0)            # Create's
    s.press("Use", 2.5)    # again
    s.shot(f"{tmp}/create-2.png")
    check("4. Use again: not sent twice", len(uploads) == 1, len(uploads))
    s.back(2.0)
    s.press("Delete", 1.5) # it asks
    s.shot(f"{tmp}/confirm.png")
    check("5a. Delete asks first: nothing gone yet", newest in index() and os.path.exists(f"{P}/received/{newest}.jpg"))
    orig = f"{P}/received/orig/{ix[newest]['orig']}"
    s.press("Delete", 2.0)   # the card's own
    check("5b. Delete: the picture, its original and its line are gone; two are left", newest not in index() and len(index()) == 2
          and not os.path.exists(f"{P}/received/{newest}.jpg") and not os.path.exists(orig) and "received picture %s deleted" % newest in log(),
          (index(), tree(f"{P}/received")))

    # 6. Images home top-bar LocalSend icon button receives a real PNG and opens Received
    s.press_id(HOT_V_CLOSE, 1.5); s.back(1.5)   # the viewer's own ‹ (it shows the next picture), then the album's: Images' home
    PNG = open(f"{ROOT}/device/icons/ss-today.png", "rb").read()
    assert PNG[:4] == b"\x89PNG"
    s.press_id(HOT_LOCALSEND, 2.0)   # the top bar's LocalSend glyph
    check("6a. Images top-bar LocalSend button opens the receive card", wait(serving, 10), log()[-300:])
    res2 = {}
    def ask2(): res2["r"] = req("prepare-upload", json.dumps({"info": {"alias": "Ana's Mac", "deviceModel": "Mac"}, "files": {
        "p": {"id": "p", "fileName": "diagram.png", "size": len(PNG), "fileType": "image/png"}}}))
    th2 = threading.Thread(target=ask2); th2.start()
    wait(lambda: "Ana's Mac asks to send 1 files" in log(), 10)
    s.press("Accept", 1.0); th2.join(8)
    st2, body2 = res2.get("r", (0, b""))
    ses2 = json.loads(body2) if st2 == 200 else {}
    up2 = [req("upload?sessionId=%s&fileId=%s&token=%s" % (ses2.get("sessionId"), k, t), PNG)[0] for k, t in ses2.get("files", {}).items()]
    wait(lambda: "Ana's Mac is in (1 files so far)" in log(), 10)
    s.press("Done", 2.0)
    wait(lambda: any(v["name"] == "diagram.png" for v in index().values()), 10)
    ix2 = index()
    pid_png = next((k for k, v in ix2.items() if v["name"] == "diagram.png"), "")
    check("6b. real PNG received via top-bar button, kept intact, and Received opened",
          st2 == 200 and up2 == [200] and bool(pid_png) and ix2[pid_png]["orig"].endswith(".png")
          and open(f"{P}/received/orig/{ix2[pid_png]['orig']}", "rb").read() == PNG
          and os.path.getsize(f"{P}/received/{pid_png}.jpg") > 0 and log().count("photos: album received") >= 2,
          (st2, up2, ix2.get(pid_png), log()[-400:]))
finally:
    s.close(); srv.shutdown()
if all(ok) and not os.environ.get("KEEP"): shutil.rmtree(tmp, ignore_errors=True)
else: print("its pictures:", tmp)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
