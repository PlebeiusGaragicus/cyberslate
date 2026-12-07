"""
views.py — a model's reply as a small page of components, drawn with the SDK's Draw (2026-12-02;
docs/proposal-agent-views.md): a chart, headline numbers, a table beside an agent's words. For any app's agent:
agentkit.view_ability(shown) is the tool, its how-to and the user's yes in one; an app that has a view's text some
other way draws it with parse() and Page.draw().

The model writes a short program in a subset of OpenUI Lang (github.com/thesysdev/openui, spec/language.md; MIT): a
statement a line, `name = value`, `root` first, names used before they are defined:

    root = Card([head, chart, src])
    head = Header("GDP, United States and China", "2015–2024")
    chart = LineChart(years, [us, cn], "US$ trillions")
    years = [2015, 2016, 2017]
    us = Series("United States", [18.2, 18.7, 19.5])
    cn = Series("China", [11.1, 11.2, 12.3])
    src = Source("World Bank")

Kept of the language: statements, strings, numbers, true/false/null, arrays, objects, components with positional
arguments, references, comments, code fences, an unfinished program (open brackets close by themselves). Left out:
`$state`, operators, `Query`/`Mutation`, every `@function` but `@ToAssistant` (a button that sends a message). A
statement that uses what is left out is dropped and reported; the rest of the page is still drawn.

    page = views.parse(text)              # never raises; page.errors is what to tell the model
    h = page.height(app, w)               # as high as it draws at width w
    page.draw(d, x, y, w, hot0)           # into a frame; page.actions: {hot id: the message a button sends}
    views.language()                      # the language and the components' signatures, for the model's instructions

The components are the slate's own (16 greys, no colour, nothing moves): which series is which is said by the line's
style and marker and by a legend, never by a hue.
"""
from __future__ import annotations

import json
import math
import re
from typing import Any, Callable

from slate import BLACK, BOLD, CENTRE, DARK, GRAY, LEFT, LIGHT, RIGHT, SANS, SEMI, WHITE, App, Draw

HOT0: int = 7000          # a page's buttons are touch areas HOT0, HOT0 + 1, … (draw()'s hot0: two pages on a screen need two ranges)
MAX_SERIES: int = 4       # a chart tells four series apart, no more
MAX_ROWS: int = 12        # a table's rows shown


# ---- the language ----------------------------------------------------------------------------------------------------
class Call:
    """A component or an @action as written: its name and positional arguments."""
    def __init__(self, name: str, args: list[Any]) -> None:
        self.name, self.args = name, args

    def __repr__(self) -> str: return "%s(%s)" % (self.name, ", ".join(map(repr, self.args)))


class Ref:
    """A name used where a value goes (`chart` in `Card([chart])`)."""
    def __init__(self, name: str) -> None:
        self.name = name


TOKEN = re.compile(r"""(?P<ws>[ \t\r]+)|(?P<nl>\n)|(?P<com>//[^\n]*|\#[^\n]*)
    |(?P<str>"(?:[^"\\]|\\.)*"?|'(?:[^'\\]|\\.)*'?)
    |(?P<num>-?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?)
    |(?P<id>[@$]?[A-Za-z_][A-Za-z0-9_]*)
    |(?P<p>[=()\[\]{},:])|(?P<bad>.)""", re.X | re.S)
OPEN, CLOSE = "([{", ")]}"


def unfence(text: str) -> str:
    """The program out of a reply: its code blocks' insides if it has any, else the text as it is."""
    blocks = re.findall(r"```[A-Za-z-]*[ \t]*\n?(.*?)(?:```|\Z)", text, re.S)
    return "\n".join(blocks) if blocks else text


def unquote(s: str) -> str:
    if s[0] == '"':
        body = s if len(s) > 1 and s.endswith('"') and not s.endswith('\\"') else s + '"'
        try: return str(json.loads(body, strict=False))
        except ValueError: return s.strip('"')
    body = s[1:-1] if len(s) > 1 and s.endswith("'") else s[1:]
    return body.replace("\\'", "'").replace("\\n", "\n").replace("\\t", "\t").replace("\\\\", "\\")


