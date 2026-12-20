"""
kit_settings.py — declared app settings (Choice, ModelPick, VoicePick, Switch, Value, Date, Number, Text, Settings).
"""
import json
import os
import time
from typing import Any, Callable

import slate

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



