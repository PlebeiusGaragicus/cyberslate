"""
slate.py — the CyberSlate's SDK for apps written in Python (docs/writing-a-python-app.md is the contract).

An app is a folder, pyapps/ID/ (installed under CYBERSLATE_DIR; vibe-coded apps: vibe/ID/), with a main.py that
defines `app = slate.App(...)` and its screens. The system runs it as its own process (`cyberslate pyapp-exec`: user
nobody, a memory limit, its own log) and talks to it in lines of JSON over stdin/stdout: events and answers in, frames
and requests out. An app never speaks that protocol itself; it calls the SDK.

Drawing is the C toolkit's (src/toolkit/ui.h) call for call, in design units (DW × DH = 1024 × 758, landscape):
`d.text(SANS, 12, MARGIN, y, BLACK, "Hi")`. Text is measured by the system's own fonts, so what a C draw returns
(text_wrap's y below, text_lines) comes back the same here.

Rules (docs/writing-an-app.md): a tap's highlight is the button's own shape (button(), hot() with the drawn shape); no
single-tap delete (a card asks first: kit.Confirm); never block: slow work (the AI, the web) goes through app.llm(),
app.https()…, which answer later.

Crashes: an exception in a handler is logged whole (logs/pyapp-ID.txt), then the app stops and the system says so on
the screen (or runs the last version that worked). Nothing is swallowed.
"""
import json
import os
import select
import sys
import time
from typing import Any, Callable, Literal, NotRequired, TypedDict   # (the warm Python has it imported already)

from slate_types import (
    Model, TextBlock, ToolUseBlock, ToolResultBlock, Block, Message, ToolSpec, TurnRequest,
    ToolCall, About, Shrunk, TicketInfo, TicketResult, Spoken, SeededChat, HeadsetInfo,
    spoken_from, FrameSummary, TapResult, CheckResult, Usage, TurnEvent, TurnHandler, SANS, SEMI,
    BOLD, MONO, MONO_BOLD, SANS_I, SERIF, SERIF_I, SERIF_B, MARKER, CYBER, CLOCK, SCRIPT, LEFT,
    CENTRE, RIGHT, BLACK, DARK, GRAY, LIGHT, PALE, WHITE, DW, DH, MARGIN, HEADER_H, PAGE_TOP,
    STANDBY_FACE_H, STATUS_W, HOT_BACK, HOT_PREV, HOT_NEXT, RD_NONE, RD_FAST, RD_FULL, RD_FLASH, RD_QUIET, KB_TOP,
    KB_KEYS, PG_WRAP, PG_POP, PG_POP1, PG_FULL, PG_TAPS, RICH_SERIF, RICH_JUSTIFY, RICH_TIGHT,
    RICH_LOOSE, RICH_LINE_MAX, LINE_MAX, PLAYER_RATES, TR_PIECE_S, Wave, WAVES, LocalSendResult,
    Note, SCALES, _NOTE_NAMES, note_hz, scale_hz, _t0, _trace, _wave, log, wav_info, wav_read,
    wav_write, wav_peaks, wav_quietest, pager_event,
)
from slate_draw import (
    Ev, Screen, Draw, _Row, _Clip, _Tint, _When, Response, WebSocket,
)
from slate_audio import _AppAudioMixin
from slate_net import _AppNetMixin