class Parser:
    """`name = value` statements out of the tokens. A line that isn't one is skipped; what a value can't hold (an
    operator, state) drops that statement with a word in `errors`."""
    def __init__(self, text: str) -> None:
        self.t = [(m.lastgroup or "", m.group()) for m in TOKEN.finditer(unfence(text)) if m.lastgroup not in ("ws", "com")]
        self.i = 0
        self.errors: list[str] = []
        self.out: dict[str, Any] = {}
        self.dropped: set[str] = set()   # names whose statement was left out (said once, not again where they are used)
        self.bad = False
        while self.i < len(self.t): self.statement()

    def peek(self, depth: int) -> tuple[str, str]:
        while depth and self.i < len(self.t) and self.t[self.i][0] == "nl": self.i += 1   # (a newline inside brackets is space)
        return self.t[self.i] if self.i < len(self.t) else ("end", "")

    def statement(self) -> None:
        k, v = self.t[self.i]
        if k != "id" or self.i + 1 >= len(self.t) or self.t[self.i + 1][1] != "=":
            self.skip_line()
            return
        self.i += 2
        self.bad = False
        val = self.value(0)
        k2, v2 = self.peek(0)
        if k2 not in ("nl", "end") or self.bad or v[0] == "$":
            self.errors.append("%s: only values and components can be written here (no operators, no $state, no @functions but @ToAssistant): the statement was left out" % v)
            self.dropped.add(v)
            self.skip_line()
            return
        self.out[v] = val

    def skip_line(self) -> None:
        depth = 0
        while self.i < len(self.t):
            k, v = self.t[self.i]
            self.i += 1
            if k == "p" and v in OPEN: depth += 1
            elif k == "p" and v in CLOSE: depth = max(0, depth - 1)
            elif k == "nl" and depth == 0: return

    def value(self, depth: int) -> Any:
        k, v = self.peek(depth)
        if k == "end": return None
        self.i += 1
        if k == "str": return unquote(v)
        if k == "num": return float(v) if re.search(r"[.eE]", v) else int(v)
        if k == "id":
            if v in ("true", "false", "null"): return {"true": True, "false": False, "null": None}[v]
            if self.peek(depth)[1] == "(":
                self.i += 1
                return Call(v, self.items(")", depth + 1))
            if v[0] in "@$": self.bad = True
            return Ref(v)
        if v == "[": return self.items("]", depth + 1)
        if v == "{":
            o: dict[str, Any] = {}
            while True:
                k2, v2 = self.peek(depth + 1)
                if k2 == "end" or v2 == "}": self.i += k2 != "end"; return o
                self.i += 1
                if v2 == ",": continue
                if self.peek(depth + 1)[1] == ":": self.i += 1
                o[unquote(v2) if k2 == "str" else v2] = self.value(depth + 1)
        self.bad = True
        return None

    def items(self, close: str, depth: int) -> list[Any]:
        a: list[Any] = []
        while True:
            k, v = self.peek(depth)
            if k == "end": return a   # (an unfinished program: the bracket closes itself)
            if v == close: self.i += 1; return a
            if v == ",": self.i += 1; continue
            if k == "p" and v in CLOSE + "=:": self.i += 1; self.bad = True; continue
            a.append(self.value(depth))


# ---- the components --------------------------------------------------------------------------------------------------
class Comp:
    """A component of the library: its signature as the model reads it, and how it is measured and drawn."""
    def __init__(self, sig: str, what: str, h: Callable[..., float] | None, draw: Callable[..., None] | None) -> None:
        self.sig, self.what, self.h, self.draw = sig, what, h, draw
        self.name = sig.split("(")[0]
        self.params: list[tuple[str, str, bool]] = []   # (name, type, required)
        for p in filter(None, (s.strip() for s in sig[len(self.name) + 1:-1].split(","))):
            n, t = (s.strip() for s in p.split(":"))
            self.params.append((n.rstrip("?"), t, not n.endswith("?")))


LIB: dict[str, Comp] = {}


def component(sig: str, what: str, h: Callable[..., float] | None = None) -> Callable[[Any], Any]:
    def reg(draw: Any) -> Any:
        c = Comp(sig, what, h, draw)
        LIB[c.name] = c
        return draw
    return reg


def coerce(v: Any, t: str) -> tuple[bool, Any]:
    """V as type T, forgiving what models write (a year as a number where a label goes, one Series where a list
    goes, "18.2" where a number goes): (it fits, the value to use)."""
    if t.endswith("[]"):
        if not isinstance(v, list): v = [v]
        got = [coerce(x, t[:-2]) for x in v]
        if t[:-2] == "node": got = [g for g in got if g[0]]   # (a child that didn't come out is left out, the rest stay)
        return all(g[0] for g in got), [g[1] for g in got]
    if t == "str":
        if isinstance(v, bool) or v is None: return False, v
        return isinstance(v, (str, int, float)), fmt(v) if isinstance(v, (int, float)) else v
    if t == "num":
        if v is None: return True, None   # (a gap in a series)
        if isinstance(v, str):
            try: return True, float(v.replace(",", ""))
            except ValueError: return False, v
        return isinstance(v, (int, float)) and not isinstance(v, bool), v
    if t == "cell": return (isinstance(v, (str, int, float)) and not isinstance(v, bool)) or v is None, "" if v is None else v
    if t == "node": return isinstance(v, Call) and v.name in LIB and LIB[v.name].draw is not None, v
    return isinstance(v, Call) and v.name == t, v


