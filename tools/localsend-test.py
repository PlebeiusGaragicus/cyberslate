#!/usr/bin/env python3
"""
tools/localsend-test.py — the LocalSend receiver (src/system/localsend_serve.c, the spike of 2026-12-08) on the Mac
against a sender made here, shaped like LocalSend's (protocol v2 over plain HTTP):
  1. /info and /register say who it is (alias, version, fingerprint, protocol http);
  2. prepare-upload gives a session and a token per file; a second sender meanwhile: 409;
  3. an upload with a Content-Length and one chunked (the Rust client streams) land whole, a name with a path in it
     kept inside the session's folder, two files of one name both kept;
  4. refused: a wrong token (403), a wrong length (400), a wrong sha256 (422, nothing kept);
  5. a text (one file, its preview): 204 and the text;
  6. cancel ends the session: another sender is taken;
  7. it ends by itself when idle.
As the overlay runs it (no --accept-all; --kinds audio,image --max-files 2 --pin):
  8. no PIN, a wrong one: 401 (said once it was wrong); the right one goes on;
  9. a send is asked about (`ask`: who, how many, what was left out) and waits; meanwhile another sender gets 409 and
     a who-are-you is answered; `allow`: only the files of the kinds asked for, two at most, get tokens;
 10. what came is looked at: an "m4b" that isn't one is refused, a "PNG" holding a JPEG is a picture;
 11. `deny`: 403, nothing written; the sender leaving while asked: `gone`;
 12. nothing in it wanted: 403 and `none`; a text when texts weren't asked for: the same;
 13. five wrong PINs: 429 from then on.
The multicast side (224.0.0.167:53317) is not tried here (--if none: it announces nothing): the port is the Mac's own
LocalSend's when that runs, and a test shouldn't show up in the phones nearby (it did, 2026-12-08).
Usage: python3 -I tools/localsend-test.py [BUILD_DIR/rossini-host]
"""
import hashlib, http.client, json, os, shutil, socket, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/rossini/rossini-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-500:]))

TMP = tempfile.mkdtemp(prefix="localsend-test-")
spool = f"{TMP}/spool"
s = socket.socket(); s.bind(("127.0.0.1", 0)); PORT = s.getsockname()[1]; s.close()
log = open(f"{TMP}/log", "w")
p = subprocess.Popen([host, "localsend-serve", spool, "--port", str(PORT), "--alias", "Test \"Slate\"", "--idle", "4",
                      "--if", "none", "--accept-all"],   # (no such interface: nothing is announced to the network the Mac is on)
                     stdout=log, stderr=subprocess.STDOUT)
API = "/api/localsend/v2/"

def req(method, path, body=None, chunked=False, headers=None):
    c = http.client.HTTPConnection("127.0.0.1", PORT, timeout=10)
    h = dict(headers or {})
    if chunked:
        c.putrequest(method, API + path)
        c.putheader("Transfer-Encoding", "chunked")
        c.endheaders()
        for i in range(0, len(body), 70001):
            part = body[i:i + 70001]
            c.send(b"%x\r\n" % len(part) + part + b"\r\n")
        c.send(b"0\r\n\r\n")
    else:
        c.request(method, API + path, body=body, headers=h)
    r = c.getresponse()
    out = r.read()
    c.close()
    return r.status, out

for _ in range(50):   # (until it listens)
    try:
        socket.create_connection(("127.0.0.1", PORT), timeout=0.2).close()
        break
    except OSError:
        time.sleep(0.1)

st, b = req("GET", "info")
me = json.loads(b) if st == 200 else {}
st2, b2 = req("POST", "register", json.dumps({"alias": "Phone", "version": "2.1", "fingerprint": "f" * 64, "port": 53317,
                                               "protocol": "https", "download": False}), headers={"Content-Type": "application/json"})
check("1. /info and /register: who it is", st == 200 and st2 == 200 and json.loads(b2) == me and me.get("alias") == 'Test "Slate"'
      and me.get("protocol") == "http" and me.get("version") and len(me.get("fingerprint", "")) == 32 and me.get("port") == PORT, (st, b, st2, b2))

