"""
Studio — ABVStudio (the Mac that runs the models) at a glance, from the slate. Settings › Studio.

Two tabs over one answer (GET /system/overview: the Studio's overview.py, one request for both):
  Queue   whose turn it is on the GPU and who waits, the pictures running and waiting (how far, how long left), what
          else runs (speech, music, a show, a call), and what finished lately;
  System  GPU and CPU load, memory, temperature, power and disk, each with its last hour as a line, and the
          language models: loaded or put away, and what each holds in RAM.

It reads, and changes nothing there. It asks when it opens and when Refresh is tapped, never by itself (no radio or
CPU kept busy for a meter nobody watches); what it last heard is kept and shown at once, with its time, until the new
answer comes. An answer that comes just after a touch waits until the screen has been still for two seconds.

The key is the system's (SECRETS/grants/studio: migrations/006-studio-grant.sh), sent by cyberslate; the app never has it.
Data (app.data): overview.json, the last answer.
"""
import json
import os
import re
import time
from typing import Any, TypedDict

import kit
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, RD_FAST, RIGHT, SANS, SEMI, WHITE,
                   Draw, Ev, log)

DEFAULT_STUDIO: str = "https://api.abvstudio.net"
_URL_ORIGIN_RE = re.compile(r"^(https?)://([^/?#]+)")
HOT_TAB0: int = 20           # the tabs: HOT_TAB0 Queue, HOT_TAB0 + 1 System
HOT_REFRESH: int = 30
HOT_PROVIDERS: int = 31
TABS: "list[str]" = ["Queue", "System"]
STILL_S: float = 2.0         # an answer is drawn once the screen has been untouched this long
NET_WAIT_S: float = 25.0     # how long a request waits for Wi-Fi to come up before it says there is no internet
ROW_H: float = 50.0
W: float = DW - 2 * MARGIN


class Machine(TypedDict, total=False):
    cpu: float; gpu: float                          # percent
    mem_used: float; mem_total: float; swap_used: float   # bytes
    w_total: float                                  # watts
    t_cpu: float; t_gpu: float; t_soc: float; t_max: float   # °C
    fan: float; thermal: str; chip: str; source: str
    uptime_s: float; disk_free: float; disk_total: float; energy_wh: float


class History(TypedDict, total=False):
    seconds: int
    cpu: "list[float | None]"; gpu: "list[float | None]"; mem: "list[float | None]"
    watts: "list[float | None]"; temp: "list[float | None]"


class Turn(TypedDict, total=False):
    who: str; via: str; kind: str; what: str; for_s: float


class Gpu(TypedDict, total=False):
    up: bool
    holders: "list[Turn]"; waiting: "list[Turn]"


class ModelRow(TypedDict, total=False):
    name: str; state: str; policy: str; why: "str | None"; resident: "float | None"


class Job(TypedDict, total=False):
    id: str; status: str; phase: str; engine: str; op: str
    step: int; total_steps: int; take_index: int; take_count: int; width: int; height: int
    who: str; mine: bool; title: str; left_s: "float | None"


class Queue(TypedDict, total=False):
    paused: bool; loaded: "str | None"; loading: bool
    jobs: "list[Job]"


class Run(TypedDict, total=False):
    kind: str; title: str; model: "str | None"; who: str
    for_s: float; step: str                         # (running)
    at: float; seconds: "float | None"              # (finished)


class Overview(TypedDict, total=False):
    at: float; commit: str
    machine: Machine; history: History; gpu: Gpu
    models: "list[ModelRow]"; queue: Queue
    running: "list[Run]"; finished: "list[Run]"


