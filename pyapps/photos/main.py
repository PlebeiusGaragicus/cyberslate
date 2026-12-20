"""
Images (app id: photos) — Voice + Finger Sketch AI image studio & gallery for the CyberSlate,
backed natively by ABVStudio's canvases, GPU queue, Qwen4 MoE prompt compiler & auto-router,
and mflux engines.

Home (ImagesHome, Agent-style):
  - Top hero buttons: [+ Create]  |  [★ Favorites]
  - Middle: Recent batches › (live & recent prompt-grouped batches)
  - Bottom: Gallery › (Albums / Lab Tests / Screenshots / Received) + packed mosaic of recent images

Two albums are the Kindle's own (kind "local"): Screenshots (screenshots/shot-….png, written by the system) and
Received: pictures sent from a phone or computer with the LocalSend app, asked for here (Received › +
Receive: app.localsend) or sent to the LocalSend app in Settings (which hands them over: the inbox). Each is kept
twice in received/: orig/ID.EXT as it came (what ABVStudio gets) and ID.jpg, grey and screen-sized, made by
app.image_shrink in a process that can reach nothing (what is drawn: a stranger's file is never decoded here).
A local picture's Use sends it to ABVStudio once (POST /studio/uploads → a take) and opens Create with it as a
reference, as Refine › Compose does for a picture of ABVStudio's.

Full-screen View:
  - Bottom bar: ‹  N/M  ★  👎  👍  Refine  Info  ›  (the Kindle's own pictures: Delete, Use, Info)
  - Refine sheet: Finish 6-step Draft -> 40-step Full (plain or TeaCache 1.4x), Upscale 2x
    (SeedVR2), Edit/Refine with Voice, Compose Scene with This, Tag & Save as Asset.
  - Info card: caption, details, Color Palette (from full-color master), tags, tappable
    Lineage (parents & children), paged prompt, Use as sleep screen.
"""
import json
import math
import os
import re
import struct
import sys
import time

import kit
import slate
from slate import (BLACK, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, PALE, PG_POP, RD_FAST,
                   RD_FLASH, RD_FULL, RD_QUIET, RIGHT, SANS, SEMI, SERIF, WHITE, Screen, log)

HOT_RIGHT, HOT_LOCALSEND = 900, 901


def _studio_ui():
    import studio_ui
    return studio_ui


def _star_pts(cx, cy, r_out, r_in):
    pts = []
    for i in range(10):
        ang = -math.pi / 2 + i * math.pi / 5
        r = r_out if i % 2 == 0 else r_in
        pts.extend([cx + r * math.cos(ang), cy + r * math.sin(ang)])
    return pts


def draw_star(d, cx, cy, r, filled, g=BLACK, bg=WHITE):
    pts = _star_pts(cx, cy, r, r * 0.44)
    if filled:
        d.polygon(pts, g)
    else:
        d.polygon(pts, g)
        d.polygon(_star_pts(cx, cy, r * 0.72, r * 0.30), bg)


def star_badge(d, cx, cy, starred):
    if not starred:
        return
    d.disc(cx, cy, 18, WHITE)
    d.disc(cx, cy, 15, BLACK)
    draw_star(d, cx, cy, 9.5, True, WHITE, BLACK)


def pill(d, hot, x, y, w, h, label, on=False, enabled=True, pt=9.5):
    r = h / 2
    if on:
        d.round_rect(x, y, w, h, r, BLACK)
        d.text_box(SEMI, pt, x + 6, y, w - 12, h, CENTRE, WHITE, label)
    else:
        d.round_rect(x, y, w, h, r, WHITE)
        d.round_frame(x, y, w, h, r, 2.0 if enabled else 1.5, BLACK if enabled else LIGHT)
        d.text_box(SEMI if enabled else SANS, pt, x + 6, y, w - 12, h, CENTRE, BLACK if enabled else GRAY, label)
    if enabled and hot:
        d.hot(hot, x, y, w, h, r)


def fmt_eta(sec):
    s = int(round(sec or 0))
    if s <= 0:
        return ""
    if s < 60:
        return "~%ds left" % s
    m, r = divmod(s, 60)
    if m < 60:
        return "~%dm %02ds left" % (m, r) if r else "~%dm left" % m
    h, m = divmod(m, 60)
    return "~%dh %dm left" % (h, m)

LOCAL_ALBUM = "screenshots"
RECV_ALBUM = "received"
RECV_EXT = (".jpg", ".jpeg", ".png", ".gif", ".bmp")
UPLOAD_MAX = 24 << 20   # a local picture sent to ABVStudio (Use): its file, at most
EDGE, GAP = 12.0, 8.0
GRID_W = DW - 2 * EDGE
PAGER_Y = DH - 74
MAXPAGES = 400
GRID_Y = HEADER_H + 58
P_GRID_Y = HEADER_H + 92
MAXSHOW, MAXPH = 1000, 2000
HOT_STATUS, HOT_TAB0, HOT_CARD0 = 1, 50, 100


def f32(v): return struct.unpack("f", struct.pack("f", v))[0]


SAFE_ID = re.compile(r"[A-Za-z0-9_-][A-Za-z0-9_.-]*")


def safe_id(s):   # (letters, digits, _ - . and not a leading dot: a regex, the Kindle reads 200 albums' at each list)
    return bool(s) and SAFE_ID.fullmatch(s) is not None


def unesc(s):
    if "\\" not in s: return s
    out, i = [], 0
    while i < len(s):
        if s[i] == "\\" and i + 1 < len(s):
            i += 1
            out.append("\n" if s[i] == "n" else "\t" if s[i] == "t" else s[i])
        else: out.append(s[i])
        i += 1
    return "".join(out)


def field(s): return "" if s == "-" else s
def local_pic(pid): return pid.startswith(("shot-", "recv-"))   # the Kindle's own: a screenshot, a picture received
def recv_pic(pid): return pid.startswith("recv-")


def read_text(p, limit=None):
    try:
        with open(p, "rb") as f: b = f.read(limit) if limit else f.read()
        return b.decode("utf-8", "replace")
    except OSError:
        return None


