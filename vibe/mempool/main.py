"""
Mempool — Bitcoin mempool.space fee rates, projected next blocks, mempool depth, difficulty adjustment,
and halving countdown, for both interactive browsing and the CyberSlate sleep screen (`sleep = Face`, `sleep_sync`).

Data:   app.data/cache/: fees.json, mempool.json, blocks.json, diff.json, height, prices.json, meta.json.
        Self-contained HTTPS fetches via `app.https` against `settings.api` (default https://mempool.space/api).
"""
import json
import os
import time
from typing import Any, Callable

import kit
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, LEFT, LIGHT, MARGIN,
    RD_FAST, RD_QUIET, RIGHT, SANS, SEMI, STATUS_W, WHITE, Draw, Ev, Response, Screen,
)

API: str = "https://mempool.space/api"
STALE_S: int = 10 * 60       # seconds: refresh interactive view after 10 minutes
RETRY_S: int = 20            # seconds to wait after a failed fetch
TOP_H: float = 84.0          # interactive top bar: ✕, status, Refresh, status slot
HOT_CLOSE, HOT_REFRESH, HOT_STATUS = 1, 2, 3

Done = Callable[[bool], None]

ENDPOINTS: list[tuple[str, str, bool]] = [
    ("fees.json", "/v1/fees/recommended", True),
    ("mempool.json", "/mempool", True),
    ("blocks.json", "/v1/fees/mempool-blocks", True),
    ("diff.json", "/v1/difficulty-adjustment", True),
    ("height", "/blocks/tip/height", True),
    ("prices.json", "/v1/prices", False),
]


class MempoolSettings(kit.Settings):
    """Configurable mempool.space-compatible API endpoint."""
    title = "Mempool settings"
    api: str = kit.Value(API)


def _strip0(t: str) -> str:
    if t.startswith("0"):
        t = t[1:]
    while " 0" in t:
        t = t.replace(" 0", " ", 1)
    return t


def _fmt_rate(v: float) -> str:
    """sat/vB: whole number at/above 10 or within 0.05 of an integer, else 1 decimal."""
    if v >= 10.0 or abs(v - round(v)) < 0.05:
        return "%.0f" % v
    return "%.1f" % v


def _fmt_commas(n: int) -> str:
    return f"{int(n):,}"


def _fmt_day(ts: int, fmt: str) -> str:
    if ts <= 0:
        return ""
    return _strip0(time.strftime(fmt, time.localtime(ts)))


def _api_host(api: str) -> str:
    s = (api or API).strip()
    for p in ("https://", "http://"):
        if s.startswith(p):
            s = s[len(p):]
    return s.split("/", 1)[0] or "mempool.space"


