"""tests/offrecord/fakestt.py PORT WORDS.json [MODE] — a stand-in for the Studio's streaming transcription on 127.0.0.1, run on
the Kindle by tests/offrecord-device.py. WORDS.json is what the test's recording "says": [[word, seconds], …] on the
recording's own clock. This server keeps that clock by counting the audio it is sent (every utterance's, one after
another), so each utterance's words are the ones said while it lasted: a partial every 0.5 s of audio, with "tail"
empty once nothing was said for a second (the speaker has paused); the final with each word's time from the
utterance's start, as Parakeet gives them. MODE stuck: the last word stays provisional through every pause (as the
Studio's does when it revised that word at the pause): "tail" is never empty."""
import base64, hashlib, json, socket, struct, sys, threading, time
PORT = int(sys.argv[1]); WORDS = [(w, float(t)) for w, t in json.load(open(sys.argv[2]))]
MODE = sys.argv[3] if len(sys.argv) > 3 else ""
T0 = time.time()
def log(*a): print(f"{time.time()-T0:7.2f} srv:", *a, flush=True)
def recvn(c, n):
    b = b""
    while len(b) < n:
        x = c.recv(n - len(b))
        if not x: raise EOFError
        b += x
    return b
def send(c, obj):
    p = json.dumps(obj).encode(); n = len(p)
    c.sendall(bytes([0x81]) + (bytes([n]) if n < 126 else bytes([126]) + struct.pack(">H", n) if n < 65536 else bytes([127]) + struct.pack(">Q", n)) + p)
def said(a, b): return [(w, t) for w, t in WORDS if a <= t < b]
def serve(c):
    try:
        req = b""
        while b"\r\n\r\n" not in req:
            x = c.recv(4096)
            if not x: return
            req += x
        hd = {l.split(":", 1)[0].lower(): l.split(":", 1)[1].strip() for l in req.decode("latin1").split("\r\n")[1:] if ":" in l}
        if "upgrade" not in hd:
            c.sendall(b"HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"); log("POST refused"); return
        acc = base64.b64encode(hashlib.sha1((hd["sec-websocket-key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        c.sendall(f"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {acc}\r\n\r\n".encode())
        log("ws open")
        seq, total, start, told, last = 0, 0, 0, 0, None   # (bytes of audio in all; where this utterance began; partials told)
        while True:
            b0, b1 = recvn(c, 2); op = b0 & 15; n = b1 & 127
            if n == 126: n = struct.unpack(">H", recvn(c, 2))[0]
            elif n == 127: n = struct.unpack(">Q", recvn(c, 8))[0]
            mask = recvn(c, 4) if b1 & 128 else b"\0\0\0\0"
            data = bytearray(recvn(c, n))
            for i in range(len(data)): data[i] ^= mask[i & 3]
            if op == 8: log("ws close frame"); return
            if op == 2:
                total += len(data)
                if (total - start) // 16000 > told:
                    told = (total - start) // 16000
                    now = total / 32000
                    ws = said(start / 32000, now - 0.3)
                    if not ws: continue
                    quiet = now - ws[-1][1] >= 1.3 and MODE != "stuck"
                    lk, tl = (ws, []) if quiet else (ws[:-1], ws[-1:])
                    pair = (" ".join(w for w, _ in lk), " ".join(w for w, _ in tl))
                    if pair == last: continue
                    last = pair
                    send(c, {"type": "partial", "text": " ".join(x for x in pair if x), "locked": pair[0], "tail": pair[1], "seq": seq})
                continue
            if op != 1: continue
            ev = json.loads(data.decode()); k = ev.get("type")
            if k == "ping": send(c, {"type": "pong"})
            elif k == "start":
                seq = ev.get("seq", seq + 1); start, told, last = total, 0, None
                send(c, {"type": "started", "seq": seq}); log("start", seq, f"at {total/32000:.2f}s")
            elif k == "cancel": log("cancel", seq, f"{(total-start)/32000:.2f}s let go"); start, told, last = total, 0, None
            elif k == "commit":
                t0 = start / 32000; ws = said(t0, total / 32000 + 0.05)
                sents, cur = [], []
                for w, t in ws:
                    cur.append({"text": " " + w, "start": round(t - t0, 3), "end": round(t - t0 + 0.2, 3)})
                    if w[-1] in ".?!": sents.append(cur); cur = []
                if cur: sents.append(cur)
                out = {"type": "final", "text": " ".join(w for w, _ in ws), "seq": seq}
                if sents: out["sentences"] = [{"text": "".join(x["text"] for x in s).strip(), "start": s[0]["start"], "end": s[-1]["end"], "tokens": s} for s in sents]
                send(c, out); log("final", seq, f"{(total-start)/32000:.2f}s", len(ws), "words"); start, told, last = total, 0, None
            elif k == "close": log("ws close asked"); return
    except (EOFError, OSError) as e:
        log("ws gone", type(e).__name__)
    finally:
        c.close()
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(("127.0.0.1", PORT)); s.listen(8)
log("listening", PORT)
while True:
    c, _ = s.accept(); threading.Thread(target=serve, args=(c,), daemon=True).start()
