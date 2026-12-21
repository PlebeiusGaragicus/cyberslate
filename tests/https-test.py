#!/usr/bin/env python3
"""
tests/https-test.py — Python apps' web requests (slate's app.https(), pyapp.c's {"c":"https"} and `cyberslate https-once`)
on the Mac, against a local HTTPS server this test runs (a certificate made for it, given to cyberslate as
CYBERSLATE_CA_FILE), from an app (Quizme, in the test's copy only, asks them all as it opens):
  1. a GET of JSON: ok, the status, the type, resp.json()
  2. a POST of a dict (sent as JSON) with a header of its own: the server saw both
  3. bytes sent with a type of their own
  4. a redirect (a relative Location) followed: the final URL
  5. a 404: not ok, "HTTP 404", its body still there
  6. save=: the answer in the file, not in memory
  7. max_bytes: too big refused, no file left
  8. a server that doesn't answer: timed out, in about its timeout
  9. a certificate cyberslate doesn't trust: refused
 10. a request file outside the app's data folder: refused by cyberslate
 11. the job files cleaned up
 12–17. a login cyberslate keeps for the app (secret_set), a refused one not sent again
 18. an address that is itself the secret (secret_url_set): fetched by name, never said back; only its host is the app's
 19. a granted key in a request's body ({{KEY}}, key_in="body"): there, on no header, to the grant's hosts only
Usage: python3 -I tests/https-test.py [BUILD_DIR/cyberslate-host]
"""
import base64, http.server, json, os, shutil, ssl, subprocess, sys, tempfile, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate

host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-400:]))

TMP = tempfile.mkdtemp(prefix="https-test-")
seen = {}


def cert(name):
    k, c = f"{TMP}/{name}.key", f"{TMP}/{name}.pem"
    r = subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", k, "-out", c, "-days", "2",
                        "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost"], capture_output=True)
    if r.returncode: sys.exit("openssl failed: " + r.stderr.decode()[-300:])
    return k, c


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def answer(self, code, body, typ="application/json", extra=()):
        self.send_response(code)
        self.send_header("Content-Type", typ)
        self.send_header("Content-Length", str(len(body)))
        for k, v in extra: self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        p = self.path
        if p == "/auth":   # (Basic kindle:pw1 only; what came, counted)
            a = self.headers.get("Authorization", "")
            seen.setdefault("auth", []).append(a)
            if a == "Basic " + base64.b64encode(b"kindle:pw1").decode(): self.answer(200, b"welcome", "text/plain", [("ETag", '"e-42"')])
            else: self.answer(401, b"no", "text/plain")
            return
        if p == "/j" or p.startswith("/j?token="): self.answer(200, b'{"height": 978138, "ok": true}')
        elif p == "/hop": self.answer(302, b"", "text/plain", [("Location", "/j?after=hop")])
        elif p.startswith("/j?after=hop"): self.answer(200, b'{"hopped": 1}')
        elif p == "/big": self.answer(200, b"x" * 300000, "application/octet-stream")
        elif p == "/slow": time.sleep(6); self.answer(200, b"late", "text/plain")
        else: self.answer(404, b"no such page", "text/plain")

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        seen[self.path] = (self.headers.get("Content-Type"), self.headers.get("X-Slate"), self.rfile.read(n))
        seen[self.path + " auth"] = self.headers.get("Authorization")
        self.answer(200, b'{"got": %d}' % n)


def serve(name):
    k, c = cert(name)
    http.server.ThreadingHTTPServer.request_queue_size = 64   # (the app asks them all at once)
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
    cx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    cx.load_cert_chain(c, k)
    srv.socket = cx.wrap_socket(srv.socket, server_side=True)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv.server_address[1], c


PORT, CA = serve("trusted")
PORT2, _ = serve("untrusted")
U = f"https://localhost:{PORT}"