def sample() -> Overview:
    """An invented Studio, for the shots and a check's run: nothing is asked of the network there."""
    up = [18, 22, 30, 41, 55, 62, 70, 76, 81, 84, 88, 90, 91, 89, 92, 94, 93, 95, 92, 90, 93, 96, 94, 92, 95, 97, 96, 94, 93, 95]
    now = time.time()   # (a shot's clock is fixed: the same picture every time)
    return {
        "at": now - 20, "commit": "f8b9116",
        "machine": {"cpu": 14.0, "gpu": 95.0, "mem_used": 83.4 * 2**30, "mem_total": 128.0 * 2**30, "swap_used": 0.0, "w_total": 142.0,
                    "t_cpu": 58.2, "t_gpu": 71.4, "t_soc": 55.0, "t_max": 71.4, "fan": 1420.0, "thermal": "Nominal", "chip": "Apple M1 Ultra",
                    "source": "mactop", "uptime_s": 3 * 86400 + 4 * 3600, "disk_free": 412.0 * 1e9, "disk_total": 1995.0 * 1e9, "energy_wh": 5210.0},
        "history": {"seconds": 3600, "cpu": [8 + (i * 7) % 11 for i in range(30)], "gpu": up, "mem": [52 + i * 0.45 for i in range(30)],
                    "watts": [38 + v * 1.1 for v in up], "temp": [44 + v * 0.29 for v in up]},
        "gpu": {"up": True, "holders": [{"who": "Micah", "via": "app", "kind": "image", "what": "a picture", "for_s": 42.0}],
                "waiting": [{"who": "cyberslate", "via": "key", "kind": "llm", "what": "a reply from Qwen4 35B", "for_s": 6.0}]},
        "models": [{"name": "Qwen4 35B", "state": "loaded", "policy": "resident", "why": None, "resident": 24.1 * 2**30},
                   {"name": "Qwen3.8 27B", "state": "out", "policy": "on demand", "why": None, "resident": None},
                   {"name": "Gemma 4 26B", "state": "out", "policy": "on demand", "why": "a picture", "resident": None}],
        "queue": {"paused": False, "loaded": "qwen-image-2.1-turbo", "loading": False, "jobs": [
            {"id": "a", "status": "running", "phase": "generating", "engine": "qwen-image-2.1-turbo", "op": "generate", "step": 5, "total_steps": 8,
             "take_index": 1, "take_count": 2, "width": 1024, "height": 1344, "who": "Micah", "mine": True,
             "title": "a woodcut of a lighthouse in a storm, gulls wheeling", "left_s": 38.0},
            {"id": "b", "status": "queued", "engine": "qwen-image-2.1-turbo", "op": "generate", "step": 0, "total_steps": 8, "width": 1024,
             "height": 1344, "who": "Micah", "mine": True, "title": "a woodcut of a lighthouse in a storm, gulls wheeling", "left_s": 61.0},
            {"id": "c", "status": "queued", "engine": "flux2-klein", "op": "edit", "step": 0, "total_steps": 4, "width": 768, "height": 768,
             "who": "Ada", "mine": False, "title": "", "left_s": 95.0}]},
        "running": [{"kind": "speech", "title": "Chapter 3: The harbour at dusk", "model": "kokoro", "who": "cyberslate (key)", "for_s": 12.0, "step": ""}],
        "finished": [
            {"kind": "text", "at": now - 80, "who": "cyberslate (key)", "model": "qwen4-35b", "title": "Why does the tide come twice a day?", "seconds": 9.4},
            {"kind": "picture", "at": now - 320, "who": "Micah", "model": "qwen-image-2.1-turbo", "title": "an etching of a ferry at anchor", "seconds": 71.0},
            {"kind": "transcription", "at": now - 900, "who": "cyberslate (key)", "model": "parakeet", "title": "V-20261116-0712.wav", "seconds": 3.2},
            {"kind": "speech", "at": now - 2000, "who": "cyberslate (key)", "model": "kokoro", "title": "Good morning. Here is your day.", "seconds": 2.1},
            {"kind": "music", "at": now - 4000, "who": "Ada", "model": "sm-music", "title": "a lullaby on music box", "seconds": 5.7},
            {"kind": "text", "at": now - 5000, "who": "Micah", "model": "qwen4-35b", "title": "Summarise the chapter on tides", "seconds": 21.0}],
    }


