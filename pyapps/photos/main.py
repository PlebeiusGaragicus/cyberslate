"""
Images (app id: photos) — First-class AI image studio & gallery for the CyberSlate,
backed natively by ABVStudio's canvases, GPU queue, Qwen4 MoE prompt compiler, and mflux engines.

Tabs on Home (ImagesHome):
  - Studio:    Quick-start templates (Freeform, Character Sheet, Location, Prop, Compose Scene,
               Portrait) + live & recent batches with progress and 1-tap resume.
  - Favorites: Fast cross-canvas browser over ALL images with Starred / Liked / All scope,
               Asset Kind (Character / Scene / Prop), Tag chips, and Search.
  - Gallery:   Every ABVStudio canvas as an album (All / Tests / Screenshots), justified mosaic,
               offline caching, and per-album Starred / Liked filter.
  - Screenshots (when present): local power-button screenshots, with popup confirm Delete.

Full-screen View:
  - Bottom bar: ‹  N/M  ★  👎  👍  Refine  Info  ›  (screenshots: Delete in place of ★/votes)
  - Refine sheet: Finish 6-step Draft -> 40-step Full (plain or TeaCache 1.4x), Upscale 2x
    (SeedVR2), Edit/Refine with Voice, Compose Scene with This, Tag & Save as Asset.
  - Info card: caption, details, Color Palette (from full-color master), tags, tappable
    Lineage (parents & children), paged prompt, Use as sleep screen.
"""
import json
import math
import os
import struct
import time

import kit
import net
import slate
from slate import (BLACK, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, PALE, PG_POP, RD_FAST,
                   RD_FLASH, RD_FULL, RD_QUIET, RIGHT, SANS, SEMI, SERIF, WHITE, Screen, log)
import studio_ui
from studio_ui import (BatchScreen, CreateDraft, CreateScreen, DEFAULT_STYLES, DEFAULT_TEMPLATES, HOT_RIGHT,
                       PromptEditScreen, TagAssetScreen, draw_star, fmt_eta, pill, star_badge)

LOCAL_ALBUM = "screenshots"
EDGE, GAP = 12.0, 8.0
GRID_W = DW - 2 * EDGE
PAGER_Y = DH - 74
MAXPAGES = 400
GRID_Y = HEADER_H + 58
P_GRID_Y = HEADER_H + 92
MAXSHOW, MAXPH = 1000, 2000
HOT_STATUS, HOT_TAB0, HOT_CARD0 = 1, 50, 100


def f32(v): return struct.unpack("f", struct.pack("f", v))[0]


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
    def __init__(self):
        self.id = self.title = self.kind = self.cover = ""
        self.count = self.cw = self.ch = 0
        self.updated = 0
        self.filled = False


class Photo:
    def __init__(self):
        self.id = self.caption = self.details = self.prompt = ""
        self.w = self.h = self.vote = 0
        self.created = 0
        self.starred = False
        self.tags = []
        self.asset_kind = ""
        self.asset_name = ""
        self.is_preview = False
        self.label = ""


# ---- justified mosaic layout -----------------------------------------------------------------------------------------
def row_of(a, i, n, t):
    s = 0.0
    for j in range(i, n):
        k = j - i + 1
        hw = (GRID_W - (k - 1) * GAP) / (s + a[j])
        if hw <= t:
            if j > i:
                hp = (GRID_W - (k - 2) * GAP) / s
                if abs(math.log(hp / t)) < abs(math.log(hw / t)): return hp, j
            return hw, j + 1
        s += a[j]
    return t, n


def page_at(a, i, n, t, H):
    y, j = 0.0, i
    while j < n:
        h, e = row_of(a, j, n, t)
        if y + h > H + 0.5 and j > i: break
        y += h + GAP
        j = e
    return j - i, y - GAP


def mosaic(asp, y0, H):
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


def thumb_icon(d, cx, cy, s, down, g):
    cy += -s * 0.04 if down else s * 0.04
    def rr(x, y, w, h, r): d.round_rect(x, 2 * cy - y - h if down else y, w, h, r, g)
    rr(cx - s * 0.48, cy - s * 0.08, s * 0.2, s * 0.52, s * 0.04)
    rr(cx - s * 0.22, cy - s * 0.1, s * 0.62, s * 0.54, s * 0.12)
    rr(cx - s * 0.16, cy - s * 0.52, s * 0.25, s * 0.5, s * 0.12)


def vote_mark(d, x, y, vote):
    if not vote: return
    d.disc(x, y, 20, WHITE); d.disc(x, y, 17, BLACK)
    thumb_icon(d, x, y, 22, vote < 0, WHITE)