class Page:
    """A parsed program: what to draw (`root`, None if nothing came out), what went wrong (`errors`, in words for
    the model), and after a draw the messages its buttons send (`actions`)."""
    def __init__(self, text: str) -> None:
        p = Parser(text)
        self.errors: list[str] = p.errors
        self.actions: dict[int, str] = {}
        self.app: App | None = None
        self.hot0 = HOT0
        self.defs, self.dropped = p.out, p.dropped
        self.root: Call | None = None
        if "root" not in self.defs:
            self.errors.append("no `root = …` statement: nothing to show")
            return
        r = self.resolve(self.defs["root"], ("root",))
        ok, r = coerce(r, "node")
        if ok: self.root = r
        elif not self.errors: self.errors.append("root must be a component (Card, Stack, or one chart or table)")

    def resolve(self, v: Any, path: tuple[str, ...]) -> Any:
        """V with its references followed and its components checked against the library; what is wrong becomes
        None (its parent leaves it out) and a line in errors."""
        if isinstance(v, Ref):
            if v.name in path: self.errors.append("%s refers to itself" % v.name); return None
            if v.name not in self.defs:
                if v.name not in self.dropped: self.errors.append("%s is used but never defined" % v.name)
                return None
            return self.resolve(self.defs[v.name], path + (v.name,))
        if isinstance(v, list): return [self.resolve(x, path) for x in v]
        if isinstance(v, dict): return {k: self.resolve(x, path) for k, x in v.items()}
        if not isinstance(v, Call): return v
        args = [self.resolve(x, path) for x in v.args]
        if v.name == "@ToAssistant": return Call(v.name, args)
        c = LIB.get(v.name)
        if not c:
            self.errors.append("%s: unknown component %s. Available: %s" % (path[-1], v.name, ", ".join(LIB)))
            return None
        out: list[Any] = []
        for i, (n, t, need) in enumerate(c.params):
            a = args[i] if i < len(args) else None
            if a is None and not need: out.append(None); continue
            ok, a = coerce(a, t) if a is not None else (False, None)
            if not ok:
                self.errors.append("%s: %s's %s must be %s. Signature: %s" % (path[-1], v.name, n, t, c.sig))
                return None
            out.append(a)
        return Call(v.name, out)

    def height(self, app: App, w: float) -> float:
        self.app = app
        return height(self, self.root, w) if self.root else 0.0

    def draw(self, d: Draw, x: float, y: float, w: float, hot0: int = HOT0) -> None:
        """The page at (x, y), w wide. Its buttons are touch areas HOT0, HOT0 + 1, …: afterwards page.actions says
        what each sends ({hot id: the message}); a tap on one is the user's next turn."""
        self.app, self.actions, self.hot0 = d.app, {}, hot0
        if self.root: draw(self, d, self.root, x, y, w)

    def find(self, name: str, n: "Call | None" = None) -> "Call | None":
        """The first component called NAME on the page (None: it has none)."""
        n = n or self.root
        if n is None: return None
        if n.name == name: return n
        for a in n.args:
            for c in a if isinstance(a, list) else [a]:
                if isinstance(c, Call):
                    r = self.find(name, c)
                    if r: return r
        return None

    def title(self) -> str:
        """What the page calls itself: its first Header's title ("" if it has none)."""
        h = self.find("Header")
        return str(h.args[0]) if h else ""

    def kind(self) -> str:
        """What the page mostly is, in the user's words: "a chart", "a table", "numbers", "a page"."""
        if self.find("LineChart") or self.find("BarChart"): return "a chart"
        if self.find("Table"): return "a table"
        return "numbers" if self.find("Stats") else "a page"


def parse(text: str) -> Page: return Page(text)


def height(p: Page, n: Call, w: float) -> float:
    h = LIB[n.name].h
    return h(p, n.args, w) if h else 0.0


def draw(p: Page, d: Draw, n: Call, x: float, y: float, w: float) -> None:
    f = LIB[n.name].draw
    if f: f(p, d, n.args, x, y, w)


def prompt() -> str:
    """The library as the model is told it: a line a component."""
    return "\n".join("%s — %s" % (c.sig, c.what) for c in LIB.values())


def fmt(v: Any) -> str:
    """A number as the slate writes it: 29,180 · 412 · 18.7 · 2.35 (a whole number never gets a decimal)."""
    if not isinstance(v, (int, float)) or isinstance(v, bool): return str(v)
    a = abs(v)
    if v == int(v): return "{:,}".format(int(v)) if a >= 10000 else str(int(v))
    if a >= 1000: return "{:,.0f}".format(v)
    if a >= 100: return "%.0f" % v
    if a >= 10: return "%.1f" % v
    return ("%.2f" % v).rstrip("0").rstrip(".")


