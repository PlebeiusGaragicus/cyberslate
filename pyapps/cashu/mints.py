"""Cashu Mints screens: list, rich detail, add mint (trusted confirm), and cached Nostr NIP-87 discovery."""
import json
import os
import re
import time
from typing import Any

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN,
    MONO, PALE, RD_FAST, RD_FULL, RIGHT, SANS, SEMI, WHITE, Draw, Ev,
)
from helpers import (
    draw_test_mint_banner, fmt_fee_ppk, fmt_sats, format_tidy_status,
    is_test_mint, short_mint,
)

HOT_ADD = 200
HOT_DISC = 201
HOT_TIDY = 210
HOT_RESTOCK = 211
HOT_DEL = 212
HOT_SUBMIT = 220
HOT_TESTNUT = 221
HOT_REFRESH = 230
HOT_DISC_ADD = 240

NIP87_RELAYS = ["wss://nos.lol", "wss://relay.primal.net"]
CACHE_MAX_AGE_S = 86400
RELAY_TIMEOUT_S = 25.0
RATING_RE = re.compile(r"^\s*\[\s*([1-5])\s*/\s*5\s*\]\s*(.*)$", re.DOTALL)


def _clean_text(s: str, max_len: int) -> str:
    """Strip control chars / collapse whitespace / cap length on untrusted Nostr text."""
    out = " ".join("".join(ch if ord(ch) >= 32 and ord(ch) != 127 else " " for ch in (s or "")).split())
    if len(out) > max_len:
        out = out[:max_len - 1].rstrip() + "…"
    return out


def _norm_mint_url(raw: str) -> str:
    """Lowercase, strip whitespace and trailing slashes; require https://."""
    u = _clean_text(raw, 180).lower().rstrip("/")
    return u if u.startswith("https://") else ""


def parse_rating_and_comment(content: str) -> tuple[int, str]:
    """Parse NIP-87 kind 38000 '[N/5] comment' format (mirrors cashu.me / mints_fetch.c)."""
    m = RATING_RE.match(content or "")
    if m:
        return int(m.group(1)), _clean_text(m.group(2), 240)
    return 0, _clean_text(content or "", 240)


def _fmt_short_date(ts: int) -> str:
    if ts <= 0:
        return ""
    lt = time.localtime(ts)
    hm = time.strftime("%I:%M %p", lt)
    if hm.startswith("0"):
        hm = hm[1:]
    day = time.strftime("%b %d", lt).replace(" 0", " ")
    return f"{day}, {hm}"


def _fmt_rev_date(ts: int) -> str:
    if ts <= 0:
        return ""
    lt = time.localtime(ts)
    return time.strftime("%b %d, %Y", lt).replace(" 0", " ")