class Album:
    def __init__(self, lib=None):
        self.id = self.title = self.kind = self.cover = ""
        self.count = self.cw = self.ch = 0
        self.updated = 0
        self._lib, self._filled = lib, None

    @property
    def filled(self):   # (its pictures all here: read when first wanted, not for every album at each load)
        if self._filled is None: self._filled = bool(self._lib and self._lib.filled(self.id, self.updated, "grid"))
        return self._filled

    @filled.setter
    def filled(self, v): self._filled = bool(v)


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
        # Studio state (cached from /studio/capabilities, /studio/batches, /studio/recent, /studio/assets)
        self.caps = {}
        self.batches = []
        self.recent_items = []
        self.fav_items = []
        self.fav_tags = []
        self.star_map = {}   # tid -> bool (hydrated from studio/assets & local actions)
        self.studio_loaded_at = -1e12
        self.studio_busy = False
        self.pic_drawn_at, self.pic_due = -1e12, 0.0
        self.albums_key, self.alayout_dirty = None, True
        self._recv = None   # received/index.json, read when first wanted (recv_index)
        self.recv_pending = 0

    def ensure_net(self):
        if self.net is None:
            import net
            self.net = net.Net(self.app)
            self.net.on_pic = self.pic_came
        return self.net

    def note_sizes(self):
        """What is known of the pictures' shapes, for their thumbnails' widths (net.thumb_w): the recent ones, the
        favourites, the album open, the albums' covers, and the lists of the screens open (a batch's slots)."""
        sz = self.ensure_net().sizes
        def put(i, w, h):
            if i and w and h: sz[i] = (int(w), int(h))
        for it in self.recent_items + self.fav_items: put(it.get("id"), it.get("width"), it.get("height"))
        for p in self.photos: put(p.id, p.w, p.h)
        for a in self.albums: put(a.cover, a.cw, a.ch)
        for scr in self.app.stack:
            b = getattr(scr, "batch", None)
            for it in (b.get("slots") or []) if isinstance(b, dict) else []:
                put(it.get("take_id"), it.get("width"), it.get("height"))
            for it in getattr(scr, "items", None) or []:
                if isinstance(it, dict): put(it.get("take_id") or it.get("id"), it.get("width"), it.get("height"))

    def shows_pics(self, top):   # (a screen of thumbnails: drawn again as they come)
        if isinstance(top, (ImagesHome, GalleryScreen, FavoritesScreen, BatchesListScreen, AlbumScreen)):
            return True
        su = sys.modules.get("studio_ui")
        return bool(su and isinstance(top, (su.BatchScreen, su.GroupGridScreen, su.AssetPickerScreen)))

    def pic_came(self, kind, pid):
        """A thumbnail came while its job runs: the screen drawn again soon, not only when the job's last one is in;
        Home settles instead (ImagesHome.settle)."""
        top = self.app.top()
        if kind != "grid" or isinstance(top, ImagesHome): return
        if self.job != "fill" or self.page_waits: self.pic_redraw_soon()

    PIC_IDLE, PIC_EVERY = 1.5, 1.5

    def pic_redraw_soon(self):
        """Pictures came for the screen in front: drawn in one go for those that come together, at most every
        PIC_EVERY s (each is a refresh of the panel), and never within PIC_IDLE s of a touch (what's under the finger
        doesn't move as it taps)."""
        if self.pic_due: return
        self.pic_due = time.monotonic()
        self.app.after(max(0.3, self.pic_drawn_at + self.PIC_EVERY - self.pic_due), self.pic_redraw)

    def pic_redraw(self):
        due, self.pic_due = self.pic_due, 0.0
        if self.pic_drawn_at > due: return   # (drawn since)
        idle = self.app.idle_for()
        if idle < self.PIC_IDLE:
            self.pic_due = due
            self.app.after(self.PIC_IDLE - idle + 0.05, self.pic_redraw)
            return
        top = self.app.top()
        if self.shows_pics(top) and not isinstance(top, ImagesHome):
            self.pic_drawn_at = time.monotonic()
            self.app.redraw(RD_FAST)

    def want_pics(self, ids, most=16):
        """Thumbnails this screen shows, first first: asked for (with the ones a running job is fetching left out)."""
        busy = set(self.started_ids.split()) if self.busy and self.job == "thumbs" else set()
        ids = [i for i in dict.fromkeys(ids) if i and i not in busy and not self.have("grid", i)][:most]
        s = " ".join(ids)
        if s and s == self.zero_ids and time.monotonic() - self.thumbs_failed_at < 60: return   # (they failed just now)
        if s and s != self.want_thumbs: self.want_thumbs = s; self.kick()

    def pdir(self, sub=None): return os.path.join(self.app.data, sub) if sub else self.app.data
    def pic_path(self, sub, pid):
        if recv_pic(pid): return os.path.join(self.app.data, RECV_ALBUM, pid + ".jpg")
        if local_pic(pid): return os.path.join(self.app.data, LOCAL_ALBUM, pid + ".png")
        return os.path.join(self.app.data, sub, pid + ".jpg")
    def have(self, sub, pid): return os.path.exists(self.pic_path(sub, pid))
    def have_real(self, sub, pid):
        try: return os.path.getsize(self.pic_path(sub, pid)) > 0
        except OSError: return False
    def is_local(self): return self.cur_album in (LOCAL_ALBUM, RECV_ALBUM)

    # ---- Received: received/index.json {ID: {"w","h","name","orig","take_id"}}, the pictures beside it ----
    def recv_index(self):
        if self._recv is None:
            try:
                with open(os.path.join(self.pdir(RECV_ALBUM), "index.json"), encoding="utf-8") as f: v = json.load(f)
            except (OSError, ValueError): v = {}
            self._recv = v if isinstance(v, dict) else {}
        return self._recv

    def recv_save(self):
        d = self.pdir(RECV_ALBUM)
        os.makedirs(d, exist_ok=True)
        tmp = os.path.join(d, "index.json.tmp")
        with open(tmp, "w", encoding="utf-8") as f: json.dump(self.recv_index(), f)
        os.replace(tmp, os.path.join(d, "index.json"))

    def recv_list(self):
        ix = self.recv_index()
        return sorted((i for i in ix if recv_pic(i) and safe_id(i) and self.have_real("full", i)), reverse=True)[:2000]

    def local_source(self, pid):
        """A local picture as ABVStudio should get it: (path, a name for it, the take it became there or "")."""
        if recv_pic(pid):
            it = self.recv_index().get(pid) or {}
            orig = os.path.join(self.pdir(RECV_ALBUM), "orig", os.path.basename(it.get("orig") or ""))
            return (orig if it.get("orig") and os.path.isfile(orig) else self.pic_path("full", pid)), it.get("name") or pid, it.get("take_id") or ""
        try:
            with open(os.path.join(self.pdir(LOCAL_ALBUM), "uploaded.json"), encoding="utf-8") as f: up = json.load(f)
        except (OSError, ValueError): up = {}
        return self.pic_path("full", pid), pid + ".png", (up.get(pid) or "") if isinstance(up, dict) else ""

    def local_uploaded(self, pid, take_id):   # (kept: the same picture isn't sent twice)
        if recv_pic(pid):
            if pid in self.recv_index(): self.recv_index()[pid]["take_id"] = take_id; self.recv_save()
            return
        p = os.path.join(self.pdir(LOCAL_ALBUM), "uploaded.json")
        try:
            with open(p, encoding="utf-8") as f: up = json.load(f)
        except (OSError, ValueError): up = {}
        if not isinstance(up, dict): up = {}
        up[pid] = take_id
        with open(p + ".tmp", "w", encoding="utf-8") as f: json.dump(up, f)
        os.replace(p + ".tmp", p)

    def studio_styles(self):
        return (self.caps.get("styles") or _studio_ui().DEFAULT_STYLES)

    def studio_templates(self):
        return (self.caps.get("templates") or _studio_ui().DEFAULT_TEMPLATES)

    def studio_tags(self):
        return self.fav_tags or self.caps.get("tags") or []

    def _load_json(self, rel, default=None):
        try:
            with open(os.path.join(self.app.data, rel), encoding="utf-8") as f:
                return json.load(f)
        except (OSError, ValueError):
            return default

    def load_studio_cache(self):
        self.caps = self._load_json("studio/capabilities.json", {}) or {}
        b = self._load_json("studio/batches.json", {}) or {}
        self.batches = b.get("batches") or []
        rc = self._load_json("studio/recent.json", {}) or {}
        self.recent_items = rc.get("items") or []
        a = self._load_json("studio/assets-starred.json", {}) or self._load_json("studio/assets-all.json", {}) or {}
        self.fav_items = a.get("items") or []
        self.fav_tags = a.get("tags") or []
        for it in self.fav_items + self.recent_items:
            if it.get("starred"):
                self.star_map[it["id"]] = True

    def refresh_studio(self, on_done=None, on_recent=None):
        """The studio's recent pictures, then its batches and capabilities (ON_RECENT: when the first are in)."""
        if not self.app.wifi()[1] or self.studio_busy:
            if on_done:
                on_done()
            return
        self.studio_busy = True
        self.studio_loaded_at = time.monotonic()
        n = self.ensure_net()
        pending = {"n": 3}

        def finish_one():
            pending["n"] -= 1
            if pending["n"] <= 0:
                self.studio_busy = False
                if on_done:
                    on_done()
                elif isinstance(self.app.top(), ImagesHome):
                    self.app.top().settle()
                elif isinstance(self.app.top(), BatchesListScreen):
                    self.app.redraw(RD_FAST)

        def got_caps(ok, data, err):
            if ok and isinstance(data, dict):
                self.caps = data
            finish_one()

        def got_batches(ok, data, err):
            if ok and isinstance(data, dict):
                self.batches = data.get("batches") or []
            finish_one()

        def got_recent(ok, data, err):
            if ok and isinstance(data, dict):
                self.recent_items = data.get("items") or []
                for it in self.recent_items:
                    if it.get("starred"):
                        self.star_map[it["id"]] = True
            finish_one()

        def first(ok, data, err):   # (one request first: a refused key is sent once, not three times at once)
            got_recent(ok, data, err)
            if ok:
                n.studio_batches(got_batches)
                n.studio_caps(got_caps)
                if on_recent: on_recent()
            else:
                pending["n"] = 1
                finish_one()
        n.studio_recent(first)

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

    def has_shots_fast(self):
        if self.albums_key is not None:
            return self.album_of(LOCAL_ALBUM) is not None
        try:
            with os.scandir(self.pdir(LOCAL_ALBUM)) as it:
                for ent in it:
                    n = ent.name
                    if 10 <= len(n) < 48 and n.endswith(".png") and local_pic(n):
                        return True
        except OSError:
            pass
        return False

    def albums_count_fast(self):
        if self.albums_key is not None:
            return len(self.shown)
        b = read_text(self.pdir("albums.tsv"), 256 * 1024) or ""
        if not b:
            return 0
        n = 0
        for l in b.split("\n"):
            if not l: continue
            p = l.split("\t", 6)
            if len(p) >= 6 and safe_id(p[0]):
                if self.gallery_sub == 0 or field(p[2]) == "lab":
                    n += 1
        return n

    def shots_list(self):
        try: names = os.listdir(self.pdir(LOCAL_ALBUM))
        except OSError: return []
        ids = [n[:-4] for n in names if 10 <= len(n) < 48 and n.endswith(".png") and local_pic(n)]
        return sorted(ids, reverse=True)[:2000]

    def albums_load(self):
        """albums.tsv read into self.albums (again only when it or the screenshots changed: 210 albums cost ~0.3 s on
        the Kindle); whether each is filled is read when wanted, Gallery's layout made when Gallery draws."""
        shots, recv = self.shots_list(), self.recv_list()
        try: st = os.stat(self.pdir("albums.tsv")); tsv = (st.st_mtime_ns, st.st_size, st.st_ino)
        except OSError: tsv = None
        key = (tsv, len(shots), shots[0] if shots else "", len(recv), recv[0] if recv else "", self.gallery_sub)
        if key == self.albums_key: return
        self.albums_key, self.alayout_dirty = key, True
        self.albums, self.shown = [], []
        b = read_text(self.pdir("albums.tsv"), 256 * 1024) or ""
        if shots:
            a = Album()
            a.id, a.title, a.kind, a.cover = LOCAL_ALBUM, "Screenshots", "local", shots[0]
            a.count, a.cw, a.ch, a.filled = len(shots), self.app.hello.get("fb_w", 1072), self.app.hello.get("fb_h", 1448), True
            self.albums.append(a)
        if recv:
            a, it = Album(), self.recv_index().get(recv[0]) or {}
            a.id, a.title, a.kind, a.cover = RECV_ALBUM, "Received", "local", recv[0]
            a.count, a.cw, a.ch, a.filled = len(recv), int(it.get("w") or 1072), int(it.get("h") or 1448), True
            self.albums.append(a)
        for l in b.split("\n"):
            if not l: continue
            f = (l.split("\t", 7) + ["-"] * 8)[:8]
            if len(l.split("\t")) < 6 or not safe_id(f[0]): continue
            a = Album(self)
            a.id, a.title, a.kind, a.cover = f[0], unesc(field(f[1])), field(f[2]), field(f[5])
            if not safe_id(a.cover): a.cover = ""
            a.count = int(f[3] or 0) if f[3].lstrip("-").isdigit() else 0
            a.updated = int(f[4]) if f[4].lstrip("-").isdigit() else 0
            a.cw = int(f[6]) if f[6].isdigit() else 0
            a.ch = int(f[7]) if f[7].isdigit() else 0
            self.albums.append(a)
        # gallery_sub: 0 = All canvases, 1 = Tests (kind=lab)
        self.shown = [i for i, a in enumerate(self.albums) if a.kind != "local" and (self.gallery_sub == 0 or a.kind == "lab")]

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

    def albums_layout(self):   # (Gallery's mosaic of every album: made when it's drawn and something changed)
        if not self.alayout_dirty: return
        self.alayout_dirty = False
        keep = self.afirst[self.apage] if self.apage < len(self.afirst) else 0
        n = min(len(self.shown), MAXSHOW)
        y0 = HEADER_H + 60
        self.acells, self.afirst = mosaic([self.cover_aspect(self.albums[self.shown[k]]) for k in range(n)], y0, PAGER_Y - 8 - y0)
        self.apage = self.acells[keep][4] if 0 <= keep < n else 0

    def tsv_mtime(self):
        try: return int(os.stat(os.path.join(self.pdir("albums"), self.cur_album, "photos.tsv")).st_mtime)
        except OSError: return 0

    def photos_load(self):
        self.photos = []
        self.photos_mtime = self.tsv_mtime()
        if self.cur_album == RECV_ALBUM:
            ix = self.recv_index()
            for pid in self.recv_list():
                q, it = Photo(), ix.get(pid) or {}
                q.id, q.caption = pid, str(it.get("name") or "Received")
                q.w, q.h = int(it.get("w") or 1072), int(it.get("h") or 1448)
                try: q.created = int(time.mktime(time.strptime(pid[5:20], "%Y%m%d-%H%M%S")))
                except ValueError: pass
                self.photos.append(q)
            self.photos_layout()
            return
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
            came = set(self.started_ids.split())
            if any(a.cover in came and not (a.cw and a.ch) for a in self.albums):
                self.alayout_dirty = True   # (a cover whose shape the list didn't say: Gallery laid out again)
        if self.job == "thumbs" and ok and n == 0: self.zero_ids, self.thumbs_failed_at = self.started_ids, time.monotonic()
        if self.job == "thumbs": self.started_ids = ""
        if self.job == "fill":
            fa = self.album_of(self.fill_id)
            if not ok: self.fill_paused_at = time.monotonic()
            elif fa: fa.filled = self.filled(fa.id, fa.updated, "grid")
            if ok and fa and "more" not in words and not fa.filled and not self.filled(fa.id, fa.updated, "full"):
                self.fill_paused_at = time.monotonic()
            if ok and n > 0 and self.fill_id == self.cur_album and isinstance(top, AlbumScreen) and self.tsv_mtime() != self.photos_mtime:
                self.photos_load()
        elif self.job == "full" and isinstance(top, View): top.arrived()
        if isinstance(top, ImagesHome): top.settle()
        elif self.shows_pics(top) and (self.job != "fill" or (n > 0 and self.page_waits)):
            self.pic_redraw_soon()
        elif self.job == "fill" and isinstance(top, GalleryScreen):
            top.status_repaint()
        self.kick()

    def start(self, what, args):
        self.job, self.started_args, self.busy = what, args, True
        if what == "list": self.listed_at = time.monotonic()   # (not asked again by a tick while it runs)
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
            a, self.started_ids, self.want_thumbs = ["get", "thumb"] + self.want_thumbs.split(), self.want_thumbs, ""
            self.note_sizes()
            self.start("thumbs", a)
        elif self.want_list:
            self.want_list = False
            self.start("list", [])
        elif self.want_ahead:
            a, self.want_ahead = ["get", "1072", self.want_ahead], ""
            self.start("full", a)
        elif time.monotonic() - self.fill_paused_at > 60 and self.listed_at > 0 and not self.studio_busy:
            # (the background fill only after this open's list, and not ahead of the studio's first requests)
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
        if r == "auth": return "ABVStudio refused the key — tap to fix"
        if r == "config": return "No API key — tap to set up"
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


