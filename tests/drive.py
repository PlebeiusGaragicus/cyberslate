#!/usr/bin/env python3
"""
tests/drive.py — the CyberSlate on the Mac (cyberslate-host) driven as a hand would, with pictures: the one harness
the tests and the guide share.

As a module:
    from drive import Slate
    s = Slate("vibecode")                 # a fresh copy of tools/shots-seed as its home, the app started
    s.press("Reset"); s.back()            # a finger on the words "Reset"; on the header's ‹ (no place is named, so a
                                          # change of layout breaks nothing: seen() is what the screen drew)
    s.sees("Tally"); s.wait_sees("Tally") # those words are on the screen (now; within a few seconds)
    s.tap(690, 44); s.hold(300, 500); s.swipe(380, 600, 380, 300)   # … or a place, in design units (1024 x 758)
    s.stroke([(100, 300), (300, 300), (300, 500)])                  # … or a finger through several places
    s.line("hpbutton 1")                  # an input line of the shell's own, for what is no touch
    s.type("hi"); s.key("enter"); s.button("right")                 # the keyboard; a front button
    s.mark(); …; s.since(); s.wait_log("open field")                # the log since the mark; a line awaited
    s.shot("/path/out.png")               # the screen now (the app's own framebuffer)
    s.press_shot(140, 300, "/path/p.png") # … with a finger down there: the press highlight's shape
    s.close()
Slate(…, powerd="real") starts the real power daemon over stand-in devices (tests/powerd_fixture.py: s.d, s.power(),
s.wait_state("standby")); daemons={…} gives stand-ins for all three (tests/mock_daemons.py: s.md); evdev=True sends
touches the way the Kobo's touchscreen does (CYBERSLATE_EVDEV), which standby's closed input needs; files={…} are
written into the home before the app starts.

As a command:
    python3 -I tests/drive.py [--host BIN] [--env K=V]… APP ACTION…
    ACTION: tap X Y | press WORDS | back | hold X Y [S] | swipe X Y X2 Y2 | type TEXT | key NAME | wait S | shot OUT.png | seen
e.g. python3 -I tests/drive.py apps press Messages wait 1 shot /tmp/m.png

The home: tools/shots-seed (invented data: no one's own). The clock is the real one unless SHOT_NOW is set in the
environment, as tools/shots.sh sets it.
"""
import os, shutil, struct, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PANEL_W, PANEL_H = 1680, 1264   # the Kobo's panel, landscape
SCALE = PANEL_W / 1024.0        # design units to its pixels
TOP = (PANEL_H - 758 * SCALE) / 2   # … from this row of the panel down: the design is centred on it (ui.c: OY)
HOT_BACK = 9000                 # the header's ‹ (src/toolkit/ui.h)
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


class Seen:
    """What a screen drew (the shell's `seen`): .screen, the name of the one on top; .hots, each control as (id, x, y, w,
    h, its screen's name); .texts, each text as (x, y, w, h, words). Places are design units."""
    def __init__(self, text):
        self.screen, self.hots, self.texts = "", [], []
        for l in text.splitlines():
            f = l.split("\t")
            if f[0] == "screen" and len(f) > 1: self.screen = f[1]
            elif f[0] == "hot" and len(f) >= 6: self.hots.append((int(f[1]), *[float(v) for v in f[2:6]], f[6] if len(f) > 6 else ""))
            elif f[0] == "text" and len(f) >= 6: self.texts.append((*[float(v) for v in f[1:5]], f[5]))

    def words(self): return [t[4] for t in self.texts]

    def has(self, words): return any(words in t[4] for t in self.texts)

    def _in_hot(self, cx, cy):
        return any(hx <= cx <= hx + hw and hy <= cy <= hy + hh for _, hx, hy, hw, hh, _ in self.hots)

    def where(self, words, nth=0):
        """The middle of the NTH text that is WORDS (or, if none is, that has them in it), preferring texts inside a
        control over bare hints; None: not on the screen"""
        hit = [t for t in self.texts if t[4] == words] or [t for t in self.texts if words in t[4]]
        if not hit: return None
        in_ctl = [t for t in hit if self._in_hot(t[0] + t[2] / 2, t[1] + t[3] / 2)]
        pool = in_ctl if len(in_ctl) > nth else hit
        if nth >= len(pool): return None
        x, y, w, h, _ = pool[nth]
        return x + w / 2, y + h / 2

    def rect(self, id, nth=-1):
        """The (x, y, w, h) rect of control ID (nth=-1: the one drawn last / on top; 0..: in draw order); None: absent"""
        hit = [(x, y, w, h) for i, x, y, w, h, _ in self.hots if i == id]
        if not hit: return None
        try: return hit[nth]
        except IndexError: return None

    def hot(self, id, nth=-1):
        """The middle of the control ID (nth=-1: drawn last / on top); None: not on the screen"""
        r = self.rect(id, nth)
        return (r[0] + r[2] / 2, r[1] + r[3] / 2) if r else None


