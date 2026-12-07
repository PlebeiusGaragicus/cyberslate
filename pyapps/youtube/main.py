"""
YouTube — a video's sound, kept in Audiobooks as a book (2026-12-03, docs/proposal-youtube-audio.md; the user: "a new
app that can pull down newpipe youtube videos; audio only, and store them such that they can be listened to like a
podcast"). No tile: Audiobooks › + › Search YouTube opens it over the library, and its ✕ goes back there.

Search: a field (words, or a pasted link) and YouTube's videos under it, each with its picture, title, channel and
length. A tap on one: a card with Download. Its sound comes in pieces (yt.py asks YouTube as its own apps do, through
app.https), is written as one M4A with the title, channel, picture and chapters (m4a.py) and handed to Audiobooks
(app.add_audiobook: AUDIOBOOKS/YouTube/TITLE/). One download at a time, the rest wait their turn; one going on when
the app closes goes on (the process stays up for it: slate's busy(); rossini keeps Wi-Fi and the Kindle up while a
request runs). With no search the screen lists the downloads, newest first.

Files (app.data, /mnt/us/rossini/youtube/): downloads.json (the list, 60 at most: id, title, channel, secs, state,
got, size, error, at), thumbs/ID.jpg (a result's picture, made grey by rossini), .dl/ID.N (a download's pieces,
kept when it stops: Download again goes on from them), .dl/ID.cover.jpg, ID.m4a (made, then moved to Audiobooks).
"""
import json
import os
import threading
import time
from typing import Any, Callable

import kit
import m4a
import slate
import yt
from slate import (BLACK, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, PALE, RD_FAST, SANS, SEMI, WHITE,
                   Draw, Ev, log)

FIELD_Y, FIELD_H = HEADER_H + 14, 76.0
LIST_Y = FIELD_Y + FIELD_H + 16
ROW_H, TH_W, TH_H = 138.0, 176.0, 99.0
HOT_SHEET_GO, HOT_SHEET_STOP, HOT_SHEET_CLOSE, HOT_SHEET_BOOKS = 1, 2, 3, 4
KEEP = 60
ACTIVE = ("waiting", "asking", "loading", "making")
_eds = [0]


def human_mb(n: float) -> str:
    return "%.0f MB" % (n / 1e6) if n >= 10e6 else "%.1f MB" % (n / 1e6)