def fmts(vals: list[Any]) -> list[str]:
    """Numbers that stand together (a series' values, a table's column) written alike: the same decimals, thousands
    separated in all once one reaches 10,000. What isn't a number is written as it is; None is empty."""
    ns = [v for v in vals if isinstance(v, (int, float)) and not isinstance(v, bool)]
    if not ns: return ["" if v is None else str(v) for v in vals]
    top = max(abs(v) for v in ns)
    dec = 0 if top >= 100 else max(len(("%.*f" % (1 if top >= 10 else 2, v)).rstrip("0").split(".")[1]) for v in ns)
    sep = "," if top >= 10000 else ""
    return [("{:%s.%df}" % (sep, dec)).format(v) if isinstance(v, (int, float)) and not isinstance(v, bool) else "" if v is None else str(v) for v in vals]


# ---- layout: a column -----------------------------------------------------------------------------------------------
GAP, PAD = 18.0, 24.0


def stack_h(p: Page, a: list[Any], w: float) -> float:
    return sum(height(p, c, w) for c in a[0]) + GAP * max(0, len(a[0]) - 1)


@component("Stack(children: node[])", "its children one under another, the full width", stack_h)
def stack_draw(p: Page, d: Draw, a: list[Any], x: float, y: float, w: float) -> None:
    for c in a[0]:
        draw(p, d, c, x, y, w)
        y += height(p, c, w) + GAP


@component("Card(children: node[])", "a Stack inside a rounded outline: the usual root", lambda p, a, w: stack_h(p, a, w - 2 * PAD) + 2 * PAD)
def card_draw(p: Page, d: Draw, a: list[Any], x: float, y: float, w: float) -> None:
    d.round_frame(x, y, w, stack_h(p, a, w - 2 * PAD) + 2 * PAD, 24, 2.5, BLACK)
    stack_draw(p, d, a, x + PAD, y + PAD, w - 2 * PAD)


# ---- words ----------------------------------------------------------------------------------------------------------
def para_h(p: Page, f: int, pt: float, w: float, s: str) -> float:
    assert p.app
    return p.app.text_lines(f, pt, w, s) * p.app.line_h(f, pt)


@component("Header(title: str, subtitle?: str)", "a title and a grey line under it",
           lambda p, a, w: para_h(p, BOLD, 14, w, a[0]) + (para_h(p, SANS, 10, w, a[1]) + 2 if a[1] else 0))
def header_draw(p: Page, d: Draw, a: list[Any], x: float, y: float, w: float) -> None:
    y = d.text_wrap(BOLD, 14, x, y, w, 0, 0, LEFT, BLACK, a[0])
    if a[1]: d.text_wrap(SANS, 10, x, y + 2, w, 0, 0, LEFT, GRAY, a[1])


@component("Text(text: str)", "a paragraph", lambda p, a, w: para_h(p, SANS, 11, w, a[0]))
def text_draw(p: Page, d: Draw, a: list[Any], x: float, y: float, w: float) -> None:
    d.text_wrap(SANS, 11, x, y, w, 0, 0, LEFT, DARK, a[0])


@component("Source(text: str)", "where the numbers come from, small and grey: last in a card", lambda p, a, w: para_h(p, SANS, 9, w, a[0]))
def source_draw(p: Page, d: Draw, a: list[Any], x: float, y: float, w: float) -> None:
    d.text_wrap(SANS, 9, x, y, w, 0, 0, LEFT, GRAY, a[0])


@component("List(items: str[])", "a bulleted list of short lines",
           lambda p, a, w: sum(para_h(p, SANS, 11, w - 28, s) + 6 for s in a[0]) - 6)
def list_draw(p: Page, d: Draw, a: list[Any], x: float, y: float, w: float) -> None:
    for s in a[0]:
        d.disc(x + 9, y + d.app.line_h(SANS, 11) / 2, 3.5, DARK)
        y = d.text_wrap(SANS, 11, x + 28, y, w - 28, 0, 0, LEFT, DARK, s) + 6


# ---- numbers --------------------------------------------------------------------------------------------------------
component("Stat(label: str, value: str, note?: str)", "one headline number, for Stats: Stat(\"China, 2024\", \"$18.7 tn\", \"+69% since 2015\")")(None)

STAT_PT = 9.0


def stat_parts(p: Page, a: list[Any], w: float) -> tuple[list[Call], float, float, float]:
    """The stats shown, a column's width, and the label's and note's heights (two lines each at most, the same in
    every column so the numbers stand in a row)."""
    assert p.app
    st = a[0][:3]
    cw = w / max(1, len(st))
    lh = p.app.line_h(SANS, STAT_PT)
    def lines(k: int) -> int: return max([min(2, p.app.text_lines(SANS, STAT_PT, cw - 24, s.args[k])) for s in st if s.args[k]] or [0])
    return st, cw, lines(0) * lh, lines(2) * lh


@component("Stats(stats: Stat[])", "one to three headline numbers side by side: keep each label and note to a few words",
           lambda p, a, w: (lambda q: q[2] + 52 + q[3] + 4)(stat_parts(p, a, w)))
