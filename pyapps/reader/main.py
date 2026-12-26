"""
pyapps/reader/main.py — CyberSlate Books shelf, Book Sheet, Book Info, Settings, and Reader/Read Aloud app
(replaces src/apps/books/*).
"""
from __future__ import annotations

import json
import os
from typing import Any

import kit
import kit_books as kit_reader
from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, SERIF_B, LEFT, RIGHT, CENTRE,
    BLACK, DARK, GRAY, LIGHT, PALE, WHITE,
    DW, DH, MARGIN, HEADER_H, HOT_BACK,
    RD_FAST, RD_FULL, PG_WRAP, PG_POP, pager_event,
)

HOT_SORT = 1
HOT_LOCALSEND = 2   # tests/localsend-ui-test.py: BOOKS_ADD = 2
HOT_BOOK0 = 100

# BookSheet hot IDs
HOT_SH_READ, HOT_SH_READAL, HOT_SH_LISTEN, HOT_SH_CHAT, HOT_SH_INFO, HOT_SH_CARD = 50, 51, 52, 53, 54, 55
HOT_INFO_DEL = 60

# Settings hot IDs
HOT_S_FONT0, HOT_S_SPACE0, HOT_S_MARGIN0, HOT_S_ALIGN0, HOT_S_EXPR = 10, 20, 30, 40, 50


class BooksApp(App):
    id = "reader"

    def __init__(self) -> None:
        super().__init__("reader", BooksHomeScreen, inbox=self._on_inbox)
        self.conf: kit_reader.ReaderConf | None = None
        self.ses: kit_reader.ReaderSession | None = None
        self.books: list[dict[str, Any]] = []
        self.sort_mode = "recent"
        self.preparing = ""
        self.err_msg = ""
        self._pending_open: dict[str, Any] | None = None
        self._auto_opened = False

    def _save_last_book(self, cache_dir: str, title: str, author: str, cover: str, sha: str = "") -> None:
        clean = lambda s: (s or "").replace("\t", " ").replace("\n", " ").strip()
        line = "\t".join((clean(cache_dir), clean(title), clean(author), clean(cover), clean(sha))) + "\n"
        self.book_store_set("last_book.tsv", line)

    def _load_last_book(self) -> tuple[str, str, str, str, str] | None:
        raw = self.book_store_get("last_book.tsv").strip()
        if not raw:
            return None
        f = raw.splitlines()[0].split("\t")
        if not f or not f[0]:
            return None
        while len(f) < 5:
            f.append("")
        return f[0], f[1], f[2], f[3], f[4]

    def _ensure_init(self) -> None:
        if self.conf is not None and self.ses is not None:
            return
        self.conf = kit_reader.ReaderConf(self)
        self.ses = kit_reader.ReaderSession(self, self.conf)
        sm = self.book_store_get("library.sort").strip()
        if sm in ("recent", "az"):
            self.sort_mode = sm

    def reload_books(self) -> None:
        self._ensure_init()
        self.books = self.books_scan()
        if self.sort_mode == "az":
            self.books.sort(key=lambda b: (b.get("title") or "").lower())
        else:
            self.books.sort(key=lambda b: (-int(b.get("recent") or 0), (b.get("title") or "").lower()))
        self.logm(f"books: {len(self.books)} ({len(self.books)} ours)")

    def open_book_item(self, b: dict[str, Any], listen: int = 0) -> None:
        self._ensure_init()
        assert self.ses is not None
        loc = b.get("loc") or ""
        title = b.get("title") or "Book"
        author = b.get("author") or ""
        cover = b.get("thumb") or ""
        self.preparing = f"Preparing {title}…"
        self.err_msg = ""
        self.redraw(RD_FAST)

        def done(ok: bool, out: str) -> None:
            self.preparing = ""
            if not ok:
                self.err_msg = out or "Couldn't open this book."
                self.redraw(RD_FAST)
                return
            assert self.ses is not None
            if self.ses.open_dir(out, title=title, author=author, cover=cover):
                self._save_last_book(out, title, author, cover, self.ses.sha)
                # Pop book_sheet if on top so Back from Reader returns to shelf
                if isinstance(self.top(), BookSheetScreen):
                    self.pop()
                self.push(kit_reader.BookReaderScreen, self.ses, listen)
            else:
                self.err_msg = "Couldn't open ingested book."
                self.redraw(RD_FAST)

        self.book_ingest(loc, done)

    def _open_item_now(self, item: dict[str, Any]) -> None:
        self._ensure_init()
        assert self.ses is not None
        d = str(item.get("dir") or "")
        if d and self.ses.open_dir(
            d,
            title=str(item.get("title") or ""),
            author=str(item.get("author") or ""),
            cover=str(item.get("cover") or ""),
            from_chat=bool(item.get("from_chat")),
            quote=str(item.get("quote") or ""),
            ch_title=str(item.get("chapter") or ""),
        ):
            self._save_last_book(d, self.ses.title, self.ses.author, self.ses.cover, self.ses.sha)
            listen = int(item.get("listen") or 0)
            if self.over and self.stack and isinstance(self.stack[-1], BooksHomeScreen):
                self.replace_top(kit_reader.BookReaderScreen, self.ses, listen)
            else:
                self.push(kit_reader.BookReaderScreen, self.ses, listen)

    def _on_inbox(self, _a: App) -> None:
        self._ensure_init()
        for path, item in self.inbox_items():
            if isinstance(item, dict) and item.get("kind") == "open_book":
                try: os.unlink(path)
                except OSError: pass
                if not self.stack:
                    self._pending_open = item
                else:
                    self._open_item_now(item)


