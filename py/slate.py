"""
slate.py — the CyberSlate's SDK for apps written in Python (docs/writing-a-python-app.md is the contract).

An app is a folder, cyberslate/pyapps/ID/ (on the Kindle /mnt/us/cyberslate/pyapps/ID/), with a main.py that defines
`app = slate.App(...)` and its screens. rossini (C) runs it as its own process (`rossini pyapp-exec`: nobody, a memory
limit, its log) and talks to it in lines of JSON over stdin/stdout:

  rossini → app   {"ev": "hello", …}   the constants, the paths, the screen to open (`shot quizme+qdeck`)
                  {"ev": "tap"|"swipe"|"hold"|"key"|"kb"|"show"|"close"|"goto"|"job", …}
                  {"r": ID, "v": …}    the answer to a question (how many lines a text takes, …)
  app → rossini   {"q": ID, "fn": …, "a": […]}                     a question (answered at once)
                  {"f": "begin"} ["op", …] … {"f": "end", …}       a frame: what the screen shows, as the toolkit's
                                                                   calls; rossini draws it (and again on its own redraws)
                  {"c": "close"|"llm"|"https"|"image_shrink"|"log"|"toast"|"busy"|"exit"|"crash", …}   asks
                  {"c": "llm_turn"|"llm_turn_stop"|"models", …}   a streamed request to a model (answers: {"ev": "turn", …}, {"ev": "models", …})
                  {"c": "app_check"|"open_app", …}   the app that writes apps: a vibe-coded app started once to see it draws; opened
                  {"c": "record"|"record_stop"|"play"|"play_stop"|"transcribe", …}      sound (answers: {"ev": "sound", …})
                  {"c": "speak"|"speak_stop", …}                    a text said aloud by the Kindle's voice (answers: {"ev": "sound", "kind": "speak", …})
                  {"c": "tone", "cmd": …}                         the instrument: notes made as they play (answers: {"ev": "sound", "kind": "tone", …})
                  {"c": "call"|"call_say"|"call_speed"|"call_result"|"call_end", …}      a voice call (answers: {"ev": "call", …})

Drawing is the C toolkit's (cyberslate/src/toolkit/ui.h) call for call, in design units (758 × 1024): `d.text(SANS, 12,
MARGIN, y, BLACK, "Hi")`. What a C draw returns (text_wrap's y below, text_lines) comes back the same here: the text
is measured by rossini's own fonts, so a Python screen lays out exactly as a C one.

The rules of the slate hold here as in C (docs/writing-an-app.md): a tap's highlight is the button's own shape
(button(), hot() with the drawn shape), no single-tap delete (a card asks first: kit.Confirm), never block: slow work
(the AI) goes through app.llm(), which answers later.

Crashes: an exception in a handler is logged whole (logs/pyapp-ID.txt), then the app stops and rossini says so on the
screen (or runs the last version that worked: docs/writing-a-python-app.md). Nothing is swallowed.
"""
import json
import os
import select
import sys
import time
from typing import Any, Callable, Literal, NotRequired, TypedDict   # (~0.1 s on the Kindle, once: the warm Python has it)

# ---- the shapes of what crosses the SDK ------------------------------------------------------------------------------
# Any structured value an SDK call takes or returns has a TypedDict or type alias here, named by the annotations so
# both apps and agents know its exact fields.


class Model(TypedDict):
    """A model an app may ask (App.models): {"id": "claude-opus-5-5", "name": "Claude Opus 5.5", …}."""
    id: str                                # what llm_turn's request names
    name: str                              # for the screen
    context: int                           # its window in tokens (0: not said)
    efforts: list[str] | None              # the thinking efforts it takes ([]: it doesn't think; None: not said)
    default_effort: str                    # "" if none
    provider: Literal["claude", "endpoint"]   # Anthropic's API (claude.env) or the user's own endpoint (llm.env)
    agent: NotRequired[bool]               # True on the one chosen for the Agent on its page in Apps (an app that should answer as the Agent does)


class TextBlock(TypedDict):
    type: Literal["text"]
    text: str


class ToolUseBlock(TypedDict):
    """The model asking for a tool, in its answer."""
    type: Literal["tool_use"]
    id: str
    name: str
    input: dict[str, Any]


class ToolResultBlock(TypedDict):
    """The tool's answer, in the user's next message."""
    type: Literal["tool_result"]
    tool_use_id: str
    content: str
    is_error: NotRequired[bool]


Block = TextBlock | ToolUseBlock | ToolResultBlock | dict[str, Any]   # (a dict: a model's own blocks, "thinking": sent back as they came)


class Message(TypedDict):
    """One message of a conversation, the same for every model."""
    role: Literal["user", "assistant"]
    content: str | list[Block]


class ToolSpec(TypedDict):
    """A tool the model may ask for."""
    name: str
    description: str
    input_schema: dict[str, Any]           # JSON Schema: {"type": "object", "properties": {…}, "required": […]}


class TurnRequest(TypedDict, total=False):
    """What llm_turn sends (every key optional but messages)."""
    model: str                             # a Model's id; "": the endpoint's default
    system: str
    messages: list[Message]
    tools: list[ToolSpec]
    effort: Literal["none", "low", "medium", "high", "xhigh", "max"]
    max_tokens: int
    think: bool                            # its thinking shown ("think" events)
    cache: bool                            # the prompt cached at the server between turns
    private: bool                          # the Studio's own model only, never Claude (refused otherwise)


class ToolCall(TypedDict):
    """A "tool" event's value."""
    id: str
    name: str
    input: dict[str, Any]


class About(TypedDict):
    """App.about's answer."""
    kind: str                              # "book" | "paper" | "article" | "recording"
    title: str
    author: str
    system: str                            # the instructions: the text itself in them, unless it is a book
    wait: str                              # instead of them: why not yet (a transcript being made); running: 1 while it is
    running: int
    tools: list[dict[str, Any]]            # a book's: [{"name", "description", "input_schema"}, …]; else []
    book: str                              # the book among them (its name: about_tool's), "" none
    tokens: int                            # … its size; fits: 1 if it fits whole
    fits: int


class Shrunk(TypedDict):
    """What App.image_shrink made of a picture."""
    w: int                                 # the picture written: its size in pixels
    h: int
    from_w: int                            # the size it came in
    from_h: int
    bytes: int                             # the written file's size


class TicketInfo(TypedDict):
    """One system ticket returned by App.tickets_read (read-only)."""
    number: int
    id: str
    status: Literal["open", "done", "ignored"]
    created: str
    from_: NotRequired[str]                # JSON wire key is "from"
    screenshot: int
    seen: int
    body: str


class TicketResult(TypedDict, total=False):
    """Result of App.ticket_create: {"number": N, "id": "T-..."} or {"error": "..."}."""
    number: int
    id: str
    error: str


class Spoken(TypedDict):
    """A sentence of a recording as App.transcribe(times=True) heard it: when it was said, and each word's time."""
    text: str                              # the sentence's words, as written
    start: int                             # ms from the recording's start
    end: int
    words: "list[tuple[str, int, int]]"    # (word with its punctuation, start ms, end ms), in order


class SeededChat(TypedDict):
    """An Agent chat linked to an app item via App.chat_seeded(..., key=KEY)."""
    name: str                              # "" for the current active chat, else "YYYY-MM-DD-HHMMSS.jsonl"
    when: int                              # last modified epoch seconds
    title: str                             # first follow-up user message ("" if none yet)
    voice: bool                            # True if the chat has been talked in (Voice mode)
    turns: int                             # total messages in the chat file


class HeadsetInfo(TypedDict):
    """A connected Bluetooth headset (App.headsets)."""
    slot: int                              # 1 or 2
    addr: str                              # "AA:BB:CC:DD:EE:FF" ("" on legacy stack)
    name: str                              # device name
    connected: bool
    a2dp: bool                             # audio playback stream ready
    hfp: bool                              # headset mic / calls link ready
    vol: int                               # 0–100 (-1 if unknown)
    batt: int                              # 0–100 (-1 if unknown)
    charging: bool
    mic: bool                              # True if this slot currently owns the SCO mic


def spoken_from(js: str, offset_ms: int = 0) -> "tuple[str, list[Spoken]]":
    """The transcriber's answer (mlx_audio's ndjson, Parakeet's: sentences of tokens, a token that begins a word begins with a space) as the
    text and its sentences, every time OFFSET_MS later. ("", []) when it isn't that JSON."""
    d = None
    for line in [js] + js.splitlines():   # (the answer whole, or its ndjson lines: the one with the sentences)
        try: x = json.loads(line)
        except ValueError: continue
        if isinstance(x, dict) and ("sentences" in x or d is None): d = x
        if isinstance(d, dict) and "sentences" in d: break
    if not isinstance(d, dict): return "", []
    out: "list[Spoken]" = []
    for se in d.get("sentences") or []:
        words: "list[tuple[str, int, int]]" = []
        if se.get("tokens"):
            for tk in se.get("tokens") or []:
                t = str(tk.get("text", ""))
                a, b = int(float(tk.get("start", 0)) * 1000) + offset_ms, int(float(tk.get("end", 0)) * 1000) + offset_ms
                alone = t.startswith(" ") and any(ch.isalnum() for ch in t)   # (" ," is punctuation: the word before's)
                if not words or alone or not t.strip(): words.append((t.strip(), a, b))
                else: w = words[-1]; words[-1] = (w[0] + t, w[1], b)   # (a piece of the word before: "qu" "ick")
        elif se.get("words"):
            # Pre-grouped words: either [word, start_ms, end_ms] (integers) or {"word"/"text", "start", "end"} (seconds).
            for w_ in se.get("words") or []:
                if isinstance(w_, (list, tuple)) and len(w_) >= 3:
                    wt = str(w_[0]).strip()
                    a, b = int(w_[1]) + offset_ms, int(w_[2]) + offset_ms
                    if wt: words.append((wt, a, b))
                elif isinstance(w_, dict):
                    wt = str(w_.get("word", w_.get("text", ""))).strip()
                    a = int(float(w_.get("start", 0)) * 1000) + offset_ms
                    b = int(float(w_.get("end", 0)) * 1000) + offset_ms
                    if wt: words.append((wt, a, b))
        words = [w for w in words if w[0]]
        if words: out.append({"text": str(se.get("text", "")).strip(), "start": words[0][1], "end": words[-1][2], "words": words})
    return str(d.get("text", "")).strip(), out


class FrameSummary(TypedDict, total=False):
    """What a checked app drew (App.app_check): one frame, in words."""
    ok: int                                # 1: it drew
    ms: int                                # how long its first frame took
    ops: int                               # how many drawing calls
    kinds: str                             # "text 3, line 40, polygon 12"
    texts: list[str]                       # the texts it drew, the first two dozen
    cut: list[str]                         # lines of text that don't fit where they were put (a text_box wider than its box: drawn cut off), six at most
    nopic: list[str]                       # pictures it drew (d.image) whose file isn't there or can't be read: their paths, six at most
    tones: dict[str, int]                  # the share of the screen nearest each grey, in percent: {"black": 8, "white": 90, …} (black, dark, gray, light, pale, white)
    png: str                               # the frame as a picture, half size: a file's name in the asking app's data folder, ".checks/"
    error: str                             # not ok: the exception's last line ("NameError: name 'x' is not defined")
    where: str                             # … and where ('File "…/main.py", line 12, in draw')


class TapResult(FrameSummary, total=False):
    """What one tap of a check did (CheckResult["taps"]): the new frame as a FrameSummary (no "ok"), or one of
    same / closed, or the app's error and where."""
    x: int                                 # where it was tapped
    y: int
    hot: int                               # the touch area's id there (-1: none; 9000: the header's Back)
    same: int                              # 1: nothing was drawn after it
    closed: int                            # 1: the app asked to be closed (Back on its first screen): the later taps weren't done


class CheckResult(FrameSummary, total=False):
    """App.app_check's answer: the app's first screen as a FrameSummary, and:"""
    taps: list[TapResult]                  # what each tap asked for did, in order
    sleep: FrameSummary                    # its sleep face's frame, if it offers one
    log: str                               # not ok: what the app's log gained (the whole traceback)


Usage = TypedDict("Usage", {"in": int, "out": int, "cached": int, "context": int})   # a "usage" event's value: tokens
TurnEvent = Literal["text", "think", "status", "tool", "usage", "message", "done", "err", "stopped"]
TurnHandler = Callable[[str, Any], None]   # on(what, v): v a str ("text", "think", "done", "err"), an int ("status"), a ToolCall, a Usage, a Message