def stats_draw(p: Page, d: Draw, a: list[Any], x: float, y: float, w: float) -> None:
    st, cw, lab_h, note_h = stat_parts(p, a, w)
    for i, s in enumerate(st):
        label, value, note = s.args
        cx = x + i * cw
        if i: d.line(cx, y + 6, cx, y + lab_h + 52 + note_h - 2, 1.5, LIGHT)
        ix, iw = cx + (16 if i else 0), cw - 24
        d.text_wrap(SANS, STAT_PT, ix, y, iw, 2, 0, LEFT, GRAY, label)
        pt = 23.0
        while pt > 13 and d.app.text_w(BOLD, pt, value) > iw: pt -= 1
        d.text_box(BOLD, pt, ix, y + lab_h, iw, 52, LEFT, BLACK, value)
        if note: d.text_wrap(SANS, STAT_PT, ix, y + lab_h + 52, iw, 2, 0, LEFT, DARK, note)


# ---- charts ---------------------------------------------------------------------------------------------------------
component("Series(name: str, values: num[])", "one line or one set of bars: a value for each label, null where there is none")(None)

LEGEND_H, XAXIS_H = 44.0, 46.0
LINE_H, BAR_H, HROW = 330.0, 310.0, 46.0
# how a line says which series it is: (grey, dashed, marker)
STYLES: list[tuple[int, bool, str]] = [(BLACK, False, "disc"), (BLACK, True, "ring"), (GRAY, False, "square"), (GRAY, True, "ring")]
FILLS: list[int] = [BLACK, GRAY, WHITE, LIGHT]   # bars: WHITE and LIGHT are outlined


def ticks(lo: float, hi: float, n: int = 4) -> list[float]:
    """Round numbers from at or under LO to at or over HI, about N steps."""
    if hi <= lo: hi = lo + 1
    raw = (hi - lo) / n
    mag = 10 ** math.floor(math.log10(raw))
    step = next(m * mag for m in (1, 2, 2.5, 5, 10) if m * mag >= raw * 0.999)
    a = math.floor(lo / step + 1e-9) * step
    out = [a]
    while out[-1] < hi - step * 1e-6: out.append(out[-1] + step)
    return out


def scale(series: list[Call], zero: bool) -> list[float]:
    vs = [v for s in series for v in s.args[1] if v is not None]
    if not vs: return [0.0, 1.0]
    lo, hi = min(vs), max(vs)
    if zero or (lo >= 0 and lo < hi * 0.6): lo = min(lo, 0.0)   # (from zero unless that would flatten the lines)
    if hi < 0 and zero: hi = 0.0
    return ticks(lo, hi)


def marker(d: Draw, kind: str, x: float, y: float, g: int) -> None:
    if kind == "disc": d.disc(x, y, 6.5, g)
    elif kind == "square": d.fill_rect(x - 6, y - 6, 12, 12, g)
    else:
        d.disc(x, y, 7.5, g)
        d.disc(x, y, 4, WHITE)


def swatch(d: Draw, i: int, x: float, y: float, bars: bool) -> None:   # a legend's sample, 38 wide, centred on y
    if bars:
        d.fill_rect(x + 8, y - 11, 22, 22, BLACK if FILLS[i] in (WHITE, LIGHT) else FILLS[i])
        if FILLS[i] in (WHITE, LIGHT): d.fill_rect(x + 10.5, y - 8.5, 17, 17, FILLS[i])
        return
    g, dashed, mk = STYLES[i]
    if dashed: d.dashed_line(x, y, x + 38, y, 4, 7, g)
    else: d.line(x, y, x + 38, y, 4, g)
    marker(d, mk, x + 19, y, g)


def legend(d: Draw, series: list[Call], unit: str | None, x: float, y: float, w: float, bars: bool) -> None:
    """The row over a plot: each series' sample and name (two or more), the unit at the right."""
    lx = x
    if len(series) > 1:
        for i, s in enumerate(series):
            swatch(d, i, lx, y + 16, bars)
            lx = d.text(SEMI, 10, lx + 48, y + 16 - d.app.line_h(SEMI, 10) / 2, BLACK, s.args[0]) + 30
    if unit: d.text_box(SANS, 9, lx, y, x + w - lx, 32, RIGHT if len(series) > 1 else LEFT, GRAY, unit)


def axis(d: Draw, tk: list[float], x: float, y0: float, y1: float, w: float) -> tuple[float, Callable[[float], float]]:
    """The value axis: grey rules with their numbers at the left. Returns the plot's left edge and value → y."""
    aw = max(d.app.text_w(SANS, 9, fmt(t)) for t in tk) + 14
    def ypos(v: float) -> float: return y1 - (v - tk[0]) / (tk[-1] - tk[0]) * (y1 - y0)
    for t in tk:
        ty = ypos(t)
        d.hline(x + aw, x + w, ty, 2 if t == 0 or t == tk[0] else 1.5, DARK if t == 0 or t == tk[0] else LIGHT)
        d.text_box(SANS, 9, x, ty - 14, aw - 10, 28, RIGHT, GRAY, fmt(t))
    return x + aw, ypos


