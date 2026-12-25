"""
pyapps/storytime — Storytime: queues story and illustration-booklet jobs on ABVStudio and collects the finished works
on a local shelf. Reading and listening delegate to Books via app.open_book(). Pure Python, sandboxed (replaces
src/apps/app_storytime.c + device/storytime-sync.sh).
"""
from __future__ import annotations

import os
import random
import time
from datetime import datetime
from typing import Any

import kit
from slate import (
    Screen, Draw, Ev,
    SANS, SEMI, BOLD, SERIF, SERIF_I, SERIF_B,
    LEFT, CENTRE, RIGHT,
    BLACK, DARK, GRAY, LIGHT, WHITE,
    DW, DH, MARGIN, HEADER_H, HOT_BACK, HOT_PREV, HOT_NEXT,
    RD_FAST, RD_FULL, PG_POP, pager_event, log,
)
from sync import StorySync, _read_text, _write_atomic

# ---- Settings (apps:info:storytime) ----
class StorytimeSettings(kit.Settings):
    title = "Storytime"
    minutes: int = kit.Choice(
        "Length to start with", [30, 60, 90], default=30,
        heading="A NEW STORY", names=["30 min", "60 min", "90 min"],
    )


# ---- Built-in illustration styles (fallback when styles.tsv hasn't been fetched yet) ----
DEFAULT_STYLES = [
    ("crayon", "Crayon", "", ""),
    ("charcoal", "Charcoal", "", ""),
    ("woodcut", "Woodcut", "", ""),
    ("engraving", "Engraving", "", ""),
    ("pencil", "Pencil", "", ""),
    ("inkwash", "Ink wash", "", ""),
    ("picturebook", "Picture book", "", ""),
    ("courtroom", "Courtroom sketch", "", ""),
    ("photo", "Photograph", "", ""),
    ("photo60", "1960s photograph", "", ""),
    ("colour", "Colour film", "", ""),
]

LENS = (30, 60, 90)
COLS, ROWS = 3, 2
PER_PAGE = COLS * ROWS
GAP = 24.0
CW = (DW - 2 * MARGIN - (COLS - 1) * GAP) / COLS
TITLE_PT, TITLE_MIN, BOOK_PT = 10.0, 7.0, 8.0
THICK_MAX = 20.0
PAMPHLET_WORDS = 3000
GRID_Y = HEADER_H + 52.0
PAGER_Y = DH - 56.0
RH = (PAGER_Y - GRID_Y) / ROWS

SCV_W = 232.0
SCV_H = SCV_W * 4.0 / 3.0


def _field(s: str) -> str:
    return "" if not s or s == "-" else s


def _int(s: str) -> int:
    try: return int(s)
    except (TypeError, ValueError): return 0


def _from_story_row(line: str) -> dict[str, Any]:
    f = (line.split("\t") + ["-"] * 21)[:21]
    st = _field(f[1])
    stage = _field(f[14]) if st == "failed" else _field(f[2])
    return {
        "id": _field(f[0]), "status": st, "stage": stage, "progress": _int(f[3]),
        "book": _field(f[4]), "btitle": _field(f[5]), "author": _field(f[6]),
        "minutes": _int(f[7]), "model": _field(f[8]), "title": _field(f[9]),
        "teaser": _field(f[10]), "words": _int(f[11]), "created": _int(f[12]),
        "finished": _int(f[13]), "mode": _field(f[17]), "kind": _field(f[18]),
        "pics": _int(f[19]), "picmodel": _field(f[20]), "style": "",
        "path": "", "cover": "", "opened": False,
    }


def _from_booklet_row(line: str) -> dict[str, Any]:
    f = (line.split("\t") + ["-"] * 16)[:16]
    st = _field(f[1])
    stage = _field(f[12]) if st == "failed" else _field(f[2])
    return {
        "id": _field(f[0]), "status": st, "stage": stage, "progress": _int(f[3]),
        "book": _field(f[4]), "btitle": _field(f[5]), "author": _field(f[6]),
        "pics": _int(f[7]), "style": _field(f[8]), "title": _field(f[9]),
        "created": _int(f[10]), "finished": _int(f[11]), "picmodel": _field(f[15]),
        "minutes": 0, "model": "", "teaser": "", "words": 0, "mode": "", "kind": "booklet",
        "path": "", "cover": "", "opened": False,
    }


def _req_vals(text: str) -> dict[str, str]:
    out: dict[str, str] = {}
    for l in text.splitlines():
        if "=" in l:
            k, v = l.split("=", 1)
            out[k.strip()] = v.strip()
    return out


def _thickness(words: int) -> float:
    t = words / 400.0
    return 4.0 if t < 4.0 else 20.0 if t > 20.0 else t


def _minutes_of(s: dict[str, Any]) -> int:
    return (s["words"] + 75) // 150 if s.get("words", 0) > 0 else s.get("minutes", 0)


def _when(ts: int) -> str:
    if ts <= 0:
        return ""
    return datetime.fromtimestamp(ts).strftime("%b %e").replace("  ", " ")


def _unesc_tsv(s: str) -> str:
    out = []
    i = 0
    while i < len(s):
        if s[i] == "\\" and i + 1 < len(s):
            i += 1
            out.append("\n" if s[i] == "n" else "\t" if s[i] == "t" else s[i])
        else:
            out.append(s[i])
        i += 1
    return "".join(out)


def _words_fit(app, font: int, pt: float, minpt: float, w: float, h: float, maxl: int, text: str) -> tuple[float, list[str]]:
    """Whole-word text fit choosing the largest size in [minpt..pt] that fits within w × h in <= maxl lines."""
    pieces: list[tuple[str, bool]] = []
    for word in (text or "").replace("\n", " ").split():
        parts = []
        cur = ""
        for ch in word:
            cur += ch
            if ch == "-" and len(cur) > 1:
                parts.append(cur)
                cur = ""
        if cur:
            parts.append(cur)
        for idx, p in enumerate(parts):
            pieces.append((p, idx > 0))
    if not pieces:
        return pt, [""]

    def layout(sz: float) -> tuple[list[str], bool]:
        lines: list[str] = []
        cur = ""
        too_wide = False
        for p, join in pieces:
            if app.text_w(font, sz, p) > w:
                too_wide = True
            cand = (cur + ("" if join else " ") + p) if cur else p
            if not cur or app.text_w(font, sz, cand) <= w:
                cur = cand
            else:
                lines.append(cur)
                cur = p
        if cur:
            lines.append(cur)
        return lines or [""], too_wide

    best_pt = minpt
    best_lines: list[str] = [""]
    sz = pt
    while sz >= minpt - 0.01:
        lh = app.line_h(font, sz)
        lines, lng = layout(sz)
        if not lng and len(lines) <= maxl and len(lines) * lh <= h + 0.5:
            best_pt, best_lines = sz, lines
            break
        sz -= 0.5
    else:
        best_pt = minpt
        best_lines, _ = layout(minpt)

    lh = max(1.0, app.line_h(font, best_pt))
    room = max(1, min(maxl, int(h / lh)))
    if len(best_lines) > room:
        kept = best_lines[:room - 1]
        tail = " ".join(best_lines[room - 1:]).rstrip("-,;:")
        kept.append(app.fit_text(tail, font, best_pt, w))
        best_lines = kept
    else:
        best_lines = [app.fit_text(ln, font, best_pt, w) if app.text_w(font, best_pt, ln) > w else ln for ln in best_lines]
    return best_pt, best_lines


def _words_draw(d: Draw, app, font: int, pt: float, lines: list[str], x: float, y: float, w: float, align: int, g: int) -> float:
    lh = app.line_h(font, pt)
    for ln in lines:
        d.text_box(font, pt, x, y, w, lh + 2, align, g, ln)
        y += lh
    return y


def _icon_trash(d: Draw, cx: float, cy: float, s: float, g: int) -> None:
    w, h = s * 0.54, s * 0.62
    x, y = cx - w / 2, cy - h / 2 + s * 0.06
    d.hline(cx - w * 0.65, cx + w * 0.65, y - 4, 2.5, g)
    d.round_frame(cx - w * 0.25, y - 10, w * 0.5, 7, 2, 2.0, g)
    d.round_frame(x, y, w, h, 4, 2.5, g)
    for k in (-0.22, 0.0, 0.22):
        d.line(cx + k * w, y + 6, cx + k * w, y + h - 6, 2.0, g)


def _icon_storybook(d: Draw, cx: float, cy: float, s: float, g: int) -> None:
    w, h = s * 0.84, s * 0.62
    d.round_frame(cx - w / 2, cy - h / 2, w, h, 4, 2.2, g)
    d.line(cx, cy - h / 2, cx, cy + h / 2, 2.0, g)


