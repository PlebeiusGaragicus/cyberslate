#!/usr/bin/env python3
"""
tools/websocket-test.py — Python apps' WebSockets (slate's app.websocket(), pyapp.c's ws_*, `rossini ws-relay`;
2026-11-29) on the Mac against a small WebSocket server this test runs (a nostr relay's shape: text frames, pings):
  1. it opens (on_open), a text goes and its echo comes back;
  2. a ping from the server between messages doesn't hold anything up;
  3. a long message (200 KB, one frame) comes whole;
  4. two connections at once;
  5. the server closes: on_close, once, with why;
  6. a URL that isn't ws:// or wss://: closed at once, said why.
Usage: python3 -I tools/websocket-test.py [BUILD_DIR/rossini-host]
"""
import base64, hashlib, json, os, shutil, socket, struct, sys, tempfile, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-500:]))


def frame(op, data):
    n = len(data)
    h = bytes([0x80 | op]) + (bytes([n]) if n < 126 else bytes([126]) + struct.pack(">H", n) if n < 65536 else bytes([127]) + struct.pack(">Q", n))
    return h + data


def read_frame(c):
    def exact(n):
        b = b""
        while len(b) < n:
            k = c.recv(n - len(b))
            if not k: raise EOFError
            b += k
        return b
    h = exact(2)
    op, n = h[0] & 15, h[1] & 127
    if n == 126: n = struct.unpack(">H", exact(2))[0]
    elif n == 127: n = struct.unpack(">Q", exact(8))[0]
    mask = exact(4) if h[1] & 128 else b"\0\0\0\0"
    data = bytes(b ^ mask[i % 4] for i, b in enumerate(exact(n)))
    return op, data


def serve(c):
    req = b""
    while b"\r\n\r\n" not in req: req += c.recv(4096)
    key = [l.split(b":", 1)[1].strip() for l in req.split(b"\r\n") if l.lower().startswith(b"sec-websocket-key")][0]
    acc = base64.b64encode(hashlib.sha1(key + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest())
    c.sendall(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + acc + b"\r\n\r\n")
    try:
        while True:
            op, data = read_frame(c)
            if op == 8: break
            if op != 1: continue
            t = data.decode()
            if t == "bye": c.sendall(frame(8, struct.pack(">H", 1000))); break
            if t == "big": c.sendall(frame(1, ("x" * 200000).encode())); continue
            c.sendall(frame(9, b"ping"))   # (a ping first: answered by the relay, nothing for the app)
            c.sendall(frame(1, ("echo:" + t).encode()))
    except (EOFError, OSError): pass
    c.close()


srv = socket.socket()
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("127.0.0.1", 0)); srv.listen(8)
PORT = srv.getsockname()[1]
threading.Thread(target=lambda: [threading.Thread(target=serve, args=(srv.accept()[0],), daemon=True).start() for _ in iter(int, 1)],
                 daemon=True).start()

TMP = tempfile.mkdtemp(prefix="ws-test-")
KD = f"{TMP}/dir"
os.makedirs(KD)
for d in ("fonts", "dict", "skills", "icons"): os.symlink(f"{ROOT}/device/{d}", f"{KD}/{d}")
os.symlink(f"{ROOT}/py", f"{KD}/py")
shutil.copytree(f"{ROOT}/pyapps", f"{KD}/pyapps", ignore=shutil.ignore_patterns("__pycache__"))
shutil.copytree(f"{ROOT}/vibe", f"{KD}/vibe", ignore=shutil.ignore_patterns("__pycache__"))   # (the vibe-coded apps: Quizme, Bitcoin)
with open(f"{KD}/vibe/quizme/main.py", "a") as f:
    f.write(f'''

# ---- (tools/websocket-test.py) ----
def _rec(**kw):
    with open(os.path.join(app.data, "ws-results.jsonl"), "a") as o: o.write(json.dumps(kw) + "\\n")
_enter, _done = Decks.enter, [False]
def _go(self):
    _enter(self)
    if _done[0]: return
    _done[0] = True
    a = self.app
    def on_msg(t):
        _rec(ev="msg", c=1, text=t[:40], n=len(t))
        if t == "echo:hello": w1.send("big")
        elif len(t) == 200000: w1.send("bye")
    w1 = a.websocket("ws://127.0.0.1:{PORT}/", on_msg, lambda why: _rec(ev="closed", c=1, why=why), lambda: (_rec(ev="open", c=1), w1.send("hello")))
    w2 = a.websocket("ws://127.0.0.1:{PORT}/", lambda t: _rec(ev="msg", c=2, text=t), lambda why: _rec(ev="closed", c=2, why=why),
                     lambda: w2.send("second"))
    a.websocket("http://127.0.0.1:{PORT}/", None, lambda why: _rec(ev="closed", c=3, why=why))
Decks.enter = _go
''')
s = Slate("quizme", host=host, env={"KAPPS_DIR": KD}, wait=2.5)
res = []
for _ in range(60):
    try: res = [json.loads(l) for l in open(f"{s.home}/quizme/ws-results.jsonl")]
    except (OSError, ValueError): pass
    if any(r["ev"] == "closed" and r["c"] == 1 for r in res): break
    time.sleep(0.25)
log = open(f"{s.home}/logs/pyapp-quizme.txt").read() if os.path.exists(f"{s.home}/logs/pyapp-quizme.txt") else ""
c1 = [r for r in res if r["c"] == 1]
check("1. opens, a text goes, its echo comes", any(r["ev"] == "open" for r in c1) and any(r.get("text") == "echo:hello" for r in c1), res)
check("2. a ping between messages holds nothing up", any(r.get("n") == 200000 for r in c1), res)
check("3. a long message (200 KB) whole", any(r.get("n") == 200000 and r.get("text") == "x" * 40 for r in c1))
check("4. two at once", any(r["c"] == 2 and r.get("text") == "echo:second" for r in res), res)
closes = [r for r in c1 if r["ev"] == "closed"]
check("5. the server closes: on_close once, why said", len(closes) == 1 and closes[0]["why"], closes)
c3 = [r for r in res if r["c"] == 3]
check("6. not a ws URL: closed at once, why said", c3 and "ws://" in c3[0]["why"], c3)
check("no crash", "CRASH" not in log, log[-400:])
s.close()
shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