def xlabels(d: Draw, labels: list[str], xs: list[float], y: float) -> None:
    """Labels under their places, as many as fit (every k-th, the last always)."""
    if not labels: return
    step = (xs[-1] - xs[0]) / max(1, len(xs) - 1) if len(xs) > 1 else 200.0
    need = max(d.app.text_w(SANS, 9, s) for s in labels) + 14
    k = max(1, math.ceil(need / max(step, 1)))
    show = set(range(len(labels) - 1, -1, -k))
    for i, s in enumerate(labels):
        if i in show: d.text_box(SANS, 9, xs[i] - need / 2, y, need, 30, CENTRE, GRAY, s)


@component("LineChart(labels: str[], series: Series[], unit?: str)",
           "change over time, one line a series (four at most): labels are the times in order; unit says what the numbers are (\"US$ trillions\")",
           lambda p, a, w: LINE_H)
def line_draw(p: Page, d: Draw, a: list[Any], x: float, y: float, w: float) -> None:
    labels, series, unit = a[0], a[1][:MAX_SERIES], a[2]
    legend(d, series, unit, x, y, w, False)
    tk = scale(series, False)
    last = [next((t for v, t in reversed(list(zip(s.args[1], fmts(s.args[1])))) if v is not None), "") for s in series]
    endw = max([d.app.text_w(SEMI, 10, t) for t in last] or [0]) + 22
    y0, y1 = y + LEGEND_H + 8, y + LINE_H - XAXIS_H
    px0, ypos = axis(d, tk, x, y0, y1, w - endw)
    n = max([len(labels)] + [len(s.args[1]) for s in series])
    xs = [px0 + 16 + (x + w - endw - 16 - px0 - 16) * (i / max(1, n - 1)) for i in range(n)]
    xlabels(d, labels, xs[:len(labels)], y1 + 14)
    tags: list[list[Any]] = []
    for i, s in reversed(list(enumerate(series))):   # (the first series drawn last, on top)
        g, dashed, mk = STYLES[i]
        pts = [(xs[j], ypos(v)) if v is not None else None for j, v in enumerate(s.args[1])]
        for q, r in zip(pts, pts[1:]):
            if q is None or r is None: continue
            if dashed: d.dashed_line(q[0], q[1], r[0], r[1], 4, 7, g)
            else: d.line(q[0], q[1], r[0], r[1], 4, g)
        live = [q for q in pts if q is not None]
        if n <= 16:
            for q in live: marker(d, mk, q[0], q[1], g)
        elif live: marker(d, mk, live[-1][0], live[-1][1], g)
        if live: tags.append([live[-1][1], last[i], live[-1][0]])
    tags.sort()
    for a_, b in zip(tags, tags[1:]):   # (two lines that end close: their numbers moved apart)
        if b[0] - a_[0] < 26: m = (a_[0] + b[0]) / 2; a_[0], b[0] = m - 13, m + 13
    for ty, s_, tx in tags: d.text_box(SEMI, 10, tx + 14, ty - 15, endw, 30, LEFT, BLACK, s_)


def bar_h(p: Page, a: list[Any], w: float) -> float:
    return LEGEND_H * bool(a[2] or len(a[1]) > 1) + HROW * len(a[0]) + 4 if sideways(p, a, w) else BAR_H


def sideways(p: Page, a: list[Any], w: float) -> bool:
    """One series whose labels are names too long to sit under upright bars: bars lying down, a row each."""
    assert p.app
    return len(a[1]) == 1 and len(a[0]) > 0 and max(p.app.text_w(SANS, 9, s) for s in a[0]) + 14 > (w - 70) / len(a[0])


@component("BarChart(labels: str[], series: Series[], unit?: str)",
           "amounts compared across named things, from zero; two to four series are bars side by side in each group",
           bar_h)
