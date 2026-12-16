#!/usr/bin/env python3
# a stand-in for cyberslate-tts (the Reader's tests on the Mac): its protocol, no sound. Every line it gets goes to FAKE_TTS_LOG.
import sys, os, threading, time, queue
log = open(os.environ.get("FAKE_TTS_LOG", "/dev/null"), "a", buffering=1)
lock = threading.Lock()
def out(s):
    with lock:
        sys.stdout.write(s + "\n"); sys.stdout.flush()
q = queue.Queue(); gen = [0]; saves = queue.Queue(); sgen = [0]; done = [0]
WORD = float(os.environ.get("FAKE_TTS_WORD_S", "0.02"))
def player():
    while True:
        g, i, text = q.get()
        if g != gen[0]: continue
        out("start %d" % i)
        if os.environ.get("FAKE_TTS_WORDS"):   # (the engine's word marks: "word ID START END", bytes in the text)
            b, at = text.encode(), 0
            for w in text.split():
                s0 = b.find(w.encode(), at); at = s0 + len(w.encode())
                if g != gen[0]: break
                out("word %d %d %d" % (i, s0, at)); time.sleep(WORD)
        else: time.sleep(WORD * len(text.split()))
        if g == gen[0]: out("end %d" % i)
def saver():
    while True:
        g, text = saves.get()
        time.sleep(float(os.environ.get("FAKE_TTS_SAVE_S", "0.002")))
        if g != sgen[0]: continue
        done[0] += 1
        out("saved %d 0 %d" % (done[0], saves.qsize()))
threading.Thread(target=player, daemon=True).start()
threading.Thread(target=saver, daemon=True).start()
out("ready 0.67 4.00 0 1"); out("out 1 Fake headphones"); out("cloud 1")
for line in sys.stdin:
    line = line.rstrip("\n"); log.write(line + "\n")
    c = line.split(" ", 1)[0]
    if c == "sayc":
        f = line.split(" ", 9)
        if f[2] == "-1" and os.environ.get("FAKE_TTS_NOSAY"): out("nosay " + f[1])   # (a sample the Studio doesn't give)
        else: q.put((gen[0], int(f[1]), f[9]))
    elif c == "sayx":
        f = line.split(" ", 7); q.put((gen[0], int(f[1]), f[7]))
    elif c == "say":
        f = line.split(" ", 2); q.put((gen[0], int(f[1]), f[2]))
    elif c == "stop": gen[0] += 1; out("stopped")
    elif c == "save": saves.put((sgen[0], line))
    elif c == "savestop": sgen[0] += 1; done[0] = 0; out("saved 0 0 0")
    elif c == "quit": break
