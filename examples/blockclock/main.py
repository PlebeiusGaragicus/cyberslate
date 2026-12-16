"""
Bitcoin — the Block Clock (docs/guide/blockclock.md): Bitcoin's newest block height in outlined digits, its price in
dollars (the thousands a small gap, not a comma), how many sats a dollar buys, and the price's past years as a black
mountain filling the bottom (no axes, no labels). Python since 2026-11-29, pixel for pixel what app_blockclock.c drew
(git history has it; that file stays for Bitchit's build only). Also a sleep face (slate's App(sleep=…)): Apps ›
Utilities › Screensaver › Block Clock draws Face as the Kindle sleeps, and its four wakes a day fetch the numbers first
(sleep_sync). The example of an app with settings (kit.Settings), a sleep face and its own fetches, typed
throughout: read Data and BitcoinSettings first.

Data:   CYBERSLATE_HOME/cache/blockclock/: stats ("HEIGHT USD EPOCH", what the last fetch got), prices.txt ("EPOCH USD" a
        line, one close a day, the lookback's days, oldest first). The network is the app's own (app.https, since
        2026-11-29; blockclock-fetch.sh run as root until then): mempool.space's /blocks/tip/height and /v1/prices,
        and /v1/historical-price (hist.json, the daily history, ~800 KB). settings.conf's api= names another mempool
        (your own node's), https://mempool.space/api by default.
Fetch:  only when the numbers are over 5 hours old (on opening, or while open) or Refresh is tapped: then Wi-Fi on if
        it's off, the height and price once it's online, again in 20 s after a failure. The history comes with them
        at most weekly, or when the lookback (its Settings: 1–8 years, settings.conf "years=N"; Apps › hold
        Bitcoin › Settings, or blockclock:settings) wants more than the file has.
Touch:  hold a finger on the mountain: that day's price and its date ("2 years, 3 months ago"); slide along it; lift
        and the price now comes back. A thin line above the curve marks the day: the layer (A2 as the finger moves, one
        GL16 once it rests 0.35 s).
"""
import json
import math
import os
import time
from typing import Callable

import kit
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, MARGIN, RD_FAST, RD_FULL, RD_QUIET, RIGHT, SANS, SEMI,
                   STATUS_W, WHITE, Draw, Ev, Response, Screen, log)

API: str = "https://mempool.space/api"
STALE_S: int = 5 * 3600        # seconds: older numbers are fetched again
RETRY_S: int = 20              # seconds to wait after a failed fetch
HIST_MAX_AGE: int = 604800     # seconds: the mountain's history is fetched again weekly at most
MAX_YEARS: int = 8
BAND_H: float = 482.0          # design units (the screen is 758 x 1024): everything above the mountain
TOP_H: float = 84.0            # the top row: ✕, the status line, Refresh
DATE_BASE: float = 442.0       # the baseline of a held day's date
AGO_BASE: float = 477.0        # … and of "2 years ago" under it
MARK_GAP: float = 7.0          # the held day's marker ends this far above the curve
SCRUB_REST_S: float = 0.35     # seconds the finger rests before the held day is drawn cleanly
HOT_CLOSE, HOT_REFRESH, HOT_STATUS = 1, 2, 3   # the touch areas' ids

Done = Callable[[bool], None]  # called when a fetch ends: True if the numbers came


class BitcoinSettings(kit.Settings):
    """What the user chooses (kit draws the screen and keeps settings.conf)."""
    title = "Bitcoin settings"
    years: int = kit.Choice("Years of price shown", list(range(1, MAX_YEARS + 1)), default=4, heading="Price chart",
                            note=lambda y: "The last year's price, day by day" if y == 1 else "The last %d years' price, day by day" % y)
    api: str = kit.Value(API)   # another mempool's address (your own node's): set in settings.conf over SSH

    def changed(self, key: str, value: object) -> None:
        if key == "years":
            self.app.logm("blockclock: the mountain shows %d year%s" % (value, "" if value == 1 else "s"))
            self.app.D.load()   # (the prices kept, cut to the new lookback; a longer one is fetched when Bitcoin next opens)


