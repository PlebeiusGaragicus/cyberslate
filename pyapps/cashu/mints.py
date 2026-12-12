"""Cashu Mints screens: list, detail, add mint (trusted confirm), and Nostr NIP-87 discovery."""
import json
from typing import Any

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN,
    MONO, PALE, RD_FAST, RIGHT, SANS, SEMI, WHITE, Draw, Ev,
)
from helpers import draw_test_mint_banner, fmt_sats, format_tidy_status, is_test_mint, short_mint

HOT_ADD = 200
HOT_DISC = 201
HOT_TIDY = 210
HOT_RESTOCK = 211
HOT_DEL = 212
HOT_SUBMIT = 220
HOT_TESTNUT = 221
HOT_REFRESH = 230

NIP87_RELAYS = ["wss://nos.lol", "wss://relay.primal.net"]


class MintsScreen(kit.ListScreen):
    """List of added Cashu mints, with balance, fee, NUT support, Add (+), and Nostr Discover."""
    name = "mints"
    title = "Mints"

    mints: list[dict[str, Any]]
    bal_by_url: dict[str, int]
    locked: bool = False

    def __init__(self, app: slate.App) -> None:
        super().__init__(app)
        self.mints = []
        self.bal_by_url = {}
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
        d.text_box(SANS, 9, MARGIN, y + 80, DW - 2 * MARGIN, 24, LEFT, GRAY, f"Fee {fee} ppk · {nuts}")
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, LIGHT)

    def draw_empty(self, d: Draw) -> None:
        d.text_box(SEMI, 13, MARGIN, 340, DW - 2 * MARGIN, 44, CENTRE, DARK, "No mints added yet")
        d.text_wrap(SANS, 10, MARGIN + 40, 396, DW - 2 * MARGIN - 80, 3, 0, CENTRE, GRAY,
                    "Tap + to enter a mint URL (like https://testnut.cashu.space) or Discover to browse via Nostr.")

    def on_row(self, item: dict[str, Any]) -> None:
        self.app.push(MintDetailScreen, item, self.bal_by_url.get(str(item.get("url", "")), 0), self.locked)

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
    locked: bool = False
    status: str = ""
    busy: bool = False

    def __init__(self, app: slate.App, mint: dict[str, Any], balance: int = 0, locked: bool = False) -> None:
        super().__init__(app)
        self.mint = dict(mint)
        self.balance = balance
        self.locked = locked
        self.status = ""
        self.busy = False

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        url = str(self.mint.get("url", ""))
        d.header(str(self.mint.get("name", "")) or short_mint(url))
        y = HEADER_H + 24

        d.round_frame(MARGIN, y, DW - 2 * MARGIN, 130, 14, 2, BLACK)
        d.text_box(SANS, 9.5, MARGIN + 20, y + 14, DW - 2 * MARGIN - 40, 26, LEFT, GRAY, "MINT URL")
        d.text_box(MONO, 9.5, MARGIN + 20, y + 40, DW - 2 * MARGIN - 40, 30, LEFT, BLACK, url)
        bal_txt = "Locked" if self.locked else f"{fmt_sats(self.balance)} sat"
        d.text_box(BOLD, 16, MARGIN + 20, y + 76, DW - 2 * MARGIN - 40, 42, LEFT, BLACK, bal_txt)
        y += 146

        if is_test_mint(url, str(self.mint.get("name", ""))):
            draw_test_mint_banner(d, MARGIN, y, DW - 2 * MARGIN, 44)
            y += 56

        desc = str(self.mint.get("description", ""))
        motd = str(self.mint.get("motd", ""))
        if desc:
            y = d.text_wrap(SANS, 10.5, MARGIN, y, DW - 2 * MARGIN, 3, 0, LEFT, DARK, desc) + 12
        if motd:
            d.round_rect(MARGIN, y, DW - 2 * MARGIN, 54, 10, PALE)
            d.text_box(SANS, 9.5, MARGIN + 16, y + 8, DW - 2 * MARGIN - 32, 38, LEFT, BLACK, f"MOTD: {motd}")
            y += 68

        fee = int(self.mint.get("fee_ppk", 0))
        ver = str(self.mint.get("version", ""))
        d.text_box(SANS, 10, MARGIN, y, DW - 2 * MARGIN, 32, LEFT, DARK, f"Fee: {fee} ppk   ·   Version: {ver or '—'}")
        y += 38
        flags = [
            f"NUT-07 {'✓' if self.mint.get('nut07') else '✗'}",
            f"NUT-09 {'✓' if self.mint.get('nut09') else '✗'}",
            f"NUT-11 {'✓' if self.mint.get('nut11') else '✗'}",
            f"NUT-12 {'✓' if self.mint.get('nut12') else '✗'}",
        ]
        d.text_box(MONO, 9.5, MARGIN, y, DW - 2 * MARGIN, 32, LEFT, BLACK, "   ".join(flags))
        y += 56

        if not self.locked:
            bw = (DW - 2 * MARGIN - 16) / 2
            d.button(HOT_TIDY if not self.busy else 0, MARGIN, y, bw, 68, "Tidy coins", 0)
            d.button(HOT_RESTOCK if not self.busy else 0, MARGIN + bw + 16, y, bw, 68, "Restock small", 0)
            y += 88

        if self.status:
            d.text_wrap(SANS, 10, MARGIN, y, DW - 2 * MARGIN, 3, 0, LEFT, DARK, self.status)

        if not self.locked:
            kit.trash_button(d, HOT_DEL, DW - MARGIN - kit.TRASH_W, DH - 96)

    def tap(self, hot: int, e: Ev) -> None:
        url = str(self.mint.get("url", ""))
        if hot == HOT_TIDY and not self.busy:
            self.busy = True
            self.status = "Tidying (claim inbox + settle + restock)…"
            self.app.redraw(RD_FAST)

            def done(ok: bool, data: dict[str, Any]) -> None:
                self.busy = False
                self.status = format_tidy_status(data) if ok else str(data.get("error", "Tidy failed"))
                if ok and "balance" in data:
                    self.balance = int(data["balance"])
                self.app.redraw(RD_FAST)

            self.app.vault("tidy", {"mint": url}, done)
        elif hot == HOT_RESTOCK and not self.busy:
            self.busy = True
            self.status = "Restocking small denominations…"
            self.app.redraw(RD_FAST)

            def done_r(ok: bool, data: dict[str, Any]) -> None:
                self.busy = False
                if ok:
                    if "balance" in data:
                        self.balance = int(data["balance"])
                    nc = len(data.get("coins", []))
                    self.status = f"Restocked: {nc} coins ready"
                else:
                    self.status = str(data.get("error", "Restock failed"))
                self.app.redraw(RD_FAST)

            self.app.vault("restock", {"mint": url}, done_r)
        elif hot == HOT_DEL:
            kit.Confirm.ask(
                self.app,
                e,
                "Remove this mint?",
                f"Remove {short_mint(url)} from Cashu. Coins on it must be swept first.",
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
    """Discover Cashu mints via Nostr NIP-87 (kinds 38172 & 38000) over sandboxed app.websocket."""
    name = "discover_mints"
    title = "Discover Mints (Nostr)"

    found: dict[str, dict[str, Any]]
    sockets: list[Any]
    status: str = ""

    def __init__(self, app: slate.App) -> None:
        super().__init__(app)
        self.found = {}
        self.sockets = []
        self.status = ""

    def enter(self) -> None:
        kit.ListScreen.enter(self)
        self._start_query()

    def leave(self) -> None:
        for w in self.sockets:
            w.close()
        self.sockets = []

    def _start_query(self) -> None:
        for w in self.sockets:
            w.close()
        self.sockets = []
        self.found = {}
        if self.app.preview:
            self.found = {
                "https://testnut.cashu.space": {
                    "url": "https://testnut.cashu.space",
                    "name": "Testnut (Fake Bitcoin)",
                    "nuts": "4,5,7,8,9,10,11,12",
                    "recs": 14,
                },
                "https://nofees.testnut.cashu.space": {
                    "url": "https://nofees.testnut.cashu.space",
                    "name": "No-Fee Testnut",
                    "nuts": "4,5,7,9,11,12",
                    "recs": 6,
                },
            }
            self.status = "Preview sample — tap a mint to verify & add"
            self.app.redraw(RD_FAST)
            return

        self.status = "Querying Nostr relays (NIP-87)…"
        for idx, relay in enumerate(NIP87_RELAYS):
            sub_id = f"nip87-{idx}"

            def make_open(ws_ref: list[Any], sid: str) -> Any:
                def on_open() -> None:
                    ws = ws_ref[0]
                    ws.send(json.dumps(["REQ", sid, {"kinds": [38172], "limit": 40}, {"kinds": [38000], "#k": ["38172"], "limit": 80}]))
                return on_open

            def on_msg(text: str) -> None:
                self._handle_nostr(text)

            ws_box: list[Any] = []
            w = self.app.websocket(relay, on_msg, on_open=make_open(ws_box, sub_id))
            ws_box.append(w)
            self.sockets.append(w)
        self.app.redraw(RD_FAST)

    def _handle_nostr(self, text: str) -> None:
        try:
            msg = json.loads(text)
        except ValueError:
            return
        if not isinstance(msg, list) or len(msg) < 2:
            return
        if msg[0] == "EOSE":
            self.status = f"Found {len(self.found)} mints — tap one to verify & add"
            self.app.redraw(RD_FAST)
            return
        if msg[0] != "EVENT" or len(msg) < 3 or not isinstance(msg[2], dict):
            return
        ev = msg[2]
        kind = ev.get("kind")
        tags = ev.get("tags", [])
        if kind == 38172:
            url, nuts = "", ""
            for t in tags:
                if isinstance(t, list) and len(t) >= 2:
                    if t[0] == "u" and str(t[1]).startswith("https://"):
                        url = str(t[1]).rstrip("/")
                    elif t[0] == "nuts":
                        nuts = str(t[1])
            if url:
                rec = self.found.setdefault(url, {"url": url, "name": short_mint(url), "nuts": nuts, "recs": 0})
                if nuts:
                    rec["nuts"] = nuts
                self.app.redraw(RD_FAST)
        elif kind == 38000:
            for t in tags:
                if isinstance(t, list) and len(t) >= 2 and t[0] == "u" and str(t[1]).startswith("https://"):
                    url = str(t[1]).rstrip("/")
                    rec = self.found.setdefault(url, {"url": url, "name": short_mint(url), "nuts": "", "recs": 0})
                    rec["recs"] = int(rec.get("recs", 0)) + 1
                    self.app.redraw(RD_FAST)

    def buttons(self) -> list[tuple[str, int]]:
        return [("Refresh", HOT_REFRESH)]

    def items(self) -> list[dict[str, Any]]:
        return sorted(self.found.values(), key=lambda m: (-int(m.get("recs", 0)), str(m.get("url", ""))))

    def row_h(self, item: dict[str, Any]) -> float:
        return 96.0

    def draw_row(self, d: Draw, item: dict[str, Any], y: float, h: float) -> None:
        url = str(item.get("url", ""))
        recs = int(item.get("recs", 0))
        d.text_box(SEMI, 12, MARGIN, y + 12, DW - 2 * MARGIN - 150, 34, LEFT, BLACK, str(item.get("name") or short_mint(url)))
        if recs > 0:
            d.text_box(SEMI, 10, DW - MARGIN - 150, y + 12, 150, 34, RIGHT, DARK, f"★ {recs}")
        d.text_box(SANS, 9, MARGIN, y + 48, DW - 2 * MARGIN, 30, LEFT, GRAY, url)
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, LIGHT)

    def draw_empty(self, d: Draw) -> None:
        d.text_box(SANS, 11, MARGIN, 360, DW - 2 * MARGIN, 44, CENTRE, DARK, self.status or "Searching relays…")

    def on_row(self, item: dict[str, Any]) -> None:
        url = str(item.get("url", ""))

        def done(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.app.toast("Mint added")
                self.app.pop()
            elif not data.get("cancelled"):
                self.app.toast(str(data.get("error", "Mint rejected")))

        self.app.secure("add_mint", {"url": url}, done)

    def on_button(self, id: int) -> None:
        if id == HOT_REFRESH:
            self._start_query()