# ---- the toolkit's constants (ui.h; the hello repeats the ones rossini decides) ----------------------------------------
SANS, SEMI, BOLD, MONO, MONO_BOLD, SANS_I, SERIF, SERIF_I, SERIF_B, MARKER, CYBER, CLOCK, SCRIPT = range(13)
LEFT, CENTRE, RIGHT = 0, 1, 2
BLACK, DARK, GRAY, LIGHT, PALE, WHITE = 0x00, 0x44, 0x88, 0xC4, 0xE8, 0xFF
DW, DH, MARGIN, HEADER_H = 758.0, 1024.0, 30.0, 88.0
PAGE_TOP = HEADER_H + 180   # an app's page in Apps: its rows begin here, under the top row (d.app_head)
STATUS_W = 150.0   # (cyberslate.h: the header's status slot)
HOT_BACK, HOT_PREV, HOT_NEXT = 9000, 9001, 9002
RD_NONE, RD_FAST, RD_FULL, RD_FLASH = 0, 1, 2, 3
RD_QUIET = -1   # drawn into the framebuffer, not refreshed: the app's own update() refreshes what it wants
KB_TOP = 600.0   # (the keyboard's top: the hello's)
KB_KEYS = 626.0  # (its keys' top: the keyboard's top with no suggestion strip, editor(suggest=False) or keys="number")
PG_WRAP, PG_POP, PG_POP1, PG_FULL, PG_TAPS = 1, 2, 4, 8, 16
RICH_SERIF, RICH_JUSTIFY, RICH_TIGHT, RICH_LOOSE = 1, 2, 4, 8   # d.rich's STYLE (or'd; and + 16 × a bold level 1–4): the type
                                                                # kit.ArticleScreen's Aa sets, matching the Reader's
RICH_LINE_MAX = 1000000   # d.rich's line: its Markdown may be a whole essay (rossini takes a 1 MB line, PA_LINE_MAX)
LINE_MAX = 60000   # an op line's longest (rossini takes 1 MB, but a string of an op is 64 KB at most there, large enough
# for a long voice memo's editor text): longer strings are cut and logged.
PLAYER_RATES = (0.6, 0.8, 1.0, 1.2, 1.4, 1.6, 1.8, 2.0, 2.2, 2.4, 2.6, 2.8, 3.0, 3.2, 3.4)   # (player_ui.c's: pspeed's index)
TR_PIECE_S = 150.0   # transcribe(): a recording longer than 1.5 × this goes in pieces about this long, cut in pauses

# ---- music: the instrument's sounds, a note's shape, pitches and scales (App.note_on, App.note, App.loop) --------------
Wave = Literal["sine", "triangle", "square", "saw", "pluck", "bell", "organ", "pad", "kick", "snare", "hat", "clap"]
WAVES: "tuple[Wave, ...]" = ("sine", "triangle", "square", "saw", "pluck", "bell", "organ", "pad", "kick", "snare", "hat", "clap")
"""The instrument's sounds. sine, triangle: soft and pure; square, saw: buzzy, brighter (a lead, a bass); organ;
pad: swells in slowly, lingers (chords); pluck: a string; bell: rings and fades. Drums (their own pitch, hz ignored
unless it tunes them: kick 30–160 Hz, snare 100–400 Hz): kick, snare, hat, clap. pluck, bell and the drums die away
by themselves; the others sound until let go (note_off) or for the note's ms."""


class LocalSendResult(TypedDict):
    """What a `localsend` event carries (e.data), when the card App.localsend opened has closed."""
    why: str             # "done": something came | "cancel": the user closed it, nothing came | "timeout": nothing came in 5 minutes
    files: "list[str]"   # the files that came: full paths in the app's own folder (inbox_dir()/localsend/). The app's now: move or delete each
    texts: "list[str]"   # texts that were sent (LocalSend's "Text"), oldest first


class Note(TypedDict):
    """One note in a loop's step (App.loop)."""
    hz: float      # the pitch in Hz: note_hz("A4") is 440.0; a drum: 0 (its own)
    vol: float     # how loud, 0–1
    wave: Wave     # which sound (WAVES)
    ms: int        # how long it sounds, ms (pluck, bell and the drums die away sooner by themselves)


SCALES: "dict[str, list[int]]" = {
    "major": [0, 2, 4, 5, 7, 9, 11], "minor": [0, 2, 3, 5, 7, 8, 10], "pentatonic": [0, 2, 4, 7, 9],
    "minor_pentatonic": [0, 3, 5, 7, 10], "blues": [0, 3, 5, 6, 7, 10], "dorian": [0, 2, 3, 5, 7, 9, 10],
    "chromatic": list(range(12))}
"""Scales as semitones up from their root, within an octave (scale_hz walks them up across octaves)."""

_NOTE_NAMES = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}


def note_hz(note: "str | int") -> float:
    """A note's pitch in Hz. NOTE: a name with its octave ("A4" = 440.0, "C4" = middle C, "F#3", "Bb2"), or a MIDI number
    (60 = middle C, 69 = A4; each 1 is a semitone)."""
    if isinstance(note, str):
        n = note.strip()
        if not n or n[0].upper() not in _NOTE_NAMES: raise ValueError("note_hz: a note is like 'C4', 'F#3' or 'Bb2', not %r" % note)
        semi, rest = _NOTE_NAMES[n[0].upper()], n[1:]
        while rest[:1] in ("#", "b"):
            semi += 1 if rest[0] == "#" else -1
            rest = rest[1:]
        try: octave = int(rest)
        except ValueError: raise ValueError("note_hz: a note needs its octave: 'C4', not %r" % note) from None
        midi = 12 * (octave + 1) + semi
    else: midi = float(note)
    return 440.0 * 2.0 ** ((midi - 69) / 12.0)


