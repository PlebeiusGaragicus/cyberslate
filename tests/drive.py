#!/usr/bin/env python3
"""
tests/drive.py — the CyberSlate on the Mac (cyberslate-host) driven by taps, with pictures: the harness the tap tests and
the guide share.

As a module:
    from drive import Slate
    s = Slate("vibecode")                 # a fresh copy of tools/shots-seed as its home, the app started
    s.tap(690, 44); s.type("hi"); s.key("enter"); s.hold(300, 500); s.swipe(380, 900, 380, 300)
    s.shot("/path/out.png")               # the screen now (the app's own framebuffer, 1072x1448 grey)
    s.press_shot(140, 300, "/path/p.png") # … with a finger down there: the press highlight's shape
    s.logged("open field")                # a line of its log has that
    s.close()
Coordinates are design units (758 x 1024), as the code's.

As a command (the same actions as tools/kindle/kdrive.py, which drives a Kindle over SSH):
    python3 -I tests/drive.py [--host BIN] [--env K=V]… APP ACTION…
    ACTION: tap X Y | hold X Y [S] | swipe X Y X2 Y2 | type TEXT | key NAME | wait S | shot OUT.png
e.g. python3 -I tests/drive.py apps tap 690 44 wait 1 shot /tmp/cc.png

The home: tools/shots-seed (invented data: no one's own). The clock is the real one unless SHOT_NOW is set in the
environment, as tools/shots.sh sets it (its faked `date` and Kindle tools aren't here: lipc calls fail
quietly, as on any Mac run).
"""
import os, shutil, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCALE = 1680 / 1024.0
# the words the app's input takes as a key, not as text (ui.c typed, the editor's keys)
KEY_WORDS = {"enter", "space", "backspace", "delete", "tab", "esc", "left", "right", "up", "down", "home", "end"}


def png_rows(path):
    """A PNG's pixel rows (bytes each; any colour type, 8 bits), for comparing a part of two shots."""
    import struct, zlib
    d = open(path, "rb").read()
    i, idat, w, h, ct = 8, b"", 0, 0, 0
    while i < len(d):
        n = struct.unpack(">I", d[i:i + 4])[0]
        t, c = d[i + 4:i + 8], d[i + 8:i + 8 + n]
        i += 12 + n
        if t == b"IHDR": w, h, _, ct = struct.unpack(">IIBB", c[:10])
        elif t == b"IDAT": idat += c
    bpp = {0: 1, 2: 3, 4: 2, 6: 4}[ct]
    raw, s, rows, prev, o = zlib.decompress(idat), w * bpp, [], bytearray(w * bpp), 0
    for _ in range(h):
        f, line = raw[o], bytearray(raw[o + 1:o + 1 + s])
        o += 1 + s
        for x in range(s):
            a = line[x - bpp] if x >= bpp else 0
            b, c = prev[x], prev[x - bpp] if x >= bpp else 0
            if f == 1: line[x] = (line[x] + a) & 255
            elif f == 2: line[x] = (line[x] + b) & 255
            elif f == 3: line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(bytes(line))
        prev = line
    return rows


def overlay(home, extra):
    """The folder EXTRA laid over HOME: its files put in, a NAME.append added to the end of NAME (the guide's Journal
    memo: one line more in journal.jsonl)."""
    for top, _, files in os.walk(extra):
        rel = os.path.relpath(top, extra)
        os.makedirs(os.path.join(home, rel), exist_ok=True)
        for f in files:
            src, dst = os.path.join(top, f), os.path.join(home, rel, f)
            if f.endswith(".append"):
                with open(dst[:-7], "ab") as o, open(src, "rb") as i: o.write(i.read())
            else: shutil.copy(src, dst)


def make_cs_dir(dst, root=ROOT, skip=()):
    """Build a symlinked CYBERSLATE_DIR tree pointing at the flattened repo layout."""
    os.makedirs(dst, exist_ok=True)
    for d in ("py", "pyapps", "vibe", "examples", "bin"):
        p = f"{root}/{d}"
        if d not in skip and os.path.exists(p) and not os.path.lexists(f"{dst}/{d}"):
            os.symlink(p, f"{dst}/{d}")
    for d in ("fonts", "dict", "icons", "pictures", "pages"):
        p = f"{root}/device/{d}"
        if d not in skip and os.path.exists(p) and not os.path.lexists(f"{dst}/{d}"):
            os.symlink(p, f"{dst}/{d}")
    for f in os.listdir(f"{root}/device"):
        if f.endswith(".sh") and f not in skip and not os.path.lexists(f"{dst}/{f}"):
            os.symlink(f"{root}/device/{f}", f"{dst}/{f}")
    return dst