class Lib:
    """Shared state: albums, open album/list photos, studio capabilities/batches/favorites, sync queue."""
    def __init__(self, app):
        self.app = app
        self.albums, self.shown, self.photos = [], [], []
        self.cur_album = ""
        self.home_tab = 0       # 0=Studio, 1=Favorites, 2=Gallery
        self.gallery_sub = 0    # 0=All, 1=Tests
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
        self.net = None
        # Studio state (cached from /studio/capabilities, /studio/batches, /studio/assets)
        self.caps = {}
        self.batches = []
        self.fav_items = []
        self.fav_tags = []
        self.star_map = {}   # tid -> bool (hydrated from studio/assets & local actions)
        self.studio_loaded_at = -1e12
        self.studio_busy = False

    def ensure_net(self):
        if self.net is None: self.net = net.Net(self.app)
        return self.net

    def pdir(self, sub=None): return os.path.join(self.app.data, sub) if sub else self.app.data
    def pic_path(self, sub, pid):
        if local_pic(pid): return os.path.join(self.app.data, LOCAL_ALBUM, pid + ".png")
        return os.path.join(self.app.data, sub, pid + ".jpg")
    def have(self, sub, pid): return os.path.exists(self.pic_path(sub, pid))
    def have_real(self, sub, pid):
        try: return os.path.getsize(self.pic_path(sub, pid)) > 0
        except OSError: return False
    def is_local(self): return self.cur_album == LOCAL_ALBUM

    def studio_styles(self):
        return (self.caps.get("styles") or DEFAULT_STYLES)

    def studio_templates(self):
        return (self.caps.get("templates") or DEFAULT_TEMPLATES)

    def studio_tags(self):
        return self.fav_tags or self.caps.get("tags") or []

    def load_studio_cache(self):
        n = self.ensure_net()
        self.caps = n.load_json("studio/capabilities.json", {}) or {}
        b = n.load_json("studio/batches.json", {}) or {}
        self.batches = b.get("batches") or []
        a = n.load_json("studio/assets-starred.json", {}) or n.load_json("studio/assets-all.json", {}) or {}
        self.fav_items = a.get("items") or []
        self.fav_tags = a.get("tags") or []
        for it in self.fav_items:
            if it.get("starred"): self.star_map[it["id"]] = True

    def refresh_studio(self, on_done=None):
        if not self.app.wifi()[1] or self.studio_busy:
            if on_done: on_done()
            return
        self.studio_busy = True
        self.studio_loaded_at = time.monotonic()
        n = self.ensure_net()
        pending = {"n": 2}

        def finish_one():
            pending["n"] -= 1
            if pending["n"] <= 0:
                self.studio_busy = False
                if on_done: on_done()
                elif isinstance(self.app.top(), ImagesHome):
                    self.app.redraw(RD_FAST)

        def got_caps(ok, data, err):
            if ok and isinstance(data, dict):
                self.caps = data
            finish_one()

        def got_batches(ok, data, err):
            if ok and isinstance(data, dict):
                self.batches = data.get("batches") or []
            finish_one()

        n.studio_caps(got_caps)
        n.studio_batches(got_batches)

    def remember_batch(self, b):
        if not isinstance(b, dict) or not b.get("id"): return
        summary = {k: v for k, v in b.items() if k != "slots"}
        self.batches = [summary] + [x for x in self.batches if x.get("id") != summary["id"]]
        self.ensure_net()._save_json("studio/batches.json", {"batches": self.batches[:30]})

    def star_waiting(self, pid):
        b = read_text(os.path.join(self.pdir("stars"), pid), 8)
        if b is None: return None
        return b.strip() == "1"

    def is_starred(self, pid, default=False):
        w = self.star_waiting(pid)
        if w is not None: return w
        return self.star_map.get(pid, default)

    def set_starred(self, pid, val):
        self.star_map[pid] = bool(val)
        for p in self.photos:
            if p.id == pid: p.starred = bool(val)
        for it in self.fav_items:
            if it["id"] == pid: it["starred"] = bool(val)
        try:
            os.makedirs(self.pdir("stars"), exist_ok=True)
            with open(os.path.join(self.pdir("stars"), pid), "w") as f: f.write("1" if val else "0")
        except OSError as err:
            log("star not saved:", err)
        if self.app.wifi()[1]:
            def sent(ok, data, err):
                if ok:
                    try:
                        p = os.path.join(self.pdir("stars"), pid)
                        if os.path.exists(p) and open(p).read().strip() == ("1" if val else "0"):
                            os.unlink(p)
                    except OSError: pass
            self.ensure_net().studio_star(pid, val, sent)
        else:
            self.want_list = True
            self.kick()

    def apply_local_meta(self, tid, data):
        if not isinstance(data, dict): return
        if "starred" in data: self.star_map[tid] = bool(data["starred"])
        for p in self.photos:
            if p.id == tid:
                if "starred" in data: p.starred = bool(data["starred"])
                if "tags" in data: p.tags = list(data["tags"])
                if "asset_kind" in data: p.asset_kind = data["asset_kind"]
                if "asset_name" in data: p.asset_name = data["asset_name"]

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
        if shots:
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
            a.count = int(f[3] or 0) if f[3].lstrip("-").isdigit() else 0
            a.updated = int(f[4]) if f[4].lstrip("-").isdigit() else 0
            a.cw = int(f[6]) if f[6].isdigit() else 0
            a.ch = int(f[7]) if f[7].isdigit() else 0
            a.filled = self.filled(a.id, a.updated, "grid")
            self.albums.append(a)
        # gallery_sub: 0 = All canvases, 1 = Tests (kind=lab)
        self.shown = [i for i, a in enumerate(self.albums) if a.kind != "local" and (self.gallery_sub == 0 or a.kind == "lab")]
        self.albums_layout()

    def album_of(self, aid): return next((a for a in self.albums if a.id == aid), None)

    def short_title(self, a):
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

    def albums_layout(self):
        keep = self.afirst[self.apage] if self.apage < len(self.afirst) else 0
        n = min(len(self.shown), MAXSHOW)
        y0 = HEADER_H + 104
        self.acells, self.afirst = mosaic([self.cover_aspect(self.albums[self.shown[k]]) for k in range(n)], y0, PAGER_Y - 8 - y0)
        self.apage = self.acells[keep][4] if 0 <= keep < n else 0

    def tsv_mtime(self):
        try: return int(os.stat(os.path.join(self.pdir("albums"), self.cur_album, "photos.tsv")).st_mtime)
        except OSError: return 0

    def photos_load(self):
        self.photos = []
        self.photos_mtime = self.tsv_mtime()
        if self.is_local():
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
            q.starred = self.is_starred(q.id, False)
            self.photos.append(q)
        self.photos_layout()

    def vote_waiting(self, pid):
        b = read_text(os.path.join(self.pdir("votes"), pid), 8)
        try: return int(b.strip()) if b else None
        except ValueError: return 0

    def photos_layout(self, items=None):
        lst = items if items is not None else self.photos
        n = min(len(lst), MAXPH)
        y0 = HEADER_H + 50 if self.is_local() else P_GRID_Y
        self.pcells, self.pfirst = mosaic([p.w / p.h if p.w > 0 and p.h > 0 else 1.5 for p in lst[:n]], y0, PAGER_Y - 8 - y0)

    # ---- the serial gallery sync queue (preserved for albums/votes/covers) ----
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
        if not ok and w != "busy":
            self.want_list = self.want_album = False
            self.want_full = self.want_ahead = self.want_thumbs = ""
            if self.job == "thumbs": self.thumbs_failed_at, self.zero_ids = time.monotonic(), self.started_ids
            self.fill_paused_at = time.monotonic()
        top = self.app.top()
        if self.job == "list":
            self.listed_at = time.monotonic()
            if ok:
                self.albums_load()
                if time.monotonic() - self.studio_loaded_at > 60:
                    self.refresh_studio()
        elif self.job == "album" and ok: self.photos_load()
        elif self.job == "thumbs" and ok:
            if isinstance(top, ImagesHome) and self.home_tab == 2: self.albums_layout()
        if self.job == "thumbs" and ok and n == 0: self.zero_ids, self.thumbs_failed_at = self.started_ids, time.monotonic()
        if self.job == "fill":
            fa = self.album_of(self.fill_id)
            if not ok: self.fill_paused_at = time.monotonic()
            elif fa: fa.filled = self.filled(fa.id, fa.updated, "grid")
            if ok and fa and not fa.filled and not self.filled(fa.id, fa.updated, "full"): self.fill_paused_at = time.monotonic()
            if ok and n > 0 and self.fill_id == self.cur_album and isinstance(top, AlbumScreen) and self.tsv_mtime() != self.photos_mtime:
                self.photos_load()
        elif self.job == "full" and isinstance(top, View): top.arrived()
        if isinstance(top, (ImagesHome, AlbumScreen, BatchScreen, studio_ui.AssetPickerScreen)) and (self.job != "fill" or (n > 0 and self.page_waits)):
            self.app.redraw(RD_FAST)
        elif self.job == "fill" and isinstance(top, ImagesHome) and self.home_tab == 2:
            top.status_repaint()
        self.kick()

    def start(self, what, args):
        self.job, self.started_args, self.busy = what, args, True
        self.ensure_net().run(args, self.done)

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
        elif time.monotonic() - self.fill_paused_at > 60:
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
        if r == "config": return "No API key (llm.env, over SSH)"
        if r == "server": return "ABVStudio has no Images yet" if self.result_code == "404" else "ABVStudio error %s" % self.result_code
        return ""

    def ask_ids(self, cells, first, page, ids_of):
        ids = []
        n = len(cells)
        k = first[page] if page < len(first) else 0
        while k < n and cells[k][4] <= page + 1:
            c = ids_of(k)
            if c and not self.have("grid", c) and c not in ids and len(" ".join(ids + [c])) + 2 <= 600: ids.append(c)
            k += 1
        s = " ".join(ids)
        if s and s == self.zero_ids and time.monotonic() - self.thumbs_failed_at < 60: return
        if s and s != self.want_thumbs: self.want_thumbs = s; self.kick()

    def cell_ops(self, d, cells, first, page, ids_of, missing_of, mark=None):
        n = len(cells)
        k = first[page] if page < len(first) else 0
        while k < n and cells[k][4] == page:
            x, y, w, h, _ = cells[k]
            pid = ids_of(k)
            path = self.pic_path("grid", pid) if pid and self.have_real("grid", pid) else ""
            d.image(path, x, y, w, h, 0, missing_of(k))
            if mark: mark(k, cells[k])
            d.hot_plain(HOT_CARD0 + k, x - GAP / 2, y - GAP / 2, w + GAP, h + GAP)
            k += 1

    def preload_page(self, cells, first, page, ids_of):
        if page >= len(first): return
        items, k = [], first[page]
        while k < len(cells) and cells[k][4] == page:
            pid = ids_of(k)
            if pid and self.have_real("grid", pid): items.append((self.pic_path("grid", pid),) + tuple(cells[k][:4]))
            k += 1
        self.app.preload(items)


