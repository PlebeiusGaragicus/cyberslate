"""
Photos — ABVStudio's canvases as albums, their pictures full screen, a thumbs up or down on each, sent back so the
prompts behind liked and disliked pictures can be compared (docs/guide/photos.md; docs/braindump-photos-votes-crafter.md).
Python since 2026-11-29, screen for screen what app_photos.c was (git history has it). The pictures are drawn by
rossini (slate's d.image: decoded, scaled, dithered and kept there); the network is the app's own (net.py, through
app.https: rossini adds the key, which the app never reads), one job at a time.

Albums: tabs Tests (kind=lab), All, and Screenshots once there is one (the power button's, local: never synced or
voted on); the covers, newest first, as a mosaic (justified rows), pictures only. An album: its pictures as a mosaic, a
mark on the voted ones. A picture: the whole screen; ✕; the bar ‹ N/M 👎 👍 Info ›; thirds and swipes turn, the middle
hides the bar; Info: the caption, the details, the prompt (paged), Use as sleep screen. A screenshot has Delete (two
taps) where the votes are.

Files (KAPPS_HOME/photos/): albums.tsv, albums/ID/photos.tsv, grid/PID.jpg (w=600), full/PID.jpg (w=1072),
votes/PID (a vote waiting to be sent), screenshots/shot-….png, tab; net.py's header says them all.
"""
import math
import os
import struct
import time

import kit
import net
import slate
from slate import (BLACK, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, PALE, PG_POP, RD_FAST,
                   RD_FULL, RD_QUIET, RIGHT, SANS, SEMI, SERIF, WHITE, Screen, log)

LOCAL_ALBUM = "screenshots"
EDGE, GAP = 12.0, 8.0
GRID_W = DW - 2 * EDGE
PAGER_Y = DH - 74
MAXPAGES = 400
GRID_Y = HEADER_H + 58
P_GRID_Y = HEADER_H + 50
MAXSHOW, MAXPH = 1000, 2000
HOT_STATUS, HOT_TAB0, HOT_CARD0 = 1, 50, 100


def f32(v): return struct.unpack("f", struct.pack("f", v))[0]   # (the C cells are floats: the same pixels)


def safe_id(s):
    return bool(s) and s[0] != "." and all(c.isascii() and (c.isalnum() or c in "_-.") for c in s)


def unesc(s):
    out, i = [], 0
    while i < len(s):
        if s[i] == "\\" and i + 1 < len(s):
            i += 1
            out.append("\n" if s[i] == "n" else "\t" if s[i] == "t" else s[i])
        else: out.append(s[i])
        i += 1
    return "".join(out)


def field(s): return "" if s == "-" else s
def local_pic(pid): return pid.startswith("shot-")


def read_text(p, limit=None):
    try:
        with open(p, "rb") as f: b = f.read(limit) if limit else f.read()
        return b.decode("utf-8", "replace")
    except OSError:
        return None


class Album:
    def __init__(self): self.id = self.title = self.kind = self.cover = ""; self.count = self.cw = self.ch = 0; self.updated = 0; self.filled = False


class Photo:
    def __init__(self): self.id = self.caption = self.details = self.prompt = ""; self.w = self.h = self.vote = 0; self.created = 0


# ---- the mosaic (2026-11-09, the user: "be smarter about image arrangement so they "fit" better together as they are
# different aspect ratios. More like a puzzle"): justified rows, as Google Photos and Flickr lay them out. Each row's
# pictures share one height, their widths go by their shapes, and together they fill the width exactly. Each page tries
# row heights from a sixth to two fifths of the page and keeps the one that fills the page best (ending the album on
# this page beats all: then the biggest that fits). --------------------------------------------------------------------
def row_of(a, i, n, t):   # a row from I at about height T: (its height, its end)
    s = 0.0
    for j in range(i, n):
        k = j - i + 1
        hw = (GRID_W - (k - 1) * GAP) / (s + a[j])
        if hw <= t:   # full with j: or is it nearer T without it?
            if j > i:
                hp = (GRID_W - (k - 2) * GAP) / s
                if abs(math.log(hp / t)) < abs(math.log(hw / t)): return hp, j
            return hw, j + 1
        s += a[j]
    return t, n   # (the last row, not full: at T, from the left)


def page_at(a, i, n, t, H):   # how many fit from I, and the height used
    y, j = 0.0, i
    while j < n:
        h, e = row_of(a, j, n, t)
        if y + h > H + 0.5 and j > i: break
        y += h + GAP
        j = e
    return j - i, y - GAP


def mosaic(asp, y0, H):
    """The cells [(x, y, w, h, page)] and the pages' first items."""
    n = len(asp)
    a = [min(3.5, max(0.3, v)) for v in asp]
    cells, first = [None] * n, []
    i, pref = 0, H / 4.5
    while i < n and len(first) < MAXPAGES:
        best, bt = -1e9, pref
        for s in range(41):
            t = H / 6 + (H / 2.5 - H / 6) * s / 40
            m, u = page_at(a, i, n, t, H)
            score = 2 + t / H if i + m >= n else u / H - 0.15 * abs(math.log(t / pref))
            if m > 0 and score > best: best, bt = score, t
        pg = len(first)
        first.append(i)
        y = y0
        while i < n:
            h, e = row_of(a, i, n, bt)
            x = EDGE
            if y + h > y0 + H + 0.5 and y > y0: break
            for k in range(i, e):
                w = EDGE + GRID_W - x if (k == e - 1 and e - i > 1 and h < bt + 0.01 and x + a[k] * h > EDGE + GRID_W - 3) else a[k] * h
                cells[k] = (f32(x), f32(y), f32(w), f32(h), pg)
                x += w + GAP
            y += h + GAP
            i = e
    return cells, first or [0]


