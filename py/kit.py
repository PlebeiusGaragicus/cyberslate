"""
kit.py — typed bases for CyberSlate apps.

slate.py is the toolkit (draw anything, every primitive). kit.py is the shapes an app usually is: a class to
subclass, its attributes saying what the app is, a few methods to override for what it does. The base carries the
slate's rules (Back, the highlight's shape, what ends a call, what is kept on disk), so an app written by an agent
gets them right by not writing them. The stock apps use these bases and serve as examples.

    class Moon(kit.App):            # an app: what it is, as attributes
        id = "moon"                 # its folder's name (and its data folder's)
        home = Home                 # its first screen's class
        # sleep = Face              # a sleep face (a Screen class)      sleep_sync, sync, inbox: functions, as slate.App's
    app = Moon()

    kit.ListScreen    rows under headings, scrolled (Journal's list)        kit.SheetScreen  a card over what was in front
    kit.Player        a recording's player, a part of a screen               kit.TwoTap       a delete asks twice
    kit.FormScreen    a title, the app's rows, notes: one editor that moves (the To-do's item, Calendar's event)
    kit.KitScreen     what they share: back(), tap(hot, e), other(e)

    class Interview(kit.CallScreen):   # a voice call with Claude, as a screen (Debate's is this)
        title = "Job interview"
        instructions = "You are a fair hiring manager…"
        opening = "(The interview starts now. Greet them and ask your first question.)"
        buttons = [("Hint", "(Hint)", "You asked for a hint")]
"""
import json
import os
import re
import time
from typing import Any, Callable, TypedDict

import slate
from slate import BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, RD_FAST, RIGHT, SANS, SEMI, WHITE, Draw, Ev, Screen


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
    links: "dict[str, type[Screen]]" = {}   # screens that open by name (the deep link ID:NAME, `rossini shot ID+NAME`): {"deck": Deck}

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

# ---- an app's settings, declared -------------------------------------------------------------------------------------
class _Field:
    """One setting: its name in the file is the attribute's name on the Settings class."""
    key = ""
    row = True   # it has a row on the settings screen

    def __init__(self, label: str, default: Any, heading: str = "", note: "str | Callable[[Any], str]" = "") -> None:
        self.label, self.default, self.heading, self.note = label, default, heading, note

    def __set_name__(self, owner: type, name: str) -> None: self.key = name
    def __get__(self, obj: "Settings | None", owner: type) -> Any: return self if obj is None else obj.get(self.key)
    def __set__(self, obj: "Settings", value: Any) -> None: obj.set(self.key, value)

    def parse(self, text: str) -> Any:
        """The file's text as the default's kind of value (a bool, an int, a float, a text); the default if it isn't one."""
        d = self.default
        try: return (text not in ("0", "")) if isinstance(d, bool) else int(text) if isinstance(d, int) else float(text) if isinstance(d, float) else text
        except ValueError: return d


class _Choice(_Field):
    def __init__(self, label: str, values: list, default: Any, heading: str = "", names: "list[str] | None" = None,
                 note: "str | Callable[[Any], str]" = "") -> None:
        _Field.__init__(self, label, default, heading, note)
        self.values, self.names = list(values), [str(v) for v in values] if names is None else list(names)

    def parse(self, text: str) -> Any:
        v = _Field.parse(self, text)
        return v if v in self.values else self.default


class _Model(_Field): pass


class _Voice(_Field):
    def __init__(self, label: str, default: str, heading: str, note: str, default_name: str) -> None:
        _Field.__init__(self, label, default, heading, note)
        self.default_name = default_name


class _Switch(_Field): pass


class _Value(_Field):
    row = False


class _Date(_Field):
    def parse(self, text: str) -> Any:
        t = text.strip()
        return t if len(t) == 10 and t[4] == "-" and t[7] == "-" and t.replace("-", "").isdigit() else ("" if not t else self.default)


class _Number(_Field):
    def __init__(self, label: str, default: "int | float", lo: "int | float", hi: "int | float", step: "int | float", heading: str = "", note: str = "") -> None:
        _Field.__init__(self, label, default, heading, note)
        self.lo, self.hi, self.step = lo, hi, step
        self.whole = all(isinstance(v, int) and not isinstance(v, bool) for v in (default, lo, hi, step))

    def parse(self, text: str) -> Any:
        try: v = float(text)
        except ValueError: return self.default
        v = min(max(v, self.lo), self.hi)
        return int(round(v)) if self.whole else v


class _Text(_Field): pass


def Choice(label: str, values: list, default: Any, heading: str = "", names: "list[str] | None" = None,
           note: "str | Callable[[Any], str]" = "") -> Any:
    """A setting that is one of a few VALUES, drawn as a pill of segments (their NAMES; the values' own text if None).
    HEADING: a small grey title over its row. NOTE: a line under it, or a function of the value that gives one."""
    return _Choice(label, values, default, heading, names, note)


def ModelPick(label: str = "", default: str = "", heading: str = "", note: str = "") -> Any:
    """A setting that is a model's id (for agentkit.run_turn's `model`, app.call's): picked from the system's list of
    models on the app's page, whatever that list is then. "": none chosen, the endpoint's own default."""
    return _Model(label, default, heading, note)


NO_VOICE = "none"


def VoicePick(label: str = "", default: str = "", heading: str = "", note: str = "", default_name: str = "") -> Any:
    """A setting that is one of the Studio's voices (its id: "bm_george", a cloned one's "mine:…"; for its speech
    endpoint's `voice`), or kit.NO_VOICE ("none": the app says nothing aloud). Drawn as the Agent's model pill: a tap
    opens a card of the voices the Studio lists (yours first), with "No voice" at its top. DEFAULT: a voice id;
    DEFAULT_NAME: what to call it until the Kindle has the Studio's list (a cloned voice's id says nothing)."""
    return _Voice(label, default, heading, note, default_name)


def Switch(label: str, default: bool = False, heading: str = "", note: "str | Callable[[bool], str]" = "") -> Any:
    """A setting that is on or off, drawn as a switch."""
    return _Switch(label, default, heading, note)


def Value(default: Any) -> Any:
    """A setting kept in the file with no row on the screen (an address someone sets over SSH)."""
    return _Value("", default)


def Date(label: str, default: str = "", heading: str = "", note: str = "") -> Any:
    """A setting that is a date, "YYYY-MM-DD" ("": not set yet), drawn as a row that opens the month to pick a day
    from (with « » to step a year: a birthday is quick to reach). `datetime.date.fromisoformat(value)` makes a date
    of it."""
    return _Date(label, default, heading, note)


def Number(label: str, default: "int | float", lo: "int | float", hi: "int | float", step: "int | float" = 1, heading: str = "", note: str = "") -> Any:
    """A setting that is a number from LO to HI, drawn as − value +, each tap changing it by STEP. An int when
    default, lo, hi and step are all ints; else a float. For a number of a few dozen steps at most: one far from its
    default takes that many taps."""
    return _Number(label, default, lo, hi, step, heading, note)


def Text(label: str, default: str = "", heading: str = "", note: str = "") -> Any:
    """A setting that is one line of text the user types (a name, a place), drawn as a row that opens the keyboard.
    NOTE is shown under the row and over the field: say there what to type."""
    return _Text(label, default, heading, note)


class Settings:
    """An app's settings, declared once. kit keeps them (app.data/settings.conf, `key=value` lines), gives the app
    their values, and tells the system what they are: they are drawn on the app's page in Apps (hold its tile), with
    the system's own rows. Nothing else to write: no file code, no screen.

        class BitcoinSettings(kit.Settings):
            title = "Bitcoin settings"
            years: int = kit.Choice("Years shown", [1, 2, 3, 4], default=4, heading="Price chart")
            sound: bool = kit.Switch("Tick at each block", default=False)
            api: str = kit.Value("https://mempool.space/api")

            def changed(self, key: str, value) -> None:   # (optional) after the user changes one
                self.app.reload()

        class Bitcoin(kit.App):
            id = "bitcoin"
            home = Main
            settings = BitcoinSettings          # → self.app.settings.years is an int, here and in every screen

    Fields are drawn in the order written. Set one in code: `app.settings.years = 2`. changed() is called when the
    user changes one while the app runs; one changed while it is closed is simply what it reads when it next starts."""
    title: str = "Settings"
    file: str = "settings.conf"

    def __init__(self, app: "App") -> None:
        self.app = app
        self._at, self._vals = -1.0, {}

    @classmethod
    def fields(cls) -> "list[_Field]":
        seen, out = set(), []
        for c in reversed(cls.__mro__):
            for k, v in c.__dict__.items():
                if isinstance(v, _Field) and k not in seen: seen.add(k); out.append(v)
        return out

    def path(self) -> str: return os.path.join(self.app.data, self.file)

    def _load(self) -> None:   # (read again when the file changed: Apps writes an app.json switch into it too)
        try: at = os.stat(self.path()).st_mtime
        except OSError: at = 0.0
        if at == self._at: return
        self._at, self._vals = at, {}
        try:
            with open(self.path(), encoding="utf-8") as f:
                for line in f:
                    k, eq, v = line.strip().partition("=")
                    if eq: self._vals[k] = v
        except OSError: pass

    def get(self, key: str) -> Any:
        f = getattr(type(self), key)
        self._load()
        return f.parse(self._vals[key]) if key in self._vals else f.default

    def set(self, key: str, value: Any) -> None:
        """Kept at once (the other lines of the file stay), then changed(key, value)."""
        self._load()
        self._vals[key] = ("1" if value else "0") if isinstance(value, bool) else str(value)
        os.makedirs(self.app.data, exist_ok=True)
        with open(self.path() + ".tmp", "w", encoding="utf-8") as f: f.write("".join("%s=%s\n" % kv for kv in self._vals.items()))
        os.replace(self.path() + ".tmp", self.path())
        self._at = -1.0
        self.changed(key, value)

    def changed(self, key: str, value: Any) -> None:
        """Called after a setting was changed (on the app's page in Apps while it runs, or set in code). Override to
        act on it."""

    def schema(self) -> "list[dict]":
        """The fields as the system is told them (pyapp.c's {"c":"settings"}): texts only."""
        text = lambda v: ("1" if v else "0") if isinstance(v, bool) else str(v)
        out = []
        for f in self.fields():
            if not f.row: continue
            own = "date" if isinstance(f, _Date) else "number" if isinstance(f, _Number) else "text" if isinstance(f, _Text) else ""   # (a value of its own, not one of a list)
            d = {"key": f.key, "kind": own or ("switch" if isinstance(f, _Switch) else "model" if isinstance(f, _Model) else "voice" if isinstance(f, _Voice) else "choice"), "label": f.label, "heading": f.heading,
                 "default": text(f.default)}
            if isinstance(f, _Number): d["min"], d["max"], d["step"] = text(f.lo), text(f.hi), text(f.step)
            vals = f.values if isinstance(f, _Choice) else [] if isinstance(f, (_Model, _Voice)) or own else [False, True]
            d["values"] = [text(v) for v in vals]
            if isinstance(f, _Choice): d["names"] = list(f.names)
            if isinstance(f, _Voice) and f.default_name: d["names"] = [f.default_name]
            if callable(f.note) and not own: d["notes"] = [f.note(v) for v in vals]
            elif callable(f.note): d["note"] = ""
            else: d["note"] = f.note
            out.append(d)
        return out

    def announce(self) -> None: self.app._send({"c": "settings", "fields": self.schema()})



class TwoTap:
    """Legacy two-tap confirmation (kit.Confirm, below, is the slate's rule: use that in anything new). Nothing is
    deleted by one tap: the first tap arms it (the button says so), the second does it, any other tap disarms it.
        self.delete = kit.TwoTap()
        d.button(HOT_DEL, x, y, w, h, self.delete.label("Delete this entry"), self.delete.armed)
        if hot == HOT_DEL:
            if self.delete.tap(): …delete it…
        elif self.delete.other(): redraw"""
    armed: bool   # the first tap came: the next one on the same button does it (draw the button as primary meanwhile)

    def __init__(self) -> None: self.armed = False

    def tap(self) -> bool:
        """The button was tapped. False: this was the first tap (it is armed now: draw again, the label says so).
        True: the second: do the deleting now."""
        self.armed = not self.armed
        return not self.armed

    def other(self) -> bool:
        """Any other tap on the screen: disarmed. True if it was armed (draw again)."""
        was, self.armed = self.armed, False
        return was

    def label(self, idle: str, armed: str = "Tap again to delete it") -> str:
        """The button's label: IDLE, or ARMED after the first tap."""
        return armed if self.armed else idle


# ---- a sheet: a card over what was in front ---------------------------------------------------------------------------
SHEET_X, SHEET_Y = 28.0, 150.0
SHEET_W, SHEET_H = DW - 2 * SHEET_X, DH - 2 * SHEET_Y + 40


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


CONFIRM_W, CONFIRM_H = 600.0, 330.0
HOT_CONFIRM_YES, HOT_CONFIRM_NO = 9300, 9301


