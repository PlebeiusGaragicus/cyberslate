"""
kit_screens.py — base App, KitScreen, delete confirmation (Confirm, trash_button, clear_x), SheetScreen, ListScreen, FormScreen.
"""
import os
import re
import time
from typing import Any, Callable

import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT,
    MARGIN, RD_FAST, RIGHT, SANS, SEMI, WHITE, Draw, Ev, Screen,
)
from kit_settings import _Field

DOCK_H = 44.0   # the front buttons' marks at a list's foot (Draw.dock_pages)

CallButton = tuple[str, str, str]   # a CallScreen button: (its label, the typed turn it sends, the note shown for it)


class App(slate.App):
    """An app, declared: subclass it, set `id` and `home`; optionally `sleep` (a Screen class: its sleep face),
    `sleep_sync`, `sync`, `inbox` (functions, as slate.App takes them), `settings` (a kit.Settings class), `links`.
    State the app keeps goes in `setup()`, which runs once as the app starts (its data folder known), before any screen."""
    id: str = ""                          # the folder's name
    home: "type[Screen] | None" = None    # its first screen
    sleep: "type[Screen] | None" = None   # its sleep face: offered in Settings › Screensaver
    sleep_sync = sync = inbox = None      # functions (app[, done]): its sync before a sleep, its own sync, what the system handed it
    settings: Any = None                  # its Settings class (kit.Settings): drawn on its page in Apps; on the app: their values
    links: "dict[str, type[Screen]]" = {}   # screens that open by name (the deep link ID:NAME, `cyberslate shot ID+NAME`): {"deck": Deck}

    OVERRIDES = {"setup", "goto", "started", "setting_changed", "sleep_sync", "sync", "inbox"}   # slate.App's methods an app may replace

    def __init_subclass__(cls, **kw: Any) -> None:
        """An app's own method must not take the name of one of the SDK's (run, push, pop, close, redraw, top, models…):
        the SDK calls its own by those names, so shadowing one (such as defining `run()` in place of slate.App.run)
        breaks the app in a way that is hard to read. Caught here at once, by name."""
        super().__init_subclass__(**kw)
        for name, v in cls.__dict__.items():
            if name.startswith("__") or name in App.OVERRIDES or not callable(v): continue
            if callable(getattr(slate.App, name, None)):
                raise TypeError("%s.%s: `%s` is one of the SDK's own methods (slate.App.%s). Give yours another name." % (cls.__name__, name, name, name))

    def __init__(self):
        c = type(self)
        if not c.id or c.home is None: raise TypeError("%s: an app needs `id` and `home`" % c.__name__)
        fn = lambda f: f.__func__ if isinstance(f, staticmethod) else f   # (a plain function set as a class attribute)
        slate.App.__init__(self, c.id, c.home, sleep=c.sleep, sleep_sync=fn(c.__dict__.get("sleep_sync")),
                           sync=fn(c.__dict__.get("sync")), inbox=fn(c.__dict__.get("inbox")))

    def started(self) -> None:   # (slate: the app starts and knows its data folder)
        c = type(self)
        if c.settings is not None:   # (the class's Settings, made this app's: app.settings.KEY; said to the system for its page)
            self.settings = c.settings(self)
            self.settings.announce()
        self.setup()

    def setting_changed(self, key: str) -> None:   # (slate: changed on the app's page in Apps while it runs)
        if self.settings is not None and isinstance(getattr(type(self.settings), key, None), _Field):
            self.settings._at = -1.0
            self.settings.changed(key, self.settings.get(key))

    def goto(self, name: str) -> None:
        """A screen by name: one of `links`, else the module's goto_NAME(app, …)."""
        parts = name.split(":")
        if parts[0] in type(self).links: self.push(type(self).links[parts[0]], *parts[1:])
        else: slate.App.goto(self, name)

    def setup(self) -> None:
        """Once, as the app starts: make what it keeps (self.data, its folder, is known; self.settings has its values)."""