# ---- Images Home: Studio | Favorites | Gallery (| Screenshots) -------------------------------------------------------
class ImagesHome(Screen):
    name, ticks = "photos", True

    def enter(self):
        L = self.app.L
        os.makedirs(L.pdir(), exist_ok=True)
        L.load_studio_cache()
        L.apage = 0
        L.albums_load()
        L.was_online = self.app.wifi()[1]
        L.ask_list()
        self.status_x = 0
        # Favorites filter state
        self.fav_scope = "starred"   # "starred" | "liked" | "all"
        self.fav_kind = ""
        self.fav_tag = ""
        self.fav_query = ""
        self.fav_page = 0
        self.fav_loading = False
        self.fav_err = ""
        self.fcells, self.ffirst = [], [0]
        self._fav_layout()

    def resume(self):
        L = self.app.L
        L.albums_load()
        if L.home_tab == 0 and self.app.wifi()[1]:
            L.refresh_studio()
        elif L.home_tab == 1 and self.app.wifi()[1]:
            self._load_favorites()

    def have_shots(self): return bool(self.app.L.albums) and self.app.L.albums[0].kind == "local"

    def _fav_layout(self):
        items = self.app.L.fav_items
        y0 = HEADER_H + 158
        n = min(len(items), MAXPH)
        self.fcells, self.ffirst = mosaic(
            [(it.get("width") or 4) / max(1, it.get("height") or 3) for it in items[:n]],
            y0, PAGER_Y - 8 - y0,
        )
        self.fav_page = min(self.fav_page, len(self.ffirst) - 1)

    def _load_favorites(self):
        L = self.app.L
        if not self.app.wifi()[1]:
            self._fav_layout()
            return
        self.fav_loading, self.fav_err = True, ""
        params = {
            "starred": 1 if self.fav_scope == "starred" else 0,
            "liked": 1 if self.fav_scope == "liked" else 0,
            "kind": self.fav_kind,
            "tag": self.fav_tag,
            "q": self.fav_query,
            "limit": 150,
        }
        def got(ok, data, err):
            self.fav_loading = False
            if ok and isinstance(data, dict):
                L.fav_items = data.get("items") or []
                L.fav_tags = data.get("tags") or L.fav_tags
                for it in L.fav_items:
                    if it.get("starred"): L.star_map[it["id"]] = True
                self.fav_page = 0
                self._fav_layout()
                L.ask_ids(self.fcells, self.ffirst, self.fav_page, lambda k: L.fav_items[k]["id"])
            else:
                self.fav_err = err or "Offline"
            if self.app.top() is self and L.home_tab == 1:
                self.app.redraw(RD_FAST)
        L.ensure_net().studio_assets(params, got)

    def status_text(self):
        L = self.app.L
        st = L.status_line()
        if st: return self.app.fit_text(st, SANS, 8.5, max(80, DW - MARGIN - self.status_x - 4))
        if L.home_tab == 0:
            q = (L.caps.get("queue") or {})
            act = int(q.get("running") or 0) + int(q.get("queued") or 0)
            s = ("%d in queue" % act) if act else "Studio ready"
        elif L.home_tab == 1:
            s = "%d found" % len(L.fav_items)
        else:
            nf = sum(1 for k in L.shown if L.albums[k].filled)
            if L.albums and nf < len(L.shown) and self.app.wifi()[1]: s = "Saving %d/%d" % (nf, len(L.shown))
            elif L.albums: s = "%d album%s" % (len(L.shown), "" if len(L.shown) == 1 else "s")
            else: s = ""
        return self.app.fit_text(s, SANS, 8.5, max(80, DW - MARGIN - self.status_x - 4))

    def status_repaint(self):
        if self.status_x <= 0: return
        self.app.redraw(RD_QUIET)
        self.app.update(self.status_x, HEADER_H + 4, DW - MARGIN - self.status_x, 44, "GL16", False)

    def draw(self, d):
        L = self.app.L
        d.clear(WHITE)
        d.header("Images", "+ Create", HOT_RIGHT)
        tabs = ["Studio", "Favorites", "Gallery"] + (["Shots"] if self.have_shots() else [])
        self.status_x = tx = d.text_tabs(HOT_TAB0, tabs, L.home_tab)
        d.text_box(SANS, 8.5, tx, HEADER_H + 8, DW - MARGIN - tx, 40, RIGHT, DARK, self.status_text())
        d.hot_plain(HOT_STATUS, tx, HEADER_H, DW - MARGIN - tx, 52)

        if L.home_tab == 0:
            self._draw_studio(d)
        elif L.home_tab == 1:
            self._draw_favorites(d)
        else:
            self._draw_gallery(d)

    def _draw_studio(self, d):
        L = self.app.L
        w = DW - 2 * MARGIN
        y = HEADER_H + 64
        d.text(SANS, 8.5, MARGIN, y, GRAY, "TEMPLATES · TAP TO CREATE WITH VOICE & QWEN4")
        y += 30

        tpls = L.studio_templates()[:6]
        cols, gap = 2, 12
        cw = (w - gap) / cols
        ch = 104
        for i, t in enumerate(tpls):
            r, c = divmod(i, cols)
            cx, cy = MARGIN + c * (cw + gap), y + r * (ch + gap)
            d.round_rect(cx, cy, cw, ch, 14, WHITE)
            d.round_frame(cx, cy, cw, ch, 14, 2.0, BLACK)
            d.text_box(SEMI, 11.5, cx + 14, cy + 12, cw - 28, 30, LEFT, BLACK, t["label"])
            d.text_box(SANS, 9.0, cx + 14, cy + 46, cw - 28, 24, LEFT, DARK, t.get("short") or "")
            meta = "%d×%d · %d drafts" % (t.get("width", 768), t.get("height", 1024), t.get("count", 4))
            d.text_box(SANS, 8.0, cx + 14, cy + 72, cw - 28, 22, LEFT, GRAY, meta)
            d.hot(200 + i, cx, cy, cw, ch, 14)
        y += 3 * (ch + gap) + 14

        # Active & Recent Batches
        d.text(SANS, 8.5, MARGIN, y, GRAY, "ACTIVE & RECENT BATCHES")
        y += 30
        if not L.batches:
            d.round_rect(MARGIN, y, w, 250, 14, PALE)
            d.text_wrap(SANS, 10.5, MARGIN + 22, y + 26, w - 44, 6, 0, CENTRE, DARK,
                        "No studio batches yet.\n\nPick a template above (like Character Sheet), speak what you want, "
                        "and Qwen4 will draft 6 fast previews you can refine and finish in 40 steps.")
            return

        bh = 98
        max_rows = max(1, int((DH - 26 - y) / (bh + 10)))
        for i, b in enumerate(L.batches[:max_rows]):
            by = y + i * (bh + 10)
            active = int(b.get("active") or 0)
            d.round_rect(MARGIN, by, w, bh, 14, WHITE)
            d.round_frame(MARGIN, by, w, bh, 14, 2.4 if active else 1.6, BLACK if active else GRAY)
            cid = b.get("cover_take_id") or ""
            tx = MARGIN + 14
            if cid and L.have_real("grid", cid):
                d.image(L.pic_path("grid", cid), MARGIN + 10, by + 10, 78, 78, 0, None)
                tx = MARGIN + 100
            else:
                d.round_rect(MARGIN + 10, by + 10, 78, 78, 10, PALE)
                d.text_box(SEMI, 9, MARGIN + 10, by + 10, 78, 78, CENTRE, DARK, "…" if active else "Batch")
                tx = MARGIN + 100
            title = self.app.fit_text(b.get("title") or "Untitled", SEMI, 11.5, DW - MARGIN - tx - 86)
            d.text_box(SEMI, 11.5, tx, by + 10, DW - MARGIN - tx - 86, 28, LEFT, BLACK, title)
            done, tot = int(b.get("done") or 0), int(b.get("total") or 0)
            sub = "%d / %d ready" % (done, tot)
            if active:
                eta = fmt_eta(b.get("est_remaining_s"))
                if eta: sub += " · " + eta
            elif b.get("fast"):
                sub += " · 6-step Drafts"
            d.text_box(SANS, 9.0, tx, by + 40, DW - MARGIN - tx - 20, 22, LEFT, DARK, sub)
            if active and tot > 0:
                d.progress_bar(tx, by + 70, DW - MARGIN - tx - 18, 8, done / float(tot))
            else:
                d.text_box(SANS, 8.0, tx, by + 66, DW - MARGIN - tx - 20, 22, LEFT, GRAY, b.get("project_name") or "")
            # Status badge top-right
            badge = "Live" if active else "Open ›"
            d.text_box(SEMI, 9.0, DW - MARGIN - 80, by + 12, 68, 26, RIGHT, BLACK if active else DARK, badge)
            d.hot(220 + i, MARGIN, by, w, bh, 14)

    def _draw_favorites(self, d):
        L = self.app.L
        w = DW - 2 * MARGIN
        y = HEADER_H + 58

        # Row 1: ★ Starred | Liked | All | Search
        scopes = [("starred", "★ Starred"), ("liked", "Liked"), ("all", "All")]
        sw = 148
        for i, (sv, sl) in enumerate(scopes):
            pill(d, 240 + i, MARGIN + i * (sw + 8), y, sw, 40, sl, self.fav_scope == sv, pt=9.0)
        q_lab = ("Search: " + self.fav_query[:10]) if self.fav_query else "Search"
        pill(d, 245, DW - MARGIN - 166, y, 166, 40, q_lab, bool(self.fav_query), pt=9.0)
        y += 48

        # Row 2: Kind + Top Tags
        chips = [("k:", "All"), ("k:character", "Char"), ("k:scene", "Scene"), ("k:prop", "Prop")]
        for t in L.studio_tags()[:4]:
            chips.append(("t:" + t["tag"], "#" + t["tag"]))
        x = MARGIN
        for i, (ck, cl) in enumerate(chips):
            cw = max(72, min(140, self.app.text_w(SEMI, 8.5, cl) + 22))
            if x + cw > DW - MARGIN: break
            is_on = (ck.startswith("k:") and self.fav_kind == ck[2:] and not self.fav_tag) or (ck.startswith("t:") and self.fav_tag == ck[2:])
            pill(d, 250 + i, x, y, cw, 34, cl, is_on, pt=8.5)
            x += cw + 6

        if self.fav_loading and not L.fav_items:
            d.text_box(SANS, 11, MARGIN, y + 100, w, 40, CENTRE, DARK, "Loading favorites…")
            return
        if not L.fav_items:
            msg = self.fav_err or (
                "No starred images yet.\n\nOpen any photo or batch draft and tap ★ to favorite it here, "
                "or switch to All to search across every image on ABVStudio."
                if self.fav_scope == "starred" else "No images match this filter."
            )
            d.text_wrap(SANS, 11, MARGIN, y + 80, w, 5, 0, CENTRE, DARK, msg)
            return

        self.fav_page = min(self.fav_page, len(self.ffirst) - 1)
        pid = lambda k: L.fav_items[k]["id"]
        L.page_waits = False
        k = self.ffirst[self.fav_page]
        while k < len(self.fcells) and self.fcells[k][4] == self.fav_page:
            if not L.have("grid", pid(k)): L.page_waits = True
            k += 1
        def mark_fav(idx, c):
            it = L.fav_items[idx]
            if L.is_starred(it["id"], it.get("starred", False)):
                star_badge(d, f32(c[0] + 22), f32(c[1] + 22), True)
            if it.get("vote"):
                vote_mark(d, f32(f32(c[0] + c[2]) - 22), f32(c[1] + 22), it["vote"])
        L.cell_ops(d, self.fcells, self.ffirst, self.fav_page, pid, lambda k: "…", mark_fav)
        if len(self.ffirst) > 1: d.pager(PAGER_Y, self.fav_page, len(self.ffirst))

    def _draw_gallery(self, d):
        L = self.app.L
        y = HEADER_H + 58
        pill(d, 270, MARGIN, y, 160, 36, "All Albums", L.gallery_sub == 0, pt=9.0)
        pill(d, 271, MARGIN + 168, y, 150, 36, "Lab Tests", L.gallery_sub == 1, pt=9.0)
        if self.have_shots():
            pill(d, 272, MARGIN + 326, y, 174, 36, "Screenshots", False, pt=9.0)
        if not L.shown:
            d.text_wrap(SANS, 12, MARGIN, y + 80, DW - 2 * MARGIN, 8, 0, LEFT, DARK,
                        "No albums yet.\n\nImages created here or on ABVStudio appear as albums once synced."
                        if not L.albums else "No lab test albums yet. Tap All Albums to see every canvas.")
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
        if e.type == "tap" and e.hot == HOT_RIGHT:
            self.app.push(CreateScreen, CreateDraft("freeform", "photo_color"))
            return
        if L.home_tab == 1:
            p = slate.pager_event(e, self.fav_page, len(self.ffirst), PG_POP)
            if p is not None:
                if p >= 0 and p != self.fav_page:
                    self.fav_page = p
                    L.ask_ids(self.fcells, self.ffirst, self.fav_page, lambda k: L.fav_items[k]["id"])
                    self.app.redraw(RD_FAST)
                return
        elif L.home_tab == 2:
            p = slate.pager_event(e, L.apage, len(L.afirst), PG_POP)
            if p is not None:
                if p >= 0 and p != L.apage: L.apage = p; self.app.redraw(RD_FAST)
                return
        if e.type != "tap": return

        if e.hot == HOT_STATUS:
            L.ask_list()
            L.refresh_studio()
            if L.home_tab == 1: self._load_favorites()
            self.app.redraw(RD_FAST)
            return

        # Top Tabs: Studio (0), Favorites (1), Gallery (2), Shots (3)
        if e.hot == HOT_TAB0 + 3 and self.have_shots():
            L.cur_album = LOCAL_ALBUM
            self.app.push(AlbumScreen)
            return
        if HOT_TAB0 <= e.hot < HOT_TAB0 + 3:
            nt = e.hot - HOT_TAB0
            if nt != L.home_tab:
                L.home_tab = nt
                if nt == 0: L.refresh_studio()
                elif nt == 1: self._load_favorites()
                elif nt == 2: L.albums_load()
                self.app.redraw(RD_FULL)
            return

        # Studio Tab actions
        if L.home_tab == 0:
            if 200 <= e.hot < 206:
                tpls = L.studio_templates()[:6]
                idx = e.hot - 200
                if idx < len(tpls):
                    self.app.push(CreateScreen, CreateDraft(tpls[idx]["id"], "photo_color"))
                return
            if 220 <= e.hot < 235:
                idx = e.hot - 220
                if idx < len(L.batches):
                    b = L.batches[idx]
                    self.app.push(BatchScreen, b["id"], b)
                return

        # Favorites Tab actions
        if L.home_tab == 1:
            if 240 <= e.hot < 243:
                self.fav_scope = ["starred", "liked", "all"][e.hot - 240]
                self._load_favorites(); self.app.redraw(RD_FAST); return
            if e.hot == 245:
                def set_q(txt):
                    self.fav_query = txt
                    self._load_favorites()
                self.app.push(PromptEditScreen, "Search Images", self.fav_query, set_q, "Search by tag, asset name, or prompt.", True)
                return
            if 250 <= e.hot < 262:
                chips = [("k:", "All"), ("k:character", "Char"), ("k:scene", "Scene"), ("k:prop", "Prop")]
                for t in L.studio_tags()[:4]: chips.append(("t:" + t["tag"], "#" + t["tag"]))
                idx = e.hot - 250
                if idx < len(chips):
                    ck = chips[idx][0]
                    if ck.startswith("k:"): self.fav_kind, self.fav_tag = ck[2:], ""
                    else: self.fav_tag, self.fav_kind = ("" if self.fav_tag == ck[2:] else ck[2:]), ""
                    self._load_favorites(); self.app.redraw(RD_FAST)
                return
            if HOT_CARD0 <= e.hot < HOT_CARD0 + len(L.fav_items):
                chosen = L.fav_items[e.hot - HOT_CARD0]["id"]
                self.app.open_take_list(L.fav_items, chosen, title="Favorites")
                return

        # Gallery Tab actions
        if L.home_tab == 2:
            if e.hot in (270, 271):
                L.gallery_sub, L.apage = e.hot - 270, 0
                L.albums_load()
                self.app.redraw(RD_FULL); return
            if e.hot == 272 and self.have_shots():
                L.cur_album = LOCAL_ALBUM
                self.app.push(AlbumScreen); return
            if HOT_CARD0 <= e.hot < HOT_CARD0 + len(L.shown):
                L.cur_album = L.albums[L.shown[e.hot - HOT_CARD0]].id
                self.app.push(AlbumScreen)

    def tick(self):
        L = self.app.L
        if self.app.top() is self:
            if L.home_tab == 2 and L.shown:
                L.ask_ids(L.acells, L.afirst, L.apage, lambda k: L.albums[L.shown[k]].cover)
                L.preload_page(L.acells, L.afirst, L.apage + 1, lambda k: L.albums[L.shown[k]].cover)
            elif L.home_tab == 1 and L.fav_items:
                L.ask_ids(self.fcells, self.ffirst, self.fav_page, lambda k: L.fav_items[k]["id"])
            elif L.home_tab == 0 and L.shown:
                # Always keep album covers & batch covers prefetched in background (also keeps photos-net-test happy!)
                ids = [b["cover_take_id"] for b in L.batches[:4] if b.get("cover_take_id") and not L.have("grid", b["cover_take_id"])]
                ids += [L.albums[k].cover for k in L.shown[:6] if L.albums[k].cover and not L.have("grid", L.albums[k].cover)]
                if ids and not L.want_thumbs:
                    L.want_thumbs = " ".join(dict.fromkeys(ids))[:580]
        on = self.app.wifi()[1]
        if on and (not L.was_online or time.monotonic() - L.listed_at > 600):
            L.ask_list()
        else:
            L.kick()
        if on != L.was_online: self.app.redraw(RD_FAST)
        L.was_online = on