# ---- Shared jacket / cover / pending / prints drawing ----
def _draw_jacket(d: Draw, app, x: float, y: float, w: float, h: float, title: str, book: str, pt: float) -> None:
    d.round_rect(x, y, w, h, 3, WHITE)
    d.round_frame(x, y, w, h, 3, 1.5, BLACK)
    d.hline(x + w * 0.14, x + w * 0.86, y + h * 0.14, 2.5, BLACK)
    d.hline(x + w * 0.14, x + w * 0.86, y + h * 0.14 + 7, 1, BLACK)
    d.hline(x + w * 0.14, x + w * 0.86, y + h * 0.82, 1, BLACK)
    d.hline(x + w * 0.14, x + w * 0.86, y + h * 0.82 + 7, 2.5, BLACK)
    tpt, tlines = _words_fit(app, SERIF, pt, max(5.5, pt * 0.48), w * 0.84, h * 0.60, 5, title or "Untitled")
    _words_draw(d, app, SERIF, tpt, tlines, x + w * 0.08, y + h * 0.48 - len(tlines) * app.line_h(SERIF, tpt) / 2,
                w * 0.84, CENTRE, BLACK)
    apt, alines = _words_fit(app, SERIF_I, pt * 0.52, max(5.0, pt * 0.38), w * 0.84, app.line_h(SERIF_I, pt * 0.52), 1,
                             "after " + (book or "a book"))
    _words_draw(d, app, SERIF_I, apt, alines, x + w * 0.08,
                y + h * 0.86 + (h * 0.12 - app.line_h(SERIF_I, apt)) / 2, w * 0.84, CENTRE, DARK)


def _draw_cover_book(d: Draw, app, x: float, y: float, w: float, h: float, s: dict[str, Any], pt: float, fresh: bool, thick: float) -> None:
    n = max(2, int(thick / 2.2))
    d.round_rect(x + thick + 5, y + thick / 2 + 5, w, h, 2, LIGHT)
    for k in range(n, 0, -1):
        dx = thick * k / n
        dy = thick / 2 * k / n
        d.round_rect(x + dx, y + dy, w, h, 1.5, WHITE)
        d.round_frame(x + dx, y + dy, w, h, 1.5, 1.4 if k == n else 0.7, BLACK if k == n else GRAY)
    cov = s.get("cover", "")
    if cov and os.path.isfile(cov):
        d.round_rect(x, y, w, h, 2, WHITE)
        d.image(cov, x, y, w, h, mode=1)
        d.round_frame(x - 1, y - 1, w + 2, h + 2, 2, 1.4, BLACK)
    else:
        _draw_jacket(d, app, x, y, w, h, s.get("title", ""), s.get("btitle", ""), pt)
    if s.get("words", 0) >= PAMPHLET_WORDS:
        hx = x + w * 0.045
        d.line(hx, y + 1, hx, y + h - 1, 2.2, WHITE)
        d.line(hx + 2, y + 1, hx + 2, y + h - 1, 1.0, DARK)
    if fresh:
        tw = app.text_w(SEMI, pt * 0.55, "New") + 22
        th = app.line_h(SEMI, pt * 0.55) + 8
        bx = x + w * 0.045 + 10
        d.round_rect(bx, y + 8, tw, th, th / 2, BLACK)
        d.round_frame(bx, y + 8, tw, th, th / 2, 1.5, WHITE)
        d.text_box(SEMI, pt * 0.55, bx, y + 8, tw, th, CENTRE, WHITE, "New")


def _draw_prints(d: Draw, app, x: float, y: float, w: float, h: float, s: dict[str, Any], pt: float, fresh: bool) -> None:
    d.round_rect(x + 13, y + 9, w, h, 2, LIGHT)
    for k in (2, 1):
        d.round_rect(x + k * 5, y + k * 3, w, h, 2, WHITE)
        d.round_frame(x + k * 5, y + k * 3, w, h, 2, 0.9, GRAY)
    d.round_rect(x, y, w, h, 2, WHITE)
    d.round_frame(x, y, w, h, 2, 1.4, BLACK)
    cov = s.get("cover", "")
    if cov and os.path.isfile(cov):
        d.image(cov, x + 7, y + 7, w - 14, h - 14, mode=0)
    else:
        tpt, tlines = _words_fit(app, SERIF, pt, pt * 0.6, w * 0.8, h * 0.5, 4, s.get("btitle") or "A book")
        _words_draw(d, app, SERIF, tpt, tlines, x + w * 0.1,
                    y + h * 0.42 - len(tlines) * app.line_h(SERIF, tpt) / 2, w * 0.8, CENTRE, BLACK)
        apt, alines = _words_fit(app, SERIF_I, pt * 0.6, pt * 0.45, w * 0.8, app.line_h(SERIF_I, pt * 0.6), 1, "illustrated")
        _words_draw(d, app, SERIF_I, apt, alines, x + w * 0.1, y + h * 0.7, w * 0.8, CENTRE, DARK)
    if fresh:
        tw = app.text_w(SEMI, pt * 0.55, "New") + 22
        th = app.line_h(SEMI, pt * 0.55) + 8
        d.round_rect(x + 12, y + 12, tw, th, th / 2, BLACK)
        d.round_frame(x + 12, y + 12, tw, th, th / 2, 1.5, WHITE)
        d.text_box(SEMI, pt * 0.55, x + 12, y + 12, tw, th, CENTRE, WHITE, "New")


def _draw_pending(d: Draw, app, x: float, y: float, w: float, h: float, s: dict[str, Any], pt: float, tab: int) -> None:
    d.round_rect(x, y, w, h, 3, WHITE)
    d.dashed_line(x, y, x + w, y, 2, 10, GRAY)
    d.dashed_line(x, y + h, x + w, y + h, 2, 10, GRAY)
    d.dashed_line(x, y, x, y + h, 2, 10, GRAY)
    d.dashed_line(x + w, y, x + w, y + h, 2, 10, GRAY)
    if tab:
        d.round_frame(x + w / 2 - h * 0.1, y + h * 0.1, h * 0.2, h * 0.15, 4, 2.5, GRAY)
        d.disc(x + w / 2 + h * 0.04, y + h * 0.14, h * 0.018, GRAY)
        d.line(x + w / 2 - h * 0.08, y + h * 0.23, x + w / 2 - h * 0.02, y + h * 0.16, 2.5, GRAY)
        d.line(x + w / 2 - h * 0.02, y + h * 0.16, x + w / 2 + h * 0.08, y + h * 0.23, 2.5, GRAY)
    else:
        _icon_storybook(d, x + w / 2, y + h * 0.17, h * 0.17, GRAY)
    sub = app.style_label(s.get("style", "")) if tab else ("%d min" % s.get("minutes", 30))
    pad = 10.0 if w < 140.0 else 14.0
    apt, alines = _words_fit(app, SERIF_I, pt * 0.66, 5.5, w - 2 * pad, h * 0.18, 1, sub)
    _words_draw(d, app, SERIF_I, apt, alines, x + pad, y + h * 0.30, w - 2 * pad, CENTRE, DARK)
    failed = s.get("status") == "failed"
    txt = ("Failed: " if failed else "") + (s.get("stage") or s.get("status") or "")
    spt, slines = _words_fit(app, SEMI, pt * 0.62, 5.5, w - 2 * pad, h * 0.34, 4, txt)
    _words_draw(d, app, SEMI, spt, slines, x + pad, y + h * 0.48, w - 2 * pad, CENTRE, BLACK)
    if not failed and s.get("status") not in ("waiting", "sent"):
        d.progress_bar(x + pad, y + h * 0.84, w - 2 * pad, 14, max(0.0, min(1.0, s.get("progress", 0) / 100.0)))