# ---- what every base's screen does with a touch -------------------------------------------------------------------------
class KitScreen(Screen):
    """The bases' common part: the header's ‹ (or ✕) is back() (the screen before; from the first: the app closes;
    no swipe goes back, so a swipe right is dropped); a tap comes to tap(hot, e) by the id it was drawn with; anything
    else (a drag, a date picked, the editor) to other(e). A subclass overrides those three, never event()."""
    swipe_back: bool = False  # accepted for compatibility; a swipe right never triggers back()

    def back(self) -> None:
        """Back was tapped (the header's ✕ or ‹). As it is: the screen closes (app.pop();
        from the app's first screen the app closes). Override to save something first, then call self.app.pop()."""
        self.app.pop()

    def tap(self, hot: int, e: Ev) -> None:
        """A tap. HOT is the id of the button or touch area it hit, the number it was drawn with (d.button(id, …),
        d.hot(id, …)); -1 when it hit none of them (e.x, e.y: where). Change the screen's state, then
        self.app.redraw()."""

    def other(self, e: Ev) -> None:
        """Every input that is not a tap and not Back: a swipe left, up or down (e.type "swipe", e.dir), a hold
        ("hold"), a page button ("key"), Enter in a one-line editor ("enter"), a picker's answer ("date", "time"),
        each finger on a screen with `fingers = True` ("finger_down", "finger_move", "finger_up", e.finger: skill
        "music"). A swipe right comes to neither: it does nothing."""

    def event(self, e: Ev) -> None:   # (the base's own: a subclass overrides back, tap and other instead)
        if e.type == "swipe" and e.dir == "r" and not getattr(e, "kb", False): return   # (no swipe goes back: use ‹)
        if e.type == "tap":
            if e.hot == HOT_BACK: self.back()
            else: self.tap(e.hot, e)
            return
        self.other(e)


# ---- a sheet: a card over what was in front ---------------------------------------------------------------------------
SHEET_W = min(720.0, DW - 56.0)
SHEET_X, SHEET_Y = (DW - SHEET_W) / 2.0, 64.0
SHEET_H = DH - 2 * SHEET_Y


# ---- a delete: a small bin to tap, a card that asks ------------------------------------------------------------------
def trash_icon(d: Draw, cx: float, cy: float, s: float, g: int = BLACK) -> None:
    """A small bin S across, centred on (CX, CY): the lid and its handle, the can, three ribs (the players' own)."""
    w = h = s * 0.62
    t = max(2.5, s * 0.07)
    if d.app.color and g == BLACK:
        with d.tint(156, 22, 26):
            d.hline(cx - w / 2 - s * 0.1, cx + w / 2 + s * 0.1, cy - h / 2, t, BLACK)
            d.round_frame(cx - s * 0.13, cy - h / 2 - s * 0.14, s * 0.26, s * 0.16, 2, t * 0.8, BLACK)
            d.round_rect(cx - w / 2, cy - h / 2 + t, w, h, 4, BLACK)
        for k in (-1, 0, 1): d.line(cx + k * w * 0.24, cy - h / 2 + t + s * 0.12, cx + k * w * 0.24, cy + h / 2 - s * 0.04, t * 0.72, WHITE)
        return
    d.hline(cx - w / 2 - s * 0.1, cx + w / 2 + s * 0.1, cy - h / 2, t, g)
    d.round_frame(cx - s * 0.13, cy - h / 2 - s * 0.14, s * 0.26, s * 0.16, 2, t * 0.8, g)
    d.round_frame(cx - w / 2, cy - h / 2 + t, w, h, 4, t, g)
    for k in (-1, 0, 1): d.line(cx + k * w * 0.24, cy - h / 2 + t + s * 0.1, cx + k * w * 0.24, cy + h / 2 - s * 0.06, t * 0.8, g)


TRASH_W, TRASH_H = 88.0, 64.0


def trash_button(d: Draw, id: int, x: float, y: float) -> None:
    """The slate's Delete: a small outlined button with a bin in it, TRASH_W x TRASH_H at (X, Y), put off to a side
    (a screen's foot, at the right). Its tap (ID) deletes nothing: it opens kit.Confirm, which asks."""
    d.small_button(id, x, y, TRASH_W, TRASH_H, "")
    trash_icon(d, x + TRASH_W / 2, y + TRASH_H / 2 + 2, 40)


CLEAR_R = 22.0
HOT_CLEAR = 9310