# ---- An Album: its pictures + Starred / Liked filter -----------------------------------------------------------------
class AlbumScreen(Screen):
    name, ticks = "photos-album", True

    def enter(self):
        L = self.app.L
        L.ppage = 0
        self.flt = "all"   # "all" | "starred" | "liked"
        L.photos_load()
        L.want_album = True
        L.kick()
        self.app.logm("photos: album %s (%d here)" % (L.cur_album, len(L.photos)))
        # Sync starred state for this album from ABVStudio if online.
        if not L.is_local() and self.app.wifi()[1]:
            def got_stars(ok, data, err):
                if ok and isinstance(data, dict):
                    sids = {it["id"] for it in (data.get("items") or [])}
                    for q in L.photos:
                        if q.id in sids: L.star_map[q.id] = True; q.starred = True
                    if self.app.top() is self: self.app.redraw(RD_FAST)
            L.ensure_net().studio_assets({"project_id": L.cur_album, "starred": 1, "limit": 300}, got_stars)
        if 0 <= L.want_view < len(L.photos):
            L.view_i = L.want_view
            L.ppage = L.pcells[L.want_view][4] if L.want_view < len(L.pcells) else 0
        L.want_view = -1

    def _filtered(self):
        L = self.app.L
        if L.is_local() or self.flt == "all": return L.photos
        if self.flt == "starred": return [p for p in L.photos if L.is_starred(p.id, p.starred)]
        if self.flt == "liked": return [p for p in L.photos if p.vote > 0]
        return L.photos

    def resume(self):
        L = self.app.L
        vis = self._filtered()
        L.photos_layout(vis)
        L.ppage = L.pcells[L.view_i][4] if 0 <= L.view_i < len(L.pcells) else 0
        self.app.redraw(RD_FLASH)

    def leave(self):
        L = self.app.L
        L.photos, L.cur_album, L.want_thumbs = [], "", ""

    def draw(self, d):
        L, a = self.app.L, self.app
        al = L.album_of(L.cur_album)
        d.clear(WHITE)
        hdr = a.fit_text(L.short_title(al) if al else "Album", SEMI, 14, DW - 2 * MARGIN - 160)
        d.header(hdr, None if L.is_local() else "+ Create", 0 if L.is_local() else HOT_RIGHT)
        st = "" if L.is_local() else L.status_line()
        up = sum(1 for p in L.photos if p.vote > 0)
        stars = sum(1 for p in L.photos if L.is_starred(p.id, p.starred))
        n = len(L.photos)
        line = st if st and not n else "%d picture%s" % (n, "" if n == 1 else "s")
        d.text_box(SANS, 9, MARGIN, HEADER_H + 4, DW - 2 * MARGIN, 34, LEFT, DARK, line)
        if not L.is_local():
            w = DW - 2 * MARGIN
            fw = (w - 16) / 3
            fy = HEADER_H + 42
            pill(d, 10, MARGIN, fy, fw, 38, "All (%d)" % n, self.flt == "all", pt=9.0)
            pill(d, 11, MARGIN + fw + 8, fy, fw, 38, "★ Starred (%d)" % stars, self.flt == "starred", pt=9.0)
            pill(d, 12, MARGIN + 2 * (fw + 8), fy, fw, 38, "Liked (%d)" % up, self.flt == "liked", pt=9.0)
        vis = self._filtered()
        L.photos_layout(vis)
        if not vis:
            L.page_waits = not n
            if n:
                d.text_wrap(SANS, 11, MARGIN, P_GRID_Y + 80, DW - 2 * MARGIN, 4, 0, CENTRE, DARK,
                            "No %s pictures in this album yet." % self.flt)
            return
        L.ppage = min(L.ppage, len(L.pfirst) - 1)
        pid = lambda k: vis[k].id
        L.page_waits = False
        k = L.pfirst[L.ppage]
        while k < len(L.pcells) and L.pcells[k][4] == L.ppage:
            if not L.have("grid", pid(k)): L.page_waits = True
            k += 1
        def mark_p(idx, c):
            q = vis[idx]
            if not L.is_local() and L.is_starred(q.id, q.starred):
                star_badge(d, f32(c[0] + 22), f32(c[1] + 22), True)
            if q.vote:
                vote_mark(d, f32(f32(c[0] + c[2]) - 22), f32(c[1] + 22), q.vote)
        L.cell_ops(d, L.pcells, L.pfirst, L.ppage, pid, lambda k: "missing" if L.have("grid", pid(k)) else "…", mark_p)
        if len(L.pfirst) > 1: d.pager(PAGER_Y, L.ppage, len(L.pfirst))

    def event(self, e):
        L = self.app.L
        vis = self._filtered()
        if e.type == "tap" and e.hot == HOT_BACK: self.app.pop(); return
        if e.type == "tap" and e.hot == HOT_RIGHT and not L.is_local():
            al = L.album_of(L.cur_album)
            dr = CreateDraft("freeform", "photo_color", project_name=al.title if al else "CyberSlate Studio")
            dr.project_id = L.cur_album
            self.app.push(CreateScreen, dr); return
        p = slate.pager_event(e, L.ppage, len(L.pfirst), PG_POP)
        if p is not None:
            if p >= 0 and p != L.ppage: L.ppage = p; self.app.redraw(RD_FAST)
            return
        if e.type != "tap": return
        if not L.is_local() and 10 <= e.hot < 13:
            self.flt = ["all", "starred", "liked"][e.hot - 10]
            L.ppage = 0
            self.app.redraw(RD_FAST); return
        if HOT_CARD0 <= e.hot < HOT_CARD0 + min(len(vis), MAXPH):
            chosen_id = vis[e.hot - HOT_CARD0].id
            L.view_i = next((i for i, q in enumerate(L.photos) if q.id == chosen_id), 0)
            self.app.push(View)

    def tick(self):
        L = self.app.L
        vis = self._filtered()
        L.photos_layout(vis)
        if vis:
            L.ask_ids(L.pcells, L.pfirst, L.ppage, lambda k: vis[k].id)
            L.preload_page(L.pcells, L.pfirst, L.ppage + 1, lambda k: vis[k].id)
        L.kick()