big = os.urandom(300000)
files = {
    "a": {"id": "a", "fileName": "../../etc/pa:ss.bin", "size": len(big), "fileType": "application/octet-stream",
          "sha256": hashlib.sha256(big).hexdigest()},
    "b": {"id": "b", "fileName": "note.txt", "size": 5, "fileType": "text/plain"},
    "c": {"id": "c", "fileName": "note.txt", "size": 5, "fileType": "text/plain"},
    "d": {"id": "d", "fileName": "bad.bin", "size": 5, "fileType": "application/octet-stream", "sha256": "0" * 64},
}
st, b = req("POST", "prepare-upload", json.dumps({"info": {"alias": "Phone", "version": "2.1", "fingerprint": "f" * 64}, "files": files}))
ses = json.loads(b) if st == 200 else {}
sid, tok = ses.get("sessionId", ""), ses.get("files", {})
st2, _ = req("POST", "prepare-upload", json.dumps({"info": {}, "files": {"x": {"id": "x", "fileName": "x", "size": 1, "fileType": "x"}}}))
check("2. prepare-upload: a session, a token a file; another sender meanwhile 409",
      st == 200 and len(sid) == 32 and sorted(tok) == ["a", "b", "c", "d"] and len(set(tok.values())) == 4 and st2 == 409, (st, b, st2))

def up(fid, body, token=None, **kw):
    return req("POST", f"upload?sessionId={sid}&fileId={fid}&token={token or tok.get(fid)}", body, **kw)[0]

bad = [up("a", big, token="0" * 32), up("b", b"12"), up("d", b"hello")]
got = [up("a", big, chunked=True), up("b", b"hello"), up("c", b"HELLO", chunked=True)]
d = f"{spool}/{sid}"
names = sorted(os.listdir(d)) if os.path.isdir(d) else []
check("3. uploads land whole (a length, chunked), inside the session's folder, two of one name both kept",
      got == [200, 200, 200] and names == ["note (2).txt", "note.txt", "pa_ss.bin"] and open(f"{d}/pa_ss.bin", "rb").read() == big
      and open(f"{d}/note (2).txt", "rb").read() == b"HELLO" and not os.path.exists(f"{TMP}/etc"), (got, names))
check("4. refused: a wrong token 403, a wrong length 400, a wrong sha256 422 and nothing kept", bad == [403, 400, 422], bad)

st, _ = req("POST", f"cancel?sessionId={sid}")
st2, b2 = req("POST", "prepare-upload", json.dumps({"info": {"alias": "Other"}, "files": {
    "m": {"id": "m", "fileName": "m.txt", "size": 9, "fileType": "text/plain", "preview": "see\nhttps://example.com"}}}))
time.sleep(0.2)
text = [f"{r}/{f}" for r, _, fs in os.walk(spool) for f in fs if f == "message.txt"]
check("5. a text: 204 and the text", st2 == 204 and len(text) == 1 and open(text[0]).read() == "see\nhttps://example.com", (st2, b2, text))
check("6. cancel ends the session: another sender is taken", st == 200 and st2 == 204, (st, st2))
try:
    p.wait(timeout=8)
except subprocess.TimeoutExpired:
    p.kill()
log.close()
out = open(f"{TMP}/log").read()
check("7. it ends by itself when idle", p.returncode == 0 and "end idle" in out and "\ngot 300000\t" in out, (p.returncode, out[-400:]))