class Slate:
    def __init__(self, app, host=None, env=None, seed=None, wait=2.0, world=False, powerd=None, powerd_env=None,
                 netd=None, netd_env=None, daemons=None, evdev=False, files=None):
        """world=True: everything tools/shots.sh gives a screen (its `--env`): stand-in daemons (Wi-Fi connected, a
        battery, no network), the fixed clock (2026-11-12 10:30 Pacific, the seed's today) and the seed's file times.
        For the guide's pictures. Without it: the bare seed and the real clock (the tests).
        With world, SEED is a folder laid over that home (overlay: tools/guide-seeds/).
        powerd="real": the real power daemon (powerd_fixture.Powerd, with POWERD_ENV), as self.d.
        netd="real": the real Wi-Fi daemon (netd_fixture.MockNetd, with NETD_ENV), as self.nd.
        daemons={…}: mock_daemons.MockDaemons with those arguments, as self.md.
        evdev=True: touches as the touchscreen's events.
        files={"config/x.conf": "…"}: written into the home before the app starts (str or bytes)."""
        self.host = host or os.environ.get("CYBERSLATE_HOST") or f"{ROOT}/.build/cyberslate/cyberslate-host"
        self.app = app
        self.tmp = tempfile.mkdtemp(prefix="slate-")
        self.home = f"{self.tmp}/home"
        self.d = self.nd = self.md = self._tfd = None
        self._mark = 0
        w = {}
        if world:
            from mock_daemons import MockDaemons, DEFAULT_SHOT_PROFILES, DEFAULT_SHOT_SCANS
            r = subprocess.run([f"{ROOT}/tools/shots.sh", "--env", self.tmp], capture_output=True, text=True,
                               env=dict(os.environ, BUILD_DIR=os.path.dirname(self.host)))
            if r.returncode != 0: sys.exit(f"drive.py: shots.sh --env failed: {r.stderr[-300:]}")
            w = dict(l.split("=", 1) for l in r.stdout.splitlines() if "=" in l)
            w.pop("CYBERSLATE_PREVIEW", None)   # (a driven session shows what taps make, not the previews' states)
            self.book = w.pop("SEED_BOOK", "")
            self.md = MockDaemons(f"{self.tmp}/s", light=12, warmth=0,
                                  wifi_profiles=DEFAULT_SHOT_PROFILES, wifi_scans=DEFAULT_SHOT_SCANS, bt_state=0)
            w.update(self.md.env())
            os.makedirs(f"{self.home}/logs", exist_ok=True)
            if seed: overlay(self.home, seed)
        else:
            shutil.copytree(seed or f"{ROOT}/tools/shots-seed", self.home)
            os.makedirs(f"{self.home}/logs", exist_ok=True)
            os.makedirs(f"{self.tmp}/run", exist_ok=True)
            w = dict(CYBERSLATE_HOME=self.home, CYBERSLATE_DIR=make_cs_dir(f"{self.tmp}/cyberslate"),
                     CYBERSLATE_SECRETS=f"{self.tmp}/sec", CYBERSLATE_RUN_DIR=f"{self.tmp}/run",
                     CYBERSLATE_BOOKS=f"{self.home}/media/books",
                     AUDIOBOOKS_DIR=f"{self.home}/media/audiobooks", PODCASTS_DIR=f"{self.home}/media/podcasts",
                     CYBERSLATE_STORAGE_TEST="1", CYBERSLATE_SCREEN=f"{PANEL_W}x{PANEL_H}@300")
        if daemons is not None and not self.md:
            from mock_daemons import MockDaemons
            self.md = MockDaemons(f"{self.tmp}/socks", **daemons)
            w.update(self.md.env())
        if powerd == "real":
            sys.argv = [sys.argv[0], self.host]   # (the fixture takes the daemon beside this host)
            from powerd_fixture import Powerd
            self.d = Powerd(extra_env=dict(powerd_env or {}, CYBERSLATE_RUN_DIR=w.get("CYBERSLATE_RUN_DIR", f"{self.tmp}/run")))
            w["CYBERSLATE_POWERD_SOCK"] = self.d.sock_path
        if netd == "real":
            sys.argv = [sys.argv[0], self.host]
            from netd_fixture import MockNetd
            self.nd = MockNetd(extra_env=dict(netd_env or {}, CYBERSLATE_HOME=self.home))
            if self.d:
                if os.path.lexists(self.nd.powerd_sock): os.unlink(self.nd.powerd_sock)
                os.symlink(self.d.sock_path, self.nd.powerd_sock)
            w["CYBERSLATE_NETD_SOCK"] = self.nd.sock_path
        for rel, data in (files or {}).items():
            os.makedirs(os.path.dirname(f"{self.home}/{rel}"), exist_ok=True)
            mode = "wb" if isinstance(data, (bytes, bytearray)) else "w"
            with open(f"{self.home}/{rel}", mode) as f: f.write(data)
        self.fifo, self.log = f"{self.tmp}/in", f"{self.home}/logs/cyberslate.txt"
        os.mkfifo(self.fifo)
        e = dict(os.environ, **w)
        e.update(CYBERSLATE_LOG=self.log, CYBERSLATE_INPUT=self.fifo, CYBERSLATE_SHOT_LINES="1")
        if evdev:
            self._touch_fifo = f"{self.tmp}/touch.ev"
            os.mkfifo(self._touch_fifo)
            e.update(CYBERSLATE_EVDEV="1", CYBERSLATE_TOUCH=self._touch_fifo)
        e.update(env or {})
        self.env = e
        self.p = subprocess.Popen([self.host, app], env=e, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.out, self.cs = None, 99990000000
        end = time.time() + 15   # (its input has a reader once the shell is up: a shell that does not start is said, not waited for)
        while self.out is None:
            try: self.out = os.fdopen(os.open(self.fifo, os.O_WRONLY | os.O_NONBLOCK), "w")
            except OSError:
                if self.p.poll() is not None or time.time() > end:
                    gone = self.p.poll()
                    self.close()
                    raise AssertionError(f"drive.py: the shell did not start {app!r}" + (f" (it ended, exit {gone})" if gone is not None else " (15 s)"))
                time.sleep(0.02)
        os.set_blocking(self.out.fileno(), True)
        if evdev:
            end = time.time() + 6
            while self._tfd is None:   # (the fifo has a reader once the shell has opened its touchscreen)
                try: self._tfd = os.open(self._touch_fifo, os.O_WRONLY | os.O_NONBLOCK)
                except OSError:
                    if time.time() > end:
                        self.close()
                        raise AssertionError("drive.py: the shell did not open its touchscreen (evdev=True)")
                    time.sleep(0.05)
        time.sleep(wait)

    def restart(self, app=None, wait=0.0):
        """The shell stopped as a crash stops it and started again on the same home, daemons and input (the guard's
        restart, a deploy): True once it has loaded"""
        self.p.kill(); self.p.wait()
        if self._tfd is not None:
            os.close(self._tfd); self._tfd = None
        self.mark()
        self.p = subprocess.Popen([self.host, app or self.app], env=self.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        def touch():
            try: self._tfd = os.open(self._touch_fifo, os.O_WRONLY | os.O_NONBLOCK)
            except OSError: return False
            return True
        up = (not hasattr(self, "_touch_fifo") or self.wait_for(touch, 6.0)) and self.wait_log("loaded ", 6.0, since=True)
        time.sleep(wait)
        return up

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
        if self._tfd is None:
            self._line(f"{what} {round(x * SCALE)} {round(y * SCALE + TOP)} 0 0")
            return
        SLOT, X, Y, TID = 0x2F, 0x35, 0x36, 0x39   # (the touchscreen's own events: a slot, a contact's id, its place)
        ev = [(3, SLOT, 0)] + ([(3, TID, 77)] if what == "down" else []) + \
             ([(3, TID, -1)] if what == "up" else [(3, X, round(x * SCALE)), (3, Y, round(y * SCALE + TOP))]) + [(0, 0, 0)]
        t = time.time()
        os.write(self._tfd, b"".join(struct.pack("<IIHHi", int(t) & 0xFFFFFFFF, int(t % 1 * 1e6), a, c, v) for a, c, v in ev))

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

    def stroke(self, points, dwell=0.0, wait=0.6, step=0.03):
        """A finger down at the first of POINTS, through the others, up at the last: a pattern drawn, a hold and then
        a slide (DWELL seconds at the first point before it moves)"""
        self._touch("down", *points[0]); time.sleep(max(dwell, step))
        if dwell: self.cs += int(dwell * 100)
        for p in points[1:]:
            self._touch("move", *p); time.sleep(step)
        self._touch("up", *points[-1]); time.sleep(wait)

    def line(self, text, wait=0.0):
        """An input line of the shell's own, for what is no touch: "hpbutton 1" (a headset's button), "power 1" and
        "wakesrc 6" (the power daemon's word, when no real one runs), "wifi 1", "finger down 0 400 300" """
        self._line(text)
        time.sleep(wait)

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

    # ---- what is on the screen: words and controls, not places ----
    def seen(self):
        """What the screen drew just now (Seen): the shell draws it once more and says what that was"""
        path = f"{self.tmp}/seen.{self.cs}"
        self._line(f"seen {path}")
        t = time.time()
        while not os.path.exists(path) and time.time() - t < 5: time.sleep(0.02)
        try:
            with open(path, errors="replace") as f: text = f.read()
            os.remove(path)
        except OSError: text = ""
        return Seen(text)

    def sees(self, words): return self.seen().has(words)

    def wait_sees(self, words, secs=5.0):
        end = time.time() + secs
        while time.time() < end:
            if self.sees(words): return True
            time.sleep(0.15)
        return self.sees(words)

    def find(self, words, nth=0, secs=3.0):
        """Where WORDS are on the screen (the middle of the NTH text that is them), waited for up to SECS"""
        end = time.time() + secs
        while True:
            seen = self.seen()
            at = seen.where(words, nth)
            if at or time.time() >= end: break
            time.sleep(0.15)
        if not at: raise AssertionError(f"drive.py: no {words!r} on the screen ({seen.screen}): {seen.words()[:40]}")
        return at

    def press(self, words, wait=0.6, nth=0):
        """A finger on WORDS: a button's label, a row's name, a tile's"""
        self.tap(*self.find(words, nth), wait)

    def press_id(self, id, wait=0.6, nth=-1):
        """A finger on the control with that id (nth=-1: topmost/last; 0..: in draw order)"""
        at = self.seen().hot(id, nth)
        if not at: raise AssertionError(f"drive.py: no control {id} on the screen")
        self.tap(*at, wait)

    def press_near(self, words, id=None, wait=0.6, nth=0):
        """A finger on the control (optionally with id ID) closest to WORDS on the screen"""
        wx, wy = self.find(words, nth)
        seen = self.seen()
        cands = [h for h in seen.hots if id is None or h[0] == id]
        if not cands: raise AssertionError(f"drive.py: no control {id} near {words!r}")
        best = min(cands, key=lambda h: (h[1] + h[3] / 2 - wx) ** 2 + (h[2] + h[4] / 2 - wy) ** 2)
        self.tap(best[1] + best[3] / 2, best[2] + best[4] / 2, wait)

    def press_row(self, words, id=None, wait=0.6, nth=0):
        """A finger on the control sharing the row of WORDS (preferring a switch/action on its right)"""
        wx, wy = self.find(words, nth)
        seen = self.seen()
        cands = [h for h in seen.hots if (id is None or h[0] == id) and h[2] <= wy <= h[2] + h[4]]
        if not cands:
            cands = [h for h in seen.hots if (id is None or h[0] == id) and abs((h[2] + h[4] / 2) - wy) <= 36]
        if not cands: raise AssertionError(f"drive.py: no control on the row of {words!r}")
        best = max(cands, key=lambda h: h[1] + h[3] / 2)
        self.tap(best[1] + best[3] / 2, best[2] + best[4] / 2, wait)

    def __enter__(self): return self
    def __exit__(self, *a): self.close()

    def back(self, wait=0.8): self.press_id(HOT_BACK, wait)   # the header's ‹ (or ✕)

    def button(self, which, secs=0.05, wait=0.7):
        """A front button ("left", "right") pressed for SECS"""
        self._line(f"pagebtn {which} 1 0 0"); time.sleep(secs)
        self._line(f"pagebtn {which} 0 0 0"); time.sleep(wait)

    # ---- the real power daemon (powerd="real") ----
    def power(self, secs=0.05, wait=0.5):
        """The power button pressed for SECS, on the daemon's own key device"""
        self.d.send_key(1); time.sleep(secs); self.d.send_key(0); time.sleep(wait)

    def wait_state(self, name, secs=3.0):
        return self.wait_for(lambda: f"state={name} " in self.d.cmd("status"), secs)

    # ---- the log ----
    def logtext(self):
        try: return open(self.log, errors="replace").read()
        except OSError: return ""

    def logged(self, s): return s in self.logtext()

    def mark(self): self._mark = len(self.logtext())

    def since(self): return self.logtext()[self._mark:]

    def wait_for(self, fn, secs=4.0):
        end = time.time() + secs
        while time.time() < end:
            if fn(): return True
            time.sleep(0.05)
        return bool(fn())

    def wait_log(self, s, secs=4.0, since=False):
        """S in the log within SECS (SINCE: only what was logged after mark())"""
        return self.wait_for(lambda: s in (self.since() if since else self.logtext()), secs)

    def close(self):
        try:
            if self.out: self.out.close()
        except OSError: pass
        if self._tfd is not None:
            try: os.close(self._tfd)
            except OSError: pass
        self.p.terminate()
        try: self.p.wait(5)
        except subprocess.TimeoutExpired: self.p.kill()
        for x in (self.md, self.nd, self.d):
            if x: x.close()
        self.md = self.nd = self.d = None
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
            elif c == "press": s.press(a.pop(0))
            elif c == "press_id": s.press_id(int(a.pop(0)))
            elif c == "back": s.back()
            elif c == "seen":
                v = s.seen()
                print("screen", v.screen)
                for h in v.hots: print("hot  %5d  %6.0f %6.0f %6.0f %6.0f  %s" % h)
                for t in v.texts: print("text        %6.0f %6.0f %6.0f %6.0f  %s" % t)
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