# ---- Images Home: Agent-style ([ + Create ] | [ ★ Favorites ] -> Recent batches › -> Gallery › + recent mosaic) -----
class ImagesHome(Screen):
    name, ticks = "photos", True

    def enter(self):
        L = self.app.L
        os.makedirs(L.pdir(), exist_ok=True)
        L.load_studio_cache()
        L.apage = 0
        if not L.recent_items:
            L.albums_load()
        L.was_online = self.app.wifi()[1]
        self.rcells, self.rfirst = [], [0]
        self.recent_mode = "recent"   # "recent" | "albums"
        self.take_view()
        if not self.app.preview:
            self.app.after_frame(self._post_enter)

    def _post_enter(self):
        L = self.app.L
        if L.albums_key is None:
            L.albums_load()
        if L.was_online: self.refresh()
        else: L.ask_list()   # (when Wi-Fi comes)

    # ---- what the screen shows: the view updates from new data only once it has settled, so the UI doesn't flash and
    # shift right under a tap. Home opens on cached data; updates from ABVStudio wait until the first page's pictures
    # are fetched (decoded ahead and cached by rossini for future opens) and the screen has been idle for SETTLE_IDLE s,
    # then swap in a single redraw.
    SETTLE_IDLE, SETTLE_WAIT = 2.0, 20.0

    def take_view(self):
        L = self.app.L
        self.view_recent, self.view_batches = list(L.recent_items[:24]), list(L.batches)
        self.view_status = self.status_key()
        self.fresh_at = self.swap_at = 0.0
        self.drawn_missing = set()

    def status_key(self):
        st = self.app.L.status_line()
        return "" if st == "Syncing…" else st   # (a sync starting and ending isn't worth a refresh)

    @staticmethod
    def recent_key(items): return [(it.get("id"), bool(it.get("starred")), it.get("vote") or 0) for it in items[:24]]

    @staticmethod
    def batches_key(bs):
        return [(b.get("id"), b.get("title"), b.get("done"), b.get("total"), b.get("active"), b.get("cover_take_id"),
                 b.get("group_count")) for b in bs[:2]] + [len(bs)]

    def newer(self):
        L = self.app.L
        return (self.recent_key(L.recent_items) != self.recent_key(self.view_recent)
                or self.batches_key(L.batches) != self.batches_key(self.view_batches)
                or self.status_key() != self.view_status
                or any(L.have("grid", i) for i in self.drawn_missing))

    def mosaic_y(self, batches):   # (where the mosaic starts: as draw() lays the screen out)
        y = HEADER_H + 14 + 74.0 + 18
        if batches: y += 36 + len(batches[:2]) * 72.0 + 8
        return y + 40

    def cells_of(self, recent, batches):   # (the first page's [(id, x, y, w, h)] for RECENT under BATCHES)
        items = recent[:24]
        y0 = self.mosaic_y(batches)
        if not items or DH - 14 - y0 < 90: return []
        cells, _ = mosaic([(it.get("width") or 4) / max(1, it.get("height") or 3) for it in items], y0, DH - 14 - y0)
        return [(items[k].get("id"), c[0], c[1], c[2], c[3]) for k, c in enumerate(cells) if c[4] == 0]

    def settle(self):
        L = self.app.L
        if self.app.top() is not self or not self.newer():
            self.fresh_at = self.swap_at = 0.0
            return
        now = time.monotonic()
        if not self.fresh_at: self.fresh_at = now
        new = self.cells_of(L.recent_items, L.batches)
        covers = [b.get("cover_take_id") for b in L.batches[:2] if b.get("cover_take_id")]
        missing = [c[0] for c in new if not L.have("grid", c[0])] + [i for i in covers if not L.have("grid", i)]
        if missing and now - self.fresh_at < self.SETTLE_WAIT:   # (its pictures first: one change, not a few)
            L.want_pics(missing, 24)
            return
        if self.app.idle_for() < self.SETTLE_IDLE: return
        if not self.swap_at:   # (decoded ahead, so the swap's redraw doesn't hold the screen)
            ahead = [(L.pic_path("grid", i), x, y, w, h) for i, x, y, w, h in new if L.have_real("grid", i)]
            ahead += [(L.pic_path("grid", i), 0, 0, 50, 50) for i in covers if L.have_real("grid", i)]
            self.app.preload(ahead)
            self.swap_at = now + 0.4 + 0.06 * len(ahead)
            return
        if now < self.swap_at: return
        self.take_view()
        self.app.redraw(RD_FAST)

    def refresh(self):
        """What the screen shows first: the studio's batches and recent pictures (three requests at once), then their
        thumbnails, then the gallery's sync (queued votes, the albums' list), which only Gallery's count waits for."""
        self.app.L.refresh_studio(on_done=self.studio_came, on_recent=self.recent_came)

    def recent_came(self):   # (the newest pictures asked for at once, while the batches and capabilities come)
        self.ask_pics()
        self.settle()

    def studio_came(self):
        self.ask_pics(then_list=True)
        self.settle()

    def ask_pics(self, then_list=False):   # (what this screen shows or will: batches' covers, the mosaic's first page)
        L = self.app.L
        if self.app.top() is self:
            ids = [b.get("cover_take_id") for b in (L.batches[:2] + self.view_batches[:2])]
            ids += [c[0] for c in self.cells_of(L.recent_items, L.batches)]
            mode, items = self._mosaic_items()
            n0 = sum(1 for c in self.rcells if c[4] == 0) or 12
            ids += [it.get("id") for it in items[:n0]] if mode == "recent" else [a.cover for a in items[:n0]]
            L.want_pics(ids, 32)
        if then_list: L.ask_list()

    def resume(self):   # (back from another screen: it's drawn anew anyway, so the newest is shown)
        L = self.app.L
        L.albums_load()
        self.take_view()
        if self.app.wifi()[1]:
            L.refresh_studio(on_done=self.settle)

    def have_shots(self):
        return self.app.L.has_shots_fast()

    def _mosaic_items(self):
        L = self.app.L
        if self.view_recent:
            return "recent", self.view_recent[:24]
        return "albums", [L.albums[k] for k in L.shown[:16]]

    def _layout_recent(self, y0):
        mode, items = self._mosaic_items()
        self.recent_mode = mode
        if not items or DH - 14 - y0 < 90:
            self.rcells, self.rfirst = [], [0]
            return
        if mode == "recent":
            asps = [(it.get("width") or 4) / max(1, it.get("height") or 3) for it in items]
        else:
            asps = [self.app.L.cover_aspect(a) for a in items]
        self.rcells, self.rfirst = mosaic(asps, y0, DH - 14 - y0)

    def draw(self, d):
        L = self.app.L
        w = DW - 2 * MARGIN
        d.clear(WHITE)
        btns = ([("Shots", HOT_RIGHT)] if self.have_shots() else []) + [("localsend", HOT_LOCALSEND)]
        d.header_n("Images", btns)

        # ---- Top Hero Row: [ + Create ]  |  [ ★ Favorites ] ----
        y = HEADER_H + 14
        hb = 74.0
        hw = (w - 14.0) / 2.0
        # + Create (solid primary)
        d.round_rect(MARGIN, y, hw, hb, 18, BLACK)
        d.text_box(SEMI, 13.0, MARGIN + 12, y, hw - 24, hb, CENTRE, WHITE, "+ Create")
        d.hot(200, MARGIN, y, hw, hb, 18)
        # ★ Favorites (outlined)
        fx = MARGIN + hw + 14.0
        d.round_rect(fx, y, hw, hb, 18, WHITE)
        d.round_frame(fx, y, hw, hb, 18, 2.2, BLACK)
        d.text_box(SEMI, 13.0, fx + 12, y, hw - 24, hb, CENTRE, BLACK, "★ Favorites")
        d.hot(201, fx, y, hw, hb, 18)
        y += hb + 18

        # ---- Optional Recent Batches strip (up to 2 compact rows, like Agent's "Recent chats ›") ----
        self.drawn_missing = set()
        batches = self.view_batches
        if batches:
            d.text_box(SEMI, 10.5, MARGIN, y, w - 120, 32, LEFT, BLACK, "Recent batches")
            d.text_box(SEMI, 9.2, DW - MARGIN - 120, y, 120, 32, RIGHT, DARK, "All (%d) ›" % len(batches))
            d.hot_plain(205, MARGIN, y - 4, w, 38)
            y += 36
            bh = 64.0
            for i, b in enumerate(batches[:2]):
                by = y + i * (bh + 8.0)
                active = int(b.get("active") or 0)
                d.round_rect(MARGIN, by, w, bh, 12, WHITE)
                d.round_frame(MARGIN, by, w, bh, 12, 2.2 if active else 1.5, BLACK if active else GRAY)
                cid = b.get("cover_take_id") or ""
                if cid and L.have_real("grid", cid):
                    d.image(L.pic_path("grid", cid), MARGIN + 7, by + 7, 50, 50, 0, None)
                else:
                    if cid: self.drawn_missing.add(cid)
                    d.round_rect(MARGIN + 7, by + 7, 50, 50, 8, PALE)
                    d.text_box(SEMI, 8.5, MARGIN + 7, by + 7, 50, 50, CENTRE, DARK, "…" if active else "★")
                tx = MARGIN + 68
                title = self.app.fit_text(b.get("title") or "Untitled", SEMI, 10.5, DW - MARGIN - tx - 86)
                d.text_box(SEMI, 10.5, tx, by + 7, DW - MARGIN - tx - 86, 26, LEFT, BLACK, title)
                gc = int(b.get("group_count") or 1)
                done, tot = int(b.get("done") or 0), int(b.get("total") or 0)
                sub = "%d %s · %d/%d" % (gc, "prompt" if gc == 1 else "prompts", done, tot)
                if active:
                    eta = fmt_eta(b.get("est_remaining_s"))
                    sub += (" · " + eta) if eta else " running"
                if b.get("pending"): sub = b.get("status_text") or "Qwen4 writing the prompts…"   # (a sending)
                d.text_box(SANS, 8.6, tx, by + 35, DW - MARGIN - tx - 86, 22, LEFT, DARK, sub)
                d.text_box(SEMI, 9.0, DW - MARGIN - 80, by, 68, bh, RIGHT, BLACK if active else DARK,
                           "Live ›" if active else "Open ›")
                d.hot(220 + i, MARGIN, by, w, bh, 12)
            y += len(batches[:2]) * (bh + 8.0) + 8

        # ---- Gallery › Header + Packed Mosaic of Recent Images ----
        st_err = self.view_status = self.status_key()   # (not "Syncing…": the Home would say it after it's over)
        d.text_box(SEMI, 10.8, MARGIN, y, 220, 34, LEFT, BLACK, "Gallery ›")
        d.hot_plain(206, MARGIN, y - 4, 240, 40)
        if st_err:
            d.text_box(SANS, 8.5, MARGIN + 230, y + 2, w - 230, 30, RIGHT, DARK,
                       self.app.fit_text(st_err, SANS, 8.5, w - 230))
            d.hot_plain(HOT_STATUS, MARGIN + 230, y - 4, w - 230, 40)
        else:
            cnt = L.albums_count_fast()
            cnt_lbl = "%d albums ›" % cnt if cnt else "Albums ›"
            d.text_box(SEMI, 9.2, DW - MARGIN - 180, y + 2, 180, 30, RIGHT, DARK, cnt_lbl)
            d.hot_plain(206, DW - MARGIN - 180, y - 4, 180, 40)
        y += 40

        self._layout_recent(y)
        mode, items = self._mosaic_items()
        if not items:
            if L.result in ("config", "auth"):
                d.round_rect(MARGIN, y + 8, w, 250, 14, PALE)
                msg = ("ABVStudio refused the API key.\n\nTap below to LocalSend a new key from your phone or computer."
                       if L.result == "auth" else
                       "No ABVStudio API key set up yet.\n\nTap below to LocalSend your key from your phone or computer.")
                d.text_wrap(SANS, 10.5, MARGIN + 24, y + 32, w - 48, 5, 0, CENTRE, DARK, msg)
                d.button(207, MARGIN + 80, y + 174, w - 160, 64, "Set up in Providers", True)
                return
            d.round_rect(MARGIN, y + 8, w, 200, 14, PALE)
            d.text_wrap(SANS, 10.5, MARGIN + 24, y + 40, w - 48, 5, 0, CENTRE, DARK,
                        "No images yet.\n\nTap + Create above to speak an idea or draw a rough sketch.")
            return

        if mode == "recent":
            pid = lambda k: items[k]["id"]
            self.drawn_missing |= {pid(k) for k in range(len(self.rcells)) if self.rcells[k][4] == 0 and not L.have("grid", pid(k))}
            L.page_waits = bool(self.drawn_missing)
            def mark_r(idx, c):
                it = items[idx]
                if L.is_starred(it["id"], it.get("starred", False)):
                    star_badge(d, f32(c[0] + 20), f32(c[1] + 20), True)
                if it.get("vote"):
                    vote_mark(d, f32(f32(c[0] + c[2]) - 20), f32(c[1] + 20), it["vote"])
            L.cell_ops(d, self.rcells, self.rfirst, 0, pid, lambda k: "…", mark_r)
        else:
            cover = lambda k: items[k].cover
            self.drawn_missing |= {items[k].cover for k in range(len(self.rcells))
                                   if self.rcells[k][4] == 0 and items[k].cover and not L.have("grid", items[k].cover)}
            L.page_waits = bool(self.drawn_missing)
            L.cell_ops(d, self.rcells, self.rfirst, 0, cover,
                       lambda k: "…" if cover(k) and not L.have("grid", cover(k)) else L.short_title(items[k]))

    def event(self, e):
        L = self.app.L
        if e.type == "localsend":
            if self.app.take_received(e.data.get("files") or []):
                L.cur_album = RECV_ALBUM
                self.app.push(AlbumScreen)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.hot == HOT_LOCALSEND:
            self.app.localsend(kinds=["image"])
            return
        if e.hot == HOT_RIGHT and self.have_shots():
            L.cur_album = LOCAL_ALBUM
            self.app.push(AlbumScreen)
            return
        if e.hot == HOT_STATUS:
            if L.result in ("config", "auth"):
                self.app.open_providers()
                return
            L.ask_list()
            L.refresh_studio()
            self.app.redraw(RD_FAST)
            return
        if e.hot == 207:
            self.app.open_providers()
            return
        if e.hot == 200:
            su = _studio_ui()
            self.app.push(su.CreateScreen, su.CreateDraft("freeform", "photo_color"))
            return
        if e.hot == 201:
            self.app.push(FavoritesScreen)
            return
        if e.hot == 205:
            self.app.push(BatchesListScreen)
            return
        if e.hot == 206:
            self.app.push(GalleryScreen)
            return
        if 220 <= e.hot < 230:
            idx = e.hot - 220
            if idx < len(self.view_batches):
                b = self.view_batches[idx]
                self.app.push(_studio_ui().BatchScreen, b["id"], b)
            return
        mode, items = self._mosaic_items()
        if HOT_CARD0 <= e.hot < HOT_CARD0 + len(items):
            idx = e.hot - HOT_CARD0
            if mode == "recent":
                self.app.open_take_list(items, items[idx]["id"], title="Recent")
            else:
                L.cur_album = items[idx].id
                self.app.push(AlbumScreen)

    def tick(self):
        L = self.app.L
        on = self.app.wifi()[1]
        self.ask_pics()
        self.settle()
        if on and not L.was_online: self.refresh()
        elif on and not L.studio_busy and time.monotonic() - L.listed_at > 600:
            L.ask_list()
        else:
            L.kick()
        L.was_online = on   # (Wi-Fi's word in the header: settle() shows it, when the screen is left alone)


