"""
kit_reader.py — ArticleScreen (e-ink paginated Markdown reader), Contents, GoToPage, ask_about, and Library.
"""
import json
import os
import re
import time
from typing import Any, Callable, TypedDict

import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT,
    MARGIN, RD_FAST, RIGHT, SANS, SEMI, WHITE, Draw, Ev, Screen,
)
from kit_screens import LIST_Y, Confirm, KitScreen, ListScreen, trash_button
from kit_audio import (
    HOT_ART_CARD, HOT_ART_FASTER, HOT_ART_SLOWER, HOT_ART_TTS_MORE, HOT_ART_VOICE,
    SP_H, SP_PILL_W, SP_W, TTS_CARET, TTS_S, voice_card, voice_card_tap,
)

# ---- an article, read in pages ----------------------------------------------------------------------------------------
# Paged article reader: faint centered title above the text, top-bar read-aloud button (speaking head + ▾ speed/voice,
# underlining the sentence being said), Aa typography sheet (size, bold, font, spacing, margins, align), contents/page
# jump, and Ask (opens the Agent's book chat with the full article as context).
HOT_ART_PREV, HOT_ART_NEXT, HOT_ART_AA, HOT_ART_ASK, HOT_ART_LISTEN, HOT_ART_PAGE = 9400, 9401, 9402, 9403, 9404, 9405
HOT_ART_GOTO, HOT_ART_LINK0 = 9408, 9420   # (links: 9420–9499)
HOT_ART_SHEET, HOT_ART_SIZE, HOT_ART_BOLD = 9510, 9511, 9512
HOT_ART_FONT0, HOT_ART_SPACING0, HOT_ART_MARGIN0, HOT_ART_ALIGN0 = 9520, 9530, 9540, 9550
ART_SIZES: "tuple[float, ...]" = (9.0, 10.0, 10.5, 11.0, 12.0, 12.5, 13.5, 15.0, 17.0)   # Aa's sizes (the body's)
ART_MARGINS: "tuple[float, ...]" = (22.0, 44.0, 76.0)   # Aa's margins: Narrow, Normal, Wide (each side)
ART_X, ART_W = 44.0, DW - 88.0                     # the text's column at Normal margins
ART_BAR_Y = HEADER_H + 7.0                          # how far in: a thin bar just under the header (as Read Along's), its % at the right
ART_TITLE_Y = HEADER_H + 14.0                       # the faint title's band (34 high), the % at its right
ART_TOP, ART_FOOT = HEADER_H + 56.0, DH - 78.0      # the text's band on a page
ART_SHEET_ROW = 74.0                                # Aa's sheet: a row's height (six rows)
ART_SHEET_Y = DH - 6 * ART_SHEET_ROW - 24.0         # … its top edge
_READER_FILE = ".reader.json"                       # in app.data: the type chosen, and each article's place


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
        cw, h, t = DW - MARGIN - cx, 54.0, self.ty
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