class MintsScreen(kit.ListScreen):
    """List of added Cashu mints, with balance, human-readable fee, NUT support, Add (+), and Nostr Discover."""
    name = "mints"
    title = "Mints"

    mints: list[dict[str, Any]]
    bal_by_url: dict[str, int]
    coins_by_url: dict[str, int]
    locked: bool = False

    def __init__(self, app: slate.App) -> None:
        super().__init__(app)
        self.mints = []
        self.bal_by_url = {}
        self.coins_by_url = {}
        self.locked = False

    def enter(self) -> None:
        kit.ListScreen.enter(self)
        self._load()

    def resume(self) -> None:
        self._load()

    def _load(self) -> None:
        def got_pub(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.mints = list(data.get("mints", []))
            self.app.redraw(RD_FAST)

        def got_sum(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.locked = False
                self.bal_by_url = {str(m.get("url", "")): int(m.get("balance", 0)) for m in data.get("mints", [])}
                self.coins_by_url = {str(m.get("url", "")): len(m.get("coins", [])) for m in data.get("mints", [])}
            else:
                self.locked = True
            self.app.redraw(RD_FAST)

        self.app.vault("mints_public", {}, got_pub)
        self.app.vault("summary", {}, got_sum)

    def buttons(self) -> list[tuple[str, int]]:
        return [("+", HOT_ADD), ("Discover", HOT_DISC)]

    def items(self) -> list[dict[str, Any]]:
        return self.mints

    def row_h(self, item: dict[str, Any]) -> float:
        return 116.0

    def draw_row(self, d: Draw, item: dict[str, Any], y: float, h: float) -> None:
        url = str(item.get("url", ""))
        name = str(item.get("name", "")) or short_mint(url)
        fee = int(item.get("fee_ppk", 0))
        bal = self.bal_by_url.get(url)
        d.text_box(SEMI, 13, MARGIN, y + 14, DW - 2 * MARGIN - 250, 36, LEFT, BLACK, name)
        if bal is not None and not self.locked:
            d.text_box(BOLD, 13, DW - MARGIN - 240, y + 14, 240, 36, RIGHT, BLACK, f"{fmt_sats(bal)} sat")
        d.text_box(SANS, 9.5, MARGIN, y + 52, DW - 2 * MARGIN, 26, LEFT, DARK, short_mint(url))
        nuts = " ".join(n for n, k in (("NUT-07", "nut07"), ("09", "nut09"), ("11", "nut11"), ("12", "nut12")) if item.get(k))
        fee_s = "no fee" if fee <= 0 else f"{fee} ppk"
        d.text_box(SANS, 9, MARGIN, y + 80, DW - 2 * MARGIN, 24, LEFT, GRAY, f"Fee: {fee_s} · {nuts}")
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, LIGHT)

    def draw_empty(self, d: Draw) -> None:
        d.text_box(SEMI, 13, MARGIN, 340, DW - 2 * MARGIN, 44, CENTRE, DARK, "No mints added yet")
        d.text_wrap(SANS, 10, MARGIN + 40, 396, DW - 2 * MARGIN - 80, 3, 0, CENTRE, GRAY,
                    "Tap + to enter a mint URL (like https://testnut.cashu.space) or Discover to browse via Nostr.")

    def on_row(self, item: dict[str, Any]) -> None:
        url = str(item.get("url", ""))
        self.app.push(
            MintDetailScreen,
            item,
            self.bal_by_url.get(url, 0),
            self.coins_by_url.get(url, 0),
            self.locked,
        )

    def on_button(self, id: int) -> None:
        if id == HOT_ADD:
            self.app.push(AddMintScreen)
        elif id == HOT_DISC:
            self.app.push(DiscoverMintsScreen)


class MintDetailScreen(kit.KitScreen):
    """Details and maintenance actions for a single mint."""
    name = "mint_detail"

    mint: dict[str, Any]
    balance: int = 0
    coin_count: int = 0
    locked: bool = False
    status: str = ""
    busy: bool = False

    def __init__(
        self,
        app: slate.App,
        mint: dict[str, Any],
        balance: int = 0,
        coin_count: int = 0,
        locked: bool = False,
    ) -> None:
        super().__init__(app)
        self.mint = dict(mint)
        self.balance = balance
        self.coin_count = coin_count
        self.locked = locked
        self.status = ""
        self.busy = False

    def enter(self) -> None:
        if not self.locked:
            self._refresh_meta()

    def _refresh_meta(self) -> None:
        url = str(self.mint.get("url", ""))
        if not url:
            return

        def got_info(ok: bool, data: dict[str, Any]) -> None:
            if ok and isinstance(data, dict):
                self.mint.update(data)
                if data.get("mint") and not self.mint.get("url"):
                    self.mint["url"] = data["mint"]
            self.app.redraw(RD_FAST)

        def got_coins(ok: bool, data: dict[str, Any]) -> None:
            if ok and isinstance(data, dict):
                cs = data.get("coins", [])
                if isinstance(cs, list):
                    self.coin_count = len(cs)
                if "balance" in data:
                    self.balance = int(data["balance"])
            self.app.redraw(RD_FAST)

        self.app.vault("mint_info", {"mint": url}, got_info)
        self.app.vault("coins", {"mint": url}, got_coins)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        url = str(self.mint.get("url", ""))
        bw = DW - 2 * MARGIN
        d.header(str(self.mint.get("name", "")) or short_mint(url))
        y = HEADER_H + 18

        d.round_frame(MARGIN, y, bw, 134, 14, 2, BLACK)
        d.text_box(SANS, 9.5, MARGIN + 20, y + 12, bw - 40, 26, LEFT, GRAY, "MINT URL")
        d.text_box(MONO, 9.5, MARGIN + 20, y + 38, bw - 40, 30, LEFT, BLACK, url)
        if self.locked:
            bal_txt = "Locked"
        else:
            bal_txt = f"{fmt_sats(self.balance)} sat"
            if self.coin_count > 0:
                bal_txt += f" · {self.coin_count} coin{'s' if self.coin_count != 1 else ''}"
        d.text_box(BOLD, 16, MARGIN + 20, y + 78, bw - 40, 42, LEFT, BLACK, bal_txt)
        y += 148

        if is_test_mint(url, str(self.mint.get("name", ""))):
            draw_test_mint_banner(d, MARGIN, y, bw, 40)
            y += 52

        desc = str(self.mint.get("description", ""))
        motd = str(self.mint.get("motd", ""))
        if desc:
            y = d.text_wrap(SANS, 10, MARGIN, y, bw, 3, 0, LEFT, DARK, desc) + 10
        if motd:
            motd_txt = f"MOTD: {motd}"
            lines = min(4, max(1, (len(motd_txt) + 52) // 53))
            box_h = 20.0 + lines * 28.0
            d.round_rect(MARGIN, y, bw, box_h, 10, PALE)
            d.text_wrap(SANS, 9.5, MARGIN + 16, y + 10, bw - 32, 4, 0, LEFT, BLACK, motd_txt)
            y += box_h + 12

        fee = int(self.mint.get("fee_ppk", 0))
        ver = str(self.mint.get("version", ""))
        d.text_box(SANS, 9.5, MARGIN, y, bw, 28, LEFT, DARK, f"Swap fee: {fmt_fee_ppk(fee)}")
        y += 32
        d.text_box(SANS, 9.5, MARGIN, y, bw, 28, LEFT, DARK, f"Version: {ver or '—'}")
        y += 34
        flags = [
            f"NUT-07 {'✓' if self.mint.get('nut07') else '✗'}",
            f"NUT-09 {'✓' if self.mint.get('nut09') else '✗'}",
            f"NUT-11 {'✓' if self.mint.get('nut11') else '✗'}",
            f"NUT-12 {'✓' if self.mint.get('nut12') else '✗'}",
        ]
        d.text_box(MONO, 9.5, MARGIN, y, bw, 30, LEFT, BLACK, "   ".join(flags))
        y += 46

        if not self.locked:
            bw2 = (bw - 16) / 2
            d.button(HOT_TIDY if not self.busy else 0, MARGIN, y, bw2, 68, "Tidy coins", 0)
            d.button(HOT_RESTOCK if not self.busy else 0, MARGIN + bw2 + 16, y, bw2, 68, "Restock small", 0)
            y += 84

        if self.status:
            d.text_wrap(SANS, 10, MARGIN, y, bw - kit.TRASH_W - 12, 3, 0, LEFT, DARK, self.status)

        if not self.locked:
            kit.trash_button(d, HOT_DEL, DW - MARGIN - kit.TRASH_W, DH - 96)

    def _require_online(self, action: str) -> bool:
        if self.app.preview:
            return True
        _, online, _ = self.app.wifi()
        if not online:
            self.status = f"Wi-Fi is offline — connect to {action}"
            self.app.redraw(RD_FAST)
            return False
        return True

    def tap(self, hot: int, e: Ev) -> None:
        url = str(self.mint.get("url", ""))
        if hot == HOT_TIDY and not self.busy:
            if not self._require_online("tidy coins"):
                return
            self.busy = True
            self.status = "Tidying (claim inbox + settle + restock)…"
            self.app.redraw(RD_FAST)

            def done(ok: bool, data: dict[str, Any]) -> None:
                self.busy = False
                self.status = format_tidy_status(data) if ok else str(data.get("error", "Tidy failed"))
                if ok:
                    if "balance" in data:
                        self.balance = int(data["balance"])
                    self._refresh_meta()
                else:
                    self.app.redraw(RD_FAST)

            self.app.vault("tidy", {"mint": url}, done)
        elif hot == HOT_RESTOCK and not self.busy:
            if not self._require_online("restock small coins"):
                return
            self.busy = True
            self.status = "Restocking small denominations…"
            self.app.redraw(RD_FAST)

            def done_r(ok: bool, data: dict[str, Any]) -> None:
                self.busy = False
                if ok:
                    if "balance" in data:
                        self.balance = int(data["balance"])
                    nc = len(data.get("coins", []))
                    self.coin_count = nc
                    self.status = f"Restocked: {nc} coins ready"
                    self._refresh_meta()
                else:
                    self.status = str(data.get("error", "Restock failed"))
                    self.app.redraw(RD_FAST)

            self.app.vault("restock", {"mint": url}, done_r)
        elif hot == HOT_DEL:
            kit.Confirm.ask(
                self.app,
                e,
                "Remove this mint?",
                f"Remove {short_mint(url)} from Cashu. Balance, pending outgoing coins, and inbox must be clear first.",
                self._do_remove,
                yes="Remove",
            )

    def _do_remove(self) -> None:
        url = str(self.mint.get("url", ""))

        def done(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.app.toast("Mint removed")
                self.app.pop()
            else:
                self.status = str(data.get("error", "Remove failed"))
                self.app.redraw(RD_FAST)

        self.app.secure("remove_mint", {"url": url}, done)


class AddMintScreen(kit.KitScreen):
    """Enter a Cashu mint HTTPS URL and verify NUT-07/09/11/12 via the trusted confirm card."""
    name = "add_mint"

    url: str = ""
    status: str = ""
    ed_id: str = "add-mint-1"

    def __init__(self, app: slate.App, preset_url: str = "") -> None:
        super().__init__(app)
        self.url = preset_url
        self.status = ""
        self.ed_id = f"add-mint-{id(self)}"

    def enter(self) -> None:
        self.app.text = self.url

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Add Mint", "Add", HOT_SUBMIT)
        y = HEADER_H + 24
        d.text_wrap(SANS, 10, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
                    "Enter an HTTPS Cashu mint URL. Cashu requires NUT-07, NUT-09, NUT-11, and NUT-12.")
        y += 66
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, 64, 12, 2, BLACK)
        d.editor(self.ed_id, MARGIN + 14, DW - 2 * MARGIN - 28, 12, y + 12, y + 54, y + 54,
                 kb=True, text=self.url, single=1, plain=1)
        y += 82
        d.small_button(HOT_TESTNUT, MARGIN, y, 320, 50, "Use Testnut (fake bitcoin)")
        if self.status:
            d.text_wrap(SANS, 10, MARGIN, y + 66, DW - 2 * MARGIN, 3, 0, LEFT, DARK, self.status)

    def _submit(self, raw_url: str) -> None:
        u = raw_url.strip().rstrip("/")
        if not u.startswith("https://"):
            self.status = "Mint URL must start with https://"
            self.app.redraw(RD_FAST)
            return
        self.status = ""

        def done(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.app.toast("Mint added")
                self.app.pop()
            elif not data.get("cancelled"):
                self.status = str(data.get("error", "Could not verify mint"))
                self.app.redraw(RD_FAST)

        self.app.secure("add_mint", {"url": u}, done)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_SUBMIT:
            self._submit(self.app.text or self.url)
        elif hot == HOT_TESTNUT:
            self.url = "https://testnut.cashu.space"
            self.ed_id += "t"
            self.app.text = self.url
            self.app.redraw(RD_FAST)

    def other(self, e: Ev) -> None:
        if e.type == "enter":
            self._submit(e.text or self.app.text or self.url)


class DiscoverMintsScreen(kit.ListScreen):
    """Cached Nostr NIP-87 mint discovery (kinds 38172 & 38000), ratings, reviews, and Added badges."""
    name = "discover_mints"
    title = "Discover Mints"
    list_y = HEADER_H + 54
    ticks = True

    mints_list: list[dict[str, Any]]
    added_urls: set[str]
    fetched_at: int = 0
    fetching: bool = False
    failed: bool = False
    status: str = ""
    # Live query state (merged across relays)
    sockets: list[dict[str, Any]]
    seen_ids: set[str]
    raw_mints: dict[str, dict[str, Any]]
    raw_reviews: dict[tuple[str, str], tuple[int, int, str]]
    query_started: float = 0.0
    last_draw: float = 0.0
    dirty: bool = False
    any_relay_ok: bool = False

    def __init__(self, app: slate.App) -> None:
        super().__init__(app)
        self.mints_list = []
        self.added_urls = set()
        self.fetched_at = 0
        self.fetching = False
        self.failed = False
        self.status = ""
        self.sockets = []
        self.seen_ids = set()
        self.raw_mints = {}
        self.raw_reviews = {}
        self.query_started = 0.0
        self.last_draw = 0.0
        self.dirty = False
        self.any_relay_ok = False

    def _cache_path(self) -> str:
        return os.path.join(self.app.data, "mints.json") if self.app.data else ""

    def _load_cache(self) -> None:
        p = self._cache_path()
        if not p or not os.path.exists(p):
            return
        try:
            with open(p, "r", encoding="utf-8") as f:
                obj = json.load(f)
            if isinstance(obj, dict) and isinstance(obj.get("mints"), list):
                self.mints_list = list(obj["mints"])
                self.fetched_at = int(obj.get("fetched_at", 0) or 0)
        except (OSError, ValueError):
            pass

    def _save_cache(self) -> None:
        p = self._cache_path()
        if not p or not self.mints_list:
            return
        try:
            os.makedirs(os.path.dirname(p), exist_ok=True)
            tmp = p + ".tmp"
            with open(tmp, "w", encoding="utf-8") as f:
                json.dump({"fetched_at": self.fetched_at, "mints": self.mints_list}, f)
                f.flush()
                os.fsync(f.fileno())
            os.replace(tmp, p)
        except OSError:
            pass

    def _load_added(self) -> None:
        def got(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.added_urls = {
                    _norm_mint_url(str(m.get("url", "")))
                    for m in data.get("mints", [])
                    if m.get("url")
                }
                self.app.redraw(RD_FAST)

        self.app.vault("mints_public", {}, got)

    def enter(self) -> None:
        kit.ListScreen.enter(self)
        self._load_added()
        if self.app.preview:
            self.mints_list = [
                {
                    "url": "https://testnut.cashu.space",
                    "name": "Testnut (Fake Bitcoin)",
                    "net": "testnet",
                    "nuts": "4,5,7,8,9,10,11,12",
                    "announced": 5,
                    "reviews": 14,
                    "rated": 12,
                    "avg10": 48,
                    "latest_reviews": [
                        {"rating": 5, "at": 1765000000, "text": "Great test mint for trying offline payments and NUT-11."},
                        {"rating": 5, "at": 1764800000, "text": "Fast and reliable for practice sats."},
                    ],
                },
                {
                    "url": "https://mint.minibits.cash/bitcoin",
                    "name": "Minibits Mint",
                    "net": "mainnet",
                    "nuts": "4,5,7,8,9,10,11,12",
                    "announced": 12,
                    "reviews": 41,
                    "rated": 38,
                    "avg10": 46,
                    "latest_reviews": [
                        {"rating": 5, "at": 1764900000, "text": "Rock solid mainnet mint, quick Lightning payouts."},
                        {"rating": 4, "at": 1764700000, "text": "Works smoothly with offline Cashu QR."},
                    ],
                },
                {
                    "url": "https://nofees.testnut.cashu.space",
                    "name": "No-Fee Testnut",
                    "net": "testnet",
                    "nuts": "4,5,7,9,11,12",
                    "announced": 2,
                    "reviews": 6,
                    "rated": 5,
                    "avg10": 44,
                    "latest_reviews": [
                        {"rating": 4, "at": 1764600000, "text": "Zero swap fee makes testing tiny coins easy."},
                    ],
                },
            ]
            self.fetched_at = 1765065600
            self.app.redraw(RD_FAST)
            return

        self._load_cache()
        stale = (not self.mints_list) or (time.time() - self.fetched_at > CACHE_MAX_AGE_S)
        if stale:
            _, online, _ = self.app.wifi()
            if online:
                self._start_query()
            elif not self.mints_list:
                self.status = "Offline — connect to Wi-Fi and tap Refresh"
        self.app.redraw(RD_FAST)

    def resume(self) -> None:
        self._load_added()

    def leave(self) -> None:
        self._close_sockets()

    def _close_sockets(self) -> None:
        for entry in self.sockets:
            if not entry.get("done"):
                entry["done"] = True
                try:
                    entry["ws"].close()
                except Exception:
                    pass
        self.sockets = []

    def _start_query(self) -> None:
        self._close_sockets()
        if not self.app.preview:
            _, online, _ = self.app.wifi()
            if not online:
                self.failed = True
                self.status = "Wi-Fi is offline — connect to refresh from Nostr"
                self.app.redraw(RD_FAST)
                return

        self.fetching = True
        self.failed = False
        self.any_relay_ok = False
        self.seen_ids = set()
        self.raw_mints = {}
        self.raw_reviews = {}
        self.query_started = time.time()
        self.last_draw = time.time()
        self.dirty = False
        self.status = "Querying Nostr relays…"

        for idx, relay in enumerate(NIP87_RELAYS):
            sub_a = f"a-{idx}"
            sub_r = f"r-{idx}"
            entry: dict[str, Any] = {"relay": relay, "eose": 0, "done": False, "ws": None}

            def make_open(ent: dict[str, Any], sa: str, sr: str) -> Any:
                def on_open() -> None:
                    if ent["done"]:
                        return
                    ws = ent["ws"]
                    ws.send(json.dumps(["REQ", sa, {"kinds": [38172], "limit": 500}]))
                    ws.send(json.dumps(["REQ", sr, {"kinds": [38000], "#k": ["38172"], "limit": 1000}]))
                return on_open

            def make_msg(ent: dict[str, Any]) -> Any:
                def on_msg(text: str) -> None:
                    if not ent["done"]:
                        self._handle_nostr(ent, text)
                return on_msg

            def make_close(ent: dict[str, Any]) -> Any:
                def on_close(why: str = "") -> None:
                    if not ent["done"]:
                        ent["done"] = True
                        self._check_finished()
                return on_close

            w = self.app.websocket(relay, make_msg(entry), on_close=make_close(entry), on_open=make_open(entry, sub_a, sub_r))
            entry["ws"] = w
            self.sockets.append(entry)
        self.app.redraw(RD_FAST)

    def _rebuild_list(self) -> None:
        # Aggregate per-mint tallies and newest 3 reviews from raw_reviews
        rev_by_mint: dict[str, list[tuple[int, int, str]]] = {}
        for (url, _pub), item in self.raw_reviews.items():
            rev_by_mint.setdefault(url, []).append(item)

        out: list[dict[str, Any]] = []
        for url, m in self.raw_mints.items():
            revs = rev_by_mint.get(url, [])
            revs.sort(key=lambda r: -r[0])
            rated = sum(1 for r in revs if r[1] > 0)
            rsum = sum(r[1] for r in revs if r[1] > 0)
            avg10 = (rsum * 10 // rated) if rated > 0 else 0
            latest = [{"rating": r[1], "at": r[0], "text": r[2]} for r in revs[:3]]
            out.append({
                "url": url,
                "name": m.get("name", ""),
                "net": m.get("net", ""),
                "nuts": m.get("nuts", ""),
                "announced": int(m.get("announced", 0)),
                "reviews": len(revs),
                "rated": rated,
                "avg10": avg10,
                "latest_reviews": latest,
            })
        out.sort(key=lambda x: (-int(x["reviews"]), -int(x["announced"]), str(x["url"])))
        self.mints_list = out

    def _finish_query(self) -> None:
        self._close_sockets()
        self.fetching = False
        self.dirty = False
        if self.any_relay_ok and self.raw_mints:
            self._rebuild_list()
            self.fetched_at = int(time.time())
            self.failed = False
            self.status = ""
            self._save_cache()
        elif self.any_relay_ok:
            self.failed = False
            self.status = ""
        else:
            self.failed = True
        self.app.redraw(RD_FAST)

    def _check_finished(self) -> None:
        if self.fetching and all(e.get("done") for e in self.sockets):
            self._finish_query()

    def tick(self) -> None:
        if not self.fetching:
            return
        now = time.time()
        if now - self.query_started >= RELAY_TIMEOUT_S:
            self._finish_query()
            return
        if self.dirty and now - self.last_draw >= 0.75:
            self._rebuild_list()
            self.last_draw = now
            self.dirty = False
            self.app.redraw(RD_FAST)

    def _handle_nostr(self, entry: dict[str, Any], text: str) -> None:
        try:
            msg = json.loads(text)
        except ValueError:
            return
        if not isinstance(msg, list) or len(msg) < 2:
            return
        self.any_relay_ok = True
        if msg[0] == "EOSE":
            entry["eose"] = int(entry.get("eose", 0)) + 1
            if entry["eose"] >= 2:
                entry["done"] = True
                try:
                    entry["ws"].close()
                except Exception:
                    pass
                self._check_finished()
            return
        if msg[0] != "EVENT" or len(msg) < 3 or not isinstance(msg[2], dict):
            return
        ev = msg[2]
        ev_id = str(ev.get("id", ""))
        if not ev_id or ev_id in self.seen_ids:
            return
        self.seen_ids.add(ev_id)
        kind = ev.get("kind")
        tags = ev.get("tags")
        if not isinstance(tags, list):
            return

        if kind == 38172:
            url, net, nuts = "", "", ""
            for t in tags:
                if isinstance(t, list) and len(t) >= 2:
                    tk = str(t[0])
                    tv = str(t[1])
                    if tk == "u" and not url:
                        url = _norm_mint_url(tv)
                    elif tk == "n" and not net:
                        net = _clean_text(tv, 16).lower()
                    elif tk == "nuts" and not nuts:
                        nuts = _clean_text(tv, 80)
            if not url:
                return
            rec = self.raw_mints.setdefault(url, {"url": url, "name": "", "net": "", "nuts": "", "announced": 0})
            rec["announced"] = int(rec.get("announced", 0)) + 1
            if net and not rec.get("net"):
                rec["net"] = net
            if nuts and not rec.get("nuts"):
                rec["nuts"] = nuts
            if not rec.get("name"):
                content = str(ev.get("content", "") or "")
                if content.startswith("{"):
                    try:
                        meta = json.loads(content)
                        if isinstance(meta, dict) and isinstance(meta.get("name"), str):
                            rec["name"] = _clean_text(meta["name"], 64)
                    except ValueError:
                        pass
            self.dirty = True
        elif kind == 38000:
            has_k = any(
                isinstance(t, list) and len(t) >= 2 and str(t[0]) == "k" and str(t[1]) == "38172"
                for t in tags
            )
            if not has_k:
                return
            pub = str(ev.get("pubkey", ""))
            created_at = int(ev.get("created_at", 0) or 0)
            rating, comment = parse_rating_and_comment(str(ev.get("content", "") or ""))
            for t in tags:
                if not (isinstance(t, list) and len(t) >= 2 and str(t[0]) == "u"):
                    continue
                url = _norm_mint_url(str(t[1]))
                if not url:
                    continue
                self.raw_mints.setdefault(url, {"url": url, "name": "", "net": "", "nuts": "", "announced": 0})
                key = (url, pub)
                prev = self.raw_reviews.get(key)
                if prev is None or created_at > prev[0]:
                    self.raw_reviews[key] = (created_at, rating, comment)
                    self.dirty = True

        now = time.time()
        if self.dirty and now - self.last_draw >= 0.75:
            self._rebuild_list()
            self.last_draw = now
            self.dirty = False
            self.app.redraw(RD_FAST)

    def _status_line(self) -> str:
        if self.fetching:
            n = len(self.raw_mints)
            return f"Querying Nostr relays… ({n} mints so far)" if n else "Querying Nostr relays…"
        if self.status:
            return self.status
        if self.failed and not self.mints_list:
            return "Couldn't reach Nostr relays — tap Refresh to try again"
        if not self.mints_list:
            return "No mints discovered yet — tap Refresh"
        reviewed = sum(1 for m in self.mints_list if int(m.get("reviews", 0)) > 0)
        when = _fmt_short_date(self.fetched_at)
        base = f"{len(self.mints_list)} mints, {reviewed} reviewed"
        if when:
            base += f" · from Nostr, {when}"
        if self.failed:
            base += " (refresh failed)"
        return base

    def draw_header(self, d: Draw) -> None:
        d.header(self.title, "…" if self.fetching else "Refresh", 0 if self.fetching else HOT_REFRESH)
        d.text_box(SANS, 9.5, MARGIN, HEADER_H + 8, DW - 2 * MARGIN, 38, LEFT, DARK, self._status_line())
        d.hline(MARGIN, DW - MARGIN, HEADER_H + 52, 1.5, LIGHT)

    def items(self) -> list[dict[str, Any]]:
        return self.mints_list

    def row_h(self, item: dict[str, Any]) -> float:
        return 108.0

    def draw_row(self, d: Draw, item: dict[str, Any], y: float, h: float) -> None:
        url = str(item.get("url", ""))
        name = str(item.get("name", "")) or short_mint(url)
        net = str(item.get("net", ""))
        nuts = str(item.get("nuts", ""))
        revs = int(item.get("reviews", 0))
        rated = int(item.get("rated", 0))
        avg10 = int(item.get("avg10", 0))
        is_added = _norm_mint_url(url) in self.added_urls

        d.text_box(SEMI, 12.5, MARGIN, y + 10, DW - 2 * MARGIN - 180, 34, LEFT, BLACK, name)
        sub_parts = [short_mint(url)]
        if net:
            sub_parts.append(net)
        d.text_box(SANS, 9.5, MARGIN, y + 46, DW - 2 * MARGIN - 180, 26, LEFT, DARK, " · ".join(sub_parts))
        if nuts:
            d.text_box(SANS, 8.5, MARGIN, y + 74, DW - 2 * MARGIN - 180, 24, LEFT, GRAY, f"NUTs: {nuts}")

        rx = DW - MARGIN - 170
        if rated > 0:
            d.text_box(SEMI, 11, rx, y + 10, 170, 32, RIGHT, BLACK, f"{avg10 // 10}.{avg10 % 10}/5")
        if is_added:
            d.round_rect(DW - MARGIN - 96, y + 50, 96, 32, 16, BLACK)
            d.text_box(BOLD, 8.5, DW - MARGIN - 96, y + 50, 96, 32, CENTRE, WHITE, "Added")
        else:
            rev_txt = f"{revs} review{'s' if revs != 1 else ''}" if revs > 0 else "no reviews"
            d.text_box(SANS, 9, rx, y + 46 if rated > 0 else y + 14, 170, 28, RIGHT, GRAY, rev_txt)

        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, LIGHT)

    def draw_empty(self, d: Draw) -> None:
        d.text_box(SANS, 11, MARGIN, 360, DW - 2 * MARGIN, 44, CENTRE, DARK, self._status_line())

    def on_row(self, item: dict[str, Any]) -> None:
        url = str(item.get("url", ""))
        self.app.push(DiscoverMintDetailScreen, item, _norm_mint_url(url) in self.added_urls)

    def on_button(self, id: int) -> None:
        if id == HOT_REFRESH and not self.fetching:
            self._start_query()


class DiscoverMintDetailScreen(kit.KitScreen):
    """Details and latest Nostr NIP-87 reviews for a discovered mint, with trusted Verify & Add."""
    name = "discover_mint_detail"

    mint: dict[str, Any]
    is_added: bool = False
    status: str = ""

    def __init__(self, app: slate.App, mint: dict[str, Any], is_added: bool = False) -> None:
        super().__init__(app)
        self.mint = dict(mint)
        self.is_added = is_added
        self.status = ""

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        url = str(self.mint.get("url", ""))
        name = str(self.mint.get("name", "")) or short_mint(url)
        bw = DW - 2 * MARGIN
        d.header(name)
        y = HEADER_H + 18

        d.text_wrap(MONO, 9.5, MARGIN, y, bw - (110 if self.is_added else 0), 2, 0, LEFT, BLACK, url)
        if self.is_added:
            d.round_rect(DW - MARGIN - 100, y - 2, 100, 34, 17, BLACK)
            d.text_box(BOLD, 9, DW - MARGIN - 100, y - 2, 100, 34, CENTRE, WHITE, "Added")
        y += 48

        if is_test_mint(url, name):
            draw_test_mint_banner(d, MARGIN, y, bw, 38)
            y += 48

        rated = int(self.mint.get("rated", 0))
        revs = int(self.mint.get("reviews", 0))
        avg10 = int(self.mint.get("avg10", 0))
        ann = int(self.mint.get("announced", 0))
        net = str(self.mint.get("net", ""))
        nuts = str(self.mint.get("nuts", ""))

        if rated > 0:
            r_str = f"{avg10 // 10}.{avg10 % 10}/5 · {revs} review{'s' if revs != 1 else ''}"
        elif revs > 0:
            r_str = f"{revs} review{'s' if revs != 1 else ''}"
        else:
            r_str = "No reviews yet"
        d.text_box(SEMI, 12, MARGIN, y, bw, 34, LEFT, BLACK, r_str)
        y += 38

        meta_parts: list[str] = []
        if net:
            meta_parts.append(net)
        if ann > 0:
            meta_parts.append(f"announced {ann}× on Nostr")
        else:
            meta_parts.append("reviewed on Nostr")
        d.text_box(SANS, 9.5, MARGIN, y, bw, 28, LEFT, DARK, " · ".join(meta_parts))
        y += 30
        if nuts:
            d.text_box(SANS, 9.5, MARGIN, y, bw, 28, LEFT, GRAY, f"NUTs: {nuts}")
            y += 32

        d.hline(MARGIN, DW - MARGIN, y + 4, 1.5, LIGHT)
        y += 16
        latest = self.mint.get("latest_reviews", [])
        if not isinstance(latest, list):
            latest = []
        d.text_box(SEMI, 9.5, MARGIN, y, bw, 28, LEFT, GRAY, "LATEST REVIEWS" if latest else "NO REVIEWS YET")
        y += 36

        max_rev_y = DH - 196
        for rev in latest[:3]:
            if y > max_rev_y - 44:
                break
            rt = int(rev.get("rating", 0) or 0)
            at_ts = int(rev.get("at", 0) or 0)
            txt = str(rev.get("text", "") or "")
            hdr_bits = []
            if rt > 0:
                hdr_bits.append(f"{rt}/5")
            if at_ts > 0:
                hdr_bits.append(_fmt_rev_date(at_ts))
            if hdr_bits:
                d.text_box(SEMI, 9.5, MARGIN, y, bw, 28, LEFT, BLACK, " · ".join(hdr_bits))
                y += 30
            if txt:
                y = d.text_wrap(SANS, 9.5, MARGIN, y, bw, 3, 0, LEFT, DARK, txt) + 12
            else:
                y += 8

        if self.status:
            d.text_wrap(SANS, 9.5, MARGIN, DH - 208, bw, 2, 0, CENTRE, BLACK, self.status)

        d.text_wrap(SANS, 8.5, MARGIN, DH - 170, bw, 2, 0, LEFT, GRAY,
                    "Untrusted NIP-87 Nostr posts. Verifying connects directly over HTTPS to check NUT-07/09/11/12.")
        if self.is_added:
            d.button(0, MARGIN, DH - 102, bw, 72, "Already Added to Wallet", 0)
        else:
            d.button(HOT_DISC_ADD, MARGIN, DH - 102, bw, 72, "Verify & Add Mint", 1)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_DISC_ADD and not self.is_added:
            url = str(self.mint.get("url", ""))

            def done(ok: bool, data: dict[str, Any]) -> None:
                if ok:
                    self.is_added = True
                    self.app.toast("Mint added")
                    self.app.pop()
                elif not data.get("cancelled"):
                    self.status = str(data.get("error", "Mint rejected"))
                    self.app.redraw(RD_FAST)

            self.app.secure("add_mint", {"url": url}, done)