# ---- the picture marks --------------------------------------------------------------------------------------------
def thumb_icon(d, cx, cy, s, down, g):   # a thumb up (or down): a cuff, a fist, the thumb
    cy += -s * 0.04 if down else s * 0.04
    def rr(x, y, w, h, r): d.round_rect(x, 2 * cy - y - h if down else y, w, h, r, g)
    rr(cx - s * 0.48, cy - s * 0.08, s * 0.2, s * 0.52, s * 0.04)
    rr(cx - s * 0.22, cy - s * 0.1, s * 0.62, s * 0.54, s * 0.12)
    rr(cx - s * 0.16, cy - s * 0.52, s * 0.25, s * 0.5, s * 0.12)


def vote_mark(d, x, y, vote):
    if not vote: return
    d.disc(x, y, 22, WHITE); d.disc(x, y, 19, BLACK)
    thumb_icon(d, x, y, 24, vote < 0, WHITE)


class Lib:
    """What the screens share: the albums, the open album's photos, the sync queue."""
    def __init__(self, app):
        self.app = app
        self.albums, self.shown, self.photos = [], [], []
        self.cur_album, self.tab = "", 0
        self.photos_mtime = 0
        self.busy = False
        self.want_list = self.want_album = False
        self.want_full = self.want_ahead = self.want_thumbs = ""
        self.result, self.result_code = "", ""
        self.listed_at = self.thumbs_failed_at = self.fill_paused_at = -1e12
        self.zero_ids = self.fill_id = self.started_ids = ""
        self.retry_job, self.retry_args, self.retry_at = "", [], 0.0
        self.started_args, self.job = [], ""
        self.page_waits = False
        self.was_online = False
        self.acells, self.afirst = [], [0]
        self.pcells, self.pfirst = [], [0]
        self.apage, self.ppage = 0, 0
        self.view_i, self.want_view = 0, -1

    # paths
    def pdir(self, sub=None): return os.path.join(self.app.data, sub) if sub else self.app.data
    def pic_path(self, sub, pid):
        if local_pic(pid): return os.path.join(self.app.data, LOCAL_ALBUM, pid + ".png")
        return os.path.join(self.app.data, sub, pid + ".jpg")
    def have(self, sub, pid): return os.path.exists(self.pic_path(sub, pid))   # (an empty file: gone on the server)
    def have_real(self, sub, pid):
        try: return os.path.getsize(self.pic_path(sub, pid)) > 0
        except OSError: return False
    def is_local(self): return self.cur_album == LOCAL_ALBUM

    def filled(self, aid, updated, kind):
        b = read_text(os.path.join(self.pdir("albums"), aid, "filled." + kind), 32)
        try: return b is not None and int(b.strip() or "0") == updated
        except ValueError: return False

    def shots_list(self):
        try: names = os.listdir(self.pdir(LOCAL_ALBUM))
        except OSError: return []
        ids = [n[:-4] for n in names if 10 <= len(n) < 48 and n.endswith(".png") and local_pic(n)]
        return sorted(ids, reverse=True)[:2000]

    def albums_load(self):
        self.albums, self.shown = [], []
        b = read_text(self.pdir("albums.tsv"), 256 * 1024) or ""
        shots = self.shots_list()
        if shots:   # the screenshots: first
            a = Album()
            a.id, a.title, a.kind, a.cover = LOCAL_ALBUM, "Screenshots", "local", shots[0]
            a.count, a.cw, a.ch, a.filled = len(shots), self.app.hello.get("fb_w", 1072), self.app.hello.get("fb_h", 1448), True
            self.albums.append(a)
        for l in b.split("\n"):
            if not l: continue
            f = (l.split("\t", 7) + ["-"] * 8)[:8]
            if len(l.split("\t")) < 6 or not safe_id(f[0]): continue
            a = Album()
            a.id, a.title, a.kind, a.cover = f[0], unesc(field(f[1])), field(f[2]), field(f[5])
            if not safe_id(a.cover): a.cover = ""
            a.count, a.updated, a.cw, a.ch = int(f[3] or 0) if f[3].lstrip("-").isdigit() else 0, int(f[4]) if f[4].lstrip("-").isdigit() else 0, \
                int(f[6]) if f[6].isdigit() else 0, int(f[7]) if f[7].isdigit() else 0
            a.filled = self.filled(a.id, a.updated, "grid")
            self.albums.append(a)
        self.shown = [i for i, a in enumerate(self.albums) if a.kind != "local" and (self.tab or a.kind == "lab")]
        self.albums_layout()

    def album_of(self, aid): return next((a for a in self.albums if a.id == aid), None)

    def short_title(self, a):   # "Storytime lab · k1984-f" → "k1984-f" (the tab says it)
        t = a.title or a.id
        for pre in ("Storytime lab · ", "Storytime lab "):
            if t.startswith(pre) and len(t) > len(pre): return t[len(pre):]
        return t

    def cover_aspect(self, a):
        if a.cw > 0 and a.ch > 0: return a.cw / a.ch
        if a.cover and self.have_real("grid", a.cover):
            s = self.app.image_size(self.pic_path("grid", a.cover))
            if s and s[0] > 0 and s[1] > 0: return s[0] / s[1]
        return 1.5

    def albums_layout(self):   # (again when a cover's shape becomes known: the page keeps its first album)
        keep = self.afirst[self.apage] if self.apage < len(self.afirst) else 0
        n = min(len(self.shown), MAXSHOW)
        self.acells, self.afirst = mosaic([self.cover_aspect(self.albums[self.shown[k]]) for k in range(n)], GRID_Y, PAGER_Y - 8 - GRID_Y)
        self.apage = self.acells[keep][4] if 0 <= keep < n else 0

    def tsv_mtime(self):
        try: return int(os.stat(os.path.join(self.pdir("albums"), self.cur_album, "photos.tsv")).st_mtime)
        except OSError: return 0

    def photos_load(self):
        self.photos = []
        self.photos_mtime = self.tsv_mtime()
        if self.is_local():   # the screenshots: the folder, newest first
            for pid in self.shots_list():
                q = Photo()
                q.id, q.caption = pid, "Screenshot"
                q.w, q.h = self.app.hello.get("fb_w", 1072), self.app.hello.get("fb_h", 1448)
                try: q.created = int(time.mktime(time.strptime(pid[5:20], "%Y%m%d-%H%M%S")))
                except ValueError: pass
                self.photos.append(q)
            self.photos_layout()
            return
        b = read_text(os.path.join(self.pdir("albums"), self.cur_album, "photos.tsv"), 1024 * 1024) if self.cur_album else None
        if not b: return
        for l in b.split("\n"):
            if not l: continue
            parts = l.split("\t")
            f = (l.split("\t", 7) + ["-"] * 8)[:8]
            if len(parts) < 6 or not safe_id(f[0]): continue
            q = Photo()
            q.id = f[0]
            num = lambda s: int(s) if s.lstrip("-").isdigit() else 0
            q.w, q.h, q.created, q.vote = num(f[1]), num(f[2]), num(f[3]), num(f[5])
            q.caption, q.details = unesc(field(f[4])), unesc(field(f[6]))
            q.prompt = unesc(f[7]) if f[7] != "-" else ""
            v = self.vote_waiting(q.id)
            if v is not None: q.vote = v
            self.photos.append(q)
        self.photos_layout()

    def vote_waiting(self, pid):
        b = read_text(os.path.join(self.pdir("votes"), pid), 8)
        try: return int(b.strip()) if b else None
        except ValueError: return 0

    def photos_layout(self):
        n = min(len(self.photos), MAXPH)
        self.pcells, self.pfirst = mosaic([p.w / p.h if p.w > 0 and p.h > 0 else 1.5 for p in self.photos[:n]], P_GRID_Y, PAGER_Y - 8 - P_GRID_Y)

    # ---- the network: net.py's jobs, one at a time ----
    def done(self, ok_run, out):
        self.busy = False
        lines = [l for l in (out or "").split("\n") if l]
        last = lines[-1] if lines else ""
        words = last.split()
        w = words[0] if words else ""
        n = int(words[1]) if len(words) > 1 and words[1].isdigit() else 0
        if w != "busy": self.result = w[:23]
        else: self.retry_job, self.retry_args, self.retry_at = self.job, self.started_args, time.monotonic() + 2
        self.result_code = words[1][:15] if w == "server" and len(words) > 1 else ""
        self.app.logm("photos: %s: %s" % (self.job, last))
        ok = w == "ok"
        if ok: self.app.wifi_do("note_online")
        elif w == "net": self.app.wifi_do("check_soon")
        if not ok and w != "busy":   # (not again until something asks: no loop of failures)
            self.want_list = self.want_album = False
            self.want_full = self.want_ahead = self.want_thumbs = ""
            if self.job == "thumbs": self.thumbs_failed_at, self.zero_ids = time.monotonic(), self.started_ids
            self.fill_paused_at = time.monotonic()
        top = self.app.top()
        if self.job == "list":
            self.listed_at = time.monotonic()
            if ok: self.albums_load()
        elif self.job == "album" and ok: self.photos_load()
        elif self.job == "thumbs" and ok: self.albums_layout()   # (covers' shapes now known)
        if self.job == "thumbs" and ok and n == 0: self.zero_ids, self.thumbs_failed_at = self.started_ids, time.monotonic()
        if self.job == "fill":   # the prefetch: that album done (or paused a minute after a failure)
            fa = self.album_of(self.fill_id)
            if not ok: self.fill_paused_at = time.monotonic()
            elif fa: fa.filled = self.filled(fa.id, fa.updated, "grid")
            if ok and fa and not fa.filled and not self.filled(fa.id, fa.updated, "full"): self.fill_paused_at = time.monotonic()
            if ok and n > 0 and self.fill_id == self.cur_album and isinstance(top, AlbumScreen) and self.tsv_mtime() != self.photos_mtime:
                self.photos_load()
        elif self.job == "full" and isinstance(top, View): top.arrived()
        if isinstance(top, (Albums, AlbumScreen)) and (self.job != "fill" or (n > 0 and self.page_waits)):
            self.app.redraw(RD_FAST)   # (a prefetch: only if the page shown was waiting for a picture; e-ink flashes otherwise)
        elif self.job == "fill" and isinstance(top, Albums): top.status_repaint()
        self.kick()

    def start(self, what, args):
        self.job, self.started_args, self.busy = what, args, True
        if not getattr(self, "net", None): self.net = net.Net(self.app)
        self.net.run(args, self.done)

    def kick(self):
        if self.busy or not self.app.wifi()[1]: return
        if self.retry_job:
            if time.monotonic() < self.retry_at: return
            j, a = self.retry_job, self.retry_args
            self.retry_job = ""
            self.start(j, a)
        elif self.want_full:
            a, self.want_full = ["get", "1072", self.want_full], ""
            self.start("full", a)
        elif self.want_album and self.cur_album and not self.is_local():
            self.want_album = False
            self.start("album", ["album", self.cur_album])
        elif self.want_thumbs:
            a, self.started_ids, self.want_thumbs = ["get", "600"] + self.want_thumbs.split(), self.want_thumbs, ""
            self.start("thumbs", a)
        elif self.want_list:
            self.want_list = False
            self.start("list", [])
        elif self.want_ahead:
            a, self.want_ahead = ["get", "1072", self.want_ahead], ""
            self.start("full", a)
        elif time.monotonic() - self.fill_paused_at > 60:   # the prefetch, one album a job: the open album's grid
            # pictures, then its full ones, then every album of the tab, newest first, so nothing waits when it's opened
            c = self.album_of(self.cur_album) if self.cur_album else None
            aid, kind = None, "grid"
            if c and not c.filled: aid = c.id
            elif c and not self.filled(c.id, c.updated, "full"): aid, kind = c.id, "full"
            else:
                for k in self.shown:
                    if not self.albums[k].filled: aid = self.albums[k].id; break
            if not aid: return
            self.fill_id = aid
            self.start("fill", ["fill", aid, kind])

    def ask_list(self): self.want_list = True; self.kick()

    def status_line(self):
        st, online, held = self.app.wifi()
        if st == 0: return self.app.wifi_off_say("Wi-Fi is off")
        if st == 1: return "Waiting for Wi-Fi…"
        if self.busy and self.job != "fill": return "Syncing…"
        r = self.result
        if r == "net": return "Can't reach ABVStudio"
        if r == "auth": return "ABVStudio refused the key"
        if r == "config": return "No API key (llm.env, over SSH)"   # (rossini found none of the keys the app may use)
        if r == "server": return "ABVStudio has no Photos yet" if self.result_code == "404" else "ABVStudio error %s" % self.result_code
        return ""

    def ask_ids(self, cells, first, page, ids_of):   # this page's and the next's pictures not here yet
        ids = []
        n = len(cells)
        k = first[page] if page < len(first) else 0
        while k < n and cells[k][4] <= page + 1:
            c = ids_of(k)
            if c and not self.have("grid", c) and c not in ids and len(" ".join(ids + [c])) + 2 <= 600: ids.append(c)
            k += 1
        s = " ".join(ids)
        if s and s == self.zero_ids and time.monotonic() - self.thumbs_failed_at < 60: return   # (they didn't come: a minute)
        if s and s != self.want_thumbs: self.want_thumbs = s; self.kick()

    def cell_ops(self, d, cells, first, page, ids_of, missing_of, mark=None):
        """A page's pictures (decoded by rossini as they're drawn), each with its MARK(k, cell) over it."""
        n = len(cells)
        k = first[page] if page < len(first) else 0
        while k < n and cells[k][4] == page:
            x, y, w, h, _ = cells[k]
            pid = ids_of(k)
            path = self.pic_path("grid", pid) if pid and self.have_real("grid", pid) else ""
            d.image(path, x, y, w, h, 0, missing_of(k))
            if mark: mark(k, cells[k])
            d.hot_plain(HOT_CARD0 + k, x - GAP / 2, y - GAP / 2, w + GAP, h + GAP)   # (no invert over a picture: it ghosts)
            k += 1

    def preload_page(self, cells, first, page, ids_of):
        if page >= len(first): return
        items, k = [], first[page]
        while k < len(cells) and cells[k][4] == page:
            pid = ids_of(k)
            if pid and self.have_real("grid", pid): items.append((self.pic_path("grid", pid),) + tuple(cells[k][:4]))
            k += 1
        self.app.preload(items)