# ---- All Recent Batches Screen ---------------------------------------------------------------------------------------
class BatchesListScreen(Screen):
    name, ticks = "photos-batches", True
    PER = 7

    def __init__(self, app):
        Screen.__init__(self, app)
        self.page = 0

    def enter(self):
        if self.app.wifi()[1]:
            self.app.L.refresh_studio()

    def resume(self):
        if self.app.wifi()[1]:
            self.app.L.refresh_studio()

    def draw(self, d):
        L = self.app.L
        w = DW - 2 * MARGIN
        d.clear(WHITE)
        d.header("Recent Batches", "+ Create", HOT_RIGHT)
        if not L.batches:
            d.text_wrap(SANS, 11, MARGIN, HEADER_H + 120, w, 4, 0, CENTRE, DARK,
                        "No studio batches yet.\n\nTap + Create to generate your first set of prompt varieties.")
            return
        npages = max(1, (len(L.batches) + self.PER - 1) // self.PER)
        self.page = min(self.page, npages - 1)
        items = L.batches[self.page * self.PER : (self.page + 1) * self.PER]
        y = HEADER_H + 14
        bh = 104.0
        for i, b in enumerate(items):
            by = y + i * (bh + 10.0)
            active = int(b.get("active") or 0)
            d.round_rect(MARGIN, by, w, bh, 14, WHITE)
            d.round_frame(MARGIN, by, w, bh, 14, 2.4 if active else 1.6, BLACK if active else GRAY)
            cid = b.get("cover_take_id") or ""
            if cid and L.have_real("grid", cid):
                d.image(L.pic_path("grid", cid), MARGIN + 10, by + 10, 84, 84, 0, None)
            else:
                d.round_rect(MARGIN + 10, by + 10, 84, 84, 10, PALE)
                d.text_box(SEMI, 9.5, MARGIN + 10, by + 10, 84, 84, CENTRE, DARK, "…" if active else "Batch")
            tx = MARGIN + 106
            title = self.app.fit_text(b.get("title") or "Untitled", SEMI, 11.5, DW - MARGIN - tx - 86)
            d.text_box(SEMI, 11.5, tx, by + 10, DW - MARGIN - tx - 86, 28, LEFT, BLACK, title)
            gc = int(b.get("group_count") or 1)
            done, tot = int(b.get("done") or 0), int(b.get("total") or 0)
            sub = "%d %s · %d/%d ready" % (gc, "prompt" if gc == 1 else "prompts", done, tot)
            if active:
                eta = fmt_eta(b.get("est_remaining_s"))
                if eta:
                    sub += " · " + eta
            if b.get("pending"): sub = b.get("status_text") or "Qwen4 writing the prompts…"   # (a sending)
            d.text_box(SANS, 9.0, tx, by + 42, DW - MARGIN - tx - 20, 22, LEFT, DARK, sub)
            if active and tot > 0:
                d.progress_bar(tx, by + 74, DW - MARGIN - tx - 18, 8, done / float(tot))
            else:
                d.text_box(SANS, 8.2, tx, by + 68, DW - MARGIN - tx - 20, 22, LEFT, GRAY, b.get("project_name") or "")
            d.text_box(SEMI, 9.0, DW - MARGIN - 80, by + 12, 68, 26, RIGHT, BLACK if active else DARK, "Live" if active else "Open ›")
            d.hot(100 + i, MARGIN, by, w, bh, 14)
        if npages > 1:
            d.pager(PAGER_Y, self.page, npages)

    def tick(self):
        self.app.L.kick()

    def event(self, e):
        L = self.app.L
        npages = max(1, (len(L.batches) + self.PER - 1) // self.PER)
        if e.type == "tap" and e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.type == "tap" and e.hot == HOT_RIGHT:
            su = _studio_ui()
            self.app.push(su.CreateScreen, su.CreateDraft("freeform", "photo_color"))
            return
        p = slate.pager_event(e, self.page, npages, PG_POP)
        if p is not None:
            if p >= 0 and p != self.page:
                self.page = p
                self.app.redraw(RD_FAST)
            return
        if e.type == "tap" and 100 <= e.hot < 100 + self.PER:
            idx = self.page * self.PER + (e.hot - 100)
            if idx < len(L.batches):
                b = L.batches[idx]
                self.app.push(_studio_ui().BatchScreen, b["id"], b)


# ---- Favorites & Cross-Canvas Asset Browser Screen -------------------------------------------------------------------
class FavoritesScreen(Screen):
    name, ticks = "photos-favorites", True

    def enter(self):
        self.fav_scope = "starred"
        self.fav_kind = ""
        self.fav_tag = ""
        self.fav_query = ""
        self.fav_page = 0
        self.fav_loading = False
        self.fav_err = ""
        self.fcells, self.ffirst = [], [0]
        self._fav_layout()
        self._load_favorites()

    def resume(self):
        if self.app.wifi()[1]:
            self._load_favorites()

    def _fav_layout(self):
        items = self.app.L.fav_items
        y0 = HEADER_H + 108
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
                    if it.get("starred"):
                        L.star_map[it["id"]] = True
                self.fav_page = 0
                self._fav_layout()
                L.ask_ids(self.fcells, self.ffirst, self.fav_page, lambda k: L.fav_items[k]["id"])
            else:
                self.fav_err = err or "Offline"
            if self.app.top() is self:
                self.app.redraw(RD_FAST)
        L.ensure_net().studio_assets(params, got)

    def draw(self, d):
        L = self.app.L
        w = DW - 2 * MARGIN
        d.clear(WHITE)
        d.header("Favorites", "+ Create", HOT_RIGHT)
        y = HEADER_H + 10

        scopes = [("starred", "★ Starred"), ("liked", "Liked"), ("all", "All")]
        sw = 148
        for i, (sv, sl) in enumerate(scopes):
            pill(d, 240 + i, MARGIN + i * (sw + 8), y, sw, 40, sl, self.fav_scope == sv, pt=9.0)
        q_lab = ("Search: " + self.fav_query[:10]) if self.fav_query else "Search"
        pill(d, 245, DW - MARGIN - 166, y, 166, 40, q_lab, bool(self.fav_query), pt=9.0)
        y += 48

        chips = [("k:", "All"), ("k:character", "Char"), ("k:scene", "Scene"), ("k:prop", "Prop")]
        for t in L.studio_tags()[:4]:
            chips.append(("t:" + t["tag"], "#" + t["tag"]))
        x = MARGIN
        for i, (ck, cl) in enumerate(chips):
            cw = max(72, min(140, self.app.text_w(SEMI, 8.5, cl) + 22))
            if x + cw > DW - MARGIN:
                break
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
            if not L.have("grid", pid(k)):
                L.page_waits = True
            k += 1
        def mark_fav(idx, c):
            it = L.fav_items[idx]
            if L.is_starred(it["id"], it.get("starred", False)):
                star_badge(d, f32(c[0] + 22), f32(c[1] + 22), True)
            if it.get("vote"):
                vote_mark(d, f32(f32(c[0] + c[2]) - 22), f32(c[1] + 22), it["vote"])
        L.cell_ops(d, self.fcells, self.ffirst, self.fav_page, pid, lambda k: "…", mark_fav)
        if len(self.ffirst) > 1:
            d.pager(PAGER_Y, self.fav_page, len(self.ffirst))

    def tick(self):
        L = self.app.L
        if self.app.top() is self and L.fav_items:
            L.ask_ids(self.fcells, self.ffirst, self.fav_page, lambda k: L.fav_items[k]["id"])
        L.kick()

    def event(self, e):
        L = self.app.L
        if e.type == "localsend":
            if self.app.take_received(e.data.get("files") or []):
                L.cur_album = RECV_ALBUM
                self.app.push(AlbumScreen)
            return
        if e.type == "tap" and e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.type == "tap" and e.hot == HOT_LOCALSEND:
            self.app.localsend(kinds=["image"])
            return
        if e.type == "tap" and e.hot == HOT_RIGHT:
            su = _studio_ui()
            self.app.push(su.CreateScreen, su.CreateDraft("freeform", "photo_color"))
            return
        p = slate.pager_event(e, self.fav_page, len(self.ffirst), PG_POP)
        if p is not None:
            if p >= 0 and p != self.fav_page:
                self.fav_page = p
                L.ask_ids(self.fcells, self.ffirst, self.fav_page, lambda k: L.fav_items[k]["id"])
                self.app.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if 240 <= e.hot < 243:
            self.fav_scope = ["starred", "liked", "all"][e.hot - 240]
            self._load_favorites()
            self.app.redraw(RD_FAST)
            return
        if e.hot == 245:
            def set_q(txt):
                self.fav_query = txt
                self._load_favorites()
            self.app.push(_studio_ui().PromptEditScreen, "Search Images", self.fav_query, set_q, "Search by tag, asset name, or prompt.", True)
            return
        if 250 <= e.hot < 262:
            chips = [("k:", "All"), ("k:character", "Char"), ("k:scene", "Scene"), ("k:prop", "Prop")]
            for t in L.studio_tags()[:4]:
                chips.append(("t:" + t["tag"], "#" + t["tag"]))
            idx = e.hot - 250
            if idx < len(chips):
                ck = chips[idx][0]
                if ck.startswith("k:"):
                    self.fav_kind, self.fav_tag = ck[2:], ""
                else:
                    self.fav_tag, self.fav_kind = ("" if self.fav_tag == ck[2:] else ck[2:]), ""
                self._load_favorites()
                self.app.redraw(RD_FAST)
            return
        if HOT_CARD0 <= e.hot < HOT_CARD0 + len(L.fav_items):
            chosen = L.fav_items[e.hot - HOT_CARD0]["id"]
            self.app.open_take_list(L.fav_items, chosen, title="Favorites")


# ---- Gallery (All ABVStudio Albums / Lab Tests / Screenshots) --------------------------------------------------------
class GalleryScreen(Screen):
    name, ticks = "photos-gallery", True

    def enter(self):
        L = self.app.L
        L.albums_load()
        self.status_x = DW - MARGIN - 200

    def resume(self):
        self.app.L.albums_load()

    def have_shots(self):
        return self.app.L.has_shots_fast()

    def status_text(self):
        L = self.app.L
        st = L.status_line()
        if st:
            return st
        nf = sum(1 for k in L.shown if L.albums[k].filled)
        if L.albums and nf < len(L.shown) and self.app.wifi()[1]:
            return "Saving %d/%d" % (nf, len(L.shown))
        if L.albums:
            return "%d album%s" % (len(L.shown), "" if len(L.shown) == 1 else "s")
        return ""

    def status_repaint(self):
        self.app.redraw(RD_QUIET)
        self.app.update(MARGIN + 340, HEADER_H + 8, DW - MARGIN - (MARGIN + 340), 42, "GL16", False)

    def draw(self, d):
        L = self.app.L
        d.clear(WHITE)
        d.header_n("Gallery", [("+ Create", HOT_RIGHT), ("localsend", HOT_LOCALSEND)])
        y = HEADER_H + 10
        pill(d, 270, MARGIN, y, 152, 38, "All Albums", L.gallery_sub == 0, pt=9.0)
        pill(d, 271, MARGIN + 160, y, 144, 38, "Lab Tests", L.gallery_sub == 1, pt=9.0)
        sx = MARGIN + 312
        if self.have_shots():
            pill(d, 272, sx, y, 168, 38, "Screenshots", False, pt=9.0)
            sx += 176
        pill(d, 273, sx, y, 132, 38, "Received", False, pt=9.0)   # (always: it is also where pictures are asked for)
        sx += 140
        st = self.status_text()
        if st:
            d.text_box(SANS, 8.5, sx, y, DW - MARGIN - sx, 38, RIGHT, DARK,
                       self.app.fit_text(st, SANS, 8.5, max(80, DW - MARGIN - sx)))
            d.hot_plain(HOT_STATUS, sx, y, max(80, DW - MARGIN - sx), 40)

        if not L.shown:
            d.text_wrap(SANS, 12, MARGIN, y + 80, DW - 2 * MARGIN, 8, 0, LEFT, DARK,
                        "No albums yet.\n\nImages created here or on ABVStudio appear as albums once synced."
                        if not L.albums else "No lab test albums yet. Tap All Albums to see every canvas.")
            return
        L.albums_layout()
        L.apage = min(L.apage, len(L.afirst) - 1)
        cover = lambda k: L.albums[L.shown[k]].cover
        L.page_waits = False
        k = L.afirst[L.apage]
        while k < len(L.acells) and L.acells[k][4] == L.apage:
            a = L.albums[L.shown[k]]
            if a.cover and not L.have("grid", a.cover):
                L.page_waits = True
            k += 1
        L.cell_ops(d, L.acells, L.afirst, L.apage, cover,
                   lambda k: "…" if cover(k) and not L.have("grid", cover(k)) else L.short_title(L.albums[L.shown[k]]))
        if len(L.afirst) > 1:
            d.pager(PAGER_Y, L.apage, len(L.afirst))

    def tick(self):
        L = self.app.L
        if self.app.top() is self and L.shown:
            L.albums_layout()
            L.ask_ids(L.acells, L.afirst, L.apage, lambda k: L.albums[L.shown[k]].cover)
            L.preload_page(L.acells, L.afirst, L.apage + 1, lambda k: L.albums[L.shown[k]].cover)
        L.kick()

    def event(self, e):
        L = self.app.L
        if e.type == "localsend":
            if self.app.take_received(e.data.get("files") or []):
                L.cur_album = RECV_ALBUM
                self.app.push(AlbumScreen)
            return
        if e.type == "tap" and e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.type == "tap" and e.hot == HOT_LOCALSEND:
            self.app.localsend(kinds=["image"])
            return
        if e.type == "tap" and e.hot == HOT_RIGHT:
            su = _studio_ui()
            self.app.push(su.CreateScreen, su.CreateDraft("freeform", "photo_color"))
            return
        L.albums_layout()
        p = slate.pager_event(e, L.apage, len(L.afirst), PG_POP)
        if p is not None:
            if p >= 0 and p != L.apage:
                L.apage = p
                self.app.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_STATUS:
            L.ask_list()
            self.app.redraw(RD_FAST)
            return
        if e.hot in (270, 271):
            L.gallery_sub, L.apage = e.hot - 270, 0
            L.albums_load()
            self.app.redraw(RD_FULL)
            return
        if e.hot == 272 and self.have_shots():
            L.cur_album = LOCAL_ALBUM
            self.app.push(AlbumScreen)
            return
        if e.hot == 273:
            L.cur_album = RECV_ALBUM
            self.app.push(AlbumScreen)
            return
        if HOT_CARD0 <= e.hot < HOT_CARD0 + len(L.shown):
            L.cur_album = L.albums[L.shown[e.hot - HOT_CARD0]].id
            self.app.push(AlbumScreen)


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
        recv = L.cur_album == RECV_ALBUM
        hdr = a.fit_text(L.short_title(al) if al else "Received" if recv else "Album", SEMI, 14, DW - 2 * MARGIN - 160)
        d.header(hdr, "+ Receive" if recv else None if L.is_local() else "+ Create", HOT_RIGHT if recv or not L.is_local() else 0)
        st = "" if L.is_local() else L.status_line()
        up = sum(1 for p in L.photos if p.vote > 0)
        stars = sum(1 for p in L.photos if L.is_starred(p.id, p.starred))
        n = len(L.photos)
        if recv and L.recv_pending > 0:
            line = ("%d picture%s · importing…" % (n, "" if n == 1 else "s")) if n else (
                "Importing %d picture%s…" % (L.recv_pending, "" if L.recv_pending == 1 else "s"))
        else:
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
            L.page_waits = not n and not L.is_local()
            if recv:
                msg = ("Importing received picture%s…" % ("" if L.recv_pending == 1 else "s") if L.recv_pending > 0 else
                       "Pictures sent from your phone or computer are kept here. Tap + Receive, then send them "
                       "with the LocalSend app.")
                d.text_wrap(SANS, 11, MARGIN + 20, P_GRID_Y + 80, DW - 2 * MARGIN - 40, 5, 0, CENTRE, DARK, msg)
            elif n:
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
        if e.type == "localsend":   # (the LocalSend card closed: what came is made ours, then shown)
            self.app.take_received(e.data.get("files") or [])
            return
        if e.type == "tap" and e.hot == HOT_RIGHT and L.cur_album == RECV_ALBUM:
            self.app.localsend(kinds=["image"])
            return
        if e.type == "tap" and e.hot == HOT_RIGHT and not L.is_local():
            al = L.album_of(L.cur_album)
            su = _studio_ui()
            dr = su.CreateDraft("freeform", "photo_color", project_name=al.title if al else "")
            dr.project_id = L.cur_album if al else ""
            dr.auto_project = not (dr.project_id or dr.project_name)
            self.app.push(su.CreateScreen, dr); return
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
 HOT_R_TAG, HOT_R_CANCEL, HOT_V_USE) = range(1, 19)
HOT_LIN_PARENT0 = 40
HOT_LIN_CHILD0 = 60
SLEEP_ROW = 80.0


class View(Screen):
    name, ticks = "photos-view", True

    def enter(self):
        L = self.app.L
        self.chrome, self.info_on, self.refine_on = True, False, False
        self.using = ""   # a local picture on its way to ABVStudio (Use)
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
            dw_, uw, iw = 140, 110, 100
            tot_w = nw + dw_ + uw + iw + 3 * gap
            x = (DW - tot_w) / 2
            d.round_rect(x, by + 10, nw, bh - 20, (bh - 20) / 2, WHITE)
            d.round_frame(x, by + 10, nw, bh - 20, (bh - 20) / 2, 1.5, GRAY)
            d.text_box(SEMI, 9.5, x, by + 10, nw, bh - 20, CENTRE, BLACK, n)
            x += nw + gap
            self.bar_button(d, HOT_V_DEL, x, by, dw_, bh, "Delete", False, pt=11.0)
            x += dw_ + gap
            self.bar_button(d, HOT_V_USE, x, by, uw, bh, "Sending\u2026" if self.using == q.id else "Use", self.using == q.id, pt=11.0)
            x += uw + gap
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
        payload = {"step_cache": step_cache} if step_cache > 0 else {}
        def done(ok, data, err):
            if ok and isinstance(data, dict):
                self.app.L.remember_batch(data)
                self.app.push(_studio_ui().BatchScreen, data["id"], data)
            else:
                self.app.toast("Could not finish", err or "")
                self.app.redraw(RD_FAST)
        self.app.L.ensure_net().studio_finish(q.id, payload, done)

    def _upscale(self):
        q = self._cur()
        if not q: return
        self.refine_on = False
        def done(ok, data, err):
            if ok and isinstance(data, dict):
                self.app.L.remember_batch(data)
                self.app.push(_studio_ui().BatchScreen, data["id"], data)
            else:
                self.app.toast("Could not upscale", err or "")
                self.app.redraw(RD_FAST)
        self.app.L.ensure_net().studio_upscale(q.id, {"scale": 2}, done)

    def _do_delete(self):
        L = self.app.L
        q = self._cur()
        if not q or not local_pic(q.id): return
        orig = L.local_source(q.id)[0]
        try: os.unlink(L.pic_path("full", q.id))
        except OSError: self.app.logm("photos: %s not deleted" % q.id); self.app.redraw(RD_FAST); return
        if recv_pic(q.id):   # (as it came, and its line in the index)
            try: os.unlink(orig)
            except OSError: pass
            L.recv_index().pop(q.id, None); L.recv_save()
        L.albums_key = None
        self.app.logm("photos: %s %s deleted" % ("received picture" if recv_pic(q.id) else "screenshot", q.id))
        L.photos_load()
        if not L.photos: self.app.pop(); return
        L.view_i = min(L.view_i, len(L.photos) - 1)
        self.load()
        self.app.redraw(RD_FULL)

    def _use_local(self):
        """A picture of the Kindle's own as a reference for a new image: sent to ABVStudio once (it becomes a take
        there), then Create opens with it, as Refine › Compose does for ABVStudio's own."""
        L, a = self.app.L, self.app
        q = self._cur()
        if not q or not local_pic(q.id) or self.using: return
        path, name, tid = L.local_source(q.id)
        title = os.path.splitext(name)[0][:60] or "Picture"

        def compose(take_id):
            su = _studio_ui()
            a.push(su.CreateScreen, su.CreateDraft("scene_compose", "photo_color", refs=[{"take_id": take_id, "title": title, "kind": "reference"}]))
        if tid: compose(tid); return
        if not a.wifi()[1]: a.toast("Wi-Fi is off", "Sending a picture to ABVStudio needs it"); return
        try:
            with open(path, "rb") as f: data = f.read(UPLOAD_MAX + 1)
        except OSError: data = b""
        if not data or len(data) > UPLOAD_MAX: a.toast("This picture can't be sent", "It is missing, or over 24 MB"); return
        pid = q.id
        self.using = pid

        def done(ok, d_, err):
            self.using = ""
            take = (d_ or {}).get("take_id") if ok and isinstance(d_, dict) else ""
            a.logm("photos: %s %s" % (pid, "is take %s at ABVStudio" % take if take else "not sent: %s" % err))
            if take: L.local_uploaded(pid, take)
            if a.top() is not self: return
            if take: compose(take)
            else:   # (an older ABVStudio without POST /studio/uploads answers 405, "Method Not Allowed")
                a.toast("Could not send the picture", "ABVStudio needs its update first" if err in ("Not Found", "Method Not Allowed") else err or "")
                a.redraw(RD_FAST)
        a.logm("photos: sending %s to ABVStudio (%d bytes)" % (pid, len(data)))
        L.ensure_net().studio_upload(data, name, done)
        a.redraw(RD_FAST)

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
                su = _studio_ui()
                dr = su.CreateDraft("freeform", ri.get("style") or "photo_color",
                                    parent_take={"id": q.id, "title": ri.get("title") or q.caption or "Image"},
                                    project_name=ri.get("project_name") or "")
                dr.project_id = ri.get("project_id") or ""
                dr.auto_project = not (dr.project_id or dr.project_name)
                self.app.push(su.CreateScreen, dr); return
            if e.hot == HOT_R_COMPOSE:
                self.refine_on = False
                su = _studio_ui()
                ref = {"take_id": q.id, "title": ri.get("asset_name") or ri.get("title") or q.caption or "Asset",
                       "kind": ri.get("asset_kind") or "reference"}
                dr = su.CreateDraft("scene_compose", ri.get("style") or "photo_color", refs=[ref])
                self.app.push(su.CreateScreen, dr); return
            if e.hot == HOT_R_TAG:
                self.refine_on = False
                info_obj = ri or {"id": q.id, "starred": L.is_starred(q.id, q.starred), "title": q.caption,
                                  "tags": q.tags, "asset_kind": q.asset_kind, "asset_name": q.asset_name}
                self.app.push(_studio_ui().TagAssetScreen, info_obj, lambda d_: self.app.redraw(RD_FAST)); return
            self.refine_on = False
            self.app.redraw(RD_FLASH); return

        if e.hot == HOT_V_DEL and local_pic(q.id):
            kit.Confirm.ask(self.app, e, "Delete this picture?" if recv_pic(q.id) else "Delete this screenshot?",
                            "The image file is removed from the Kindle.", self._do_delete)
            return
        if e.hot == HOT_V_USE and local_pic(q.id): self._use_local(); return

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


def take_inbox(a):
    """What the system handed Images (slate's App(inbox=)): pictures sent to the LocalSend app in Settings
    ({"kind":"localsend","files":[NAME…]}: the files in inbox/localsend/). Made ours, the item gone."""
    for path, it in a.inbox_items():
        if it.get("kind") == "localsend" and isinstance(it.get("files"), list):
            a.take_received([os.path.join(a.inbox_dir(), "localsend", os.path.basename(str(n))) for n in it["files"]])
        else: slate.log("photos: an inbox item that isn't pictures (%s): dropped" % it.get("kind", "?"))
        try: os.unlink(path)
        except OSError: pass


class ImagesApp(slate.App):
    def __init__(self):
        slate.App.__init__(self, "photos", ImagesHome, inbox=take_inbox)
        self.L = Lib(self)

    def take_received(self, paths):
        """Pictures that came by LocalSend (paths in inbox/localsend/) into the Received album: each kept as it came
        (received/orig/) and as a screen-sized JPEG beside it (image_shrink: decoded apart, colour on colour panels).
        What isn't a picture is deleted. The album shows them as each is ready. Returns how many were queued."""
        L = self.L
        rd = L.pdir(RECV_ALBUM)
        os.makedirs(os.path.join(rd, "orig"), exist_ok=True)
        W, H = self.hello.get("fb_w", 1072), self.hello.get("fb_h", 1448)
        stamp, n, started = time.strftime("%Y%m%d-%H%M%S"), 0, 0
        for src in paths:
            name = os.path.basename(src)
            ext = os.path.splitext(name)[1].lower()
            if ext not in RECV_EXT or not os.path.isfile(src):
                try: os.unlink(src)
                except OSError: pass
                continue
            while True:
                n += 1
                pid = "recv-%s-%02d" % (stamp, n)
                if pid not in L.recv_index() and not os.path.exists(os.path.join(rd, pid + ".jpg")): break
            orig = os.path.join(rd, "orig", pid + ext)
            try: os.replace(src, orig)
            except OSError: self.logm("photos: %s not kept" % name); continue

            def shrunk(v, err, pid=pid, orig=orig, name=name):
                L.recv_pending = max(0, L.recv_pending - 1)
                if not v:   # (not a picture after all)
                    self.logm("photos: %s isn't a picture (%s): dropped" % (name, err))
                    for f in (orig, os.path.join(rd, pid + ".jpg")):
                        try: os.unlink(f)
                        except OSError: pass
                    t = self.top()
                    if isinstance(t, AlbumScreen) and L.cur_album == RECV_ALBUM: self.redraw(RD_FAST)
                    return
                L.recv_index()[pid] = {"w": v["w"], "h": v["h"], "name": name[:120], "orig": os.path.basename(orig), "take_id": ""}
                L.recv_save()
                L.albums_key = None
                self.logm("photos: received %s as %s (%dx%d)" % (name, pid, v["w"], v["h"]))
                t = self.top()
                if isinstance(t, AlbumScreen) and L.cur_album == RECV_ALBUM: L.photos_load(); self.redraw(RD_FULL)
                elif isinstance(t, (GalleryScreen, ImagesHome)): L.albums_load(); self.redraw(RD_FAST)
            L.recv_pending += 1
            started += 1
            self.image_shrink(orig, os.path.join(rd, pid + ".jpg"), W, H, shrunk, 85)
        return started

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
    su = _studio_ui()
    a.push(su.CreateScreen, su.CreateDraft(tpl or "freeform", "photo_color"))


def goto_favorites(a):                # deep link photos:favorites
    a.push(FavoritesScreen)


def goto_gallery(a):                  # deep link photos:gallery
    a.push(GalleryScreen)