class Download:
    """One video's download, as kept in downloads.json."""
    def __init__(self, v: dict) -> None:
        self.id: str = v["id"]
        self.title: str = v.get("title", "")
        self.channel: str = v.get("channel", "")
        self.secs: int = int(v.get("secs", 0))
        self.state: str = v.get("state", "waiting")   # waiting asking loading making done failed stopped
        self.got: int = int(v.get("got", 0))           # bytes in so far (loading), or the fraction ×1000 written (making)
        self.size: int = int(v.get("size", 0))         # the audio's bytes
        self.error: str = v.get("error", "")
        self.at: float = float(v.get("at", time.time()))   # (asked for: the list's order, newest first)

    def keep(self) -> dict:
        return {k: getattr(self, k) for k in ("id", "title", "channel", "secs", "state", "got", "size", "error", "at")}

    def line(self) -> str:
        """What the row says of it."""
        if self.state == "waiting": return "Waiting to download"
        if self.state == "asking": return "Asking YouTube…"
        if self.state == "loading":
            return "Downloading %d%%  ·  %s" % (100 * self.got // max(1, self.size), human_mb(self.size)) if self.size else "Downloading…"
        if self.state == "making": return "Making the book… %d%%" % (self.got // 10)
        if self.state == "done": return "In Audiobooks"
        if self.state == "stopped": return "Stopped: tap to go on"
        return "Didn't download: %s" % self.error if self.error else "Didn't download"


class Downloads:
    """The downloads, one at a time, each step a callback on the app's loop (nothing waits)."""
    def __init__(self, app: "YouTube") -> None:
        self.app = app
        self.items: "list[Download]" = []
        self.cur: "Download | None" = None
        self.job = 0
        self.audio: "yt.Audio | None" = None
        self.retries = 0
        self.fresh = False      # (a new address was asked for after a 403)
        self.load()

    # ---- the list --------------------------------------------------------------------------------------------------
    def path(self) -> str: return os.path.join(self.app.data, "downloads.json")
    def dl_dir(self) -> str: return os.path.join(self.app.data, ".dl")

    def load(self) -> None:
        try:
            with open(self.path(), encoding="utf-8") as f: self.items = [Download(v) for v in json.load(f) if isinstance(v, dict) and v.get("id")]
        except (OSError, ValueError): self.items = []
        for d in self.items:   # (the app ended in the middle of one: it stopped there, its pieces kept)
            if d.state in ACTIVE: d.state = "stopped"

    def save(self) -> None:
        self.items = sorted(self.items, key=lambda d: -d.at)[:KEEP]
        tmp = self.path() + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f: json.dump([d.keep() for d in self.items], f, ensure_ascii=False)
        os.replace(tmp, self.path())

    def of(self, vid: str) -> "Download | None":
        return next((d for d in self.items if d.id == vid), None)

    def changed(self) -> None:
        self.save()
        self.app.redraw(RD_FAST)

    # ---- asked from the screens ------------------------------------------------------------------------------------
    def add(self, v: "yt.Video") -> None:
        d = self.of(v["id"])
        if d and d.state in ACTIVE: return
        if not d:
            d = Download({"id": v["id"], "title": v["title"], "channel": v["channel"], "secs": v["secs"]})
            self.items.append(d)
        d.state, d.error, d.at = "waiting", "", time.time()
        log("download %s: asked (%s)" % (d.id, d.title[:60]))
        self.changed()
        self.next()

    def stop(self, d: Download) -> None:
        if d.state not in ACTIVE: return
        if d is self.cur:
            if self.job: self.app.cancel(self.job)
            self.cur, self.job = None, 0
        d.state = "stopped"
        log("download %s: stopped" % d.id)
        self.changed()
        self.next()

    # ---- the steps -------------------------------------------------------------------------------------------------
    def next(self) -> None:
        if self.cur: return
        waiting = [d for d in self.items if d.state == "waiting"]
        if not waiting: return
        self.cur = min(waiting, key=lambda d: d.at)
        self.audio, self.retries, self.fresh = None, 0, False
        os.makedirs(self.dl_dir(), exist_ok=True)
        self.ask_player()

    def fail(self, d: Download, why: str) -> None:
        log("download %s: failed: %s" % (d.id, why))
        d.state, d.error = "failed", why
        if d is self.cur: self.cur, self.job = None, 0
        self.changed()
        self.next()

    def request(self, r: yt.Request, done: Callable[[slate.Response], None], **kw: Any) -> None:
        self.job = self.app.https(r.url, done, method=r.method, headers=r.headers, body=r.body, **kw)

    def ask_player(self, page: bool = False) -> None:
        d = self.cur
        if not d: return
        d.state = "asking"
        self.changed()
        if not self.app.visitor:   # (a visitor id first: a search for the video gives one)
            def searched(r: slate.Response) -> None:
                if d is not self.cur: return
                if r.ok:
                    try: self.app.visitor = yt.parse_search(r.json())[1]
                    except ValueError: pass
                if not self.app.visitor: self.fail(d, "YouTube didn't answer (%s)" % (r.error or "no visitor id")); return
                self.ask_player()
            self.request(yt.search_request(d.id), searched)
            return

        def got(r: slate.Response) -> None:
            if d is not self.cur: return
            if not r.ok: self.fail(d, "YouTube didn't answer (%s)" % r.error); return
            try: a, why = yt.parse_player(r.json())
            except ValueError: a, why = None, "YouTube's answer wasn't readable."
            if not a:
                if not page and ("bot" in why or "Sign in" in why):   # (the visitor id gone stale: the watch page's)
                    log("download %s: %s: the watch page's visitor id" % (d.id, why))
                    self.from_page()
                    return
                self.fail(d, why)
                return
            self.audio = a
            d.size = a["size"]
            if a["title"]: d.title = a["title"]
            if a["channel"]: d.channel = a["channel"]
            if a["secs"]: d.secs = a["secs"]
            log("download %s: %s, %d bytes (itag %d)" % (d.id, yt.clock(d.secs), d.size, a["itag"]))
            d.state = "loading"
            self.changed()
            self.piece()
        self.request(yt.player_request(d.id, self.app.visitor), got)

    def from_page(self) -> None:
        d = self.cur
        if not d: return

        def got(r: slate.Response) -> None:
            if d is not self.cur: return
            v = yt.page_visitor(r.text) if r.ok else ""
            if not v: self.fail(d, "YouTube wants a sign-in for this one"); return
            self.app.visitor = v
            self.ask_player(page=True)
        self.request(yt.watch_request(d.id), got, max_bytes=8 << 20)

    def piece_path(self, d: Download, k: int) -> str: return os.path.join(self.dl_dir(), "%s.%d" % (d.id, k))

    def pieces(self, d: Download) -> "list[tuple[int, int, str]]":
        """(start, end inclusive, path) of each piece of D's audio."""
        out, k, at = [], 0, 0
        while at < d.size:
            end = min(d.size, at + yt.CHUNK) - 1
            out.append((at, end, self.piece_path(d, k)))
            at, k = end + 1, k + 1
        return out

    def piece(self) -> None:
        """The next piece not yet whole (one kept from a download that stopped counts)."""
        d, a = self.cur, self.audio
        if not d or not a: return
        ps = self.pieces(d)
        have = 0
        for start, end, p in ps:
            try: n = os.path.getsize(p)
            except OSError: n = -1
            if n == end - start + 1:
                have += n
                continue
            d.got = have
            self.changed()

            def got(r: slate.Response, p: str = p, start: int = start, end: int = end) -> None:
                if d is not self.cur: return
                try: n = os.path.getsize(p)
                except OSError: n = -1
                if r.ok and n == end - start + 1:
                    self.retries = 0
                    self.piece()
                    return
                try: os.unlink(p)
                except OSError: pass
                if r.status == 403 and not self.fresh:   # (the address ran out: ask for a new one once)
                    log("download %s: 403 at %d: a new address" % (d.id, start))
                    self.fresh = True
                    self.ask_player()
                    return
                self.retries += 1
                if self.retries > 3: self.fail(d, "the download kept failing (%s)" % (r.error or "a piece came short")); return
                log("download %s: piece at %d: %s; again (%d)" % (d.id, start, r.error or "short", self.retries))
                self.app.after(2.0 * self.retries, self.piece)
            self.request(yt.Request("GET", a["url"], yt.piece_headers(start, end), None), got, save=p, timeout=180,
                         max_bytes=yt.CHUNK + 4096)
            return
        d.got = d.size
        self.cover()

    def cover(self) -> None:
        d = self.cur
        if not d: return
        raw, out = os.path.join(self.dl_dir(), d.id + ".thumb"), os.path.join(self.dl_dir(), d.id + ".cover.jpg")

        def shrunk(v: Any, err: str) -> None:
            if d is not self.cur: return
            if not v: log("download %s: no cover (%s)" % (d.id, err))
            self.make()

        def got(r: slate.Response, big: bool) -> None:
            if d is not self.cur: return
            if r.ok: self.app.image_shrink(raw, out, 640, 360, shrunk); return
            if big: self.request(yt.Request("GET", yt.thumb_url(d.id), {"User-Agent": yt.BROWSER_UA}, None), lambda r: got(r, False),
                                 save=raw, max_bytes=2 << 20)
            else: self.make()
        self.request(yt.Request("GET", yt.thumb_url(d.id, big=True), {"User-Agent": yt.BROWSER_UA}, None), lambda r: got(r, True),
                     save=raw, max_bytes=4 << 20)

    def make(self) -> None:
        """The pieces written as one M4A with its tags, in a thread (a long file takes some seconds), then handed over."""
        d, a = self.cur, self.audio
        if not d or not a: return
        d.state, d.got = "making", 0
        self.changed()
        self.job = 0
        cover = b""
        try:
            with open(os.path.join(self.dl_dir(), d.id + ".cover.jpg"), "rb") as f: cover = f.read()
        except OSError: pass
        out = os.path.join(self.app.data, d.id + ".m4a")
        chaps = yt.chapters(a["description"], d.secs)
        res: dict = {}

        def step(frac: float) -> None: d.got = int(frac * 1000)

        def work() -> None:
            try: res["ms"] = m4a.remux([p for _, _, p in self.pieces(d)], out, d.title, d.channel, d.title, cover, chaps, step)
            except (OSError, ValueError) as ex: res["err"] = str(ex)
        th = threading.Thread(target=work, daemon=True)
        th.start()
        t0 = time.monotonic()

        def watch() -> None:
            if th.is_alive():
                self.app.redraw(RD_FAST)
                self.app.after(1.0, watch)
                return
            if d is not self.cur: return
            if "err" in res: self.fail(d, "its file couldn't be read (%s)" % res["err"]); return
            log("download %s: made (%.0f min, %d chapters) in %.1f s" % (d.id, res["ms"] / 60000, len(chaps), time.monotonic() - t0))
            where = self.app.add_audiobook(d.id + ".m4a", d.title or d.id)
            if not where: self.fail(d, "Audiobooks couldn't take it"); return
            for _, _, p in self.pieces(d):
                try: os.unlink(p)
                except OSError: pass
            for x in (".thumb", ".cover.jpg"):
                try: os.unlink(os.path.join(self.dl_dir(), d.id + x))
                except OSError: pass
            d.state, d.error = "done", ""
            self.cur = None
            self.changed()
            self.app.toast("In Audiobooks: %s" % (d.title[:40] or "the video"))
            self.next()
        self.app.after(1.0, watch)


# ---- the screens ------------------------------------------------------------------------------------------------------
class Search(kit.ListScreen):
    """The field, then the search's videos (or, with none, the downloads)."""
    name = "search"
    title = "YouTube"
    list_y = LIST_Y
    ticks = True

    def enter(self) -> None:
        kit.ListScreen.enter(self)
        _eds[0] += 1
        self.ed = "q-%d" % _eds[0]
        self.kb = not self.app.results and not self.app.dl.items
        self.blank = False   # (its ✕ tapped: the field opens empty, not with the words searched)

    def tick(self) -> None:
        if self.app.dl.cur or self.app.thumbs_left(): self.app.redraw(RD_FAST)

    def items(self) -> list:
        if self.app.results or self.app.searching or self.app.error: return list(self.app.results)
        return sorted(self.app.dl.items, key=lambda d: -d.at)

    def section(self, item: Any) -> Any:
        return None if isinstance(item, dict) else "Downloads"

    def row_h(self, item: Any) -> float: return ROW_H

    def draw_row(self, d: Draw, item: Any, y: float, h: float) -> None:
        v = item if isinstance(item, dict) else item.keep()
        x = MARGIN
        d.image(self.app.thumb(v["id"]), x, y + (h - TH_H) / 2, TH_W, TH_H, 0, "")
        d.round_frame(x, y + (h - TH_H) / 2, TH_W, TH_H, 6, 1.5, LIGHT)
        if v.get("secs"):   # (its length on the picture, as YouTube shows it)
            s = yt.clock(int(v["secs"]))
            w = self.app.text_w(SEMI, 8, s) + 14
            d.round_rect(x + TH_W - w - 6, y + (h + TH_H) / 2 - 32, w, 26, 6, BLACK)
            d.text_box(SEMI, 8, x + TH_W - w - 6, y + (h + TH_H) / 2 - 32, w, 26, CENTRE, WHITE, s)
        tx, tw = x + TH_W + 20, DW - MARGIN - (x + TH_W + 20)
        yy = d.text_wrap(SEMI, 10.5, tx, y + 14, tw, 2, 0, LEFT, BLACK, v.get("title", ""))
        sub = v.get("channel", "")
        if isinstance(item, dict) and item.get("when"): sub += "  ·  " + item["when"]
        d.text_box(SANS, 9, tx, yy + 2, tw, 30, LEFT, DARK, sub)
        dl = self.app.dl.of(v["id"])
        if dl: d.text_box(SEMI, 9, tx, y + h - 42, tw, 30, LEFT, BLACK, dl.line())
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, PALE)

    def draw_empty(self, d: Draw) -> None:
        a = self.app
        if a.searching: msg = "Searching YouTube…"
        elif a.error: msg = a.error
        elif a.query: msg = "Nothing found for “%s”." % a.query
        else: msg = "Search YouTube for a talk, a lecture or a podcast, or paste a video's link. Its sound is kept in Audiobooks as a book."
        d.text_wrap(SANS, 11, MARGIN + 30, LIST_Y + 60, DW - 2 * MARGIN - 60, 5, 0, CENTRE, DARK, msg)

    def draw_over(self, d: Draw) -> None:
        d.fill_rect(0, HEADER_H, DW, LIST_Y - HEADER_H, WHITE)
        d.round_frame(MARGIN - 10, FIELD_Y, DW - 2 * MARGIN + 20, FIELD_H, 14, 2.5, BLACK)
        with d.when("empty"):
            d.text_box(SANS, 12, MARGIN + 6, FIELD_Y, DW - 2 * MARGIN - 12, FIELD_H, LEFT, GRAY, "Search, or paste a link")
        with d.when("text"):   # (its ✕ while it holds words: ticket #21)
            kit.clear_x(d, DW - MARGIN - 22, FIELD_Y + FIELD_H / 2)
        d.editor(self.ed, MARGIN + 4, DW - 2 * MARGIN - 76, 12, FIELD_Y + 14, FIELD_Y + FIELD_H - 10, FIELD_Y + FIELD_H - 10,
                 kb=self.kb, text="" if self.blank else self.app.query, fx=MARGIN - 4, fw=DW - 2 * MARGIN - 56, single=1)

    def on_button(self, id: int) -> None:
        if id == kit.HOT_CLEAR:   # the field emptied, the keyboard up (what was found stays listed)
            _eds[0] += 1
            self.ed, self.kb, self.blank = "q-%d" % _eds[0], True, True
            self.app.redraw(RD_FAST)

    def on_row(self, item: Any) -> None:
        if isinstance(item, Download):
            v: yt.Video = {"id": item.id, "title": item.title, "channel": item.channel, "secs": item.secs, "when": "", "views": ""}
        else: v = item
        self.app.keyboard(False)
        VideoSheet.over(self.app, v)

    def other(self, e: Ev) -> None:
        if e.type == "enter":
            self.app.keyboard(False)
            self.kb, self.blank = False, False
            self.app.search((e.text or "").strip())
            _eds[0] += 1   # (a fresh field holding the words searched: the one typed in empties at Enter)
            self.ed = "q-%d" % _eds[0]

    def back(self) -> None:
        if self.app.query or self.app.results:   # (a search shown: back to the downloads first)
            self.app.query, self.app.results, self.app.error = "", [], ""
            _eds[0] += 1
            self.ed = "q-%d" % _eds[0]
            self.off = 0.0
            self.app.redraw(RD_FAST)
            return
        self.app.pop()


class VideoSheet(kit.SheetScreen):
    """A video: its picture, title, channel and length, and Download (or how its download goes)."""
    name = "video"
    title = "YouTube"
    ticks = True

    def __init__(self, app: "YouTube", v: "yt.Video") -> None:
        kit.SheetScreen.__init__(self, app)
        self.v = v

    def tick(self) -> None:
        if self.app.dl.cur: self.app.redraw(RD_FAST)

    def body(self, d: Draw, x: float, y: float, w: float, foot: float) -> None:
        v, dl = self.v, self.app.dl.of(self.v["id"])
        pw, ph = 320.0, 180.0
        d.image(self.app.thumb(v["id"]), x + (w - pw) / 2, y, pw, ph, 0, "")
        y = d.text_wrap(SEMI, 12, x, y + ph + 20, w, 3, 0, CENTRE, BLACK, v["title"])
        sub = v["channel"] + ("  ·  " + yt.clock(v["secs"]) if v.get("secs") else "")
        d.text_box(SANS, 10, x, y + 4, w, 34, CENTRE, DARK, sub)
        by = foot - 34 - 84
        if dl and dl.state in ACTIVE:
            d.text_box(SEMI, 10, x, by - 110, w, 34, CENTRE, BLACK, dl.line())
            frac = dl.got / max(1, dl.size) if dl.state == "loading" else dl.got / 1000 if dl.state == "making" else 0
            d.progress_bar(x + 20, by - 64, w - 40, 14, frac)
            d.button(HOT_SHEET_STOP, x, by, w, 84, "Stop the download", 0)
            return
        if dl and dl.state == "done":
            d.text_wrap(SANS, 10, x, by - 120, w, 3, 0, CENTRE, DARK, "It's in Audiobooks, under its title. Download again to have a second copy.")
            bw = (w - 20) / 2
            d.button(HOT_SHEET_GO, x, by, bw, 84, "Download again", 0)
            d.button(HOT_SHEET_BOOKS, x + bw + 20, by, bw, 84, "Audiobooks", 1)
            return
        note = dl.line() if dl and dl.state in ("failed", "stopped") else \
            "Its sound only (%s), kept in Audiobooks as a book: its chapters too, if it has them." % ("about " + human_mb(v["secs"] * 16300) if v.get("secs") else "the size YouTube says")
        d.text_wrap(SANS, 10, x, by - 120, w, 3, 0, CENTRE, DARK, note)
        d.button(HOT_SHEET_GO, x, by, w, 84, "Go on" if dl and dl.state == "stopped" else "Download", 1)

    def tap(self, hot: int, e: Ev) -> None:
        dl = self.app.dl.of(self.v["id"])
        if hot == HOT_SHEET_GO:
            self.app.pop()
            self.app.dl.add(self.v)
        elif hot == HOT_SHEET_STOP and dl:
            self.app.dl.stop(dl)
            self.app.redraw(RD_FAST)
        elif hot == HOT_SHEET_BOOKS:
            self.app.close()   # (it was opened over Audiobooks: that is what shows)
        elif hot == -1:   # (a tap beside the card)
            if not (kit.SHEET_X <= e.x <= kit.SHEET_X + kit.SHEET_W and kit.SHEET_Y <= e.y <= kit.SHEET_Y + kit.SHEET_H): self.app.pop()


class YouTube(kit.App):
    id = "youtube"
    home = Search
    results: "list[yt.Video]"
    query: str
    searching: bool
    error: str
    visitor: str              # YouTube's visitor id, from the last search (the player's request wants one)
    dl: Downloads

    def setup(self) -> None:
        self.results, self.query, self.searching, self.error, self.visitor = [], "", False, "", ""
        self.search_job = 0
        self.thumb_q: "list[str]" = []
        self.thumb_busy = 0
        os.makedirs(os.path.join(self.data, "thumbs"), exist_ok=True)
        self.tidy_thumbs()
        self.dl = Downloads(self)

    # ---- the search ------------------------------------------------------------------------------------------------
    def search(self, q: str) -> None:
        if not q: return
        if self.search_job: self.cancel(self.search_job)
        self.query, self.results, self.error, self.searching = q, [], "", True
        vid = yt.video_id(q)
        self.wifi_do("auto_on")
        r = yt.search_request(vid or q)

        def got(resp: slate.Response) -> None:
            self.search_job, self.searching = 0, False
            if not resp.ok:
                st = self.wifi()
                self.error = "No internet: turn Wi-Fi on, then search again." if not st[1] else "YouTube didn't answer (%s)." % resp.error
                self.redraw(RD_FAST)
                return
            try: vids, visitor = yt.parse_search(resp.json())
            except ValueError: vids, visitor = [], ""
            if visitor: self.visitor = visitor
            if vid: vids = [v for v in vids if v["id"] == vid] or [{"id": vid, "title": "The video you pasted", "channel": "", "secs": 0, "when": "", "views": ""}]
            self.results = vids
            log("search: %d videos for %r" % (len(vids), q[:60]))
            for v in vids: self.want_thumb(v["id"])
            self.redraw(RD_FAST)
        self.search_job = self.https(r.url, got, method=r.method, headers=r.headers, body=r.body)
        self.redraw(RD_FAST)

    # ---- the pictures (grey JPEGs made by rossini, in thumbs/) ---------------------------------------------------------
    def thumb(self, vid: str) -> str: return os.path.join(self.data, "thumbs", vid + ".jpg")
    def thumbs_left(self) -> int: return len(self.thumb_q) + self.thumb_busy

    def want_thumb(self, vid: str) -> None:
        if os.path.exists(self.thumb(vid)) or vid in self.thumb_q: return
        self.thumb_q.append(vid)
        self.thumb_next()

    def thumb_next(self) -> None:
        while self.thumb_q and self.thumb_busy < 3:
            vid = self.thumb_q.pop(0)
            raw = os.path.join(self.data, "thumbs", vid + ".raw")
            self.thumb_busy += 1

            def got(r: slate.Response, vid: str = vid, raw: str = raw) -> None:
                if r.ok: self.image_shrink(raw, self.thumb(vid), 360, 202, lambda v, err, raw=raw: self.thumb_done(raw))
                else: self.thumb_done(raw)
            self.https(yt.thumb_url(vid), got, headers={"User-Agent": yt.BROWSER_UA}, save=raw, max_bytes=1 << 20)

    def thumb_done(self, raw: str) -> None:
        try: os.unlink(raw)
        except OSError: pass
        self.thumb_busy -= 1
        self.redraw(RD_FAST)
        self.thumb_next()

    def tidy_thumbs(self) -> None:   # (the 200 newest kept)
        d = os.path.join(self.data, "thumbs")
        try: fs = sorted((os.path.join(d, f) for f in os.listdir(d)), key=lambda p: -os.path.getmtime(p))
        except OSError: return
        for p in fs[200:] + [p for p in fs if p.endswith(".raw")]:
            try: os.unlink(p)
            except OSError: pass


app = YouTube()