class Data:
    """Cached mempool.space stats and atomic self-contained HTTPS fetcher."""
    app: "Mempool"
    dir: str
    fees: list[float]            # [economyFee, hourFee, halfHourFee, fastestFee]
    count: int                   # unconfirmed tx count
    vsize: float                 # mempool vbytes
    blocks: list[dict[str, float]]  # up to 4 projected blocks
    dprog: float                 # difficulty epoch progress %
    dchange: float               # estimated difficulty change %
    dleft: int                   # blocks remaining until adjustment
    dwhen: int                   # estimated retarget epoch seconds
    height: int                  # chain tip block height
    usd: float                   # BTC/USD spot price (0 if unavailable)
    updated: int                 # last successful fetch epoch seconds
    ok: bool                     # True when valid fee data is loaded
    fetching: bool
    failed: bool
    want: bool
    last_try: float

    def __init__(self, app: "Mempool") -> None:
        self.app = app
        self.dir = os.path.join(app.data, "cache")
        os.makedirs(self.dir, exist_ok=True)
        self.fees = [0.0, 0.0, 0.0, 0.0]
        self.count = 0
        self.vsize = 0.0
        self.blocks = []
        self.dprog = 0.0
        self.dchange = 0.0
        self.dleft = 0
        self.dwhen = 0
        self.height = 0
        self.usd = 0.0
        self.updated = 0
        self.ok = False
        self.fetching = False
        self.failed = False
        self.want = False
        self.last_try = 0.0
        self.load()

    def path(self, name: str) -> str:
        return os.path.join(self.dir, name)

    def _read_json(self, name: str) -> Any:
        p = self.path(name)
        try:
            with open(p, "r", encoding="utf-8") as f:
                return json.load(f)
        except (OSError, ValueError):
            return None

    def load(self) -> None:
        """Load all cached files from app.data/cache/."""
        self.fees = [0.0, 0.0, 0.0, 0.0]
        self.count, self.vsize = 0, 0.0
        self.blocks = []
        self.dprog, self.dchange, self.dleft, self.dwhen = 0.0, 0.0, 0, 0
        self.height, self.usd, self.updated, self.ok = 0, 0.0, 0, False

        fj = self._read_json("fees.json")
        if isinstance(fj, dict):
            keys = ("economyFee", "hourFee", "halfHourFee", "fastestFee")
            self.fees = [float(fj.get(k, 0) or 0) for k in keys]
            self.ok = self.fees[3] > 0.0

        mj = self._read_json("mempool.json")
        if isinstance(mj, dict):
            self.count = int(mj.get("count", 0) or 0)
            self.vsize = float(mj.get("vsize", 0) or 0)

        bj = self._read_json("blocks.json")
        if isinstance(bj, list):
            for o in bj[:4]:
                if not isinstance(o, dict):
                    continue
                fr = o.get("feeRange")
                lo = float(fr[0]) if isinstance(fr, list) and fr else 0.0
                hi = float(fr[-1]) if isinstance(fr, list) and fr else 0.0
                self.blocks.append({
                    "med": float(o.get("medianFee", 0) or 0),
                    "lo": lo,
                    "hi": hi,
                    "ntx": float(o.get("nTx", 0) or 0),
                    "vs": float(o.get("blockVSize", 0) or 0),
                })

        dj = self._read_json("diff.json")
        if isinstance(dj, dict):
            self.dprog = float(dj.get("progressPercent", 0) or 0)
            self.dchange = float(dj.get("difficultyChange", 0) or 0)
            self.dleft = int(dj.get("remainingBlocks", 0) or 0)
            self.dwhen = int(float(dj.get("estimatedRetargetDate", 0) or 0) / 1000.0)

        try:
            with open(self.path("height"), "r", encoding="utf-8") as f:
                self.height = int(f.read().strip())
        except (OSError, ValueError):
            self.height = 0

        pj = self._read_json("prices.json")
        if isinstance(pj, dict):
            self.usd = float(pj.get("USD", 0) or 0)

        meta = self._read_json("meta.json")
        if isinstance(meta, dict) and meta.get("updated"):
            self.updated = int(meta["updated"])
        elif self.ok:
            try:
                self.updated = int(os.stat(self.path("fees.json")).st_mtime)
            except OSError:
                self.updated = 0

    def fetch(self, done: Done | None = None) -> None:
        """Fetch all mempool.space endpoints sequentially, committing cache files atomically on success."""
        self.fetching = True
        self.last_try = time.time()
        api = self.app.settings.api.rstrip("/")
        staged: dict[str, bytes] = {}

        def finish(ok: bool, err: str = "") -> None:
            self.fetching = False
            if not ok:
                self.failed = True
                if err:
                    self.app.logm("mempool: fetch failed: %s" % err[:80])
                if done:
                    done(False)
                return
            try:
                os.makedirs(self.dir, exist_ok=True)
                now = int(time.time())
                staged["meta.json"] = json.dumps({"updated": now}).encode("utf-8")
                tmps: list[tuple[str, str]] = []
                for fname, raw in staged.items():
                    dst = self.path(fname)
                    tmp = dst + ".tmp"
                    with open(tmp, "wb") as f:
                        f.write(raw)
                        f.flush()
                        os.fsync(f.fileno())
                    tmps.append((tmp, dst))
                for tmp, dst in tmps:
                    os.replace(tmp, dst)
            except OSError as e:
                self.failed = True
                self.app.logm("mempool: cache write failed: %s" % e)
                if done:
                    done(False)
                return
            self.failed = False
            self.want = False
            self.load()
            self.app.logm("mempool: block %d, next %s sat/vB, %d tx" % (self.height, _fmt_rate(self.fees[3]), self.count))
            self.app.wifi_do("note_online")
            if done:
                done(True)

        def step(idx: int) -> None:
            if idx >= len(ENDPOINTS):
                finish(True)
                return
            fname, ep, required = ENDPOINTS[idx]

            def got(r: Response) -> None:
                if r.ok and r.body:
                    # Quick sanity check before staging
                    if fname.endswith(".json"):
                        try:
                            json.loads(r.body.decode("utf-8"))
                        except (ValueError, UnicodeDecodeError):
                            if required:
                                finish(False, f"bad JSON from {ep}")
                                return
                            step(idx + 1)
                            return
                    elif fname == "height":
                        try:
                            if int(r.text.strip()) <= 0:
                                raise ValueError("non-positive height")
                        except ValueError:
                            finish(False, "bad tip height")
                            return
                    staged[fname] = r.body
                    step(idx + 1)
                elif required:
                    finish(False, r.error or f"HTTP {r.status} on {ep}")
                else:
                    step(idx + 1)

            self.app.https(api + ep, got, timeout=20)

        step(0)