# ---- the albums: tabs, the covers' mosaic ----------------------------------------------------------------------------
class Albums(Screen):
    name, ticks = "photos", True

    def enter(self):
        L = self.app.L
        os.makedirs(L.pdir(), exist_ok=True)
        L.tab = 1 if (read_text(L.pdir("tab"), 8) or "").startswith("1") else 0
        L.apage = 0
        L.albums_load()
        L.was_online = self.app.wifi()[1]
        L.ask_list()
        self.status_x = 0

    def resume(self): self.app.L.albums_load()   # (a screenshot deleted meanwhile: its tab with them)

    def have_shots(self): return bool(self.app.L.albums) and self.app.L.albums[0].kind == "local"

    def status_text(self):
        L = self.app.L
        st = L.status_line()
        nf = sum(1 for k in L.shown if L.albums[k].filled)
        if not st and L.albums and nf < len(L.shown) and self.app.wifi()[1]: st = "Saving albums %d/%d" % (nf, len(L.shown))
        elif not st and L.albums: st = "%d album%s" % (len(L.shown), "" if len(L.shown) == 1 else "s")
        return self.app.fit_text(st, SANS, 9, DW - MARGIN - self.status_x - 4)

    def status_repaint(self):   # the prefetch's progress, without refreshing the page (e-ink would flash)
        if self.status_x <= 0: return
        self.app.redraw(RD_QUIET)
        self.app.update(self.status_x, HEADER_H + 4, DW - MARGIN - self.status_x, 44, "GL16", False)

    def draw(self, d):
        L = self.app.L
        d.clear(WHITE)
        d.header("Photos")
        tabs = ["Tests", "All", "Screenshots"][:3 if self.have_shots() else 2]
        self.status_x = tx = d.text_tabs(HOT_TAB0, tabs, L.tab)
        d.text_box(SANS, 9, tx, HEADER_H + 8, DW - MARGIN - tx, 40, RIGHT, DARK, self.status_text())
        d.hot_plain(HOT_STATUS, tx, HEADER_H, DW - MARGIN - tx, 52)
        if not L.shown:
            d.text_wrap(SANS, 12, MARGIN, GRID_Y + 60, DW - 2 * MARGIN, 8, 0, LEFT, DARK,
                        "No albums yet.\n\nThe pictures made on ABVStudio show here, a canvas an album, once the Kindle has synced with it."
                        if not L.albums else "No picture tests yet.\n\nThe Storytime lab's tests show here. Every canvas is under All.")
            return
        L.apage = min(L.apage, len(L.afirst) - 1)
        cover = lambda k: L.albums[L.shown[k]].cover
        L.page_waits = False
        k = L.afirst[L.apage]
        while k < len(L.acells) and L.acells[k][4] == L.apage:
            a = L.albums[L.shown[k]]
            if a.cover and not L.have("grid", a.cover): L.page_waits = True
            k += 1
        L.cell_ops(d, L.acells, L.afirst, L.apage, cover,
                   lambda k: "…" if cover(k) and not L.have("grid", cover(k)) else L.short_title(L.albums[L.shown[k]]))
        if len(L.afirst) > 1: d.pager(PAGER_Y, L.apage, len(L.afirst))

    def event(self, e):
        L = self.app.L
        if e.type == "tap" and e.hot == HOT_BACK: self.app.pop(); return
        p = slate.pager_event(e, L.apage, len(L.afirst), PG_POP)
        if p is not None:
            if p < 0: self.app.pop()
            elif p != L.apage: L.apage = p; self.app.redraw(RD_FAST)
            return
        if e.type != "tap": return
        if e.hot == HOT_STATUS: L.ask_list(); self.app.redraw(RD_FAST); return
        if e.hot == HOT_TAB0 + 2 and self.have_shots():   # Screenshots: the album itself
            L.cur_album = LOCAL_ALBUM
            self.app.push(AlbumScreen)
            return
        if HOT_TAB0 <= e.hot < HOT_TAB0 + 2 and e.hot - HOT_TAB0 != L.tab:
            L.tab, L.apage = e.hot - HOT_TAB0, 0
            try:
                with open(L.pdir("tab"), "w") as f: f.write("1" if L.tab else "0")
            except OSError: pass
            L.albums_load()
            self.app.redraw(RD_FULL)
            return
        if HOT_CARD0 <= e.hot < HOT_CARD0 + len(L.shown):
            L.cur_album = L.albums[L.shown[e.hot - HOT_CARD0]].id
            self.app.push(AlbumScreen)

    def tick(self):
        L = self.app.L
        if self.app.top() is self: L.ask_ids(L.acells, L.afirst, L.apage, lambda k: L.albums[L.shown[k]].cover)
        if L.shown: L.preload_page(L.acells, L.afirst, L.apage + 1, lambda k: L.albums[L.shown[k]].cover)
        on = self.app.wifi()[1]
        if on and (not L.was_online or time.monotonic() - L.listed_at > 600): L.ask_list()   # (on Wi-Fi, then every 10 min)
        else: L.kick()
        if on != L.was_online: self.app.redraw(RD_FAST)
        L.was_online = on