def clear_x(d: Draw, cx: float, cy: float, id: int = HOT_CLEAR) -> None:
    """A field's ✕ (the slate's: a grey disc with a white ✕), centred at (CX, CY); a tap is ID (kit.HOT_CLEAR): empty
    the field (a new editor id with no text, the keyboard up). Draw it inside `with d.when("text"):` so it shows only
    while the field holds words, and keep the editor's w and fw clear of it (it ends ~60 left of CX + CLEAR_R)."""
    r = CLEAR_R
    d.disc(cx, cy, r, DARK)
    d.line(cx - 8, cy - 8, cx + 8, cy + 8, 3.5, WHITE)
    d.line(cx - 8, cy + 8, cx + 8, cy - 8, 3.5, WHITE)
    d.hot_shape(id, cx - 34, cy - 34, 68, 68, cx - r, cy - r, 2 * r, 2 * r, r)


CONFIRM_W, CONFIRM_H = 600.0, 296.0
HOT_CONFIRM_YES, HOT_CONFIRM_NO = 9300, 9301


class Confirm(Screen):
    name = "confirm"
    seen_name = True
    """Delete confirmation card: nothing is deleted by a single tap on its button, and a popup prevents accidentally
    tapping twice in the same spot. A card asks, over the screen blurred: its question, a line of what goes with it,
    Cancel and the word that does it. The card sits in the half of the screen the finger was not in, so a second tap
    where the first fell deletes nothing; a tap beside the card or ‹ is Cancel.

        if hot == HOT_DEL: kit.Confirm.ask(self.app, e, "Delete this entry?", "Its recording goes with it.", self.delete)

    ON_YES() runs once the card has closed, the screen that asked showing again (so it may pop that one). YES: the
    word on its button. ON_NO(), if given: runs once the card has closed by Cancel, a tap beside it or ‹ (a
    question that something waits on: web.read(paid="ask")). BACKDROP False: asked from a sheet (kit.SheetScreen), whose blurred backdrop is used as it
    is (taken again it would be a picture of the sheet)."""
    name = "confirm"

    @classmethod
    def ask(cls, app: "slate.App", e: "Ev | None", title: str, note: str, on_yes: Callable[[], None], yes: str = "Delete",
            backdrop: bool = True, on_no: "Callable[[], None] | None" = None) -> None:
        if backdrop: app.backdrop()
        app.push(cls, title, note, on_yes, yes, e.y if e is not None else DH, on_no)

    def __init__(self, app, title, note, on_yes, yes, at_y, on_no=None):
        Screen.__init__(self, app)
        self.title, self.note, self.on_yes, self.yes, self.on_no = title, note, on_yes, yes, on_no
        self.y = 76.0 if at_y >= DH / 2 else DH - CONFIRM_H - 36.0   # (the tap in the lower half: the card in the upper, and the other way)

    def draw(self, d):
        x, y, w, h = (DW - CONFIRM_W) / 2, self.y, CONFIRM_W, CONFIRM_H
        d.backdrop()
        d.round_rect(x, y, w, h, 30, WHITE)
        d.round_frame(x, y, w, h, 30, 3, BLACK)
        d.text_box(BOLD, 14, x + 30, y + 22, w - 60, 52, CENTRE, BLACK, self.title)
        d.text_wrap(SANS, 10, x + 40, y + 84, w - 80, 2, 0, CENTRE, DARK, self.note)
        bw = (w - 60 - 20) / 2
        by, bh = y + h - 28 - 80, 80.0
        d.button(HOT_CONFIRM_NO, x + 30, by, bw, bh, "Cancel", 0)
        low = (self.yes or "").lower()
        if low.startswith(("delete", "remove", "wipe", "reset", "discard")):
            with d.tint(176, 26, 30):
                d.button(HOT_CONFIRM_YES, x + 30 + bw + 20, by, bw, bh, self.yes, 1)
        else:
            d.button(HOT_CONFIRM_YES, x + 30 + bw + 20, by, bw, bh, self.yes, 1)

    def event(self, e):
        if e.type != "tap": return
        x = (DW - CONFIRM_W) / 2
        if e.hot not in (HOT_CONFIRM_YES, HOT_CONFIRM_NO) and x <= e.x <= x + CONFIRM_W and self.y <= e.y <= self.y + CONFIRM_H: return
        self.app.pop()   # (Cancel, a tap beside the card: nothing done)
        if e.hot == HOT_CONFIRM_YES: self.on_yes()
        elif self.on_no: self.on_no()