class Confirm(Screen):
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
        self.y = 250.0 if at_y >= DH / 2 else 560.0   # (the tap in the lower half: the card in the upper, and the other way)

    def draw(self, d):
        x, y, w, h = (DW - CONFIRM_W) / 2, self.y, CONFIRM_W, CONFIRM_H
        d.backdrop()
        d.round_rect(x, y, w, h, 34, WHITE)
        d.round_frame(x, y, w, h, 34, 3, BLACK)
        d.text_box(BOLD, 14, x + 30, y + 26, w - 60, 60, CENTRE, BLACK, self.title)
        d.text_wrap(SANS, 10, x + 40, y + 94, w - 80, 2, 0, CENTRE, DARK, self.note)
        bw = (w - 60 - 20) / 2
        d.button(HOT_CONFIRM_NO, x + 30, y + h - 34 - 88, bw, 88, "Cancel", 0)
        low = (self.yes or "").lower()
        if low.startswith(("delete", "remove", "wipe", "reset", "discard")):
            with d.tint(176, 26, 30):
                d.button(HOT_CONFIRM_YES, x + 30 + bw + 20, y + h - 34 - 88, bw, 88, self.yes, 1)
        else:
            d.button(HOT_CONFIRM_YES, x + 30 + bw + 20, y + h - 34 - 88, bw, 88, self.yes, 1)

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
    """A list that scrolls under the finger (rossini's scroll view: in pops, from row to row): rows of any height, a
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

    def view_bottom(self) -> float:
        """Where the list's band ends (DH: the screen's foot)."""
        return DH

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
                        if self.row_hot: d.hot_plain(HOT_ROW0 + n, 0, e[2] + 2, DW, e[3] - 4)   # (rossini cuts it to the band)
        self.draw_over(d)

    def event(self, e):
        if e.type == "scroll": self.off = e.data.get("off", self.off); self.app.redraw(RD_FAST); return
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
    def notes_limit(self): return DH - 150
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


# ---- a recording's player, on a screen ----------------------------------------------------------------------------------
HOT_PLAY, HOT_SCRUB, HOT_PPREV, HOT_PBACK, HOT_PFWD, HOT_PNEXT, HOT_PSLOWER, HOT_PFASTER = 9120, 9121, 9122, 9123, 9124, 9125, 9126, 9127
TRACK_X0, TRACK_X1 = MARGIN + 10, DW - MARGIN - 10


class Player:
    """The audio players' controls for one file, as a part of a screen: the scrubbing bar (a tap moves there), where
    it is and what is left, ⏮ 15 ⏯ 15, and the speed.

        self.player = kit.Player(self.app, path, secs)        # in enter()
        self.player.draw(d, y)                                # in draw(): H high; beside its speed (at
                                                              # y + Player.SIDE_Y, right of x = 250) is the screen's
        if self.player.tap(e): redraw                          # in a tap
        self.player.stop()                                    # in leave()
    BUSY(): a sentence when it can't play now ("A recording is on"), else None. The speed is kept in app.data
    (player.json), for all of the app's recordings. `shown` False while another screen is over its own (it plays
    on: a memo's words read while it is heard): it keeps its place and draws nothing; True again at the resume.
    `on_pos(ms)`: called with each position (once a second) while it plays, shown or not (a transcript that follows
    along), and with -1 when it stops.
    COMPACT: two rows, H_COMPACT high: the scrubbing bar over the left two thirds with ⟲15 ⏯ 15⟳ beside it on the
    same row, and under the bar its times at its ends with the speed pill between them; no ⏮ ⏭ (one recording)."""
    H = 330.0
    SIDE_Y = H - 46
    H_COMPACT = 142.0

    def __init__(self, app, path, secs, busy=None, compact=False):
        self.app, self.path, self.secs, self.busy, self.compact = app, path, secs, busy, compact
        self.tx0, self.tx1 = (TRACK_X0, MARGIN + (DW - 2 * MARGIN) * 0.62 - 16) if compact else (TRACK_X0, TRACK_X1)
        self.playing, self.paused, self.ms, self.y = False, False, 0.0, 0.0
        self.shown = True
        self.on_pos: "Callable[[float], None] | None" = None
        self.rate = self.rate_ix()

    def rate_ix(self, set_to=None):
        p = os.path.join(self.app.data, "player.json")
        if set_to is not None:
            with open(p, "w") as f: json.dump({"rate": set_to}, f)
            return set_to
        try:
            with open(p) as f: r = int(json.load(f).get("rate", 2))
        except (OSError, ValueError, AttributeError): r = 2
        return max(0, min(len(slate.PLAYER_RATES) - 1, r))

    def on_play(self, what, v):
        a = self.app
        if what == "len":
            if isinstance(v, (int, float)) and v > 0 and self.secs <= 0: self.secs = float(v) / 1000.0
            return
        if what == "button":
            b = int(v) if isinstance(v, (int, float)) else -1
            if b in (0, 1):
                if self.playing and not self.paused: a.play_pause(); self.paused = True
                elif self.playing: a.play_resume(); self.paused = False
            elif b == 2: self.stop()
            elif b in (3, 4) and self.playing: self.play(self.ms + (15000 if b == 3 else -15000))
            if self.shown or self.on_pos: a.redraw(RD_FAST)
            return
        if what == "pos":
            self.ms = float(v or 0)
            if self.on_pos: self.on_pos(self.ms)
            if not self.shown: return
            a.redraw(slate.RD_QUIET)   # (the bar and its times alone)
            if self.compact: a.update(MARGIN - 4, self.y, self.tx1 - MARGIN + 30, 110, "GL16")
            else: a.update(MARGIN - 4, self.y, DW - 2 * MARGIN + 8, 110, "GL16")
            return
        if what not in ("end", "err"): return
        if what == "end": self.ms = 0.0
        self.playing = self.paused = False
        if self.on_pos: self.on_pos(-1.0)   # (over: -1)
        if what == "err": a.toast(str(v))
        if self.shown: a.redraw(RD_FAST)

    def play(self, ms):   # from MS: playing (or moved there, if it plays)
        a = self.app
        ms = max(0.0, min(ms, self.secs * 1000 - 500))
        self.ms = ms
        why = self.busy() if self.busy else None
        if why: a.toast(why); return
        if self.playing and not self.paused: a.play_seek(ms)
        else:
            if self.paused: a.play_stop()
            self.playing, self.paused = True, False
            a.play(self.path, self.on_play, at=ms, rate=slate.PLAYER_RATES[self.rate])

    def stop(self):
        if self.playing or self.app._play == self.on_play:
            self.app.play_stop()
            self.playing = self.paused = False

    def draw(self, d, y):
        self.y = y
        ty = y + 36 if self.compact else y + 34
        x0, x1 = self.tx0, self.tx1
        f = min(1.0, self.ms / 1000 / self.secs) if self.secs > 0 else 0
        kx = x0 + (x1 - x0) * f
        d.line(x0, ty, x1, ty, 6, LIGHT)
        d.line(x0, ty, kx, ty, 8, BLACK)
        d.disc(kx, ty, 13, BLACK)
        d.hot_plain(HOT_SCRUB, MARGIN - 10, ty - 34, x1 - MARGIN + 20, 54 if self.compact else 68)
        tty = ty + 32 if self.compact else ty + 18   # (compact: the times level with the speed pill between them)
        d.text_box(SANS, 9, MARGIN, tty, 200, 40, LEFT, DARK, clock(self.ms / 1000))
        d.text_box(SANS, 9, x1 - 200, tty, 200, 40, slate.RIGHT, DARK, "-" + clock(max(0, self.secs - self.ms / 1000)))
        if self.compact:
            # (⟲15 ⏯ 15⟳ vertically centred in the player's height)
            d.ptransport_small(x1 + 14, DW - MARGIN, y + self.H_COMPACT / 2 - 6, self.playing and not self.paused, HOT_PBACK, HOT_PLAY, HOT_PFWD)
            d.pspeed((x0 + x1) / 2 - 95, tty + 20, self.rate, HOT_PSLOWER, HOT_PFASTER)
            return
        d.ptransport(y + 170, self.playing and not self.paused, HOT_PPREV, HOT_PBACK, HOT_PLAY, HOT_PFWD, HOT_PNEXT, 15, 15)
        d.pspeed(MARGIN, y + self.SIDE_Y, self.rate, HOT_PSLOWER, HOT_PFASTER)

    def tap(self, e):
        """A tap on one of its controls: done, True (draw again); not its: False."""
        h, a = e.hot, self.app
        if h == HOT_PLAY:
            if self.playing and not self.paused: a.play_pause(); self.paused = True
            elif self.playing: a.play_resume(); self.paused = False
            else: self.play(self.ms if self.ms < self.secs * 1000 - 1000 else 0)
        elif h == HOT_SCRUB: self.play((min(max(e.x, self.tx0), self.tx1) - self.tx0) / (self.tx1 - self.tx0) * self.secs * 1000)
        elif h == HOT_PPREV: self.play(0)
        elif h in (HOT_PBACK, HOT_PFWD): self.play(self.ms + (15000 if h == HOT_PFWD else -15000))
        elif h in (HOT_PSLOWER, HOT_PFASTER):
            self.rate = max(0, min(len(slate.PLAYER_RATES) - 1, self.rate + (1 if h == HOT_PFASTER else -1)))
            self.rate_ix(self.rate)
            if self.playing: a.play_rate(slate.PLAYER_RATES[self.rate])
        else: return False
        return True


def clock(secs):   # "0:12", "12:05"
    s = int(round(secs))
    return "%d:%02d" % (s // 60, s % 60)


# ---- a voice call, as a screen ------------------------------------------------------------------------------------------
CALL_SPEEDS = [0.6, 0.8, 1.0, 1.2, 1.4, 1.6, 1.8, 2.0]   # (steps of 0.2, as the players')
STATE_WORD = {"starting": "Calling…", "ringing": "Ringing…", "listening": "Listening", "hearing": "Hearing you", "thinking": "Thinking…",
              "speaking": "Speaking: talk to cut in", "ending": "Ending…", "off": "Call"}
CALL_STATE = dict(STATE_WORD, speaking="Speaking")   # (the call's line at the foot: short)
HOT_CALL, HOT_SLOWER, HOT_FASTER, HOT_BTN0 = 9101, 9102, 9103, 9110
LINE_PT, BUB_PX, BUB_PY, TAIL_H, GAP = 9.0, 18.0, 10.0, 16.0, 18.0   # (LINE_PT: the Agent's chat's size)
ROW_Y = HEADER_H + 16
BTN_H = 64.0


class CallScreen(Screen):
    """A spoken call through the headset (slate's app.call), as a screen laid out like the Agent's call: in a call the
    header is ‹ End (bold, in a pill: it hangs up), the title and the voice ▾ (the Agent's read-aloud voice and speed:
    the call speaks in it, its speed changed there is the call's from the next sentence); what was said fills the
    screen (the user's words in a dotted bubble, Claude's as text, a button's note in grey); at the foot the buttons
    (typed turns), a line of what the call is doing with Push to talk at its right (a small button), and the voice's
    glyph: with push to talk the glyph is held to talk (its lift: the words come back into the bubble, not answered;
    again and again, then Send beside it answers them). Out of a call: Call at the foot. Opening the screen starts the
    call; ‹ End, Apps or the Kindle asleep ends it.

    Set (class attributes, or in __init__ before it is entered):
      title         the header
      instructions  who Claude is and what the call is for (how to talk on a call it knows already)
      opening       a stage direction, not shown: Claude speaks first    | first: a first turn as if the user said it
      model         a model's id ("claude-opus-5-5", one of the Studio's); None: the Studio's default (Qwen4 MoE)
      buttons       [(label, the typed turn it sends, the note shown for it)], three at most
      tools         Claude tool definitions; each call comes to on_tool()      can_end: Claude may hang up itself
      log_dir       a folder in app.data for a file per call (a line for each thing said, as it comes); None: none kept
      meta          what the call's file says first, besides the model and when it started
      preview       [[who, text]…], who "you" | "agent" | "note": shown in previews (shots, the guide, a check) with no call
      panel_h       the height of a band of the app's own under the header (a card, a board, a score): draw_panel()
                    draws it. 0: none
      voice_input   True: the glyph and push to talk (a call with Claude); False: neither (a Studio voice's: Talk)
    Override:
      on_tool(name, input) -> the tool's answer (a sentence for Claude), or an agentkit.Later when it must wait for it
      on_said(who, text)   each thing said, whole ("you", "agent", "note"): for an app that does more than keep it
      draw_panel(d, x, y, w, h)   the band, drawn from the app's state at every draw (a tool changed it: drawn again)
      on_tap(hot, e)       a tap on a touch area of the app's own (ids 1–8999), in the band
      place()              who is called: Claude with the words above; a Studio voice (app.talk) for a screen that
                           replaces it (Talk); speed_pill(d, x, y, w, h): what is drawn after the header's title (the
                           voice ▾), or at the foot for a call without voice_input (Talk: Mute)"""
    moves = True                                  # (a finger down on the glyph and its lift: push to talk)
    title: str = "Call"                           # the header
    instructions: str = ""                        # who Claude is and what the call is for
    opening: str | None = None                    # a stage direction, not shown: Claude speaks first
    first: str | None = None                      # … or a first turn as if the user said it
    model: str | None = None                      # a model's id; None: the Studio's default (never a paid one by itself)
    buttons: "tuple[CallButton, ...] | list[CallButton]" = ()   # the buttons at the foot, three at most
    tools: "list[dict] | None" = None             # Claude tool definitions; each call comes to on_tool()
    can_end: bool = False                         # Claude may hang up itself
    log_dir: str | None = "sessions"              # a folder in app.data for a file per call; None: none kept
    meta: "dict | None" = None                    # what the call's file says first, besides the model and when it started
    preview: "tuple | list" = ()                  # [[who, text], …], who "you" | "agent" | "note": shown with no call (shots, the guide, a check)
    panel_h: float = 0                            # a band of the app's own under the header, this high (draw_panel); 0: none
    voice_input: bool = True                      # the glyph and push to talk (False: a Studio voice's call)
    idle_hint = "Tap to call again"
    state_words: "dict[str, str]" = {}            # a state's word on the screen, where the app says it otherwise ({"speaking": "Speaking"})

    # ---- what the app overrides ----
    def on_tool(self, name: str, inp: dict) -> str: return "That can't be done here."   # (the result's text, for Claude)
    def on_said(self, who: str, text: str) -> None: pass                               # (who: "you" | "agent" | "note")
    def draw_panel(self, d: Draw, x: float, y: float, w: float, h: float) -> None: pass   # (the app's band: panel_h high)
    def on_tap(self, hot: int, e: Ev) -> None: pass                                    # (a touch area of the app's own)

    # ---- the call ----
    def enter(self):
        self.lines, self.state, self.note, self.turn, self.file = [], "off", "", None, None
        self.card, self.holding, self.pieces, self.draft, self.sending, self.gbox, self.vx = False, False, 0, None, False, None, 0.0
        if self.app.preview: self.lines, self.state = [list(l) for l in self.preview], "listening"
        else: self.start()

    def leave(self):   # (Back, Apps, the Kindle asleep: the call ends with its screen)
        if self.app.calling(): self.app.call_end()

    def settings(self, **kw) -> dict:   # (app.data/settings.json: push to talk; KW written)
        p = os.path.join(self.app.data, "settings.json")
        try:
            with open(p) as f: st = json.load(f)
        except (OSError, ValueError): st = {}
        if not isinstance(st, dict): st = {}
        if kw:
            st.update(kw)
            with open(p, "w") as f: json.dump(st, f)
        return st

    def ptt(self) -> bool: return bool(self.settings().get("ptt")) and self.voice_input

    def voice_now(self) -> "tuple[str | None, float]":   # (the Agent's read-aloud voice, a Studio one; its speed, 0.6–2)
        vid, _, r, rates = self.app.voice()
        f = rates[r] if 0 <= r < len(rates) else 1.0
        return (vid if vid and not vid.startswith("kindle:") else None), min(2.0, max(0.6, f))

    def start(self):
        a = self.app
        self.lines, self.note, self.turn, self.state = [], "", None, "starting"
        self.holding, self.pieces, self.draft, self.sending = False, 0, None, False
        self.file = None
        if self.log_dir:
            os.makedirs(os.path.join(a.data, self.log_dir), exist_ok=True)
            self.file = os.path.join(a.data, self.log_dir, time.strftime("%Y-%m-%d-%H%M%S.jsonl"))
            head = dict(self.meta or {}, model=self.model or "", started=time.strftime("%Y-%m-%d %H:%M"))
            with open(self.file, "w", encoding="utf-8") as f: f.write(json.dumps(head) + "\n")
        a.logm("%s: a call (%s)" % (a.id, self.title))
        self.place()

    def place(self):
        """The call itself is asked for (start() has cleared the screen and opened the call's file): Claude, with this
        screen's words. A screen that calls someone else (a Studio voice: app.talk) replaces this, with self.on_call
        as its `on`."""
        a = self.app
        voice, speed = self.voice_now()
        a.call(self.instructions, self.on_call, first=self.first, opening=self.opening, model=self.model, voice=voice,
               speed=speed, tools=self.tools, can_end=self.can_end, wave=self.voice_input, ptt=self.ptt())

    def keep(self, who, text):
        if self.file:
            with open(self.file, "a", encoding="utf-8") as f: f.write(json.dumps({"who": who, "text": text}, ensure_ascii=False) + "\n")
        self.on_said(who, text)

    def turn_over(self, cut=False):   # Claude's turn is whole (or was cut in on): kept
        if self.turn is None: return
        if cut: self.lines[self.turn][1] += " …"
        self.keep("agent", self.lines[self.turn][1])
        self.turn = None

    def draft_over(self):   # (push to talk: the words held, sent: kept as said)
        if self.draft is None: return
        self.keep("you", self.lines[self.draft][1])
        self.draft = None

    def on_call(self, what, v):
        a = self.app
        if what == "state":
            self.state, self.note = v, ""
            if v in ("listening", "hearing"): self.turn_over()
            if v == "thinking": self.draft_over(); self.sending = False
            elif v in ("speaking", "hearing"): self.sending = False
        elif what in ("you", "typed"):
            self.turn_over(); self.draft_over()
            if what == "you": self.lines.append(["you", v]); self.keep("you", v)   # (a typed turn is a button: its note is there already)
        elif what == "heard":   # (a held phrase's words: into the bubble that is open, not yet answered)
            self.pieces = max(0, self.pieces - 1)
            self.turn_over()
            if self.draft is not None and self.draft < len(self.lines): self.lines[self.draft][1] += " " + str(v)
            else: self.lines.append(["you", str(v)]); self.draft = len(self.lines) - 1
        elif what == "unheard":
            self.pieces = max(0, self.pieces - 1)
            if self.draft is None and self.pieces <= 0: self.sending = False
            self.note = "Nothing was heard: hold the dots while you speak"
        elif what == "agent":
            self.sending = False
            if self.turn is None: self.lines.append(["agent", v]); self.turn = len(self.lines) - 1
            else: self.lines[self.turn][1] += " " + v
        elif what == "cut": self.turn_over(cut=True)
        elif what == "tool":
            out = self.on_tool(v["name"], v["input"])
            if hasattr(out, "start"): out.start(lambda text, error=False, i=v["id"]: a.call_result(i, str(text or "")))   # (an agentkit.Later: answered when it has it)
            else: a.call_result(v["id"], str(out or ""))
        elif what == "err": self.note = str(v); self.sending = False
        elif what == "ending": self.state = "ending"
        elif what == "ended":
            self.turn_over(); self.draft_over()
            self.state, self.holding, self.pieces, self.sending = "off", False, 0, False
        if a.visible and a.top() is self: a.redraw(RD_FAST)

    def say(self, typed, note=""):
        """A typed turn in the call (a button's): answered aloud; NOTE shown in the conversation in its place."""
        self.turn_over(cut=self.state == "speaking")
        if note: self.lines.append(["note", note])
        self.keep("note", typed)
        self.app.call_say(typed)

    # ---- the screen ----
    def speed_pill(self, d, x, y, w, h):   # the voice ▾ (the Agent's: speaking head, ▾): its card has the speed and the voice
        d.round_rect(x, y, TTS_S + TTS_CARET, TTS_S, 16, BLACK)
        d.line(x + TTS_S, y + 14, x + TTS_S, y + TTS_S - 14, 1.5, GRAY)
        cx, cy = x + TTS_S + TTS_CARET / 2 - 2, y + TTS_S / 2 + 3
        d.polygon([cx - 9, cy - 5, cx + 9, cy - 5, cx, cy + 6], WHITE)
        d.glyph("speaking_head", x + TTS_S / 2, y + TTS_S / 2, TTS_S * 0.66, WHITE)
        d.hot(HOT_SLOWER, x, y, TTS_S + TTS_CARET, TTS_S, 16)   # (HOT_SLOWER opens the voice/speed ▾ card)

    def said_h(self, who, text, w):
        a = self.app
        lh = a.line_h(SANS, LINE_PT)
        if who == "you": return a.text_lines(SANS, LINE_PT, w * 0.8 - 2 * BUB_PX, text) * lh + 2 * BUB_PY + TAIL_H + GAP
        if who == "note": return a.line_h(SANS, 9) + GAP
        return a.text_lines(SANS, LINE_PT, w, text) * lh + GAP

    def state_line(self, pt: bool) -> str:
        if self.state == "starting": return self.state_words.get("starting") or STATE_WORD["starting"]
        if self.holding or self.state == "hearing": return self.state_words.get("hearing") or "Hearing you"
        if self.state == "thinking" or self.sending: return self.state_words.get("thinking") or "Thinking…"
        if pt and self.pieces: return "Writing out…"
        if pt and self.state == "listening": return "Hold below to talk"
        return self.state_words.get(self.state) or CALL_STATE.get(self.state, self.state)

    def draw(self, d):
        a = self.app
        d.clear(WHITE)
        on = self.state != "off"
        w = DW - 2 * MARGIN
        end = "Ending…" if self.state == "ending" else "End"
        if on: d.header_end(end)
        d.header(self.title)
        self.vx = (12 + 86 + a.text_w(BOLD, 11.5, end) + 20 if on else 76) + (a.text_w(SEMI, 15, self.title) + 16 if self.title else 0)
        if self.voice_input: self.speed_pill(d, self.vx, (HEADER_H - TTS_S) / 2 - 1, 150, TTS_S)   # (a Studio voice's: at the foot)
        top = HEADER_H + 14
        if self.panel_h > 0:   # the app's own band (a card, a board), what is said below it
            self.draw_panel(d, MARGIN, top, w, self.panel_h)
            top += self.panel_h + 14
        if self.note:
            n = a.text_lines(SANS, 9, w, self.note)
            d.text_wrap(SANS, 9, MARGIN, top, w, 2, 0, LEFT, DARK, self.note)
            top += min(n, 2) * a.line_h(SANS, 9) + 8
        gh = 7 * 12.0 + 24   # (the glyph: three rows of dots each side, in its frame)
        by = DH - 24 - gh
        self.gbox = None
        if on:
            pt = self.ptt()
            sy = by - 50 if self.voice_input else DH - 24 - 64 - 56
            if self.voice_input:
                held = self.holding or self.state == "hearing"
                if pt:
                    cols = int((w - 150 - 20 - 24) / 12)
                    gw = cols * 12 + 24
                    self.gbox = (MARGIN, by, gw, gh)
                    d.round_frame(MARGIN, by, gw, gh, 22, 7 if held else 2.5, BLACK)
                    d.vglyph(MARGIN + 12, by + 12, 3, cols)
                    can_send = (self.draft is not None or self.pieces > 0) and not self.sending and self.state != "ending"
                    sx = DW - MARGIN - 150
                    if can_send: d.button(HOT_CALL, sx, by, 150, gh, "Send", True)
                    else:
                        d.round_rect(sx, by, 150, gh, 18, WHITE)
                        d.round_frame(sx, by, 150, gh, 18, 2, LIGHT)
                        d.text_box(SEMI, 13, sx + 8, by, 150 - 16, gh, CENTRE, GRAY, "Send")
                else: d.vglyph((DW - 624) / 2, by + 12, 3, 0)
                label = "Push to talk: On" if pt else "Push to talk: Off"
                pw, ph = a.text_w(SANS, 8.5, label) + 36, 44.0
                px = DW - MARGIN - pw
                if pt: d.round_rect(px, sy + 1, pw, ph, ph / 2, BLACK)
                else: d.round_frame(px, sy + 1, pw, ph, ph / 2, 2, BLACK)
                d.text_box(SANS, 8.5, px, sy + 1, pw, ph, CENTRE, WHITE if pt else BLACK, label)
                d.hot_shape(HOT_FASTER, px - 10, sy - 9, pw + 20, ph + 20, px, sy + 1, pw, ph, ph / 2)   # (HOT_FASTER: Push to talk)
                d.text_box(SEMI, 10, MARGIN, sy, px - MARGIN - 12, 44, LEFT, BLACK, self.state_line(pt))
            else:   # (a Studio voice: no glyph; speed_pill's own control at the foot: Talk's Mute)
                d.text_box(SEMI, 10, MARGIN, sy, w, 44, LEFT, BLACK, self.state_line(False))
                self.speed_pill(d, MARGIN, DH - 24 - 64, w, 64)
            bottom = sy - 18
        else:   # Call, where the glyph is in a call
            d.round_rect(MARGIN, by, w, gh, 22, WHITE)
            d.round_frame(MARGIN, by, w, gh, 22, 3, BLACK)
            lw = a.text_w(BOLD, 14, "Call")
            ix = DW / 2 - (lw + 70) / 2
            d.arc(ix + 22, by + gh / 2 + 4, 48 * 0.42, 48 * 0.16, 200, 340, BLACK)   # (a handset)
            d.disc(ix + 22 - 48 * 0.40, by + gh / 2 + 4 - 48 * 0.12, 48 * 0.13, BLACK)
            d.disc(ix + 22 + 48 * 0.40, by + gh / 2 + 4 - 48 * 0.12, 48 * 0.13, BLACK)
            d.text_box(BOLD, 14, ix + 70, by, lw + 10, gh, LEFT, BLACK, "Call")
            d.hot_shape(HOT_CALL, MARGIN, by - 10, w, gh + 20, MARGIN, by, w, gh, 22)
            bottom = by - 20
        btns = list(self.buttons)[:3]
        if btns:   # the buttons, over the foot
            bby = bottom - BTN_H
            bw = (w - 16 * (len(btns) - 1)) / len(btns)
            for i, b in enumerate(btns):
                d.small_button(HOT_BTN0 + i, MARGIN + i * (bw + 16), bby, bw, BTN_H, b[0])
            bottom = bby - 16
        d.hline(MARGIN, DW - MARGIN, top - 7, 1, LIGHT)
        # what was said, the newest at the foot: from it back as many as fit whole; a long one alone: its end
        show_think = self.state == "thinking" or (self.sending and on and self.state != "ending")
        shown = list(self.lines) + ([["think", "Thinking…"]] if show_think else [])
        fit, need = [], 0.0
        for who, text in reversed(shown):
            h = self.said_h(who, text, w)
            if need + h > bottom - top:
                if not fit and who == "agent":   # (one long answer: its last lines)
                    n = int((bottom - top - GAP) / a.line_h(SANS, LINE_PT))
                    fit.append((who, last_lines(a, SANS, LINE_PT, text, w, n), n * a.line_h(SANS, LINE_PT) + GAP))
                break
            fit.append((who, text, h)); need += h
        y = bottom - need if fit and need < bottom - top else top
        for who, text, h in reversed(fit):
            if who == "you":
                tw = w * 0.8 - 2 * BUB_PX
                bw2 = min(a.text_w(SANS, LINE_PT, text), tw) + 2 * BUB_PX
                bx = DW - MARGIN - bw2
                d.bubble(bx, y, bw2, h - GAP - TAIL_H, 20)
                d.text_wrap(SANS, LINE_PT, bx + BUB_PX, y + BUB_PY, bw2 - 2 * BUB_PX + 1, 0, 0, LEFT, BLACK, text)
            elif who == "note": d.text_box(SANS, 9, MARGIN, y, w, a.line_h(SANS, 9), CENTRE, GRAY, text)
            elif who == "think": d.text(SANS, LINE_PT, MARGIN, y, DARK, text)
            else: d.text_wrap(SANS, LINE_PT, MARGIN, y, w, 0, 0, LEFT, BLACK, text)
            y += h
        if self.card: voice_card(d, a, self.vx + TTS_S + TTS_CARET / 2)

    def in_glyph(self, e) -> bool:
        g = self.gbox
        x, y = getattr(e, "x0", e.x), getattr(e, "y0", e.y)
        return bool(g) and g[0] <= x < g[0] + g[2] and g[1] <= y < g[1] + g[3]

    def event(self, e):
        a = self.app
        live = a.calling() and self.state not in ("starting", "ending", "off")
        if e.type == "down":   # push to talk: a finger on the glyph talks
            if live and self.ptt() and not self.card and self.in_glyph(e):
                self.holding = True
                a.call_talk()
                a.logm("%s: held to talk" % a.id)
                a.redraw(RD_FAST)
            return
        if e.type == "up":   # … its lift writes it out (the words join the bubble)
            if self.holding:
                self.holding = False
                if a.calling(): a.call_pause(); self.pieces += 1
                a.redraw(RD_FAST)
            return
        if e.type == "move": return
        typ = e.type
        if typ == "hold":   # (a long press on a button is its tap; on the glyph, the hold above)
            if self.holding or self.in_glyph(e): return
            typ = "tap"
        if typ != "tap": return   # (only ‹ End hangs up or goes back; swipes do nothing)
        if self.card:   # the voice ▾'s card: its taps, a tap beside it closes it
            if voice_card_tap(a, e.hot, self.voice_changed): a.redraw(RD_FAST); return
            self.card = False
            a.redraw(RD_FAST)
            return
        if e.hot == HOT_BACK:   # (‹ End hangs up; out of a call, back)
            if self.state != "off":
                if self.state != "ending": a.call_end()
                a.redraw(RD_FAST)
            else: a.pop()
            return
        if e.hot == HOT_SLOWER: self.card = True; a.redraw(RD_FAST); return
        if e.hot == HOT_FASTER and self.state != "off":   # Push to talk on or off: the call's at once, kept
            on = not self.ptt()
            self.settings(ptt=on)
            a.call_ptt(on)
            a.logm("%s: push to talk %s" % (a.id, "on" if on else "off"))
            a.redraw(RD_FAST); return
        if e.hot == HOT_CALL:
            if self.state == "off": self.start()
            elif live and self.ptt() and (self.draft is not None or self.pieces) and not self.sending:   # Send: all that was said, answered
                self.sending = True
                a.call_send()
                a.logm("%s: send" % a.id)
            a.redraw(RD_FAST); return
        i = e.hot - HOT_BTN0
        if 0 <= i < len(self.buttons):
            if a.calling() and self.state not in ("starting", "ending"): self.say(self.buttons[i][1], self.buttons[i][2])
            else: self.note = "Call first: the buttons speak to the call"
            a.redraw(RD_FAST)
        elif 0 < e.hot < 9000: self.on_tap(e.hot, e)

    def voice_changed(self) -> None:   # (the card's speed: the call's from its next sentence)
        if self.app.calling(): self.app.call_speed(self.voice_now()[1])


def voice_card(d: Draw, app, ax: float) -> None:
    """The read-aloud ▾'s card (the Agent's) under AX, the ▾'s middle: the reading speed, − 1.2× +; the voice, › its
    picker. A tap is voice_card_tap's; d.hot_plain behind it: a tap beside it closes it."""
    _, name, r, rates = app.voice()
    x, y, cx = max(MARGIN - 10, min(ax - SP_W / 2, DW - MARGIN + 10 - SP_W)), HEADER_H + 4, ax - 2
    d.hot_plain(HOT_ART_CARD, 0, HEADER_H, DW, DH - HEADER_H)
    d.round_rect(x, y, SP_W, SP_H - 4, 22, WHITE)
    d.round_frame(x, y, SP_W, SP_H - 4, 22, 3, BLACK)
    d.polygon([cx - 14, y + 2, cx + 14, y + 2, cx, y - 10], BLACK)
    d.text_box(SEMI, 9, x + 24, y + 10, SP_W - 48, 40, LEFT, DARK, "Reading speed")
    px, ry, hh, seg = x + (SP_W - SP_PILL_W) / 2, y + 84, 64.0, 56.0
    lo, hi = r > 0, r + 1 < len(rates)
    d.round_frame(px, ry - hh / 2, SP_PILL_W, hh, hh / 2, 2.5, BLACK)
    d.line(px + seg, ry - 18, px + seg, ry + 18, 1.5, LIGHT)
    d.hline(px + 18, px + 40, ry, 4, BLACK if lo else LIGHT)
    fx = px + SP_PILL_W
    d.line(fx - seg, ry - 18, fx - seg, ry + 18, 1.5, LIGHT)
    d.hline(fx - 40, fx - 18, ry, 4, BLACK if hi else LIGHT)
    d.line(fx - 29, ry - 11, fx - 29, ry + 11, 4, BLACK if hi else LIGHT)
    d.text_box(SEMI, 10.5, px + seg, ry - 25, SP_PILL_W - 2 * seg, 50, CENTRE, BLACK, "%g×" % (rates[r] if 0 <= r < len(rates) else 1))
    d.hot(HOT_ART_SLOWER, px - 10, ry - hh / 2 - 10, seg + 20, hh + 20, 0)
    d.hot(HOT_ART_FASTER, fx - seg - 10, ry - hh / 2 - 10, seg + 20, hh + 20, 0)
    vy = y + 150
    d.hline(x + 20, x + SP_W - 20, vy - 8, 1.5, LIGHT)
    d.text_box(SEMI, 9, x + 24, vy, 100, 64, LEFT, DARK, "Voice")
    d.text_box(SEMI, 10.5, x + 110, vy, SP_W - 160, 64, RIGHT, BLACK, name)
    d.text_box(SEMI, 12, x + SP_W - 46, vy, 22, 64, RIGHT, BLACK, "›")
    d.hot(HOT_ART_VOICE, x + 8, vy - 4, SP_W - 16, 72, 16)


def voice_card_tap(app, hot: int, changed: "Callable[[], None] | None" = None) -> bool:
    """A tap on voice_card's −, + or Voice (the card stays: True); anything else: False (close it)."""
    if hot in (HOT_ART_SLOWER, HOT_ART_FASTER):
        _, _, r, rates = app.voice()
        r2 = r + (1 if hot == HOT_ART_FASTER else -1)
        if 0 <= r2 < len(rates):
            app.voice_rate(r2)
            if changed: changed()
        return True
    if hot == HOT_ART_VOICE:
        app.voice_pick(None)
        return True
    return False


def last_lines(a, font, pt, text, w, n):
    """TEXT's end that fits N lines W wide (a long answer: the words being said now)."""
    if a.text_lines(font, pt, w, text) <= n: return text
    words = text.split(" ")
    lo, hi = 0, len(words)
    while lo < hi:   # (the fewest words cut from the front)
        m = (lo + hi) // 2
        if a.text_lines(font, pt, w, "… " + " ".join(words[m:])) <= n: hi = m
        else: lo = m + 1
    return "… " + " ".join(words[lo:])


# ---- an article, read in pages ----------------------------------------------------------------------------------------
# Paged article reader: faint centered title above the text, top-bar read-aloud button (speaking head + ▾ speed/voice,
# underlining the sentence being said), Aa typography sheet (size, bold, font, spacing, margins, align), contents/page
# jump, and Ask (opens the Agent's book chat with the full article as context).
HOT_ART_PREV, HOT_ART_NEXT, HOT_ART_AA, HOT_ART_ASK, HOT_ART_LISTEN, HOT_ART_PAGE = 9400, 9401, 9402, 9403, 9404, 9405
HOT_ART_GOTO, HOT_ART_LINK0 = 9408, 9420   # (links: 9420–9499)
HOT_ART_TTS_MORE, HOT_ART_SLOWER, HOT_ART_FASTER, HOT_ART_VOICE, HOT_ART_CARD = 9500, 9501, 9502, 9503, 9504
HOT_ART_SHEET, HOT_ART_SIZE, HOT_ART_BOLD = 9510, 9511, 9512
HOT_ART_FONT0, HOT_ART_SPACING0, HOT_ART_MARGIN0, HOT_ART_ALIGN0 = 9520, 9530, 9540, 9550
ART_SIZES: "tuple[float, ...]" = (9.0, 10.0, 10.5, 11.0, 12.0, 12.5, 13.5, 15.0, 17.0)   # Aa's sizes (the body's)
ART_MARGINS: "tuple[float, ...]" = (22.0, 44.0, 76.0)   # Aa's margins: Narrow, Normal, Wide (each side)
ART_X, ART_W = 44.0, DW - 88.0                     # the text's column at Normal margins
ART_BAR_Y = HEADER_H + 7.0                          # how far in: a thin bar just under the header (as Read Along's), its % at the right
ART_TITLE_Y = HEADER_H + 14.0                       # the faint title's band (34 high), the % at its right
ART_TOP, ART_FOOT = HEADER_H + 56.0, DH - 78.0      # the text's band on a page
ART_SHEET_ROW = 84.0                                # Aa's sheet: a row's height (six rows)
ART_SHEET_Y = DH - 6 * ART_SHEET_ROW - 40.0         # … its top edge
_READER_FILE = ".reader.json"                       # in app.data: the type chosen, and each article's place
TTS_S, TTS_CARET = 60.0, 44.0                       # the read-aloud button (the Agent's): its square, the ▾ it grows when on
SP_W, SP_H, SP_PILL_W = 330.0, 236.0, 230.0         # … the card under the ▾: speed, then voice


class ReadState(TypedDict):
    """Where the reader is in an article (ArticleScreen.progress): for a list's row ("Page 3 of 9", "Finished")."""
    started: bool    # it was opened
    page: int        # the page it was left at (0 the first)
    pages: int       # how many it had then (at the size then)
    done: bool       # its last page was reached


class ReaderType(TypedDict):
    """How articles are set (Aa, the same for every article of the app; the Reader's choices)."""
    pt: float        # the body's size (one of ART_SIZES)
    bold: int        # 0–4: the text drawn heavier
    serif: int       # 1 serif, 0 sans
    spacing: int     # 0 tight, 1 normal, 2 loose
    margin: int      # 0 narrow, 1 normal, 2 wide
    justify: int     # 1 justified, 0 left


TYPE_DEFAULT: ReaderType = {"pt": 12.5, "bold": 0, "serif": 1, "spacing": 1, "margin": 1, "justify": 1}


def _reader(app: "slate.App") -> dict:
    try:
        with open(os.path.join(app.data, _READER_FILE), encoding="utf-8") as f: d = json.load(f)
        return d if isinstance(d, dict) else {}
    except (OSError, ValueError): return {}


def _reader_save(app: "slate.App", d: dict) -> None:
    p = os.path.join(app.data, _READER_FILE)
    try:
        with open(p + ".new", "w", encoding="utf-8") as f: json.dump(d, f)
        os.replace(p + ".new", p)
    except OSError as e: slate.log("reader: can't keep the place: %s" % e)


def reader_type(app: "slate.App", default: "ReaderType | None" = None) -> ReaderType:
    """The type articles are set in, in this app (Aa's choices; DEFAULT or the Reader's defaults until one is made)."""
    d = _reader(app)
    base = default if default is not None else TYPE_DEFAULT
    t = dict(base)
    got = d.get("type") if isinstance(d.get("type"), dict) else {}
    if "pt" in d and "pt" not in got: got = dict(got, pt=d["pt"])   # (older .reader.json files stored top-level "pt" alone)
    for k, v in got.items():
        if k in t and isinstance(v, (int, float)): t[k] = v
    t["pt"] = float(t["pt"]) if 8 <= float(t["pt"]) <= 24 else float(base["pt"])
    for k, hi in (("bold", 4), ("serif", 1), ("spacing", 2), ("margin", 2), ("justify", 1)): t[k] = max(0, min(hi, int(t[k])))
    return t  # type: ignore[return-value]


def type_style(t: ReaderType) -> int:
    """A ReaderType as d.rich's STYLE."""
    return ((slate.RICH_SERIF if t["serif"] else 0) | (slate.RICH_JUSTIFY if t["justify"] else 0)
            | (slate.RICH_TIGHT, 0, slate.RICH_LOOSE)[t["spacing"]] | 16 * t["bold"])


def keep_links(md: str, keep: "Callable[[str], bool]") -> str:
    """MD with only the links KEEP(address) says yes to; every other [words](address) made its words. For an
    ArticleScreen whose follow() opens only some (the site's own articles): those are underlined and tappable, the
    rest read as text.  md = kit.keep_links(md, lambda u: "/Press-Release-View/" in u)"""
    return re.sub(r"(?<!!)\[([^\]]*)\]\(([^)\s]*)(?:\s+\"[^\"]*\")?\)", lambda m: m.group(0) if keep(m.group(2)) else m.group(1), md)


def _plain(md: str) -> str:
    """A heading's words without its Markdown."""
    s = re.sub(r"!\[[^\]]*\]\([^)]*\)", "", md)
    s = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", s)
    return " ".join(s.replace("**", "").replace("__", "").replace("`", "").replace("*", "").replace("\\", "").split())


_SENT_END = re.compile(r"[.!?…][\"'”’)\]]*$")
_NOT_END = re.compile(r"^(?:[A-Z]|Mr|Mrs|Ms|Dr|St|Jr|Sr|vs|e\.g|i\.e|cf|al|No|Fig|U\.S|U\.K)\.$")


def sentences(words: "list[tuple]") -> "list[list[int]]":
    """slate's rich_words() grouped into sentences: [[word indexes], …]. A sentence ends at . ! ? (a quote or bracket
    after it), at a paragraph's or a heading's end, or after 60 words."""
    out: "list[list[int]]" = []
    cur: "list[int]" = []
    for i, w in enumerate(words):
        cur.append(i)
        nxt = words[i + 1] if i + 1 < len(words) else None
        if nxt is not None and nxt[4] == "": continue   # (glued to the next: the same word)
        text = "".join(words[k][5] for k in cur[-3:])
        end = nxt is None or (_SENT_END.search(text) is not None and not _NOT_END.match(w[5]))
        if nxt is not None and not end:
            if nxt[1] - w[1] > 1.7 * w[3] or abs(nxt[3] - w[3]) > 0.12 * w[3]: end = True   # (a paragraph's gap; a heading)
            elif len(cur) >= 60: end = True
        if end: out.append(cur); cur = []
    if cur: out.append(cur)
    return out


class ArticleScreen(KitScreen):
    """A long text read as a book's pages, never scrolled: an article, a post, a chapter, an AI's long answer. Every
    site app's reader is this one, so they look and work the same:

        self.app.push(kit.ArticleScreen, md, title, key)                         # read it
        self.app.push(kit.ArticleScreen, md, title, key, self.follow)            # … its links tappable: follow(url)
        st = kit.ArticleScreen.progress(self.app, key)                           # for a list's row: "Page 3 of 9"

    MD: the text as Markdown (headings, **bold**, lists, quotes, [links](address), tables as rows). TITLE: shown faint
    and centred above the text on every page. KEY: what the place is kept under (the article's address or id: ""
    keeps nothing). FOLLOW(url): a tap on a link (the app decides: open another of its articles, or nothing); None:
    links are drawn but not tappable. ASK: the header's Ask (the Agent's chat about this text: ask_about()).
    HEADER: the header's own title ("" by default: the page's title is the faint one). URL: the text's address, for
    the Agent ("" : KEY, if it is one). AUTHOR: who wrote it (for the Agent).

    On the screen: the right half of the page (or a swipe left) is the next page, the left half (or a swipe right)
    the one before; the foot "N of M" opens the contents (the headings, each with its page; Go to page). The header:
    the read-aloud button (the Agent's speaking head: the Kindle's voice reads from this page through headphones, the
    sentence being said underlined, the pages turning as it goes; its ▾ the speed and the voice, the same as the
    Agent's), Aa (the type: size, bold, font, spacing, margins, align, for every article of the app; the place kept by
    how far in it is), Ask (the Agent opens over the app about this text: the whole of it goes with every question).
    The place, the type and which articles were finished are kept in the app's data (.reader.json)."""
    name = "article"
    app: "slate.App"
    swipe_back = False         # (a swipe right is the page before: Back is the header's ‹)
    default_type: "ReaderType | None" = None

    def __init__(self, app, md: str, title: str = "", key: str = "", follow: "Callable[[str], None] | None" = None,
                 ask: bool = True, header: str = "", url: str = "", author: str = "") -> None:
        KitScreen.__init__(self, app)
        self.md, self.title, self.key, self.follow, self.ask, self.header_title = md or "", title or "", key or "", follow, ask, header
        self.url = url or (key if key.startswith(("https://", "http://")) else "")
        self.author = author
        self.listening, self.note, self.card, self.sheet = False, "", False, False
        self.starts: list[float] = [0.0]
        self.height, self.page, self.texts, self.links = 0.0, 0, None, []
        self.ty: ReaderType = dict(TYPE_DEFAULT)  # type: ignore[assignment]
        self.queue: "list[dict]" = []   # (reading aloud: the sentences given to the voice, in order: parts())
        self.queued = 0             # the last page whose sentences are in the queue
        self.said_at = -1           # the sentence being said (-1: none)
        self.rate_gen = 0           # (the ▾'s speed taps: the last one restarts the sentence: rate_now)
        self.resume_after = False   # (a voice was picked while it read: it reads on once the sample is said)

    @staticmethod
    def progress(app: "slate.App", key: str) -> ReadState:
        """Where the reader left KEY's article (nothing yet: started False, page 0, pages 0)."""
        v = (_reader(app).get("at") or {}).get(key) if key else None
        if not isinstance(v, dict): return {"started": False, "page": 0, "pages": 0, "done": False}
        return {"started": True, "page": int(v.get("page", 0)), "pages": int(v.get("pages", 0)), "done": bool(v.get("done"))}

    # ---- the type and the pages ----
    def pt(self) -> float: return self.ty["pt"]
    def style(self) -> int: return type_style(self.ty)
    def col(self) -> "tuple[float, float]":
        """The text's column: (x, width)."""
        m = ART_MARGINS[self.ty["margin"]]
        return m, DW - 2 * m

    def enter(self) -> None:
        self.ty = reader_type(self.app, self.default_type)
        self.layout()
        v = (_reader(self.app).get("at") or {}).get(self.key) if self.key else None
        if isinstance(v, dict) and self.height > 0: self.page = self.page_at(float(v.get("frac", 0)) * self.height)
        self.keep()

    def layout(self) -> None:
        """The pages in the type now: each starts at the top of a line, as many lines as the band holds."""
        a, pt, (x, w), st = self.app, self.pt(), self.col(), self.style()
        cuts = a.rich_cuts(w, self.md, pt, 1.0, st)
        self.height = float(cuts[0]) if cuts else 0.0
        band, starts, prev = ART_FOOT - ART_TOP, [0.0], 0.0
        for t in sorted(float(c) for c in cuts[1:]) + [self.height]:
            if t - starts[-1] > band: starts.append(prev if prev > starts[-1] else t)
            prev = t
        if len(starts) > 1 and self.height - starts[-1] < 1: starts.pop()
        self.starts, self.texts = starts, None
        self.links = a.rich_links(w, self.md, pt, st) if self.follow else []

    def page_at(self, y: float) -> int:
        """The page that holds the line at Y (the text's own coordinates)."""
        n = 0
        while n + 1 < len(self.starts) and self.starts[n + 1] <= y + 0.5: n += 1
        return n

    def page_end(self, n: int) -> float:
        return self.starts[n + 1] if n + 1 < len(self.starts) else self.height + 1

    def page_texts(self) -> "list[str]":
        """Each page's words as plain text (the contents; what the Agent is told the reader sees)."""
        if self.texts is None:
            self.texts = self.app.rich_text(self.col()[1], self.md, self.pt(), self.starts + [self.height + 1], self.style())
        return self.texts

    def keep(self) -> None:
        if not self.key: return
        d = _reader(self.app)
        at = d.get("at") if isinstance(d.get("at"), dict) else {}
        old = at.get(self.key) if isinstance(at.get(self.key), dict) else {}
        n = len(self.starts)
        at[self.key] = {"frac": self.starts[self.page] / self.height if self.height else 0.0, "page": self.page, "pages": n,
                        "done": bool(old.get("done")) or self.page == n - 1}
        d["at"] = at
        _reader_save(self.app, d)

    def go(self, page: int, said: bool = False) -> None:
        page = max(0, min(page, len(self.starts) - 1))
        if page == self.page: return
        self.page = page
        self.keep()
        if self.listening and not said: self.say(fresh=True)
        self.app.redraw(RD_FAST)

    def set_type(self, **kw: Any) -> None:
        """Aa: another type, laid out again, the same place kept (how far in, not the page's number)."""
        y = self.starts[self.page] if self.starts else 0.0
        frac = y / self.height if self.height else 0.0
        self.ty.update(kw)  # type: ignore[typeddict-item]
        d = _reader(self.app)
        d["type"] = dict(self.ty)
        d.pop("pt", None)
        _reader_save(self.app, d)
        self.layout()
        self.page = self.page_at(frac * self.height)
        self.keep()
        if self.listening: self.say(fresh=True)
        self.app.redraw(RD_FAST)

    def set_pt(self, pt: float) -> None: self.set_type(pt=float(pt))

    # ---- reading aloud: one queue of sentences, pre-queuing the next page while this one plays for seamless page
    # turns; the sentence being said is underlined and the page turns on the voice's word mark, matching Read Along ----
    def parts(self, n: int, fresh: bool) -> "list[dict]":
        """Page N's sentences to say, each {"text", "page": N, "boxes": {page: [its words' boxes there]}, "mark": the
        UTF-8 byte its first word on page N + 1 starts at (None: all on N)}. A sentence that runs on to the next page
        is said whole here; one that began on the page before is that page's (FRESH: its end is said here too)."""
        lo = self.starts[n - 1] if n > 0 else 0.0
        hi = self.page_end(n + 1) if n + 1 < len(self.starts) else self.height + 1
        words = self.app.rich_words(self.col()[1], self.md, self.pt(), lo, hi, self.style())
        y0, y1 = self.starts[n], self.page_end(n)
        pg = [n if y0 - 0.5 <= wd[1] < y1 - 0.5 else n - 1 if wd[1] < y0 - 0.5 else n + 1 for wd in words]
        out: "list[dict]" = []
        for s in sentences(words):
            if pg[s[0]] > n: break
            if pg[s[0]] < n:   # (began on the page before)
                if not fresh: continue
                s = [k for k in s if pg[k] == n]
                if not s: continue
            text, boxes, mark = "", {}, None
            for k in s:
                w = words[k]
                t = w[5].replace("\\", "")
                if text and w[4]: text += " "
                if pg[k] > n and mark is None and text: mark = len(text.encode())
                text += t
                boxes.setdefault(pg[k], []).append((w[0], w[1], w[2], w[3]))
            if text.strip(): out.append({"text": text, "page": n, "boxes": boxes, "mark": mark})
        return out

    def _send(self, q: "list[dict]", append: bool) -> None:
        self.app.speak("", self.said, parts=[p["text"] for p in q], chosen=True, append=append,
                       marks=[(i, p["mark"]) for i, p in enumerate(q) if p["mark"]])

    def say(self, fresh: bool = False) -> None:
        """Read aloud from this page on (FRESH: from its first word, even one in a sentence the page before began)."""
        self.listening, self.note, self.said_at = True, "", -1
        if self.app._speak_btn is None: self.app.speak_buttons(self.button)
        n = self.page
        q = self.parts(n, fresh)
        while not q and n + 1 < len(self.starts): n += 1; q = self.parts(n, False)   # (a page no sentence starts on)
        self.queue, self.queued = q, n
        if not q: self.listening = False; return
        self._send(q, False)

    def queue_more(self) -> None:
        """The next page's sentences after the ones queued, while those are said: no pause between pages."""
        while self.queued + 1 < len(self.starts):
            self.queued += 1
            q = self.parts(self.queued, False)
            if q:
                self.queue += q
                self._send(q, True)
                return

    def said(self, what: str, v: object) -> None:
        if not self.listening: return
        k = int(v) if isinstance(v, (int, float)) else -1
        if what == "at" and 0 <= k < len(self.queue):
            self.said_at = k
            if self.note in ("Reconnecting headphones…", "No headphones connected"): self.note = ""
            if self.queue[k]["page"] > self.page: self.go(self.queue[k]["page"], said=True)
            if k >= len(self.queue) - 2: self.queue_more()
        elif what == "mark" and 0 <= k < len(self.queue):   # (the voice reached the next page's first word: turn to it)
            if self.queue[k]["page"] + 1 > self.page: self.go(self.queue[k]["page"] + 1, said=True)
        elif what == "wait":
            self.note = str(v)
        elif what == "err":
            self.listening, self.note, self.said_at = False, str(v), -1
        elif what == "end":
            self.said_at = -1
            if k == 1: self.listening = False   # (another sound took the headphones)
            elif self.queued + 1 < len(self.starts):   # (the queue ran dry before the next page was put after it)
                self.go(self.queued + 1, said=True)
                self.say()
            else: self.listening = False
        self.app.redraw(RD_FAST)

    def rate_now(self, g: int) -> None:
        """Apply another speed at once: the voice already synthesized queued sentences at the previous speed, so the
        sentence being said restarts from its start at the new speed, and the rest after it, once taps on − + stop for
        0.8 s."""
        if g != self.rate_gen or not self.listening or not 0 <= self.said_at < len(self.queue): return
        self.queue, self.said_at = self.queue[self.said_at:], -1
        self._send(self.queue, False)

    def button(self) -> None:
        """The headphones' Play/Pause: reading aloud pauses, and goes on from this page."""
        if self.listening: self.hush()
        else: self.say(fresh=True)
        self.app.redraw(RD_FAST)

    def hush(self) -> None:
        if self.listening: self.listening, self.said_at = False, -1; self.app.speak_stop()

    def leave(self) -> None:
        self.hush()
        if self.app._speak_btn == self.button: self.app.speak_buttons(None)

    def voice_picked(self, name: str) -> None:
        self.note = "Read aloud in %s" % name if name else ""
        if self.resume_after: self.app.after(3.5, self._read_on)
        self.app.redraw(RD_FAST)

    def _read_on(self) -> None:
        if self.resume_after and self.app.top() is self: self.resume_after = False; self.say(fresh=True); self.app.redraw(RD_FAST)

    # ---- the screen ----
    def tts_x(self) -> float: return 76 + (self.app.text_w(SEMI, 15, self.header_title) + 16 if self.header_title else 16)

    def draw_tts(self, d: Draw) -> None:
        x, y, on = self.tts_x(), (HEADER_H - TTS_S) / 2 - 1, self.listening
        if on:
            d.round_rect(x, y, TTS_S + TTS_CARET, TTS_S, 16, BLACK)
            d.line(x + TTS_S, y + 14, x + TTS_S, y + TTS_S - 14, 1.5, GRAY)
            cx, cy = x + TTS_S + TTS_CARET / 2 - 2, y + TTS_S / 2 + 3
            d.polygon([cx - 9, cy - 5, cx + 9, cy - 5, cx, cy + 6], WHITE)
            d.hot(HOT_ART_TTS_MORE, x + TTS_S, y, TTS_CARET, TTS_S, 16)
        else: d.round_frame(x, y, TTS_S, TTS_S, 16, 2.5, BLACK)
        d.glyph("speaking_head", x + TTS_S / 2, y + TTS_S / 2, TTS_S * 0.66, WHITE if on else BLACK)
        d.hot(HOT_ART_LISTEN, x, y, TTS_S, TTS_S, 16)

    def header_buttons(self) -> "list[tuple[str, int]]":
        return [("Aa", HOT_ART_AA)] + ([("Ask", HOT_ART_ASK)] if self.ask else [])

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header_n(self.header_title, self.header_buttons())
        self.draw_tts(d)
        n = len(self.starts)
        y0, y1 = self.starts[self.page], self.page_end(self.page)
        x, w = self.col()
        if not self.sheet:
            d.hot_plain(HOT_ART_PREV, 0, HEADER_H, DW / 2, ART_FOOT - HEADER_H)
            d.hot_plain(HOT_ART_NEXT, DW / 2, HEADER_H, DW / 2, ART_FOOT - HEADER_H)
        frac = (self.page + 1) / n
        d.hline(ART_X, DW - ART_X, ART_BAR_Y + 1.5, 1.5, LIGHT)   # (reading progress bar along the top of the reading area,
        d.fill_rect(ART_X, ART_BAR_Y, (DW - 2 * ART_X) * frac, 4, DARK)   # with percentage on the right, matching Read Along)
        pc = "%d%%" % round(100 * frac)
        pw = self.app.text_w(SANS, 9.5, pc)
        d.text_box(SANS, 9.5, DW - ART_X - pw, ART_TITLE_Y, pw, 34, RIGHT, GRAY, pc)
        top_line = self.note or self.title
        if top_line: d.text_box(SANS, 9.5, ART_X + pw + 16, ART_TITLE_Y, ART_W - 2 * pw - 32, 34, CENTRE, DARK if self.note else GRAY, top_line)
        d.rich(x, ART_TOP, w, self.md, self.pt(), y0, y1, self.style())
        if self.listening and 0 <= self.said_at < len(self.queue):   # (the sentence being said: underlined, a line at a time)
            lines: "dict[float, list[float]]" = {}
            for bx, by, bw, bh in self.queue[self.said_at]["boxes"].get(self.page, []):
                l = lines.setdefault(round(by, 1), [bx, bx + bw, bh])
                l[0], l[1], l[2] = min(l[0], bx), max(l[1], bx + bw), max(l[2], bh)
            for by, (lx0, lx1, bh) in lines.items(): d.hline(x + lx0, x + lx1, ART_TOP + by - y0 + bh * 0.93, 2.5, BLACK)
        k = 0
        for (lx, ly, lw, lh, url) in self.links:
            if y0 - 0.5 <= ly < y1 - 0.5 and k < 80:
                d.hline(x + lx, x + lx + lw, ART_TOP + ly - y0 + lh * 0.9, 1.5, BLACK)   # (a link that can be followed: underlined)
                if not self.sheet: d.hot(HOT_ART_LINK0 + k, x + lx - 4, ART_TOP + ly - y0 - 4, lw + 8, lh + 8, 6)
                k += 1
        if self.sheet: self.draw_sheet(d); return
        label = "%d of %d" % (self.page + 1, n)
        bw = self.app.text_w(SANS, 10, label) + 60
        d.small_button(HOT_ART_PAGE, (DW - bw) / 2, DH - 62, bw, 52, label)
        if self.card: self.draw_card(d)

    def draw_card(self, d: Draw) -> None:
        """The ▾'s card (the Agent's): the reading speed, − 1.2× +; the voice, › its picker (kit's voice_card)."""
        voice_card(d, self.app, self.tts_x() + TTS_S + TTS_CARET / 2)

    # ---- Aa: the Reader's sheet over the page's foot ----
    def slider(self, d: Draw, id: int, x: float, y: float, w: float, h: float, n: int, sel: int, lo: str, hi: str,
               flo: int, fhi: int, plo: float, phi: float) -> None:
        lw, kn = 46.0, 20.0
        t0, t1, cy = x + lw + kn, x + w - lw - kn, y + h / 2
        d.text_box(flo, plo, x, y, lw, h, CENTRE, BLACK, lo)
        d.text_box(fhi, phi, x + w - lw, y, lw, h, CENTRE, BLACK, hi)
        kx = t0 + (t1 - t0) * sel / (n - 1 if n > 1 else 1)
        d.line(t0, cy, t1, cy, 4, LIGHT)
        d.line(t0, cy, kx, cy, 6, BLACK)
        for i in range(n): d.disc(t0 + (t1 - t0) * i / (n - 1), cy, 4, BLACK if i <= sel else GRAY)
        d.disc(kx, cy, kn, BLACK)
        d.disc(kx, cy, kn - 5, WHITE)
        d.hot(id, x + lw, y, w - 2 * lw, h, 0)

    @staticmethod
    def slider_stop(ex: float, x: float, w: float, n: int) -> int:
        t0, t1 = x + 46 + 20, x + w - 46 - 20
        return max(0, min(n - 1, round((ex - t0) / (t1 - t0) * (n - 1))))

    def draw_sheet(self, d: Draw) -> None:
        y0 = ART_SHEET_Y
        d.fill_rect(0, y0 - 24, DW, DH - y0 + 24, WHITE)
        d.hline(0, DW, y0 - 24, 2, BLACK)
        d.hot_plain(HOT_ART_SHEET, 0, y0 - 24, DW, DH - y0 + 24)   # (taps between the controls stay in the sheet)
        d.hot_plain(HOT_ART_CARD, 0, HEADER_H, DW, y0 - 24 - HEADER_H)   # (a tap above it closes it)
        lx, cx = MARGIN + 6, MARGIN + 170.0
        cw, h, t = DW - MARGIN - cx, 60.0, self.ty
        f = slate.SERIF if t["serif"] else SANS
        sizes = ART_SIZES
        i = min(range(len(sizes)), key=lambda k: abs(sizes[k] - t["pt"]))
        rows = [("Size %g" % t["pt"], None), ("Bold %d" % t["bold"] if t["bold"] else "Bold off", None),
                ("Font", (HOT_ART_FONT0, ["Sans", "Serif"], t["serif"])), ("Spacing", (HOT_ART_SPACING0, ["Tight", "Normal", "Loose"], t["spacing"])),
                ("Margins", (HOT_ART_MARGIN0, ["Narrow", "Normal", "Wide"], t["margin"])), ("Align", (HOT_ART_ALIGN0, ["Left", "Justified"], t["justify"]))]
        for r, (label, pill) in enumerate(rows):
            y = y0 + 4 + r * ART_SHEET_ROW
            d.text_box(SANS, 10, lx, y, 160, h, LEFT, DARK, label)
            if r == 0: self.slider(d, HOT_ART_SIZE, cx, y, cw, h, len(sizes), i, "A", "A", f, f, 8, 15)
            elif r == 1: self.slider(d, HOT_ART_BOLD, cx, y, cw, h, 5, t["bold"], "a", "a", f, BOLD, 12, 12)
            elif pill: d.segmented_pill(pill[0], cx, y, cw, h, pill[1], pill[2])

    def sheet_tap(self, hot: int, e: Ev) -> None:
        cx = MARGIN + 170.0
        cw = DW - MARGIN - cx
        if hot == HOT_ART_SIZE: self.set_type(pt=ART_SIZES[self.slider_stop(e.x, cx, cw, len(ART_SIZES))])
        elif hot == HOT_ART_BOLD: self.set_type(bold=self.slider_stop(e.x, cx, cw, 5))
        elif HOT_ART_FONT0 <= hot < HOT_ART_FONT0 + 2: self.set_type(serif=hot - HOT_ART_FONT0)
        elif HOT_ART_SPACING0 <= hot < HOT_ART_SPACING0 + 3: self.set_type(spacing=hot - HOT_ART_SPACING0)
        elif HOT_ART_MARGIN0 <= hot < HOT_ART_MARGIN0 + 3: self.set_type(margin=hot - HOT_ART_MARGIN0)
        elif HOT_ART_ALIGN0 <= hot < HOT_ART_ALIGN0 + 2: self.set_type(justify=hot - HOT_ART_ALIGN0)
        elif hot == HOT_ART_SHEET: return
        else:
            self.sheet = False   # (a tap above the sheet, or the header's: it closes)
            self.app.redraw(RD_FAST)

    def link_at(self, hot: int) -> str:
        y0, y1 = self.starts[self.page], self.page_end(self.page)
        on = [l for l in self.links if y0 - 0.5 <= l[1] < y1 - 0.5]
        i = hot - HOT_ART_LINK0
        return on[i][4] if 0 <= i < len(on) else ""

    def tap(self, hot: int, e: Ev) -> None:
        if self.card:
            self.card = False
            if hot == HOT_ART_SLOWER or hot == HOT_ART_FASTER:
                _, _, r, rates = self.app.voice()
                r2 = r + (1 if hot == HOT_ART_FASTER else -1)
                if 0 <= r2 < len(rates):
                    self.app.voice_rate(r2)
                    self.rate_gen += 1
                    g = self.rate_gen
                    self.app.after(0.8, lambda: self.rate_now(g))
                self.card = True
            elif hot == HOT_ART_VOICE:
                self.resume_after = self.listening
                self.hush()
                self.app.voice_pick(self.voice_picked)
            self.app.redraw(RD_FAST)
            return
        if self.sheet: self.sheet_tap(hot, e); return
        if hot == HOT_ART_NEXT: self.go(self.page + 1)
        elif hot == HOT_ART_PREV: self.go(self.page - 1)
        elif hot == HOT_ART_LISTEN:
            if self.listening: self.hush()
            else: self.say(fresh=True)
            self.app.redraw(RD_FAST)
        elif hot == HOT_ART_TTS_MORE:
            self.card = True
            self.app.redraw(RD_FAST)
        elif hot == HOT_ART_AA:
            self.sheet = True
            self.app.redraw(RD_FAST)
        elif hot == HOT_ART_PAGE: self.app.push(Contents, self)
        elif hot == HOT_ART_ASK:
            self.hush()
            ask_about(self.app, self.title, self.md, self.key, self.url, self.author)
        elif HOT_ART_LINK0 <= hot < HOT_ART_LINK0 + 80 and self.follow:
            url = self.link_at(hot)
            if url:
                self.hush()
                self.follow(url)

    def other(self, e: Ev) -> None:
        if self.sheet or self.card: return
        if e.type == "swipe" and e.dir == "l": self.go(self.page + 1)
        elif e.type == "swipe" and e.dir in ("r", "d"): self.go(self.page - 1)
        elif e.type == "key" and getattr(e, "key", "") in ("pagedown", "right"): self.go(self.page + 1)
        elif e.type == "key" and getattr(e, "key", "") in ("pageup", "left"): self.go(self.page - 1)

    def back(self) -> None:
        if self.sheet or self.card:
            self.sheet = self.card = False
            self.app.redraw(RD_FAST)
            return
        KitScreen.back(self)

    def event(self, e: Ev) -> None:   # (a swipe right is the page before here, not Back)
        if e.type == "swipe" and e.dir == "r" and not getattr(e, "kb", False) and not (self.sheet or self.card): self.go(self.page - 1); return
        KitScreen.event(self, e)


class Contents(ListScreen):
    """The foot's "N of M": the article's headings, each with its page (the one being read marked), and Go to page."""
    title = "Contents"

    def __init__(self, app, art: ArticleScreen) -> None:
        ListScreen.__init__(self, app)
        self.art = art

    def enter(self) -> None:
        ListScreen.enter(self)
        heads, texts, at = [], self.art.page_texts(), 0
        norm = [" ".join(t.split()).lower() for t in texts]
        for line in self.art.md.split("\n"):
            m = re.match(r"^(#{1,4})\s+(.+)$", line.strip())
            if not m: continue
            h = _plain(m.group(2))
            if not h: continue
            key = h.lower()[:40]
            p = next((k for k in range(at, len(norm)) if key in norm[k]), None)
            if p is None: continue
            at = p
            heads.append((h, p, len(m.group(1))))
        self.rows = [("Beginning", 0, 1)] + heads

    def header_title(self) -> str: return "Page %d of %d" % (self.art.page + 1, len(self.art.starts))
    def buttons(self): return [("Go to page", HOT_ART_GOTO)]
    def items(self): return self.rows
    def row_h(self, item) -> float: return 84.0

    def draw_row(self, d: Draw, item, y: float, h: float) -> None:
        text, page, level = item
        here = page <= self.art.page and all(not (page < p <= self.art.page) for _, p, _ in self.rows)
        x = MARGIN + 24 * (level - 1)
        d.text_box(BOLD if here else SANS, 12, x, y, DW - x - MARGIN - 90, h, LEFT, BLACK, text)
        d.text_box(SANS, 11, DW - MARGIN - 90, y, 90, h, RIGHT, GRAY, str(page + 1))
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, LIGHT)

    def on_row(self, item) -> None:
        self.app.pop()
        self.art.go(item[1])

    def on_button(self, id: int) -> None:
        if id == HOT_ART_GOTO: self.app.push(GoToPage, self.art, self)


class GoToPage(KitScreen):
    """A page's number typed (1 to the last)."""
    name = "go_to_page"
    _n = [0]

    def __init__(self, app, art: ArticleScreen, contents: "Contents | None" = None) -> None:
        KitScreen.__init__(self, app)
        self.art, self.contents = art, contents
        GoToPage._n[0] += 1
        self.ed, self.bad = "goto-%d" % GoToPage._n[0], False

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Go to page", "Go", HOT_ART_GOTO)
        d.text_box(SANS, 10, MARGIN, HEADER_H + 20, DW - 2 * MARGIN, 40, LEFT, DARK if self.bad else GRAY,
                   "A number from 1 to %d" % len(self.art.starts))
        d.round_frame(MARGIN - 10, HEADER_H + 70, DW - 2 * MARGIN + 20, 76, 14, 2.5, BLACK)
        d.editor(self.ed, MARGIN, DW - 2 * MARGIN, 13, HEADER_H + 84, HEADER_H + 140, HEADER_H + 140, kb=True, text="", single=1)

    def finish(self, text: str) -> None:
        try: n = int(text.strip())
        except ValueError: n = 0
        if not 1 <= n <= len(self.art.starts):
            self.bad = True
            self.app.redraw(RD_FAST)
            return
        self.app.pop()
        if self.contents is not None and self.app.top() is self.contents: self.app.pop()
        self.art.go(n - 1)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_ART_GOTO: self.finish(self.app.text or "")

    def other(self, e: Ev) -> None:
        if e.type == "enter": self.finish(e.text or "")


# ---- asking the Agent about a text (the article as its context) ----
def ask_about(app: "slate.App", title: str, md: str, key: str = "", url: str = "", author: str = "") -> None:
    """Questions about a text answered by the slate's Agent, the whole text as its context: any app's reading matter
    (an article, a note, a book's chapter) gets this with one call. The Agent opens over the app in its book chat,
    TITLE where a book's title would be, a few questions to start with (Summarize, Key points…), typed or dictated;
    the whole text goes with every question. The last chat about the same KEY (the article's address) comes back;
    ‹ returns to the app. URL, AUTHOR: told to the Agent. app.chat_about() is the call underneath."""
    app.chat_about(title or "This text", md, key or url or title, url, author)


# ---- a site's articles: a generic offline blog/site library -----------------------------------------------------------
# Unread article titles are bold and read titles are regular weight, matching Papers.
class LibraryPost(TypedDict, total=False):
    """One of the site's articles in kit.Library's list (library.json)."""
    url: str
    title: str       # the article's own once it was fetched; the feed's (or the address's words) before
    date: str        # "2024-10-11" or "2024-10" ("" not known)
    author: str
    minutes: int     # its length in minutes of reading (0: not fetched yet)
    kept: str        # the file its text is kept in (articles/…json, in app.data); "" not fetched yet
    new: bool        # it came at the latest Refresh (a dot, till it is opened)
    order: int       # where the site listed it (the feed's or the sitemap's order: newest first)
    summary: str     # the feed's lines about it ("" none): shown when the article can't be got
    html: str        # a full-text feed's article (then nothing is fetched for it): dropped once kept


HOT_LIB_REFRESH = 9600
LIB_WIFI_WAIT: float = float(os.environ.get("VIBE_WIFI_WAIT", "40"))   # seconds a fetch waits for Wi-Fi before it tries anyway (the Mac's tests: 0)
_MONTHS = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"]


def date_label(iso: str) -> str:
    """"2024-10-11" → "Oct 11, 2024"; "2024-10" → "Oct 2024"; "" → ""."""
    m = re.match(r"(\d{4})-(\d{2})(?:-(\d{2}))?", iso or "")
    if not m or not 1 <= int(m.group(2)) <= 12: return ""
    return "%s %d, %s" % (_MONTHS[int(m.group(2)) - 1], int(m.group(3)), m.group(1)) if m.group(3) else "%s %s" % (_MONTHS[int(m.group(2)) - 1], m.group(1))


class Library(ListScreen):
    """A website's articles, newest first, kept to be read with no internet: the list every blog or news app is. Each
    row: the title, bold until the article is opened (as Papers' are), a dot when it is new since the last Refresh;
    under it the date, its minutes of reading and where the reader is ("Page 3 of 9", "Finished"). A tap opens it in
    kit.ArticleScreen; its links to the site's other articles open those, the rest read as words. Refresh (and the
    first opening) finds the site's articles (web.posts: its feed, else its sitemap, else its page's links) and keeps
    the newest KEEP_AHEAD of them; any other is fetched when tapped. An app is this, with the site's address:

        class Home(kit.Library):
            title = "Dario Amodei"
            site = "https://darioamodei.com"
        class Dario(kit.App):
            id = "dario"
            home = Home

    Override for a site that needs it: ROOT (where the article is in its page: web.html_to_md's ROOT), PAID ("ask":
    a site that refuses programs read through the search service, if the user says yes), find(done) (the site's own
    list: DONE(web.Posts)), fetch(post, done) (DONE(web.Article)), follows(url) (which links open inside), tidy(article)
    (the text changed before it is kept: a site's leftovers taken out). KEEP_AHEAD 0: nothing fetched until it is
    tapped (a site read through the paid search service)."""
    title = "Articles"
    site = ""                      # the site's address (its home page, or its feed's)
    root = ""                      # where the article is in its page ("" guessed)
    paid = "never"                 # "ask": a site that refuses programs read through the search service, if the user says yes
    keep_ahead = 8                 # how many of the newest are fetched at a Refresh, to be read offline
    row_hot = True

    # ---- what a site may override ----
    def find(self, done: "Callable[[Any], None]") -> None:
        """The site's articles: DONE(web.Posts)."""
        import web
        web.posts(self.app, self.site, done)

    def fetch(self, post: LibraryPost, done: "Callable[[Any], None]") -> None:
        """POST's article: DONE(web.Article)."""
        import web
        web.article(self.app, post["url"], done, root=self.root, paid=self.paid, html=post.get("html", ""))  # type: ignore[arg-type]

    def follows(self, url: str) -> bool:
        """Whether a link in an article opens inside the app (its site's other articles): the rest read as words."""
        import urllib.parse
        h = lambda u: (urllib.parse.urlsplit(u).hostname or "").lower().removeprefix("www.")
        path = urllib.parse.urlsplit(url).path.strip("/")
        return bool(path) and h(url) == h(self.site) and (url in self.by_url or path.count("-") >= 2 or url.rstrip("/") in self.by_url)

    def tidy(self, art: dict, post: LibraryPost) -> dict:
        """The article as fetched (web.Article), before it is kept: a site's leftovers may be taken out of art["md"]
        here, a better title given (POST: the list's row: post["title"] is the feed's)."""
        return art

    # ---- the list ----
    def enter(self) -> None:
        ListScreen.enter(self)
        d = self.load("library.json", {})
        self.posts: "list[LibraryPost]" = [p for p in d.get("posts", []) if isinstance(p, dict) and p.get("url")]
        self.when, self.site_name = float(d.get("when", 0) or 0), str(d.get("site", ""))
        self.by_url = {p["url"]: p for p in self.posts}
        self.busy, self.note, self.queue, self.waited, self.opening = "", "", [], 0, ""
        if not self.posts or time.time() - self.when > 6 * 3600:
            if not self.posts:
                self.busy = "Looking for articles…"
            self.app.after_frame(self.refresh)

    def resume(self) -> None: self.app.redraw(RD_FAST)

    def load(self, name: str, default: Any) -> Any:
        try:
            with open(os.path.join(self.app.data, name), encoding="utf-8") as f: return json.load(f)
        except (OSError, ValueError): return default

    def dump(self, name: str, obj: Any) -> None:
        p = os.path.join(self.app.data, name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p + ".new", "w", encoding="utf-8") as f: json.dump(obj, f)
        os.replace(p + ".new", p)

    def save(self) -> None:
        self.dump("library.json", {"posts": self.posts, "when": self.when, "site": self.site_name})

    def header_title(self) -> str: return self.title
    def buttons(self): return [("Refresh", HOT_LIB_REFRESH)]

    def items(self) -> "list[LibraryPost]":
        return sorted(self.posts, key=lambda p: (p.get("date") or "", p.get("order", 0)), reverse=True)

    def measure(self, items: list) -> None:
        w = DW - 2 * MARGIN - 20
        reqs = [[SEMI, 12, w, p.get("title") or p["url"]] for p in items]
        for p in items:
            if ArticleScreen.progress(self.app, p["url"])["started"]:
                reqs.append([SANS, 12, w, p.get("title") or p["url"]])
        self.app.text_lines_many(reqs)

    def row_h(self, item: LibraryPost) -> float:
        n = min(3, self.app.text_lines(SEMI, 12, DW - 2 * MARGIN - 20, item.get("title") or item["url"]))
        return 22 + n * self.app.line_h(SEMI, 12) * 0.95 + 8 + self.app.line_h(SANS, 9.5) + 20

    def draw_header(self, d: Draw) -> None:
        ListScreen.draw_header(self, d)
        line = self.busy or self.note
        self.list_y = LIST_Y + (40 if line else 0)
        if line: d.text_box(SANS, 9.5, MARGIN, HEADER_H + 4, DW - 2 * MARGIN, 40, LEFT, GRAY, line)

    def draw_row(self, d: Draw, p: LibraryPost, y: float, h: float) -> None:
        st = ArticleScreen.progress(self.app, p["url"])
        x, w, lh = MARGIN + 20, DW - 2 * MARGIN - 20, self.app.line_h(SEMI, 12) * 0.95
        if p.get("new") and not st["started"]: d.disc(MARGIN + 6, y + 22 + lh * 0.55, 5, BLACK)
        ty = d.text_wrap(SANS if st["started"] else SEMI, 12, x, y + 22, w, 3, lh, LEFT, BLACK, p.get("title") or p["url"])
        bits = [b for b in (date_label(p.get("date", "")), "%d min" % p["minutes"] if p.get("minutes") else "") if b]
        if st["done"]: bits.append("Finished")
        elif st["started"] and st["pages"]: bits.append("Page %d of %d" % (st["page"] + 1, st["pages"]))
        elif not p.get("kept") and (self.opening == p["url"] or p["url"] in self.queue): bits.append("Getting it…")
        elif not p.get("kept") and self.keep_ahead: bits.append("Not downloaded")
        d.text_box(SANS, 9.5, x, ty + 8, w, self.app.line_h(SANS, 9.5), LEFT, GRAY, " · ".join(bits))
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1.5, LIGHT)

    def draw_empty(self, d: Draw) -> None:
        msg = self.busy or self.note or "Nothing here yet. Tap Refresh to look for articles."
        d.text_wrap(SANS, 12, MARGIN, HEADER_H + 80, DW - 2 * MARGIN, 0, 0, LEFT, DARK, msg)

    def on_button(self, id: int) -> None:
        if id == HOT_LIB_REFRESH and not self.busy: self.refresh()

    def on_row(self, p: LibraryPost) -> None: self.open(p)

    # ---- reading ----
    def open(self, p: LibraryPost) -> None:
        art = self.load(p["kept"], None) if p.get("kept") else None
        if not isinstance(art, dict) or not art.get("md"):
            self.opening = p["url"]
            self.get(p, then_open=True)
            self.app.redraw(RD_FAST)
            return
        if p.get("new"): p["new"] = False; self.save()
        by = " · ".join(b for b in (art.get("author", ""), date_label(art.get("date") or p.get("date", "")), "%d min read" % art.get("minutes", 1)) if b)
        md = keep_links(art["md"], self.follows)
        self.app.push(ArticleScreen, ("*%s*\n\n" % by if by else "") + md, art.get("title") or p.get("title", ""), p["url"],
                      self.follow, True, "", p["url"], art.get("author", ""))

    def follow(self, url: str) -> None:
        """A link in an article: another of the site's articles, opened over this one (fetched first if need be)."""
        p = self.by_url.get(url) or self.by_url.get(url.rstrip("/")) or self.by_url.get(url.rstrip("/") + "/")
        if p is None:
            p = {"url": url, "title": "", "date": "", "order": -1}
            self.by_url[url] = p
        self.app.toast("Opening…")
        self.open(p)

    # ---- the web ----
    def refresh(self) -> None:
        self.busy, self.note, self.waited = "Looking for articles…", "", 0
        self.app.wifi_do("auto_on")
        self.app.redraw(RD_FAST)
        self.online(lambda: self.find(self.found))

    def online(self, then: "Callable[[], None]") -> None:
        """THEN once the internet is there (Wi-Fi was asked to come on), or after LIB_WIFI_WAIT seconds anyway."""
        if self.app.wifi()[1] or self.waited >= LIB_WIFI_WAIT: then(); return
        self.waited += 1
        self.app.after(1, lambda: self.online(then))

    def found(self, res: Any) -> None:
        if not res.get("ok"):
            off = not self.app.wifi()[1]
            self.busy = ""
            self.note = ("Offline" + (" · the list from %s" % time.strftime("%b %d, %H:%M", time.localtime(self.when)) if self.when else "")
                         if off else "Couldn't get the list: %s" % (res.get("error") or "no answer"))
            self.app.redraw(RD_FAST)
            return
        had = bool(self.posts)
        self.site_name = res.get("site") or self.site_name
        for k, it in enumerate(res.get("posts", [])):
            u = it.get("url", "")
            if not u: continue
            p = self.by_url.get(u)
            if p is None:
                p = {"url": u, "title": it.get("title", ""), "date": it.get("date", ""), "order": -k, "new": had, "kept": "", "minutes": 0}
                self.posts.append(p)
                self.by_url[u] = p
            else: p["order"] = -k
            if it.get("html") and not p.get("kept"): p["html"] = it["html"]
            if it.get("date") and not p.get("date"): p["date"] = it["date"]
            if it.get("summary"): p["summary"] = it["summary"]
            if it.get("title") and not p.get("kept"): p["title"] = it["title"]
        self.when = time.time()
        self.save()
        self.queue = [p["url"] for p in self.items() if not p.get("kept")][:self.keep_ahead]
        self.busy = ""
        self.app.redraw(RD_FAST)
        self.next()

    def next(self) -> None:
        if not self.queue:
            if self.busy.startswith("Getting"): self.busy = ""
            self.app.redraw(RD_FAST)
            return
        p = self.by_url.get(self.queue[0])
        if p is None or p.get("kept"): self.queue.pop(0); self.next(); return
        self.busy = "Getting articles to read offline… %d left" % len(self.queue)
        self.get(p)

    def get(self, p: LibraryPost, then_open: bool = False) -> None:
        def got(art: Any) -> None:
            if p["url"] in self.queue: self.queue.remove(p["url"])
            if art.get("ok") and art.get("md"):
                art = self.tidy(dict(art), p)
                import hashlib
                name = "articles/%s.json" % hashlib.sha1(p["url"].encode()).hexdigest()[:16]
                self.dump(name, art)
                p["kept"], p["minutes"] = name, int(art.get("minutes", 0))
                p["title"] = art.get("title") or p.get("title", "")
                p["date"], p["author"] = art.get("date") or p.get("date", ""), art.get("author", "")
                p.pop("html", None)
                if p in self.posts: self.save()
            elif then_open and p.get("summary") and self.app.top() is self:   # (the feed's summary at least, said to be)
                self.opening = ""
                self.app.push(ArticleScreen, "*Only the summary: the whole article couldn't be got (%s). Open it again to try once more.*\n\n%s"
                              % (art.get("error") or "no answer", p["summary"]), p.get("title", ""), "", self.follow)
                return
            elif then_open: self.note = "Couldn't get it: %s" % (art.get("error") or "no answer")
            if then_open and self.opening == p["url"]:
                self.opening = ""
                if p.get("kept") and self.app.top() is self: self.open(p)
            if not then_open: self.next()
            self.app.redraw(RD_FAST)
        if p.get("html"): self.fetch(p, got)
        else:
            self.waited = 0
            self.app.wifi_do("auto_on")
            self.online(lambda: self.fetch(p, got))


# ---- unified 3-state voice capture dock (Journal, the session apps) ---------------------------------------------
DOCK_BOT = DH - 18.0                     # 1006.0: dock bottom edge
DOCK_R2_H = 112.0                        # action / living glyph row height (identical across all 3 states)
DOCK_R2_Y = DOCK_BOT - DOCK_R2_H         # 894.0
DOCK_GAP = 10.0
DOCK_R1_H = 46.0                         # slim status & Continuous pill row height
DOCK_R1_Y = DOCK_R2_Y - DOCK_GAP - DOCK_R1_H  # 838.0
DOCK_TOP = DOCK_R1_Y - 8.0               # 830.0: transcript footer_top (zero layout jump)
DOCK_W = DW - 2 * MARGIN                 # 698.0
DOCK_BGAP = 16.0
DOCK_A_L, DOCK_A_R = 464.0, 218.0        # State A: Push to talk (464) + 16 + Action (218) = 698
DOCK_C_L, DOCK_C_R = 524.0, 158.0        # State C: 41-col glyph (524) + 16 + Done/Send (158) = 698
HOT_DOCK_CONT = 9580
HOT_DOCK_ACTION = 9581
HOT_DOCK_INTERRUPT = 9582


class VoiceDock:
    """Shared 3-state e-ink voice capture dock (zero layout jump across Paused, PTT Held, and Continuous).

    Row 1 (h=46): Left `[ Continuous: On/Off ]` pill (`hot_shape`), Center approximate elapsed timer `~M:SS`
    (5-second step, partial-refreshed alone via `GL16`), Right status text (`Paused`, `Recording`, …).
    Row 2 (698 × 112):
      - State A (Paused, `Continuous: Off`, finger up): `[ Push to talk (464) ]  [ Action (218) ]`
      - State B (Holding PTT, `Continuous: Off`, finger down anywhere): full-width `698 × 112` thick-framed
        52-column `d.vglyph` (zero buttons; finger drift across the entire screen stays latched until `EV_UP` or Power)
      - State C (Continuous On): `[ 41-col framed d.vglyph (524) ]  [ Done / Send (158) ]`.
      - Replying (`interruptible=True` with `on_interrupt` given): replaces the left Push-to-talk / glyph box in
        both PTT and Continuous modes with an explicit `■ Interrupt` button (`Tap to stop` / `Tap to speak`).

    Wire `screen.moves = True` and `screen.ticks = True`, pass events to `dock.event(e)` first, call
    `dock.tick_timer()` inside `tick()`, and call `dock.sync_capturing(False)` in `leave()`."""

    def __init__(
        self,
        app: "slate.App",
        continuous: bool = False,
        on_hold_start: "Callable[[], None] | None" = None,
        on_hold_end: "Callable[[], None] | None" = None,
        on_continuous_change: "Callable[[bool], None] | None" = None,
        on_action: "Callable[[], None] | None" = None,
        on_done: "Callable[[], None] | None" = None,
        hot_cont: int = HOT_DOCK_CONT,
        hot_action: int = HOT_DOCK_ACTION,
        hot_interrupt: int = HOT_DOCK_INTERRUPT,
        on_interrupt: "Callable[[], None] | None" = None,
    ) -> None:
        self.app = app
        self.continuous = bool(continuous)
        self.holding = False
        self.on_hold_start = on_hold_start
        self.on_hold_end = on_hold_end
        self.on_continuous_change = on_continuous_change
        self.on_action = on_action
        self.on_done = on_done
        self.hot_cont = hot_cont
        self.hot_action = hot_action
        self.hot_interrupt = hot_interrupt
        self.on_interrupt = on_interrupt
        self.cap_acc_s = 0.0
        self.cap_start_t: "float | None" = None
        self.shown_bucket = -1
        self.ptt_rect = (0.0, 0.0, 0.0, 0.0)
        self.timer_rect = (DW / 2 - 74.0, DOCK_R1_Y, 148.0, DOCK_R1_H)
        self.dock_rect = (MARGIN - 6.0, DOCK_R1_Y - 4.0, DOCK_W + 12.0, DOCK_BOT - DOCK_R1_Y + 10.0)
        self._last_capturing: "bool | None" = None
        # Release debounce absorbs 25–150 ms capacitive touch micro-dropouts during sustained thumb holds
        self._rel_gen = 0
        self._rel_pending = False
        self._last_x = 0.0
        self._last_y = 0.0

    def timer_start(self) -> None:
        if self.cap_start_t is None:
            self.cap_start_t = time.monotonic()

    def timer_pause(self) -> None:
        if self.cap_start_t is not None:
            dt = time.monotonic() - self.cap_start_t
            if dt > 0:
                self.cap_acc_s += dt
            self.cap_start_t = None

    def timer_reset(self) -> None:
        self.cap_acc_s = 0.0
        self.cap_start_t = None
        self.shown_bucket = -1

    def timer_set(self, secs: float) -> None:
        self.cap_acc_s = max(0.0, float(secs))
        if self.cap_start_t is not None:
            self.cap_start_t = time.monotonic()

    def elapsed(self) -> float:
        s = self.cap_acc_s
        if self.cap_start_t is not None:
            dt = time.monotonic() - self.cap_start_t
            if dt > 0:
                s += dt
        return s

    def bucket(self) -> int:
        return (int(self.elapsed()) // 5) * 5

    def capturing(self, enabled: bool = True) -> bool:
        return bool(enabled and (self.holding or self.continuous))

    def sync_capturing(self, enabled: bool = True) -> None:
        cap = self.capturing(enabled)
        if cap != self._last_capturing:
            self._last_capturing = cap
            self.app.set_capturing(cap)

    def tick_timer(self, active: bool = True) -> bool:
        """Refresh ONLY the ~M:SS timer strip in GL16 when it crosses a 5-second boundary."""
        if not active or not (self.holding or self.continuous):
            return False
        bkt = self.bucket()
        if bkt == self.shown_bucket:
            return False
        self.shown_bucket = bkt
        if self.app.visible:
            self.app.redraw(slate.RD_QUIET)
            self.app.update(*self.timer_rect, "GL16")
        return True

    def _draw_label_button(
        self,
        d: Draw,
        hot_id: int,
        x: float,
        y: float,
        w: float,
        h: float,
        label: str,
        enabled: bool,
        primary: bool,
    ) -> None:
        r = 22.0
        lines = [ln.strip() for ln in label.split("\n") if ln.strip()] or [""]
        if enabled:
            if primary:
                d.round_rect(x, y, w, h, r, BLACK)
                fg = WHITE
            else:
                d.round_rect(x, y, w, h, r, WHITE)
                d.round_frame(x, y, w, h, r, 3.0, BLACK)
                fg = BLACK
            d.hot(hot_id, x, y, w, h, r)
        else:
            d.round_rect(x, y, w, h, r, WHITE)
            d.round_frame(x, y, w, h, r, 2.0, LIGHT)
            fg = GRAY
        if len(lines) == 1:
            pt = 13.0 if len(lines[0]) <= 6 else 11.5
            d.text_box(BOLD if (enabled and not primary) else SEMI, pt, x + 8, y, w - 16, h, CENTRE, fg, lines[0])
        else:
            pt = 10.5
            lh = self.app.line_h(SEMI, pt) + 2.0
            tot = lh * len(lines)
            ty = y + (h - tot) / 2.0
            for ln in lines:
                d.text_box(SEMI, pt, x + 8, ty, w - 16, lh, CENTRE, fg, ln)
                ty += lh

    def _draw_interrupt_button(self, d: Draw, x: float, y: float, w: float, h: float, sub: str) -> None:
        d.round_rect(x, y, w, h, 22, WHITE)
        d.round_frame(x, y, w, h, 22, 3.5, BLACK)
        tw = self.app.text_w(BOLD, 13.0, "Interrupt")
        sq, gap = 15.0, 12.0
        ix = x + (w - (sq + gap + tw)) / 2.0
        d.round_rect(ix, y + 18.0 + (42.0 - sq) / 2.0, sq, sq, 3.0, BLACK)
        d.text_box(BOLD, 13.0, ix + sq + gap, y + 18.0, tw + 8.0, 42.0, LEFT, BLACK, "Interrupt")
        d.text_box(SANS, 8.5, x + 12.0, y + 62.0, w - 24.0, 30.0, CENTRE, GRAY, sub)
        d.hot(self.hot_interrupt, x, y, w, h, 22)

    def draw(
        self,
        d: Draw,
        *,
        enabled: bool = True,
        status: str = "",
        action_label: str = "Send",
        action_enabled: bool = True,
        action_primary: bool = True,
        done_label: str = "",
        ptt_sub: str = "Hold anywhere",
        show_timer: "bool | None" = None,
        interruptible: bool = False,
    ) -> None:
        self.sync_capturing(enabled)
        state_b = enabled and (not self.continuous) and self.holding
        state_c = enabled and self.continuous and (not self.holding)
        interrupting = enabled and interruptible and (self.on_interrupt is not None) and (not self.holding)

        # Row 1: Left [ Continuous: On/Off ] pill · Center ~M:SS (5 s step) · Right status
        pl = "Continuous: On" if self.continuous else "Continuous: Off"
        pw = self.app.text_w(SEMI, 8.5, pl) + 34.0
        ph = 42.0
        px = MARGIN
        py = DOCK_R1_Y + 2.0
        if self.continuous:
            d.round_rect(px, py, pw, ph, ph / 2, BLACK)
        else:
            d.round_rect(px, py, pw, ph, ph / 2, WHITE)
            d.round_frame(px, py, pw, ph, ph / 2, 2.0, BLACK if enabled else LIGHT)
        d.text_box(SEMI, 8.5, px, py, pw, ph, CENTRE, WHITE if self.continuous else (BLACK if enabled else GRAY), pl)
        if enabled and not state_b:
            d.hot_shape(self.hot_cont, px - 8, py - 10, pw + 16, ph + 20, px, py, pw, ph, ph / 2)

        el = self.elapsed()
        want_timer = show_timer if show_timer is not None else ((not interrupting) and (state_b or state_c or el >= 1.0))
        if want_timer:
            bkt = (int(el) // 5) * 5
            self.shown_bucket = bkt
            tb = "~%d:%02d" % (bkt // 60, bkt % 60)
            d.text_box(SEMI, 9.5, DW / 2 - 72.0, DOCK_R1_Y, 144.0, DOCK_R1_H, CENTRE, BLACK if (state_b or state_c) else DARK, tb)
        else:
            self.shown_bucket = -1

        if status:
            muted_st = status in ("Paused", "Currently offline")
            d.text_box(SEMI, 9.5, DW / 2 + 76.0, DOCK_R1_Y, DW - MARGIN - (DW / 2 + 76.0), DOCK_R1_H, RIGHT, GRAY if muted_st else BLACK, status)

        # Row 2: State A (PTT / Interrupt + Action) | State B (full-width 52-col glyph) | State C (41-col glyph / Interrupt + Done/Send)
        by, bh = DOCK_R2_Y, DOCK_R2_H
        if state_b:
            self.ptt_rect = (0.0, 0.0, 0.0, 0.0)
            d.round_rect(MARGIN, by, DOCK_W, bh, 22, WHITE)
            d.round_frame(MARGIN, by, DOCK_W, bh, 22, 5.5, BLACK)
            gx = MARGIN + (DOCK_W - 52 * 12.0) / 2.0
            gy = by + (bh - 84.0) / 2.0
            d.vglyph(gx, gy, rows=3, cols=52)
        elif state_c:
            self.ptt_rect = (0.0, 0.0, 0.0, 0.0)
            if interrupting:
                self._draw_interrupt_button(d, MARGIN, by, DOCK_C_L, bh, "Tap to speak")
            else:
                d.round_rect(MARGIN, by, DOCK_C_L, bh, 22, WHITE)
                d.round_frame(MARGIN, by, DOCK_C_L, bh, 22, 3.5, BLACK)
                gx = MARGIN + (DOCK_C_L - 41 * 12.0) / 2.0
                gy = by + (bh - 84.0) / 2.0
                d.vglyph(gx, gy, rows=3, cols=41)
            sx = MARGIN + DOCK_C_L + DOCK_BGAP
            if done_label:
                self._draw_label_button(d, self.hot_action, sx, by, DOCK_C_R, bh, done_label, True, False)
            else:
                self._draw_label_button(d, self.hot_action, sx, by, DOCK_C_R, bh, action_label, action_enabled, action_primary)
        else:
            if interrupting:
                self.ptt_rect = (0.0, 0.0, 0.0, 0.0)
                self._draw_interrupt_button(d, MARGIN, by, DOCK_A_L, bh, "Tap to stop")
            else:
                self.ptt_rect = (MARGIN, by, DOCK_A_L, bh) if enabled else (0.0, 0.0, 0.0, 0.0)
                d.round_rect(MARGIN, by, DOCK_A_L, bh, 22, WHITE)
                d.round_frame(MARGIN, by, DOCK_A_L, bh, 22, 3.0 if enabled else 2.0, BLACK if enabled else LIGHT)
                fg = BLACK if enabled else GRAY
                if ptt_sub:
                    d.text_box(BOLD, 13.0, MARGIN + 12, by + 18, DOCK_A_L - 24, 42, CENTRE, fg, "Push to talk")
                    d.text_box(SANS, 8.5, MARGIN + 12, by + 62, DOCK_A_L - 24, 30, CENTRE, GRAY, ptt_sub)
                else:
                    d.text_box(BOLD, 13.0, MARGIN + 12, by, DOCK_A_L - 24, bh, CENTRE, fg, "Push to talk")
            sx = MARGIN + DOCK_A_L + DOCK_BGAP
            self._draw_label_button(d, self.hot_action, sx, by, DOCK_A_R, bh, action_label, enabled and action_enabled, action_primary)

    def _finish_hold(self, enabled: bool = True) -> None:
        self._rel_pending = False
        self._rel_gen += 1
        if self.holding:
            self.holding = False
            self.timer_pause()
            self.sync_capturing(enabled)
            if self.on_hold_end:
                self.on_hold_end()

    def _maybe_finish_hold(self, gen: int, enabled: bool) -> None:
        if self._rel_pending and gen == self._rel_gen:
            self._finish_hold(enabled)

    def stop_capture(self, enabled: bool = True) -> bool:
        """Stop active PTT hold or Continuous recording cleanly into State A (Paused)."""
        if self.holding:
            self._finish_hold(enabled)
            return True
        if self.continuous:
            self.continuous = False
            self.timer_pause()
            self.sync_capturing(enabled)
            if self.on_done:
                self.on_done()
            elif self.on_continuous_change:
                self.on_continuous_change(False)
            return True
        return False

    def event(self, e: Ev, enabled: bool = True) -> bool:
        """Handle dock gestures (screen-wide PTT latch, capacitive dropout debounce, Continuous pill, Done/Send, Power stop)."""
        if e.type == "stop_capture":
            return self.stop_capture(enabled)

        if not enabled:
            return False

        # State A -> State B: finger DOWN inside Push to talk latches full-screen hold
        if e.type == "down" and not self.continuous and not self.holding:
            px, py, pw, ph = self.ptt_rect
            if pw > 0 and px <= e.x0 < px + pw and py <= e.y0 < py + ph:
                self.holding = True
                self._rel_pending = False
                self._rel_gen += 1
                self._last_x, self._last_y = e.x0, e.y0
                self.timer_start()
                self.sync_capturing(enabled)
                if self.on_hold_start:
                    self.on_hold_start()
                return True

        # State B: finger drift anywhere on screen stays latched; brief capacitive UP->DOWN dropouts (<180 ms) re-latch silently
        if self.holding:
            if e.type == "move":
                self._last_x, self._last_y = e.x, e.y
                return True
            if e.type == "up":
                self._last_x, self._last_y = e.x, e.y
                self._rel_pending = True
                self._rel_gen += 1
                gen = self._rel_gen
                self.app.after(0.18, lambda: self._maybe_finish_hold(gen, enabled))
                return True
            if e.type == "down":
                if self._rel_pending:
                    if abs(e.x0 - self._last_x) + abs(e.y0 - self._last_y) <= 160.0:
                        self._rel_pending = False
                        self._rel_gen += 1
                        self._last_x, self._last_y = e.x0, e.y0
                        return True
                    # Fast intentional tap elsewhere (e.g. Send): commit release now and let the new tap through
                    self._finish_hold(enabled)
                    return False
                return True
            return True

        if e.type != "tap":
            return False

        if e.hot == self.hot_cont:
            self.continuous = not self.continuous
            if self.continuous:
                self.timer_start()
            else:
                self.timer_pause()
            self.sync_capturing(enabled)
            if self.on_continuous_change:
                self.on_continuous_change(self.continuous)
            return True

        if e.hot == self.hot_action:
            if self.continuous and self.on_done:
                self.continuous = False
                self.timer_pause()
                self.sync_capturing(enabled)
                self.on_done()
                return True
            if self.on_action:
                self.on_action()
                return True

        if e.hot == self.hot_interrupt and self.on_interrupt:
            self.on_interrupt()
            return True

        return False


# ---- live streaming transcript text (confirmed BLACK + active provisional GRAY tail) ----------------------------------
def split_live_partial(raw: str) -> "tuple[str, str]":
    """Split a live STT partial payload 'locked\\ttail' into (locked, tail); plain text returns (text, '')."""
    s = str(raw or "")
    if "\t" in s:
        lk, tl = s.split("\t", 1)
        return lk.strip(), tl.strip()
    return s.strip(), ""


def live_text_lines(app: App, font: int, pt: float, w: float, locked: str, tail: str = "") -> "list[list[tuple[str, int, float]]]":
    """Wrap confirmed LOCKED words (BLACK) followed by provisional TAIL words (GRAY) into visual lines.
    Each line is a list of (span_text, color, width) runs so callers can measure height and draw with zero extra IPC."""
    l_words = locked.split() if locked else []
    t_words = tail.split() if tail else []
    if not l_words and not t_words:
        return []
    uniq = list(dict.fromkeys([" ", *l_words, *t_words]))
    widths = app.text_w_many([(font, pt, s) for s in uniq])
    wm = dict(zip(uniq, widths))
    sp_w = float(wm.get(" ", 6.0))
    toks = [(wd, BLACK) for wd in l_words] + [(wd, GRAY) for wd in t_words]
    lines: "list[list[tuple[str, int, float]]]" = []
    cur: "list[tuple[str, int, float]]" = []
    cur_w = 0.0
    for wd, col in toks:
        ww = float(wm.get(wd, 10.0))
        need = (sp_w + ww) if cur else ww
        if cur and cur_w + need > w:
            lines.append(cur)
            cur = [(wd, col, ww)]
            cur_w = ww
        elif cur and cur[-1][1] == col:
            prev_s, _, prev_w = cur[-1]
            cur[-1] = (prev_s + " " + wd, col, prev_w + sp_w + ww)
            cur_w += sp_w + ww
        elif cur:
            cur.append((" " + wd, col, sp_w + ww))
            cur_w += sp_w + ww
        else:
            cur = [(wd, col, ww)]
            cur_w = ww
    if cur:
        lines.append(cur)
    return lines


def draw_live_text(d: Draw, app: App, font: int, pt: float, x: float, y: float, w: float, lh: float, locked: str, tail: str = "") -> int:
    """Draw confirmed LOCKED words in BLACK flowing inline into provisional TAIL words in GRAY. Returns line count."""
    if not tail:
        if locked:
            d.text_wrap(font, pt, x, y, w + 2, 0, 0, LEFT, BLACK, locked)
            return app.text_lines(font, pt, w, locked)
        return 0
    if not locked:
        d.text_wrap(font, pt, x, y, w + 2, 0, 0, LEFT, GRAY, tail)
        return app.text_lines(font, pt, w, tail)
    lines = live_text_lines(app, font, pt, w, locked, tail)
    cy = y
    for line in lines:
        cx = x
        for span, col, sw in line:
            d.text(font, pt, cx, cy, col, span)
            cx += sw
        cy += lh
    return len(lines)
