"""
slate_draw.py — Ev, Screen, Draw (drawing ops & context managers), Response, and WebSocket.
"""
import json
from typing import TYPE_CHECKING, Any

from slate_types import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT,
    LINE_MAX, MARGIN, PALE, RD_FAST, RICH_LINE_MAX, RIGHT, SANS, SEMI, STATUS_W,
    WHITE, log,
)

if TYPE_CHECKING:
    from slate import App

class Ev:
    """One input, as a screen's event(e) gets it. Read `type` first; the other fields are set only where they apply.

    type "tap"     a finger tapped: hot is the id of the touch area it hit (d.button, d.hot…), -1 if none; x, y where
         "hold"    a finger rested about a second (hot, x0, y0 where it went down)
         "swipe"   dir "l" "r" "u" "d" (the way the finger moved); x0, y0 where it began
         "key"     a front button: key "pageup" | "pagedown" (left, right). In standby (app.standby; a voice session is
                   shown through it): "sb_left" (the microphone: open it, shut it) | "sb_right" (end the turn: save
                   it, send it), and "sb_on" | "sb_off" as the slate goes into standby and comes out with the screen
                   in front
         "kb"      the editor's keyboard came up or went away (kb)         "enter": Enter in a one-line editor (text)
         "scroll"  a scroll view came to rest: data["off"]                 "date" / "time": a picker closed (data)
         "localsend"  the LocalSend card closed (App.localsend): data is a LocalSendResult (why, files, texts)
         "down" "move" "up"   the finger itself, only on a screen with `moves = True` (a drag): x, y now; cs its time
         "finger_down" "finger_move" "finger_up"   each finger apart, only on a screen with `fingers = True`: finger
                   says which (0 or 1: two at once at most; the same number from its down to its up),
                   x, y where it is. Taps, holds and swipes of the first finger still come as well
         "layer"   a layer update was drawn (data: its draw, ink and lag ms), or wasn't (data["drawn"] == 0: one sent
                   with wait=False while the panel was busy: send the next)
    While the screen shows an editor, every event also carries text (what is typed so far) and kb."""
    data: dict            # the whole message, for what has no field of its own
    type: str             # what happened: see above
    hot: int              # the touch area's id; -1: none
    x: float              # where, in design units (the screen is 1024 wide, 758 high)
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
    stylus: bool = False          # True: active stylus strokes on app.paper() are inked in C and delivered as "pen_stroke"/"pen_erase"
    stylus_ui: bool = False       # True: real stylus contact outside paper taps UI controls (Scratch exception)
    sync_arrows: bool = False     # the header shows the sync arrows for this app's own sync (App(sync=)): a tap runs it
    voice: bool = False           # True: a voice session (a kit.VoiceDock at its foot): standby shows it as it is, in place of a
                                  # face, and the front buttons run it (app.standby; the keys sb_left, sb_right)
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

    Units: the screen is DW = 1024 wide and DH = 758 high whatever the panel; (0, 0) is its top left, y grows down.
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
        """Ops drawn only while COND holds where the system draws them: "empty" (the editor has no text: a placeholder),
        "text" (it has some: a field's ✕ that empties it, kit.clear_x), "kb_on" / "kb_off" (its keyboard is up / down). `with d.when("empty"): d.text(…)`. The system decides at each of
        its redraws, so a placeholder goes as soon as a letter is typed, without the app being asked."""
        return _When(self, cond)

    def _op(self, *a: Any) -> None:
        if getattr(self, "_row", None): a = ("R", self._row[0], self._row[1], list(a))
        elif self._when == "L": a = ("L", list(a))
        elif self._when: a = ("if", self._when, list(a))
        line = json.dumps(list(a), ensure_ascii=False, separators=(",", ":"))
        if len(line) > (RICH_LINE_MAX if a[0] == "rich" else LINE_MAX) and a[0] not in ("polygon", "stroke"):   # (cut the longest string, say so:
            # never a line the system drops whole. A polygon has no text: the system takes one of up to 1 MB, PA_LINE_MAX; a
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

    def stroke(self, pts: "list[float]", r: int = 0, g: int = 0, b: int = 0, mode: int = 0) -> None:
        """A variable-width antialiased stylus stroke: PTS is flat [x0, y0, w0, x1, y1, w1, ...] in design units.
        mode=0: opaque ink in RGB (or grey if r==g==b); mode=1: translucent darken highlighter preserving dark ink."""
        if len(pts) < 3:
            return
        self._op("stroke", int(mode), int(r), int(g), int(b), pts)

    def paper_grid(self, tpl: str, x: float, y: float, w: float, h: float) -> None:
        """Draw a notebook background template ("blank"|"dot"|"grid"|"lined") natively in C."""
        if tpl and tpl != "blank":
            self._op("paper_grid", tpl, x, y, w, h)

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
        call or recording asked for with wave=True it moves with the voice by itself: the A2 frames are drawn by the system."""
        self._op("vglyph", x, y, rows, cols)

    def dock(self, left: "tuple", right: "tuple", between: str = "") -> None:
        """The front buttons' dock whole, in the lowest 86 units of the screen (drawn last; the screen is laid out above
        DH - 86): what the two buttons do here, each place where standby has it, and awake a finger on a place does
        what the button does. LEFT and RIGHT: (press, two quick presses, hold), each None or (label, icon, now, key).
        icon: "r" record · "p" pause · "t" play · "b" "f" skips · "<" ">" a page · "u" send · "x" end · "+" new · "".
        now: 0 grey, not at the moment · 1 · 2 the press expected next. key: the screen is sent that key when the
        button is pressed so; None: what the button does everywhere (a page's keys, the system's holds: left held is
        a voice memo). BETWEEN: "2/7", the page of how many, shown between the buttons."""
        self._op("dock", [list(c) if c else None for c in left], [list(c) if c else None for c in right], between)

    def dock_pages(self, page: int, pages: int, hold: str = "Journal") -> None:
        """The front buttons' marks under a screen with pages, in the lowest 44 units: ‹ Page, Page ›
        (the keys "pageup" and "pagedown", as ever), where it is of how many (PAGES 0: pages without end, no place said; PAGE < 0: a page
        that is read: not said, and the marks grey), and the system's
        hold (HOLD names it here: "+ New" where it makes something of this app's). Half the dock's size: they say
        what the buttons do and answer no finger."""
        self._op("dock_pages", page, pages, hold)

    def dock_media(self, playing: bool, back_s: int = 30, fwd_s: int = 30) -> None:
        """Native system media player dock (os.h: dock_player): routes Pause/Play/skips through os_media_press."""
        self._op("dock_media", 1 if playing else 0, int(back_s), int(fwd_s))

    def dock_player(self, playing: bool, back_s: int = 15, fwd_s: int = 15, hold: str = "Journal",
                    right_hold: "tuple[str, str] | None" = None) -> None:
        """The dock of a screen that plays something: Pause and Play, the skips pressed twice, the system's hold at
        the left (HOLD names it) and, at the right, a hold of the screen's own: RIGHT_HOLD (label, key). The screen
        is sent the keys "dock_pause", "dock_play", "dock_back", "dock_fwd" (kit.Player.key takes them)."""
        self.dock((("Pause", "p", 2 if playing else 0, "dock_pause"), ("%ds" % back_s, "b", 1, "dock_back") if back_s else None,
                   (hold, "" if hold.startswith("+") else "r", 1, None)),
                  (("Play", "t", 0 if playing else 2, "dock_play"), ("%ds" % fwd_s, "f", 1, "dock_fwd") if fwd_s else None,
                   (right_hold[0], "u", 1, right_hold[1]) if right_hold else None))

    def standby_dock(self, turn: str, act: str = "") -> None:
        """A voice session shown in standby (the slate's front buttons run it; no finger is answered): the system's dock
        in the lowest 86 units of the screen, what each of the two buttons does now. TURN: "rec" (the microphone is
        open), "muted" (shut in the middle of the owner's turn), "ans" (the agent is answering), "idle" (the owner's
        turn, nothing said yet); ACT: one word for what the right button's press does with what was said ("Save",
        "Send"), "" when there is nothing to do it with. The holds are the system's: left a new recording, right
        the exchange put away. A page for drawing opened as standby's quick note (the app's goto_note) draws it
        with TURN "note": the presses are its pages' keys ("pageup", "pagedown"), the right button held saves it;
        ACT is then which of the two has a page to turn to ("<" one before, ">" one after, "<>", ""): the other
        is grey."""
        self._op("standby_dock", turn, act)

    def end_pill(self, id: int, x: float, y: float, h: float, label: str) -> None:
        """What ends a recording or a call ("‹ Stop", "‹ End"): ‹ and LABEL in bold in an outlined pill, its left edge
        at X, H high, as wide as LABEL needs (the toolkit's end_pill: Voice mode's ‹ End is the same). A tap is e.hot == id."""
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
        """An on/off switch (112 × 60), the knob at the right when ON. Draws no touch area: add d.hot_shape or d.hot_plain over the switch pill itself (never the whole row)."""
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
        """A picture file (JPEG, PNG…) fitted into the box, keeping its shape: the system decodes, scales and dithers it,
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
        the system in pops from stop to stop (STOPS: where a row's top can sit at the band's top); RULE: a line at the top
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

    def reader_page(self, page: int, ul_a: int = -1, ul_b: int = -1, bold: int = 0) -> None:
        """Render laid-out Reader chapter page PAGE (1-based) directly in native C, optionally underlining words ul_a..ul_b."""
        self._op("reader_page", int(page), int(ul_a), int(ul_b), int(bold))

    def font_specimen(self, path: str, pt: float, x: float, y: float, w: float, h: float,
                      align: int, g: int, text: str) -> None:
        """Draw TEXT rendered in arbitrary TTF/OTF font file PATH (or 'plex-serif'/'plex-sans'), centred in (x,y,w,h)."""
        self._op("font_specimen", str(path), float(pt), float(x), float(y), float(w), float(h), int(align), int(g), str(text))

    def card_frame(self, x: float, y: float, w: float, h: float) -> None:
        """Framed floating overlay card with drop shadow."""
        self.round_rect(x + 4, y + 6, w, h, 22, DARK)
        self.round_rect(x, y, w, h, 22, WHITE)
        self.round_frame(x, y, w, h, 22, 3, BLACK)

    def pvolume(self, x: float, ry: float, w: float, vol: int, hot_down: int, hot_up: int) -> None:
        """Player volume pill (− ▁▂▃▅ +) centred vertically on RY."""
        self._op("pvolume", x, ry, w, int(vol), int(hot_down), int(hot_up))

    def picon(self, kind: str, x: float, y: float, hot: int = -1, size: float = 0.0) -> None:
        """Player icon glyph: 'contents', 'bookmark', 'headphones', 'voice', or 'moon'."""
        if kind in ("voice", "moon"):
            self._op("picon", kind, x, y, size if size > 0 else (72.0 if kind == "voice" else 34.0), int(hot))
        elif kind == "headphones":
            self._op("picon", kind, x, y, size if size > 0 else 60.0)
        else:
            self._op("picon", kind, x, y, int(hot))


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
    """app.websocket(url, on_message, on_close=None, on_open=None): a ws:// or wss:// connection the system keeps for the
    app (`cyberslate ws-relay`, as nobody). send(text); close(). Callbacks come on the app's loop."""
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


