"""
kit_chatpick.py — Python content picker for Blank Slate chats (Books, Papers, Articles, Listening),
replacing src/apps/agent/chatpick.c.
"""
from __future__ import annotations

from typing import Any

from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, LEFT, CENTRE,
    BLACK, DARK, GRAY, LIGHT, WHITE,
    DW, DH, MARGIN, HEADER_H, HOT_BACK,
    RD_FAST, PG_WRAP, PG_POP, pager_event,
)

TABS = (("book", "Books"), ("paper", "Papers"), ("article", "Articles"), ("listen", "Listening"))
HOT_TAB0 = 60
HOT_ROW0 = 100
LIST_Y = HEADER_H + 8.0
TABS_H = 78.0
PAGER_Y = DH - 74.0


def _icon_kind(d: Draw, kind: str, cx: float, cy: float, s: float, g: int) -> None:
    if kind == "paper":
        d.round_frame(cx - s * 0.30, cy - s * 0.38, s * 0.60, s * 0.76, 4, 2.0, g)
        for k in (-0.16, 0.0, 0.16):
            d.line(cx - s * 0.18, cy + k * s, cx + s * 0.18, cy + k * s, 2.0, g)
    elif kind == "article":
        d.round_frame(cx - s * 0.36, cy - s * 0.32, s * 0.72, s * 0.64, 4, 2.0, g)
        d.line(cx - s * 0.22, cy - s * 0.12, cx + s * 0.22, cy - s * 0.12, 2.5, g)
        d.line(cx - s * 0.22, cy + s * 0.08, cx + s * 0.22, cy + s * 0.08, 2.0, g)
    elif kind == "listen":
        r = s * 0.34
        d.arc(cx, cy, r, s * 0.08, 180, 360, g)
        d.round_rect(cx - r - s * 0.06, cy - s * 0.02, s * 0.18, s * 0.34, s * 0.06, g)
        d.round_rect(cx + r - s * 0.12, cy - s * 0.02, s * 0.18, s * 0.34, s * 0.06, g)
    else:
        # Book
        d.round_frame(cx - s * 0.34, cy - s * 0.30, s * 0.68, s * 0.60, 4, 2.0, g)
        d.line(cx, cy - s * 0.30, cx, cy + s * 0.30, 2.0, g)