# ---- Shelf Screen ----
class ShelfScreen(Screen):
    name = "storytime"
    HOT_NEW, HOT_STATUS, HOT_TAB0, HOT_CARD0 = 1, 2, 50, 100

    def __init__(self, app: "StorytimeApp"):
        super().__init__(app)
        self.page = 0
        self._tick_gen = 0

    def enter(self) -> None:
        self.app.load_tab()
        self.app.load_styles()
        self.app.reload()
        self.page = 0
        self.app.sync_now()
        self._arm_tick()

    def resume(self) -> None:
        self.app.reload()
        self._arm_tick()

    def leave(self) -> None:
        self._tick_gen += 1

    def _arm_tick(self) -> None:
        self._tick_gen += 1
        gen = self._tick_gen
        def tick():
            if gen != self._tick_gen or not self.app.visible:
                return
            every = 60.0 if self.app.pend else 600.0
            if self.app.is_online() and time.monotonic() - self.app.synced_at > every:
                self.app.sync_now()
            self._arm_tick()
        self.app.after(15.0, tick)

    def _slots(self) -> int:
        return len(self.app.pend) + len(self.app.shelf)

    def _npages(self) -> int:
        n = self._slots()
        return (n + PER_PAGE - 1) // PER_PAGE if n else 1

    def _card_title(self, k: int) -> str:
        np = len(self.app.pend)
        s = self.app.pend[k] if k < np else self.app.shelf[k - np]
        if self.app.tab:
            if s.get("pics", 0) > 0:
                return "%d picture%s \u00b7 %s" % (s["pics"], "" if s["pics"] == 1 else "s", self.app.style_label(s.get("style", "")))
            return "Illustrations" if k < np else self.app.style_label(s.get("style", ""))
        return "A new story" if k < np else (s.get("title") or "Untitled")

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Storytime", "New", self.HOT_NEW)
        tx = d.text_tabs(self.HOT_TAB0, ["Stories", "Illustrated"], a.tab)
        st = a.status_line()
        if st:
            st = a.fit_text(st, SANS, 9, max(40.0, DW - MARGIN - tx - 4))
            d.text_box(SANS, 9, tx, HEADER_H + 8, DW - MARGIN - tx, 40, RIGHT, DARK, st)
        d.hot_plain(self.HOT_STATUS, tx, HEADER_H, DW - MARGIN - tx, 52)

        nslots = self._slots()
        if not nslots:
            msg = ("No illustrations yet.\n\nTap New, pick a book, choose Illustrations and a style: an agent on "
                   "ABVStudio finds the passages that would make good pictures, and draws them."
                   if a.tab else
                   "No stories yet.\n\nTap New, pick a book you love, and an agent on ABVStudio writes a new story in its "
                   "world: its plot, its people and its ending are a surprise.")
            d.text_wrap(SANS, 12, MARGIN, GRID_Y + 60, DW - 2 * MARGIN, 8, 0, LEFT, DARK, msg)
            return

        np = self._npages()
        if self.page >= np:
            self.page = np - 1

        book_room = a.line_h(SERIF_I, BOOK_PT) + 4.0
        title_room = 2.6 * a.line_h(SERIF_B, 8.0)
        cvh = max(110.0, RH - book_room - 12.0 - title_room - 14.0)
        cvw = cvh * 3.0 / 4.0

        page_pt = TITLE_PT
        for slot in range(PER_PAGE):
            k = self.page * PER_PAGE + slot
            if k >= nslots:
                break
            pt, _ = _words_fit(a, SERIF_B, TITLE_PT, TITLE_MIN, CW - 4, title_room, 3, self._card_title(k))
            if pt < page_pt:
                page_pt = pt

        npend = len(a.pend)
        for slot in range(PER_PAGE):
            k = self.page * PER_PAGE + slot
            if k >= nslots:
                break
            isp = k < npend
            s = a.pend[k] if isp else a.shelf[k - npend]
            thick = 0.0 if isp else (10.0 if a.tab else _thickness(s.get("words", 0)))
            col = MARGIN + (slot % COLS) * (CW + GAP)
            x = col + (CW - cvw - thick) / 2.0
            y = GRID_Y + (slot // COLS) * RH

            bpt, blines = _words_fit(a, SERIF_I, BOOK_PT, 6.5, CW - 8, a.line_h(SERIF_I, BOOK_PT), 1, s.get("btitle") or "A book")
            _words_draw(d, a, SERIF_I, bpt, blines, col + 4, y, CW - 8, CENTRE, DARK)

            cy = y + book_room
            if isp:
                _draw_pending(d, a, x, cy, cvw, cvh, s, 12.0, a.tab)
            elif a.tab:
                _draw_prints(d, a, x, cy, cvw, cvh, s, 12.0, not s.get("opened"))
            else:
                _draw_cover_book(d, a, x, cy, cvw, cvh, s, 12.0, not s.get("opened"), thick)

            tpt, tlines = _words_fit(a, SERIF_B, page_pt, page_pt, CW - 4, title_room, 3, self._card_title(k))
            _words_draw(d, a, SERIF_B, tpt, tlines, col + 2, cy + cvh + 12.0, CW - 4, CENTRE,
                        DARK if isp else BLACK)
            d.hot_shape(self.HOT_CARD0 + k, col - 6, y - 6, CW + 12, RH - 4,
                        col, cy + cvh + 8.0, CW, title_room + 6, 8)

        d.pager(PAGER_Y, self.page, np)
        d.dock_pages(self.page, np)

    def event(self, e: Ev) -> None:
        a = self.app
        np = self._npages()
        if e.type == "tap" and e.hot == HOT_BACK:
            a.pop()
            return
        res = pager_event(e, self.page, np, PG_POP)
        if res is not None:
            if res == -1:
                a.pop()
            else:
                self.page = res
                a.redraw(RD_FULL)
            return
        if e.type != "tap":
            return
        if e.hot == self.HOT_NEW:
            a.push(NewScreen)
            return
        if e.hot == self.HOT_STATUS:
            a.sync_now()
            a.redraw(RD_FAST)
            return
        if self.HOT_TAB0 <= e.hot < self.HOT_TAB0 + 2:
            nt = e.hot - self.HOT_TAB0
            if nt != a.tab:
                a.tab = nt
                _write_atomic(a.p("tab"), "1" if nt else "0")
                self.page = 0
                a.reload()
                a.redraw(RD_FULL)
            return
        if self.HOT_CARD0 <= e.hot < self.HOT_CARD0 + self._slots():
            k = e.hot - self.HOT_CARD0
            npend = len(a.pend)
            if k < npend:
                a.push(StoryScreen, a.pend[k]["id"], True)
            else:
                item = a.shelf[k - npend]
                if a.tab:
                    a.push(ViewScreen, item["id"])
                else:
                    a.push(StoryScreen, item["id"], False)


# ---- Story Detail Screen ----
class StoryScreen(Screen):
    name = "storytime-story"
    HOT_LISTEN, HOT_READ, HOT_DELETE = 1, 2, 3

    def __init__(self, app: "StorytimeApp", sid: str, is_pend: bool = False, auto_read: bool = False):
        super().__init__(app)
        self.sid = sid
        self.is_pend = is_pend
        self.auto_read = auto_read

    def _cur(self) -> dict[str, Any] | None:
        arr = self.app.pend if self.is_pend else self.app.shelf
        for s in arr:
            if s["id"] == self.sid:
                return s
        return arr[0] if (not self.sid and arr) else None

    def enter(self) -> None:
        if not self.app.shelf and not self.app.pend:
            self.app.reload()
        self.app.refresh_models()
        if self.auto_read:
            self.auto_read = False
            c = self._cur()
            if c and not self.is_pend:
                self.app.after(0.05, lambda: self._open_reader(c, 0))

    def _open_reader(self, c: dict[str, Any], listen: int) -> None:
        a = self.app
        _write_atomic(a.p("opened", c["id"]), "")
        c["opened"] = True
        author = "Storytime \u00b7 after %s" % (c.get("author") or c.get("btitle") or "a book")
        log("storytime: %s %s" % ("listen to" if listen else "read", c.get("title", "")))
        a.open_book(file=c["path"], title=c.get("title") or "Story", author=author,
                    cover=c.get("cover", ""), listen=listen)

    def _detail(self, d: Draw, x: float, y: float, w: float, label: str, val: str) -> float:
        if not val:
            return y
        lw = 128.0
        d.text_box(SANS, 8.5, x, y, lw, self.app.line_h(SANS, 8.5) + 4, LEFT, GRAY, label)
        vpt, vlines = _words_fit(self.app, SANS, 9.0, 7.5, w - lw, self.app.line_h(SANS, 9.0) * 2.0, 2, val)
        return _words_draw(d, self.app, SANS, vpt, vlines, x + lw, y, w - lw, LEFT, BLACK) + 8.0

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        c = self._cur()
        if not c:
            d.header("Story")
            return
        failed = self.is_pend and c.get("status") == "failed"
        d.header(("Being drawn" if a.tab else "Being written") if self.is_pend else "Story",
                 ("Remove" if failed else "Cancel") if self.is_pend else "Delete", self.HOT_DELETE)

        x, y = MARGIN, HEADER_H + 22.0
        thick = 0.0 if self.is_pend else _thickness(c.get("words", 0)) * 1.2
        if self.is_pend:
            _draw_pending(d, a, x, y, SCV_W, SCV_H, c, 14.0, a.tab)
        else:
            _draw_cover_book(d, a, x, y, SCV_W, SCV_H, c, 14.0, False, thick)
        bottom = y + SCV_H + thick / 2.0

        rx = MARGIN + SCV_W + 46.0
        rw = DW - MARGIN - rx
        ry = y - 4.0
        ti = ("Illustrations" if a.tab else "A new story") if self.is_pend else (c.get("title") or "Untitled")
        tpt, tlines = _words_fit(a, SERIF_B, 13.5, 10.0, rw, a.line_h(SERIF_B, 12.0) * 3.5, 4, ti)
        ry = _words_draw(d, a, SERIF_B, tpt, tlines, rx, ry, rw, LEFT, BLACK) + 8.0

        bpt, blines = _words_fit(a, SERIF_I, 11.0, 9.0, rw, a.line_h(SERIF_I, 11.0) * 2.0, 2, c.get("btitle") or "A book")
        ry = _words_draw(d, a, SERIF_I, bpt, blines, rx, ry, rw, LEFT, BLACK)
        if c.get("author"):
            apt, alines = _words_fit(a, SANS, 9.0, 7.5, rw, a.line_h(SANS, 9.0), 1, "by " + c["author"])
            ry = _words_draw(d, a, SANS, apt, alines, rx, ry + 2.0, rw, LEFT, DARK)
        ry += 16.0
        d.hline(rx, rx + rw, ry, 1.0, LIGHT)
        ry += 18.0

        mn = a.model_label(c.get("model", ""))
        if self.is_pend and a.tab:
            ry = self._detail(d, rx, ry, rw, "Style", a.style_label(c.get("style", "")))
            if c.get("pics", 0) > 0:
                ry = self._detail(d, rx, ry, rw, "Pictures", str(c["pics"]))
            ry = self._detail(d, rx, ry, rw, "Now", c.get("stage") or c.get("status") or "")
        elif self.is_pend:
            ry = self._detail(d, rx, ry, rw, "Length", "%d minutes" % c.get("minutes", 30))
            ry = self._detail(d, rx, ry, rw, "Writer", mn)
            ry = self._detail(d, rx, ry, rw, "Now", c.get("stage") or c.get("status") or "")
        else:
            ry = self._detail(d, rx, ry, rw, "Length", "%d min \u00b7 %s words" % (_minutes_of(c), "{:,}".format(c.get("words", 0))))
            wstr = _when(c.get("finished", 0))
            ry = self._detail(d, rx, ry, rw, "Writer", mn + ((", " + wstr) if (mn and wstr) else wstr))
            mode_txt = ("In one go" if c.get("mode") == "oneshot"
                        else "In stages: ideas, a plan, scenes, an edit" if c.get("mode") else "")
            ry = self._detail(d, rx, ry, rw, "Method", mode_txt)
            if c.get("kind"):
                ry = self._detail(d, rx, ry, rw, "Kind", c["kind"][:1].upper() + c["kind"][1:])
            if c.get("pics", 0) or c.get("picmodel"):
                pm = (", by " + c["picmodel"]) if c.get("picmodel") else ""
                pstr = ("Cover and %d%s" % (c["pics"], pm)) if c.get("pics", 0) else ("Cover%s" % pm)
                ry = self._detail(d, rx, ry, rw, "Pictures", pstr)

        by = DH - 24.0 - 86.0
        ty = max(bottom, ry) + 20.0
        if not self.is_pend and c.get("teaser") and by - 14.0 - ty > a.line_h(SERIF_I, 8.5):
            zpt, zlines = _words_fit(a, SERIF_I, 11.0, 8.5, DW - 2 * MARGIN - 16, by - 14.0 - ty, 4, c["teaser"])
            _words_draw(d, a, SERIF_I, zpt, zlines, MARGIN + 8, ty, DW - 2 * MARGIN - 16, LEFT, BLACK)
        if not self.is_pend:
            bw = (DW - 2 * MARGIN - 24.0) / 2.0
            d.button(self.HOT_LISTEN, MARGIN, by, bw, 86, "Listen", 1)
            d.button(self.HOT_READ, MARGIN + bw + 24.0, by, bw, 86, "Read", 0)

    def _delete_confirmed(self) -> None:
        a = self.app
        c = self._cur()
        if not c:
            return
        if self.is_pend:
            _write_atomic(a.p("requests", c["id"] + ".cancel"), "")
            log("storytime: cancel %s" % c["id"])
            a.reload()
            a.sync_now()
            a.pop()
            return
        log("storytime: delete %s (%s)" % (c["id"], c.get("title", "")))
        _write_atomic(a.p("deleted", c["id"]), "")
        for path in (c.get("path", ""), c.get("cover", ""), a.p("stories", c["id"] + ".tsv"), a.p("opened", c["id"])):
            if path:
                try: os.unlink(path)
                except OSError: pass
        a.reload()
        a.pop()

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        c = self._cur()
        if not c:
            return
        if e.hot == self.HOT_LISTEN and not self.is_pend:
            self._open_reader(c, 1)
        elif e.hot == self.HOT_READ and not self.is_pend:
            self._open_reader(c, 0)
        elif e.hot == self.HOT_DELETE:
            failed = self.is_pend and c.get("status") == "failed"
            title = ("Remove this request?" if failed else "Cancel this request?") if self.is_pend else "Delete this story?"
            body = "Its progress on the server is discarded." if self.is_pend else "Its file and cover are removed from the slate."
            verb = ("Remove" if failed else "Cancel it") if self.is_pend else "Delete"
            kit.Confirm.ask(self.app, e, title, body, self._delete_confirmed, yes=verb)


# ---- New Story / Illustrations Screen ----
class NewScreen(Screen):
    name = "storytime-new"
    HOT_BOOK, HOT_GO, HOT_MODEL, HOT_STYLE = 1, 2, 3, 4
    HOT_LEN0, HOT_KIND0 = 10, 20

    def __init__(self, app: "StorytimeApp"):
        super().__init__(app)
        self.minutes = 30
        self.new_kind = 0
        self.new_style = ""
        self.note = ""

    def enter(self) -> None:
        a = self.app
        self.note = ""
        self.minutes = int(a.settings.minutes)
        self.new_kind = 1 if _read_text(a.p("new_kind")).strip() == "1" else 0
        self.new_style = _read_text(a.p("style")).strip()
        a.load_styles()
        a.load_saved_book()
        a.refresh_models()

    def resume(self) -> None:
        self.new_style = _read_text(self.app.p("style")).strip()

    def _go_button(self, d: Draw, y: float, label: str, ready: bool) -> None:
        if ready:
            d.button(self.HOT_GO, MARGIN, y, DW - 2 * MARGIN, 90, label, 1)
        else:
            d.round_rect(MARGIN, y, DW - 2 * MARGIN, 90, 16, LIGHT)
            d.text_box(SEMI, 13, MARGIN, y, DW - 2 * MARGIN, 90, CENTRE, GRAY, label)
            d.hot(self.HOT_GO, MARGIN, y, DW - 2 * MARGIN, 90, 16)

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("New")
        d.text_box(SEMI, 9, MARGIN, HEADER_H + 14, DW - 2 * MARGIN, 34, LEFT, DARK, "IN THE WORLD OF")
        y = HEADER_H + 52.0
        card_h = 116.0
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, card_h, 16, 2.5, BLACK)
        if a.book_rel or a.book_title:
            cx, cy = MARGIN + 16, y + 10
            first_ch = (a.book_title or a.book_rel)[:1].upper() or "B"
            d.round_frame(cx, cy, 68, 96, 6, 2, BLACK)
            d.text_box(SERIF, 24, cx, cy, 68, 96, CENTRE, BLACK, first_ch)
            tx = MARGIN + 102
            tw = DW - MARGIN - tx - 46
            d.text_wrap(SEMI, 13, tx, y + 14, tw, 2, 0, LEFT, BLACK, a.book_title or a.book_rel)
            if a.book_author:
                d.text_box(SANS, 10, tx, y + 72, tw, 32, LEFT, DARK, a.fit_text(a.book_author, SANS, 10, tw))
        else:
            d.text_box(SANS, 13, MARGIN + 28, y, DW - 2 * MARGIN - 60, card_h, LEFT, BLACK, "Choose a book")
        d.text_box(SANS, 16, DW - MARGIN - 48, y, 36, card_h, CENTRE, BLACK, "\u203a")
        d.hot(self.HOT_BOOK, MARGIN, y, DW - 2 * MARGIN, card_h, 16)
        y += card_h + 8.0

        if a.book_preparing:
            d.text_box(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 30, LEFT, DARK, "Preparing %s\u2026" % (a.book_title or "the book"))
        elif self.note:
            d.text_box(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 30, LEFT, BLACK, self.note)
        y += 38.0

        # Mode toggle
        kw = (DW - 2 * MARGIN) / 2.0
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, 64, 32, 2.5, BLACK)
        for k, lbl in enumerate(("A new story", "Illustrations")):
            kx = MARGIN + k * kw
            if k == self.new_kind:
                d.round_rect(kx + 4, y + 4, kw - 8, 56, 28, BLACK)
            d.text_box(SEMI if k == self.new_kind else SANS, 11.5, kx, y, kw, 64, CENTRE,
                       WHITE if k == self.new_kind else BLACK, lbl)
            d.hot(self.HOT_KIND0 + k, kx, y, kw, 64, 28)
        y += 84.0

        ready = bool(a.book_sha and a.book_tgz and not a.book_preparing)
        if self.new_kind:
            d.text_box(SEMI, 9, MARGIN, y, DW - 2 * MARGIN, 34, LEFT, DARK, "DRAWN AS")
            y += 38.0
            ch = 152.0
            sx, sw, sh = MARGIN + 16, 102.0, 136.0
            lx = sx + sw + 22.0
            lw = DW - MARGIN - 48 - lx
            d.round_frame(MARGIN, y, DW - 2 * MARGIN, ch, 16, 2.5, BLACK)
            sp = a.p("styles", self.new_style + ".jpg") if self.new_style else ""
            if sp and os.path.isfile(sp):
                d.image(sp, sx, y + 8, sw, sh, mode=0)
            else:
                d.round_frame(sx, y + 8, sw, sh, 6, 1.5, GRAY)
                d.text_box(SERIF_I, 18, sx, y + 8, sw, sh, CENTRE, GRAY, "Aa")
            d.text_wrap(SEMI, 13, lx, y + 22, lw, 2, 0, LEFT, BLACK, a.style_label(self.new_style))
            desc = "The agent picks a style for this book" if not self.new_style else a.style_line(self.new_style)
            if desc:
                d.text_wrap(SANS, 9.5, lx, y + 82, lw, 2, 0, LEFT, DARK, desc)
            d.text_box(SANS, 16, DW - MARGIN - 48, y, 36, ch, CENTRE, BLACK, "\u203a")
            d.hot(self.HOT_STYLE, MARGIN, y, DW - 2 * MARGIN, ch, 16)
            y += ch + 18.0
            d.text_wrap(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 3, 0, LEFT, DARK,
                        "An agent on ABVStudio reads the book, finds the passages that would make good pictures, and draws as many as it finds.")
            self._go_button(d, DH - 24.0 - 90.0, "Illustrate", ready)
            return

        d.text_box(SEMI, 9, MARGIN, y, DW - 2 * MARGIN, 34, LEFT, DARK, "LENGTH (MINUTES OF LISTENING)")
        y += 38.0
        gw = (DW - 2 * MARGIN - 32.0) / 3.0
        for k, mins in enumerate(LENS):
            gx = MARGIN + k * (gw + 16.0)
            lbl = "%d min" % mins
            if mins == self.minutes:
                d.round_rect(gx, y, gw, 64, 14, BLACK)
                d.text_box(SEMI, 12.5, gx, y, gw, 64, CENTRE, WHITE, lbl)
            else:
                d.round_frame(gx, y, gw, 64, 14, 2.5, BLACK)
                d.text_box(SANS, 12.5, gx, y, gw, 64, CENTRE, BLACK, lbl)
            d.hot(self.HOT_LEN0 + k, gx, y, gw, 64, 14)
        y += 84.0

        d.text_box(SEMI, 9, MARGIN, y, DW - 2 * MARGIN, 34, LEFT, DARK, "WRITTEN BY")
        y += 38.0
        multi = len(a.model_list) > 1
        mname = a.fit_text(a.cur_model_name(), SANS, 12.5, DW - 2 * MARGIN - (64 if multi else 36))
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, 62, 14, 2.5, BLACK if multi else GRAY)
        d.text_box(SANS, 12.5, MARGIN + 20, y, DW - 2 * MARGIN - (64 if multi else 40), 62, LEFT, BLACK, mname)
        if multi:
            d.text_box(SANS, 16, DW - MARGIN - 46, y, 32, 62, CENTRE, BLACK, "\u203a")
            d.hot(self.HOT_MODEL, MARGIN, y, DW - 2 * MARGIN, 62, 14)
        self._go_button(d, DH - 24.0 - 90.0, "Surprise me", ready)

    def _submit(self) -> None:
        a = self.app
        if not a.book_rel:
            self.note = "Choose a book first."
            a.redraw(RD_FAST)
            return
        if a.book_preparing:
            self.note = "Still preparing the book \u2014 try again in a moment."
            a.redraw(RD_FAST)
            return
        if not a.book_sha or not a.book_tgz:
            self.note = ""
            a.prepare_selected_book(on_err=lambda m: self._set_note(m))
            a.redraw(RD_FAST)
            return
        sid = "%08x%08x" % (int(time.time()), random.getrandbits(32))
        now_t = int(time.time())
        mid = a.cur_model_id()
        if self.new_kind:
            body = ("id=%s\nkind=booklet\nbook=%s\ntgz=%s\nstyle=%s\nmodel=%s\nbook_title=%s\nauthor=%s\ncreated=%d\n" %
                    (sid, a.book_sha, a.book_tgz, self.new_style, mid, a.book_title, a.book_author, now_t))
            log("storytime: asked for illustrations of %s (%s): %s" % (a.book_title, self.new_style or "suited", sid))
        else:
            body = ("id=%s\nbook=%s\ntgz=%s\nminutes=%d\nmodel=%s\nbook_title=%s\nauthor=%s\ncreated=%d\n" %
                    (sid, a.book_sha, a.book_tgz, self.minutes, mid, a.book_title, a.book_author, now_t))
            log("storytime: asked for %d min after %s (%s): %s" % (self.minutes, a.book_title, mid, sid))
        _write_atomic(a.p("requests", sid + ".req"), body)
        _write_atomic(a.p("model"), mid)
        if a.tab != self.new_kind:
            a.tab = self.new_kind
            _write_atomic(a.p("tab"), "1" if a.tab else "0")
        a.pop()
        a.reload()
        a.sync_now()
        a.redraw(RD_FAST)

    def _set_note(self, msg: str) -> None:
        self.note = msg
        self.app.redraw(RD_FAST)

    def event(self, e: Ev) -> None:
        a = self.app
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            a.pop()
            return
        if e.hot == self.HOT_BOOK:
            a.push(PickScreen)
            return
        if e.hot == self.HOT_STYLE:
            a.push(StyleScreen)
            return
        if self.HOT_KIND0 <= e.hot < self.HOT_KIND0 + 2:
            self.new_kind = e.hot - self.HOT_KIND0
            _write_atomic(a.p("new_kind"), "1" if self.new_kind else "0")
            a.redraw(RD_FULL)
            return
        if self.HOT_LEN0 <= e.hot < self.HOT_LEN0 + 3:
            self.minutes = LENS[e.hot - self.HOT_LEN0]
            a.redraw(RD_FAST)
        elif e.hot == self.HOT_MODEL and len(a.model_list) > 1:
            a.push(ModelScreen)
        elif e.hot == self.HOT_GO:
            self._submit()