def cs_dir(root=ROOT):
    """Return a reusable symlinked CYBERSLATE_DIR under .build/cs-dir."""
    return make_cs_dir(f"{root}/.build/cs-dir", root)


class Slate:
    def __init__(self, app, host=None, env=None, seed=None, wait=2.0, world=False):
        """world=True: everything tools/shots.sh gives a screen (its `--env`): the faked Kindle tools (Wi-Fi
        connected, a battery, no network), the fixed clock (2026-11-12 10:30 Pacific, the seed's today) and the seed's
        file times. For the guide's pictures. Without it: the bare seed and the real clock (the tap tests).
        With world, SEED is a folder laid over that home (overlay: tools/guide-seeds/)."""
        self.host = host or os.environ.get("CYBERSLATE_HOST") or f"{ROOT}/.build/cyberslate/cyberslate-host"
        self.tmp = tempfile.mkdtemp(prefix="slate-")
        self.home = f"{self.tmp}/home"
        self._daemons = None
        if world:
            from mock_daemons import MockDaemons, DEFAULT_SHOT_PROFILES, DEFAULT_SHOT_SCANS
            r = subprocess.run([f"{ROOT}/tools/shots.sh", "--env", self.tmp], capture_output=True, text=True,
                               env=dict(os.environ, BUILD_DIR=os.path.dirname(self.host)))
            if r.returncode != 0: sys.exit(f"drive.py: shots.sh --env failed: {r.stderr[-300:]}")
            w = dict(l.split("=", 1) for l in r.stdout.splitlines() if "=" in l)
            w.pop("CYBERSLATE_PREVIEW", None)   # (a driven session shows what taps make, not the previews' states)
            self.book = w.pop("SEED_BOOK", "")
            self._daemons = MockDaemons(
                f"{self.tmp}/s", light=12, warmth=0,
                wifi_profiles=DEFAULT_SHOT_PROFILES, wifi_scans=DEFAULT_SHOT_SCANS, bt_state=0,
            )
            w.update(self._daemons.env())
            os.makedirs(f"{self.home}/logs", exist_ok=True)
            if seed: overlay(self.home, seed)
            self.fifo, self.log = f"{self.tmp}/in", f"{self.home}/logs/cyberslate.txt"
            os.mkfifo(self.fifo)
            e = dict(os.environ, **w)
            e.update(CYBERSLATE_LOG=self.log, CYBERSLATE_INPUT=self.fifo, CYBERSLATE_SHOT_LINES="1")
            e.update(env or {})
            self.env = e
            self.p = subprocess.Popen([self.host, app], env=e, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            self.out, self.cs = open(self.fifo, "w"), 99990000000
            time.sleep(wait)
            return
        shutil.copytree(seed or f"{ROOT}/tools/shots-seed", self.home)
        os.makedirs(f"{self.home}/logs", exist_ok=True)
        os.makedirs(f"{self.tmp}/run", exist_ok=True)
        self.fifo, self.log = f"{self.tmp}/in", f"{self.home}/logs/cyberslate.txt"
        os.mkfifo(self.fifo)
        kdir = make_cs_dir(f"{self.tmp}/cyberslate")
        e = dict(os.environ, CYBERSLATE_HOME=self.home, CYBERSLATE_DIR=kdir, CYBERSLATE_SECRETS=f"{self.tmp}/sec",
                 CYBERSLATE_RUN_DIR=f"{self.tmp}/run",
                 CYBERSLATE_BOOKS=f"{self.home}/media/books",
                 AUDIOBOOKS_DIR=f"{self.home}/media/audiobooks", PODCASTS_DIR=f"{self.home}/media/podcasts",
                 CYBERSLATE_STORAGE_TEST="1", CYBERSLATE_LOG=self.log, CYBERSLATE_INPUT=self.fifo, CYBERSLATE_SCREEN="1680x1264@300",
                 CYBERSLATE_SHOT_LINES="1")
        e.update(env or {})
        self.env = e
        self.p = subprocess.Popen([self.host, app], env=e, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.out, self.cs = open(self.fifo, "w"), 99990000000
        time.sleep(wait)

    def sleep_shot(self, mode, path):
        """MODE's sleep screen as `cyberslate sleepscreen MODE --png` draws it, in this session's home and world"""
        if os.path.exists(path): os.remove(path)
        subprocess.run([self.host, "sleepscreen", mode, "--png", path], env=self.env, capture_output=True, timeout=60)
        return os.path.exists(path)

    def _line(self, s):
        self.cs += 5
        self.out.write(f"{self.cs} {s}\n")
        self.out.flush()

    def _touch(self, what, x, y):
        self._line(f"{what} {round(x * SCALE)} {round(y * SCALE)} 0 0")

    def tap(self, x, y, wait=0.6):
        self._touch("down", x, y); time.sleep(0.08)
        self._touch("up", x, y); time.sleep(wait)

    def hold(self, x, y, secs=1.0, wait=0.6):
        self._touch("down", x, y); time.sleep(secs)
        self.cs += int(secs * 100)
        self._touch("up", x, y); time.sleep(wait)

    def swipe(self, x, y, x2, y2, wait=0.6, steps=8):
        self._touch("down", x, y); time.sleep(0.03)
        for i in range(1, steps + 1):
            self._touch("move", x + (x2 - x) * i / steps, y + (y2 - y) * i / steps); time.sleep(0.02)
        self._touch("up", x2, y2); time.sleep(wait)

    def type(self, text, wait=0.3):
        """TEXT typed a word a line, as a keyboard's input does. In a text of several words, a word that is also a key's
        name (up, down, end, enter …) goes a letter a line so ui.c treats it as literal text rather than a control key.
        key(NAME) sends the key."""
        many = len(text.split(" ")) > 1
        for w in text.split(" "):
            for part in (list(w) if many and w.lower() in KEY_WORDS else [w] if w else []): self._line(f"type {part}")
            self._line("type space")
        time.sleep(wait)

    def key(self, name, wait=0.3):
        self._line(f"type {name}"); time.sleep(wait)

    def wait(self, secs): time.sleep(secs)

    def shot(self, path, wait=0.5):
        path = os.path.abspath(path)
        if os.path.exists(path): os.remove(path)
        self._line(f"shot {path}")
        t = time.time()
        while not os.path.exists(path) and time.time() - t < 5: time.sleep(0.05)
        time.sleep(wait)
        return os.path.exists(path)

    def press_shot(self, x, y, path):
        """the screen with a finger down at X, Y (the press highlight as the panel would show it), then lifted far
        enough away that nothing is tapped"""
        self._touch("down", x, y); time.sleep(0.15)
        ok = self.shot(path, wait=0.1)
        self._touch("move", x + 60, y + 60); self._touch("up", x + 60, y + 60); time.sleep(0.4)
        return ok

    def logtext(self):
        try: return open(self.log, errors="replace").read()
        except OSError: return ""

    def logged(self, s): return s in self.logtext()

    def close(self):
        try: self.out.close()
        except OSError: pass
        self.p.terminate()
        try: self.p.wait(5)
        except subprocess.TimeoutExpired: self.p.kill()
        if self._daemons:
            self._daemons.close()
            self._daemons = None
        shutil.rmtree(self.tmp, ignore_errors=True)


def main(a):
    host, env = None, {}
    while a and a[0].startswith("--"):
        if a[0] == "--host": host = a[1]
        elif a[0] == "--env": k, v = a[1].split("=", 1); env[k] = v
        else: sys.exit(__doc__)
        a = a[2:]
    if not a: sys.exit(__doc__)
    s = Slate(a[0], host=host, env=env)
    a = a[1:]
    try:
        while a:
            c = a.pop(0)
            if c == "tap": s.tap(float(a.pop(0)), float(a.pop(0)))
            elif c == "hold":
                x, y = float(a.pop(0)), float(a.pop(0))
                secs = float(a.pop(0)) if a and a[0].replace(".", "").isdigit() else 1.0
                s.hold(x, y, secs)
            elif c == "swipe": s.swipe(*[float(a.pop(0)) for _ in range(4)])
            elif c == "type": s.type(a.pop(0))
            elif c == "key": s.key(a.pop(0))
            elif c == "wait": s.wait(float(a.pop(0)))
            elif c == "shot":
                p = a.pop(0)
                print(("saved " if s.shot(p) else "NOT saved ") + p)
            else: sys.exit(f"drive.py: no action '{c}'")
    finally:
        s.close()


if __name__ == "__main__":
    main(sys.argv[1:])