# the app: Quizme's copy, asking them all as its first screen opens; each answer a line in its data folder
KD = f"{TMP}/dir"
os.makedirs(KD)
for d in ("fonts", "dict", "skills", "icons"): os.symlink(f"{ROOT}/device/{d}", f"{KD}/{d}")
os.symlink(f"{ROOT}/py", f"{KD}/py")
shutil.copytree(f"{ROOT}/pyapps", f"{KD}/pyapps", ignore=shutil.ignore_patterns("__pycache__"))
shutil.copytree(f"{ROOT}/vibe", f"{KD}/vibe", ignore=shutil.ignore_patterns("__pycache__"))   # (the vibe-coded apps: Quizme, Bitcoin)
QM = f"{KD}/vibe/quizme/main.py"
with open(QM, "a") as f:
    f.write(f'''

# ---- (tests/https-test.py) ----
import time as _t
_done = [False]
def _rec(tag, t0=None):
    def f(r):
        with open(os.path.join(app.data, "https-results.jsonl"), "a") as o:
            o.write(json.dumps({{"tag": tag, "ok": r.ok, "status": r.status, "type": r.type, "url": r.url, "error": r.error,
                                "refused": getattr(r, "refused", False), "headers": getattr(r, "headers", {{}}),
                                "data": r.data.decode("latin-1")[:200], "n": len(r.data),
                                "secs": _t.monotonic() - t0 if t0 else 0}}) + "\\n")
    return f
_enter = Decks.enter
def _go(self):
    _enter(self)
    if _done[0]: return
    _done[0] = True
    a = self.app
    a.https("{U}/j", _rec("get"))
    a.https("{U}/post", _rec("post"), method="POST", body={{"q": "hi"}}, headers={{"X-Slate": "yes"}})
    a.https("{U}/raw", _rec("bytes"), method="POST", body=b"\\x00\\x01\\x02", headers={{"Content-Type": "application/x-test"}})
    a.https("{U}/hop", _rec("hop"))
    a.https("{U}/nope", _rec("404"))
    a.https("{U}/big", _rec("save"), save=os.path.join(a.data, "big.bin"))
    a.https("{U}/big", _rec("max"), save=os.path.join(a.data, "big2.bin"), max_bytes=1000)
    a.https("{U}/slow", _rec("slow", _t.monotonic()), timeout=2)
    a.https("https://localhost:{PORT2}/j", _rec("untrusted"))
    a._jid += 1
    a._jobs[a._jid] = lambda ok, out: _rec("outside")(type("R", (), {{"ok": ok, "status": 0, "type": "", "url": "",
                                                                       "error": out, "data": b""}})())
    a._busy += 1
    a._send({{"c": "https", "id": a._jid, "req": "/tmp/elsewhere.json"}})
    # a login cyberslate keeps (secret_set) on the requests, never the app's to read; a refused one not sent again
    a.secret_set("svc", "localhost", "kindle", "pw1")
    a.secret_set("bad", "localhost", "kindle", "wrong")
    a.secret_set("other", "elsewhere.example", "kindle", "pw1")
    with open(os.path.join(a.data, "secret-info.json"), "w") as o: o.write(json.dumps(a.secret_info("svc")))
    a.https("{U}/auth", _rec("auth"), auth="svc", want=["ETag"])
    a.https("{U}/auth", _rec("other-host"), auth="other")
    def again(r):
        _rec("bad1")(r)
        def fixed(r):
            _rec("bad2")(r)
            a.secret_set("bad", "localhost", "kindle", "pw1")
            a.https("{U}/auth", _rec("bad3"), auth="bad")
        a.https("{U}/auth", fixed, auth="bad")
    a.https("{U}/auth", again, auth="bad")
    # an address that is the secret; a granted key in the body
    a.secret_url_set("feed", "{U}/j?token=s3cret-path")
    with open(os.path.join(a.data, "secret-url-info.json"), "w") as o: o.write(json.dumps(a.secret_info("feed")))
    a.https(None, _rec("secret-url"), secret_url="feed")
    a.https(None, _rec("secret-url-none"), secret_url="nosuch")
    a.https("{U}/keyed", _rec("key-body"), method="POST", body='{{"token":"{{{{KEY}}}}","n":1}}', auth="keys", key_in="body")
    a.https("{U}/keyed2", _rec("key-nobody"), method="POST", body='{{"n":1}}', auth="keys", key_in="body")
    a.https("https://127.0.0.1:{PORT}/keyed3", _rec("key-otherhost"), method="POST", body='{{"token":"{{{{KEY}}}}"}}', auth="keys", key_in="body")
Decks.enter = _go
''')
SEC = f"{TMP}/sec"
os.makedirs(f"{SEC}/grants", mode=0o700)
with open(f"{SEC}/svc.env", "w") as f: f.write('SVC_KEY="k-quo\\te"\n')   # (a key with a backslash: escaped as JSON in the body)
with open(f"{SEC}/grants/quizme", "w") as f: f.write("keys=svc.env:SVC_KEY\nhost=localhost\n")
s = Slate("quizme", host=host, env={"CYBERSLATE_DIR": KD, "CYBERSLATE_CA_FILE": CA, "CYBERSLATE_CHILD_STDERR": "1", "CYBERSLATE_SECRETS": SEC}, wait=2.5)
res_p = f"{s.home}/quizme/https-results.jsonl"
res = {}
for _ in range(60):
    try: res = {r["tag"]: r for r in map(json.loads, open(res_p).read().splitlines())}
    except (OSError, ValueError): pass
    if len(res) >= 19: break
    time.sleep(0.25)
log = s.logtext() + (open(f"{s.home}/logs/pyapp-quizme.txt").read() if os.path.exists(f"{s.home}/logs/pyapp-quizme.txt") else "")
g = lambda k: res.get(k, {})

check("1. a GET of JSON", g("get").get("ok") and g("get").get("status") == 200 and g("get").get("type") == "application/json"
      and json.loads(g("get").get("data", "{}")).get("height") == 978138, g("get") or log)
pt, px, pb = seen.get("/post", (None, None, b""))
check("2. a POST of a dict, with its own header", g("post").get("ok") and pt == "application/json" and px == "yes"
      and json.loads(pb or b"{}") == {"q": "hi"}, (g("post"), seen.get("/post")))