class App(_AppNetMixin, _AppAudioMixin):
    """The app: its screens' stack, the loop, the questions to the system, the AI. One per process (main.py's `app`)."""

    def __init__(self, id, root, sleep=None, sleep_sync=None, sync=None, inbox=None, stylus_ui: bool = False):
        """ROOT: the first screen's class. SLEEP: a Screen class drawn as the slate's sleep screen when Screensaver has
        this app chosen (drawn once, no touch; `app.sleeping` is True). SLEEP_SYNC(app, done): at the sleep's wakes
        (4 a day, Wi-Fi up), fetch what the face shows (app.https…), then done(ok); the face is drawn after it.
        SYNC(app, done): the app's own sync with wherever its data lives (the To-do's CalDAV server, any provider), run by
        app.run_sync() while it's open and by the system with no screen (the sleep's wakes, Calendar's sync arrows);
        done(result): True worked, False failed, None not set up. INBOX(app): file what the system handed the app
        (app.inbox_items(): a player's bookmark, a screenshot…), as it starts and whenever more comes."""
        self.id, self.root = id, root
        self.stylus_ui = bool(stylus_ui)
        self.sleep_face, self.sleep_sync, self.sync_fn, self.inbox_fn = sleep, sleep_sync, sync, inbox
        self._syncing, self._sync_again = False, False
        self._ws = {}   # id → WebSocket
        self._vault: "dict[int, Callable[[bool, dict[str, Any]], None]]" = {}   # id → callback(ok, data)
        self._secure: "dict[int, Callable[[bool, dict[str, Any]], None]]" = {}  # id → callback(ok, data)
        self._cashu_rx: "Callable[[dict[str, Any]], None] | None" = None        # cashu_rx event handler
        self._seeds_watch: "Callable[[dict[str, Any]], None] | None" = None     # seeds_watch event handler
        self.sleeping = False   # (drawing the sleep face: its process ends after that one frame)
        self._mode = "app"
        self.stack = []
        self.hello = {}
        self.preview = False
        self.color = False
        self.touchlog = False
        self.over = False
        self.data = ""          # its data folder (CYBERSLATE_HOME/ID/): the one place it can write, and all it keeps
        self.visible = False
        self.standby = False    # the slate is in standby: no finger is answered, the front buttons' keys are sb_left, sb_right
        self.kb = 0
        self.text = ""          # the editor's text, as the last event brought it
        self._want = RD_NONE
        self._qid = 0
        self._pending = []      # lines that came while waiting for an answer
        self._cache = {}
        self._jobs = {}         # id → callback(ok, text)
        self._turns = {}        # id → callback(what, v): streamed requests to a model (llm_turn())
        self._models = {}       # id → callback(list): models()
        self._jid = 0
        self._busy = 0
        self._closing = False
        self._tick_at = 0.0
        self._input_at = -1e12  # (the last touch, key or typing: idle_for())
        self._timers = []       # (when, fn): after()'s, not yet due
        self._post_frame = []   # [fn]: after_frame()'s, waiting for the next frame flush
        self._post_due = []     # (when, fn): after_frame()'s armed after a frame flushed (non-busy)
        self._layer = None      # (fn, cs): the layer to send once the input waiting is read
        self._inks = []         # [(pts, t, g, clip)]: fast additive A2 finger-ink segments to send on flush
        self._inbuf = b""
        self._rec = None        # the recording's callback (record()), while one is on
        self._call = None       # the voice call's callback (call()), while one is on
        self._play = None       # the playing's (play())
        self._play_keep = False  # (play(keep=True): the process stays up while it plays)
        self._speak = None      # the speaking's (speak()), while a text is being said
        self._voice = None      # voice_pick()'s, while the picker is up
        self._speak_btn = None  # speak_buttons()': the headphones' Play while this app reads aloud
        self._tone = None       # the instrument's news (tone_events())
        self._noise = None      # the ambient noise mixer's news (noise_events())
        self._tts_cb = None     # direct cyberslate-tts helper callback (tts_start())
        self._ab_ply_cb = None  # direct cyberslate-play helper callback (ab_play_start())
        self._ab_srv_cb = None  # abook-serve upload helper callback
        self._pm_cb = None      # player_mark_card callback (player_mark())
        self._vp_cb = None      # voice_pick_ex callback (voice_pick_ex())
        self._play_btn_cb = None  # AVRCP headset button callback for Python players
        self._helpers = {}      # persistent sidecar helpers: name -> callback(line, eof, wiped)
        self._after = []        # asks sent after this batch's frame or layer (an update of what it drew)
        self.in_hello = False   # (the screens a start opens: goto_NAME may replace the first)

    @property
    def folder(self) -> str:
        """The app's own folder: its main.py and the files it was built with (`assets/…`: os.path.join(app.folder,
        "assets", "fool.jpg")). Read-only: what the app writes goes in `data`."""
        m = sys.modules.get("main")
        return os.path.dirname(os.path.abspath(getattr(m, "__file__", None) or sys.argv[0]))

    # ---- the screens ----
    def top(self) -> "Screen | None":
        """The screen showing (the last pushed)."""
        return self.stack[-1] if self.stack else None

    def depth(self) -> int: return len(self.stack)

    def push(self, cls: "type[Screen]", *a: Any) -> "Screen":
        """Open a screen over the one showing: an instance of CLS is made (CLS(app, *a)), its enter() called, and it
        is drawn. Its header's Back (app.pop()) comes back here."""
        s = cls(self, *a)
        self.stack.append(s)
        if _trace: log("push", s.name)
        s.enter()
        self.redraw(RD_FAST)
        return s

    def pop(self) -> None:
        """Back one screen; from the first: the app closes (back to Apps). What a tap on HOT_BACK should do."""
        if len(self.stack) <= 1:
            self.close()
            return
        s = self.stack.pop()
        if _trace: log("pop", s.name)
        s.leave()
        self.top().resume()
        self.redraw(RD_FAST)

    def open_home(self) -> None:
        """The app's first screen in place of whatever is open (a settings page's Open button)."""
        while self.stack: self.stack.pop().leave()
        self.push(self.root)

    def replace_top(self, cls: "type[Screen]", *a: Any) -> "Screen":
        """The screen showing closed and CLS opened in its place (Back then skips it)."""
        s = self.stack.pop()
        s.leave()
        return self.push(cls, *a)

    def close(self) -> None:
        """Leave the app (its ✕, or Back on its first screen)."""
        self._send({"c": "close"})

    def redraw(self, how: int = RD_FAST) -> None:
        """Draw the screen again once this event is handled: call it whenever what the screen shows changed. RD_FAST
        (the usual), RD_FULL (a clean refresh with no ghosts: a whole new picture), RD_FLASH (through black),
        RD_QUIET (into the framebuffer only, for update() to refresh a part of it)."""
        if how == RD_QUIET:
            if self._want == RD_NONE: self._want = RD_QUIET
        elif how > self._want: self._want = how

    def toast(self, msg: str, sub: str = "") -> None:
        """A short message over the screen for a moment ("Saved": a ✓ and MSG; two lines at most). With SUB, a note:
        MSG as its title in bold, SUB in italics under it (up to three lines), no ✓, a little longer on screen."""
        self._send({"c": "toast", "m": msg, "s": sub} if sub else {"c": "toast", "m": msg})

    def status_open(self): self._send({"c": "status_open"})   # (the control center: Wi-Fi, Bluetooth, the light…)

    def layer(self, fn: "Callable[[Draw], None]", cs: int = 0, wait: bool = True) -> None:
        """Redraw the layer (the top screen's `with d.layer()` ops) by FN(d): only what it covers changes, in A2, at
        once. Sent once the input already waiting is read (a fast finger: only the newest position is drawn); CS: the
        touch it answers (the system measures the lag from it). A frame asked for meanwhile replaces it.
        WAIT False: for what moves by itself for minutes (a meter of the voice while it records), not under a finger:
        the system doesn't wait for the frame's ink (0.16 s, every input held meanwhile), and a frame that comes while
        the panel is still drawing the last one (or sooner than 0.17 s after it) is not drawn: the screen hears a
        "layer" event with data["drawn"] == 0 and sends its next one when it has one. Keep everything a layer draws
        black on white (A2 has no greys, and turns a grey it touches black or white)."""
        self._layer = (fn, cs, wait)

    def ink(self, pts: "list[tuple[float, float]]", t: float = 5.0, g: int = BLACK,
            clip: "tuple[float, float, float, float] | None" = None) -> None:
        """Draw a live finger-ink dot or polyline straight onto the panel in non-blocking A2 (update_free), with no
        full-frame redraw and no wait_ink stall: for responsive freehand drawing on screens with `moves = True`.
        PTS: [(x, y), …] in design units (1 point draws a dot; 2+ draws connected round-capped segments of width T in
        grey G — keep G BLACK or WHITE for A2). CLIP: optional (x, y, w, h) drawing box. Consecutive calls in the same
        input batch with the same style merge into one polyline. Persist the finished stroke in draw() on "up"."""
        if not pts: return
        c = tuple(float(v) for v in clip) if clip is not None else None
        key = (float(t), int(g), c)
        if self._inks and self._inks[-1][0] == key and len(self._inks[-1][1]) < 40:
            prev = self._inks[-1][1]
            start = 1 if (len(pts) >= 2 and prev[-1] == pts[0]) else 0
            prev.extend((round(float(x), 1), round(float(y), 1)) for x, y in pts[start:])
        else:
            self._inks.append((key, [(round(float(x), 1), round(float(y), 1)) for x, y in pts]))

    def paper(self, rect: "tuple[float, float, float, float] | None", tool: str = "fountain", size: float = 4.0,
              color: "tuple[int, int, int]" = (0, 0, 0), min_p: float = 0.30, gamma: float = 1.15,
              btn1: str = "highlighter", btn2: str = "erase_stroke",
              curve: str = "smooth", ui_rects: "list[tuple[float, float, float, float]] | None" = None) -> None:
        """Configure the native C fast-ink stylus paper region (rect=(x,y,w,h) in design units, or None to disable).
        UI_RECTS lists floating UI chrome rects over paper that answer both finger and stylus taps instead of inking."""
        if rect is None:
            self._send({"c": "paper"})
            return
        msg: dict[str, Any] = {
            "c": "paper",
            "rect": [round(float(v), 2) for v in rect],
            "tool": tool,
            "size": round(float(size), 2),
            "color": [int(color[0]), int(color[1]), int(color[2])],
            "min_p": round(float(min_p), 3),
            "gamma": round(float(gamma), 3),
            "btn1": btn1,
            "btn2": btn2,
            "curve": str(curve or "smooth"),
        }
        if ui_rects:
            msg["ui_rects"] = [[round(float(v), 1) for v in r] for r in ui_rects[:16]]
        self._send(msg)

    def save_png(self, name: str) -> str:
        """(Core apps.) Save current framebuffer as app.data/exports/NAME (safe basename); returns full path."""
        base = os.path.basename(name or "page.png")
        self._send({"c": "save_png", "name": base})
        return os.path.join(self.data, "exports", base)

    def update(self, x, y, w, h, wf="GC16", flash=False):
        """Refresh that part of the panel (design units), after the ink before it is done: wf "GC16" (clean),
        "GL16", "DU", "A2"; flash: through black. With redraw(RD_QUIET) for what was drawn without a refresh."""
        self._after.append({"c": "update", "rect": [x, y, w, h], "wf": wf, "flash": 1 if flash else 0})   # (after the frame)

    def standby_face(self, draw_fn: "Callable[[Draw], None] | None", look: "int | None" = None, *,
                     back_s: int = 0, fwd_s: int = 0) -> None:
        """Register or update this app's standby face (shown above the dock in place of the system's default while in
        standby; height STANDBY_FACE_H). Pass draw_fn=None to clear it. Call again with a new LOOK whenever the face
        should repaint (e.g., from app.after() on a timer tick, or on a playback state change)."""
        if draw_fn is None:
            self._send({"sf": "clear"})
            return
        d = Draw(self)
        draw_fn(d)
        self._send({"sf": "begin"})
        if d.ops: sys.stdout.write("\n".join(d.ops) + "\n")
        msg: dict[str, Any] = {"sf": "end"}
        if look is not None: msg["look"] = int(look)
        if back_s > 0: msg["back"] = int(back_s)
        if fwd_s > 0: msg["fwd"] = int(fwd_s)
        self._send(msg)

    # ---- measuring, by the system's fonts (cached: a text measures the same every time) ----
    def _ask(self, fn, args):
        self._qid += 1
        q = self._qid
        self._send({"q": q, "fn": fn, "a": args})
        waited = 0.0
        while True:
            t = time.monotonic()
            d = self._read(2.0, pending=False)   # (skip _pending: popping and re-appending queued lines spins the loop
            # forever whenever a second question runs while an event is already buffered)
            if d is None: raise SystemExit("cyberslate went away")
            if d.get("r") == q: return d.get("v")
            if d: self._pending.append(d)
            elif time.monotonic() - t >= 1.9:   # (no reply for 2 s: retry so a lost question cannot hang the app)
                waited += 2.0
                if waited >= 10: raise RuntimeError("cyberslate didn't answer %s in 10 s" % fn)
                log("no answer to %s (q %d) in %.0f s: asked again" % (fn, q, waited))
                self._send({"q": q, "fn": fn, "a": args})

    def _cached(self, fn, args):
        out, need = [None] * len(args), []
        for i, a in enumerate(args):
            k = (fn,) + tuple(a)
            if k in self._cache: out[i] = self._cache[k]
            else: need.append(i)
        for k in range(0, len(need), 40):   # (40 a question: the system's tokens per line)
            part = need[k:k + 40]
            v = self._ask(fn, [args[i] for i in part])
            for i, r in zip(part, v):
                self._cache[(fn,) + tuple(args[i])] = r
                out[i] = r
        if len(self._cache) > 4000: self._cache.clear()
        return out

    def text_lines(self, f: int, pt: float, w: float, s: str) -> int:
        """How many lines d.text_wrap would use for S at width W."""
        return self._cached("lines", [[f, pt, w, s]])[0]

    def text_lines_many(self, items):
        """Batch text_lines() for [(f, pt, w, s), …] in one IPC round-trip and cache every result."""
        return self._cached("lines", [list(i) for i in items])

    def text_w_many(self, items):
        """Batch text_w() for [(f, pt, s), …] in one IPC round-trip and cache every result."""
        return self._cached("text_w", [list(i) for i in items])

    def fit_text_many(self, items):
        """Batch fit_text() for [(f, pt, w, s), …] in one IPC round-trip and cache every result."""
        return self._cached("fit", [list(i) for i in items])
    def line_h(self, f: int, pt: float) -> float:
        """A line's height in that font and size."""
        return self._cached("line_h", [[f, pt]])[0]

    def rich_cuts(self, w: float, md: str, pt: float = 11.0, step: float = 300.0, style: int = 0) -> "list[float]":
        """Markdown MD measured as d.rich draws it at width W: [its height, then the tops of lines at least STEP
        apart]. The tops are where a tall text can be cut into rows or pages: d.rich(…, y0=a, y1=b) draws from one to the
        next. STEP 1: every line's top (a book's pages cut where a line starts), however long MD is. STYLE: d.rich's."""
        return self._cached("rich_h", [[w, pt, step, md, int(style)]])[0]

    def rich_links(self, w: float, md: str, pt: float = 11.0, style: int = 0) -> "list[tuple[float, float, float, float, str]]":
        """Where MD's [words](address) links are, as d.rich draws it at width W: (x, y, w, h, address) a box per line of
        a link's words, x and y from the text's own top left (so a slice drawn from y0 at TOP has them at TOP + y - y0),
        in reading order. For taps on links: d.hot over each box that is on the page."""
        return [tuple(x) for x in self._cached("rich_links", [[w, pt, md, int(style)]])[0]]

    def rich_words(self, w: float, md: str, pt: float, y0: float, y1: float, style: int = 0) -> "list[tuple[float, float, float, float, str, str]]":
        """MD's words as d.rich draws it at width W, the lines from Y0 to Y1: (x, y, w, h, sep, text) each, in reading
        order, x and y from the text's own top left; SEP what comes before it ("" glued to the one before, " " a space,
        "\\n" a new line). For marking words where they are drawn: the sentence being read aloud underlined."""
        return [tuple(x) for x in self._cached("rich_words", [[w, pt, md, float(y0), float(y1), int(style)]])[0]]

    def rich_text(self, w: float, md: str, pt: float, ys: "list[float]", style: int = 0) -> "list[str]":
        """MD's words as d.rich draws it at width W, from each of YS to the next (YS: page starts and the end: n + 1 of
        them for n pages), each as plain text, a line a line: what a page says, to read aloud or to tell an AI."""
        return list(self._cached("rich_text", [[w, pt, md, tuple(float(y) for y in ys), int(style)]])[0])

    def rich_h(self, w: float, md: str, pt: float = 11.0, style: int = 0) -> float:
        """How high d.rich draws MD at width W."""
        return self.rich_cuts(w, md, pt, 300.0, style)[0]

    def text_w(self, f: int, pt: float, s: str) -> float:
        """How wide S is as one line."""
        return self._cached("text_w", [[f, pt, s]])[0]

    def fit_text(self, s: str, f: int, pt: float, w: float) -> str:
        """S cut with an ellipsis so that it fits in W."""
        return self._cached("fit", [[f, pt, w, s]])[0]

    def date_label(self, ymd: str) -> str:
        """A date ("YYYY-MM-DD") as the slate says dates: "Today", "Tomorrow", "Yesterday", "Friday" (this week),
        "Fri, Oct 31", "Oct 31, 2027" (another year)."""
        return self._cached("date_label", [[ymd]])[0]
    def ascent(self, f, pt): return self._cached("ascent", [[f, pt]])[0]
    def cap_h(self, f, pt): return self._cached("cap_h", [[f, pt]])[0]

    # ---- the system, asked (not cached: these change) ----
    def setting(self, key, default=None):
        """One of the app's switches (app.json "switches": [{"key", "name", "sub", "on"}], drawn on its page in Apps,
        hold its tile): True or False as the user left it, DEFAULT (the manifest's "on") if never touched.
        Turning one over runs the app's sync (App(sync=)), so an app can act on it there."""
        try:
            with open(os.path.join(self.data, "settings.conf")) as f:
                for l in f:
                    k, _, v = l.strip().partition("=")
                    if k == key: return v.strip() not in ("0", "")
        except OSError: pass
        return default

    def image_size(self, path):
        """A picture file's (width, height) in pixels from its header, or None."""
        v = self._ask("image_size", [[path]])[0]
        return tuple(v) if v else None

    def wifi(self):
        """(state, online, held): state 0 off, 1 on (no address yet), 2 connected, 3 no internet; online: it reaches
        the internet; held: what holds Wi-Fi off ("Boondocking", "No emissions"), "" nothing."""
        st, on, held = self._ask("wifi", [[]])[0]
        return st, bool(on), held

    def accel(self) -> "tuple[float, float, float] | None":
        """The 3-axis accelerometer in g: (x, y, z) in the screen's frame, or None when no sensor is present.
        Lying flat face-up gives z near -1.0 g and x, y near 0.0 g; standing upright on an edge puts ~1.0 g on x or y."""
        v = self._ask("accel", [[]])[0]
        return (float(v[0]), float(v[1]), float(v[2])) if v else None

    def accel_raw(self) -> "tuple[float, float, float] | None":
        """The 3-axis accelerometer in g in native rotate=0 frame (orientation-invariant), or None."""
        v = self._ask("accel_raw", [[]])[0]
        return (float(v[0]), float(v[1]), float(v[2])) if v else None

    def _apply_geom(self, g: "list") -> int:
        global DW, DH, KB_TOP, KB_KEYS
        rot = int(g[0]) & 3
        DW, DH = float(g[1]), float(g[2])
        self.w, self.h = int(g[3]), int(g[4])
        KB_TOP, KB_KEYS = float(g[5]), float(g[6])
        return rot

    def orient(self) -> int:
        """Current display rotation (0 landscape, 1 portrait RH, 2 landscape 180, 3 portrait LH), syncing DW/DH."""
        g = self._ask("orient", [[]])[0]
        return self._apply_geom(g) if isinstance(g, list) and len(g) >= 7 else 0

    def set_orient(self, rot: int) -> int:
        """Rotate display to ROT (0..3) and update slate.DW / slate.DH / W / H immediately."""
        g = self._ask("set_orient", [[int(rot) & 3]])[0]
        return self._apply_geom(g) if isinstance(g, list) and len(g) >= 7 else 0

    def piggyback(self) -> bool:
        """A phone's page is linked (Settings › Piggyback: the slate on its own network, the phone's mobile data
        carrying its requests): transcribe() works through it though wifi() says there is no internet. Nothing else
        does yet (no https, no AI answer): ask this only where the words of a recording are what is wanted."""
        return bool(self._ask("piggyback", [[]])[0])

    def wifi_off_say(self, otherwise): return self._ask("wifi_off_say", [[otherwise]])[0]

    def image_shrink(self, src: str, dst: str, w: int, h: int, done: "Callable[[Shrunk | None, str], None]", quality: int = 80) -> int:
        """A picture file made ours: SRC (a download: whatever a server sent; JPEG, PNG or GIF) is decoded in a process
        that can reach nothing else (grey on a greyscale panel), shrunk to fit W x H PIXELS (never enlarged; see-through parts on
        white) and written as DST, a JPEG (a name ending ".pgm": its bare pixels, to work on). Both are paths in the
        app's data folder. DONE(shrunk, error) comes later: a Shrunk, or None and why not. A picture from the web
        should always pass through this before it is drawn: d.image decodes a file as it is."""
        self._jid += 1
        j = self._jid

        def got(ok: bool, out: str) -> None:
            try: v = json.loads(out) if ok else None
            except ValueError: v = None
            done(v if isinstance(v, dict) else None, "" if isinstance(v, dict) else (out.strip() or "failed"))
        self._jobs[j] = got
        self._busy += 1
        self._send({"c": "image_shrink", "id": j, "src": src, "dst": dst, "w": int(w), "h": int(h), "quality": int(quality)})
        return j

    def search_key(self) -> bool:
        """True: the slate has a web search key (the system's: no app reads it), so web.search searches the whole
        web; False: only the keyless catalogues answer."""
        return bool(self._ask("search_key", [[]])[0])

    def image_fit(self, path, w, h):
        """The picture as d.image draws it in a w × h box: its (w, h) in design units, or None (no picture there)."""
        v = self._ask("image_fit", [[path, w, h]])[0]
        return tuple(v) if v else None

    def datepick(self, ymd: str, allow_none: bool = False, years: bool = False) -> None:
        """A month pops up over the screen to pick a day from, opened at YMD ("YYYY-MM-DD"; "": this month). When it
        closes the screen gets a `date` event: e.data["ymd"] is the day tapped, "" if ALLOW_NONE's "No date" was
        tapped, and YMD itself, unchanged, if the user cancelled. YEARS: « » too, a year at a step (a birthday, a
        date years away)."""
        self._send({"c": "datepick", "ymd": ymd, "none": 1 if allow_none else 0, "years": 1 if years else 0})

    def localsend(self, kinds: "list[str] | str" = "any", max_files: int = 0, max_bytes: int = 0) -> None:
        """Be sent files from a phone, tablet or computer over Wi-Fi, with the LocalSend app (free, every platform): a
        card pops up over the screen ("<the app's name> wants pictures · this slate is CyberSlate-XXXX"), the user sends
        from their device and accepts each send on the slate. KINDS: what to take, any of "book" (epub, mobi, azw3,
        kfx), "audio" (mp3, m4b, m4a), "image" (jpg, png, gif, bmp), "text" (a typed text or a link), or "any" (every
        file, whatever it is); files of other kinds are never sent to the app. MAX_FILES, MAX_BYTES: a send's most (0:
        no limit). When the card closes the screen gets a `localsend` event: e.data is a LocalSendResult (why, files,
        texts). The files are the app's own from then on, in inbox_dir()/localsend/: move the ones to keep into
        app.data and delete the rest. Each has the name its sender gave it, and no two there share one: keep that name,
        or check a new one is free (several arrive in the same millisecond). The app never sees the network; Wi-Fi is
        on only while the card is up. In a check's run there is no phone and no card: two sample pictures (KINDS with
        "image" or "any") and a sample text ("text" or "any") arrive at once, so tap the button that asks and look at
        the screen with something in it."""
        self._send({"c": "localsend", "kinds": kinds if isinstance(kinds, str) else ",".join(kinds),
                    "max_files": int(max_files), "max_bytes": int(max_bytes)})

    def device_books(self) -> "list[tuple[str, int]]":
        """List DRM-free source books (.epub, .txt, .md) in the slate's books and documents folders (first-party apps only;
        returns [] in vibe apps and sandboxed checks): [(relative_path, size_bytes), ...]."""
        v = self._ask("device_books", [[]])[0]
        return [(str(x[0]), int(x[1])) for x in v if isinstance(x, list) and len(x) == 2] if isinstance(v, list) else []

    def import_book(self, rel: str) -> str:
        """Copy one user-chosen book REL (from device_books()) into app.data/imports/ without opening the jail.
        Returns the relative path inside app.data (e.g. 'imports/book.epub'), or '' on failure."""
        v = self._ask("import_book", [[str(rel)]])[0]
        return str(v) if isinstance(v, str) else ""

    def tickets_read(self, status: str = "all", limit: int = 0) -> list[dict[str, Any]]:
        """Read system tickets (requires root grant `tickets=1`; read-only, newest first).
        STATUS is 'open', 'done', 'ignored', or 'all'; LIMIT <= 0 returns all matching tickets.
        Raises PermissionError if the app lacks the tickets grant."""
        v = self._ask("tickets_read", [[str(status or "all"), int(limit or 0)]])[0]
        if isinstance(v, dict) and v.get("error"):
            raise PermissionError(str(v["error"]))
        return [x for x in v if isinstance(x, dict)] if isinstance(v, list) else []

    def ticket_create(self, text: str) -> TicketResult:
        """Create a new open system ticket (requires root grant `tickets=1`; never edits or deletes existing tickets).
        Returns {"number": N, "id": "T-..."} on success or {"error": "..."} on failure."""
        v = self._ask("ticket_create", [[str(text or "")]])[0]
        return v if isinstance(v, dict) else {"error": "invalid response"}

    def timepick(self, minutes: int, title: str = "", id: str = "") -> None:
        """A time of day over the screen (hours, AM/PM, five minutes), opened at MINUTES past midnight; if Done is
        tapped a `time` event comes when it closes (e.data["min"], e.data["id"])."""
        self._send({"c": "timepick", "min": int(minutes), "title": title, "id": id})

    def ical(self, paths, t0, t1):
        """The events of iCalendar files (in app.data) that overlap [t0, t1), repeating ones expanded, sorted by start:
        [(start, end, allday, index of its file in PATHS, title, location, notes, uid), …]. Times are epoch seconds;
        an all-day event's are local midnights, its end exclusive. Parsed by the system (ical.c)."""
        return [tuple(e) for e in self._ask("ical", [[int(t0), int(t1)] + list(paths)])[0]]

    def battery(self):
        """(percent, charging) from the gauge, or None."""
        v = self._ask("battery", [[]])[0]
        return tuple(v) if v else None

    def wifi_do(self, what):
        """"auto_on" (on, if it's off: the app needs it), "note_online" (we just reached the internet), "check_soon"."""
        self._send({"c": "wifi", "do": what})

    def screensaver_mode(self): return self._ask("screensaver_mode", [[]])[0]

    # ---- the app's own sync (App(sync=fn)) ----
    def run_sync(self):
        """Run the app's sync now (one at a time: asked while one runs, it runs again after). The system hears it's busy
        (Calendar's arrows turn) and how it went."""
        if not self.sync_fn: return
        if self._syncing: self._sync_again = True; return
        self._syncing = True
        self.sync_state(True)
        self._busy += 1

        def done(result=True):
            if not self._syncing: return
            self._syncing = False
            self._busy = max(0, self._busy - 1)
            self.sync_state(False, 1 if result else 2 if result is None else 0)
            if self._mode == "sync": self._send({"c": "exit", "ok": 1 if result is not False else 0}); raise SystemExit(0)
            if self._sync_again: self._sync_again = False; self.run_sync()
            elif self._closing and not self.busy(): self._send({"c": "exit"}); raise SystemExit(0)
        self.sync_fn(self, done)

    def sync_state(self, busy, result=None):
        """Tell the system how the app's sync stands (its arrows): busy; RESULT 1 worked, 0 failed, -1 something waits to
        be sent, 2 not set up (None: unchanged)."""
        m = {"c": "sync_state", "busy": 1 if busy else 0}
        if result is not None: m["result"] = result
        self._send(m)


    def cancel(self, job):
        """Stop an AI question or a web request still running: its DONE gets (False, "cancelled"). A llm_turn: its ON
        gets "stopped"."""
        if job in self._jobs: self._send({"c": "cancel", "id": job})
        elif job in self._turns: self._send({"c": "llm_turn_stop", "id": job})

    def keyboard(self, on):
        """Show or hide the editor's keyboard."""
        self.kb = 1 if on else 0
        self._send({"c": "kb", "on": self.kb})

    def busy(self):
        """Work under way (an AI answer to wait for, a background job): the process stays up after the app closes,
        until it's done. Audio playback never keeps a closed app alive."""
        return self._busy > 0

    def after(self, seconds: float, fn: "Callable[[], None]") -> None:
        """FN() once, about SECONDS from now, on the app's loop. It comes whether or not the app is in front: an app
        that was closed stays up for it, as for a job. For waiting before something is tried again (a server that said
        "too many requests"); a screen's clock is its tick(), not this."""
        self._timers.append((time.monotonic() + max(0.0, float(seconds)), fn))
        self._busy += 1

    def after_frame(self, fn: "Callable[[], None]") -> None:
        """Run FN() once shortly after the next frame flushes to the display, while the app is still visible and not
        closing or sleeping. Does not keep a closed app alive (unlike after()). Call in enter() to defer network sync,
        remote refreshes, or non-essential scans until after the first frame is on screen."""
        if self.sleeping or self._closing:
            return
        self._post_frame.append(fn)

    def _run_post_frame(self):
        now = time.monotonic()
        due = [t for t in self._post_due if t[0] <= now]
        if not due: return
        self._post_due = [t for t in self._post_due if t[0] > now]
        for _, fn in sorted(due, key=lambda t: t[0]):
            if self.visible and not self._closing and not self.sleeping:
                fn()

    def _run_timers(self):
        now = time.monotonic()
        due = [t for t in self._timers if t[0] <= now]
        if not due: return
        self._timers = [t for t in self._timers if t[0] > now]
        for _, fn in sorted(due, key=lambda t: t[0]):
            self._busy = max(0, self._busy - 1)
            fn()
        if self._closing and not self.busy(): self._send({"c": "exit"}); raise SystemExit(0)

    # ---- the wire ----
    def _send(self, d):
        sys.stdout.write(json.dumps(d, ensure_ascii=False, separators=(",", ":")) + "\n")
        sys.stdout.flush()

    def _waiting(self):
        """Input already here: a line read, or bytes in the pipe."""
        return bool(self._pending) or b"\n" in self._inbuf or bool(select.select([0], [], [], 0)[0])

    def _read(self, timeout, pending=True):
        """The next line from the system as a dict; {} if none came within TIMEOUT (None: wait); None: the pipe closed.
        (Read from fd 0 into our own buffer: a buffered sys.stdin would hold lines select() can't see.)"""
        if pending and self._pending:
            return self._pending.pop(0)
        while b"\n" not in self._inbuf:
            r, _, _ = select.select([0], [], [], timeout)
            if not r: return {}
            chunk = os.read(0, 65536)
            if not chunk: return None
            self._inbuf += chunk
        line, _, self._inbuf = self._inbuf.partition(b"\n")
        try:
            return json.loads(line.decode("utf-8", "replace"))
        except ValueError:
            log("bad line from cyberslate:", line[:200])
            return {}

    def _frame(self):
        s = self.top()
        if not s: return
        d = Draw(self)
        t = time.monotonic()
        s.draw(d)
        how, self._want = self._want, RD_NONE
        self._send({"f": "begin"})
        sys.stdout.write("\n".join(d.ops) + ("\n" if d.ops else ""))
        end_msg = {"f": "end", "redraw": how, "depth": len(self.stack), "screen": s.name, "moves": 1 if s.moves else 0,
                   "fingers": 1 if s.fingers else 0, "stylus": 1 if s.stylus else 0,
                   "stylus_ui": 1 if (s.stylus_ui or self.stylus_ui) else 0, "sync": 1 if s.sync_arrows else 0,
                   "voice": 1 if s.voice else 0}
        if getattr(s, "seen_name", False) and s.name:
            end_msg["seen_screen"] = s.name
        self._send(end_msg)
        if _trace: log("frame %s: %d ops, %.1f ms" % (s.name, len(d.ops), (time.monotonic() - t) * 1000))

    def _dispatch(self, d):
        ev = d.get("ev")
        if _trace and ev not in (None, "tick"): log("ev", json.dumps(d)[:200])
        if ev == "hello":
            self.hello = d
            global DW, DH, KB_TOP, KB_KEYS
            DW, DH = float(d.get("dw", DW)), float(d.get("dh", DH))
            KB_TOP, KB_KEYS = float(d.get("kb_top", KB_TOP)), float(d.get("kb_keys", KB_KEYS))
            import slate_types as _st
            _st.DW, _st.DH, _st.KB_TOP, _st.KB_KEYS = DW, DH, KB_TOP, KB_KEYS
            self.preview = bool(d.get("preview"))
            self.color = bool(d.get("color"))
            self.touchlog = bool(d.get("touchlog"))
            self.over = bool(d.get("over"))   # (opened over another app: its close goes back there; d.backdrop() shows it)
            self.standby = bool(d.get("sb"))   # (opened in standby: a recording handed to an agent there)
            self.data = d["data"]
            os.makedirs(self.data, exist_ok=True)
            self._mode = d.get("mode", "app")
            self.started()
            self._send({"c": "caps", "sleep": 1 if self.sleep_face else 0, "sync": 1 if self.sleep_sync else 0,
                        "bg": 1 if self.sync_fn else 0})
            if self._mode == "sync":   # (its own sync, with no screen: a sleep's wake, Calendar's arrows)
                if not self.sync_fn: self._send({"c": "exit"}); raise SystemExit(0)
                log("sync (no screen)")
                self.run_sync()
                return
            if self._mode == "sleep_sync":   # (a sleep's wake: what the face shows fetched; no screen)
                if not self.sleep_sync: self._send({"c": "exit"}); raise SystemExit(0)
                log("sleep sync")
                def done(ok=True):
                    log("sleep sync: %s" % ("done" if ok else "failed"))
                    self._send({"c": "exit", "ok": 1 if ok else 0})
                    raise SystemExit(0)
                self.sleep_sync(self, done)
                return
            if self._mode == "sleep":
                if not self.sleep_face: self._send({"c": "exit"}); raise SystemExit(0)
                self.sleeping, self.visible, self.stack = True, True, []
                self.push(self.sleep_face)
                self.redraw(RD_FAST)
                return
            self.stack = []
            self.visible = True
            if self.inbox_fn: self.inbox_fn(self)   # (what came while it was closed: filed before its first screen)
            gotos = d.get("goto", [])
            if not (gotos and gotos[0].startswith("!")): self.push(self.root)   # ("!NAME": that screen alone (its settings,
            self.in_hello = True                                             # from its page in Apps): Back closes the app)
            for name in gotos: self.goto(name.lstrip("!"))
            self.in_hello = False
            if not self.stack: self.push(self.root)   # (no such screen)
            self.redraw(RD_FAST)
        elif ev == "sync": self.run_sync()   # (asked by the system: Calendar's arrows)
        elif ev == "ws":
            w = self._ws.get(d.get("id"))
            if not w: return
            if d.get("open"): w.open = True; w.on_open and w.on_open()
            if "msg" in d and w.on_message: w.on_message(d["msg"])
            if d.get("closed"):
                w.closed, w.why = True, d.get("why", "")
                self._ws.pop(w.id, None)
                if w.on_close: w.on_close(w.why)
        elif ev == "vault" or ev == "secure":
            tbl = self._vault if ev == "vault" else self._secure
            fn = tbl.pop(d.get("id"), None)
            if fn:
                ok = bool(d.get("ok"))
                raw = d.get("data")
                if not isinstance(raw, dict): raw = {}
                if ok and isinstance(raw.get("result"), dict):
                    fn(True, raw["result"])
                else:
                    fn(ok, raw)
        elif ev == "cashu_rx":
            if self._cashu_rx:
                self._cashu_rx(d)
        elif ev == "seeds_watch":
            if self._seeds_watch:
                self._seeds_watch(d)
        elif ev == "turn":   # (a streamed request's event: llm_turn())
            j, what = d.get("id"), d.get("e", "")
            fn = self._turns.get(j)
            if what in ("done", "err", "stopped"):
                self._turns.pop(j, None)
                if fn: self._busy = max(0, self._busy - 1)
                try: os.unlink(os.path.join(self.data, ".jobs", "%s.turn.json" % j))
                except OSError: pass
                if what != "done" or _trace: log("turn %s: %s %s" % (j, what, d.get("v", "")))
            if fn: fn(what, d.get("v"))
            if self._closing and not self.busy(): self._send({"c": "exit"}); raise SystemExit(0)
        elif ev == "models":
            fn = self._models.pop(d.get("id"), None)
            if fn: fn(d.get("models", []))
        elif ev == "sound":   # (a recording's or a playing's progress: record(), play())
            what, v = d.get("what", ""), d.get("v")
            if d.get("kind") == "record":
                fn = self._rec
                if what in ("done", "err"): self._rec = None; self._busy = max(0, self._busy - 1)
                if fn: fn(what, v)
                if self._closing and not self.busy(): self._send({"c": "exit"}); raise SystemExit(0)
            elif d.get("kind") == "speak" and what == "button":
                if self._speak_btn: self._speak_btn()
            elif d.get("kind") == "speak":
                fn = self._speak
                if what not in ("at", "mark"): self._speak = None
                if fn: fn(what, v)
            elif d.get("kind") == "voice":
                fn = self._voice
                if fn: fn(str(v))
            elif d.get("kind") == "tone":
                if self._tone: self._tone(what, v)
            elif d.get("kind") == "noise":
                if self._noise: self._noise(what, v)
            else:
                if what == "button" and self._play_btn_cb:
                    self._play_btn_cb(int(v))
                elif what == "end" and self._play_btn_cb and not self._play:
                    self._play_btn_cb(-1)
                else:
                    fn = self._play
                    if what in ("end", "err"): self._play = None
                    if fn: fn(what, v)
                    if what in ("end", "err") and self._closing and not self.busy(): self._send({"c": "exit"}); raise SystemExit(0)
        elif ev == "tts":
            if self._tts_cb: self._tts_cb(str(d.get("line", "")))
        elif ev == "ab_play":
            if self._ab_ply_cb: self._ab_ply_cb(str(d.get("line", "")))
        elif ev == "ab_serve":
            if self._ab_srv_cb: self._ab_srv_cb(str(d.get("line", "")))
        elif ev == "player_mark":
            if self._pm_cb: self._pm_cb(str(d.get("what", "")), str(d.get("text", "")))
        elif ev == "voice_pick":
            what = str(d.get("what", ""))
            fn = self._vp_cb
            if what == "done": self._vp_cb = None
            if fn: fn(what, str(d.get("id", "")), str(d.get("name", "")))
        elif ev == "call":   # (a line of the voice call: call())
            what, v = d.get("what", ""), d.get("v", "")
            fn = self._call
            if what == "ended": self._call = None; self._busy = max(0, self._busy - 1)
            if what == "tool":   # ("ID NAME JSON": the tool's call, as a dict)
                p = (v.split(" ", 2) + ["", ""])[:3]
                try: inp = json.loads(p[2] or "{}")
                except ValueError: inp = None
                if not isinstance(inp, dict):   # (not run with made-up input: the model is told, and may call again)
                    self.call_result(p[0], "Not run: this call's arguments were not a JSON object. Call it again.")
                    fn = None
                v = {"id": p[0], "name": p[1], "input": inp}
            if fn: fn(what, v)
            if self._closing and not self.busy(): self._send({"c": "exit"}); raise SystemExit(0)
        elif ev == "inbox":   # (the system handed it something while it runs)
            if self.inbox_fn:
                self.inbox_fn(self)
                if self.visible and self.stack: self.top().resume(); self.redraw(RD_FAST)
        elif ev == "setting": self.setting_changed(d.get("key", ""))   # (changed on its page in Apps while it runs)
        elif ev == "goto":
            name = d.get("screen", "")
            if name.startswith("!"):   # (that screen alone)
                while self.stack: self.stack.pop().leave()
            self.goto(name.lstrip("!"))
            if not self.stack: self.push(self.root)
            self.redraw(RD_FAST)
        elif ev == "show":
            self.visible, self._closing = True, False
            self.standby = bool(d.get("sb"))
            if "over" in d: self.over = bool(d.get("over"))
            fresh = not self.stack
            if fresh and self.inbox_fn: self.inbox_fn(self)
            gotos = d.get("goto", [])
            if gotos:
                if gotos[0].startswith("!"):
                    while self.stack: self.stack.pop().leave()
                elif not self.stack:
                    self.push(self.root)
                self.in_hello = fresh or gotos[0].startswith("!")
                for name in gotos: self.goto(name.lstrip("!"))
                self.in_hello = False
                if not self.stack: self.push(self.root)
            elif not self.stack:
                self.push(self.root)
            else:
                self.top().resume()
            self.redraw(RD_FAST)
        elif ev == "close":
            if "text" in d: self.text = d["text"]   # (the editor's text as it closed: kept by the screens' leave)
            self.visible = False
            self._post_frame = []
            self._post_due = []
            while self.stack: self.stack.pop().leave()
            if self._call: self._send({"c": "call_end"})   # (a call ends with its app)
            if self._play: self.play_stop()                # (audio playback always stops on exit to Apps)
            self.noise_stop()                              # (ambient noise mixer ends with its app)
            for nm in list(self._helpers): self.helper_stop(nm)
            self.speak_stop()                              # (and so does a text being said)
            self.standby_face(None)                        # (standby face ends with its app)
            self._closing = True
            if not self.busy(): self._send({"c": "exit"}); raise SystemExit(0)
            log("closed, still working: staying up")
        elif ev == "job":
            j = d.get("id")
            fn = self._jobs.pop(j, None)
            self._busy = max(0, self._busy - 1)
            ok = d.get("status") == 0
            if _trace: log("job %s: %s (%d chars)" % (j, "done" if ok else "failed", len(d.get("out", ""))))
            try: os.unlink(os.path.join(self.data, ".jobs", "%s.json" % j))
            except OSError: pass
            if fn: fn(ok, d.get("out", ""))
            if self._closing and not self.busy(): self._send({"c": "exit"}); raise SystemExit(0)
        elif ev == "helper":
            fn = self._helpers.get(d.get("name", ""))
            if fn: fn(d.get("line"), bool(d.get("eof")), bool(d.get("wiped")))
        elif ev in ("tap", "swipe", "hold", "key", "type", "kb", "down", "move", "up", "layer", "scroll", "date", "time",
                    "editor_tap", "enter", "finger_down", "finger_move", "finger_up", "pen_down", "pen_stroke", "pen_erase",
                    "pen_lasso", "localsend", "headset_press"):
            if ev == "localsend":   # (names → paths, in the app's own folder)
                d["files"] = [os.path.join(self.inbox_dir(), "localsend", n) for n in d.get("files", []) if "/" not in n]
            e = Ev(d)
            if "sb" in d and bool(d["sb"]) != self.standby:   # (into standby or out of it: what is drawn for it changes)
                self.standby = bool(d["sb"])
                self.redraw(RD_FAST)
            self._input_at = time.monotonic()
            if e.text is not None: self.text = e.text
            self.kb = e.kb
            s = self.top()
            if s:
                if ev == "kb": self.redraw(RD_FAST)
                s.event(e)

    def _flush(self):
        """After the input waiting is read: the frame, else the layer; then the asks that follow them."""
        if not self.visible: self._layer = None; self._inks = []; self._after = []; return
        if self._want != RD_NONE:
            self._layer = None
            self._inks = []
            self._frame()
            if self._mode == "sleep":   # (the sleep face: one frame, then gone; the system keeps it)
                sys.stdout.flush()
                self._send({"c": "exit"})
                raise SystemExit(0)
            if self._post_frame:
                when = time.monotonic() + 0.02
                for fn in self._post_frame:
                    self._post_due.append((when, fn))
                self._post_frame = []
        elif self._layer:
            fn, cs, wait = self._layer
            self._layer = None
            d = Draw(self)
            d._when = "L"
            fn(d)
            self._send({"l": "begin"})
            sys.stdout.write("\n".join(d.ops) + ("\n" if d.ops else ""))
            self._send({"l": "end", "cs": cs} if wait else {"l": "end", "cs": cs, "nowait": 1})
        if self._inks:
            for (th, col, cl), pts in self._inks:
                flat = []
                for x, y in pts: flat.append(x); flat.append(y)
                msg = {"c": "ink", "pts": flat, "t": th, "g": col}
                if cl is not None: msg["clip"] = list(cl)
                self._send(msg)
            self._inks = []
        for c in self._after: self._send(c)
        self._after = []

    def setting_changed(self, key):
        """A setting was changed on the app's page in Apps while the app runs (kit.App passes it to its Settings)."""

    def started(self):
        """Called once as the app starts, when it knows its data folder (self.data) and before its first screen, its
        sync or its sleep face: the place to load what it keeps. (kit.App runs setup() here.)"""

    def goto(self, name):
        """A screen further in, by name (`cyberslate shot quizme+qdeck`): the app's own goto_NAME(app), if it has one."""
        parts = name.split(":")   # ("album:alb01:1": goto_album(app, "alb01", "1"))
        fn = getattr(self, "_ns", {}).get("goto_" + parts[0])
        if not fn:
            log("no screen", name)
            return
        fn(self, *parts[1:])

    def run(self):
        global _trace
        _trace = os.environ.get("CYBERSLATE_PY_TRACE") == "1"
        log("start: python %s, %s" % (sys.version.split()[0], self.id))
        try:   # (SIGUSR1: where every thread is, into the log; the system sends it before stopping an app that hangs)
            import faulthandler, signal
            faulthandler.register(signal.SIGUSR1, all_threads=True)
        except (ImportError, AttributeError, ValueError, OSError):
            pass
        while True:
            now = time.monotonic()
            wait = max(0.0, self._tick_at - now) if self.visible else None
            if self._timers:   # (after()'s: the loop wakes for the next one, in front or not)
                due = max(0.0, min(t[0] for t in self._timers) - now)
                wait = due if wait is None else min(wait, due)
            if self._post_due:
                due = max(0.0, min(t[0] for t in self._post_due) - now)
                wait = due if wait is None else min(wait, due)
            d = self._read(wait)
            if d is None:
                log("cyberslate closed the pipe: exit")
                return
            try:
                if d: self._dispatch(d)
                if self._timers: self._run_timers()
                if self._post_due: self._run_post_frame()
                if d and self._waiting():
                    continue   # (more input waiting: drawn once it's all read, as C screens draw once a batch)
                self._flush()
                if self.visible and time.monotonic() >= self._tick_at:
                    self._tick_at = time.monotonic() + 1.0
                    s = self.top()
                    if s and s.ticks:
                        s.tick()
                        self._flush()
            except SystemExit:
                raise
            except BaseException:
                import traceback   # (only now: it is slow to import)
                tb = traceback.format_exc()
                log("CRASH while handling %s:\n%s" % (json.dumps(d)[:300], tb))
                last = tb.strip().splitlines()[-1] if tb.strip() else "error"
                where = ""
                for ln in reversed(tb.splitlines()):
                    if ln.strip().startswith("File "): where = ln.strip(); break
                self._send({"c": "crash", "error": last[:300], "where": where[:300], "ev": json.dumps(d)[:300], "tb": tb[-3000:]})
                raise SystemExit(1)