# ---- words for numbers -----------------------------------------------------------------------------------------------
def gb(v: "float | None") -> str:
    return "–" if v is None else "%.0f GB" % (v / 2**30) if v >= 100 * 2**30 else "%.1f GB" % (v / 2**30)


def pct(v: "float | None") -> str: return "–" if v is None else "%d%%" % round(v)


def deg(v: "float | None") -> str: return "–" if v is None else "%d°C" % round(v)


def span(s: "float | None") -> str:
    """A length of time in a few letters: 42 s, 3 min, 1 h 20 min, 3 d 4 h."""
    if s is None: return "–"
    s = int(round(s))
    if s < 60: return "%d s" % s
    if s < 3600: return "%d min" % round(s / 60)
    if s < 86400: return "%d h %d min" % (s // 3600, s % 3600 // 60) if s % 3600 // 60 else "%d h" % (s // 3600)
    return "%d d %d h" % (s // 86400, s % 86400 // 3600)


def clock(t: "float | None") -> str:
    if not t: return ""
    lt, now = time.localtime(t), time.localtime(time.time())
    return time.strftime("%-I:%M %p", lt) if (lt.tm_year, lt.tm_yday) == (now.tm_year, now.tm_yday) else time.strftime("%b %-d, %-I:%M %p", lt)


KIND_WORDS: "dict[str, str]" = {"text": "Chat", "picture": "Picture", "speech": "Speech", "transcription": "Transcript", "music": "Music",
                               "show": "Show", "call": "Call"}


def kind_word(kind: "str | None") -> str: return KIND_WORDS.get(kind or "", (kind or "").capitalize())


def job_line(j: Job) -> str:
    size = "%d×%d" % (j["width"], j["height"]) if j.get("width") and j.get("height") else ""
    take = "%d of %d" % (j["take_index"] + 1, j["take_count"]) if (j.get("take_count") or 0) > 1 and j.get("take_index") is not None else ""
    return " · ".join(p for p in (j.get("engine") or "a picture", size, take, j.get("who") or "") if p)


class StudioApp(kit.App):
    id = "studio"
    ov: "Overview | None"      # the last answer (kept in overview.json), None: never heard
    heard: float               # when it came (the slate's clock), 0: never
    asking: bool               # a request is out
    why: str                   # why the last request brought nothing, "": it did
    tab: int                   # TABS' index
    net_wait: float            # asked while Wi-Fi was still coming up: since when (the request goes once it is), 0: not waiting

    def setup(self) -> None:
        self.ov, self.heard, self.asking, self.why, self.job, self.net_wait = None, 0.0, False, "", None, 0.0
        self.touched = 0.0     # (the last touch: an answer waits STILL_S after it)
        view = os.environ.get("CYBERSLATE_VIEW", "") if self.preview else ""
        self.tab = 1 if view == "system" else 0
        if self.preview:
            self.ov = sample()
            self.heard = self.ov["at"]
            return
        try:
            with open(self.kept()) as f: got = json.load(f)
            self.ov, self.heard = got["overview"], float(got["heard"])
        except (OSError, ValueError, KeyError, TypeError): pass

    def kept(self) -> str: return os.path.join(self.data, "overview.json")

    def base(self) -> str:
        """The Studio's address: STUDIO_URL if the system's key files say one, else the host its other services are at."""
        for fn, key in (("llm.env", "STUDIO_URL"), ("voice.env", "STUDIO_URL"), ("llm.env", "LLM_URL"), ("llm.env", "URL"), ("voice.env", "VOICE_URL")):
            try: u = (self.secret_env(fn, key) or "").strip()
            except Exception: u = ""
            if not u: continue
            if key == "STUDIO_URL": return u.rstrip("/")
            m = _URL_ORIGIN_RE.match(u)
            if m: return "%s://%s" % (m.group(1), m.group(2))
        return DEFAULT_STUDIO

    def ask(self) -> None:
        """Ask the Studio how it is (one request for both tabs); the answer is drawn when the screen is still."""
        if self.asking or self.preview: return
        self.asking, self.why = True, ""
        if not self.wifi()[1]:   # (opening the app turns Wi-Fi on: it takes some seconds; Home's tick sends it)
            self.net_wait = time.monotonic()
            return
        self.send()

    def send(self) -> None:
        self.net_wait = 0.0
        self.job = self.https(self.base() + "/system/overview", self.answered, auth="keys", timeout=25, max_bytes=1 << 20)
        log("asked")

    def answered(self, resp: Any) -> None:
        self.asking, self.job = False, None
        ov = None
        if resp.ok:
            try: ov = resp.json()
            except ValueError: ov = None
            if not isinstance(ov, dict) or "machine" not in ov: ov, self.why = None, "The Studio's answer made no sense."
        elif resp.refused or resp.status in (401, 403): self.why = "The Studio refused the API key. Tap below to LocalSend a new key."
        elif resp.status == 404: self.why = "This Studio has no overview yet: it needs its update."
        elif resp.status: self.why = "The Studio answered %d." % resp.status
        elif "key" in (resp.error or "").lower(): self.why = "No API key for ABVStudio. Tap below to LocalSend your key over."
        elif not self.wifi()[1]: self.why = "No internet: the Studio can't be asked."
        else: self.why = "The Studio isn't answering."
        if ov is not None:
            self.ov, self.heard = ov, time.time()
            try:
                with open(self.kept() + ".new", "w") as f: json.dump({"heard": self.heard, "overview": ov}, f)
                os.replace(self.kept() + ".new", self.kept())
            except OSError: pass
        log("answer: %s" % (self.why if ov is None else "ok, %d waiting or running, %d finished" % (
            len((ov.get("queue") or {}).get("jobs") or []) + len(ov.get("running") or []), len(ov.get("finished") or []))))
        self.settle()

    def net_tick(self) -> None:
        """Once a second while a request waits for Wi-Fi: sent when the internet is there, given up after NET_WAIT_S."""
        if not self.net_wait: return
        if self.wifi()[1]: self.send()
        elif time.monotonic() - self.net_wait > NET_WAIT_S:
            self.net_wait, self.asking, self.why = 0.0, False, "No internet: the Studio can't be asked."
            log("answer: " + self.why)
            self.settle()

    def settle(self) -> None:
        """Draw what came, once nobody has touched the screen for STILL_S (a list that moves under a finger is a
        wrong tap)."""
        left = STILL_S - (time.monotonic() - self.touched)
        if left > 0: self.after(left, self.settle)
        elif isinstance(self.top(), Home): self.redraw(RD_FAST)


def spark(d: Draw, x: float, y: float, w: float, h: float, vals: "list[float | None]", top: "float | None" = None) -> None:
    """A history as a line in the box (x, y, w, h), over a faint floor: no axis, the shape of the last hour. TOP: the
    value at the box's top (a percent: 100), else the line's own highest."""
    pts = [v for v in vals if v is not None]
    d.hline(x, x + w, y + h, 2, LIGHT)
    if len(pts) < 2: return
    hi = top if top else max(max(pts) * 1.15, 1.0)
    n, last = len(vals), None
    for i, v in enumerate(vals):
        if v is None:
            last = None
            continue
        p = (x + w * i / (n - 1), y + h - 2 - (h - 4) * min(max(v / hi, 0.0), 1.0))
        if last is not None: d.line(last[0], last[1], p[0], p[1], 3, BLACK)
        last = p


def tile(d: Draw, x: float, y: float, w: float, h: float, label: str, value: str, sub: str) -> None:
    d.round_frame(x, y, w, h, 20, 3, BLACK)
    d.text_box(SEMI, 9, x + 20, y + 12, w - 40, 30, LEFT, GRAY, label)
    d.text_box(BOLD, 22, x + 20, y + 42, w - 40, 56, LEFT, BLACK, value)
    d.text_box(SANS, 9.5, x + 20, y + 98, w - 40, 30, LEFT, DARK, sub)


def section(d: Draw, y: float, label: str, right: str = "") -> float:
    d.text_box(SEMI, 9, MARGIN, y, W * 0.6, 32, LEFT, GRAY, label)
    if right: d.text_box(SANS, 9, MARGIN + W * 0.4, y, W * 0.6, 32, RIGHT, GRAY, right)
    d.hline(MARGIN, DW - MARGIN, y + 34, 2, LIGHT)
    return y + 40


def row(d: Draw, y: float, left: str, mid: str, right: str, bold: bool = False) -> float:
    """A line of a list: a kind at the left, what it is, a measure at the right."""
    rw = min(max(d.app.text_w(SANS, 9.5, right) + 4, 60.0), 260.0) if right else 0.0   # (the measure whole: what it is gets the rest)
    d.text_box(SEMI, 9.5, MARGIN, y, 148, ROW_H, LEFT, BLACK if bold else DARK, left)
    d.text_box(SEMI if bold else SANS, 10.5, MARGIN + 154, y, W - 154 - rw - (14 if right else 0), ROW_H, LEFT, BLACK, mid)
    if right: d.text_box(SANS, 9.5, DW - MARGIN - rw, y, rw, ROW_H, RIGHT, GRAY, right)
    return y + ROW_H


class Home(kit.KitScreen):
    """The Studio: Queue | System, a line saying how fresh it is, Refresh."""
    name = "studio"
    app: "StudioApp"

    @property
    def ticks(self) -> bool: return self.app.net_wait > 0   # (a tick a second only while a request waits for Wi-Fi)

    def tick(self) -> None: self.app.net_tick()

    def enter(self) -> None:
        if self.app.ov is not None:
            self.app.after_frame(self.app.ask)
        else:
            self.app.ask()

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Studio")
        y = HEADER_H + 16
        d.segmented_pill(HOT_TAB0, MARGIN, y, W - 176, 60, TABS, a.tab)
        d.small_button(HOT_REFRESH, DW - MARGIN - 160, y, 160, 60, "Asking…" if a.asking else "Refresh")
        y += 72
        ov = a.ov
        if a.net_wait: line = "Waiting for Wi-Fi…"
        elif a.asking and ov is None: line = "Asking the Studio…"
        elif a.why: line = a.why + (" Shown: %s." % clock(a.heard) if ov is not None else "")
        elif ov is not None:
            m = ov.get("machine") or {}
            line = " · ".join(p for p in ("As of %s" % clock(a.heard), "up %s" % span(m.get("uptime_s")) if m.get("uptime_s") is not None else "",
                                          "build %s" % ov["commit"][:7] if ov.get("commit") else "") if p)
        else: line = ""
        y = d.text_wrap(SANS, 9.5, MARGIN, y, W, 2, 0, LEFT, BLACK if a.why else GRAY, line) + 12
        if ov is None:
            if a.why and "key" in a.why.lower():
                d.button(HOT_PROVIDERS, MARGIN + 80, y + 48, W - 160, 68, "Set up in Providers", True)
            elif not a.asking and not a.why:
                d.text_wrap(SANS, 11, MARGIN, y + 60, W, 3, 0, CENTRE, GRAY, "Nothing heard from the Studio yet. Tap Refresh.")
            return
        if a.tab == 0: self.draw_queue(d, ov, y)
        else: self.draw_system(d, ov, y)

    # ---- Queue ----
    def draw_queue(self, d: Draw, ov: Overview, y: float) -> None:
        gpu, q = ov.get("gpu") or {}, ov.get("queue") or {}
        jobs = q.get("jobs") or []
        held, waits = gpu.get("holders") or [], gpu.get("waiting") or []
        y = section(d, y, "THE GPU", "the broker is down" if not gpu.get("up") else "%d waiting" % len(waits) if waits else "")
        if not held and not waits: y = row(d, y, "Free", "Nothing has the GPU.", "")
        for t in held[:2]: y = row(d, y, "Now", "%s · %s" % (t.get("what") or t.get("kind") or "", t.get("who") or ""), span(t.get("for_s")), bold=True)
        for t in waits[:2]: y = row(d, y, "Waiting", "%s · %s" % (t.get("what") or t.get("kind") or "", t.get("who") or ""), span(t.get("for_s")))
        if len(waits) > 2: y = row(d, y, "", "and %d more waiting" % (len(waits) - 2), "")
        y += 14

        state = "paused" if q.get("paused") else "loading %s" % q["loaded"] if q.get("loading") and q.get("loaded") else \
            "%s loaded" % q["loaded"] if q.get("loaded") else "no model loaded"
        y = section(d, y, "PICTURES", state)
        running = [j for j in jobs if j.get("status") == "running"]
        queued = [j for j in jobs if j.get("status") == "queued"]
        if not jobs: y = row(d, y, "None", "No pictures running or waiting.", "")
        for j in running[:1]:
            steps, step = j.get("total_steps") or 0, j.get("step") or 0
            d.round_frame(MARGIN, y + 4, W, 132, 20, 3, BLACK)
            d.text_box(SEMI, 10.5, MARGIN + 20, y + 14, W - 40 - 170, 36, LEFT, BLACK, j.get("title") or "Someone's picture")
            d.text_box(SANS, 9.5, DW - MARGIN - 190, y + 14, 170, 36, RIGHT, GRAY, "%s left" % span(j["left_s"]) if j.get("left_s") is not None else "")
            d.text_box(SANS, 9.5, MARGIN + 20, y + 50, W - 40, 30, LEFT, DARK, job_line(j))
            d.progress_bar(MARGIN + 20, y + 92, W - 40 - 190, 16, step / steps if steps else 0.0)
            d.text_box(SANS, 9.5, DW - MARGIN - 200, y + 82, 180, 36, RIGHT, DARK,
                       "step %d of %d" % (step, steps) if steps and (j.get("phase") in (None, "", "generating") or step) else (j.get("phase") or "starting"))
            y += 146
        for j in queued[:3]:
            y = row(d, y, "Waiting", (j.get("title") or "Someone's picture") if j.get("mine") else "%s's picture" % (j.get("who") or "Someone"),
                    "about %s" % span(j["left_s"]) if j.get("left_s") is not None else j.get("engine") or "")
        if len(queued) > 3: y = row(d, y, "", "and %d more waiting" % (len(queued) - 3), "")
        y += 14

        also = ov.get("running") or []
        if also:
            y = section(d, y, "ALSO RUNNING")
            for r in also[:3]: y = row(d, y, kind_word(r.get("kind")), r.get("title") or r.get("model") or "", span(r.get("for_s")), bold=True)
            y += 14

        done = ov.get("finished") or []
        y = section(d, y, "FINISHED")
        if not done: row(d, y, "None", "Nothing has run lately.", "")
        for f in done:
            if y + ROW_H > DH - 14: break
            y = row(d, y, kind_word(f.get("kind")), f.get("title") or f.get("model") or "",
                    "%s · %s" % (span(f["seconds"]), clock(f.get("at"))) if f.get("seconds") is not None else clock(f.get("at")))

    # ---- System ----
    def draw_system(self, d: Draw, ov: Overview, y: float) -> None:
        m, h = ov.get("machine") or {}, ov.get("history") or {}
        tw, th, gap = (W - 16) / 2, 178.0, 14.0
        x2 = MARGIN + tw + 16
        hour = "the last hour" if h.get("seconds") == 3600 else "the last %s" % span(h.get("seconds")) if h.get("seconds") else ""

        def at(i: int) -> "tuple[float, float]": return (MARGIN if i % 2 == 0 else x2), y + (i // 2) * (th + gap)

        def lined(i: int, label: str, value: str, sub: str, vals: "list[float | None]", top: "float | None" = None) -> None:
            x, ty = at(i)
            tile(d, x, ty, tw, th, label, value, sub)
            spark(d, x + 20, ty + 132, tw - 40, 32, vals or [], top)

        mem_pct = 100 * m["mem_used"] / m["mem_total"] if m.get("mem_used") is not None and m.get("mem_total") else None
        lined(0, "GPU LOAD", pct(m.get("gpu")), hour, h.get("gpu") or [], 100)
        lined(1, "CPU LOAD", pct(m.get("cpu")), m.get("chip") or "", h.get("cpu") or [], 100)
        lined(2, "MEMORY", gb(m.get("mem_used")), "of %s · %s%s" % (gb(m.get("mem_total")), pct(mem_pct),
              " · swap %s" % gb(m["swap_used"]) if (m.get("swap_used") or 0) > 2**28 else ""), h.get("mem") or [], 100)
        temps = " · ".join("%s %d°" % (n, round(m[k])) for n, k in (("CPU", "t_cpu"), ("GPU", "t_gpu")) if m.get(k) is not None)
        heat = m.get("thermal") if m.get("thermal") and m.get("thermal") != "Nominal" else ""
        fan = "%d rpm" % round(m["fan"]) if m.get("fan") else ""
        sub = " · ".join(p for p in (heat, temps, fan) if p)
        if fan and self.app.text_w(SANS, 9.5, sub) > tw - 40: sub = " · ".join(p for p in (heat, temps) if p)   # (the fan: only if it fits)
        lined(3, "TEMPERATURE", deg(m.get("t_max")) if m.get("t_max") is not None else "no reading", sub, h.get("temp") or [])
        lined(4, "POWER", "%d W" % round(m["w_total"]) if m.get("w_total") is not None else "no reading",
              "%.1f kWh since it started" % (m["energy_wh"] / 1000) if m.get("energy_wh") else "", h.get("watts") or [])
        x, ty = at(5)
        used = 1 - m["disk_free"] / m["disk_total"] if m.get("disk_total") and m.get("disk_free") is not None else None
        tile(d, x, ty, tw, th, "DISK", "%d GB" % round(m["disk_free"] / 1e9) if m.get("disk_free") is not None else "–",
             "free of %d GB" % round(m["disk_total"] / 1e9) if m.get("disk_total") else "free")
        if used is not None: d.progress_bar(x + 20, ty + 140, tw - 40, 16, used)
        y += 3 * th + 2 * gap + 18

        models = ov.get("models") or []
        y = section(d, y, "LANGUAGE MODELS")
        if not models: row(d, y, "None", "The Studio named none.", "")
        for s in models:
            if y + ROW_H > DH - 10: break
            st = s.get("state") or ""
            loaded = st == "loaded"
            what = "Loaded" if loaded else "Loading" if st == "loading" else "Put away"
            y = row(d, y, what, s.get("name") or "", gb(s["resident"]) if loaded and s.get("resident") else
                    "for %s" % s["why"] if not loaded and s.get("why") else (s.get("policy") or ""), bold=loaded)

    def tap(self, hot: int, e: Ev) -> None:
        a = self.app
        a.touched = time.monotonic()
        if hot in (HOT_TAB0, HOT_TAB0 + 1):
            if a.tab != hot - HOT_TAB0:
                a.tab = hot - HOT_TAB0
                a.redraw(RD_FAST)
        elif hot == HOT_REFRESH and not a.asking:
            a.ask()
            a.redraw(RD_FAST)
        elif hot == HOT_PROVIDERS:
            a.open_providers()

    def other(self, e: Ev) -> None: self.app.touched = time.monotonic()

    def back(self) -> None:
        if self.app.job is not None: self.app.cancel(self.app.job)
        self.app.net_wait = 0.0
        self.app.close()


StudioApp.home = Home
app = StudioApp()