class Data:
    """The numbers the screen shows, the files they are kept in, and the fetch's state (one per process: app.D)."""
    app: "Bitcoin"
    dir: str                 # app.data/cache: "stats" (HEIGHT USD EPOCH), "prices.txt" (EPOCH USD a line, a day each)
    height: int              # the newest block's height (0: nothing fetched yet)
    usd: float               # one bitcoin's price in dollars, now
    updated: int             # when height and usd were fetched (epoch seconds; 0: never)
    times: list[int]         # the mountain: each day's close, its time (epoch seconds), oldest first …
    prices: list[float]      # … and its price in dollars (the same length as times)
    hist_short: bool         # the history kept doesn't reach back as far as settings.years asks
    fetching: bool           # the height and price are being fetched
    hist_fetching: bool      # the price history is being fetched
    failed: bool             # the last fetch failed
    want: bool               # a fetch is due (the numbers are stale, or Refresh was tapped)
    last_try: float          # when the last fetch began (epoch seconds; 0: not yet)
    short_tried: bool        # a longer history was asked for once already (not again each time)

    def __init__(self, app: "Bitcoin") -> None:
        self.app = app
        self.dir = os.path.join(app.data, "cache")
        os.makedirs(self.dir, exist_ok=True)
        self.height, self.usd, self.updated = 0, 0.0, 0
        self.times, self.prices = [], []
        self.hist_short = False
        self.fetching = self.hist_fetching = self.failed = self.want = False
        self.last_try = 0
        self.short_tried = False
        self.load()

    def path(self, name: str) -> str: return os.path.join(self.dir, name)

    def years(self) -> int: return self.app.settings.years

    def load(self) -> None:
        """The kept files read: the numbers, and the closes of the last settings.years years."""
        try:
            h, u, t = open(self.path("stats")).read().split()[:3]
            self.height, self.usd, self.updated = int(h), float(u), int(t)
        except (OSError, ValueError):
            self.height, self.usd, self.updated = 0, 0.0, 0
        self.times, self.prices = [], []
        first, frm = 0, int(time.time()) - self.years() * 365 * 86400
        try:
            for l in open(self.path("prices.txt")):
                p = l.split()
                if len(p) < 2: break
                e, v = int(p[0]), float(p[1])
                if not first: first = e
                if e >= frm: self.times.append(e), self.prices.append(v)
        except (OSError, ValueError):
            pass
        self.hist_short = not first or first > frm + 30 * 86400

    def mtime(self, name: str) -> int:
        try: return int(os.stat(self.path(name)).st_mtime)
        except OSError: return 0

    # ---- fetching (app.https: the tip's height, then the prices) ----
    def fetch(self, done: Done | None = None) -> None:
        self.fetching, self.last_try = True, time.time()
        api = self.app.settings.api.rstrip("/")
        self.app.https(api + "/blocks/tip/height", lambda r: self.app.https(
            api + "/v1/prices", lambda r2: self.got_stats(r, r2, done), timeout=20) if r.ok else self.got_stats(r, None, done), timeout=20)

    def got_stats(self, r: Response, r2: Response | None, done: Done | None) -> bool:
        """The two answers (the height's, the price's): kept, or the failure noted. True: these are the first numbers."""
        self.fetching = False
        try: h = int(r.text.strip()) if r.ok else 0
        except ValueError: h = 0
        try: p = float(r2.json().get("USD", 0)) if r2 is not None and r2.ok else 0.0
        except (ValueError, AttributeError): p = 0.0
        if h <= 0 or p <= 0:
            why = r.error if not r.ok else (r2.error if r2 is not None and not r2.ok else "not numbers")
            self.app.logm("blockclock: fetch failed: %s" % why[:80])
            self.failed = True   # (still wanted: again in RETRY_S)
            if done: done(False)
            return False
        first = self.height <= 0
        self.height, self.usd, self.updated, self.failed, self.want = h, p, int(time.time()), False, False
        with open(self.path("stats"), "w") as f: f.write("%d %.2f %d\n" % (self.height, self.usd, self.updated))
        self.app.logm("blockclock: height %d, $%.0f" % (self.height, self.usd))
        self.app.wifi_do("note_online")
        if not self.hist_fetching and (not self.prices or time.time() - self.mtime("prices.txt") > HIST_MAX_AGE
                                       or (self.hist_short and not self.short_tried)):
            self.short_tried |= self.hist_short
            self.fetch_hist(done)
        elif done: done(True)
        return first

    def fetch_hist(self, done: Done | None = None) -> None:
        self.hist_fetching = True
        api = self.app.settings.api.rstrip("/")
        self.app.https(api + "/v1/historical-price?currency=USD", lambda r: self.got_hist(r.ok, done), save=self.path("hist.json"),
                       timeout=90, max_bytes=8 << 20)

    def got_hist(self, ok: bool, done: Done | None) -> None:
        """hist.json → prices.txt: one close a day, the lookback's, oldest first (60 at least, or the old is kept)."""
        self.hist_fetching = False
        hp = self.path("hist.json")
        try:
            if not ok or os.path.getsize(hp) < 1000: raise ValueError("too small")
            feed = json.load(open(hp))
        except (OSError, ValueError) as e:
            self.app.logm("blockclock: price history failed (%s)" % e)
            try: os.unlink(hp)
            except OSError: pass
            if done: done(True)   # (the numbers came: the history waits for the next time)
            return
        os.unlink(hp)
        cut, last_day, rows = int(time.time()) - self.years() * 365 * 86400, -1, []
        for r in feed.get("prices", []) if isinstance(feed, dict) else []:
            t, v = r.get("time"), r.get("USD")
            if not isinstance(t, int) or not isinstance(v, (int, float)) or t < cut or t // 86400 == last_day: continue
            last_day = t // 86400
            rows.append((t, float(v)))
        if len(rows) > 1 and rows[0][0] > rows[-1][0]: rows.reverse()
        if len(rows) >= 60:
            with open(self.path("prices.txt"), "w") as f: f.write("".join("%d %.2f\n" % r for r in rows))
        self.app.logm("blockclock: price history %d days%s" % (len(rows), "" if len(rows) >= 60 else " (too few: kept the old)"))
        if len(rows) >= 60:
            self.load()
            if not self.app.sleeping: self.app.redraw(RD_FULL)
        if done: done(True)

    # ---- the mountain's points: the closes, then the price now (at `updated`) ----
    def npts(self) -> int: return len(self.prices) + (1 if self.usd > 0 else 0)
    def pt_price(self, i: int) -> float: return self.prices[i] if i < len(self.prices) else self.usd

    def pt_time(self, i: int) -> int:
        if i < len(self.times): return self.times[i]
        t = self.updated if self.updated else int(time.time())
        return self.times[-1] + 1 if self.times and t <= self.times[-1] else t