def bar_draw(p: Page, d: Draw, a: list[Any], x: float, y: float, w: float) -> None:
    labels, series, unit = a[0], a[1][:MAX_SERIES], a[2]
    if not series or not labels: return
    legend(d, series, unit, x, y, w, True)
    if sideways(p, a, w):
        vals = (series[0].args[1] + [None] * len(labels))[:len(labels)]
        top = max([abs(v) for v in vals if v is not None] or [1.0]) or 1.0
        lw = min(max(d.app.text_w(SANS, 10.5, s) for s in labels) + 16, w * 0.42)
        said = fmts(vals)
        vw = max(d.app.text_w(SEMI, 10, t) for t in said) + 14
        y += LEGEND_H * bool(unit)
        for i, s in enumerate(labels):
            ry, v = y + i * HROW, vals[i]
            d.text_box(SANS, 10.5, x, ry, lw - 12, HROW - 4, LEFT, DARK, s)
            if v is None: continue
            bw = max(3.0, (w - lw - vw) * abs(v) / top)
            d.fill_rect(x + lw, ry + 9, bw, HROW - 22, BLACK)
            d.text_box(SEMI, 10, x + lw + bw + 10, ry, vw, HROW - 4, LEFT, BLACK, said[i])
        return
    tk = scale(series, True)
    y0, y1 = y + LEGEND_H + 8, y + BAR_H - XAXIS_H
    px0, ypos = axis(d, tk, x, y0, y1, w)
    n, m = len(labels), len(series)
    gw = (x + w - px0) / n
    bw = min(64.0, gw * 0.76 / m)
    zero = ypos(0.0)
    said = fmts(series[0].args[1])
    for i in range(n):
        gx = px0 + gw * i + (gw - bw * m) / 2
        for j, s in enumerate(series):
            v = s.args[1][i] if i < len(s.args[1]) else None
            if v is None: continue
            top, bot = min(ypos(v), zero), max(ypos(v), zero)
            bx = gx + j * bw + 1
            d.fill_rect(bx, top, bw - 2, max(2.0, bot - top), BLACK if FILLS[j] in (WHITE, LIGHT) else FILLS[j])
            if FILLS[j] in (WHITE, LIGHT) and bot - top > 6: d.fill_rect(bx + 2.5, top + 2.5, bw - 7, bot - top - 5, FILLS[j])
            if m == 1 and d.app.text_w(SEMI, 9, said[i]) < gw - 4:
                d.text_box(SEMI, 9, px0 + gw * i, top - 28, gw, 26, CENTRE, BLACK, said[i])
    d.hline(px0, x + w, zero, 2, DARK)
    xlabels(d, labels, [px0 + gw * (i + 0.5) for i in range(n)], y1 + 14)


# ---- a table --------------------------------------------------------------------------------------------------------
ROW_H, HEAD_PT, CELL_PT = 46.0, 9.5, 10.5


def table_parts(p: Page, a: list[Any], w: float) -> tuple[list[list[str]], list[bool], list[float], float]:
    """A table laid out at width w: its cells as text (twelve rows at most), which columns are numbers (set to the
    right), each column's width, the heading's height (a long column name takes two lines)."""
    assert p.app
    cols, rows = a[0], a[1][:MAX_ROWS]
    nc = len(cols)
    num = [bool(rows) and all(isinstance(r[c], (int, float)) or r[c] == "" for r in rows if c < len(r)) for c in range(nc)]
    said = [fmts([r[c] if c < len(r) else None for r in rows]) for c in range(nc)]
    cell = [[said[c][i] for c in range(nc)] for i in range(len(rows))]
    word = [max([p.app.text_w(SEMI, HEAD_PT, x) for x in cols[c].split()] or [0.0]) for c in range(nc)]
    want = [max([word[c]] + [p.app.text_w(SEMI if c == 0 else SANS, CELL_PT, r[c]) for r in cell]) + 26 for c in range(nc)]
    k = w / max(1.0, sum(want))
    cw = [v * k for v in want] if k < 1 else [v + (w - sum(want)) / nc for v in want]
    lines = max([min(2, p.app.text_lines(SEMI, HEAD_PT, cw[c] - 13, cols[c])) for c in range(nc)] or [1])
    return cell, num, cw, lines * p.app.line_h(SEMI, HEAD_PT) + 12


@component("Table(columns: str[], rows: cell[][])", "rows of text and numbers under column names (numbers are set to the right); four columns and twelve rows at most are shown well",
           lambda p, a, w: table_parts(p, a, w)[3] + ROW_H * min(len(a[1]), MAX_ROWS) + (30 if len(a[1]) > MAX_ROWS else 0))
def table_draw(p: Page, d: Draw, a: list[Any], x: float, y: float, w: float) -> None:
    cols = a[0]
    if not cols: return
    cell, num, cw, head_h = table_parts(p, a, w)
    cx = [x + sum(cw[:c]) for c in range(len(cols))]
    for c in range(len(cols)):
        n = min(2, d.app.text_lines(SEMI, HEAD_PT, cw[c] - 13, cols[c]))
        d.text_wrap(SEMI, HEAD_PT, cx[c] + (0 if c == 0 else 13), y + head_h - 12 - n * d.app.line_h(SEMI, HEAD_PT), cw[c] - 13, 2, 0, RIGHT if num[c] else LEFT, GRAY, cols[c])
    d.hline(x, x + w, y + head_h - 3, 2, BLACK)
    for i, r in enumerate(cell):
        ry = y + head_h + i * ROW_H
        if i: d.hline(x, x + w, ry, 1.5, LIGHT)
        for c in range(len(cols)):
            d.text_box(SEMI if c == 0 else SANS, CELL_PT, cx[c] + (0 if c == 0 else 13), ry, cw[c] - 13, ROW_H, RIGHT if num[c] else LEFT, BLACK if c == 0 else DARK, r[c])
    if len(a[1]) > MAX_ROWS:
        d.text_box(SANS, 9, x, y + head_h + len(cell) * ROW_H, w, 30, LEFT, GRAY, "and %d more" % (len(a[1]) - MAX_ROWS))