class Main(Screen):
    """Interactive Mempool screen and edge-to-edge sleep face (`app.sleeping`)."""
    name = "mempool"
    app: "Mempool"
    shown: str = ""

    def enter(self) -> None:
        a = self.app
        D = a.D
        self.shown = ""
        self.ticks = not a.sleeping
        if a.sleeping:
            return
        D.want = (not D.ok) or (not D.updated) or (time.time() - D.updated > STALE_S)
        if D.want and not a.preview:
            a.wifi_do("auto_on")

    def _status(self) -> str:
        D = self.app.D
        if D.fetching:
            return "Updating…"
        if D.want and D.failed:
            return "Couldn't update · retrying"
        if D.want and not self.app.preview and not self.app.wifi()[1]:
            return "Connecting to Wi-Fi…"
        if not D.ok or not D.updated:
            return "No data yet"
        now = int(time.time())
        fmt = "%I:%M %p" if abs(now - D.updated) < 20 * 3600 else "%b %d, %I:%M %p"
        return "Updated %s" % _fmt_day(D.updated, fmt)

    def _draw_top(self, d: Draw) -> None:
        D = self.app.D
        if self.app.sleeping:
            now = int(time.time())
            fmt = "%I:%M %p" if D.updated and abs(now - D.updated) < 20 * 3600 else "%b %d, %I:%M %p"
            when = _fmt_day(D.updated, fmt) if D.updated else "—"
            host = _api_host(self.app.settings.api)
            d.text_box(SANS, 10, MARGIN, 20, DW - 2 * MARGIN, 48, CENTRE, DARK, f"{host} · updated {when}")
            return
        d.line(30, 30, 58, 58, 4, BLACK)
        d.line(30, 58, 58, 30, 4, BLACK)
        d.hot(HOT_CLOSE, 12, 12, 64, 64, 32)
        sx = DW - MARGIN - STATUS_W
        d.status_slot(sx, 12, STATUS_W, 64)
        d.hot(HOT_STATUS, sx, 12, STATUS_W, 64, 18)
        bw = self.app.text_w(SEMI, 10, "Refresh") + 44
        bx = sx - 16 - bw
        d.small_button(HOT_REFRESH, bx, 16, bw, 56, "Refresh", 0)
        self.shown = self._status()
        d.text_box(SANS, 10, 90, 20, bx - 16 - 90, 48, RIGHT, DARK, self.shown)

    def _label(self, d: Draw, y: float, text: str) -> None:
        d.text_box(SEMI, 9, MARGIN, y, DW - 2 * MARGIN, 34, LEFT, DARK, text)

    def _cube(self, d: Draw, x: float, y: float, s: float, idx: int, blk: dict[str, float]) -> None:
        """Isometric projected-block cube: dark grey top, black side + front, white stats inside."""
        depth = s * 0.16
        top = [x, y + depth, x + depth, y, x + s + depth, y, x + s, y + depth]
        side = [x + s, y + depth, x + s + depth, y, x + s + depth, y + s, x + s, y + s + depth]
        d.polygon(top, DARK)
        d.polygon(side, BLACK)
        d.fill_rect(x, y + depth, s, s, BLACK)

        med = _fmt_rate(blk["med"])
        d.text_box(SEMI, 14, x, y + depth + 4, s, 44, CENTRE, WHITE, f"~{med}")
        d.text_box(SANS, 7.5, x, y + depth + 44, s, 22, CENTRE, WHITE, "sat/vB")
        lo, hi = _fmt_rate(blk["lo"]), _fmt_rate(blk["hi"])
        d.text_box(SANS, 8, x + 4, y + depth + 74, s - 8, 24, CENTRE, WHITE, f"{lo} - {hi}")
        ntx = _fmt_commas(int(blk["ntx"]))
        d.text_box(SANS, 8, x + 4, y + depth + 100, s - 8, 24, CENTRE, WHITE, f"{ntx} tx")

        if blk["vs"] > 1.05e6:
            cap = "+%.0f blocks" % (blk["vs"] / 1e6)
        else:
            cap = "in ~%d min" % ((idx + 1) * 10)
        d.text_box(SANS, 8.5, x, y + depth + s + 8, s, 28, CENTRE, DARK, cap)

    def draw(self, d: Draw) -> None:
        D = self.app.D
        d.clear(WHITE)
        self._draw_top(d)

        if not D.ok:
            d.text_box(SEMI, 14, MARGIN, DH / 2 - 80, DW - 2 * MARGIN, 60, CENTRE, BLACK, "Mempool")
            msg = self._status() if not self.app.sleeping else f"Couldn't reach {_api_host(self.app.settings.api)}"
            d.text_box(SANS, 10, MARGIN, DH / 2, DW - 2 * MARGIN, 44, CENTRE, DARK, msg)
            return

        # NEXT BLOCK: big fastestFee + 140 vB payment cost (sats & USD)
        self._label(d, 84, "NEXT BLOCK")
        fast_s = _fmt_rate(D.fees[3])
        fw = self.app.text_w(BOLD, 40, fast_s)
        uw = self.app.text_w(SANS, 13, "sat/vB")
        fx = (DW - fw - 12 - uw) / 2.0
        d.text_box(BOLD, 40, fx, 106, fw + 4, 96, LEFT, BLACK, fast_s)
        d.text_box(SANS, 13, fx + fw + 12, 134, uw + 4, 60, LEFT, DARK, "sat/vB")

        sats = round(D.fees[3] * 140.0)
        if D.usd > 0.0:
            cost = f"A payment (140 vB): {_fmt_commas(sats)} sats · ${sats * D.usd / 1e8:.2f}"
        else:
            cost = f"A payment (140 vB): {_fmt_commas(sats)} sats"
        d.text_box(SANS, 10, MARGIN, 196, DW - 2 * MARGIN, 40, CENTRE, DARK, cost)

        # 4 priority fee cards
        names = ("No priority", "Low", "Medium", "High")
        tw = (DW - 2 * MARGIN - 3 * 12) / 4.0
        ty = 250.0
        for i in range(4):
            tx = MARGIN + i * (tw + 12)
            d.round_frame(tx, ty, tw, 104, 16, 3.5 if i == 3 else 2.0, BLACK if i == 3 else DARK)
            d.text_box(SANS, 8.5, tx, ty + 8, tw, 30, CENTRE, DARK, names[i])
            d.text_box(SEMI, 17, tx, ty + 34, tw, 44, CENTRE, BLACK, _fmt_rate(D.fees[i]))
            d.text_box(SANS, 8, tx, ty + 74, tw, 24, CENTRE, DARK, "sat/vB")

        # Up to 4 projected block cubes
        self._label(d, 376, "NEXT BLOCKS")
        s = 132.0
        gap = (DW - 2 * MARGIN - 4 * (s + s * 0.16)) / 3.0
        for i, blk in enumerate(D.blocks[:4]):
            self._cube(d, MARGIN + i * (s + s * 0.16 + gap), 418, s, i, blk)

        # MEMPOOL depth
        y = 640.0
        d.hline(MARGIN, DW - MARGIN, y - 14, 1.5, LIGHT)
        self._label(d, y, "MEMPOOL")
        vmb = max(0.0, D.vsize / 1e6)
        vmb_s = "%.0f" % vmb if vmb >= 1.0 else "%.1f" % vmb
        blk_s = "%.0f" % vmb if D.vsize >= 1e6 else "1"
        d.text_box(SEMI, 11, MARGIN, y + 34, DW - 2 * MARGIN, 44, LEFT, BLACK,
                   f"{_fmt_commas(D.count)} tx waiting · {vmb_s} vMB · ~{blk_s} blocks")

        # DIFFICULTY ADJUSTMENT progress bar & estimate
        y = 740.0
        d.hline(MARGIN, DW - MARGIN, y - 14, 1.5, LIGHT)
        self._label(d, y, "DIFFICULTY ADJUSTMENT")
        sign = "+" if D.dchange >= 0.0 else ""
        d.text_box(SEMI, 11, MARGIN, y, DW - 2 * MARGIN, 34, RIGHT, BLACK, f"{sign}{D.dchange:.2f} %")
        bw = DW - 2 * MARGIN
        pr = max(0.0, min(100.0, D.dprog))
        d.round_frame(MARGIN, y + 42, bw, 22, 11, 2, BLACK)
        if pr > 0.0:
            d.round_rect(MARGIN + 3, y + 45, (bw - 6) * pr / 100.0, 16, 8, BLACK)
        dwhen_s = _fmt_day(D.dwhen, "%b %d") if D.dwhen > 0 else "—"
        d.text_box(SANS, 10, MARGIN, y + 70, bw, 36, LEFT, DARK,
                   f"{pr:.0f} % through · {_fmt_commas(D.dleft)} blocks to go · about {dwhen_s}")

        # HALVING countdown & block height
        y = 860.0
        d.hline(MARGIN, DW - MARGIN, y - 14, 1.5, LIGHT)
        self._label(d, y, "HALVING")
        if D.height > 0:
            next_h = (D.height // 210000 + 1) * 210000
            left = next_h - D.height
            est_ts = (D.updated if D.updated > 0 else int(time.time())) + left * 600
            d.text_box(SEMI, 11, MARGIN, y + 34, bw, 44, LEFT, BLACK,
                       f"{_fmt_commas(left)} blocks to go · about {_fmt_day(est_ts, '%b %Y')}")
            d.text_box(SANS, 10, MARGIN, DH - 64, bw, 40, CENTRE, DARK,
                       f"Block {_fmt_commas(D.height)}")

    def event(self, e: Ev) -> None:
        a, D = self.app, self.app.D
        if a.sleeping or e.type != "tap":
            return
        if e.hot == HOT_CLOSE:
            a.close()
        elif e.hot == HOT_STATUS:
            a.status_open()
        elif e.hot == HOT_REFRESH and not D.fetching:
            a.logm("mempool: refresh")
            D.want, D.failed, D.last_try = True, False, 0.0
            a.wifi_do("auto_on")
            self.tick()

    def tick(self) -> None:
        a, D = self.app, self.app.D
        if a.sleeping or a.preview:
            return
        now = time.time()
        if not D.want and not D.fetching and D.updated and now - D.updated > STALE_S:
            D.want = True
            a.wifi_do("auto_on")
        if D.want and not D.fetching and a.wifi()[1] and (not D.last_try or not D.failed or now - D.last_try >= RETRY_S):
            D.fetch(lambda _ok: self.fetched())
        if self._status() != self.shown:
            a.redraw(RD_QUIET)
            a.update(0, 0, DW, TOP_H, "GL16")

    def fetched(self) -> None:
        if self.app.top() is self:
            self.app.redraw(RD_FAST)


class Face(Main):
    """Sleep face: identical layout edge-to-edge without interactive header controls."""
    name = "mempool_face"


class Mempool(kit.App):
    id = "mempool"
    home = Main
    sleep = Face
    settings = MempoolSettings
    D: Data

    def setup(self) -> None:
        self.D = Data(self)

    def sleep_sync(self, done: Done) -> None:
        self.D = Data(self)
        self.D.fetch(done)


app = Mempool()