def strip0(t: str) -> str:   # "04:05 PM" → "4:05 PM", "Oct 05, …" → "Oct 5, …"
    if t[:1] == "0": t = t[1:]
    while " 0" in t: t = t.replace(" 0", " ", 1)
    return t


def ago(t: int) -> str:   # how long before now T was, in the two largest calendar units: "2 years, 3 months ago"
    a, b = time.localtime(t), time.localtime()
    y, m, d = b.tm_year - a.tm_year, b.tm_mon - a.tm_mon, b.tm_mday - a.tm_mday
    back = 0
    while d < 0 and back < 3:   # (borrow the months before now's, their lengths)
        yy, mm = b.tm_year, b.tm_mon - back
        while mm < 1: mm += 12; yy -= 1
        last = time.localtime(time.mktime((yy, mm, 0, 12, 0, 0, 0, 0, -1)))   # (day 0: the month before's last day)
        m, d = m - 1, d + last.tm_mday
        back += 1
    if m < 0: y, m = y - 1, m + 12
    un, v, k = ("year", "month", "day"), (y, m, d), 0
    while k < 2 and v[k] <= 0: k += 1
    if v[k] <= 0: return "Today"
    o = "%d %s%s" % (v[k], un[k], "" if v[k] == 1 else "s")
    if k < 2 and v[k + 1] > 0: o += ", %d %s%s" % (v[k + 1], un[k + 1], "" if v[k + 1] == 1 else "s")
    return o + " ago"