# ---- buttons that say something back to the model -------------------------------------------------------------------
component("Button(label: str, action: @ToAssistant)", "for Buttons: Button(\"By person\", @ToAssistant(\"Show GDP per person\")) sends that message as the user's next turn")(None)

BTN_H = 60.0


def button_rows(p: Page, a: list[Any], w: float) -> list[list[tuple[Call, float]]]:
    assert p.app
    rows: list[list[tuple[Call, float]]] = [[]]
    used = 0.0
    for b in a[0]:
        bw = min(w, p.app.text_w(SEMI, 10.5, b.args[0]) + 52)
        if rows[-1] and used + bw > w: rows.append([]); used = 0.0
        rows[-1].append((b, bw))
        used += bw + 14
    return rows


@component("Buttons(buttons: Button[])", "follow-ups the user can tap, three at most: last on the page",
           lambda p, a, w: len(button_rows(p, a, w)) * (BTN_H + 12) - 12)
def buttons_draw(p: Page, d: Draw, a: list[Any], x: float, y: float, w: float) -> None:
    for row in button_rows(p, a, w):
        bx = x
        for b, bw in row:
            hot = p.hot0 + len(p.actions)
            p.actions[hot] = str(b.args[1].args[0]) if b.args[1].args else b.args[0]
            d.round_frame(bx, y, bw, BTN_H, BTN_H / 2, 2.5, BLACK)
            d.text_box(SEMI, 10.5, bx, y, bw, BTN_H, CENTRE, BLACK, b.args[0])
            d.hot(hot, bx, y, bw, BTN_H, BTN_H / 2)
            bx += bw + 14
        y += BTN_H + 12


# ---- the tool a model shows a page with -----------------------------------------------------------------------------
EXAMPLE = '''root = Card([head, chart, src])
head = Header("Coffee exports", "2020–2023")
chart = LineChart([2020, 2021, 2022, 2023], [br, vn], "million bags")
br = Series("Brazil", [44.1, 40.4, 39.4, 41.6])
vn = Series("Vietnam", [27.4, 25.9, 29.8, 26.6])
src = Source("Source: International Coffee Organization")'''


def language() -> str:
    """What a model is told about views: the language in a few rules, the components, an example."""
    return ("A view is a short program, one statement a line: `name = value`. The first line is `root = …`; a name may be used "
            "before the line that defines it. A value is a string in double quotes, a number, an array [a, b], a name, or a "
            "component with its arguments in order: Name(arg, arg). Leave an optional argument (marked ?) off the end. "
            "Nothing else: no operators, no variables, no functions, no Markdown inside strings.\n\n"
            "The components:\n" + prompt() + "\n\n"
            "The screen is e-ink, 16 greys, about 44 characters wide: no colour, a few words in a label, one chart or table "
            "in a card, two cards at most. Numbers as numbers (18.7, not \"18.7\"); put the unit in the chart's unit or "
            "the column's name.\n\nAn example:\n" + EXAMPLE)


SHOW_WHAT = ("Show the user a small page beside your answer: a chart, headline numbers, a table. Only when numbers over time or "
             "across things say it better than a sentence; never for an answer that is words. One view an answer; a new "
             "call replaces the last.")


def show_tool(shown: Callable[[Page, str], None], how: bool = True) -> dict[str, Any]:
    """`show` for agentkit.run_turn's TOOLS: `{**views.show_tool(self.shown), …}`. The model sends a view's program;
    SHOWN(page, source) is called when something of it can be drawn, and the model is told what was left out, so it
    can send it again put right. HOW: the language is in the tool's description (False: the model reads it elsewhere:
    agentkit.view_ability gives it as a skill)."""
    def show(inp: dict[str, Any]) -> str:
        src = str(inp.get("view", ""))
        page = parse(src)
        if page.root is None: return "Nothing was shown: " + "; ".join(page.errors) + ". Send the whole view again, put right."
        shown(page, src)
        if page.errors: return "Shown, with parts left out: " + "; ".join(page.errors) + ". Call show again with the whole view put right."
        return "Shown to the user, with your words. Now say in a sentence or two what it shows; don't repeat its numbers one by one."
    return {"show": ({"description": SHOW_WHAT + ("\n\n" + language() if how else ""),
                      "input_schema": {"type": "object", "properties": {"view": {"type": "string", "description": "the view's program"}},
                                       "required": ["view"]}}, show)}