rt, _, rb = seen.get("/raw", (None, None, b""))
check("3. bytes with a type of their own", g("bytes").get("ok") and rt == "application/x-test" and rb == b"\x00\x01\x02", seen.get("/raw"))
check("4. a redirect followed", g("hop").get("ok") and g("hop").get("url") == f"{U}/j?after=hop" and "hopped" in g("hop").get("data", ""), g("hop"))
check("5. a 404: not ok, said, its body kept", not g("404").get("ok", True) and g("404").get("status") == 404
      and g("404").get("error") == "HTTP 404" and g("404").get("data") == "no such page", g("404"))
check("6. save=: in the file, not in memory", g("save").get("ok") and g("save").get("n") == 0
      and os.path.getsize(f"{s.home}/quizme/big.bin") == 300000 if os.path.exists(f"{s.home}/quizme/big.bin") else False, g("save"))
check("7. too big: refused, no file", not g("max").get("ok", True) and "too big" in g("max").get("error", "")
      and not os.path.exists(f"{s.home}/quizme/big2.bin") and not os.path.exists(f"{s.home}/quizme/big2.bin.part"), g("max"))
check("8. no answer: timed out, in about its timeout", not g("slow").get("ok", True) and "Timed out" in g("slow").get("error", "")
      and 1.5 < g("slow").get("secs", 0) < 4.5, g("slow"))
check("9. a certificate not trusted: refused", not g("untrusted").get("ok", True) and g("untrusted").get("error"), g("untrusted"))
check("10. a request outside its data folder: refused", not g("outside").get("ok", True) and "refused" in g("outside").get("error", ""), g("outside"))
check("12. a login on the request (cyberslate's: Basic, to its machine), a header brought back (want)",
      g("auth").get("ok") and g("auth").get("headers", {}).get("etag") == '"e-42"', g("auth"))
info = json.load(open(f"{s.home}/quizme/secret-info.json")) if os.path.exists(f"{s.home}/quizme/secret-info.json") else {}
check("13. secret_info: the machine and login, not the password", info == {"machine": "localhost", "login": "kindle", "password": 1, "url_host": ""}, info)
nf = f"{SEC}/pyapps/quizme/svc.netrc"
check("14. kept root's way: the file 0600, its folder 0700", os.path.exists(nf) and oct(os.stat(nf).st_mode & 0o777) == "0o600"
      and oct(os.stat(os.path.dirname(nf)).st_mode & 0o777) == "0o700", nf)
check("15. a login for another host: not sent", not g("other-host").get("ok", True) and "not sent" in g("other-host").get("error", ""), g("other-host"))
sent = seen.get("auth", [])
check("16. a refused login (401): not sent again (refused), sent once set anew", g("bad1").get("status") == 401 and
      g("bad2").get("refused") and g("bad3").get("ok") and len(sent) == 3, (g("bad1"), g("bad2"), g("bad3"), len(sent)))
logs = s.logtext() + (open(f"{s.home}/logs/pyapp-quizme.txt").read() if os.path.exists(f"{s.home}/logs/pyapp-quizme.txt") else "")
check("17. no password in the logs", "pw1" not in logs and "wrong" not in logs.replace("went wrong", ""), "")
uinfo = json.load(open(f"{s.home}/quizme/secret-url-info.json")) if os.path.exists(f"{s.home}/quizme/secret-url-info.json") else {}
uf = f"{SEC}/pyapps/quizme/feed.url"
check("18. a secret address: fetched by its name, the answer doesn't say from where", g("secret-url").get("ok") and
      "978138" in g("secret-url").get("data", "") and g("secret-url").get("url") == "", g("secret-url"))
check("18. … only its host is the app's to see; kept 0600; in no log", uinfo.get("url_host") == "localhost" and os.path.exists(uf)
      and oct(os.stat(uf).st_mode & 0o777) == "0o600" and "s3cret-path" not in logs, (uinfo, logs[-200:]))
check("18. … a name with none set: said", not g("secret-url-none").get("ok", True) and "No address set" in g("secret-url-none").get("error", ""), g("secret-url-none"))
kb = seen.get("/keyed", (None, None, b""))[2]
check("19. a granted key in the body: where {{KEY}} was, JSON-escaped, on no header", g("key-body").get("ok") and
      json.loads(kb or b"{}") == {"token": "k-quo\\te", "n": 1} and not seen.get("/keyed auth"), (g("key-body"), kb, seen.get("/keyed auth")))
check("19. … no {{KEY}} in the body: not sent", not g("key-nobody").get("ok", True) and "/keyed2" not in seen, g("key-nobody"))
check("19. … a host the grant doesn't name: not sent", not g("key-otherhost").get("ok", True) and "/keyed3" not in seen, g("key-otherhost"))
check("19. … the key in no log", "k-quo" not in logs, "")
left = [f for f in os.listdir(f"{s.home}/quizme/.jobs")] if os.path.isdir(f"{s.home}/quizme/.jobs") else []
check("11. the job files cleaned up", not left, left)
s.close()
shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