# ---- Writer Model Picker ----
class ModelScreen(Screen):
    name = "storytime-model"
    HOT_MOD0 = 100

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Written by")
        y = HEADER_H + 16.0
        for i, m in enumerate(a.model_list):
            if y + 72 > DH - 20:
                break
            on = (i == a.model_i)
            d.text_box(SEMI if on else SANS, 11.5, MARGIN, y, DW - 2 * MARGIN - 60, 72, LEFT, BLACK, m["name"])
            if on:
                cx, cy = DW - MARGIN - 24, y + 36
                d.disc(cx, cy, 16, BLACK)
                d.line(cx - 7, cy + 1, cx - 2, cy + 6, 3.2, WHITE)
                d.line(cx - 2, cy + 6, cx + 8, cy - 5, 3.2, WHITE)
            d.hline(MARGIN, DW - MARGIN, y + 70, 1.5, LIGHT)
            d.hot(self.HOT_MOD0 + i, MARGIN - 8, y + 2, DW - 2 * MARGIN + 16, 68, 12)
            y += 72.0

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        i = e.hot - self.HOT_MOD0
        if 0 <= i < len(self.app.model_list):
            self.app.model_i = i
            _write_atomic(self.app.p("model"), self.app.model_list[i]["id"])
            self.app.pop()