def scale_hz(root: "str | int", scale: str = "major", count: int = 8) -> "list[float]":
    """COUNT pitches (Hz) of SCALE (a SCALES name) going up from ROOT ("C4", or a MIDI number), on into the octaves
    above: scale_hz("C4", "pentatonic", 6) is C4 D4 E4 G4 A4 C5. A row of keys, a column of a step grid."""
    if scale not in SCALES: raise ValueError("scale_hz: the scales are %s" % ", ".join(SCALES))
    st = SCALES[scale]
    base = note_hz(root)
    return [base * 2.0 ** ((12 * (i // len(st)) + st[i % len(st)]) / 12.0) for i in range(max(0, count))]

_t0 = time.monotonic()
_trace = False


def _wave(w: str) -> str:
    if w not in WAVES: raise ValueError("unknown wave %r: the waves are %s" % (w, ", ".join(WAVES)))
    return w

_shot_now = os.environ.get("SHOT_NOW", "").split("@")
if _shot_now[0].isdigit():   # (the Mac's pictures: the fixed clock cyberslate-host keeps, so the app's too; "EPOCH@WALL": one that runs)
    _now, _wall0, _tt = float(_shot_now[0]), float(_shot_now[1]) if len(_shot_now) > 1 else 0.0, time.time
    _lt, _sf = time.localtime, time.strftime
    time.time = (lambda: _now + _tt() - _wall0) if _wall0 else (lambda: _now)
    time.localtime = lambda t=None: _lt(time.time() if t is None else t)
    time.strftime = lambda fmt, t=None: _sf(fmt, time.localtime() if t is None else t)


def log(*parts):
    """A line in the app's log (logs/pyapp-ID.txt), with the time since the start."""
    sys.stderr.write("%8.3f %s\n" % (time.monotonic() - _t0, " ".join(str(p) for p in parts)))
    sys.stderr.flush()


class Ev:
    """One input, as a screen's event(e) gets it. Read `type` first; the other fields are set only where they apply.

    type "tap"     a finger tapped: hot is the id of the touch area it hit (d.button, d.hot…), -1 if none; x, y where
         "hold"    a finger rested about a second (hot, x0, y0 where it went down)
         "swipe"   dir "l" "r" "u" "d" (the way the finger moved); x0, y0 where it began
         "key"     a page-turn button: key "pageup" | "pagedown"
         "kb"      the editor's keyboard came up or went away (kb)         "enter": Enter in a one-line editor (text)
         "scroll"  a scroll view came to rest: data["off"]                 "date" / "time": a picker closed (data)
         "localsend"  the LocalSend card closed (App.localsend): data is a LocalSendResult (why, files, texts)
         "down" "move" "up"   the finger itself, only on a screen with `moves = True` (a drag): x, y now; cs its time
         "finger_down" "finger_move" "finger_up"   each finger apart, only on a screen with `fingers = True`: finger
                   says which (0 or 1: two at once at most on this Kindle; the same number from its down to its up),
                   x, y where it is. Taps, holds and swipes of the first finger still come as well
         "layer"   a layer update was drawn (data: its draw, ink and lag ms), or wasn't (data["drawn"] == 0: one sent
                   with wait=False while the panel was busy: send the next)
    While the screen shows an editor, every event also carries text (what is typed so far) and kb."""
    data: dict            # the whole message, for what has no field of its own
    type: str             # what happened: see above
    hot: int              # the touch area's id; -1: none
    x: float              # where, in design units (the screen is 758 wide, 1024 high)
    y: float
    x0: float             # where the finger went down
    y0: float
    cs: int               # the touch's time, centiseconds (pass it to App.layer)
    dir: str              # a swipe's way: "l" "r" "u" "d"
    key: str              # "pageup" | "pagedown"
    text: "str | None"    # the editor's text, when a screen shows one
    kb: int               # 1: the editor's keyboard is up
    finger: int           # "finger_…" events: which finger (0, 1)

    def __init__(self, d: dict) -> None:
        self.data = d
        self.type = d.get("ev", "")
        self.hot = d.get("hot", -1)
        self.x, self.y = d.get("x", 0.0), d.get("y", 0.0)
        self.x0, self.y0 = d.get("x0", 0.0), d.get("y0", 0.0)
        self.cs = d.get("cs", 0)
        self.dir = d.get("dir", "")
        self.key = d.get("key", "")
        self.text = d.get("text")
        self.kb = d.get("kb", 0)
        self.finger = d.get("finger", 0)

    def __repr__(self) -> str:
        return "Ev(%s hot=%s dir=%s key=%s)" % (self.type, self.hot, self.dir, self.key)


class Screen:
    """One screen of an app. Subclass it and override what you need; `self.app` is the app.

    draw(d)    draw the whole screen from the screen's state, every time it is asked. Change nothing in it.
    event(e)   an input (an Ev): change the state, then self.app.redraw() to be drawn again.
    enter()    once, when the screen opens: set up its state here (not in __init__). Keep it fast: draw cached data
               first and defer network sync or heavy scans with self.app.after_frame(fn).
    resume()   the screen above it closed and this one shows again.    leave(): it is closing.
    tick()     about once a second while it is on top, if `ticks = True` (a clock; a fetch to wait for).
    Open one with app.push(Cls, *args) (args go to __init__(self, app, *args)); close it with app.pop()."""
    name: str = "screen"          # its name in the log
    ticks: bool = False           # True: tick() is called about once a second while this screen is on top
    moves: bool = False           # True: the finger's "down", "move" and "up" come as events too (a drag); see App.layer
    fingers: bool = False         # True: each finger's "finger_down", "finger_move", "finger_up" come too, two at once (an instrument)
    sync_arrows: bool = False     # the header shows the sync arrows for this app's own sync (App(sync=)): a tap runs it
    app: "App"

    def __init__(self, app: "App") -> None:
        self.app = app

    def enter(self) -> None: pass
    def resume(self) -> None: pass
    def leave(self) -> None: pass
    def tick(self) -> None: pass
    def draw(self, d: "Draw") -> None: pass
    def event(self, e: Ev) -> None: pass


class Draw:
    """What one frame shows: a screen's draw(d) calls these, top to bottom, later calls over earlier ones.

    Units: the screen is DW = 758 wide and DH = 1024 high whatever the panel; (0, 0) is its top left, y grows down.
    A header (d.header) takes the top HEADER_H = 88; keep MARGIN = 30 clear at the sides.
    Greys (every `g`): BLACK 0, DARK 0x44, GRAY 0x88, LIGHT 0xC4, PALE 0xE8, WHITE 255, or any number 0–255 (the panel
    shows 16 of them; e-ink: no colour).
    Fonts (every `f`): SANS, SEMI (semibold), BOLD, MONO, MONO_BOLD, SANS_I (italic), SERIF, SERIF_I, SERIF_B. Sizes
    (`pt`) are points: 9–11 small print, 12–14 body, 18–28 headings, 40–70 a big number.
    Touch: a button or a hot area has an integer id of yours (1, 2, 3…; below 9000); a tap on it comes to the screen's
    event as e.hot == id. A press shows by itself as the area's own shape inverted.
    Nothing is on the panel until draw() returns: there is no animation, and drawing takes no time to speak of, but
    send shapes, never pixels (a few thousand ops a frame at most)."""
    def __init__(self, app: "App") -> None:
        self.app, self.ops = app, []
        self._when = None

    def when(self, cond: str) -> "_When":
        """Ops drawn only while COND holds where rossini draws them: "empty" (the editor has no text: a placeholder),
        "text" (it has some: a field's ✕ that empties it, kit.clear_x), "kb_on" / "kb_off" (its keyboard is up / down). `with d.when("empty"): d.text(…)`. Rossini decides at each of
        its redraws, so a placeholder goes as soon as a letter is typed, without the app being asked."""
        return _When(self, cond)

    def _op(self, *a: Any) -> None:
        if getattr(self, "_row", None): a = ("R", self._row[0], self._row[1], list(a))
        elif self._when == "L": a = ("L", list(a))
        elif self._when: a = ("if", self._when, list(a))
        line = json.dumps(list(a), ensure_ascii=False, separators=(",", ":"))
        if len(line) > (RICH_LINE_MAX if a[0] == "rich" else LINE_MAX) and a[0] != "polygon":   # (cut the longest string, say so:
            # never a line rossini drops whole. A polygon has no text: rossini takes one of up to 1 MB, PA_LINE_MAX; a
            # rich op's Markdown (an essay, kit.ArticleScreen) as much as that too)
            a = list(a)
            k = max((i for i in range(len(a)) if isinstance(a[i], str)), key=lambda i: len(a[i]), default=None)
            if k is not None:
                log("warning: %s op %d bytes: its text cut" % (a[0], len(line)))
                a[k] = a[k][: max(0, len(a[k]) - (len(line) - LINE_MAX) - 16)] + "…"
                line = json.dumps(a, ensure_ascii=False, separators=(",", ":"))
        self.ops.append(line)

    # ---- shapes (antialiased; g: a grey) ----
    def clear(self, g: int) -> None:
        """The whole screen one grey: the first call of every draw() (d.clear(WHITE))."""
        self._op("clear", g)

    def fill_rect(self, x: float, y: float, w: float, h: float, g: int) -> None:
        """A filled rectangle, sharp corners: top left (x, y), w wide, h high."""
        self._op("fill_rect", x, y, w, h, g)

    def round_rect(self, x: float, y: float, w: float, h: float, r: float, g: int) -> None:
        """A filled rectangle with corners of radius r."""
        self._op("round_rect", x, y, w, h, r, g)

    def round_frame(self, x: float, y: float, w: float, h: float, r: float, t: float, g: int) -> None:
        """A rectangle's outline, t thick, corners of radius r (r 0: square)."""
        self._op("round_frame", x, y, w, h, r, t, g)

    def bubble(self, x: float, y: float, w: float, h: float, r: float = 20) -> None:
        """The chats' dotted bubble for the user's own words (a tail under its right)."""
        self._op("bubble", x, y, w, h, r)

    def line(self, x0: float, y0: float, x1: float, y1: float, t: float, g: int) -> None:
        """A straight line from (x0, y0) to (x1, y1), t thick, round ends."""
        self._op("line", x0, y0, x1, y1, t, g)

    def dashed_line(self, x0: float, y0: float, x1: float, y1: float, t: float, dash: float, g: int) -> None:
        """A dashed line: dashes and gaps `dash` long."""
        if dash <= 0:
            return
        self._op("dashed_line", x0, y0, x1, y1, t, dash, g)

    def disc(self, cx: float, cy: float, r: float, g: int) -> None:
        """A filled circle: centre (cx, cy), radius r."""
        self._op("disc", cx, cy, r, g)

    def ring(self, cx: float, cy: float, r: float, t: float, g: int) -> None:
        """A circle's outline, t thick (r: the middle of the stroke)."""
        self._op("ring", cx, cy, r, t, g)

    def arc(self, cx: float, cy: float, r: float, t: float, a0: float, a1: float, g: int) -> None:
        """A part of a ring from angle a0 to a1, in degrees: 0 is east (right), growing clockwise (90 is down)."""
        self._op("arc", cx, cy, r, t, a0, a1, g)

    def polygon(self, xy: "list[float]", g: int) -> None:
        """A filled polygon: xy = [x0, y0, x1, y1, …], three points or more (a triangle: six numbers). Where it crosses
        itself the overlap is left empty (even-odd). Any number of points (a curve as many short edges)."""
        self._op("polygon", g, [float(v) for v in xy])

    def hline(self, x0: float, x1: float, y: float, t: float, g: int) -> None:
        """A sharp horizontal rule from x0 to x1 at y, t thick (a divider between rows)."""
        self._op("hline", x0, x1, y, t, g)

    def qr(self, x: float, y: float, size: float, text: str, invert: bool = False) -> None:
        """A crisp QR code (with quiet zone) fitted in the square (x, y, size, size). INVERT swaps black/white."""
        self._op("qr", x, y, size, text, 1 if invert else 0)

    # ---- text ----
    def text(self, f: int, pt: float, x: float, y: float, g: int, s: str) -> float:
        """One line of text, its top left at (x, y); returns the x after it. Not wrapped, not fitted: for a line in a
        box use text_box, for a paragraph text_wrap."""
        self._op("text", f, pt, x, y, g, s)
        return x + self.app.text_w(f, pt, s)

    def text_box(self, f: int, pt: float, x: float, y: float, w: float, h: float, align: int, g: int, s: str) -> None:
        """One line of text in the box (x, y, w, h): centred top to bottom, ALIGN LEFT | CENTRE | RIGHT across, cut with
        an ellipsis if it is too long. The usual way to put a label or a number somewhere."""
        self._op("text_box", f, pt, x, y, w, h, align, g, s)

    def text_wrap(self, f: int, pt: float, x: float, y: float, w: float, maxlines: int, lh: float, align: int, g: int, s: str) -> float:
        """A paragraph, word-wrapped to width w from the top (x, y); returns the y just below its last line (put the
        next thing there). maxlines 0: no limit (more are cut with an ellipsis); lh 0: the font's own line height."""
        self._op("text_wrap", f, pt, x, y, w, maxlines, lh, align, g, s)
        n = self.app.text_lines(f, pt, w, s)
        if maxlines and n > maxlines: n = maxlines
        return y + n * (lh if lh > 0 else self.app.line_h(f, pt))

    def rich(self, x: float, y: float, w: float, md: str, pt: float = 11.0, y0: float = 0.0, y1: float = 1e7, style: int = 0) -> float:
        """Markdown as formatted text, w wide, from the top (x, y): headings, **bold**, *italics*, `code` and code
        blocks, lists, quotes, rules; a table as its rows; a link as its words. PT: the body's size. Returns the y
        below it. A model's answer, an article, a help page: text you didn't write goes through this, not text_wrap.
        Y0, Y1: only its lines from Y0 to Y1 down the text, Y0 at y (a text taller than the screen as rows of a
        scroll view: app.rich_cuts() says where it can be cut). STYLE: RICH_SERIF | RICH_JUSTIFY | RICH_TIGHT or
        RICH_LOOSE, + 16 × a bold level (1–4): give the measuring calls (rich_cuts, rich_links…) the same."""
        self._op("rich", x, y, w, pt, y0, y1, md, int(style))
        return y + min(self.app.rich_h(w, md, pt, style), y1) - y0

    def glyph(self, name: str, cx: float, cy: float, s: float, g: int = BLACK) -> None:
        """One of the system's glyphs, S across, centred at (CX, CY): "speaking_head" (read aloud: the Agent's and
        the Reader's), "agent", "bot_head", "paper", "kindle", "chat", "bubble"."""
        self._op("glyph", name, cx, cy, s, g)

    # ---- chrome and widgets ----
    def header(self, title: str, right_label: "str | None" = None, right_hot: int = 0) -> None:
        """The top bar every screen has (HEADER_H high): Back at its left (✕ on the app's first screen, ‹ on the ones
        after it; its tap is e.hot == HOT_BACK), the title, the status icons at the right. RIGHT_LABEL: one text button
        at the right ("Done", "Save"), its tap e.hot == RIGHT_HOT."""
        self._op("header", title, right_label, right_hot)

    def header_n(self, title: str, buttons: "list[tuple[str, int]]") -> None:
        """The header with several buttons: [(label, hot), …], the first at the right edge ("+", "…", "trash" and
        "localsend" are round icon buttons)."""
        self._op("header_n", title, [[l, h] for l, h in buttons])

    def button(self, id: int, x: float, y: float, w: float, h: float, label: str, primary: bool | int = 0) -> None:
        """A button with its touch area: an outlined rounded box with LABEL in it (h about 84), black with white text
        if PRIMARY. A tap on it is e.hot == id."""
        self._op("button", id, x, y, w, h, label, 1 if primary else 0)

    def small_button(self, id: int, x: float, y: float, w: float, h: float, label: str, primary: bool | int = 0) -> None:
        """A smaller button (h about 56–64, smaller text): for a row of several, or one in a corner."""
        self._op("small_button", id, x, y, w, h, label, 1 if primary else 0)

    def header_end(self, label: str = "End") -> None:
        """The next header() has ‹ LABEL in a bold pill in its ‹'s place (a call's ‹ End: it hangs up), its title after it."""
        self._op("header_end", label)

    def vglyph(self, x: float, y: float, rows: int = 3, cols: int = 0) -> None:
        """The voice's glyph (dictation's, a call's, and a recording's: a waveform of dots), its box at X, Y, ROWS rows
        of dots above and below its middle line, COLS columns from the left (0: all 52, 624 wide; 12 units each). In a
        call or recording asked for with wave=True it moves with the voice by itself: the A2 frames are drawn by rossini."""
        self._op("vglyph", x, y, rows, cols)

    def end_pill(self, id: int, x: float, y: float, h: float, label: str) -> None:
        """What ends a recording or a call ("‹ Stop", "‹ End"): ‹ and LABEL in bold in an outlined pill, its left edge
        at X, H high, as wide as LABEL needs (rossini's end_pill: Voice mode's ‹ End is the same). A tap is e.hot == id."""
        self._op("end_pill", id, x, y, h, label)

    def segmented_pill(self, hot0: int, x: float, y: float, w: float, h: float, labels: "list[str]", sel: int) -> None:
        """One choice of a few, as a pill of segments: segment i's tap is e.hot == hot0 + i; SEL is the one chosen."""
        self._op("segmented_pill", hot0, x, y, w, h, list(labels), sel)

    def pager(self, y: float, page: int, npages: int) -> None:
        """Page dots (or "2 / 15") in a band 64 high at y; taps on its halves are HOT_PREV / HOT_NEXT (slate.pager_event)."""
        self._op("pager", y, page, npages)

    def progress_bar(self, x: float, y: float, w: float, h: float, frac: float) -> None:
        """A bar filled to FRAC (0–1)."""
        self._op("progress_bar", x, y, w, h, frac)

    def backdrop(self) -> None:
        """The screen the app came over (pushed over another app), blurred and washed, as the whole screen (white if
        none): draw a sheet on it, so the edges show what was in front. app.backdrop() takes the app's own screen."""
        self._op("backdrop")

    def ptransport(self, cy: float, playing: bool, prev: int, back: int, play: int, fwd: int, next: int, back_s: int = 15, fwd_s: int = 15,
                   next_g: int = LIGHT) -> None:
        """The audio players' big row centred on CY: ⏮ BACK_S ⏯ FWD_S ⏭ (their glyphs, their hot shapes: the five ids)."""
        self._op("ptransport", cy, 1 if playing else 0, next_g, prev, back, play, fwd, next, back_s, fwd_s)

    def ptransport_small(self, x0: float, x1: float, cy: float, playing: bool, back: int, play: int, fwd: int, back_s: int = 15,
                         fwd_s: int = 15) -> None:
        """The players' small row: BACK_S ⏯ FWD_S in thirds of X0…X1, centred on CY (their hot shapes: the three ids)."""
        self._op("ptransport_small", x0, x1, cy, 1 if playing else 0, back, play, fwd, back_s, fwd_s)

    def pspeed(self, x: float, ry: float, rate_ix: int, hot_slower: int, hot_faster: int) -> None:
        """The players' speed pill (− 1.2× +) from X, centred on RY; RATE_IX into PLAYER_RATES."""
        self._op("pspeed", x, ry, rate_ix, hot_slower, hot_faster)

    def switch_pill(self, x: float, y: float, on: bool | int, g: int = BLACK) -> None:
        """An on/off switch (112 × 60), the knob at the right when ON. Draws no touch area: add d.hot_plain over its row."""
        self._op("switch_pill", x, y, 1 if on else 0, g)

    def app_head(self, hot_open: int) -> None:
        """The top row of the app's page in Apps (its tile, its name and line, a small Open button with touch id
        HOT_OPEN), for an app whose settings page is a screen of its own (app.json "settings"): the rows go from
        PAGE_TOP down. Open: app.open_home()."""
        self._op("app_head", hot_open)

    def status_slot(self, x: float, y: float, w: float = STATUS_W, h: float = 64) -> None:
        """The status icons (Wi-Fi, Bluetooth, battery, light) for a screen with no header; a tap → app.status_open()."""
        self._op("status_slot", x, y, w, h)

    def hot(self, id: int, x: float, y: float, w: float, h: float, radius: float = 0) -> None:
        """A touch area over something you drew yourself: a tap in (x, y, w, h) is e.hot == id, and a press inverts that
        rectangle with corners RADIUS, so make it exactly the drawn thing's box (a disc of radius r: w = h = 2r,
        radius = r). d.button and d.small_button make their own. Not inside `with d.row()` (a scroll list's row):
        there only hot_plain is a touch area."""
        self._op("hot", id, x, y, w, h, radius)

    def hot_plain(self, id: int, x: float, y: float, w: float, h: float) -> None:
        """A touch area with no press highlight (a whole row; a large area of the screen)."""
        self._op("hot_plain", id, x, y, w, h)

    def hot_shape(self, id: int, x: float, y: float, w: float, h: float, sx: float, sy: float, sw: float, sh: float, r: float) -> None:
        """A touch area (x, y, w, h) bigger than the thing drawn: the press inverts only the shape (sx, sy, sw, sh), radius r."""
        self._op("hot_shape", id, x, y, w, h, sx, sy, sw, sh, r)

    def footer_note(self, s: str) -> None:
        """A small grey line centred at the foot of the screen."""
        self._op("footer_note", s)

    def clip(self, x: float, y: float, w: float, h: float) -> "_Clip":
        """`with d.clip(x, y, w, h):` what's drawn inside is cut to that box (ui.h's set_clip)."""
        return _Clip(self, (x, y, w, h))

    def tint(self, r: int, g: int, b: int) -> "_Tint":
        """`with d.tint(r, g, b):` tint subsequent drawing toward (r, g, b) on color panels (no-op on monochrome)."""
        return _Tint(self, (int(r), int(g), int(b)))

    def image(self, path: str, x: float, y: float, w: float, h: float, mode: int = 0, missing: "str | None" = None, turn: int = 0) -> None:
        """A picture file (JPEG, PNG…) fitted into the box, keeping its shape: rossini decodes, scales and dithers it,
        and keeps it decoded (by path, size and mtime) for the next draw. mode 0: centred in the box; 1: centred on the
        panel (full screen). No picture there, or unreadable: a pale box with MISSING in it ("" an empty box, None
        nothing). TURN: drawn turned 90, 180 or 270 degrees clockwise (180: upside down). PATH is a whole path: a file
        the app made or fetched (in app.data), or one it was built with (os.path.join(app.folder, "assets", …))."""
        self._op("image", path, x, y, w, h, mode, missing, int(turn))

    def text_tabs(self, hot0: int, labels: "list[str]", sel: int) -> float:
        """Tabs under the header as words (the selected one bold, underlined); tab i's hot is hot0 + i. Returns where
        the row is free again (x), as ui.c's text_tabs."""
        self._op("T_tabs", hot0, list(labels), sel)
        x = MARGIN
        for lab in labels: x += self.app.text_w(SEMI, 11, lab) + 34
        return x

    def scroll(self, y: float, h: float, content_h: float, max_off: float, off: float, rule: bool | int, stops: "list[float]") -> None:
        """A scroll view: the band Y..Y+H, its content CONTENT_H high, at OFF (≤ MAX_OFF), scrolled under the finger by
        rossini in pops from stop to stop (STOPS: where a row's top can sit at the band's top); RULE: a line at the top
        when scrolled. Its rows follow `with d.row(y, h):` in content coordinates (y from the content's top). When it
        comes to rest the screen hears a `scroll` event (e.data["off"]) and draws again. A hot_plain in a row is cut to
        the band (20 units of it at least). kit.ListScreen is this, done: use that for a list."""
        self._op("scroll", y, h, content_h, max_off, off, 1 if rule else 0, [float(v) for v in stops])

    def row(self, y: float, h: float) -> "_Row":
        """`with d.row(y, h):` a row of the scroll view (content coordinates)."""
        return _Row(self, y, h)

    def layer(self) -> "_When":
        """`with d.layer():` the ops of what moves under the finger. Rossini draws them last, over the rest (which it
        keeps), and redraws only them on App.layer(): the box they cover, refreshed in A2."""
        return _When(self, "L")

    def editor(self, id: str, x: float, w: float, pt: float, y: float, bottom: float, bottom_kb: float, kb: bool = True, text: str = "",
               fx: float = 0, fw: float = DW, page_keys: int = 1, plain: int = 0, single: bool | int = 0,
               suggest: bool = True, keys: str = "text") -> None:
        """The system's text editor (its keyboard, autocorrect, selection) in the area x..x+w, y..BOTTOM (..BOTTOM_KB
        while the keyboard is up: slate.KB_TOP - 10). One a screen. ID: a text of your own; a new id opens a fresh
        editor holding TEXT, with the keyboard up if KB. What is typed is not sent letter by letter: it comes with
        every event while the screen shows the editor (e.text, also app.text). SINGLE: a one-line field: Enter comes
        as an "enter" event (e.text with it) for the screen to act on. PT: its font size. PLAIN: typed as is (no
        autocorrect, no capitals). SUGGEST=False: as plain, and no suggestion strip over the keys: the keyboard's top
        is then slate.KB_KEYS (its band from KB_TOP down is the screen's). KEYS="number": a number field: the keyboard
        opens on a ten-key pad (digits, − / , . and ABC for the letters), with no strip (an answer, an amount)."""
        number = keys == "number"
        self._op("editor", id, x, w, pt, y, bottom, bottom_kb, 1 if kb else 0, text, fx, fw, page_keys, plain, 1 if single else 0,
                 0 if number or not suggest else 1, 1 if number else 0)


class _Row:
    def __init__(self, d, y, h): self.d, self.yh = d, (y, h)
    def __enter__(self): self.prev, self.d._row = getattr(self.d, "_row", None), self.yh
    def __exit__(self, *a): self.d._row = self.prev


class _Clip:
    def __init__(self, d, r): self.d, self.r = d, r
    def __enter__(self): self.d._op("clip", *self.r)
    def __exit__(self, *a): self.d._op("unclip")


class _Tint:
    def __init__(self, d, rgb): self.d, self.rgb = d, rgb
    def __enter__(self): self.d._op("tint", *self.rgb)
    def __exit__(self, *a): self.d._op("untint")


class _When:
    def __init__(self, d, cond): self.d, self.cond = d, cond
    def __enter__(self): self.prev, self.d._when = self.d._when, self.cond
    def __exit__(self, *a): self.d._when = self.prev


class Response:
    """What app.https() brings: ok (a 2xx answer, whole), status, type (its Content-Type), url (after redirects), data
    (the body's bytes; b"" when it was saved to a file: path), text, json(), error (why it isn't ok)."""
    def __init__(self, url, path=None):
        self.ok, self.status, self.type, self.url, self.path, self.data, self.error = False, 0, "", url, path, b"", ""
        self.refused = False   # (a login the server refused before: not sent)
        self.headers = {}      # (those asked for with want=, lower-cased names)

    @property
    def text(self): return self.data.decode("utf-8", "replace")

    def json(self):
        if self.data:
            return json.loads(self.data)
        if self.path:
            with open(self.path, "rb") as f:
                return json.loads(f.read())
        return None

    def __repr__(self): return "<Response %s %s>" % (self.status or self.error, self.url)


class WebSocket:
    """app.websocket(url, on_message, on_close=None, on_open=None): a ws:// or wss:// connection rossini keeps for the
    app (`rossini ws-relay`, as nobody). send(text); close(). Callbacks come on the app's loop."""
    def __init__(self, app, id, on_message, on_close, on_open):
        self.app, self.id, self.on_message, self.on_close, self.on_open = app, id, on_message, on_close, on_open
        self.open, self.closed, self.why = False, False, ""

    def send(self, text):
        if not self.closed: self.app._send({"c": "ws_send", "id": self.id, "text": str(text)})

    def close(self):
        if not self.closed:
            self.closed = True
            self.app._send({"c": "ws_close", "id": self.id})
            self.app._ws.pop(self.id, None)


class App:
    """The app: its screens' stack, the loop, the questions to rossini, the AI. One per process (main.py's `app`)."""

    def __init__(self, id, root, sleep=None, sleep_sync=None, sync=None, inbox=None):
        """ROOT: the first screen's class. SLEEP: a Screen class drawn as the Kindle's sleep screen when Screensaver has
        this app chosen (drawn once, no touch; `app.sleeping` is True). SLEEP_SYNC(app, done): at the sleep's wakes
        (4 a day, Wi-Fi up), fetch what the face shows (app.https…), then done(ok); the face is drawn after it.
        SYNC(app, done): the app's own sync with wherever its data lives (the To-do's CalDAV server, any provider), run by
        app.run_sync() while it's open and by the system with no screen (the sleep's wakes, Calendar's sync arrows);
        done(result): True worked, False failed, None not set up. INBOX(app): file what the system handed the app
        (app.inbox_items(): a player's bookmark, a screenshot…), as it starts and whenever more comes."""
        self.id, self.root = id, root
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
        touch it answers (rossini measures the lag from it). A frame asked for meanwhile replaces it.
        WAIT False: for what moves by itself for minutes (a meter of the voice while it records), not under a finger:
        rossini doesn't wait for the frame's ink (0.16 s, every input held meanwhile), and a frame that comes while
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

    def update(self, x, y, w, h, wf="GC16", flash=False):
        """Refresh that part of the panel (design units), after the ink before it is done: wf "GC16" (clean),
        "GL16", "DU", "A2"; flash: through black. With redraw(RD_QUIET) for what was drawn without a refresh."""
        self._after.append({"c": "update", "rect": [x, y, w, h], "wf": wf, "flash": 1 if flash else 0})   # (after the frame)

    # ---- measuring, by rossini's fonts (cached: a text measures the same every time) ----
    def _ask(self, fn, args):
        self._qid += 1
        q = self._qid
        self._send({"q": q, "fn": fn, "a": args})
        waited = 0.0
        while True:
            t = time.monotonic()
            d = self._read(2.0, pending=False)   # (skip _pending: popping and re-appending queued lines spins the loop
            # forever whenever a second question runs while an event is already buffered)
            if d is None: raise SystemExit("rossini went away")
            if d.get("r") == q: return d.get("v")
            if d: self._pending.append(d)
            elif time.monotonic() - t >= 1.9:   # (no reply for 2 s: retry so a lost question cannot hang the app)
                waited += 2.0
                if waited >= 10: raise RuntimeError("rossini didn't answer %s in 10 s" % fn)
                log("no answer to %s (q %d) in %.0f s: asked again" % (fn, q, waited))
                self._send({"q": q, "fn": fn, "a": args})

    def _cached(self, fn, args):
        out, need = [None] * len(args), []
        for i, a in enumerate(args):
            k = (fn,) + tuple(a)
            if k in self._cache: out[i] = self._cache[k]
            else: need.append(i)
        for k in range(0, len(need), 40):   # (40 a question: rossini's tokens per line)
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
        hold its tile): True or False as the user left it, DEFAULT (the manifest's "on" is rossini's) if never touched.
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

    def piggyback(self) -> bool:
        """A phone's page is linked (Settings › Piggyback: the Kindle on its own network, the phone's mobile data
        carrying its requests): transcribe() works through it though wifi() says there is no internet. Nothing else
        does yet (no https, no AI answer): ask this only where the words of a recording are what is wanted."""
        return bool(self._ask("piggyback", [[]])[0])

    def wifi_off_say(self, otherwise): return self._ask("wifi_off_say", [[otherwise]])[0]

    def image_shrink(self, src: str, dst: str, w: int, h: int, done: "Callable[[Shrunk | None, str], None]", quality: int = 80) -> int:
        """A picture file made ours: SRC (a download: whatever a server sent; JPEG, PNG or GIF) is decoded in a process
        that can reach nothing else, made grey, shrunk to fit W x H PIXELS (never enlarged; see-through parts on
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
        card pops up over the screen ("<the app's name> wants pictures · this Kindle is CyberSlate-XXXX"), the user sends
        from their device and accepts each send on the Kindle. KINDS: what to take, any of "book" (epub, mobi, azw3,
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
        """List DRM-free source books (.epub, .txt, .md) in the Kindle's books and documents folders (first-party apps only;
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
        an all-day event's are local midnights, its end exclusive. Parsed by rossini (ical.c): 0.06 s for 0.9 MB."""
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
        """Run the app's sync now (one at a time: asked while one runs, it runs again after). rossini hears it's busy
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
        """Tell rossini how the app's sync stands (its arrows): busy; RESULT 1 worked, 0 failed, -1 something waits to
        be sent, 2 not set up (None: unchanged)."""
        m = {"c": "sync_state", "busy": 1 if busy else 0}
        if result is not None: m["result"] = result
        self._send(m)

    # ---- secrets: a login rossini keeps for the app (root's) and puts on its web requests; never read back ----
    def secret_set(self, name, machine, login, password=None):
        """Keep a login as NAME, for MACHINE (the host it may go to) only; PASSWORD None: the one kept stays. MACHINE "":
        removed. app.https(…, auth=NAME) sends it."""
        m = {"c": "secret_set", "name": name, "machine": machine, "login": login}
        if password is not None: m["password"] = password
        self._send(m)

    def secret_url_set(self, name, url):
        """Keep an address that is itself a secret (a calendar's private link) as NAME; "" removes it.
        app.https(None, done, secret_url=NAME) fetches it; secret_info(NAME)["url_host"] is all the app sees of it."""
        self._send({"c": "secret_url_set", "name": name, "url": url})

    def websocket(self, url, on_message, on_close=None, on_open=None):
        """A WebSocket (ws:// or wss://, e.g. a nostr relay): on_message(text) for each message, on_close(why) once at
        its end, on_open() when connected. The app stays up while one is open (closed with the app's last screen)."""
        self._jid += 1
        w = WebSocket(self, self._jid, on_message, on_close, on_open)
        self._ws[w.id] = w
        self._send({"c": "ws_open", "id": w.id, "url": url})
        return w

    def vault(self, cmd: str, args: "dict[str, Any] | None" = None,
              cb: "Callable[[bool, dict[str, Any]], None] | None" = None) -> int:
        """Call the isolated `cyberslate-vault` helper as role `app` (core apps with `"vault": 1` only).
        CB(ok, data) runs on the app's loop with the unwrapped result dict (when ok) or error dict."""
        self._jid += 1
        j = self._jid
        if cb:
            self._vault[j] = cb
        self._send({"c": "vault", "id": j, "cmd": cmd, "args": args or {}})
        return j

    def secure(self, action: str, args: "dict[str, Any] | None" = None,
               cb: "Callable[[bool, dict[str, Any]], None] | None" = None) -> int:
        """Open a `.secure` trusted C screen (`unlock`, `init`, `restore`, `change_passphrase`,
        `backup_words`, `pay`, `pay_amount`, `pending_qr`, `add_mint`, `remove_mint`, `restore_mints`,
        `wipe`, `seeds_gen`, `seeds_show`). Core apps with `"vault": 1` only. CB(ok, data) runs on close."""
        self._jid += 1
        j = self._jid
        if cb:
            self._secure[j] = cb
        self._send({"c": "secure", "id": j, "action": action, "args": args or {}})
        return j

    def cashu_rx_start(self, mint: str, amount: int, pubkey: str, creq: str = "", port: int = 80,
                       ap: bool = True, on_event: "Callable[[dict[str, Any]], None] | None" = None) -> None:
        """Start the `nobody` Cashu offline receive HTTP server (and optionally the Kindle's local Wi-Fi AP)."""
        self._cashu_rx = on_event
        self._send({"c": "cashu_rx_start", "mint": mint, "amount": int(amount), "pubkey": pubkey,
                    "creq": creq, "port": int(port), "ap": 1 if ap else 0})

    def cashu_rx_stop(self) -> None:
        """Stop the Cashu offline receive server and local Wi-Fi AP."""
        self._cashu_rx = None
        self._send({"c": "cashu_rx_stop"})

    def seeds_watch_start(self, port: int = 8081,
                          on_event: "Callable[[dict[str, Any]], None] | None" = None) -> None:
        """Start the `nobody` LAN watch-only xpub upload page (`rossini seeds-serve`)."""
        self._seeds_watch = on_event
        self._send({"c": "seeds_watch_start", "port": int(port)})

    def seeds_watch_stop(self) -> None:
        """Stop the watch-only xpub upload server."""
        self._seeds_watch = None
        self._send({"c": "seeds_watch_stop"})

    def keep_awake(self) -> None:
        """Reset powerd's idle sleep timer while this visible screen is waiting (e.g. QR payment / receive)."""
        self._send({"c": "keep_awake"})

    def inbox_items(self):
        """What the system handed the app (pyapp.c's pyapp_inbox), oldest first: [(path, item dict)]. File each, then
        os.unlink(path). Files sent with one (a picture) are beside it in the same folder (inbox_dir())."""
        d, out = self.inbox_dir(), []
        try: names = sorted(n for n in os.listdir(d) if n.endswith(".json"))
        except OSError: return out
        for n in names:
            p = os.path.join(d, n)
            try:
                with open(p, encoding="utf-8") as f:
                    out.append((p, json.load(f)))
            except (OSError, ValueError): log("inbox: %s unreadable, left" % n)
        return out

    def inbox_dir(self): return os.path.join(self.data, "inbox")

    def secret_env(self, file, name):
        """A URL (NAME ending in _URL) from a system key file the app's row grants it (pyapp.c's .keys), "" if none:
        where its keys go. Never a key: app.https(…, auth="keys") sends that, as rossini reads it."""
        return self._ask("secret_env", [[file, name]])[0]

    def secret_info(self, name):
        """{"machine", "login", "password": 1 if one is kept} (never the password)."""
        return self._ask("secret_info", [[name]])[0]
    def set_screensaver(self, mode, picture=None):
        """The sleep screen's mode ("photo", "today", an app's id…). PICTURE: a file in app.data, copied by rossini as
        the Photo mode's picture (the app can't write the system's own files)."""
        self._send({"c": "screensaver", "mode": mode, "picture": picture} if picture else {"c": "screensaver", "mode": mode})

    def preload(self, items):
        """Pictures to decode ahead, [(path, x, y, w, h), …] as they'll be drawn (at most 64): rossini decodes them while
        idle, and keeps what it decoded for the app's next opens too."""
        if items: self._send({"c": "preload", "items": [[p, x, y, w, h] for p, x, y, w, h in items[:64]]})

    def idle_for(self) -> float:
        """Seconds since the last touch, key or typed word. A screen that changes by itself (pictures, a list that
        came) waits until this is a second or two, so what's under the finger doesn't move as it taps."""
        return time.monotonic() - self._input_at

    def logm(self, msg):
        """A line in rossini's own log (logs/cyberslate.txt, "pyapp ID: …") as well as the app's."""
        self._send({"c": "log", "m": msg})

    def llm(self, system, user, done, stream=None):
        """One question to the Studio's model, one answer: DONE(ok, text) is called later, on this app's loop (ok False:
        text says why). STREAM: a file in the app's data folder the reply is written into while it comes (to show
        progress). Returns a job for cancel(). It is llm_turn() with one message (agentkit.run_turn is a whole chat)."""
        got: list[str] = []
        if stream:
            try: open(stream, "w").close()
            except OSError: stream = None

        def on(what, v):
            if what == "text":
                got.append(v or "")
                if stream:
                    try:
                        with open(stream, "a", encoding="utf-8") as f: f.write(v or "")
                    except OSError: pass
            elif what == "done": done(True, "".join(got).strip())
            elif what == "err": done(False, str(v or "the model didn't answer"))
            elif what == "stopped": done(False, "cancelled")
        return self.llm_turn({"model": "", "system": system, "messages": [{"role": "user", "content": user}], "effort": "high", "think": False}, on)

    def app_check(self, app_id: str, done: "Callable[[CheckResult], None]", taps: "list[tuple[float, float]] | None" = None) -> int:
        """(The app that writes apps only: app.json "builder".) Start the vibe-coded app APP_ID once with no screen, as
        opening it would, to see that it draws: DONE(result) comes later, on this app's loop. TAPS (eight at most,
        screen units) are then tapped in turn, as a finger would, and what each did is in result["taps"]. If it
        offers a sleep face, that is drawn once too (result["sleep"]). Each frame is also kept as a picture
        (FrameSummary "png": a file in this app's `data`/.checks/, replaced by the next check).
        The checked app runs on an empty data folder of the check's own, never its real one: what it shows goes to a
        model, and the taps press its buttons. Nothing it asks for besides drawing is done (no web, no AI, no toast)."""
        self._jid += 1
        j = self._jid

        def got(ok: bool, out: str) -> None:
            r: Any = None
            for line in reversed((out or "").strip().splitlines()):   # (the program's one line of JSON, its last)
                if line.startswith("{"):
                    try: r = json.loads(line)
                    except ValueError: pass
                    break
            if not isinstance(r, dict): r = {"ok": 0, "error": "The check couldn't be run (%s)" % ((out or "no answer").strip()[-200:]), "where": "", "log": ""}
            done(r)
        self._jobs[j] = got
        self._busy += 1
        self._send({"c": "app_check", "id": j, "app": app_id, "taps": [[round(x), round(y)] for x, y in (taps or [])][:8]})
        return j

    def open_app(self, app_id: str) -> None:
        """(The app that writes apps only.) Open the vibe-coded app APP_ID, as a tap on its tile would."""
        self._send({"c": "open_app", "app": app_id})

    def open_book(self, file: str = "", title: str = "", quote: str = "", chapter: str = "") -> None:
        """(Core apps only.) Open a DRM-free EPUB/ebook from the Kindle library in Read Along, jumping straight to
        QUOTE (or CHAPTER title fallback) while preserving the user's prior spot in Back to N%."""
        self._send({"c": "open_book", "file": file, "title": title, "quote": quote, "chapter": chapter})

    def open_providers(self) -> None:
        """(Core apps only.) Open Settings › Providers so the user can enter or LocalSend an API key."""
        self._send({"c": "open_providers"})

    def add_audiobook(self, file: str, name: str) -> str:
        """Hand an audio file the app made to Audiobooks, as a book of its own: FILE, a bare name at the top of the
        app's data folder (an .m4a, .m4b, .mp3 or .mp4), is moved to AUDIOBOOKS/<the app's name>/NAME/NAME.ext (no app
        can write there itself) and the library looks again. Its title, author, cover and chapters are the file's own
        tags (an M4A's ©nam, ©ART, covr, chpl: YouTube's m4a.py writes them). Returns the book's file's path, or ""
        (not an audio file there, or it couldn't be moved: the app's log says why). The file is gone from the data
        folder once it worked; the book is the user's from then on (removed in Audiobooks)."""
        return str(self._ask("add_audiobook", [[file, name]])[0] or "")

    def app_free(self, app_id: str) -> bool:
        """True if a new vibe-coded app may take this id: a lowercase word no app has and no folder of the slate's."""
        return bool(self._ask("app_free", [[app_id]])[0])

    def llm_turn(self, req: TurnRequest, on: TurnHandler) -> int:
        """One request to a model, streamed: returns a job at once (cancel(job) stops it). agentkit.run_turn is the
        whole conversation on top of this (the tool loop, the chat's file); this is one request.
        REQ: {"model": an id from models() ("": the endpoint's default), "system": text, "messages": [...], "tools":
        [{"name", "description", "input_schema"}], "effort": "none|low|medium|high|xhigh|max", "max_tokens": n,
        "think": True (its thinking, summarised, as "think" events), "cache": True}. The messages are in one shape
        for every model, Anthropic's: {"role": "user"|"assistant", "content": text or a list of blocks
        ({"type": "text", "text"}, {"type": "tool_use", "id", "name", "input"}, {"type": "tool_result",
        "tool_use_id", "content"})}. Send a conversation back as it was, appended to and never rewritten: a model's
        thinking blocks are valid only while everything before them is unchanged.
        ON(what, v), on this app's loop: "text" (a piece of the answer), "think" (a piece of its thinking), "status"
        (percent of a long prompt read), "tool" ({"id", "name", "input"}: it asks for a tool), "usage" ({"in", "out",
        "cached", "context"} tokens), "message" (the whole answer, {"role": "assistant", "content": [...]}: append
        it to the conversation as it is), then one of "done" (why it ended: "end_turn", "tool_use": answer with
        tool_result blocks and ask again, "max_tokens", "refusal"), "err" (a sentence), "stopped" (cancelled).
        The keys are rossini's: the app never sees them. The app stays up, and the Kindle awake, while one runs."""
        self._jid += 1
        j = self._jid
        jd = os.path.join(self.data, ".jobs")
        os.makedirs(jd, exist_ok=True)
        path = os.path.join(jd, "%d.turn.json" % j)
        with open(path, "w", encoding="utf-8") as f: json.dump(req, f, ensure_ascii=False)
        self._turns[j] = on
        self._busy += 1
        self._send({"c": "llm_turn", "id": j, "req": path})
        log("turn %d: asked (%s, %d messages, %d tools)" % (j, req.get("model") or "the default model", len(req.get("messages", [])),
                                                             len(req.get("tools") or [])))
        return j

    def models(self, done: Callable[[list[Model]], None]) -> None:
        """The models llm_turn can ask: DONE([{"id", "name", "context" (tokens; 0: not said), "efforts" (a list; []: it
        doesn't think; None: not said), "default_effort", "provider": "claude"|"endpoint"}]), from rossini's kept
        list (asked for again from the server at most every ten minutes: the next call has it)."""
        self._jid += 1
        self._models[self._jid] = done
        self._send({"c": "models", "id": self._jid})

    # ---- the web (rossini's TLS: the app's Python has sockets but no ssl) ----
    def https(self, url, done, method="GET", headers=None, body=None, save=None, timeout=30, max_bytes=16 << 20, auth=None, want=None,
              secret_url=None, key_in=None, public=False):
        """Fetch URL (https:// or http://) without blocking: DONE(resp) comes later, on this app's loop, with a
        Response (resp.ok: a 2xx answer came whole; resp.status, resp.type, resp.data (bytes), resp.text, resp.json(),
        resp.error: why not). HEADERS: {name: value}; BODY: str, bytes or a dict/list (sent as JSON); SAVE: a path in
        the app's data folder the answer is put in (whole, or not at all) instead of resp.data, for big ones.
        Redirects are followed. rossini runs it as nobody, at most TIMEOUT seconds; cancel(job) stops it. AUTH: the
        name of a login kept by secret_set, sent (Basic) to its machine only; one the server refused (401) isn't sent
        again until it's set anew (resp.refused). WANT: the response's headers to bring (["ETag"]: resp.headers["etag"]).
        SECRET_URL: fetch the address kept by secret_url_set under that name (URL None). AUTH "keys": the system key
        this app is granted, as Bearer; with KEY_IN "body", put where BODY says {{KEY}} instead (a service that takes
        its key in the body), and only to the grant's hosts. AUTH "search": the system's web search key, to the search
        service alone (web.py's search uses it; every app may). PUBLIC: for an address a model chose (or a page chose
        for it): https only, and only the public internet is reached, at every redirect: never this Kindle or a
        machine of the home network ("Not a public address…" is the error)."""
        self._jid += 1
        j = self._jid
        jd = os.path.join(self.data, ".jobs")
        os.makedirs(jd, exist_ok=True)
        req = {"method": method, "url": url, "headers": [[str(k), str(v)] for k, v in (headers or {}).items()],
               "out": save or os.path.join(jd, "%d.body" % j), "max": int(max_bytes), "timeout": int(timeout * 1000)}
        if auth: req["auth"] = auth
        if want: req["want"] = list(want)
        if secret_url: req["secret_url"], req["url"] = secret_url, ""
        if key_in: req["key_in"] = key_in
        if public: req["public"] = 1
        url = url or "(%s)" % secret_url
        if isinstance(body, (dict, list)): body = json.dumps(body)
        if isinstance(body, bytes):
            req["body_file"] = os.path.join(jd, "%d.send" % j)
            with open(req["body_file"], "wb") as f: f.write(body)
        elif body is not None: req["body"] = str(body)
        with open(os.path.join(jd, "%d.json" % j), "w") as f: json.dump(req, f)
        t0 = time.monotonic()

        def got(ok, out):
            r = Response(url, save)
            if ok:
                try: m = json.loads(out)
                except ValueError: m = {}
                r.status, r.type, r.url = m.get("status", 0), m.get("type", ""), m.get("url", url)
                r.refused = bool(m.get("refused"))
                r.headers = m.get("headers") or {}
                r.ok = 200 <= r.status < 300
                if not save:
                    try:
                        with open(req["out"], "rb") as f: r.data = f.read()
                    except OSError: pass
                if not r.ok: r.error = "HTTP %d" % r.status
            else: r.error = out.strip() or "failed"
            for k in ("body_file",) + (() if save else ("out",)):
                try: req.get(k) and os.unlink(req[k])
                except OSError: pass
            log("https %d: %s %s → %s (%d bytes, %.2f s)" % (j, method, url[:120], r.status if ok else r.error,
                                                            len(r.data), time.monotonic() - t0))
            done(r)
        self._jobs[j] = got
        self._busy += 1
        self._send({"c": "https", "id": j, "req": os.path.join(jd, "%d.json" % j)})
        return j

    # ---- sound: the headset's microphone, a file played, a recording's words ----
    def mic(self):
        """The headset's microphone: 0 none to be had (no recorder on this Kindle, or the headset mic is switched off:
        Utilities, hold Bluetooth), 1 no headset connected for calls yet (record() asks the one that is here for
        music), 2 ready."""
        return self._ask("mic", [[]])[0]

    def headsets(self) -> "list[HeadsetInfo]":
        """Connected Bluetooth headsets (up to two simultaneously: slots #1 and #2). Returns a list of HeadsetInfo
        dicts (empty when none are connected). Use slot=1|2 in record() and to="both"|1|2 in play(), speak(), or
        tone_route() to address each headset independently."""
        v = self._ask("headsets", [[]])[0]
        return list(v) if isinstance(v, list) else []

    @staticmethod
    def _route_str(to: "str | int") -> str:
        s = str(to).strip().lower()
        return s if s in ("1", "2", "both") else ""

    def record(self, path: str, on: "Callable[[str, Any], None]", max_s: int = 3600, clean: bool = True, wave: bool = False,
               copy: "str | None" = None, slot: int = 0, stream: bool = False, paused: bool = False,
               offrecord: bool = False) -> None:
        """Record through the Bluetooth headset's microphone into PATH (a 16 kHz mono WAV; in app.data, its folder
        there already). ON(what, value) comes on the app's loop: "rec" (it listens: a beep in the headset said so),
        "done" (written: its seconds), "err" (why not, a sentence to show). WAVE: also "wave", every 0.18 s while it
        listens and the app is in front: a list of 21 numbers 0–99, how loud the voice is now (0: the room's own
        quiet) and then how loud each of its twenty bands is, low to high (200 Hz–6.4 kHz): for a meter that moves
        with the voice (draw it as a layer: App.layer(fn, wait=False)). record_stop() ends it, and "done" follows
        once the file is written (a few seconds for a long one: the noise is cleaned out unless CLEAN is False). Every
        player on the slate lets go of the audio first. One recording at a time on the whole slate. The process stays
        up until it is over (app.busy()), so an app closed meanwhile still gets its file. COPY: a second path (in
        app.data): PATH then gets the voice as heard (levelled, not cleaned: what the transcriber does best with) and
        COPY the same with the noise cleaned out, to listen to; both the same length. SLOT: optional headset slot
        (1 or 2, from app.headsets()) to record from when two headsets are connected; 0 uses the active default.
        STREAM: live-stream speech to ABVStudio's WebSocket transcriber in parallel while writing WAV to disk, emitting
        "partial" (live text) and "final" ("START_MS END_MS TEXT") events; degrades silently offline.
        PAUSED: open SCO warm in a paused state (use record_resume()/record_pause() for instant <50 ms PTT toggling).
        OFFRECORD (with STREAM): the recorder obeys two spoken phrases. "Off the record" said anywhere: from those
        words on nothing is written to PATH or COPY and no "partial" or "final" comes, though it still listens
        (its audio still goes to the transcriber, which is how it hears the way back). ON gets "off"; then "cut" with
        the recording's length in ms now (PATH ends where "off the record" began; the "final" before it has only
        the words said before the phrase). "On the record" said alone after a pause, record_pause() or
        record_on_the_record() ends it: ON gets "on", and the recording goes on from the cut, so the times of later
        words are still positions in PATH. Note the clock time at "off" and at "on" yourself if you show the gap.
        The headset plays three falling notes at "off", three rising at "on", and answers "can you hear me?" aloud.
        With no connection to the transcriber the phrases can't be heard: off stays off until a pause or a tap."""
        if self._rec: on("err", "A recording is on already"); return
        self._rec = on
        self._busy += 1
        m: dict = {"c": "record", "path": path, "max": int(max_s), "clean": 1 if clean else 0, "wave": 1 if wave else 0}
        if copy: m["copy"] = copy
        if stream: m["stream"] = 1
        if paused: m["paused"] = 1
        if offrecord and stream: m["offrecord"] = 1
        if int(slot) in (1, 2): m["slot"] = int(slot)
        self._send(m)

    def record_pause(self) -> None:
        """Pause an active recording while keeping the Bluetooth SCO link warm for instant resume."""
        if self._rec: self._send({"c": "record_pause"})

    def record_resume(self) -> None:
        """Resume a paused recording immediately over the warm SCO link."""
        if self._rec: self._send({"c": "record_resume"})

    def record_on_the_record(self) -> None:
        """Back on the record, by a tap: ends what "off the record" began (record(offrecord=True)); "on" follows."""
        if self._rec: self._send({"c": "record_onrecord"})

    def record_play(self, at_ms: int = 0, end_ms: int = 0) -> None:
        """Play back from AT_MS (stopping at END_MS when > AT_MS) in the active paused recording over the warm SCO link."""
        if not self._rec: return
        msg = {"c": "record_play", "at": max(0, int(at_ms))}
        if end_ms and int(end_ms) > msg["at"]: msg["end"] = int(end_ms)
        self._send(msg)

    def record_play_stop(self) -> None:
        """Stop live SCO playback of the active paused recording."""
        if self._rec: self._send({"c": "record_play_stop"})

    def record_stop(self, discard: bool = False, sent: bool = False):
        """Stop the recording: its "done" follows. DISCARD: nothing is kept. SENT: its words go on to another app that
        listens next (app.hand): the headset hears the "sent" chime in place of the end beeps."""
        if self._rec:
            self._send({"c": "record_stop", "discard": 1} if discard else {"c": "record_stop", "sent": 1} if sent else {"c": "record_stop"})

    def set_capturing(self, on: bool) -> None:
        """Tell the shell whether this screen is actively capturing voice (PTT held or Continuous): while True, a
        power-button tap delivers a generic `stop_capture` event instead of opening Power Shortcuts or sleeping."""
        self._send({"c": "capturing", "on": 1 if on else 0})

    def recording(self): return self._rec is not None

    def play(self, path: str, on: "Callable[[str, Any], None] | None" = None, at: float = 0, rate: float = 1.0,
             keep: bool = False, to: "str | int" = "") -> None:
        """Play PATH (a WAV, an MP3, an M4A… in app.data) through the headphones, from AT ms, at RATE (0.5–4, the pitch
        kept). TO: optional dual-headset target ("both", 1, or 2; "" uses Settings › Bluetooth's current route).
        ON(what, value) comes on the app's loop, shown or not:
          "pos"     ms, once a second while it plays
          "len"     the file's length in ms, as it begins to be heard
          "button"  a headphone button while it plays or is paused (0 Play, 1 Pause, 2 Stop, 3 Next, 4 Previous):
                    the app decides (toggle, skip); only while the Kindle is awake
          "end"     0: played to its end (the next song); 1: something else took the headphones (an audiobook, a
                    call, another app's play()): stop, don't go on
          "wait"    non-fatal status while playback waits on headphones (e.g. "Reconnecting headphones…")
          "err"     why not, a sentence to show ("No headphones connected", "It can't be played")
        play_stop() stops it (ON hears nothing more); play_seek(ms), play_pause(), play_resume(), play_rate(r) steer it.
        One player on the whole slate: another app's play() ends this one ("end" 1).
        Playback always stops when the app closes back to Apps (KEEP is accepted for compatibility and ignored)."""
        self._play = on or (lambda what, v: None)
        self._play_keep = False
        m: dict = {"c": "play", "path": path, "at": int(max(0, at)), "rate": float(rate)}
        rt = self._route_str(to)
        if rt: m["to"] = rt
        self._send(m)

    def speak(self, text: str, on: "Callable[[str, object], None] | None" = None, rate: float = 1.0,
              parts: "list[str] | None" = None, chosen: bool = False, append: bool = False,
              marks: "list[tuple[int, int]] | None" = None, to: "str | int" = "", voice: str = "") -> None:
        """Say TEXT aloud through the Bluetooth headphones in the Kindle's own voice. It works offline: no Wi-Fi, no
        AI, no key. Markdown is read as its words (no asterisks said), a sentence at a time; RATE 0.5–3 × her speed.
        TO: optional dual-headset target ("both", 1, or 2; "" uses Settings › Bluetooth's current route).
        VOICE: optional built-in voice id ("kindle:joanna" or "kindle:salli") when CHOSEN is False.
        It returns at once. ON(what, value) comes later, on the app's loop: "end" (all of it was said, or something
        else took the sound), "wait" (non-fatal headphone status, e.g. "Reconnecting headphones…"), "err" (value: why
        not, a sentence to show: "No headphones connected", "A call is on").
        A new speak() takes the place of what is being said; speak_stop() stops it; speaking() says if it is still
        talking. Only the app in front speaks, it stops when the app closes, and other sound (a podcast, Read Along)
        stops for it. There are no loudspeakers on a Kindle: always show the words too.
        PARTS: sentences (plain text) instead of TEXT, each said as it is, and ON("at", k) as part k begins (to mark
        the sentence being said on the screen). CHOSEN: in the read-aloud voice and speed the user chose (voice():
        the Agent's, the same for every reading app), not Joanna at RATE. APPEND (with PARTS): after what this app is
        saying, numbered on from it, nothing stopped: a reader queues the next page while this one is said, so the
        voice never pauses at a page's end. MARKS: [(part, byte)]: ON("mark", part) once the voice says the word that
        starts at that byte of the part's UTF-8 text (a sentence running on to the next page: turn it there)."""
        self._speak = on or (lambda what, v: None)
        m: dict = {"c": "speak", "text": str(text), "rate": float(rate)}
        if parts is not None: m["parts"] = [str(p) for p in parts]
        if chosen: m["voice"] = "chosen"
        elif voice: m["voice"] = str(voice)
        if append: m["append"] = 1
        if marks: m["marks"] = [[int(k), int(b)] for k, b in marks]
        rt = self._route_str(to)
        if rt: m["to"] = rt
        if self._speak_btn: m["buttons"] = 1
        self._send(m)

    def speak_buttons(self, on: "Callable[[], None] | None") -> None:
        """The headphones' Play/Pause button for this app's reading aloud: ON() at each press, while this app is the
        last to have spoken (no other sound since) and is in front (pause there, and play on at the next press).
        None: the button goes back to the slate (the last played: a podcast, a book)."""
        self._speak_btn = on
        self._send({"c": "speak_buttons", "on": 1 if on else 0})

    def voice(self) -> "tuple[str, str, int, list[float]]":
        """The read-aloud voice the user chose (the Agent's ▾, the same for every app that reads aloud): (its id, its
        name, its speed's step, the speeds there are: [0.6, 0.8, 1.0, …] ×). speak(chosen=True) speaks so."""
        v = self._ask("voice", [[]])[0]
        return (str(v[0]), str(v[1]), int(v[2]), [float(x) for x in v[3]]) if isinstance(v, list) and len(v) == 4 else ("", "", 2, [1.0])

    def voice_rate(self, step: int) -> None:
        """Another read-aloud speed (a step of voice()'s list): kept, for every app and the Agent."""
        self._send({"c": "voice_rate", "i": int(step)})

    def voice_pick(self, on: "Callable[[str], None] | None" = None) -> None:
        """The slate's voice picker (Read Along's) over the app: the voice chosen there is kept (for every app and the
        Agent) and a sample said; ON(its name) then."""
        self._voice = on
        self._send({"c": "voice_pick"})

    def about(self, names: "str | list[str]", voice: bool = False, whole: bool = False) -> "About | None":
        """What a model is told about things the user has: NAMES (one, or up to four) are their folders in the
        Reader's cache (a book, papers, articles, recordings' transcripts), as other apps handed them over. A book comes
        with its tools (the model looks it up: about_tool runs them on About["book"]), or WHOLE: all of it, when it fits
        (About["fits"], ["tokens"]); the others carry their whole text. VOICE: for a spoken conversation.
        A recording whose transcript is still being made answers {"kind": "recording", "wait": why, "running": 0|1}
        instead: ask again later. Only for the app with the root grant `books=1` (Blank Slate); None when it has none
        or NAME is gone."""
        v = self._ask("about", [[[names] if isinstance(names, str) else list(names), 1 if voice else 0, 1 if whole else 0]])[0]
        return v if isinstance(v, dict) else None

    def about_pick(self) -> None:
        """The slate's picker of books, papers, articles and recordings over the app; the one chosen comes back as an
        inbox item {"kind": "open", "add": NAME, "title"} with the app opened at "open" (sessionkit's apply_open)."""
        self._send({"c": "about_pick"})

    def about_tool(self, name: str, tool: str, args: dict[str, Any], done: "Callable[[str, bool], None]") -> int:
        """One of a book's tools (about(NAME)["tools"]: ls, read, grep, search) run on it with ARGS, in a process of
        its own. DONE(text, failed) comes later."""
        self._jid += 1
        j = self._jid
        self._jobs[j] = lambda ok, out: done(out.strip() or ("" if ok else "The book couldn't be read"), not ok)
        self._busy += 1
        self._send({"c": "about_tool", "id": j, "name": str(name), "tool": str(tool), "args": json.dumps(args or {}, ensure_ascii=False)})
        return j

    def about_open(self, name: str, at: "float | None" = None) -> None:
        """The thing itself, NAME, opened: a book or a paper in the Reader over this app, a recording in its player
        (from AT seconds; without: where it was)."""
        m: dict[str, Any] = {"c": "about_open", "name": str(name)}
        if at is not None: m["at"] = float(at)
        self._send(m)

    def chat_about(self, title: str, md: str, key: str = "", url: str = "", author: str = "", start: str = "") -> None:
        """Blank Slate (the voice that knows nothing of the owner) opened over the app on a chat about this text (MD:
        an article, a chapter, a note): TITLE shown under its header, the whole text told to the model. The last chat
        about the same KEY comes back; START ("chat"): a new one about it instead. Its ✕ returns here. Spoken with a
        headset, typed without."""
        name = "chat-about.md"
        with open(os.path.join(self.data, name), "w", encoding="utf-8") as f: f.write(md)
        m: dict = {"c": "chat_about", "file": name, "title": title, "key": key or title, "url": url, "author": author}
        if start in ("chat", "voice"): m["start"] = start
        self._send(m)

    def chat_seeded(self, user: str, answer: str, key: str = "", shown: str = "") -> None:
        """Blank Slate opened over the app on a chat that has begun: USER its first message as the model is sent it
        (SHOWN: what its bubble says instead, when USER carries instructions), ANSWER the reply to it (one the app's
        own run made: agentkit.run_turn), the next question the user's. Nothing is sent until they ask. KEY tags the
        chat so chat_seeded_list(KEY) / chat_resume(KEY) find it again. Only from the app in front."""
        name = "chat-seed.json"
        payload: dict[str, str] = {"user": user, "answer": answer}
        if key: payload["key"] = key
        if shown: payload["shown"] = shown
        with open(os.path.join(self.data, name), "w", encoding="utf-8") as f: json.dump(payload, f, ensure_ascii=False)
        self._send({"c": "chat_seed", "file": name})

    def chat_seeded_count(self, key: str) -> int:
        """How many chats begun with KEY by this app are kept (0 when none, or in a sandboxed check)."""
        if not key: return 0
        return int(self._ask("chat_seeded", [[key]])[0] or 0)

    def chat_seeded_list(self, key: str) -> "list[SeededChat]":
        """The chats begun with KEY by this app, newest first ([] when none, or in a sandboxed check)."""
        if not key: return []
        raw = self._ask("chat_seeded_list", [[key]])[0] or []
        return [{"name": str(r[0]), "when": int(r[1]), "title": str(r[2]), "voice": bool(r[3]), "turns": int(r[4])}
                for r in raw if isinstance(r, list) and len(r) >= 5]

    def chat_resume(self, key: str, name: "str | None" = None) -> None:
        """A chat begun with KEY by this app taken up again (NAME None: the newest; else a "name" of
        chat_seeded_list). Only from the app in front."""
        if not key: return
        m: dict[str, Any] = {"c": "chat_resume", "key": key}
        if name is not None: m["name"] = name
        self._send(m)

    def speak_stop(self) -> None:
        """Stop what speak() is saying (its ON is not called)."""
        if self._speak: self._speak = None; self._send({"c": "speak_stop"})

    def speaking(self) -> bool:
        """True while a speak() text is still being said."""
        return self._speak is not None

    # ---- the instrument: notes made as they play, through the headphones (cyberslate-tone) ----
    # Only the app in front plays (notes sent from behind are dropped); its notes stop when it leaves the front, when a
    # recording starts or another app plays; the first note stops a podcast or a book that was playing. The lag from a
    # call to the ear is Bluetooth's (a fifth of a second or so): an instrument plays on the finger's down, not its up.
    def tone_events(self, on: "Callable[[str, Any], None] | None" = None) -> None:
        """Get the instrument ready now (its sound opened, so the first note isn't late: call it in the screen's
        enter()) and say where its news goes. ON(what, v) comes on the app's loop: "step" (v: the loop's step being
        heard now, 0…: a playhead), "err" (v: why nothing is heard, a sentence to show: "No headphones connected",
        "A recording is on: stop it first", "Another sound took the headphones")."""
        self._tone = on
        self._tone_send("warm")

    def tone_route(self, to: "str | int" = "both") -> None:
        """Route subsequent instrument notes to both headsets ("both"), slot #1 (1), slot #2 (2), or default ("")."""
        self._tone_send("route %s" % (self._route_str(to) or "default"))

    def note_on(self, voice: int, hz: float, vol: float = 0.7, wave: Wave = "sine") -> None:
        """Start a held note: VOICE (0–9, yours to number: a finger, a key) sounds HZ (note_hz("A4") = 440) at VOL
        (0–1) in WAVE (WAVES) until note_off(VOICE). Called again while that voice sounds, it glides there: send each
        finger_move's pitch and loudness and the note bends with the finger. Ten voices at once at most."""
        self._tone_send("on %d %.2f %.3f %s" % (int(voice), float(hz), float(vol), _wave(wave)))

    def note_off(self, voice: int) -> None:
        """Let go of the held note VOICE (it fades out as that sound does)."""
        self._tone_send("off %d" % int(voice))

    def note(self, hz: float, ms: int = 300, vol: float = 0.7, wave: Wave = "pluck", at: int = 0) -> None:
        """A note that plays by itself: HZ at VOL (0–1) in WAVE for MS. AT: ms later than now; notes sent together keep
        their spacing exactly (a chord: the same AT; an arpeggio: AT 0, 120, 240…). Many may sound at once."""
        self._tone_send("note %.2f %.3f %s %d %d" % (float(hz), float(vol), _wave(wave), int(ms), max(0, int(at))))

    def loop(self, steps: "list[list[Note]]", step_ms: int) -> None:
        """Play STEPS round and round, one every STEP_MS (a 16th note at 120 BPM is 125 ms), each step its list of Notes
        ([] a rest; 8 notes a step, 64 steps at most). The beat is kept by the instrument, not by the app's timers.
        Called again while it plays (a step changed, the tempo), the new one takes over at the next step, in time.
        tone_events' ON hears "step" as each is heard. loop_stop() ends it."""
        parts = []
        for notes in list(steps)[:64]:
            parts.append(",".join("%.2f:%.3f:%s:%d" % (float(n["hz"]), float(n["vol"]), _wave(n["wave"]), int(n["ms"]))
                                  for n in list(notes)[:8]))
        self._tone_send("loop %d %d|%s" % (int(step_ms), len(parts), "|".join(parts)))

    def loop_stop(self) -> None:
        """The loop stops (what sounds dies away)."""
        self._tone_send("unloop")

    def hush(self) -> None:
        """Every note and the loop stop."""
        self._tone_send("hush")

    def _tone_send(self, line: str) -> None:
        self._send({"c": "tone", "cmd": line})

    def play_seek(self, ms): self._send({"c": "play_ctl", "op": "seek", "v": int(max(0, ms))})
    def play_pause(self): self._send({"c": "play_ctl", "op": "pause"})
    def play_resume(self): self._send({"c": "play_ctl", "op": "resume"})
    def play_rate(self, r): self._send({"c": "play_ctl", "op": "rate", "v": float(r)})

    # ---- a voice call: Claude through the headset, with this app's instructions (rossini's call.c) ----
    def call(self, instructions, on, first=None, opening=None, model=None, voice=None, speed=None, tools=None, can_end=False,
             wave=False, ptt=False, history=None, long_replies=False):
        """Start a spoken call with Claude through the Bluetooth headset. INSTRUCTIONS: who it is and what the call is
        for (how to talk on a call it knows already). ON(what, v) comes on the app's loop:
          "state" listening | hearing | thinking | speaking    "you" what was heard    "typed" a call_say() turn
          "heard" a held phrase's words (push to talk: kept for call_send)    "unheard" a held phrase with no voice
          "agent" a sentence as it starts to be said           "cut" the user cut in: what was being said stops
          "tool" {"id", "name", "input"}: Claude called one of TOOLS: do it, answer with call_result(id, text)
          "err" a sentence to show    "ending"    "ended" (always the last: the call is over)
        FIRST: the call's first turn, as if the user said it; OPENING: a stage direction instead, not shown ("(The
        interview starts now. Greet them and ask your first question.)"): Claude speaks first; neither: it starts by
        listening. MODEL (a model's id; none: the Studio's default), VOICE (a Studio voice id), SPEED (0.5–2): Voice mode's settings when left out.
        TOOLS: Claude tool definitions [{"name", "description", "input_schema"}]. CAN_END: Claude may hang up itself.
        WAVE: a d.vglyph() on the screen moves with the voice. PTT: push to talk from the start (the voice alone starts
        nothing: call_talk() as a finger goes down, call_pause() as it lifts: its words come as "heard" and are kept,
        call_send() answers them all; "unheard": a phrase with no voice in it).
        HISTORY: optional list of {"role": "user"|"assistant", "content": "..."} dicts to resume a prior conversation.
        LONG_REPLIES: allow fuller spoken/shown answers instead of short phone-call turns.
        One call on the whole slate; only the app in front starts one; the headset's button ends it; it ends when the
        app is closed. Needs Wi-Fi and a headset connected for calls (app.mic())."""
        if self._call: on("err", "A call is on already"); return
        self._call = on
        self._busy += 1
        os.makedirs(os.path.join(self.data, ".jobs"), exist_ok=True)
        req = os.path.join(self.data, ".jobs", "call.json")
        d = {"instructions": instructions, "can_end": 1 if can_end else 0, "wave": 1 if wave else 0,
             "ptt": 1 if ptt else 0, "long_replies": 1 if long_replies else 0}
        if history:
            hp = os.path.join(self.data, ".jobs", "call-hist.jsonl")
            with open(hp, "w") as f:
                for m in history:
                    if not isinstance(m, dict):
                        continue
                    role = m.get("role")
                    if role == "tool" and m.get("tool_call_id"):
                        f.write(json.dumps({"role": "tool", "tool_call_id": str(m["tool_call_id"]), "content": str(m.get("content", ""))}) + "\n")
                    elif role == "assistant" and isinstance(m.get("tool_calls"), list) and m["tool_calls"]:
                        f.write(json.dumps({"role": "assistant", "content": m.get("content"), "tool_calls": m["tool_calls"]}) + "\n")
                    elif role in ("user", "assistant") and m.get("content"):
                        f.write(json.dumps({"role": role, "content": str(m["content"])}) + "\n")
            d["history"] = hp
        for k, v in (("first", first), ("open", opening), ("model", model), ("voice", voice), ("speed", speed), ("tools", tools)):
            if v: d[k] = v
        with open(req, "w") as f: json.dump(d, f)
        self._send({"c": "call", "req": req})

    def call_say(self, text):
        """A typed turn in the call (a button's "(Hint)"): answered aloud as speech is; it cuts in on what is being said."""
        if self._call: self._send({"c": "call_say", "text": text})

    def call_speed(self, f):
        if self._call: self._send({"c": "call_speed", "v": float(f)})

    def call_voice(self, voice_id: str) -> None:
        """Switch the active voice call's Studio TTS voice from the next sentence onward."""
        if self._call and voice_id: self._send({"c": "call_voice", "text": str(voice_id)})

    def call_ptt(self, on: bool) -> None:
        """Push to talk on or off in the call (the voice alone starts nothing while it is on)."""
        if self._call: self._send({"c": "call_ptt", "v": 1 if on else 0})

    def call_continuous(self, on: bool) -> None:
        """Continuous mode on or off in an explicit-send call (enables 3-word barge-in while assistant speaks)."""
        if self._call: self._send({"c": "call_continuous", "v": 1 if on else 0})

    def call_talk(self) -> None:
        """Push to talk: a phrase begins now (an answer being said stops)."""
        if self._call: self._send({"c": "call_talk"})

    def call_cut(self) -> None:
        """Stop an active reply cleanly back to listening without opening the microphone."""
        if self._call: self._send({"c": "call_cut"})

    def call_pause(self) -> None:
        """… and ends: its words come back as "heard" and are kept, not answered."""
        if self._call: self._send({"c": "call_pause"})

    def call_send(self) -> None:
        """… everything kept (and a phrase being heard) answered, as one turn."""
        if self._call: self._send({"c": "call_send"})

    def call_retry(self) -> None:
        """Retry transcribing any locally saved audio chunks immediately (after Wi-Fi returns)."""
        if self._call: self._send({"c": "call_retry"})

    def call_play_wav(self, path: str) -> None:
        """Play a saved 16 kHz mono WAV under app.data over the active call's SCO link (emits wav_done)."""
        if self._call and path: self._send({"c": "call_play_wav", "path": path})

    def call_play_wav_stop(self) -> None:
        """Stop saved-audio WAV playback over the active call's SCO link."""
        if self._call: self._send({"c": "call_play_wav_stop"})

    def call_context(self, text: str) -> None:
        """Send a silent UI context note (e.g. a visual was hidden) folded into the next user turn."""
        if self._call and text: self._send({"c": "call_context", "text": str(text)})

    def call_reset(self, instructions: str = "") -> None:
        """Reset conversation history in-session without closing the warm Bluetooth SCO link."""
        if not self._call: return
        p = ""
        if instructions:
            os.makedirs(os.path.join(self.data, ".jobs"), exist_ok=True)
            p = os.path.join(self.data, ".jobs", "call-reset-prompt.txt")
            with open(p, "w") as f: f.write(instructions)
        self._send({"c": "call_reset", "text": p})

    def call_result(self, id, text):
        if self._call: self._send({"c": "call_result", "id": id, "text": text})

    def call_end(self, sent: bool = False) -> None:
        if self._call: self._send({"c": "call_end", "sent": 1} if sent else {"c": "call_end"})

    def talk(self, contact: str, on: "Callable[[str, object], None]", engine: "str | None" = None) -> None:
        """Call one of ABVStudio's voices through the Bluetooth headset: a full-duplex speech model that listens and
        talks at once (it can be talked over, it says "mm-hm"), not Claude. CONTACT: a contact's id in the Studio's
        Phone ("haru", "grandma", "pizza", …, or one of the person's own; GET /v1/calls lists them): the Studio knows
        its character, who answers it best and its voice. ENGINE ("haru", "personaplex", "moshi"): who answers
        instead. ON(what, v) comes on the app's loop, as app.call's:
          "state" ringing (the Studio loads the model: a ringback in the headset) | listening | speaking
          "agent" the model's words, a phrase at a time    "err" a sentence to show (a busy line: the Studio's GPU is
          in use, a busy tone in the headset)    "ending"    "ended" (always the last: the call is over)
        These are small conversation models: they chat in character, make things up, and follow no instructions; no
        tools, nothing typed. One call on the whole slate (app.call's and this are the same line): calling(),
        call_end() and call_mute() are this call's too; the headset's button ends it; it ends when the app is
        closed. Needs Wi-Fi and a headset connected for calls (app.mic())."""
        if self._call: on("err", "A call is on already"); return
        self._call = on
        self._busy += 1
        os.makedirs(os.path.join(self.data, ".jobs"), exist_ok=True)
        req = os.path.join(self.data, ".jobs", "call.json")
        with open(req, "w") as f: json.dump({"contact": contact, **({"engine": engine} if engine else {})}, f)
        self._send({"c": "call", "req": req})

    def call_mute(self, muted: bool) -> None:
        """In a talk() call: silence is sent instead of the microphone (the models keep time by the caller's sound),
        until call_mute(False)."""
        if self._call: self._send({"c": "call_mute", "v": 1 if muted else 0})

    def calling(self): return self._call is not None

    def backdrop(self):
        """The screen as it shows now, kept blurred for d.backdrop() (a sheet over the app's own screen)."""
        self._send({"c": "backdrop"})

    def hand(self, to, item, open="", keep=False):
        """Something for another app, on the user's tap: ITEM (a dict, its "kind" what the other app knows) goes in app
        TO's inbox, and TO opens at its screen OPEN (its goto_OPEN) over what was in front. TO "chat" (or "voice"): Blank
        Slate, a new chat with ITEM["text"] as its first message, sent (spoken with a headset, typed without). Nothing
        of the other app's is read or written here.
        No OPEN: nothing opens; TO files it now (its sync runs). KEEP: this app stays under the one that opens and is
        there again when that closes (a chat that goes on); without it an app that was itself opened over another
        closes first (a quick note: back to where the user was)."""
        self._send({"c": "hand", "to": to, "open": open, "item": item, "keep": 1 if keep else 0})

    def play_stop(self):
        if self._play: self._play = None; self._send({"c": "play_stop"})

    def transcribe(self, path: str, done: "Callable[..., None]", times: bool = False) -> "int | None":
        """The words of a recording (PATH, in app.data), by ABVStudio's transcription over Wi-Fi (or, with no
        internet, through a phone's page: piggyback()): DONE(ok, text) later, on the app's loop (ok False: text says
        why). The key is rossini's; the app never has it. A 16-bit WAV longer
        than 1.5 × TR_PIECE_S goes in pieces of about TR_PIECE_S, each cut in the quietest 0.1 s near its end (no
        word split), one after another; the words are joined (handles recordings of any length). TIMES: DONE(ok, text,
        sentences) instead, with the sentences (Spoken: each word's start and end in ms from the recording's start) for
        following along as it is played, or a tap on a word to play from there."""
        info = wav_info(path)
        if info and info[2] / float(info[0]) > TR_PIECE_S * 1.5: return self._transcribe_pieces(path, done, info, times)
        if not times: return self._transcribe1(path, done)

        def got(ok, out):
            if not ok: done(False, out, []); return
            text, sents = spoken_from(out)
            done(True, text, sents)
        return self._transcribe1(path, got, True)

    def _transcribe_pieces(self, path, done, info, times=False):
        rate, start, n = info
        cuts, at, step = [], 0, int(TR_PIECE_S * rate)
        while n - at > step * 1.5:
            c = wav_quietest(path, info, at + step - 15 * rate, at + step + 15 * rate)
            cuts.append((at, c)); at = c
        cuts.append((at, n))
        d = os.path.join(self.data, ".tr")
        os.makedirs(d, exist_ok=True)
        base = os.path.splitext(os.path.basename(path))[0]
        words, sents, t0 = [], [], time.monotonic()
        log("transcribe: %s in %d pieces" % (os.path.basename(path), len(cuts)))

        def one(k):
            if k == len(cuts):
                log("transcribe: %s: %d pieces in %.1f s" % (os.path.basename(path), k, time.monotonic() - t0))
                text = " ".join(w for w in words if w)
                if times: done(True, text, sents)
                else: done(True, text)
                return
            p = os.path.join(d, "%s-%d.wav" % (base, k))
            wav_write(p, wav_read(path, info, cuts[k][0], cuts[k][1] - cuts[k][0]), rate)

            def got(ok, out):
                try: os.unlink(p)
                except OSError: pass
                if not ok:
                    if times: done(False, out, [])
                    else: done(False, out)
                    return
                if times:   # (the piece's times from the recording's start)
                    text, ss = spoken_from(out, int(cuts[k][0] * 1000 / rate))
                    sents.extend(ss)
                else: text = out
                words.append((text or "").strip())
                one(k + 1)
            self._transcribe1(p, got, times)
        one(0)

    def _transcribe1(self, path, done, times=False):
        self._jid += 1
        j = self._jid
        self._jobs[j] = done
        self._busy += 1
        m: dict = {"c": "transcribe", "id": j, "path": path}
        if times: m["times"] = 1
        self._send(m)
        log("transcribe %d: asked (%s)" % (j, os.path.basename(path)))
        return j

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
        """The next line from rossini as a dict; {} if none came within TIMEOUT (None: wait); None: the pipe closed.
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
            log("bad line from rossini:", line[:200])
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
        self._send({"f": "end", "redraw": how, "depth": len(self.stack), "screen": s.name, "moves": 1 if s.moves else 0,
                    "fingers": 1 if s.fingers else 0, "sync": 1 if s.sync_arrows else 0})
        if _trace: log("frame %s: %d ops, %.1f ms" % (s.name, len(d.ops), (time.monotonic() - t) * 1000))

    def _dispatch(self, d):
        ev = d.get("ev")
        if _trace and ev not in (None, "tick"): log("ev", json.dumps(d)[:200])
        if ev == "hello":
            self.hello = d
            global KB_TOP, KB_KEYS
            KB_TOP, KB_KEYS = d.get("kb_top", KB_TOP), d.get("kb_keys", KB_KEYS)
            self.preview = bool(d.get("preview"))
            self.color = bool(d.get("color"))
            self.touchlog = bool(d.get("touchlog"))
            self.over = bool(d.get("over"))   # (opened over another app: its close goes back there; d.backdrop() shows it)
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
            else:
                fn = self._play
                if what in ("end", "err"): self._play = None
                if fn: fn(what, v)
                if what in ("end", "err") and self._closing and not self.busy(): self._send({"c": "exit"}); raise SystemExit(0)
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
            self.speak_stop()                              # (and so does a text being said)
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
        elif ev in ("tap", "swipe", "hold", "key", "type", "kb", "down", "move", "up", "layer", "scroll", "date", "time",
                    "editor_tap", "enter", "finger_down", "finger_move", "finger_up", "localsend",
                    "stop_capture", "headset_press"):
            if ev == "localsend":   # (names → paths, in the app's own folder)
                d["files"] = [os.path.join(self.inbox_dir(), "localsend", n) for n in d.get("files", []) if "/" not in n]
            e = Ev(d)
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
            if self._mode == "sleep":   # (the sleep face: one frame, then gone; rossini keeps it)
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
        """A screen further in, by name (`rossini shot quizme+qdeck`): the app's own goto_NAME(app), if it has one."""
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
        try:   # (SIGUSR1: where every thread is, into the log; rossini sends it before stopping an app that hangs)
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
                log("rossini closed the pipe: exit")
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
                import traceback   # (only now: importing it costs 0.4 s on the Kindle)
                tb = traceback.format_exc()
                log("CRASH while handling %s:\n%s" % (json.dumps(d)[:300], tb))
                last = tb.strip().splitlines()[-1] if tb.strip() else "error"
                where = ""
                for ln in reversed(tb.splitlines()):
                    if ln.strip().startswith("File "): where = ln.strip(); break
                self._send({"c": "crash", "error": last[:300], "where": where[:300], "ev": json.dumps(d)[:300], "tb": tb[-3000:]})
                raise SystemExit(1)


# ---- helpers the C toolkit has too ----------------------------------------------------------------------------------
# ---- 16-bit mono WAVs (the recordings): read a part, find a pause, write a piece -----------------------------------
def wav_info(path):
    """(rate, data start, samples) of a 16-bit mono PCM WAV, its samples from the file's size (a recording being made
    has a header up to 2 s behind); None if it isn't one."""
    import struct
    try:
        with open(path, "rb") as f: h = f.read(4096)
        size = os.path.getsize(path)
    except OSError: return None
    if h[:4] != b"RIFF" or h[8:12] != b"WAVE": return None
    i, rate, bits, ch = 12, 0, 0, 0
    while i + 8 <= len(h):
        cid, ln = h[i:i + 4], struct.unpack("<I", h[i + 4:i + 8])[0]
        if cid == b"fmt " and i + 24 <= len(h): _, ch, rate, _, _, bits = struct.unpack("<HHIIHH", h[i + 8:i + 24])
        if cid == b"data": return (rate, i + 8, (size - i - 8) // 2) if bits == 16 and ch == 1 and rate else None
        i += 8 + ln + (ln & 1)
    return None


def wav_read(path, info, at, n):
    """Samples [AT, AT+N) as an array('h')."""
    from array import array
    a = array("h")
    try:
        with open(path, "rb") as f:
            f.seek(info[1] + 2 * max(0, int(at)))
            a.frombytes(f.read(2 * max(0, int(n)))[: 2 * max(0, int(n)) // 2 * 2])
    except OSError: pass
    return a


def wav_write(path, samples, rate):
    import struct
    b = samples.tobytes()
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(b)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, rate, 2 * rate, 2, 16)
                + b"data" + struct.pack("<I", len(b)) + b)


def wav_peaks(samples, rate, block=0.1):
    """Each BLOCK seconds' loudest sample (the C does the looping: max/min of slices)."""
    k = max(1, int(rate * block))
    return [max(max(samples[i:i + k]), -min(samples[i:i + k])) for i in range(0, len(samples) - k + 1, k)]


def wav_quietest(path, info, lo, hi):
    """The sample in [LO, HI) at the middle of its quietest 0.1 s (where to cut without splitting a word)."""
    rate, lo, hi = info[0], max(0, int(lo)), min(info[2], int(hi))
    if hi - lo < rate: return min(info[2], max(lo, hi))
    p = wav_peaks(wav_read(path, info, lo, hi - lo), rate)
    i = min(range(len(p)), key=lambda j: (p[j], abs(j - len(p) / 2)))
    return lo + int((i + 0.5) * rate * 0.1)


def pager_event(e, page, npages, flags=0):
    """A paged screen's page turns, as ui.c's pager_event: None if E isn't one (the screen handles it); else the page
    after it (the same if it went nowhere; the screen redraws if it changed). PG_POP, PG_POP1: a swipe right on the first
    page (or on a one-page screen) stays on the current page and does nothing (no swipe goes back)."""
    npages = max(1, npages)
    if e.type == "tap" and e.hot in (HOT_PREV, HOT_NEXT): d = 1 if e.hot == HOT_NEXT else -1
    elif flags & PG_TAPS: return None
    elif e.type == "swipe":
        if e.dir == "r" and ((flags & PG_POP and page == 0) or (flags & PG_POP1 and npages < 2)): return page
        d = 1 if e.dir in ("l", "u") else -1
    elif e.type == "key": d = -1 if e.key == "pageup" else 1
    else: return None
    p = page + d
    if flags & PG_WRAP: p = (p + npages) % npages
    else: p = 0 if p < 0 else npages - 1 if p >= npages else p
    return p