class Main(Screen):
    """The screen (and, with sleeping set, the sleep face: no ✕, Refresh or status slot; no fetch)."""
    name = "blockclock"
    moves = True   # (down, move, up and hold: the finger on the mountain)
    app: "Bitcoin"
    scrub: bool          # a finger is held on the mountain
    scrub_i: int         # … on this point of it (an index into Data's points; -1: none)
    scrub_x: float       # … at this x
    last_move: float     # when the finger last moved (time.monotonic())
    rest_sent: bool      # the clean redraw after the finger came to rest was done
    nlayers: int         # held days drawn since the hold began (for the log)
    shown: str           # the status line as last drawn
    mn: float            # the mountain's price range, padded: its lowest …
    mx: float            # … and highest

    def enter(self) -> None:
        a = self.app
        D = a.D
        self.scrub, self.scrub_i, self.scrub_x, self.last_move, self.rest_sent = False, -1, 0.0, 0.0, True
        self.nlayers = 0
        self.shown = ""
        self.ticks = not a.sleeping
        if a.sleeping: return
        D.want = not D.updated or time.time() - D.updated > STALE_S
        if D.want: a.wifi_do("auto_on")
        if D.hist_short and not D.want and not D.hist_fetching: D.fetch_hist()

    # ---- drawing ----
    def status(self) -> str:
        D = self.app.D
        a, b = time.localtime(D.updated), time.localtime()
        t = strip0(time.strftime("%I:%M %p" if (a.tm_yday, a.tm_year) == (b.tm_yday, b.tm_year) else "%b %d, %I:%M %p", a))
        if D.fetching: return "Updating…"
        if D.want and D.failed: return "Couldn't update · retrying"
        if D.want and not self.app.wifi()[1]: return "Connecting to Wi-Fi…"
        if not D.updated: return "No data yet"
        return "Updated %s" % t

    def draw_top(self, d: Draw) -> None:
        if self.app.sleeping:
            self.shown = self.status()
            d.text_box(SANS, 10, MARGIN, 20, DW - 2 * MARGIN, 48, CENTRE, DARK, self.shown)
            return
        d.line(30, 30, 58, 58, 4, BLACK)
        d.line(30, 58, 58, 30, 4, BLACK)
        d.hot(HOT_CLOSE, 12, 12, 64, 64, 32)
        sx = DW - MARGIN - STATUS_W   # (the status slot at the top right, as a header's)
        d.status_slot(sx, 12, STATUS_W, 64)
        d.hot(HOT_STATUS, sx, 12, STATUS_W, 64, 18)
        bw = self.app.text_w(SEMI, 10, "Refresh") + 44
        bx = sx - 16 - bw
        d.small_button(HOT_REFRESH, bx, 16, bw, 56, "Refresh", 0)
        self.shown = self.status()
        d.text_box(SANS, 10, 90, 20, bx - 16 - 90, 48, RIGHT, DARK, self.shown)

    def outlined(self, d: Draw, s: str, base: float) -> None:   # the block height: white digits, a thick black outline (12 black copies around)
        a = self.app
        pt, r = 60.0, 5.0
        while pt > 30 and a.text_w(BOLD, pt, s) + 2 * r > DW - 2 * 40: pt -= 2
        w = a.text_w(BOLD, pt, s)
        x, y = (DW - w) / 2, base - a.ascent(BOLD, pt)
        for i in range(12):
            an = i * math.pi / 6
            d.text(BOLD, pt, x + r * math.cos(an), y + r * math.sin(an), BLACK, s)
        d.text(BOLD, pt, x, y, WHITE, s)

    def usd_text(self, d: Draw, v: float, pt: float, x: float, y: float, draw: bool) -> float:   # "$83 210": the thousands a gap of a sixth of a digit; its width
        a = self.app
        s = "%.0f" % v
        n = len(s)
        first = n % 3 or 3
        parts = ["$" + s[:first]] + [s[i:i + 3] for i in range(first, n, 3)]
        gap = a.text_w(BOLD, pt, "0") / 6
        w = (len(parts) - 1) * gap + sum(a.text_w(BOLD, pt, p) for p in parts)
        if draw:
            for p in parts: x = d.text(BOLD, pt, x, y, BLACK, p) + gap
        return w

    def price(self, d: Draw, v: float, base: float) -> None:   # centred; shrinks to fit
        pt = 54.0
        while self.usd_text(d, v, pt, 0, 0, False) > DW - 80 and pt > 30: pt -= 2
        self.usd_text(d, v, pt, (DW - self.usd_text(d, v, pt, 0, 0, False)) / 2, base - self.app.ascent(BOLD, pt), True)

    def sats_mark(self, d: Draw, cx: float, cy: float, h: float) -> None:   # the sats symbol: three bars and two stubs leaning 13.6°, H tall
        R = ((-3.58, -2.78, 3.58, -1.78), (-3.58, -0.5, 3.58, 0.5), (-3.58, 1.78, 3.58, 2.78),
             (-0.5, -5.65, 0.5, -3.93), (-0.5, 3.93, 0.5, 5.65))
        u, c, s = h / 11.3, math.cos(13.6 * math.pi / 180), math.sin(13.6 * math.pi / 180)
        for r in R:
            xs, ys, p = (r[0], r[2], r[2], r[0]), (r[1], r[1], r[3], r[3]), []
            for k in range(4): p += [cx + u * (xs[k] * c - ys[k] * s), cy + u * (xs[k] * s + ys[k] * c)]
            d.polygon(p, BLACK)

    def sats_line(self, d: Draw, v: float, base: float) -> None:   # "1189 [sats] / $1", one size, one baseline, centred
        a = self.app
        n = "%.0f" % (1e8 / v)
        pt = 17.0
        digit = a.cap_h(SANS, pt)
        sh = digit * 1.65
        sw, gap = sh * 0.737, pt * 0.75
        nw, tw = a.text_w(SANS, pt, n), a.text_w(SANS, pt, "/ $1")
        x = (DW - nw - gap - sw - gap - tw) / 2
        y = base - a.ascent(SANS, pt)
        d.text(SANS, pt, x, y, BLACK, n)
        self.sats_mark(d, x + nw + gap + sw / 2, base - digit / 2, sh)
        d.text(SANS, pt, x + nw + gap + sw + gap, y, BLACK, "/ $1")

    def range_(self) -> None:
        D = self.app.D
        n = D.npts()
        mn, mx = 1e18, 0.0
        for i in range(n):
            v = D.pt_price(i)
            mn, mx = min(mn, v), max(mx, v)
        pad = max((mx - mn) * 0.03, 1)
        self.mn, self.mx = mn - pad, mx + pad

    def pt_x(self, i: int) -> float:
        D = self.app.D
        t0, t1 = D.pt_time(0), D.pt_time(D.npts() - 1)
        return DW * (D.pt_time(i) - t0) / (t1 - t0) if t1 > t0 else 0

    def pt_y(self, i: int) -> float: return BAND_H + (DH - BAND_H) * (self.mx - self.app.D.pt_price(i)) / (self.mx - self.mn)

    def mountain(self, d: Draw) -> None:   # black below the line, full width, from BAND_H to the bottom
        n = self.app.D.npts()
        if n < 2: return
        self.range_()
        xy = [0, DH]
        for i in range(n): xy += [self.pt_x(i), self.pt_y(i)]
        d.polygon(xy + [DW, DH], BLACK)

    def num_top(self) -> float: return 222 + 5 + 3   # (the held day's band: under the height's outline. app_blockclock.c's began
    # at the price's ascent, 382 - ascent(BOLD, 54) - 8, which is above the height's baseline: its white cut off the
    # bottom of the height's digits while a day was held)

    def date_lines(self, d: Draw) -> None:   # the held close's date (as the sats line: SANS 17) and how long ago, centred
        a, D = self.app, self.app.D
        t = D.pt_time(self.scrub_i)
        s = time.strftime("%m / %d / %Y", time.localtime(t))
        g = "Now" if self.scrub_i >= len(D.prices) else ago(t)
        d.text(SANS, 17, (DW - a.text_w(SANS, 17, s)) / 2, DATE_BASE - a.ascent(SANS, 17), BLACK, s)
        d.text(SANS, 11, (DW - a.text_w(SANS, 11, g)) / 2, AGO_BASE - a.ascent(SANS, 11), BLACK, g)

    def held_numbers(self, d: Draw) -> None:   # the price, and the sats line or (held) the date
        D = self.app.D
        held = 0 <= self.scrub_i < D.npts()
        v = D.pt_price(self.scrub_i) if held else D.usd
        if v <= 0: return
        self.price(d, v, 382)
        if held: self.date_lines(d)
        else: self.sats_line(d, v, 452)

    def draw_numbers(self, d: Draw) -> None:
        if self.app.D.height <= 0: return
        self.outlined(d, "%d" % self.app.D.height, 222)
        self.held_numbers(d)

    def draw(self, d: Draw) -> None:
        D = self.app.D
        if self.scrub and D.npts() >= 2: self.scrub_i = self.nearest(self.scrub_x)
        elif self.scrub: self.scrub, self.scrub_i = False, -1
        d.clear(WHITE)
        self.draw_top(d)
        self.draw_numbers(d)
        if D.height <= 0: d.text_box(SANS, 14, MARGIN, 250, DW - 2 * MARGIN, 80, CENTRE, GRAY, "Block Clock")
        self.mountain(d)
        if self.app.sleeping: return
        with d.layer():   # the held day: the numbers band and the marker, redrawn as the finger moves (none held: an
            if self.scrub: self.scrub_layer(d)   # empty op, so rossini keeps this frame's scene for the layer)
            else: d.fill_rect(0, 0, 0, 0, WHITE)

    # ---- the finger on the mountain ----
    def nearest(self, x: float) -> int:
        n = self.app.D.npts()
        lo, hi = 0, n - 1
        while hi - lo > 1:
            m = (lo + hi) // 2
            if self.pt_x(m) <= x: lo = m
            else: hi = m
        return lo if x - self.pt_x(lo) <= self.pt_x(hi) - x else hi

    def scrub_layer(self, d: Draw) -> None:   # the band anew (white, its numbers) and the marker: a thin line to just above the curve
        nt = self.num_top()
        d.fill_rect(0, nt, DW, BAND_H - nt, WHITE)
        self.held_numbers(d)
        self.range_()
        cx, end = self.pt_x(self.scrub_i), self.pt_y(self.scrub_i) - MARK_GAP
        if end > BAND_H + 2: d.line(cx, BAND_H, cx, end, 2, BLACK)

    def mark_rect(self) -> tuple[float, float, float, float]:
        self.range_()
        cx, end = self.pt_x(self.scrub_i), self.pt_y(self.scrub_i) - MARK_GAP
        nt = self.num_top()
        return (0, nt, DW, max(end, BAND_H) - nt + 3)

    def event(self, e: Ev) -> None:
        a, D = self.app, self.app.D
        if a.sleeping: return
        if e.type == "layer": self.nlayers += 1; return   # (a held day drawn: rossini's timing, counted for the log)
        if e.type == "hold" and e.y0 > BAND_H and D.npts() >= 2 and D.height > 0:
            self.scrub, self.scrub_x, self.last_move, self.rest_sent = True, e.x0, time.monotonic(), False
            self.scrub_i, self.nlayers = self.nearest(e.x0), 0
            a.layer(self.scrub_layer)
            return
        if e.type == "move" and self.scrub:
            self.scrub_x, self.last_move = e.x, time.monotonic()
            i = self.nearest(e.x)
            if i != self.scrub_i:
                self.scrub_i, self.rest_sent = i, False
                a.layer(self.scrub_layer)
            return
        if e.type == "up" and self.scrub:
            log("scrub: %d frames, let go at %s" % (self.nlayers, time.strftime("%Y-%m-%d", time.localtime(self.app.D.pt_time(self.scrub_i)))))
            self.scrub, self.scrub_i = False, -1
            a.redraw(RD_QUIET)   # (the price now and the bare mountain, then one GL16 of the band and the marker's column)
            a.update(0, self.num_top(), DW, DH - self.num_top(), "GL16")
            return
        if e.type != "tap": return
        if e.hot == HOT_CLOSE: a.close()
        elif e.hot == HOT_STATUS: a.status_open()
        elif e.hot == HOT_REFRESH and not D.fetching:
            a.logm("blockclock: refresh")
            D.want, D.failed, D.last_try = True, False, 0
            a.wifi_do("auto_on")
            self.tick()

    def tick(self) -> None:   # a due fetch, once Wi-Fi is up (RETRY_S apart after a failure); the finger at rest; the status line
        a, D = self.app, self.app.D
        if self.scrub and not self.rest_sent and time.monotonic() - self.last_move > SCRUB_REST_S:
            self.rest_sent = True
            x, y, w, h = self.mark_rect()
            a.update(x, y, w, h, "GL16")
        now = time.time()
        if not D.want and not D.fetching and D.updated and now - D.updated > STALE_S:
            D.want = True
            a.wifi_do("auto_on")
        if D.want and not D.fetching and a.wifi()[1] and (not D.last_try or not D.failed or now - D.last_try >= RETRY_S):
            D.fetch(lambda ok: self.fetched())
        if self.status() != self.shown:
            a.redraw(RD_QUIET)
            a.update(0, 0, DW, TOP_H, "GL16")

    def fetched(self) -> None:
        if self.app.top() is self: self.app.redraw(RD_FAST)


class Face(Main):
    """The sleep face: the same screen in its sleep form (app.sleeping)."""
    name = "blockclock_face"


class Bitcoin(kit.App):
    id = "blockclock"
    home = Main
    sleep = Face                     # its sleep face: Settings › Screensaver offers it
    settings = BitcoinSettings       # app.settings.years, app.settings.api; kit makes the settings screen
    D: Data                          # the numbers and their fetch (one for the app)

    def setup(self) -> None: self.D = Data(self)

    def sleep_sync(self, done: Done) -> None:
        """A sleep's wake (Wi-Fi up): the height and price fetched (and the history when it's due), then done(ok)."""
        self.D = Data(self)
        self.D.fetch(done)


app = Bitcoin()
