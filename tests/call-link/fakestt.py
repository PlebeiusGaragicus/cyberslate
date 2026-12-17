"""tests/call-link/fakestt.py PORT [MODE] — a stand-in for the Studio's transcription on 127.0.0.1, run on the Kindle by
tests/call-link-device.py: the streaming WebSocket (/v1/audio/transcriptions/stream) and the plain POST. Its words are
made up from how much audio came ("phraseSEQ of N.Ns", a partial a second of audio; "posted N s").
MODE: nows (the WebSocket's open is answered 404), slow (a final takes 7 s), err4 (phrase 4's commit is answered with an
error, and the POST with 503, three times each), err_forever (phrase 4 is always refused on both WS and POST)."""
import base64, hashlib, json, os, socket, struct, sys, threading, time
PORT = int(sys.argv[1]); MODE = sys.argv[2] if len(sys.argv) > 2 else ""
T0 = time.time(); ERRS = {"commit": 3, "post": 3}
def log(*a): print(f"{time.time()-T0:7.2f} srv:", *a, flush=True)
def recvn(c, n):
    b = b""
    while len(b) < n:
        x = c.recv(n - len(b))
        if not x: raise EOFError
        b += x
    return b
def send(c, text):
    p = text.encode(); h = bytes([0x81]) + (bytes([len(p)]) if len(p) < 126 else bytes([126]) + struct.pack(">H", len(p)))
    c.sendall(h + p)
def serve(c):
    try:
        req = b""
        while b"\r\n\r\n" not in req:
            x = c.recv(4096)
            if not x: return
            req += x
        head, _, rest = req.partition(b"\r\n\r\n")
        lines = head.decode("latin1").split("\r\n"); hd = {l.split(":", 1)[0].lower(): l.split(":", 1)[1].strip() for l in lines[1:] if ":" in l}
        if "upgrade" not in hd:   # the plain POST
            need = int(hd.get("content-length", "0"))
            if hd.get("expect", "").startswith("100"): c.sendall(b"HTTP/1.1 100 Continue\r\n\r\n")
            while len(rest) < need:
                x = c.recv(65536)
                if not x: break
                rest += x
            if MODE == "err_forever":
                c.sendall(b"HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"); log("POST 503"); return
            if MODE == "err4" and ERRS["post"] > 0:
                ERRS["post"] -= 1; c.sendall(b"HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"); log("POST 503"); return
            body = f"posted {len(rest)//32000} s\n".encode()
            c.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\nContent-Length: %d\r\n\r\n" % len(body) + body)
            log("POST", lines[0], len(rest), "bytes"); return
        if MODE == "nows":
            c.sendall(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"); log("ws refused 404"); return
        acc = base64.b64encode(hashlib.sha1((hd["sec-websocket-key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        c.sendall(f"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {acc}\r\n\r\n".encode())
        log("ws open")
        seq, got, told = 0, 0, 0
        while True:
            b0, b1 = recvn(c, 2); op = b0 & 15; n = b1 & 127
            if n == 126: n = struct.unpack(">H", recvn(c, 2))[0]
            elif n == 127: n = struct.unpack(">Q", recvn(c, 8))[0]
            mask = recvn(c, 4) if b1 & 128 else b"\0\0\0\0"
            data = bytearray(recvn(c, n))
            for i in range(len(data)): data[i] ^= mask[i & 3]
            if op == 8: log("ws close frame"); return
            if op == 2:
                got += len(data)
                if got // 32000 > told:
                    told = got // 32000
                    send(c, json.dumps({"type": "partial", "text": " ".join(f"w{i}" for i in range(1, told + 1)), "seq": seq}))
                continue
            if op != 1: continue
            ev = json.loads(data.decode())
            k = ev.get("type")
            if k == "ping": send(c, '{"type":"pong"}')
            elif k == "start": seq = ev.get("seq", seq + 1); got = told = 0; send(c, json.dumps({"type": "started", "seq": seq})); log("start", seq)
            elif k == "commit":
                if MODE == "slow": time.sleep(7)
                if MODE == "err_forever" and seq == 4:
                    send(c, json.dumps({"type": "error", "error": "permanent", "seq": seq})); log("error", seq); got = told = 0; continue
                if MODE == "err4" and seq == 4 and ERRS["commit"] > 0:
                    ERRS["commit"] -= 1; send(c, json.dumps({"type": "error", "error": "made up", "seq": seq})); log("error", seq); got = told = 0; continue
                send(c, json.dumps({"type": "final", "text": f"phrase{seq} of {got/32000:.1f}s", "seq": seq})); log("final", seq, f"{got/32000:.1f}s"); got = told = 0
            elif k == "close": log("ws close asked"); return
    except (EOFError, OSError) as e:
        log("ws gone", type(e).__name__)
    finally:
        c.close()
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(("127.0.0.1", PORT)); s.listen(8)
log("listening", PORT, MODE)
while True:
    c, _ = s.accept(); threading.Thread(target=serve, args=(c,), daemon=True).start()