# ---- Book Picker ----
class PickScreen(Screen):
    name = "storytime-pick"
    HOT_SRC0 = 100
    ROW_H = 104.0

    def __init__(self, app: "StorytimeApp"):
        super().__init__(app)
        self.books: list[tuple[str, int]] = []
        self.page = 0

    def enter(self) -> None:
        raw = self.app.device_books()
        self.books = [(r[0], int(r[1])) for r in raw if r and r[0].lower().endswith((".epub", ".mobi", ".azw", ".azw3", ".kfx"))]
        self.page = 0

    def _per_page(self) -> int:
        return max(1, int((DH - 74.0 - (HEADER_H + 14.0)) / self.ROW_H))

    def _npages(self) -> int:
        pp = self._per_page()
        return (len(self.books) + pp - 1) // pp if self.books else 1

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Choose a book")
        if not self.books:
            d.text_wrap(SANS, 12, MARGIN, HEADER_H + 54, DW - 2 * MARGIN, 6, 0, LEFT, DARK,
                        "No books our Reader can read: copy an EPUB to the books folder.")
            return
        pp = self._per_page()
        np = self._npages()
        if self.page >= np:
            self.page = np - 1
        y = HEADER_H + 14.0
        for k in range(pp):
            i = self.page * pp + k
            if i >= len(self.books):
                break
            rel, size = self.books[i]
            base = os.path.splitext(os.path.basename(rel))[0]
            on = (rel == a.book_rel)
            cx, cy = MARGIN, y + 8
            d.round_frame(cx, cy, 58, 84, 5, 2, BLACK)
            d.text_box(SERIF, 20, cx, cy, 58, 84, CENTRE, BLACK, (base[:1] or "B").upper())
            tx = MARGIN + 78.0
            tw = DW - MARGIN - tx
            d.text_box(BOLD if on else SEMI, 11.5, tx, y + 10, tw, 40, LEFT, BLACK,
                       a.fit_text(base, BOLD if on else SEMI, 11.5, tw))
            sz = ("%.1f MB" % (size / 1e6)) if size >= 1_000_000 else ("%d KB" % max(1, size // 1024))
            d.text_box(SANS, 9.5, tx, y + 54, tw, 32, LEFT, DARK, sz)
            d.hline(MARGIN, DW - MARGIN, y + self.ROW_H - 2, 1.5, LIGHT)
            d.hot(self.HOT_SRC0 + i, MARGIN - 8, y + 2, DW - 2 * MARGIN + 16, self.ROW_H - 6, 12)
            y += self.ROW_H
        d.pager(DH - 70.0, self.page, np)
        d.dock_pages(self.page, np)

    def event(self, e: Ev) -> None:
        a = self.app
        np = self._npages()
        if e.type == "tap" and e.hot == HOT_BACK:
            a.pop()
            return
        res = pager_event(e, self.page, np, PG_POP)
        if res is not None:
            if res == -1:
                a.pop()
            else:
                self.page = res
                a.redraw(RD_FULL)
            return
        if e.type != "tap":
            return
        i = e.hot - self.HOT_SRC0
        if 0 <= i < len(self.books):
            rel, _ = self.books[i]
            title = os.path.splitext(os.path.basename(rel))[0]
            a.select_book(rel, title)
            a.pop()


# ---- Illustration Style Picker ----
class StyleScreen(Screen):
    name = "storytime-style"
    HOT_STY0 = 100
    ST_COLS, ST_ROWS = 3, 2
    ST_PER = 6
    ST_GAP = 24.0

    def __init__(self, app: "StorytimeApp"):
        super().__init__(app)
        self.page = 0

    def _cells(self) -> list[tuple[str, str]]:
        return [("", "Suited to the book")] + [(s[0], s[1]) for s in self.app.styles]

    def _npages(self) -> int:
        n = len(self._cells())
        return (n + self.ST_PER - 1) // self.ST_PER if n else 1

    def enter(self) -> None:
        self.app.load_styles()
        cur = _read_text(self.app.p("style")).strip()
        self.page = 0
        for i, (nm, _) in enumerate(self._cells()):
            if nm == cur:
                self.page = i // self.ST_PER
                break

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Drawn as")
        cells = self._cells()
        np = self._npages()
        if self.page >= np:
            self.page = np - 1
        cur = _read_text(a.p("style")).strip()
        grid_y = HEADER_H + 20.0
        row_h = (DH - 74.0 - grid_y) / self.ST_ROWS
        st_ih = max(90.0, row_h - 68.0)
        st_w = min((DW - 2 * MARGIN - (self.ST_COLS - 1) * self.ST_GAP) / self.ST_COLS, st_ih * 3.0 / 4.0)
        col_w = (DW - 2 * MARGIN - (self.ST_COLS - 1) * self.ST_GAP) / self.ST_COLS

        for k in range(self.ST_PER):
            i = self.page * self.ST_PER + k
            if i >= len(cells):
                break
            nm, lbl = cells[i]
            cx = MARGIN + (k % self.ST_COLS) * (col_w + self.ST_GAP)
            x = cx + (col_w - st_w) / 2.0
            y = grid_y + (k // self.ST_COLS) * row_h
            on = (nm == cur)
            sp = a.p("styles", nm + ".jpg") if nm else ""
            if sp and os.path.isfile(sp):
                d.image(sp, x, y, st_w, st_ih, mode=0)
            else:
                d.round_frame(x, y, st_w, st_ih, 6, 1.5, GRAY)
                d.text_wrap(SERIF_I, 10, x + 10, y + st_ih * 0.35, st_w - 20, 3, 0, CENTRE, DARK,
                            "The agent's choice" if not nm else lbl)
            if on:
                d.round_frame(x - 5, y - 5, st_w + 10, st_ih + 10, 8, 4.5, BLACK)
            d.text_wrap(SEMI if on else SANS, 9.5, cx, y + st_ih + 8, col_w, 2, 0, CENTRE, BLACK, lbl)
            d.hot_shape(self.HOT_STY0 + i, cx - 4, y - 4, col_w + 8, row_h - 6,
                        cx, y + st_ih + 6, col_w, 52, 8)
        d.pager(DH - 74.0, self.page, np)
        d.dock_pages(self.page, np)

    def event(self, e: Ev) -> None:
        a = self.app
        cells = self._cells()
        np = self._npages()
        if e.type == "tap" and e.hot == HOT_BACK:
            a.pop()
            return
        res = pager_event(e, self.page, np, PG_POP)
        if res is not None:
            if res == -1:
                a.pop()
            else:
                self.page = res
                a.redraw(RD_FULL)
            return
        if e.type != "tap":
            return
        i = e.hot - self.HOT_STY0
        if 0 <= i < len(cells):
            _write_atomic(a.p("style"), cells[i][0])
            a.pop()


# ---- Illustrated Booklet Viewer ----
class ViewScreen(Screen):
    name = "storytime-view"
    HOT_PREV, HOT_NEXT, HOT_CAP, HOT_DEL, HOT_CLOSE = 1, 2, 3, 4, 5

    def __init__(self, app: "StorytimeApp", bid: str):
        super().__init__(app)
        self.bid = bid
        self.vdir = ""
        self.item: dict[str, Any] | None = None
        self.pics: list[dict[str, Any]] = []
        self.has_cover = False
        self.vpage = 0
        self.chrome = True
        self.cap_on = False

    def enter(self) -> None:
        a = self.app
        for s in a.shelf:
            if s["id"] == self.bid:
                self.item = s
                self.vdir = s["path"]
                break
        if self.item:
            _write_atomic(a.p("opened", self.bid), "")
            self.item["opened"] = True
        self.has_cover = bool(self.vdir and os.path.isfile(os.path.join(self.vdir, "cover.jpg")))
        self.pics = []
        if self.vdir:
            for line in _read_text(os.path.join(self.vdir, "pictures.tsv")).splitlines():
                f = line.split("\t")
                if len(f) >= 9 and f[0].isdigit():
                    self.pics.append({
                        "n": int(f[0]), "chapter": _field(f[4]), "who": _field(f[5]),
                        "place": _field(f[6]), "caption": _unesc_tsv(_field(f[7])),
                        "passage": _unesc_tsv(_field(f[8])),
                    })
        self.vpage = 0
        self.chrome = True
        self.cap_on = False

    def _vpages(self) -> int:
        return (1 if self.has_cover else 0) + len(self.pics)

    def _bar_button(self, d: Draw, hid: int, x: float, y: float, w: float, h: float, label: str) -> None:
        d.round_rect(x, y, w, h, h / 2, WHITE)
        d.round_frame(x, y, w, h, h / 2, 2.5, BLACK)
        if label:
            d.text_box(SEMI, 12, x, y, w, h, CENTRE, BLACK, label)
        d.hot(hid, x, y, w, h, h / 2)

    def _draw_caption(self, d: Draw) -> None:
        a = self.app
        c = self.item
        x, w, iw = MARGIN, DW - 2 * MARGIN, DW - 2 * MARGIN - 56.0
        bottom, top_min = DH - 124.0, HEADER_H + 40.0
        if self.has_cover and self.vpage == 0:
            head = "%s, illustrated" % ((c.get("btitle") if c else "") or "A book")
            pm = (" \u00b7 " + c["picmodel"]) if (c and c.get("picmodel")) else ""
            meta = "%d picture%s \u00b7 %s%s" % (len(self.pics), "" if len(self.pics) == 1 else "s",
                                                 a.style_label(c.get("style", "") if c else ""), pm)
            passage = ""
        else:
            q = self.pics[self.vpage - (1 if self.has_cover else 0)]
            head = q["caption"]
            meta = " \u00b7 ".join(p for p in (q["chapter"], q["who"], q["place"]) if p)
            passage = q["passage"]
        hh = a.text_lines(SEMI, 13, iw, head) * a.line_h(SEMI, 13) if head else 0.0
        mh = a.text_lines(SANS, 9, iw, meta) * a.line_h(SANS, 9) + 10.0 if meta else 0.0
        room = max(0.0, bottom - top_min - 56.0 - hh - mh - 24.0)
        plines = min(a.text_lines(SERIF_I, 11, iw, passage), int(room / max(1.0, a.line_h(SERIF_I, 11)))) if passage else 0
        ph = plines * a.line_h(SERIF_I, 11) + 20.0 if plines > 0 else 0.0
        h = 56.0 + hh + mh + ph
        y = bottom - h
        d.round_rect(x, y, w, h, 20, WHITE)
        d.round_frame(x, y, w, h, 20, 3, BLACK)
        ty = y + 28.0
        if head:
            ty = d.text_wrap(SEMI, 13, x + 28, ty, iw, 0, 0, LEFT, BLACK, head)
        if meta:
            ty = d.text_wrap(SANS, 9, x + 28, ty + 6, iw, 0, 0, LEFT, DARK, meta) + 4.0
        if plines > 0:
            d.text_wrap(SERIF_I, 11, x + 28, ty + 16, iw, plines, 0, LEFT, BLACK, passage)

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        vp = self._vpages()
        if not vp:
            d.header("Illustrations")
            d.text_box(SANS, 12, MARGIN, HEADER_H + 40, DW - 2 * MARGIN, 50, LEFT, DARK, "This booklet has no pictures.")
            return
        img_p = (os.path.join(self.vdir, "cover.jpg") if (self.has_cover and self.vpage == 0)
                 else os.path.join(self.vdir, "%d.jpg" % self.pics[self.vpage - (1 if self.has_cover else 0)]["n"]))
        if os.path.isfile(img_p):
            d.image(img_p, 0, 0, DW, DH, mode=0)
        else:
            d.text_box(SANS, 12, MARGIN, DH / 2 - 25, DW - 2 * MARGIN, 50, CENTRE, DARK, "This picture is missing.")
        if not self.chrome and not self.cap_on:
            return
        d.disc(56, 56, 36, WHITE)
        d.round_frame(20, 20, 72, 72, 36, 2.5, BLACK)
        d.line(44, 44, 68, 68, 5, BLACK)
        d.line(68, 44, 44, 68, 5, BLACK)
        d.hot_shape(self.HOT_CLOSE, 12, 12, 88, 88, 20, 20, 72, 72, 36)

        d.disc(DW - 56, 56, 36, WHITE)
        d.round_frame(DW - 92, 20, 72, 72, 36, 2.5, BLACK)
        _icon_trash(d, DW - 56, 58, 38, BLACK)
        d.hot_shape(self.HOT_DEL, DW - 100, 12, 88, 88, DW - 92, 20, 72, 72, 36)

        by, bh = DH - 104.0, 76.0
        self._bar_button(d, self.HOT_PREV, MARGIN, by, 96, bh, "")
        self._bar_button(d, self.HOT_NEXT, DW - MARGIN - 96, by, 96, bh, "")
        for k in (0, 1):
            cx = (DW - MARGIN - 48) if k else (MARGIN + 48)
            cy = by + bh / 2
            dd = 7 if k else -7
            g = BLACK if ((self.vpage < vp - 1) if k else (self.vpage > 0)) else LIGHT
            d.line(cx - dd, cy - 15, cx + dd, cy, 5, g)
            d.line(cx + dd, cy, cx - dd, cy + 15, 5, g)

        num = "Cover" if (self.has_cover and self.vpage == 0) else ("%d / %d" % (self.vpage - (1 if self.has_cover else 0) + 1, len(self.pics)))
        cw, nw = 220.0, a.text_w(SEMI, 11, num) + 40.0
        mid = (DW - (nw + 16.0 + cw)) / 2.0
        d.round_rect(mid, by + 8, nw, bh - 16, (bh - 16) / 2, WHITE)
        d.round_frame(mid, by + 8, nw, bh - 16, (bh - 16) / 2, 1.5, GRAY)
        d.text_box(SEMI, 11, mid, by + 8, nw, bh - 16, CENTRE, BLACK, num)
        self._bar_button(d, self.HOT_CAP, mid + nw + 16.0, by, cw, bh, "Hide" if self.cap_on else "Caption")
        if self.cap_on:
            self._draw_caption(d)

    def _turn(self, delta: int) -> None:
        if 0 <= self.vpage + delta < self._vpages():
            self.vpage += delta
            self.app.redraw(RD_FULL)

    def _delete_confirmed(self) -> None:
        a = self.app
        _write_atomic(a.p("deleted", self.bid), "")
        try: os.unlink(a.p("opened", self.bid))
        except OSError: pass
        if self.vdir and os.path.isdir(self.vdir):
            for fn in os.listdir(self.vdir):
                try: os.unlink(os.path.join(self.vdir, fn))
                except OSError: pass
            try: os.rmdir(self.vdir)
            except OSError: pass
        a.reload()
        a.pop()

    def event(self, e: Ev) -> None:
        if e.type == "swipe":
            self._turn(1 if e.dir in ("l", "u") else -1)
            return
        if e.type == "key":
            self._turn(-1 if e.key == "pageup" else 1)
            return
        if e.type != "tap":
            return
        if self.cap_on and e.hot not in (self.HOT_PREV, self.HOT_NEXT):
            self.cap_on = False
            self.app.redraw(RD_FULL)
            return
        if e.hot in (self.HOT_CLOSE, HOT_BACK):
            self.app.pop()
        elif e.hot == self.HOT_PREV:
            self._turn(-1)
        elif e.hot == self.HOT_NEXT:
            self._turn(1)
        elif e.hot == self.HOT_CAP:
            self.cap_on = True
            self.app.redraw(RD_FAST)
        elif e.hot == self.HOT_DEL:
            kit.Confirm.ask(self.app, e, "Delete this booklet?", "Its folder is removed from this device.",
                            self._delete_confirmed, yes="Delete")
        elif e.x < DW / 3.0:
            self._turn(-1)
        elif e.x > DW * 2.0 / 3.0:
            self._turn(1)
        else:
            self.chrome = not self.chrome
            self.app.redraw(RD_FULL)


# ---- Storytime App ----
class StorytimeApp(kit.App):
    id = "storytime"
    home = ShelfScreen
    settings = StorytimeSettings

    def __init__(self):
        super().__init__()
        self.tab = 0
        self.shelf: list[dict[str, Any]] = []
        self.pend: list[dict[str, Any]] = []
        self.styles: list[tuple[str, str, str, str]] = list(DEFAULT_STYLES)
        self.model_list: list[dict[str, Any]] = [{"id": "default", "name": "Default"}]
        self.model_i = 0
        self.book_rel = ""
        self.book_title = ""
        self.book_author = ""
        self.book_sha = ""
        self.book_tgz = ""
        self.book_preparing = False
        self.result = ""
        self.result_code = ""
        self.synced_at = -1e9
        self.syncer = StorySync(self, self._on_sync_done)

    def p(self, *parts: str) -> str:
        return os.path.join(self.data, *parts)

    def load_tab(self) -> None:
        self.tab = 1 if _read_text(self.p("tab")).strip() == "1" else 0

    def load_styles(self) -> None:
        rows = []
        for line in _read_text(self.p("styles.tsv")).splitlines():
            f = (line.split("\t") + ["", "", "", ""])[:4]
            nm = _field(f[0])
            if nm:
                rows.append((nm, _field(f[1]) or nm, _field(f[2]), _field(f[3])))
        self.styles = rows if rows else list(DEFAULT_STYLES)

    def style_label(self, name: str) -> str:
        if not name:
            return "Suited to the book"
        for nm, lbl, _, _ in self.styles:
            if nm == name:
                return lbl
        return name

    def style_line(self, name: str) -> str:
        for nm, _, _, ln in self.styles:
            if nm == name:
                return ln
        return ""

    def refresh_models(self) -> None:
        saved = _read_text(self.p("model")).strip()
        def got(ms):
            ep = [m for m in (ms or []) if m.get("provider") != "claude"]
            if not ep:
                ep = list(ms or []) or [{"id": "default", "name": "Default"}]
            self.model_list = [{"id": m["id"], "name": m.get("name") or m["id"]} for m in ep]
            self.model_i = 0
            for i, m in enumerate(self.model_list):
                if m["id"] == saved:
                    self.model_i = i
                    break
            if self.visible:
                self.redraw(RD_FAST)
        self.models(got)

    def cur_model_id(self) -> str:
        return self.model_list[self.model_i]["id"] if self.model_list else "default"

    def cur_model_name(self) -> str:
        return self.model_list[self.model_i]["name"] if self.model_list else "Default"

    def model_label(self, mid: str) -> str:
        for m in self.model_list:
            if m["id"] == mid:
                nm = m["name"]
                return nm.split(" (", 1)[0]
        return mid

    def load_saved_book(self) -> None:
        lines = _read_text(self.p("book")).splitlines()
        if lines:
            self.book_rel = lines[0]
            self.book_title = lines[1] if len(lines) > 1 else os.path.splitext(os.path.basename(lines[0]))[0]
            self.book_author = lines[2] if len(lines) > 2 else ""
            self.book_sha = lines[3] if len(lines) > 3 else ""
            self.book_tgz = lines[4] if len(lines) > 4 else ""
            if self.book_tgz and not os.path.isfile(self.p(self.book_tgz)):
                self.book_sha = self.book_tgz = ""

    def select_book(self, rel: str, title: str) -> None:
        self.book_rel, self.book_title, self.book_author = rel, title, ""
        self.book_sha = self.book_tgz = ""
        _write_atomic(self.p("book"), "\n".join([rel, title, "", "", ""]) + "\n")
        self.prepare_selected_book()

    def prepare_selected_book(self, on_err=None) -> None:
        if not self.book_rel or self.book_preparing:
            return
        rel = self.book_rel
        self.book_preparing = True
        def done(ok, info):
            self.book_preparing = False
            if ok and self.book_rel == rel:
                self.book_sha = info.get("sha", "")
                self.book_tgz = info.get("tgz", "")
                if info.get("title"):
                    self.book_title = info["title"]
                if info.get("author"):
                    self.book_author = info["author"]
                _write_atomic(self.p("book"), "\n".join([
                    self.book_rel, self.book_title, self.book_author, self.book_sha, self.book_tgz,
                ]) + "\n")
            elif not ok and on_err:
                on_err(info.get("error") or "Couldn't prepare this book")
            if self.visible:
                self.redraw(RD_FAST)
        self.book_prepare(rel, done)

    def reload(self) -> None:
        self.shelf, self.pend = [], []
        if self.tab:
            self._load_booklets()
            return
        sdir = self.p("stories")
        if os.path.isdir(sdir):
            for fn in os.listdir(sdir):
                if not fn.endswith(".tsv"):
                    continue
                lines = _read_text(os.path.join(sdir, fn)).splitlines()
                if len(lines) < 2:
                    continue
                s = _from_story_row(lines[0])
                ep = lines[1].strip()
                if ep and not os.path.exists(ep):
                    cand = self.p("books", os.path.basename(ep))
                    if os.path.exists(cand):
                        ep = cand
                if not s["id"] or not os.path.exists(ep):
                    continue
                s["path"] = ep
                s["opened"] = os.path.exists(self.p("opened", s["id"]))
                cov = self.p("covers", s["id"] + ".jpg")
                s["cover"] = cov if os.path.isfile(cov) else ""
                self.shelf.append(s)
        self.shelf.sort(key=lambda x: -(x["finished"] or x["created"]))
        shelf_ids = {s["id"] for s in self.shelf}
        pend_ids: set[str] = set()
        for line in _read_text(self.p("server.tsv")).splitlines():
            if not line.strip():
                continue
            s = _from_story_row(line)
            if (not s["id"] or s["id"] in shelf_ids or s["status"] == "cancelled" or
                    os.path.exists(self.p("requests", s["id"] + ".cancel")) or
                    os.path.exists(self.p("deleted", s["id"]))):
                continue
            if s["status"] == "done":
                s["stage"] = "Done: fetching it\u2026"
            self.pend.append(s)
            pend_ids.add(s["id"])
        rdir = self.p("requests")
        if os.path.isdir(rdir):
            for fn in os.listdir(rdir):
                if not (fn.endswith(".req") or fn.endswith(".sent")):
                    continue
                sid, ext = os.path.splitext(fn)
                if sid in shelf_ids or sid in pend_ids or os.path.exists(os.path.join(rdir, sid + ".cancel")):
                    continue
                rv = _req_vals(_read_text(os.path.join(rdir, fn)))
                if rv.get("kind") == "booklet":
                    continue
                self.pend.append({
                    "id": sid, "btitle": rv.get("book_title", ""), "author": rv.get("author", ""),
                    "model": rv.get("model", ""), "minutes": _int(rv.get("minutes", "30")),
                    "created": _int(rv.get("created", "0")), "finished": 0, "progress": 0,
                    "status": "sent" if ext == ".sent" else "waiting",
                    "stage": rv.get("error") or ("Sent" if ext == ".sent" else "Waiting to be sent"),
                    "title": "", "teaser": "", "words": 0, "mode": "", "kind": "", "pics": 0,
                    "picmodel": "", "style": "", "path": "", "cover": "", "opened": False,
                })
        self.pend.sort(key=lambda x: -(x["finished"] or x["created"]))

    def _load_booklets(self) -> None:
        broot = self.p("booklets")
        if os.path.isdir(broot):
            for dn in os.listdir(broot):
                if dn.startswith("."):
                    continue
                bdir = os.path.join(broot, dn)
                line = (_read_text(os.path.join(bdir, "booklet.tsv")).splitlines() or [""])[0]
                if not line:
                    continue
                s = _from_booklet_row(line)
                if not s["id"]:
                    continue
                s["path"] = bdir
                s["opened"] = os.path.exists(self.p("opened", s["id"]))
                cov = os.path.join(bdir, "cover.jpg")
                if not os.path.isfile(cov):
                    cov = os.path.join(bdir, "1.jpg")
                s["cover"] = cov if os.path.isfile(cov) else ""
                self.shelf.append(s)
        self.shelf.sort(key=lambda x: -(x["finished"] or x["created"]))
        shelf_ids = {s["id"] for s in self.shelf}
        pend_ids: set[str] = set()
        for line in _read_text(self.p("server-booklets.tsv")).splitlines():
            if not line.strip():
                continue
            s = _from_booklet_row(line)
            if (not s["id"] or s["id"] in shelf_ids or s["status"] == "cancelled" or
                    os.path.exists(self.p("requests", s["id"] + ".cancel")) or
                    os.path.exists(self.p("deleted", s["id"]))):
                continue
            if s["status"] == "done":
                s["stage"] = "Done: fetching it\u2026"
            self.pend.append(s)
            pend_ids.add(s["id"])
        rdir = self.p("requests")
        if os.path.isdir(rdir):
            for fn in os.listdir(rdir):
                if not (fn.endswith(".req") or fn.endswith(".sent")):
                    continue
                sid, ext = os.path.splitext(fn)
                if sid in shelf_ids or sid in pend_ids or os.path.exists(os.path.join(rdir, sid + ".cancel")):
                    continue
                rv = _req_vals(_read_text(os.path.join(rdir, fn)))
                if rv.get("kind") != "booklet":
                    continue
                self.pend.append({
                    "id": sid, "btitle": rv.get("book_title", ""), "author": rv.get("author", ""),
                    "model": rv.get("model", ""), "style": rv.get("style", ""),
                    "created": _int(rv.get("created", "0")), "finished": 0, "progress": 0,
                    "status": "sent" if ext == ".sent" else "waiting",
                    "stage": rv.get("error") or ("Sent" if ext == ".sent" else "Waiting to be sent"),
                    "title": "", "teaser": "", "words": 0, "mode": "", "kind": "booklet", "pics": 0,
                    "picmodel": "", "minutes": 0, "path": "", "cover": "", "opened": False,
                })
        self.pend.sort(key=lambda x: -(x["finished"] or x["created"]))

    def is_online(self) -> bool:
        st, on, _ = self.wifi()
        return bool(on or st == 2)

    def sync_now(self) -> None:
        if not self.is_online():
            return
        self.syncer.start()

    def _on_sync_done(self, status: str, code: str, building: int, new_count: int) -> None:
        self.synced_at = time.monotonic()
        self.result, self.result_code = status, code
        if status == "ok":
            self.wifi_do("note_online")
        elif status == "net":
            self.wifi_do("check_soon")
        self.load_styles()
        self.reload()
        log("storytime: sync %s%s (building=%d new=%d)" % (status, (" " + code) if code else "", building, new_count))
        if self.visible:
            self.redraw(RD_FAST)

    def status_line(self) -> str:
        if self.syncer.running:
            return "Syncing with ABVStudio\u2026"
        if not self.is_online() and (self.pend or self.synced_at < 0):
            return "Waiting for Wi-Fi"
        if self.result == "net":
            return "ABVStudio isn't answering \u00b7 tap to try again"
        if self.result == "auth":
            return "ABVStudio refused the key (storytime.env, over SSH)"
        if self.result == "server":
            return "ABVStudio answered %s \u00b7 tap to try again" % self.result_code
        if self.result == "config":
            return "Not connected to ABVStudio yet"
        if self.pend:
            ago = "just now" if (time.monotonic() - self.synced_at < 90.0) else "a while ago"
            return "%d being %s \u00b7 checked %s" % (len(self.pend), "drawn" if self.tab else "written", ago)
        if self.shelf and self.tab:
            return "%d booklet%s" % (len(self.shelf), "" if len(self.shelf) == 1 else "s")
        if self.shelf:
            return "%d stor%s" % (len(self.shelf), "y" if len(self.shelf) == 1 else "ies")
        return ""


app = StorytimeApp()


def goto_new(a: StorytimeApp) -> None:
    a.push(NewScreen)


def goto_pick(a: StorytimeApp) -> None:
    a.push(NewScreen)
    a.push(PickScreen)


def goto_story(a: StorytimeApp, sid: str = "") -> None:
    a.reload()
    a.push(StoryScreen, sid, False, False)


def goto_read(a: StorytimeApp, sid: str = "") -> None:
    a.reload()
    a.push(StoryScreen, sid, False, True)