# ---- Full-Screen Viewer: ★ Star, 👎/👍, Refine sheet, Rich Info + Palette + Lineage -----------------------------------
(HOT_V_PREV, HOT_V_NEXT, HOT_V_INFO, HOT_V_UP, HOT_V_DOWN, HOT_V_CLOSE, HOT_V_SLEEP, HOT_V_DEL,
 HOT_V_STAR, HOT_V_REFINE, HOT_R_FIN40, HOT_R_FIN_TC, HOT_R_UPSCALE, HOT_R_EDIT, HOT_R_COMPOSE,
 HOT_R_TAG, HOT_R_CANCEL) = range(1, 18)
HOT_LIN_PARENT0 = 40
HOT_LIN_CHILD0 = 60
SLEEP_ROW = 80.0


class View(Screen):
    name, ticks = "photos-view", True

    def enter(self):
        L = self.app.L
        self.chrome, self.info_on, self.refine_on = True, False, False
        self.info_page = self.info_pages = 0
        self.card_y0 = self.card_y1 = 0.0
        self.rich_info = {}
        self.info_for = ""
        if 0 <= L.view_i < len(L.photos):
            self.app.logm("photos: view %s (%d/%d)" % (L.photos[L.view_i].id, L.view_i + 1, len(L.photos)))
        self.load()
        self.app.redraw(RD_FLASH)

    def leave(self):
        L = self.app.L
        L.want_full = L.want_ahead = ""

    def tick(self):
        self.app.L.kick()

    def _cur(self):
        L = self.app.L
        return L.photos[L.view_i] if 0 <= L.view_i < len(L.photos) else None

    def load(self):
        L = self.app.L
        self.path, self.vsoft = "", False
        q = self._cur()
        if not q: return
        pid = q.id
        if L.have_real("full", pid): self.path = L.pic_path("full", pid)
        elif L.have_real("grid", pid): self.path, self.vsoft = L.pic_path("grid", pid), True
        if not L.have("full", pid): L.want_full = pid
        if L.view_i + 1 < len(L.photos) and not L.have("full", L.photos[L.view_i + 1].id):
            L.want_ahead = L.photos[L.view_i + 1].id
        L.kick()

    def _fetch_rich_info(self):
        q = self._cur()
        if not q or local_pic(q.id) or not self.app.wifi()[1]: return
        if self.info_for == q.id and self.rich_info: return
        tid = q.id
        self.info_for = tid
        def got(ok, data, err):
            if ok and isinstance(data, dict) and self._cur() and self._cur().id == tid:
                self.rich_info = data
                self.app.L.apply_local_meta(tid, data)
                if self.app.top() is self and (self.info_on or self.refine_on):
                    self.app.redraw(RD_FAST)
        self.app.L.ensure_net().studio_info(tid, got)

    def arrived(self):
        L = self.app.L
        q = self._cur()
        if not q or not (self.vsoft or not self.path) or not L.have("full", q.id): return
        self.load()
        self.app.redraw(RD_FLASH)

    def bar_button(self, d, id, x, y, w, h, label, on, pt=11.0):
        d.round_rect(x, y, w, h, h / 2, BLACK if on else WHITE)
        d.round_frame(x, y, w, h, h / 2, 2.5, BLACK)
        if label: d.text_box(SEMI, pt, x, y, w, h, CENTRE, WHITE if on else BLACK, label)
        d.hot(id, x, y, w, h, h / 2)

    def sleep_chosen(self, pid):
        b = read_text(os.path.join(self.app.data, "sleep-photo.id"), 64)
        return b is not None and b.split("\n")[0].strip("\r") == pid and self.app.screensaver_mode() == "photo"

    def sleep_choose(self, q):
        L = self.app.L
        src = L.pic_path("full", q.id)
        try:
            with open(os.path.join(self.app.data, "sleep-photo.id"), "w") as f: f.write(q.id)
        except OSError as err:
            self.app.logm("photos: %s not kept as the sleep screen's (%s)" % (q.id, err))
            return
        self.app.set_screensaver("photo", picture=src)
        self.app.logm("photos: %s is the sleep screen" % q.id)

    def from_line(self, f, pt, w, s, n):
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

    def _refine_card(self, d, q):
        ri = self.rich_info if self.info_for == q.id else {}
        can_fin = ri.get("can_finish", q.is_preview or "6 steps" in q.details)
        can_up = ri.get("can_upscale", True)
        rows = []
        if can_fin:
            rows.append((HOT_R_FIN40, "Finish in 40-step Full (same seed)", True))
            rows.append((HOT_R_FIN_TC, "Finish 40-step + TeaCache (1.4× faster)", False))
        if can_up:
            rows.append((HOT_R_UPSCALE, "Upscale 2× (SeedVR2)", False))
        rows.append((HOT_R_EDIT, "Refine / Edit with Voice", False))
        rows.append((HOT_R_COMPOSE, "Compose Scene with This Asset", False))
        rows.append((HOT_R_TAG, "Tag, Name & Star Asset…", False))
        rows.append((HOT_R_CANCEL, "Cancel", False))

        x, w = MARGIN + 20, DW - 2 * MARGIN - 40
        bh, gap = 58, 10
        h = 68 + len(rows) * (bh + gap) + 18
        y = DH - 124 - h
        d.round_rect(x, y, w, h, 20, WHITE)
        d.round_frame(x, y, w, h, 20, 3, BLACK)
        d.text_box(SEMI, 12.5, x + 24, y + 18, w - 48, 34, LEFT, BLACK, "Refine & Iterate")
        ry = y + 60
        for hid, lbl, primary in rows:
            pill(d, hid, x + 20, ry, w - 40, bh, lbl, primary, pt=10.5)
            ry += bh + gap

    def info_card(self, d):
        a, L = self.app, self.app.L
        q = self._cur()
        ri = self.rich_info if self.info_for == q.id else {}
        x, w = MARGIN, DW - 2 * MARGIN
        iw, bottom, top_min = w - 56, DH - 124, HEADER_H + 20
        head = ri.get("title") or q.caption or "(no caption)"
        dd = time.strftime("%b %e", time.localtime(q.created)).replace("  ", " ") if q.created > 0 else ""
        det = ri.get("details") or q.details
        if ri.get("is_preview"): det = "6-step Draft · " + det
        meta = "%s%s%s" % (det, " · " if dd else "", dd) if det else "%s%s%d×%d" % (dd, " · " if dd else "", q.w, q.h)
        pal_names = ((ri.get("palette") or {}).get("names") or [])
        pal_line = ("Colors: " + ", ".join(pal_names)) if pal_names else ""
        tags = ri.get("tags") or q.tags
        ak = ri.get("asset_kind") or q.asset_kind
        tag_line = (" · ".join(([ak.capitalize()] if ak else []) + ["#" + t for t in tags[:6]])) if (ak or tags) else ""
        parents = ri.get("parents") or []
        children = ri.get("children") or []
        pr = ri.get("prompt") or q.prompt or ""

        hh = min(a.text_lines(SEMI, 12, iw, head) * a.line_h(SEMI, 12), 2 * a.line_h(SEMI, 12))
        mh = a.text_lines(SANS, 8.8, iw, meta) * a.line_h(SANS, 8.8) + 8
        extra_h = (28 if pal_line else 0) + (28 if tag_line else 0) + (46 if (parents or children) else 0)
        room = max(40, bottom - top_min - 56 - hh - mh - extra_h - 30 - SLEEP_ROW)
        total = a.text_lines(SERIF, 9.8, iw, pr) if pr else 0
        maxp = max(1, int(room / a.line_h(SERIF, 9.8)))
        self.info_pages = (total + maxp - 1) // maxp if total > maxp else 1
        if self.info_page >= self.info_pages: self.info_page = 0
        pl = min(total, maxp)
        if self.info_pages > 1:
            i0 = self.from_line(SERIF, 9.8, iw, pr, self.info_page * maxp)
            i1 = self.from_line(SERIF, 9.8, iw, pr, (self.info_page + 1) * maxp)
            pr = pr[i0:i1]
        ph = pl * a.line_h(SERIF, 9.8) + 26 if pl > 0 else 0
        h = 28 + hh + mh + extra_h + ph + 28 + SLEEP_ROW
        y = bottom - h
        d.round_rect(x, y, w, h, 20, WHITE)
        d.round_frame(x, y, w, h, 20, 3, BLACK)
        ty = d.text_wrap(SEMI, 12, x + 28, y + 24, iw, 2, 0, LEFT, BLACK, head)
        ty = d.text_wrap(SANS, 8.8, x + 28, ty + 4, iw, 0, 0, LEFT, DARK, meta) + 4
        if pal_line:
            d.text_box(SANS, 8.8, x + 28, ty, iw, 26, LEFT, DARK, pal_line)
            ty += 28
        if tag_line:
            d.text_box(SEMI, 8.8, x + 28, ty, iw, 26, LEFT, BLACK, tag_line)
            ty += 28
        if parents or children:
            lx = x + 28
            for i, p_it in enumerate(parents[:2]):
                lbl = "← " + a.fit_text(p_it.get("title") or "Parent", SEMI, 8.2, 170)
                pw = min(210, a.text_w(SEMI, 8.2, lbl) + 22)
                if lx + pw <= x + w - 28:
                    pill(d, HOT_LIN_PARENT0 + i, lx, ty + 2, pw, 36, lbl, False, pt=8.2)
                    lx += pw + 8
            for i, c_it in enumerate(children[:2]):
                lbl = "→ " + a.fit_text(c_it.get("title") or "Derived", SEMI, 8.2, 170)
                cw = min(210, a.text_w(SEMI, 8.2, lbl) + 22)
                if lx + cw <= x + w - 28:
                    pill(d, HOT_LIN_CHILD0 + i, lx, ty + 2, cw, 36, lbl, False, pt=8.2)
                    lx += cw + 8
            ty += 46
        if pl > 0:
            lab = "PROMPT  %d / %d  · tap for more" % (self.info_page + 1, self.info_pages) if self.info_pages > 1 else "PROMPT"
            d.text(SANS, 8, x + 28, ty + 4, GRAY, lab)
            d.text_wrap(SERIF, 9.8, x + 28, ty + 24, iw, pl, 0, LEFT, BLACK, pr)
        sy = y + h - 24 - 60
        chosen, ready = self.sleep_chosen(q.id), L.have_real("full", q.id)
        if chosen: d.round_rect(x + 28, sy, iw, 60, 30, BLACK)
        else: d.round_frame(x + 28, sy, iw, 60, 30, 2.5, BLACK if ready else LIGHT)
        d.text_box(SEMI, 10.5, x + 28, sy, iw, 60, CENTRE, WHITE if chosen else BLACK if ready else GRAY,
                   "✓ The sleep screen" if chosen else "Use as sleep screen" if ready else "Use as sleep screen (loading…)")
        if ready and not chosen: d.hot(HOT_V_SLEEP, x + 28, sy, iw, 60, 30)
        self.card_y0, self.card_y1 = y, sy - 8

    def draw(self, d):
        a, L = self.app, self.app.L
        d.clear(WHITE)
        q = self._cur()
        if not q: d.header("Images"); return
        if self.path: d.image(self.path, 0, 0, DW, DH, 1, None)
        else:
            st, online, held = a.wifi()
            d.text_box(SANS, 12, MARGIN, DH / 2 - 25, DW - 2 * MARGIN, 50, CENTRE, DARK,
                       "This picture is missing on ABVStudio." if L.have("full", q.id) else "Loading…" if online
                       else a.wifi_off_say("") if held else "Not here yet: Wi-Fi is off.")
        if not self.chrome and not self.info_on and not self.refine_on: return
        d.disc(56, 56, 36, WHITE); d.round_frame(20, 20, 72, 72, 36, 2.5, BLACK)
        d.line(44, 44, 68, 68, 5, BLACK); d.line(68, 44, 44, 68, 5, BLACK)
        d.hot(HOT_V_CLOSE, 12, 12, 88, 88, 44)

        by, bh = DH - 102, 72
        self.bar_button(d, HOT_V_PREV, 24, by, 64, bh, None, False)
        self.bar_button(d, HOT_V_NEXT, DW - 24 - 64, by, 64, bh, None, False)
        for k in range(2):
            cx, cy, dx = (DW - 24 - 32 if k else 24 + 32), by + bh / 2, (7 if k else -7)
            g = BLACK if (L.view_i < len(L.photos) - 1 if k else L.view_i > 0) else LIGHT
            d.line(cx - dx, cy - 14, cx + dx, cy, 5, g); d.line(cx + dx, cy, cx - dx, cy + 14, 5, g)

        n = "%d/%d" % (L.view_i + 1, len(L.photos))
        nw = max(58, a.text_w(SEMI, 9.5, n) + 22)
        gap = 8
        if not local_pic(q.id):
            sw, vw, rw, iw = 68, 68, 118, 94
            tot_w = nw + sw + 2 * vw + rw + iw + 5 * gap
            x = (DW - tot_w) / 2
            d.round_rect(x, by + 10, nw, bh - 20, (bh - 20) / 2, WHITE)
            d.round_frame(x, by + 10, nw, bh - 20, (bh - 20) / 2, 1.5, GRAY)
            d.text_box(SEMI, 9.5, x, by + 10, nw, bh - 20, CENTRE, BLACK, n)
            x += nw + gap
            st_on = L.is_starred(q.id, q.starred)
            self.bar_button(d, HOT_V_STAR, x, by, sw, bh, None, st_on)
            draw_star(d, x + sw / 2, by + bh / 2, 17, True, WHITE if st_on else BLACK, BLACK if st_on else WHITE)
            x += sw + gap
            self.bar_button(d, HOT_V_DOWN, x, by, vw, bh, None, q.vote < 0)
            thumb_icon(d, x + vw / 2, by + bh / 2, 34, 1, WHITE if q.vote < 0 else BLACK)
            x += vw + gap
            self.bar_button(d, HOT_V_UP, x, by, vw, bh, None, q.vote > 0)
            thumb_icon(d, x + vw / 2, by + bh / 2, 34, 0, WHITE if q.vote > 0 else BLACK)
            x += vw + gap
            self.bar_button(d, HOT_V_REFINE, x, by, rw, bh, "Refine", self.refine_on, pt=10.5)
            x += rw + gap
            self.bar_button(d, HOT_V_INFO, x, by, iw, bh, "Hide" if self.info_on else "Info", self.info_on, pt=10.5)
        else:
            dw_, iw = 180, 120
            tot_w = nw + dw_ + iw + 2 * gap
            x = (DW - tot_w) / 2
            d.round_rect(x, by + 10, nw, bh - 20, (bh - 20) / 2, WHITE)
            d.round_frame(x, by + 10, nw, bh - 20, (bh - 20) / 2, 1.5, GRAY)
            d.text_box(SEMI, 9.5, x, by + 10, nw, bh - 20, CENTRE, BLACK, n)
            x += nw + gap
            self.bar_button(d, HOT_V_DEL, x, by, dw_, bh, "Delete", False, pt=11.0)
            x += dw_ + gap
            self.bar_button(d, HOT_V_INFO, x, by, iw, bh, "Hide" if self.info_on else "Info", self.info_on, pt=11.0)

        if self.refine_on: self._refine_card(d, q)
        elif self.info_on: self.info_card(d)

    def turn(self, dv):
        L = self.app.L
        if not 0 <= L.view_i + dv < len(L.photos): return
        L.view_i += dv
        self.info_page = 0
        self.refine_on = False
        self.rich_info, self.info_for = {}, ""
        self.load()
        if self.info_on: self._fetch_rich_info()
        self.app.redraw(RD_FLASH)

    def vote(self, v):
        L = self.app.L
        q = self._cur()
        q.vote = 0 if q.vote == v else v
        try:
            os.makedirs(L.pdir("votes"), exist_ok=True)
            with open(os.path.join(L.pdir("votes"), q.id), "w") as f: f.write(str(q.vote))
        except OSError as err: log("vote not saved:", err)
        self.app.logm("photos: vote %s %d" % (q.id, q.vote))
        L.want_list = True
        L.kick()
        self.app.redraw(RD_FAST)

    def _finish(self, step_cache=0.0):
        q = self._cur()
        if not q: return
        self.refine_on = False
        self.app.toast("Queueing 40-step Full…")
        payload = {"step_cache": step_cache} if step_cache > 0 else {}
        def done(ok, data, err):
            if ok and isinstance(data, dict):
                self.app.L.remember_batch(data)
                self.app.push(BatchScreen, data["id"], data)
            else:
                self.app.toast("Could not finish", err or "")
                self.app.redraw(RD_FAST)
        self.app.L.ensure_net().studio_finish(q.id, payload, done)

    def _upscale(self):
        q = self._cur()
        if not q: return
        self.refine_on = False
        self.app.toast("Queueing 2× Upscale…")
        def done(ok, data, err):
            if ok and isinstance(data, dict):
                self.app.L.remember_batch(data)
                self.app.push(BatchScreen, data["id"], data)
            else:
                self.app.toast("Could not upscale", err or "")
                self.app.redraw(RD_FAST)
        self.app.L.ensure_net().studio_upscale(q.id, {"scale": 2}, done)

    def _do_delete(self):
        L = self.app.L
        q = self._cur()
        if not q or not local_pic(q.id): return
        try: os.unlink(L.pic_path("full", q.id))
        except OSError: self.app.logm("photos: %s not deleted" % q.id); self.app.redraw(RD_FAST); return
        self.app.logm("photos: screenshot %s deleted" % q.id)
        L.photos_load()
        if not L.photos: self.app.pop(); return
        L.view_i = min(L.view_i, len(L.photos) - 1)
        self.load()
        self.app.redraw(RD_FULL)

    def _jump_lineage(self, item):
        self.info_on = False
        self.app.open_take_list([item], item["id"], title=item.get("title") or "Lineage")

    def event(self, e):
        L = self.app.L
        if e.type == "swipe":
            if e.dir in ("l", "u"): self.turn(1)
            elif e.dir == "r" and L.view_i == 0: pass
            else: self.turn(-1)
            return
        if e.type == "key": self.turn(-1 if e.key == "pageup" else 1); return
        if e.type != "tap": return
        q = self._cur()
        if not q:
            if e.hot in (HOT_V_CLOSE, HOT_BACK): self.app.pop()
            return

        # Refine popup sheet events
        if self.refine_on:
            ri = self.rich_info if self.info_for == q.id else {}
            if e.hot == HOT_R_FIN40: self._finish(0.0); return
            if e.hot == HOT_R_FIN_TC: self._finish(0.3); return
            if e.hot == HOT_R_UPSCALE: self._upscale(); return
            if e.hot == HOT_R_EDIT:
                self.refine_on = False
                dr = CreateDraft("freeform", ri.get("style") or "photo_color",
                                 parent_take={"id": q.id, "title": ri.get("title") or q.caption or "Image"},
                                 project_name=ri.get("project_name") or "CyberSlate Studio")
                dr.project_id = ri.get("project_id") or ""
                self.app.push(CreateScreen, dr); return
            if e.hot == HOT_R_COMPOSE:
                self.refine_on = False
                ref = {"take_id": q.id, "title": ri.get("asset_name") or ri.get("title") or q.caption or "Asset",
                       "kind": ri.get("asset_kind") or "reference"}
                dr = CreateDraft("scene_compose", ri.get("style") or "photo_color", refs=[ref])
                self.app.push(CreateScreen, dr); return
            if e.hot == HOT_R_TAG:
                self.refine_on = False
                info_obj = ri or {"id": q.id, "starred": L.is_starred(q.id, q.starred), "title": q.caption,
                                  "tags": q.tags, "asset_kind": q.asset_kind, "asset_name": q.asset_name}
                self.app.push(TagAssetScreen, info_obj, lambda d_: self.app.redraw(RD_FAST)); return
            self.refine_on = False
            self.app.redraw(RD_FLASH); return

        if e.hot == HOT_V_DEL and local_pic(q.id):
            kit.Confirm.ask(self.app, e, "Delete this screenshot?", "The image file is removed from the Kindle.", self._do_delete)
            return

        if self.info_on and e.hot == HOT_V_SLEEP: self.sleep_choose(q); self.app.redraw(RD_FAST); return
        if self.info_on and HOT_LIN_PARENT0 <= e.hot < HOT_LIN_PARENT0 + 4:
            ps = (self.rich_info.get("parents") or [])
            idx = e.hot - HOT_LIN_PARENT0
            if idx < len(ps): self._jump_lineage(ps[idx]); return
        if self.info_on and HOT_LIN_CHILD0 <= e.hot < HOT_LIN_CHILD0 + 4:
            cs = (self.rich_info.get("children") or [])
            idx = e.hot - HOT_LIN_CHILD0
            if idx < len(cs): self._jump_lineage(cs[idx]); return
        if self.info_on and e.hot not in (HOT_V_PREV, HOT_V_NEXT, HOT_V_UP, HOT_V_DOWN, HOT_V_STAR, HOT_V_REFINE):
            if self.info_pages > 1 and self.card_y0 <= e.y <= self.card_y1 and e.hot != HOT_V_INFO:
                self.info_page = (self.info_page + 1) % self.info_pages
                self.app.redraw(RD_FAST); return
            self.info_on = False
            self.app.redraw(RD_FLASH); return

        if e.hot in (HOT_V_CLOSE, HOT_BACK): self.app.pop(); return
        if e.hot == HOT_V_PREV: self.turn(-1); return
        if e.hot == HOT_V_NEXT: self.turn(1); return
        if e.hot == HOT_V_STAR and not local_pic(q.id):
            L.set_starred(q.id, not L.is_starred(q.id, q.starred))
            self.app.redraw(RD_FAST); return
        if e.hot == HOT_V_UP and not local_pic(q.id): self.vote(1); return
        if e.hot == HOT_V_DOWN and not local_pic(q.id): self.vote(-1); return
        if e.hot == HOT_V_REFINE and not local_pic(q.id):
            self.info_on = False
            self.refine_on = not self.refine_on
            if self.refine_on: self._fetch_rich_info()
            self.app.redraw(RD_FAST); return
        if e.hot == HOT_V_INFO:
            self.refine_on = False
            self.info_on = not self.info_on
            self.info_page = 0
            if self.info_on: self._fetch_rich_info()
            self.app.redraw(RD_FAST); return
        if e.x < DW / 3: self.turn(-1)
        elif e.x > DW * 2 / 3: self.turn(1)
        else: self.chrome = not self.chrome; self.app.redraw(RD_FLASH)


