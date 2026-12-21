#!/usr/bin/env python3
"""touch-replay.py — replay real touches from a kinput ring log through the Mac build (cyberslate-host).

    python3 tools/kindle/touch-replay.py RING.txt CYBERSLATE_HOST [--touches]

RING.txt: what `kinput serve` writes on SIGUSR1 (/mnt/us/cyberslate/logs/kinput-ring.txt;
over SSH: `tools/kssh 'killall -USR1 kinput'`, then copy the file into recon/).
CYBERSLATE_HOST: tools/build.sh --host DIR → DIR/cyberslate-host.

TOUCH_OFFSET="DX DY N" starts the replay with that learned tap offset (the device's dict/touch.txt).
TOUCH_LOG=FILE turns the touch recorder on in the replay and copies its log (upd/kb lines) there at the end.

Default: opens a new entry in the Journal (`cyberslate-host journal`, its + tapped), plays every touch that starts on
the keyboard in real time (with the original timestamps, so ghost/glide timing
rules see what the device saw), saves (‹), and prints the entry's text. Compare builds of
keyboard.c this way. Held backspaces depend on the repeat timer, so text right
before one can differ from what the device showed.

--touches: list each keyboard touch instead: duration, the keys under it, and
the first step sizes (design units between touch reports).
"""
import os, subprocess, sys, tempfile, time

KB_Y = 1024 - 398                      # keyboard.h: KB_Y on the 758×1024 design canvas
PITCH, ROW0, ROW = (758 - 12) / 10, KB_Y + 10, 96
ROWS = [("qwertyuiop", 0), ("asdfghjkl", 0.5), ("zxcvbnm", 1.5)]


def key(x, y):
    r = max(0, min(3, int((max(y, KB_Y) - ROW0 + 3.5) / ROW)))
    if r == 3:
        return "_"
    if r == 2 and x < 6 + 1.5 * PITCH:
        return "^"
    if r == 2 and x > 6 + 8.5 * PITCH:
        return "<"
    s, off = ROWS[r]
    return s[min(range(len(s)), key=lambda i: abs(x - (6 + (off + i + 0.5) * PITCH)))]


def emitted(ring):
    """(raw time, what, x, y) for each line kinput emitted"""
    t = None
    for line in open(ring).read().split("\n"):
        if not line:
            continue
        if not line.startswith(">"):
            t = float(line.split()[0])
            continue
        _, what, x, y = line.split()
        yield t, what, int(x), int(y)


def list_touches(ring):
    touch, n = None, 0
    for t, what, x, y in emitted(ring):
        if what == "down":
            touch = [(t, x, y)]
        elif touch is not None:
            touch.append((t, x, y))
        if what == "up" and touch:
            if touch[0][2] >= KB_Y:
                dur = (touch[-1][0] - touch[0][0]) * 1000
                path = "".join(dict.fromkeys(key(px, py) for _, px, py in touch))
                steps = [abs(b[1] - a[1]) + abs(b[2] - a[2]) for a, b in zip(touch, touch[1:])]
                print(f"{n:4d} {dur:5.0f} ms  {path:6s} steps {steps[:8]}")
                n += 1
            touch = None


def replay(ring, host):
    tmp = tempfile.mkdtemp(prefix="touch-replay-")
    fifo, notes, home = f"{tmp}/in", f"{tmp}/journal", f"{tmp}/home"
    os.mkfifo(fifo)
    os.makedirs(f"{home}/logs")
    os.makedirs(notes)
    if os.environ.get("TOUCH_OFFSET"):   # the device's dict/touch.txt ("DX DY N"), e.g. "-9.92 0.30 99"
        os.makedirs(f"{home}/dict")
        open(f"{home}/dict/touch.txt", "w").write(os.environ["TOUCH_OFFSET"] + "\n")
    if os.environ.get("TOUCH_LOG"):
        open(f"{home}/touchlog", "w").close()
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    env = dict(os.environ, CYBERSLATE_SCREEN="758x1024@212", CYBERSLATE_DIR=f"{root}/kapps", CYBERSLATE_HOME=home,
               CYBERSLATE_STORAGE_TEST="1", CYBERSLATE_LOG=f"{home}/logs/cyberslate.txt", CYBERSLATE_INPUT=fifo, CYBERSLATE_JOURNAL=notes,
               CYBERSLATE_TODO=f"{tmp}/todo")
    proc = subprocess.Popen([host, "journal"], env=env)
    out = open(fifo, "w")

    def send(cs, what, x, y):
        out.write(f"{cs} {what} {x} {y} 0 0\n")
        out.flush()

    time.sleep(1)
    send(99998999000, "down", 574, 44), time.sleep(0.1), send(99998999012, "up", 574, 44)   # the header's +: a new entry
    time.sleep(1)
    keep, prev = False, None
    for t, what, x, y in emitted(ring):
        if what == "down":
            keep = y >= KB_Y
        if not keep:
            continue
        if prev is not None:
            d = t - prev
            time.sleep(min(d + 1000 if d < 0 else d, 1.5))
        prev = t
        send(99999000000 + int(t * 100), what, x, y)   # stamps: the device's, in centiseconds
        if what == "up":
            keep = False
    time.sleep(1.5)
    send(99999999999, "down", 60, 44), time.sleep(0.1), send(99999999999, "up", 60, 44)        # Back: saves
    time.sleep(1)
    proc.terminate()
    if os.environ.get("TOUCH_LOG") and os.path.exists(f"{home}/logs/touch.txt"):
        open(os.environ["TOUCH_LOG"], "w").write(open(f"{home}/logs/touch.txt").read())
    import json
    if os.path.exists(f"{notes}/journal.jsonl"):
        for line in open(f"{notes}/journal.jsonl"):
            print(json.loads(line).get("text", ""))


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    if "--touches" in sys.argv:
        list_touches(sys.argv[1])
    elif len(sys.argv) >= 3:
        replay(sys.argv[1], sys.argv[2])
    else:
        sys.exit(__doc__)