class BooksHomeScreen(Screen):
    name = "books"
    seen_name = True

    def __init__(self, app: BooksApp):
        super().__init__(app)
        self.a = app
        self.page = 0

    def enter(self) -> None:
        self.a.logm("open books")
        self.a.reload_books()
        pg = os.environ.get("CYBERSLATE_PAGE")
        if pg and pg.isdigit():
            self.page = max(0, int(pg) - 1)
        # Drain any pending open_book handoff
        self.a._on_inbox(self.a)
        if self.a._pending_open is not None:
            self.a._auto_opened = True
            it, self.a._pending_open = self.a._pending_open, None
            self.a._open_item_now(it)
            return
        # Open straight to the last read book (and restore its last used orientation inside BookReaderScreen.enter)
        if not self.a._auto_opened and not pg and self.a.ses is not None:
            self.a._auto_opened = True
            last = self.a._load_last_book()
            if last:
                ldir, ltitle, lauthor, lcover, lsha = last
                hit = next(
                    (b for b in self.a.books if (lsha and b.get("sha") == lsha) or (ltitle and b.get("title") == ltitle)),
                    None,
                )
                if hit:
                    t = hit.get("title") or ltitle
                    au = hit.get("author") or lauthor
                    cv = hit.get("thumb") or lcover
                    if ldir and self.a.ses.open_dir(ldir, title=t, author=au, cover=cv):
                        self.a.push(kit_reader.BookReaderScreen, self.a.ses, 0)
                    else:
                        self.a.open_book_item(hit, 0)

    def resume(self) -> None:
        self.a.reload_books()

    def _cols_rows(self) -> tuple[int, int]:
        return (5, 2) if DW > 900 else (4, 4)

    def _per(self) -> int:
        c, r = self._cols_rows()
        return c * r

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header_n("Books", [("+", HOT_LOCALSEND), ("sort_az" if self.a.sort_mode == "az" else "sort_recent", HOT_SORT)])
        if self.a.preparing:
            d.text_box(SEMI, 13, MARGIN, DH / 2 - 40, DW - 2 * MARGIN, 48, CENTRE, BLACK, self.a.preparing)
            d.text_box(SANS, 9.5, MARGIN, DH / 2 + 12, DW - 2 * MARGIN, 36, CENTRE, GRAY, "First time takes a few seconds.")
            return
        if self.a.err_msg:
            d.text_wrap(SANS, 10, MARGIN, HEADER_H + 16, DW - 2 * MARGIN, 2, 0, CENTRE, BLACK, self.a.err_msg)
        cols, rows = self._cols_rows()
        per = cols * rows
        books = self.a.books
        np = max(1, (len(books) + per - 1) // per)
        self.page = max(0, min(np - 1, self.page))
        gy = HEADER_H + 16.0
        gbot = DH - 92.0
        cw = (DW - 2 * MARGIN) / cols
        rh = (gbot - gy) / rows
        cbw, cbh = cw - 20.0, rh - 24.0
        i0 = self.page * per
        for k in range(per):
            if i0 + k >= len(books):
                break
            b = books[i0 + k]
            col, row = k % cols, k // cols
            x = MARGIN + col * cw + 10.0
            y = gy + row * rh + 4.0
            thumb = b.get("thumb") or ""
            if thumb:
                # mode=3 draws cover at its exact natural aspect ratio bottom-aligned on the shelf
                # with shadow & border hugging the actual artwork (no white letterbox bars!).
                d.image(thumb, x, y, cbw, cbh, 3, None)
            else:
                # Crisp literary typographic cover with left spine groove when an EPUB has no embedded cover
                d.round_rect(x + 3.0, y + 4.0, cbw, cbh, 8.0, LIGHT)
                d.round_rect(x, y, cbw, cbh, 8.0, WHITE)
                d.fill_rect(x + 12.0, y + 2.0, 1.5, cbh - 4.0, LIGHT)
                d.round_frame(x, y, cbw, cbh, 8.0, 2.0, BLACK)
                d.text_wrap(SERIF_B, 9.2, x + 18.0, y + 18.0, cbw - 28.0, 5, 0, CENTRE, BLACK, b.get("title") or "")
                if b.get("author"):
                    d.hline(x + 28.0, x + cbw - 24.0, y + cbh - 40.0, 1.0, LIGHT)
                    d.text_box(SANS, 7.8, x + 16.0, y + cbh - 34.0, cbw - 24.0, 24.0, CENTRE, DARK,
                               self.a.fit_text(b["author"], SANS, 7.8, cbw - 24.0))
            pct = int(b.get("pct", -1))
            if pct >= 0:
                py = y + cbh + 7.0
                d.round_rect(x, py, cbw, 5.0, 2.5, LIGHT)
                if pct > 0:
                    d.round_rect(x, py, max(6.0, cbw * min(1.0, pct / 100.0)), 5.0, 2.5, BLACK)
            d.hot(HOT_BOOK0 + k, x, y, cbw, cbh + 14.0, 8.0)
        if not books:
            d.text_wrap(SANS, 11, MARGIN + 40, DH / 2 - 40, DW - 2 * MARGIN - 80, 0, 0, CENTRE, DARK,
                        "No books yet. Tap + to send an EPUB from your phone or put DRM-free books in books/.")
        d.pager(DH - 76.0, self.page, np)

    def event(self, e: Ev) -> None:
        if self.a.preparing:
            return
        per = self._per()
        np = max(1, (len(self.a.books) + per - 1) // per)
        res = pager_event(e, self.page, np, PG_WRAP | PG_POP)
        if res is not None:
            if res == -1:
                self.a.close()
            else:
                self.page = res
                self.a.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.a.close()
            return
        if e.hot == HOT_LOCALSEND:
            self.a.receive_books()
            return
        if e.hot == HOT_SORT:
            self.a.sort_mode = "az" if self.a.sort_mode == "recent" else "recent"
            self.a.book_store_set("library.sort", self.a.sort_mode + "\n")
            self.a.reload_books()
            self.page = 0
            self.a.redraw(RD_FAST)
            return
        if HOT_BOOK0 <= e.hot < HOT_BOOK0 + per:
            idx = self.page * per + (e.hot - HOT_BOOK0)
            if 0 <= idx < len(self.a.books):
                self.a.backdrop()
                self.a.push(BookSheetScreen, self.a.books[idx])


class BookSheetScreen(Screen):
    name = "book_sheet"
    seen_name = True

    def __init__(self, app: BooksApp, book: dict[str, Any]):
        super().__init__(app)
        self.a = app
        self.book = book

    def enter(self) -> None:
        self.a.logm("open book_sheet")

    def draw(self, d: Draw) -> None:
        d.backdrop()
        w = min(848.0, DW - 56.0)
        h = min(560.0, DH - 92.0)
        x = (DW - w) / 2.0
        y = (DH - h) / 2.0
        d.card_frame(x, y, w, h)
        d.hot_plain(HOT_SH_CARD, x, y, w, h)

        # LEFT: Full-height large book cover spanning top-to-bottom of the card!
        pad = 24.0
        ch = h - 2 * pad
        cw = min(w * 0.43, ch * 0.68)
        cx, cy = x + pad, y + pad
        thumb = self.book.get("thumb") or ""
        if thumb:
            # mode=4 centers the large cover at its natural aspect ratio with shadow & frame hugging it (zero white bars!)
            d.image(thumb, cx, cy, cw, ch, 4, None)
        else:
            d.round_rect(cx + 4.0, cy + 5.0, cw, ch, 10.0, LIGHT)
            d.round_rect(cx, cy, cw, ch, 10.0, WHITE)
            d.fill_rect(cx + 16.0, cy + 2.0, 2.0, ch - 4.0, LIGHT)
            d.round_frame(cx, cy, cw, ch, 10.0, 2.2, BLACK)
            d.text_wrap(SERIF_B, 13.0, cx + 26.0, cy + 64.0, cw - 42.0, 6, 0, CENTRE, BLACK, self.book.get("title") or "")
            if self.book.get("author"):
                d.hline(cx + 40.0, cx + cw - 30.0, cy + ch - 68.0, 1.2, LIGHT)
                d.text_box(SANS, 9.5, cx + 24.0, cy + ch - 56.0, cw - 38.0, 32.0, CENTRE, DARK,
                           self.a.fit_text(self.book["author"], SANS, 9.5, cw - 38.0))

        # RIGHT: Close icon, Title, Author, Progress & reading/listening actions
        rx = cx + cw + 26.0
        rw = x + w - pad - rx
        # Circular ✕ close icon button at top-right
        bx0, by0 = x + w - pad - 42.0, y + pad
        d.round_rect(bx0, by0, 42.0, 42.0, 21.0, WHITE)
        d.round_frame(bx0, by0, 42.0, 42.0, 21.0, 2.0, BLACK)
        d.line(bx0 + 14.0, by0 + 14.0, bx0 + 28.0, by0 + 28.0, 2.5, BLACK)
        d.line(bx0 + 14.0, by0 + 28.0, bx0 + 28.0, by0 + 14.0, 2.5, BLACK)
        d.hot(HOT_BACK, bx0 - 6.0, by0 - 6.0, 54.0, 54.0, 27.0)

        title = self.book.get("title") or ""
        ty_end = d.text_wrap(BOLD, 14.0, rx, y + pad + 2.0, rw - 52.0, 3, 0, LEFT, BLACK, title)
        cur_y = max(y + pad + 48.0, ty_end + 4.0)
        if self.book.get("author"):
            d.text_box(SANS, 10.2, rx, cur_y, rw, 30.0, LEFT, DARK, self.a.fit_text(self.book["author"], SANS, 10.2, rw))
            cur_y += 34.0

        # Crisp reading progress bar
        pct = int(self.book.get("pct", -1))
        if pct >= 0:
            bar_w = rw - 76.0
            d.round_rect(rx, cur_y + 11.0, bar_w, 6.0, 3.0, LIGHT)
            if pct > 0:
                d.round_rect(rx, cur_y + 11.0, max(8.0, bar_w * min(1.0, pct / 100.0)), 6.0, 3.0, BLACK)
            d.text_box(SEMI, 8.6, rx + bar_w + 8.0, cur_y, 68.0, 28.0, RIGHT, DARK, f"{pct}%")
        else:
            d.text_box(SANS, 8.8, rx, cur_y, rw, 28.0, LEFT, GRAY, "Not started yet")

        # Anchor action buttons cleanly from bottom of card upward so spacing is always balanced
        bot = y + h - pad
        # Bottom row: Ask AI + crisp circular/square ⓘ Book Info icon button
        bh3 = 56.0
        y3 = bot - bh3
        info_w = 58.0
        ask_w = rw - info_w - 10.0
        d.round_rect(rx, y3, ask_w, bh3, 15.0, WHITE)
        d.round_frame(rx, y3, ask_w, bh3, 15.0, 2.0, BLACK)
        d.glyph("agent", rx + 30.0, y3 + bh3 / 2.0, 28.0, BLACK)
        d.text_box(SEMI, 10.2, rx + 52.0, y3, ask_w - 64.0, bh3, LEFT, BLACK, "Ask AI")
        d.hot(HOT_SH_CHAT, rx, y3, ask_w, bh3, 15.0)

        ix = rx + ask_w + 10.0
        d.round_rect(ix, y3, info_w, bh3, 15.0, WHITE)
        d.round_frame(ix, y3, info_w, bh3, 15.0, 2.0, BLACK)
        # Crisp geometric "i" info icon
        icx, icy = ix + info_w / 2.0, y3 + bh3 / 2.0
        d.ring(icx, icy, 14.0, 2.2, BLACK)
        d.disc(icx, icy - 5.5, 2.0, BLACK)
        d.line(icx, icy - 1.0, icx, icy + 7.5, 2.6, BLACK)
        d.hot(HOT_SH_INFO, ix, y3, info_w, bh3, 15.0)

        # Middle row: Read Aloud & Listen side-by-side with crisp icons
        bh2 = 60.0
        y2 = y3 - 12.0 - bh2
        hw = (rw - 10.0) / 2.0
        d.round_rect(rx, y2, hw, bh2, 15.0, WHITE)
        d.round_frame(rx, y2, hw, bh2, 15.0, 2.0, BLACK)
        d.glyph("speaking_head", rx + 28.0, y2 + bh2 / 2.0, 24.0, BLACK)
        d.text_box(SEMI, 9.6, rx + 46.0, y2, hw - 52.0, bh2, LEFT, BLACK, "Read Aloud")
        d.hot(HOT_SH_READAL, rx, y2, hw, bh2, 15.0)

        lx = rx + hw + 10.0
        d.round_rect(lx, y2, hw, bh2, 15.0, WHITE)
        d.round_frame(lx, y2, hw, bh2, 15.0, 2.0, BLACK)
        d.picon("headphones", lx + 28.0, y2 + bh2 / 2.0, -1, 24.0)
        d.text_box(SEMI, 9.6, lx + 46.0, y2, hw - 52.0, bh2, LEFT, BLACK, "Listen")
        d.hot(HOT_SH_LISTEN, lx, y2, hw, bh2, 15.0)

        # Top primary CTA: bold black "Read" button with open-book icon
        bh1 = 68.0
        y1 = y2 - 12.0 - bh1
        d.round_rect(rx, y1, rw, bh1, 16.0, BLACK)
        d.glyph("kindle", rx + rw / 2.0 - 44.0, y1 + bh1 / 2.0, 28.0, WHITE)
        d.text_box(BOLD, 12.0, rx + rw / 2.0 - 20.0, y1, 96.0, bh1, LEFT, WHITE, "Read")
        d.hot(HOT_SH_READ, rx, y1, rw, bh1, 16.0)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        h = e.hot
        if h == HOT_BACK or h < 0:
            self.a.pop()
            return
        if h == HOT_SH_CARD:
            return
        if h == HOT_SH_READ:
            self.a.open_book_item(self.book, listen=0)
        elif h == HOT_SH_LISTEN:
            self.a.open_book_item(self.book, listen=1)
        elif h == HOT_SH_READAL:
            self.a.open_book_item(self.book, listen=2)
        elif h == HOT_SH_CHAT:
            sha = self.book.get("sha") or ""
            if sha:
                self.a.chat_about(sha, self.book.get("title") or "")
            else:
                def ready(ok: bool, out: str) -> None:
                    if ok and out:
                        s = os.path.basename(out)
                        self.book["sha"] = s
                        self.a.chat_about(s, self.book.get("title") or "")
                self.a.book_ingest(self.book.get("loc") or "", ready)
        elif h == HOT_SH_INFO:
            self.a.push(BookInfoScreen, self.book)


class BookInfoScreen(Screen):
    name = "book_info"
    seen_name = True

    def __init__(self, app: BooksApp, book: dict[str, Any]):
        super().__init__(app)
        self.a = app
        self.book = book

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Book info")
        y = HEADER_H + 28.0
        d.text_wrap(BOLD, 15, MARGIN, y, DW - 2 * MARGIN, 3, 0, LEFT, BLACK, self.book.get("title") or "")
        y += 96.0
        d.kv_row(MARGIN, y, DW - 2 * MARGIN, "Author", self.book.get("author") or "—")
        y += 56.0
        d.kv_row(MARGIN, y, DW - 2 * MARGIN, "File", os.path.basename(self.book.get("loc") or ""))
        y += 56.0
        pct = int(self.book.get("pct", -1))
        d.kv_row(MARGIN, y, DW - 2 * MARGIN, "Progress", f"{pct}%" if pct >= 0 else "Unread")
        d.small_button(HOT_INFO_DEL, MARGIN, DH - 110.0, 260.0, 62.0, "Delete book", 0)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.a.pop()
        elif e.hot == HOT_INFO_DEL:
            def do_del() -> None:
                sha = self.book.get("sha") or ""
                last = self.a._load_last_book()
                if last and ((sha and last[4] == sha) or last[1] == (self.book.get("title") or "")):
                    self.a.book_store_set("last_book.tsv", "")
                self.a.book_delete(self.book.get("loc") or "", sha)
                self.a.pop()
                if isinstance(self.a.top(), BookSheetScreen):
                    self.a.pop()
                self.a.reload_books()
                self.a.redraw(RD_FULL)
            kit.Confirm.ask(self.a, e, "Delete this book?", "Removes the book file from this slate.", do_del)


class ReaderSettingsScreen(Screen):
    name = "reader_settings"
    seen_name = True

    def __init__(self, app: BooksApp):
        super().__init__(app)
        self.a = app

    def draw(self, d: Draw) -> None:
        assert self.a.conf is not None
        c = self.a.conf
        d.clear(WHITE)
        d.header("Books")
        y = HEADER_H + 18.0
        w = DW - 2 * MARGIN
        d.text_box(SEMI, 9.0, MARGIN, y, w, 30, LEFT, DARK, "PAGE LAYOUT")
        y += 38.0
        for lbl, opts, sel, h0 in (
            ("Font", ["Sans", "Serif"], c.serif, HOT_S_FONT0),
            ("Line spacing", ["Tight", "Normal", "Loose"], c.spacing, HOT_S_SPACE0),
            ("Margins", ["Narrow", "Normal", "Wide"], c.margin, HOT_S_MARGIN0),
            ("Alignment", ["Left", "Justified"], c.justify, HOT_S_ALIGN0),
        ):
            d.text_box(SEMI, 10.5, MARGIN, y, 220, 56, LEFT, BLACK, lbl)
            d.segmented_pill(h0, MARGIN + 230, y, w - 230, 56, opts, sel)
            y += 72.0
        y += 12.0
        d.text_box(SEMI, 9.0, MARGIN, y, w, 30, LEFT, DARK, "LISTEN")
        y += 38.0
        d.text_box(SEMI, 10.5, MARGIN, y, w - 140, 34, LEFT, BLACK, "Expressive voices")
        d.text_box(SANS, 9.0, MARGIN, y + 34, w - 140, 28, LEFT, GRAY, "Natural pauses, tone, and character voices")
        d.switch_pill(DW - MARGIN - 112, y + 4, bool(c.expr))
        d.hot(HOT_S_EXPR, DW - MARGIN - 120, y, 128, 68, 30)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.a.pop()
            return
        assert self.a.conf is not None
        c = self.a.conf
        h = e.hot
        if HOT_S_FONT0 <= h < HOT_S_FONT0 + 2:
            c.serif = h - HOT_S_FONT0
            c.font = "vollkorn" if c.serif else "atkinson"
        elif HOT_S_SPACE0 <= h < HOT_S_SPACE0 + 3: c.spacing = h - HOT_S_SPACE0
        elif HOT_S_MARGIN0 <= h < HOT_S_MARGIN0 + 3: c.margin = h - HOT_S_MARGIN0
        elif HOT_S_ALIGN0 <= h < HOT_S_ALIGN0 + 2: c.justify = h - HOT_S_ALIGN0
        elif h == HOT_S_EXPR: c.expr = 0 if c.expr else 1
        else: return
        c.save()
        self.a.redraw(RD_FAST)


# ---- Deep links & shots.sh `reader+SCREEN` hooks ----
def goto_book_sheet(a: BooksApp) -> None:
    a.reload_books()
    if a.books:
        a.backdrop()
        a.push(BookSheetScreen, a.books[0])


def goto_reader(a: BooksApp) -> None:
    a._ensure_init()
    assert a.ses is not None
    d = os.environ.get("CYBERSLATE_READER_DIR") or ""
    if not d:
        a.reload_books()
        for b in a.books:
            if b.get("sha"):
                d = os.path.join(os.path.dirname(a.data), "cache", "books", b["sha"])
                break
    if d and a.ses.open_dir(d):
        a.push(kit_reader.BookReaderScreen, a.ses, 0)


def goto_reader_toc(a: BooksApp) -> None:
    a._ensure_init()
    assert a.ses is not None
    if not a.ses.dir:
        goto_reader(a)
    a.push(kit_reader.TocMarksScreen, a.ses, False, "reader_toc")


def goto_open(a: BooksApp) -> None:
    if a._pending_open is not None:
        it, a._pending_open = a._pending_open, None
        a._open_item_now(it)
    else:
        a._on_inbox(a)


def goto_settings(a: BooksApp) -> None:
    a._ensure_init()
    a.push(ReaderSettingsScreen)


app = BooksApp()
