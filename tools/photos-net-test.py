#!/usr/bin/env python3
"""
tools/photos-net-test.py — Photos' network (rossini/pyapps/photos/net.py, the app's own since 2026-11-29: photos-sync.sh
until then) on the Mac against a local server shaped like ABVStudio's /photos, through rossini (app.https with the key
the system grants it (SECRETS/grants/photos): photos.env's PHOTOS_KEY as Bearer, the URL from photos.env's PHOTOS_URL):
  1. opening lists the albums (GET /albums.tsv), the key on it, never in the app's hands;
  2. a vote waiting (photos/votes/PID) is sent (POST /PID/vote {"vote":1}), its file gone;
  3. the covers come (GET thumbs?ids=…&px=…&q=80 into grid/: several in one answer); a server without it is asked
     one at a time (GET /PID.jpg?w=W&q=80: tools/images-studio-test.py's server);
  4. a refused key (401): "auth", and not sent again until a key file changes.
Usage: python3 -I tools/photos-net-test.py [BUILD_DIR/rossini-host]
"""
import http.server, json, os, shutil, sys, tempfile, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-500:]))

JPG = open(f"{ROOT}/tools/shots-seed/photos/grid/ph001.jpg", "rb").read()
KEY = {"good": "k-123"}
seen = []
ALBUMS = "net1\tNet album\tlab\t3\t1796000000\tnp1\t1072\t1448\n"
PHOTOS = "".join("np%d\t1072\t1448\t2026-11-20\tcap %d\t-\t-\t-\n" % (i, i) for i in (1, 2, 3))


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def answer(self, code, body, typ="text/plain"):
        self.send_response(code)
        self.send_header("Content-Type", typ)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def authed(self):
        a = self.headers.get("Authorization", "")
        seen.append((self.command, self.path, a))
        if a != "Bearer " + KEY["good"]: self.answer(401, b"no"); return False
        return True

    def do_GET(self):
        if not self.authed(): return
        p = self.path
        if p == "/photos/albums.tsv": self.answer(200, ALBUMS.encode())
        elif p == "/photos/albums/net1/photos.tsv": self.answer(200, PHOTOS.encode())
        elif p.startswith("/photos/np") and ".jpg?w=" in p: time.sleep(0.2); self.answer(200, JPG, "image/jpeg")
        elif p.startswith("/photos/thumbs?ids="):   # (ABVStudio's: "ID\tLENGTH\n" and the bytes, each in turn)
            ids = p.split("ids=")[1].split("&")[0].split(",")
            self.answer(200, b"".join(b"%s\t%d\n" % (i.encode(), len(JPG) if i.startswith("np") else 0) +
                                      (JPG if i.startswith("np") else b"") for i in ids), "application/octet-stream")
        else: self.answer(404, b"no such")

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        body = self.rfile.read(n)
        if not self.authed(): return
        seen.append(("BODY", self.path, body.decode()))
        self.answer(200, b"{}", "application/json")


http.server.ThreadingHTTPServer.request_queue_size = 64
srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
URL = "http://127.0.0.1:%d/photos" % srv.server_address[1]

TMP = tempfile.mkdtemp(prefix="photos-net-test-")
seed = f"{TMP}/seed"
shutil.copytree(f"{ROOT}/tools/shots-seed", seed)
os.makedirs(f"{seed}/photos/votes", exist_ok=True)
open(f"{seed}/photos/votes/ph002", "w").write("1\n")
for f in ("albums.tsv",): os.unlink(f"{seed}/photos/{f}")   # (nothing listed yet: the list comes from the server)
shutil.rmtree(f"{seed}/photos/albums", ignore_errors=True)


def secrets(key):
    sec = f"{TMP}/sec"
    os.makedirs(sec, mode=0o700, exist_ok=True)
    with open(f"{sec}/photos.env", "w") as f: f.write("PHOTOS_URL=%s\nPHOTOS_KEY=%s\n" % (URL, key))
    os.chmod(f"{sec}/photos.env", 0o600)
    os.makedirs(f"{sec}/grants", mode=0o700, exist_ok=True)   # (the system's grant, as on the Kindle: docs/device-state.md)
    with open(f"{sec}/grants/photos", "w") as f:
        f.write("keys=photos.env:PHOTOS_KEY storytime.env:STORY_KEY llm.env:API_KEY\nhost=api.abvstudio.net 127.0.0.1\n")   # (the test's server)
    return sec


s = Slate("photos", host=host, seed=seed, env={"KAPPS_FAKE_IP": "192.168.1.9", "ROSSINI_SECRETS": secrets(KEY["good"])}, wait=2.5)
for _ in range(60):
    if os.path.exists(f"{s.home}/photos/grid/np1.jpg") and any(m == "BODY" for m, _, _ in seen): break
    time.sleep(0.25)
time.sleep(1.0)
gets = [p for m, p, a in seen if m == "GET"]
check("1. opening lists the albums, the key added by rossini", "/photos/albums.tsv" in gets and
      all(a == "Bearer k-123" for m, p, a in seen if m in ("GET", "POST")), seen[:6])
check("   … the list kept", os.path.exists(f"{s.home}/photos/albums.tsv") and "Net album" in open(f"{s.home}/photos/albums.tsv").read())
body = next((b for m, p, b in seen if m == "BODY" and p == "/photos/ph002/vote"), "")
check("2. a vote waiting: sent ({\"vote\": 1}), its file gone", json.loads(body or "{}") == {"vote": 1} and
      not os.path.exists(f"{s.home}/photos/votes/ph002"), (body, os.listdir(f"{s.home}/photos/votes")))
check("3. the covers came (grid/, several in one answer)", (os.path.getsize(f"{s.home}/photos/grid/np1.jpg") == len(JPG) if
      os.path.exists(f"{s.home}/photos/grid/np1.jpg") else False) and any(p.startswith("/photos/thumbs?ids=") and "np1" in p
      for p in gets) and not any(p.startswith("/photos/np1.jpg") for p in gets), gets)
log = s.logtext() + (open(f"{s.home}/logs/pyapp-photos.txt").read() if os.path.exists(f"{s.home}/logs/pyapp-photos.txt") else "")
check("   … the key in no log", "k-123" not in log)
home1 = f"{TMP}/h1"
shutil.copytree(s.home, home1, symlinks=True)
s.close()

KEY["good"] = "k-new"   # (the server's key changed: ours is refused)
n0 = len(seen)
s = Slate("photos", host=host, seed=home1, env={"KAPPS_FAKE_IP": "192.168.1.9", "ROSSINI_SECRETS": secrets("k-123")}, wait=2.5)
time.sleep(3)
s.tap(379, 50, wait=3)   # (the status line: list again)
first = len([1 for m, p, a in seen[n0:] if m == "GET"])
check("4. a refused key: auth said, and not sent again", first == 1 and ("photos: auth" in s.logtext() or "auth" in log),
      (seen[n0:], s.logtext()[-300:]))
s.close()
shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