class SheetScreen(KitScreen):
    """A card over whatever was in front, that screen blurred behind it, returning to the previous screen when closed.

    Open it with `Cls.over(app, …)` from one of the app's own screens (it takes the picture to blur); opened by the
    system over another app (a deep link, the headset's button) the backdrop is that app's screen already.
    Set `title` (small, at the card's top; or override sheet_title()). Override body(d, x, y, w, foot): draw the
    card's inside: X, W its inner left and width, Y under the title, FOOT the card's bottom edge (lay buttons up from
    it, 34 clear). tap(hot, e), back() as every base."""
    title = ""

    @classmethod
    def over(cls, app, *a):
        app.backdrop()
        app.push(cls, *a)

    def sheet_title(self): return self.title
    def body(self, d, x, y, w, foot): pass

    def draw(self, d):
        d.backdrop()
        d.round_rect(SHEET_X, SHEET_Y, SHEET_W, SHEET_H, 34, WHITE)
        d.round_frame(SHEET_X, SHEET_Y, SHEET_W, SHEET_H, 34, 3, BLACK)
        x, w = SHEET_X + 34, SHEET_W - 68
        d.text_box(SEMI, 10, x, SHEET_Y + 18, w, 50, CENTRE, DARK, self.sheet_title())
        self.body(d, x, SHEET_Y + 80, w, SHEET_Y + SHEET_H)


# ---- a list: rows under headings, scrolled ----------------------------------------------------------------------------
LIST_Y = HEADER_H + 8
HOT_ROW0 = 9200