# ---- an album: its pictures --------------------------------------------------------------------------------------------
class AlbumScreen(Screen):
    name, ticks = "photos-album", True

    def enter(self):
        L = self.app.L
        L.ppage = 0
        L.photos_load()
        L.want_album = True
        L.kick()   # (the sync fetches it only when its "updated" moved)
        self.app.logm("photos: album %s (%d here)" % (L.cur_album, len(L.photos)))
        if 0 <= L.want_view < len(L.photos):
            L.view_i = L.want_view
            L.ppage = L.pcells[L.want_view][4] if L.want_view < len(L.pcells) else 0
        L.want_view = -1

    def resume(self):   # back from the viewer: its page, votes as they are now
        L = self.app.L
        L.ppage = L.pcells[L.view_i][4] if 0 <= L.view_i < len(L.pcells) else 0

    def leave(self):
        L = self.app.L
        L.photos, L.cur_album, L.want_thumbs = [], "", ""

    def draw(self, d):
        L, a = self.app.L, self.app
        al = L.album_of(L.cur_album)
        d.clear(WHITE)
        d.header(a.fit_text(L.short_title(al) if al else "Album", SEMI, 14, DW - 2 * MARGIN - 120))
        st = "" if L.is_local() else L.status_line()   # (the screenshots: nothing of ABVStudio's)
        up = sum(1 for p in L.photos if p.vote > 0)
        down = sum(1 for p in L.photos if p.vote < 0)
        n = len(L.photos)
        line = st if st and not n else "%d picture%s%s" % (n, "" if n == 1 else "s", " · " if up or down else "")
        d.text_box(SANS, 9, MARGIN, HEADER_H + 4, DW - 2 * MARGIN, 40, LEFT, DARK, line)
        if not (st and not n) and (up or down):   # " · 👍 3  👎 1"
            x, cy = MARGIN + a.text_w(SANS, 9, line) + 8, HEADER_H + 24
            for k, v in ((0, up), (1, down)):
                if not v: continue
                thumb_icon(d, x + 12, cy, 22, k, DARK)
                x = d.text(SANS, 9, x + 28, HEADER_H + 10, DARK, str(v)) + 18
        if not n: L.page_waits = True; return
        L.ppage = min(L.ppage, len(L.pfirst) - 1)
        pid = lambda k: L.photos[k].id
        L.page_waits = False
        k = L.pfirst[L.ppage]
        while k < len(L.pcells) and L.pcells[k][4] == L.ppage:
            if not L.have("grid", pid(k)): L.page_waits = True
            k += 1
        L.cell_ops(d, L.pcells, L.pfirst, L.ppage, pid, lambda k: "missing" if L.have("grid", pid(k)) else "…",
                   lambda k, c: vote_mark(d, f32(f32(c[0] + c[2]) - 22), f32(c[1] + 22), L.photos[k].vote))   # (float sums, as C's)
        if len(L.pfirst) > 1: d.pager(PAGER_Y, L.ppage, len(L.pfirst))

    def event(self, e):
        L = self.app.L
        if e.type == "tap" and e.hot == HOT_BACK: self.app.pop(); return
        p = slate.pager_event(e, L.ppage, len(L.pfirst), PG_POP)
        if p is not None:
            if p < 0: self.app.pop()
            elif p != L.ppage: L.ppage = p; self.app.redraw(RD_FAST)
            return
        if e.type == "tap" and HOT_CARD0 <= e.hot < HOT_CARD0 + min(len(L.photos), MAXPH):
            L.view_i = e.hot - HOT_CARD0
            self.app.push(View)

    def tick(self):
        L = self.app.L
        L.ask_ids(L.pcells, L.pfirst, L.ppage, lambda k: L.photos[k].id)
        L.kick()
        L.preload_page(L.pcells, L.pfirst, L.ppage + 1, lambda k: L.photos[k].id)