class ChatPickerScreen(Screen):
    name = "chat_picker"
    _last_tab = 0

    def __init__(self, app: App):
        super().__init__(app)
        self.tab = ChatPickerScreen._last_tab
        self.page = 0
        self.cat: dict[str, list[dict[str, Any]]] = {"books": [], "papers": [], "articles": [], "listening": []}
        self.busy = False
        self.msg = ""

    def enter(self) -> None:
        self.app.logm("open chat_picker")
        self.page = 0
        self.busy = False
        self.msg = ""
        self.cat = self.app.about_catalog()

    def _items(self) -> list[dict[str, Any]]:
        key = ("books", "papers", "articles", "listening")[self.tab]
        return self.cat.get(key) or []

    def _row_h(self) -> float:
        return 76.0 if self.tab == 0 else 96.0

    def _per(self) -> int:
        return max(1, int((PAGER_Y - (LIST_Y + TABS_H)) / self._row_h()))

    def _npages(self) -> int:
        n = len(self._items())
        return max(1, (n + self._per() - 1) // self._per())

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Add to the chat")
        # 4-way segmented tab bar
        tx, ty, tw, th = MARGIN, LIST_Y + 6.0, DW - 2 * MARGIN, 62.0
        sw = tw / 4.0
        d.round_rect(tx, ty, tw, th, 14, WHITE)
        for i, (_, lbl) in enumerate(TABS):
            sx = tx + i * sw
            if i == self.tab:
                d.round_rect(sx + 5, ty + 5, sw - 10, th - 10, 10, BLACK)
            elif i > 0 and i - 1 != self.tab:
                d.fill_rect(sx - 0.75, ty + 16, 1.5, th - 32, LIGHT)
            d.text_box(SEMI if i == self.tab else SANS, 10.0, sx + 6, ty, sw - 12, th, CENTRE,
                       WHITE if i == self.tab else BLACK, lbl)
            d.hot(HOT_TAB0 + i, sx, ty, sw, th, 12)
        d.round_frame(tx, ty, tw, th, 14, 2.5, BLACK)

        if self.busy:
            d.text_box(SANS, 12, MARGIN, 360, DW - 2 * MARGIN, 54, CENTRE, DARK, "Preparing the book\u2026")
            d.text_box(SANS, 9, MARGIN, 418, DW - 2 * MARGIN, 44, CENTRE, GRAY, "The first time takes a few seconds.")
            return

        if self.msg:
            d.text_wrap(SANS, 10, MARGIN, PAGER_Y - 100, DW - 2 * MARGIN, 3, 0, CENTRE, BLACK, self.msg)

        items = self._items()
        np = self._npages()
        if self.page >= np:
            self.page = np - 1
        rh = self._row_h()
        y = LIST_Y + TABS_H
        per = self._per()
        i0 = self.page * per
        kind = TABS[self.tab][0]

        for k in range(per):
            if i0 + k >= len(items):
                break
            q = items[i0 + k]
            ix = MARGIN + 26.0
            rx = ix + 28.0
            rw = DW - MARGIN - 12.0 - rx
            _icon_kind(d, kind, ix, y + (rh - 6) / 2.0, 36.0, DARK)
            if q.get("sub"):
                d.text_box(SEMI, 10.8, rx, y + 8, rw, 42, LEFT, BLACK, self.app.fit_text(q["name"], SEMI, 10.8, rw))
                d.text_box(SANS, 8.8, rx, y + 50, rw, 32, LEFT, DARK, self.app.fit_text(q["sub"], SANS, 8.8, rw))
            else:
                d.text_box(SEMI, 10.8, rx, y, rw, rh - 6, LEFT, BLACK, self.app.fit_text(q["name"], SEMI, 10.8, rw))
            d.hot(HOT_ROW0 + k, MARGIN, y, DW - 2 * MARGIN, rh - 6, 12)
            d.hline(MARGIN, DW - MARGIN, y + rh - 3, 1.0, LIGHT)
            y += rh

        if not items:
            empty = (
                "No books yet. DRM-free .epub, .azw3 and .mobi files you put on this slate show here.",
                "No papers yet. A paper you open in Papers shows here.",
                "No articles yet. Articles you ask about or keep offline show here.",
                "Nothing to listen to yet. Downloaded podcasts and audiobooks show here.",
            )[self.tab]
            d.text_wrap(SANS, 10, MARGIN + 30, y + 36, DW - 2 * MARGIN - 60, 0, 0, CENTRE, DARK, empty)

        d.pager(PAGER_Y, self.page, np)
        d.dock_pages(self.page, np)

    def event(self, e: Ev) -> None:
        if self.busy:
            return
        res = pager_event(e, self.page, self._npages(), PG_WRAP | PG_POP)
        if res is not None:
            if res == -1:
                self.app.pop()
            else:
                self.page = res
                self.app.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        if HOT_TAB0 <= e.hot < HOT_TAB0 + 4:
            self.tab = ChatPickerScreen._last_tab = e.hot - HOT_TAB0
            self.page = 0
            self.msg = ""
            self.app.redraw(RD_FAST)
            return
        if HOT_ROW0 <= e.hot < HOT_ROW0 + self._per():
            idx = self.page * self._per() + (e.hot - HOT_ROW0)
            items = self._items()
            if 0 <= idx < len(items):
                q = items[idx]
                kind = TABS[self.tab][0]
                self.busy = (kind == "book")
                self.msg = ""
                if self.busy:
                    self.app.redraw(RD_FAST)
                def done(ok: bool, out: str) -> None:
                    self.busy = False
                    if ok:
                        if self.app.top() is self:
                            self.app.pop()
                    else:
                        self.msg = out or "Couldn't add that item."
                        self.app.redraw(RD_FAST)
                self.app.about_choose(kind, q["id"], q["name"], done)