class ListScreen(KitScreen):
    """A list that scrolls under the finger (the system's scroll view: in pops, from row to row): rows of any height, a
    small centred heading where section() changes.

    Set `title` (or override header_title()). Override:
      buttons()            the header's, [(label, id)], the first at the right edge ("+" is a round icon button)
      items()              the rows' things, in the order shown
      section(item)        what it is filed under (a day: "2026-11-12"); None: no headings. A heading is drawn where
                           it changes, saying section_label(that) ("Thu, Nov 12")
      row_h(item)          its height
      draw_row(d, item, y, h)   draw it (content coordinates: as given); the whole row is its touch area
      on_row(item), on_button(id)   taps
      measure(items)       before the rows' heights are asked (slate's text_lines_many: one round trip for them all)
      draw_empty(d)        when there are no rows       draw_over(d)   over the list (a band at the foot)
      draw_header(d)       the header, when it is more than a title and buttons (Calendar's tabs under it)
      tail(), draw_tail(d, key, y, h)   rows after the items that aren't items: [(key, height)] (the To-do's "Clear done")
      view_bottom()        where the list's band ends (above a footer); `list_y`: where it starts
    show(item) brings a row into view at the next draw (same(item, shown): how it is known again, when the items are
    read anew). `off` is where it is scrolled to. A row with touch areas of its own (a tick, a star) sets `row_hot =
    False`, draws them itself (`self.drawing` is the row's number, for their ids; self.ents[n][1] its item) and takes
    their taps in tap(hot, e)."""
    moves = True
    title: str = "List"          # the header's title
    head_h: float = 48.0         # a heading's height
    list_y: float = LIST_Y       # where the list's band starts (under the header)
    row_hot: bool = True         # each row is one touch area (on_row); False: the rows draw their own (tap)
    off: float                   # how far it is scrolled

    def header_title(self) -> str:
        """The header's title, when it isn't the fixed `title`."""
        return self.title

    def buttons(self) -> "list[tuple[str, int]]":
        """The header's buttons: [(label, touch id)], the first at the right edge ("+" is a round icon button)."""
        return []

    def items(self) -> list:
        """The rows' things, in the order shown (any objects: dicts, tuples). Asked again at every draw."""
        return []

    def section(self, item: Any) -> Any:
        """What ITEM is filed under (a day, a letter): a heading is drawn where this changes. None: no headings."""
        return None

    def section_label(self, section: Any) -> str:
        """A heading's text for what section() returned."""
        return str(section)

    def row_h(self, item: Any) -> float:
        """ITEM's row height."""
        return 80.0

    def draw_row(self, d: Draw, item: Any, y: float, h: float) -> None:
        """Draw ITEM's row in the band y … y + h (full width: x from 0 to DW)."""

    def on_row(self, item: Any) -> None:
        """ITEM's row was tapped."""

    def on_button(self, id: int) -> None:
        """A header button (or any touch area that isn't a row) was tapped: its id."""

    def measure(self, items: list) -> None:
        """Before the rows' heights are asked: measure all their texts in one go (app.text_lines_many)."""

    def draw_empty(self, d: Draw) -> None:
        """Drawn instead of the list when items() is empty (a line saying how to add one)."""

    def draw_over(self, d: Draw) -> None:
        """Drawn last, over the list (a row of buttons at the foot: then make view_bottom() end above it)."""

    def tail(self) -> "list[tuple[Any, float]]":
        """Rows after the items that aren't items: [(key, height)]; each is drawn by draw_tail."""
        return []

    def draw_tail(self, d: Draw, key: Any, y: float, h: float) -> None: pass

    def same(self, item: Any, shown: Any) -> bool:
        """ITEM is the one show() was given (when items() makes new objects each time: compare their ids)."""
        return item is shown

    # The front buttons' marks at the list's foot (‹ Page, Page ›, where it is of how many, and the system's hold: its
    # name here, "+ New" where it makes something of this app's). False: a screen with a foot of its own there.
    dock = True
    dock_hold = "Record"

    def view_bottom(self) -> float:
        """Where the list's band ends: the dock's top, or with no dock the screen's foot."""
        return DH - DOCK_H if self.dock else DH

    def view_h(self) -> float: return self.view_bottom() - self.list_y

    def draw_header(self, d):
        b = self.buttons()
        if b: d.header_n(self.header_title(), b)
        else: d.header(self.header_title())

    def enter(self) -> None:   # (a subclass's enter() must call kit.ListScreen.enter(self) first)
        self.off, self.reveal = 0.0, None

    def show(self, item: Any) -> None:
        """Scroll so that ITEM's row is in view at the next draw (one just added)."""
        self.reveal = item

    def draw_head(self, d, label, y, h):   # small and centred, a rule either side
        w, cy = self.app.text_w(SEMI, 9, label), y + h / 2 + 2
        d.text_box(SEMI, 9, MARGIN, y + 4, DW - 2 * MARGIN, h, CENTRE, DARK, label)
        d.hline(MARGIN, DW / 2 - w / 2 - 18, cy, 1.5, GRAY)
        d.hline(DW / 2 + w / 2 + 18, DW - MARGIN, cy, 1.5, GRAY)

    def build(self):
        its = list(self.items())
        self.measure(its)
        self.ents, y, last = [], 0.0, None   # [kind, item or label, y, h]
        for k, it in enumerate(its):
            sec = self.section(it)
            if sec is not None and (not k or sec != last):
                self.ents.append(["head", sec, y, self.head_h]); y += self.head_h
            last = sec
            h = self.row_h(it)
            self.ents.append(["row", it, y, h]); y += h
        for key, h in self.tail():
            self.ents.append(["tail", key, y, h]); y += h
        self.content_h = y + 16 if self.ents else 0
        reveal, vh = getattr(self, "reveal", None), self.view_h()
        if reveal:   # the row just written or changed: into view
            for n, (kind, it, ey, eh) in enumerate(self.ents):
                if kind == "row" and self.same(it, reveal):
                    top = ey - (self.head_h if n and self.ents[n - 1][0] == "head" else 0)   # (with its heading)
                    if top < self.off: self.off = top
                    elif ey + eh > self.off + vh: self.off = self.stop(ey + eh - vh, 1)
        self.reveal = None
        self.off = self.stop(self.off, 0)

    def max_off(self):
        if getattr(self, "content_h", None) is None: self.build()   # (asked before the first draw: an enter() that scrolls)
        vh = self.view_h()
        m = self.content_h - vh if self.content_h > vh else 0
        for e in self.ents:
            if e[2] >= m - 0.5: return e[2]
        return 0

    def stop(self, o, dirn):
        m, best = self.max_off(), 0.0
        for e in self.ents:
            y = e[2]
            if y > m + 0.5: break
            if dirn > 0 and y >= o - 0.5: return y
            if dirn < 0 and y > o + 0.5: break
            if dirn or abs(y - o) < abs(best - o): best = y
        return m if dirn > 0 else best

    def draw(self, d):
        d.clear(WHITE)
        self.draw_header(d)
        self.build()
        if not self.ents: self.draw_empty(d)
        else:
            m, vh = self.max_off(), self.view_h()
            d.scroll(self.list_y, vh, self.content_h, m, self.off, True, [e[2] for e in self.ents if e[2] <= m + 0.5])
            lo, hi = self.off - 1.5 * vh, self.off + 2.5 * vh   # (the rows near the band: a drag's pops show them)
            for n, e in enumerate(self.ents):
                if e[2] + e[3] < lo or e[2] > hi: continue
                self.drawing = n
                with d.row(e[2], e[3]):
                    if e[0] == "head": self.draw_head(d, self.section_label(e[1]), e[2], e[3])
                    elif e[0] == "tail": self.draw_tail(d, e[1], e[2], e[3])
                    else:
                        self.draw_row(d, e[1], e[2], e[3])
                        if self.row_hot: d.hot_plain(HOT_ROW0 + n, 0, e[2] + 2, DW, e[3] - 4)   # (the system cuts it to the band)
        self.draw_over(d)
        if self.dock:   # (the buttons move the list a band at a time: which band of how many)
            vh = self.view_h()
            pages = max(1, -(-int(self.content_h) // max(1, int(vh)))) if self.ents else 1
            page = pages - 1 if self.ents and self.off >= self.max_off() - 0.5 and self.off > 0 else min(pages - 1, int(self.off / vh + 0.5))
            d.dock_pages(page, pages, self.dock_hold)

    def event(self, e):
        if e.type == "scroll": self.off = e.data.get("off", self.off); self.app.redraw(RD_FAST); return
        if e.type == "key" and e.key in ("pageup", "pagedown") and getattr(self, "ents", None):
            vh = self.view_h()
            nxt = self.stop(self.off - vh + 1, 1) if e.key == "pageup" else self.stop(self.off + vh - 1, -1)
            if nxt != self.off:
                self.off = nxt
                self.app.redraw(RD_FAST)
            return
        KitScreen.event(self, e)

    def tap(self, hot, e):
        n = hot - HOT_ROW0
        ents = getattr(self, "ents", [])
        if self.row_hot and 0 <= n < len(ents):
            if ents[n][0] == "row": self.on_row(ents[n][1])
        else: self.on_button(hot)


# ---- a form: a title, the app's rows, notes ----------------------------------------------------------------------------
F_TITLE, F_NOTES = 0, 1
_form_eds = [0]


def one_spaced(s):   # a title: one line, single spaces, trimmed
    return " ".join(w for w in s.translate({10: 32, 9: 32, 13: 32}).split(" ") if w)


class FormScreen(Screen):
    """A thing with a title and notes, edited: the title on top (two lines at most), the app's own rows under it (a
    date, a choice, a switch), the notes below to the foot. One editor, which is in the title or in the notes: the
    other shows as text (or its hint, grey), a tap on it moves the editor there, Enter in the title goes on to the
    notes.

    In enter(): set self.f = [title, notes], then self.open_field(kit.F_TITLE, kb=…) (kb: the keyboard up at once: a
    new thing). Read them back after self.take_field(): self.f[kit.F_TITLE], self.f[kit.F_NOTES].
    Override:
      draw_header(d)        the header (d.header("New to-do", "Done", HOT_DONE))
      rows_h()              the height of the rows between the title and the notes
      draw_rows(d, y)       draw them, from Y (rows_top())
      draw_foot(d)          what is at the foot (a Delete button, in `with d.when("kb_off"):`)
      notes_limit()         where the notes end when the keyboard is down (above the foot)
      tap(hot, e)           every tap that isn't ‹ (HOT < 0: on nothing of the form's)       other(e): a date picked, a time
      back()                ‹ (keep what was typed, or not: the form's own)
    `ed_name`: the editor's name (one per form class); `retap`: a tap on the field the editor is in opens the
    keyboard again (True) or does nothing (False)."""
    moves = True
    ed_name = "form"
    title_pt, notes_pt = 13.0, 11.0
    title_hint, notes_hint = "Title", "Notes"
    retap = True

    def draw_header(self, d): d.header("")
    def rows_h(self): return 0.0
    def draw_rows(self, d, y): pass
    def draw_foot(self, d): pass
    def notes_limit(self): return DH - 124
    def notes_edit_limit(self): return self.notes_limit()
    def back(self): self.app.pop()
    def tap(self, hot, e): pass
    def other(self, e): pass

    # ---- the two texts and the one editor ----
    def open_field(self, f, kb):
        self.af, self.kb_first = f, kb
        _form_eds[0] += 1
        self.ed = "%s-%d" % (self.ed_name, _form_eds[0])
        self.app.text = self.f[f]

    def take_field(self): self.f[self.af] = self.app.text or ""

    def move_to(self, f, kb=True):   # the editor to field F (or the same one, where it is now)
        self.take_field()
        self.open_field(f, kb)
        self.app.redraw(RD_FAST)

    def title_top(self): return HEADER_H + 18
    def title_bottom(self): return self.title_top() + 2 * self.app.line_h(SANS, self.title_pt)
    def rows_top(self): return self.title_bottom() + 12
    def notes_top(self): return self.rows_top() + self.rows_h() + 16
    def notes_bottom(self): return slate.KB_TOP - 10 if self.app.kb else self.notes_limit()

    def draw(self, d):
        d.clear(WHITE)
        self.draw_header(d)
        # the field the editor doesn't have, as text (or its hint)
        if self.af == F_NOTES:
            tt, tb = self.title_top(), self.title_bottom()
            with d.clip(0, tt, DW, tb - tt):
                d.text_wrap(SANS, self.title_pt, MARGIN, tt, DW - 2 * MARGIN, 2, 0, LEFT, BLACK if self.f[F_TITLE] else GRAY,
                            self.f[F_TITLE] or self.title_hint)
        else:
            nt = self.notes_top()
            for cond, nb in (("kb_on", slate.KB_TOP - 10), ("kb_off", self.notes_limit())):
                with d.when(cond):
                    with d.clip(0, nt, DW, nb - nt):
                        d.text_wrap(SANS, self.notes_pt, MARGIN, nt, DW - 2 * MARGIN, 0, 0, LEFT, BLACK if self.f[F_NOTES] else GRAY,
                                    self.f[F_NOTES] or self.notes_hint)
        if self.af == F_TITLE:
            d.editor(self.ed, MARGIN, DW - 2 * MARGIN, self.title_pt, self.title_top(), self.title_bottom(), self.title_bottom(),
                     kb=self.kb_first, text=self.f[F_TITLE], page_keys=0, single=1)
        else:
            d.editor(self.ed, MARGIN, DW - 2 * MARGIN, self.notes_pt, self.notes_top(), self.notes_edit_limit(), slate.KB_TOP - 10,
                     kb=self.kb_first, text=self.f[F_NOTES], page_keys=1)
        with d.when("empty_kb_off"):
            d.text(SANS, self.title_pt if self.af == F_TITLE else self.notes_pt, MARGIN,
                   self.title_top() if self.af == F_TITLE else self.notes_top(), GRAY, self.title_hint if self.af == F_TITLE else self.notes_hint)
        self.draw_rows(d, self.rows_top())
        self.draw_foot(d)

    def event(self, e):
        a = self.app
        if e.type == "kb": a.redraw(RD_FAST); return
        if e.type == "enter":   # Enter in the title: on to the notes
            self.f[F_TITLE] = one_spaced(e.text or "")
            self.open_field(F_NOTES, True)
            a.redraw(RD_FAST)
            return
        if e.type == "swipe" and e.dir == "r" and not e.kb: return   # (no swipe goes back: use ‹)
        if e.type != "tap": self.other(e); return
        if e.hot == HOT_BACK: self.back(); return
        self.tap(e.hot, e)   # (every tap: one on nothing disarms a Delete that was armed)
        if e.hot >= 0: return
        # a tap on a field: the keyboard, and the editor moves there
        for f, top, bottom in ((F_TITLE, self.title_top(), self.title_bottom()), (F_NOTES, self.notes_top(), self.notes_bottom())):
            if top <= e.y0 < bottom and (self.retap or self.af != f): self.move_to(f, True); return