# ---- a picture: the whole screen, the bar at the foot --------------------------------------------------------------------
HOT_V_PREV, HOT_V_NEXT, HOT_V_INFO, HOT_V_UP, HOT_V_DOWN, HOT_V_CLOSE, HOT_V_SLEEP, HOT_V_DEL = range(1, 9)
SLEEP_ROW = 84.0


class View(Screen):
    name, ticks = "photos-view", True

    def enter(self):
        L = self.app.L
        self.chrome, self.info_on = True, False
        self.info_page = self.info_pages = 0
        self.card_y0 = self.card_y1 = 0.0
        if 0 <= L.view_i < len(L.photos): self.app.logm("photos: view %s (%d/%d)" % (L.photos[L.view_i].id, L.view_i + 1, len(L.photos)))
        self.load()

    def leave(self): L = self.app.L; L.want_full = L.want_ahead = ""
    def tick(self): self.app.L.kick()

    def load(self):   # the picture: the full one, else the thumbnail enlarged until it comes (vsoft)
        L = self.app.L
        self.path, self.vsoft = "", False
        if not 0 <= L.view_i < len(L.photos): return
        pid = L.photos[L.view_i].id
        if L.have_real("full", pid): self.path = L.pic_path("full", pid)
        elif L.have_real("grid", pid): self.path, self.vsoft = L.pic_path("grid", pid), True
        if not L.have("full", pid): L.want_full = pid
        if L.view_i + 1 < len(L.photos) and not L.have("full", L.photos[L.view_i + 1].id): L.want_ahead = L.photos[L.view_i + 1].id
        L.kick()

    def arrived(self):   # a full picture came: the one shown, if it was waiting for it
        L = self.app.L
        if not 0 <= L.view_i < len(L.photos) or not (self.vsoft or not self.path) or not L.have("full", L.photos[L.view_i].id): return
        self.load()
        self.app.redraw(RD_FULL)

    def bar_button(self, d, id, x, y, w, h, label, on):   # white on the picture
        d.round_rect(x, y, w, h, h / 2, BLACK if on else WHITE)
        d.round_frame(x, y, w, h, h / 2, 2.5, BLACK)
        if label: d.text_box(SEMI, 12, x, y, w, h, CENTRE, WHITE if on else BLACK, label)
        d.hot(id, x, y, w, h, h / 2)

    def sleep_chosen(self, pid):
        b = read_text(os.path.join(self.app.data, "sleep-photo.id"), 64)
        return b is not None and b.split("\n")[0].strip("\r") == pid and self.app.screensaver_mode() == "photo"

    def sleep_choose(self, q):   # a copy (photos/full keeps only the newest), then Screensaver's Photo
        L = self.app.L
        src = L.pic_path("full", q.id)
        try:
            with open(os.path.join(self.app.data, "sleep-photo.id"), "w") as f: f.write(q.id)
        except OSError as err:
            self.app.logm("photos: %s not kept as the sleep screen's (%s)" % (q.id, err))
            return
        self.app.set_screensaver("photo", picture=src)   # (rossini copies it: the sleep screen's picture is the system's file)
        self.app.logm("photos: %s is the sleep screen" % q.id)

    def from_line(self, f, pt, w, s, n):   # where line N+1 of S starts
        if n <= 0: return 0
        starts = [i for i in range(len(s)) if s[i] not in " \n" and (i == 0 or s[i - 1] in " \n")][:2048]
        lo, hi = 0, len(starts)
        while lo < hi:
            m = (lo + hi) // 2
            e = starts[m]
            while e < len(s) and s[e] not in " \n": e += 1
            if self.app.text_lines(f, pt, w, s[:e]) > n: hi = m
            else: lo = m + 1
        return starts[lo] if lo < len(starts) else len(s)

    def info_card(self, d):
        a, L = self.app, self.app.L
        q = L.photos[L.view_i]
        x, w = MARGIN, DW - 2 * MARGIN
        iw, bottom, top_min = w - 56, DH - 124, HEADER_H + 20
        head = q.caption or "(no caption)"
        dd = time.strftime("%b %e", time.localtime(q.created)).replace("  ", " ") if q.created > 0 else ""
        meta = "%s%s%s" % (q.details, " · " if dd else "", dd) if q.details else "%s%s%d×%d" % (dd, " · " if dd else "", q.w, q.h)
        pr = q.prompt or ""
        hh = min(a.text_lines(SEMI, 12, iw, head) * a.line_h(SEMI, 12), 3 * a.line_h(SEMI, 12))
        mh = a.text_lines(SANS, 9, iw, meta) * a.line_h(SANS, 9) + 10
        room = bottom - top_min - 56 - hh - mh - 30 - SLEEP_ROW
        total = a.text_lines(SERIF, 10, iw, pr) if pr else 0
        maxp = max(1, int(room / a.line_h(SERIF, 10)))
        self.info_pages = (total + maxp - 1) // maxp if total > maxp else 1
        if self.info_page >= self.info_pages: self.info_page = 0
        pl = min(total, maxp)
        if self.info_pages > 1:   # (this page's lines alone: no "…" at its foot)
            i0, i1 = self.from_line(SERIF, 10, iw, pr, self.info_page * maxp), self.from_line(SERIF, 10, iw, pr, (self.info_page + 1) * maxp)
            pr = pr[i0:i1]
        ph = pl * a.line_h(SERIF, 10) + 26 if pl > 0 else 0
        h = 28 + hh + mh + ph + 28 + SLEEP_ROW
        y = bottom - h
        d.round_rect(x, y, w, h, 20, WHITE)
        d.round_frame(x, y, w, h, 20, 3, BLACK)
        ty = d.text_wrap(SEMI, 12, x + 28, y + 28, iw, 3, 0, LEFT, BLACK, head)
        ty = d.text_wrap(SANS, 9, x + 28, ty + 6, iw, 0, 0, LEFT, DARK, meta) + 4
        if pl > 0:
            lab = "PROMPT  %d / %d  · tap for more" % (self.info_page + 1, self.info_pages) if self.info_pages > 1 else "PROMPT"
            d.text(SANS, 8, x + 28, ty + 4, GRAY, lab)
            d.text_wrap(SERIF, 10, x + 28, ty + 26, iw, pl, 0, LEFT, BLACK, pr)
        sy = y + h - 28 - 64   # the sleep screen (2026-11-11: Screensaver's Photo card): this picture, once its full size is here
        chosen, ready = self.sleep_chosen(q.id), L.have_real("full", q.id)
        if chosen: d.round_rect(x + 28, sy, iw, 64, 32, BLACK)
        else: d.round_frame(x + 28, sy, iw, 64, 32, 2.5, BLACK if ready else LIGHT)
        d.text_box(SEMI, 11, x + 28, sy, iw, 64, CENTRE, WHITE if chosen else BLACK if ready else GRAY,
                   "✓ The sleep screen" if chosen else "Use as sleep screen" if ready else "Use as sleep screen (loading…)")
        if ready and not chosen: d.hot(HOT_V_SLEEP, x + 28, sy, iw, 64, 32)
        self.card_y0, self.card_y1 = y, sy - 8

    def draw(self, d):
        a, L = self.app, self.app.L
        d.clear(WHITE)
        if not 0 <= L.view_i < len(L.photos): d.header("Photos"); return
        q = L.photos[L.view_i]
        if self.path: d.image(self.path, 0, 0, DW, DH, 1, None)
        else:
            st, online, held = a.wifi()
            d.text_box(SANS, 12, MARGIN, DH / 2 - 25, DW - 2 * MARGIN, 50, CENTRE, DARK,
                       "This picture is missing on ABVStudio." if L.have("full", q.id) else "Loading…" if online
                       else a.wifi_off_say("") if held else "Not here yet: Wi-Fi is off.")
        if not self.chrome and not self.info_on: return
        d.disc(56, 56, 36, WHITE); d.round_frame(20, 20, 72, 72, 36, 2.5, BLACK)   # ✕
        d.line(44, 44, 68, 68, 5, BLACK); d.line(68, 44, 44, 68, 5, BLACK)
        d.hot(HOT_V_CLOSE, 12, 12, 88, 88, 44)
        if self.vsoft:   # (the thumbnail, enlarged: the picture is on its way)
            lw = a.text_w(SANS, 9, "Loading the full picture…") + 36
            d.round_rect(DW - MARGIN - lw, 32, lw, 48, 24, WHITE); d.round_frame(DW - MARGIN - lw, 32, lw, 48, 24, 1.5, GRAY)
            d.text_box(SANS, 9, DW - MARGIN - lw, 32, lw, 48, CENTRE, DARK, "Loading the full picture…")
        by, bh, vw, iw = DH - 104, 76, 92, 132   # ‹  N / M  👎  👍  Info  ›
        self.bar_button(d, HOT_V_PREV, MARGIN, by, 92, bh, None, False)
        self.bar_button(d, HOT_V_NEXT, DW - MARGIN - 92, by, 92, bh, None, False)
        for k in range(2):
            cx, cy, dx = (DW - MARGIN - 46 if k else MARGIN + 46), by + bh / 2, (7 if k else -7)
            g = BLACK if (L.view_i < len(L.photos) - 1 if k else L.view_i > 0) else LIGHT
            d.line(cx - dx, cy - 15, cx + dx, cy, 5, g); d.line(cx + dx, cy, cx - dx, cy + 15, 5, g)
        n = "%d / %d" % (L.view_i + 1, len(L.photos))
        nw = a.text_w(SEMI, 10, n) + 28
        gap = 12
        x = (DW - (nw + 2 * vw + iw + 3 * gap)) / 2
        d.round_rect(x, by + 10, nw, bh - 20, (bh - 20) / 2, WHITE); d.round_frame(x, by + 10, nw, bh - 20, (bh - 20) / 2, 1.5, GRAY)
        d.text_box(SEMI, 10, x, by + 10, nw, bh - 20, CENTRE, BLACK, n)
        x += nw + gap
        if not local_pic(q.id):   # (a screenshot: no votes)
            self.bar_button(d, HOT_V_DOWN, x, by, vw, bh, None, q.vote < 0); thumb_icon(d, x + vw / 2, by + bh / 2, 40, 1, WHITE if q.vote < 0 else BLACK)
            x += vw + gap
            self.bar_button(d, HOT_V_UP, x, by, vw, bh, None, q.vote > 0); thumb_icon(d, x + vw / 2, by + bh / 2, 40, 0, WHITE if q.vote > 0 else BLACK)
            x += vw + gap
        else:   # (a screenshot: Delete in the votes' place)
            self.bar_button(d, HOT_V_DEL, x, by, 2 * vw + gap, bh, "Delete", False)
            x += 2 * vw + 2 * gap
        self.bar_button(d, HOT_V_INFO, x, by, iw, bh, "Hide" if self.info_on else "Info", False)
        if self.info_on: self.info_card(d)

    def turn(self, dv):
        L = self.app.L
        if not 0 <= L.view_i + dv < len(L.photos): return
        L.view_i += dv
        self.info_page = 0
        self.load()
        self.app.redraw(RD_FULL)

    def vote(self, v):   # tapped again: cleared
        L = self.app.L
        q = L.photos[L.view_i]
        q.vote = 0 if q.vote == v else v
        try:
            os.makedirs(L.pdir("votes"), exist_ok=True)
            with open(os.path.join(L.pdir("votes"), q.id), "w") as f: f.write(str(q.vote))
        except OSError as err: log("vote not saved:", err)
        self.app.logm("photos: vote %s %d" % (q.id, q.vote))
        L.want_list = True
        L.kick()   # (the sync sends it)
        self.app.redraw(RD_FAST)

    def _do_delete(self):
        L = self.app.L
        q = L.photos[L.view_i] if 0 <= L.view_i < len(L.photos) else None
        if not q or not local_pic(q.id): return
        try: os.unlink(L.pic_path("full", q.id))
        except OSError: self.app.logm("photos: %s not deleted" % q.id); self.app.redraw(RD_FAST); return
        self.app.logm("photos: screenshot %s deleted" % q.id)
        L.photos_load()
        if not L.photos: self.app.pop(); return   # (the last one: back to the album, empty)
        L.view_i = min(L.view_i, len(L.photos) - 1)
        self.load()
        self.app.redraw(RD_FULL)

    def event(self, e):
        L = self.app.L
        if e.type == "swipe":
            if e.dir in ("l", "u"): self.turn(1)
            elif e.dir == "r" and L.view_i == 0: pass   # (the first: nothing; ‹ goes back, #183)
            else: self.turn(-1)
            return
        if e.type == "key": self.turn(-1 if e.key == "pageup" else 1); return
        if e.type != "tap": return
        q = L.photos[L.view_i] if 0 <= L.view_i < len(L.photos) else None
        if e.hot == HOT_V_DEL and q and local_pic(q.id):
            kit.Confirm.ask(self.app, e, "Delete this screenshot?", "The image file is removed from the Kindle.", self._do_delete)
            return
        if self.info_on and e.hot == HOT_V_SLEEP: self.sleep_choose(q); self.app.redraw(RD_FAST); return
        if self.info_on and e.hot not in (HOT_V_PREV, HOT_V_NEXT, HOT_V_UP, HOT_V_DOWN):
            if self.info_pages > 1 and self.card_y0 <= e.y <= self.card_y1 and e.hot != HOT_V_INFO:   # the prompt's next page
                self.info_page = (self.info_page + 1) % self.info_pages
                self.app.redraw(RD_FAST)
                return
            self.info_on = False
            self.app.redraw(RD_FULL)   # (any other tap closes it)
            return
        if e.hot in (HOT_V_CLOSE, HOT_BACK): self.app.pop(); return
        if e.hot == HOT_V_PREV: self.turn(-1); return
        if e.hot == HOT_V_NEXT: self.turn(1); return
        if e.hot == HOT_V_UP and q and not local_pic(q.id): self.vote(1); return
        if e.hot == HOT_V_DOWN and q and not local_pic(q.id): self.vote(-1); return
        if e.hot == HOT_V_INFO: self.info_on, self.info_page = True, 0; self.app.redraw(RD_FAST); return
        if e.x < DW / 3: self.turn(-1)
        elif e.x > DW * 2 / 3: self.turn(1)
        else: self.chrome = not self.chrome; self.app.redraw(RD_FULL)


class PhotosApp(slate.App):
    def __init__(self):
        slate.App.__init__(self, "photos", Albums)
        self.L = Lib(self)


app = PhotosApp()


def goto_album(a, aid, n=None):   # deep link photos:album:ID[:N]: that album, and its picture N (1-based)
    a.L.cur_album = aid
    a.L.want_view = int(n) - 1 if n and n.isdigit() else -1
    a.push(AlbumScreen)
    if n and n.isdigit() and int(n) > 0: a.push(View)