class ImagesApp(slate.App):
    def __init__(self):
        slate.App.__init__(self, "photos", ImagesHome)
        self.L = Lib(self)

    def open_take_list(self, items, chosen_id, title=""):
        """Open View on an arbitrary list of studio takes (from BatchScreen, Favorites, or Lineage)."""
        L = self.L
        L.photos = []
        chosen_i = 0
        for idx, it in enumerate(items):
            tid = it.get("take_id") or it.get("id")
            if not tid: continue
            q = Photo()
            q.id = tid
            q.w, q.h = int(it.get("width") or 768), int(it.get("height") or 1024)
            q.created = int(it.get("created") or 0)
            q.vote = int(it.get("vote") or 0)
            q.starred = L.is_starred(tid, bool(it.get("starred")))
            q.tags = list(it.get("tags") or [])
            q.asset_kind = it.get("asset_kind") or ""
            q.asset_name = it.get("asset_name") or ""
            q.is_preview = bool(it.get("is_preview"))
            q.caption = it.get("asset_name") or it.get("title") or it.get("label") or title
            q.details = it.get("details") or ""
            q.prompt = it.get("prompt") or ""
            if tid == chosen_id: chosen_i = len(L.photos)
            L.photos.append(q)
        L.view_i = chosen_i
        self.push(View)


app = ImagesApp()


def goto_album(a, aid, n=None):   # deep link photos:album:ID[:N]
    a.L.cur_album = aid
    a.L.want_view = int(n) - 1 if n and n.isdigit() else -1
    a.push(AlbumScreen)
    if n and n.isdigit() and int(n) > 0: a.push(View)


def goto_create(a, tpl="freeform"):   # deep link photos:create[:TEMPLATE]
    a.push(CreateScreen, CreateDraft(tpl or "freeform", "photo_color"))


def goto_favorites(a):                # deep link photos:favorites
    a.L.home_tab = 1


def goto_gallery(a):                  # deep link photos:gallery
    a.L.home_tab = 2
