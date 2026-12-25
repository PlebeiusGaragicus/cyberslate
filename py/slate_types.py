"""
slate_types.py — typed SDK shapes (TypedDicts), toolkit constants, music pitch/scale helpers, WAV I/O, and pager_event.
"""
import json
import os
import sys
import time
from typing import Any, Callable, Literal, NotRequired, TypedDict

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

# ---- the toolkit's constants (ui.h; the hello repeats the ones the system decides) ----------------------------------------
SANS, SEMI, BOLD, MONO, MONO_BOLD, SANS_I, SERIF, SERIF_I, SERIF_B, MARKER, CYBER, CLOCK, SCRIPT = range(13)
LEFT, CENTRE, RIGHT = 0, 1, 2
BLACK, DARK, GRAY, LIGHT, PALE, WHITE = 0x00, 0x44, 0x88, 0xC4, 0xE8, 0xFF
DW, DH, MARGIN, HEADER_H = 1024.0, 758.0, 36.0, 88.0
STANDBY_FACE_H = DH - 86.0   # height available above the system's standby dock (standby_face_h())
PAGE_TOP = HEADER_H + 118.0   # an app's page in Apps: its rows begin here, under the top row (d.app_head)
STATUS_W = 154.0   # (cyberslate.h: the header's status slot)
HOT_BACK, HOT_PREV, HOT_NEXT = 9000, 9001, 9002
RD_NONE, RD_FAST, RD_FULL, RD_FLASH = 0, 1, 2, 3
RD_QUIET = -1   # drawn into the framebuffer, not refreshed: the app's own update() refreshes what it wants
KB_TOP = 424.0   # (the keyboard's top: the hello's)
KB_KEYS = 474.0  # (its keys' top: the keyboard's top with no suggestion strip, editor(suggest=False) or keys="number")
PG_WRAP, PG_POP, PG_POP1, PG_FULL, PG_TAPS = 1, 2, 4, 8, 16
RICH_SERIF, RICH_JUSTIFY, RICH_TIGHT, RICH_LOOSE = 1, 2, 4, 8   # d.rich's STYLE (or'd; and + 16 × a bold level 1–4): the type
                                                                # kit.ArticleScreen's Aa sets, matching the Reader's
RICH_LINE_MAX = 1000000   # d.rich's line: its Markdown may be a whole essay (the system takes a 1 MB line, PA_LINE_MAX)
LINE_MAX = 60000   # an op line's longest (the system takes 1 MB, but a string of an op is 64 KB at most there, large enough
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
    m = sys.modules.get("slate")
    t0 = getattr(m, "_t0", _t0) if m is not None else _t0
    sys.stderr.write("%8.3f %s\n" % (time.monotonic() - t0, " ".join(str(p) for p in parts)))
    sys.stderr.flush()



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