# ---- as the overlay runs it: its answers on stdin, its lines read here
import threading
s = socket.socket(); s.bind(("127.0.0.1", 0)); PORT = s.getsockname()[1]; s.close()
spool = f"{TMP}/spool2"
p = subprocess.Popen([host, "localsend-serve", spool, "--port", str(PORT), "--if", "none", "--idle", "0", "--kinds", "audio,image",
                      "--max-files", "2", "--pin", "4321"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
lines = []
threading.Thread(target=lambda: [lines.append(l.rstrip("\n")) for l in p.stdout], daemon=True).start()
def line(prefix, since=0, secs=5.0):
    t = time.time()
    while time.time() - t < secs:
        for l in lines[since:]:
            if l.startswith(prefix): return l
        time.sleep(0.05)
    return ""
def say(l): p.stdin.write(l + "\n"); p.stdin.flush()
for _ in range(50):
    try: socket.create_connection(("127.0.0.1", PORT), timeout=0.2).close(); break
    except OSError: time.sleep(0.1)
JPG, M4B = b"\xff\xd8\xff\xe0" + bytes(60), bytes(4) + b"ftypM4B " + bytes(60)
offer = {"info": {"alias": "Ana's iPhone", "deviceModel": "iPhone"}, "files": {
    "e": {"id": "e", "fileName": "book.epub", "size": 10, "fileType": "application/epub+zip"},
    "p": {"id": "p", "fileName": "IMG_1.PNG", "size": len(JPG), "fileType": "image/png"},
    "a": {"id": "a", "fileName": "one.m4b", "size": len(M4B), "fileType": "audio/mp4"},
    "b": {"id": "b", "fileName": "two.m4b", "size": len(M4B), "fileType": "audio/mp4"}}}
st0, _ = req("POST", "prepare-upload", json.dumps(offer))
st1, _ = req("POST", "prepare-upload?pin=0000", json.dumps(offer))
check("8. no PIN, a wrong one: 401, the wrong one said", (st0, st1) == (401, 401) and line("pin-wrong 1") and not line("ask ", secs=0.3), (st0, st1, lines[-4:]))
res = {}
def send(key, path, body): res[key] = req("POST", path, body)
th = threading.Thread(target=send, args=("x", "prepare-upload?pin=4321", json.dumps(offer))); th.start()
ask = line("ask ").split("\t")
sid = ask[0][4:] if ask[0] else ""
busy = req("POST", "prepare-upload?pin=4321", json.dumps(offer))[0], req("GET", "info")[0]
waits = th.is_alive()
say("allow nobody"); say("allow " + sid); th.join(8)
st, b = res.get("x", (0, b""))
tok = json.loads(b).get("files", {}) if st == 200 else {}
check("9. asked about, waiting; another sender 409, a who-are-you answered; allow: the kinds asked for, two at most",
      len(ask) == 9 and ask[2:7] == ["Ana's iPhone", "iPhone", "2", str(len(JPG) + len(M4B)), "2"] and ask[7:] == ["IMG_1.PNG", "one.m4b"]
      and waits and busy == (409, 200) and st == 200 and sorted(tok) == ["a", "p"], (ask, waits, busy, st, b))
def up(fid, body): return req("POST", f"upload?sessionId={sid}&fileId={fid}&token={tok.get(fid)}", body)[0]
u = up("a", bytes(len(M4B))), up("p", JPG)
check("10. what came is looked at: an m4b that isn't one refused, a PNG holding a JPEG kept",
      u == (400, 200) and os.listdir(f"{spool}/{sid}") == ["IMG_1.PNG"] and line("got %d\t%s/IMG_1.PNG" % (len(JPG), sid)), (u, lines[-5:]))
req("POST", f"cancel?sessionId={sid}")
n0 = len(lines)
th = threading.Thread(target=send, args=("d", "prepare-upload?pin=4321", json.dumps(offer))); th.start()
sid2 = line("ask ", n0).split("\t")[0][4:]
say("deny " + sid2); th.join(8)
n1 = len(lines)
c = socket.create_connection(("127.0.0.1", PORT))   # (a sender that asks, then leaves)
body = json.dumps(offer).encode()
c.sendall(b"POST " + API.encode() + b"prepare-upload?pin=4321 HTTP/1.1\r\nContent-Length: %d\r\n\r\n" % len(body) + body)
sid3 = line("ask ", n1).split("\t")[0][4:]
c.close()
check("11. deny: 403, nothing written; the sender leaving while asked: gone",
      res.get("d", (0,))[0] == 403 and line("denied " + sid2, n0) and sid3 and line("gone " + sid3, n1) and not os.path.exists(f"{spool}/{sid2}")
      and not os.path.exists(f"{spool}/{sid3}"), (res.get("d"), lines[n0:]))
n2 = len(lines)
st, _ = req("POST", "prepare-upload?pin=4321", json.dumps({"info": {"alias": "Ana"}, "files": {"e": offer["files"]["e"]}}))
st2, _ = req("POST", "prepare-upload?pin=4321", json.dumps({"info": {"alias": "Ana"}, "files": {
    "m": {"id": "m", "fileName": "m.txt", "size": 2, "fileType": "text/plain", "preview": "hi"}}}))
check("12. nothing in it wanted: 403 and none; a text when texts weren't asked for: the same",
      (st, st2) == (403, 403) and line("none 127.0.0.1\tAna\t1", n2) and not line("ask ", n2, 0.3) and not line("text ", n2, 0.3), (st, st2, lines[n2:]))
w = [req("POST", "prepare-upload?pin=%04d" % i, json.dumps(offer))[0] for i in range(1, 6)]
st, _ = req("POST", "prepare-upload?pin=4321", json.dumps(offer))
check("13. five wrong PINs: 429 from then on, the right one too", w[:3] == [401, 401, 401] and st == 429 and line("pin-wrong 5"), (w, st))
p.terminate()
try: p.wait(timeout=5)
except subprocess.TimeoutExpired: p.kill()
shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
