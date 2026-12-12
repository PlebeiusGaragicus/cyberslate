"""Bitcoin Seeds & Watch-Only xpub screens (testnet seeds + watch-only xpubs; mainnet seeds NEVER saved)."""
from typing import Any

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN,
    MONO, PALE, RD_FAST, RD_FULL, RIGHT, SANS, SEMI, WHITE, Draw, Ev,
)
from helpers import fmt_sats

HOT_GEN = 300
HOT_WATCH = 301
HOT_FOLLOW = 310
HOT_XPUB = 311
HOT_ADDRS = 312
HOT_WORDS = 313
HOT_DEL = 314
HOT_XPUB_MODE0 = 320
HOT_CHAIN0 = 330
HOT_MORE = 335
HOT_WATCH_SAVE = 340
HOT_WATCH_SAMPLE = 341


class SeedsScreen(kit.ListScreen):
    """Saved testnet seeds and watch-only xpubs, plus ephemeral generator (+) and Watch xpub."""
    name = "seeds"
    title = "Seeds"

    items_list: list[dict[str, Any]]
    status: str = ""

    def __init__(self, app: slate.App) -> None:
        super().__init__(app)
        self.items_list = []
        self.status = ""

    def enter(self) -> None:
        kit.ListScreen.enter(self)
        self._load()

    def resume(self) -> None:
        self._load()

    def _load(self) -> None:
        def got(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.items_list = list(data.get("items", []))
                self.status = ""
            else:
                self.status = str(data.get("error", ""))
            self.app.redraw(RD_FAST)

        self.app.vault("seeds_list", {}, got)

    def buttons(self) -> list[tuple[str, int]]:
        return [("+", HOT_GEN), ("Watch", HOT_WATCH)]

    def items(self) -> list[dict[str, Any]]:
        return self.items_list

    def row_h(self, item: dict[str, Any]) -> float:
        return 110.0

    def draw_row(self, d: Draw, item: dict[str, Any], y: float, h: float) -> None:
        label = str(item.get("label", "")) or str(item.get("fp", ""))
        kind = "Testnet seed" if item.get("kind") == "seed" else "Watch-only xpub"
        net = "Mainnet" if item.get("net") == "main" else "Testnet"
        fp = str(item.get("fp", ""))
        followed = item.get("followed") if isinstance(item.get("followed"), dict) else None
        d.text_box(SEMI, 13, MARGIN, y + 14, DW - 2 * MARGIN - 250, 34, LEFT, BLACK, label)
        if followed is not None and followed.get("balance") is not None:
            d.text_box(BOLD, 12, DW - MARGIN - 240, y + 14, 240, 34, RIGHT, BLACK, f"{fmt_sats(int(followed['balance']))} sat")
        d.text_box(SANS, 9.5, MARGIN, y + 50, DW - 2 * MARGIN, 24, LEFT, DARK, f"{kind} · {net}")
        d.text_box(MONO, 9, MARGIN, y + 76, DW - 2 * MARGIN, 24, LEFT, GRAY, f"FP {fp} · {item.get('path', '')}")
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, LIGHT)

    def draw_empty(self, d: Draw) -> None:
        d.text_box(SEMI, 13, MARGIN, 320, DW - 2 * MARGIN, 44, CENTRE, DARK, "No seeds or watch accounts")
        d.text_wrap(SANS, 10, MARGIN + 40, 376, DW - 2 * MARGIN - 80, 4, 0, CENTRE, GRAY,
                    "Tap + to generate a seed (hardware RNG, dice, or coin flips — mainnet words are never saved) or Watch to follow any xpub/zpub.")

    def on_row(self, item: dict[str, Any]) -> None:
        self.app.push(SeedDetailScreen, item)

    def on_button(self, id: int) -> None:
        if id == HOT_GEN:
            self.app.secure("seeds_gen", {}, lambda ok, _: self._load() if ok else None)
        elif id == HOT_WATCH:
            self.app.push(WatchXpubScreen)


class SeedDetailScreen(kit.KitScreen):
    """Account details, next receive address QR, balance follow, xpub export, and address browser."""
    name = "seed_detail"

    item: dict[str, Any]
    next_addr: str = ""
    status: str = ""
    busy: bool = False

    def __init__(self, app: slate.App, item: dict[str, Any]) -> None:
        super().__init__(app)
        self.item = dict(item)
        self.next_addr = ""
        self.status = ""
        self.busy = False

    def _followed(self) -> dict[str, Any] | None:
        f = self.item.get("followed")
        return f if isinstance(f, dict) else None

    def enter(self) -> None:
        f = self._followed()
        if f and f.get("next"):
            self.next_addr = str(f["next"])
            self.app.redraw(RD_FAST)
            return
        idx = int(f.get("next_index", 0)) if f else 0

        def got(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                addrs = data.get("addresses", [])
                if addrs:
                    self.next_addr = str(addrs[0].get("address", ""))
            self.app.redraw(RD_FAST)

        self.app.vault("seeds_addresses", {"id": self.item["id"], "chain": 0, "from": idx, "count": 1}, got)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(str(self.item.get("label", "")) or "Account")
        y = HEADER_H + 18

        kind = "TESTNET SEED" if self.item.get("kind") == "seed" else ("MAINNET WATCH" if self.item.get("net") == "main" else "TESTNET WATCH")
        d.text_box(SEMI, 9.5, MARGIN, y, DW - 2 * MARGIN, 28, LEFT, GRAY,
                   f"{kind} · FP {self.item.get('fp', '')} · {self.item.get('path', '')}")
        y += 34

        f = self._followed()
        bal = int(f.get("balance", 0)) if f else 0
        pend = int(f.get("pending", 0)) if f else 0
        used_n = int(f.get("used_count", 0)) if f else 0
        next_idx = int(f.get("next_index", 0)) if f else 0
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, 96, 14, 2, BLACK)
        d.text_box(BOLD, 22, MARGIN + 20, y + 10, DW - 2 * MARGIN - 200, 48, LEFT, BLACK,
                   f"{fmt_sats(bal)} sat" if f is not None else "Not checked")
        if f is not None:
            p_str = (f" · +{fmt_sats(pend)} pending" if pend > 0 else f" · {fmt_sats(pend)} pending" if pend < 0 else "")
            sub = f"{used_n} used addr{'s' if used_n != 1 else ''}{p_str}"
        else:
            sub = "Tap Follow to check mempool.space"
        d.text_box(SANS, 9.5, MARGIN + 20, y + 58, DW - 2 * MARGIN - 200, 28, LEFT, DARK, sub)
        d.small_button(HOT_FOLLOW if not self.busy else 0, DW - MARGIN - 150, y + 22, 130, 52,
                       "Checking…" if self.busy else "Follow")
        y += 114

        # Next receive address QR
        if self.next_addr:
            qsz = 310.0
            d.qr((DW - qsz) / 2, y, qsz, f"bitcoin:{self.next_addr}")
            y += qsz + 10
            d.text_box(SANS, 9, MARGIN, y, DW - 2 * MARGIN, 24, CENTRE, GRAY,
                       f"Next receive address (#{next_idx})")
            y += 24
            d.text_box(MONO, 9, MARGIN, y, DW - 2 * MARGIN, 28, CENTRE, BLACK, self.next_addr)
            y += 38

        bw = (DW - 2 * MARGIN - 16) / 2
        d.button(HOT_XPUB, MARGIN, y, bw, 66, "Export xpub", 0)
        d.button(HOT_ADDRS, MARGIN + bw + 16, y, bw, 66, "Addresses", 0)
        y += 82

        if self.item.get("kind") == "seed":
            d.button(HOT_WORDS, MARGIN, y, DW - 2 * MARGIN - kit.TRASH_W - 16, 64, "Show testnet words", 0)
        if self.status:
            d.text_box(SANS, 9.5, MARGIN, DH - 140, DW - 2 * MARGIN, 30, LEFT, DARK, self.status)
        kit.trash_button(d, HOT_DEL, DW - MARGIN - kit.TRASH_W, DH - 92)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_FOLLOW and not self.busy:
            self.busy = True
            self.status = "Scanning mempool.space…"
            self.app.redraw(RD_FAST)

            def done(ok: bool, data: dict[str, Any]) -> None:
                self.busy = False
                if ok:
                    self.item["followed"] = dict(data)
                    if data.get("next"):
                        self.next_addr = str(data["next"])
                    self.status = "Balance updated"
                    self.app.redraw(RD_FAST)
                else:
                    self.status = str(data.get("error", "Follow failed"))
                    self.app.redraw(RD_FAST)

            self.app.vault("seeds_follow", {"id": self.item["id"]}, done)
        elif hot == HOT_XPUB:
            self.app.push(SeedXpubScreen, self.item["id"], str(self.item.get("label", "")))
        elif hot == HOT_ADDRS:
            self.app.push(SeedAddressesScreen, self.item["id"], str(self.item.get("label", "")))
        elif hot == HOT_WORDS and self.item.get("kind") == "seed":
            self.app.secure("seeds_show", {"id": self.item["id"]})
        elif hot == HOT_DEL:
            kit.Confirm.ask(
                self.app,
                e,
                "Delete this account?",
                "Remove this testnet seed or watch-only xpub from the vault.",
                self._do_delete,
                yes="Delete",
            )

    def _do_delete(self) -> None:
        def done(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.app.toast("Deleted")
                self.app.pop()
            else:
                self.status = str(data.get("error", "Delete failed"))
                self.app.redraw(RD_FAST)

        self.app.vault("seeds_delete", {"id": self.item["id"]}, done)


class SeedXpubScreen(kit.KitScreen):
    """Export zpub / xpub / descriptor as a scannable QR code."""
    name = "seed_xpub"

    item_id: str = ""
    label: str = ""
    mode: int = 0  # 0=zpub, 1=xpub, 2=descriptor
    info: dict[str, Any]

    def __init__(self, app: slate.App, item_id: str, label: str = "") -> None:
        super().__init__(app)
        self.item_id = item_id
        self.label = label
        self.mode = 0
        self.info = {}

    def enter(self) -> None:
        def got(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.info = data
            self.app.redraw(RD_FULL)

        self.app.vault("seeds_xpub", {"id": self.item_id}, got)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(f"Export · {self.label or 'xpub'}")
        y = HEADER_H + 18
        d.segmented_pill(HOT_XPUB_MODE0, MARGIN, y, DW - 2 * MARGIN, 52, ["zpub / vpub", "xpub / tpub", "Descriptor"], self.mode)
        y += 70
        key = ("zpub", "xpub", "descriptor")[self.mode]
        val = str(self.info.get(key, ""))
        if val:
            qsz = 460.0
            d.qr((DW - qsz) / 2, y, qsz, val)
            d.text_wrap(MONO, 9, MARGIN, y + qsz + 18, DW - 2 * MARGIN, 5, 0, LEFT, DARK, val)
        else:
            d.text_box(SANS, 11, MARGIN, 360, DW - 2 * MARGIN, 44, CENTRE, GRAY, "Loading…")

    def tap(self, hot: int, e: Ev) -> None:
        if HOT_XPUB_MODE0 <= hot < HOT_XPUB_MODE0 + 3:
            self.mode = hot - HOT_XPUB_MODE0
            self.app.redraw(RD_FULL)


class SeedAddressesScreen(kit.ListScreen):
    """Derived BIP-84 Receive / Change addresses; tap any row for a full-screen QR."""
    name = "seed_addrs"
    title = "Addresses"
    list_y = HEADER_H + 62

    item_id: str = ""
    chain: int = 0
    addrs: list[dict[str, Any]]

    def __init__(self, app: slate.App, item_id: str, label: str = "") -> None:
        super().__init__(app)
        self.item_id = item_id
        self.title = f"Addresses · {label}" if label else "Addresses"
        self.chain = 0
        self.addrs = []

    def enter(self) -> None:
        kit.ListScreen.enter(self)
        self._load(0, append=False)

    def _load(self, start: int, append: bool) -> None:
        def got(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                got_list = list(data.get("addresses", []))
                if append:
                    self.addrs.extend(got_list)
                else:
                    self.addrs = got_list
            self.app.redraw(RD_FAST)

        self.app.vault("seeds_addresses", {"id": self.item_id, "chain": self.chain, "from": start, "count": 10}, got)

    def draw_header(self, d: Draw) -> None:
        d.header(self.title)
        d.text_tabs(HOT_CHAIN0, ["Receive (0)", "Change (1)"], self.chain)

    def items(self) -> list[dict[str, Any]]:
        return self.addrs

    def tail(self) -> list[tuple[Any, float]]:
        return [("more", 84.0)] if self.addrs else []

    def row_h(self, item: dict[str, Any]) -> float:
        return 82.0

    def draw_row(self, d: Draw, item: dict[str, Any], y: float, h: float) -> None:
        d.text_box(SEMI, 10, MARGIN, y + 10, DW - 2 * MARGIN, 26, LEFT, GRAY, str(item.get("path", "")))
        d.text_box(MONO, 9.5, MARGIN, y + 38, DW - 2 * MARGIN, 32, LEFT, BLACK, str(item.get("address", "")))
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, LIGHT)

    def draw_tail(self, d: Draw, key: Any, y: float, h: float) -> None:
        d.small_button(HOT_MORE, MARGIN + 160, y + 14, DW - 2 * MARGIN - 320, 52, "Load 10 more")

    def on_row(self, item: dict[str, Any]) -> None:
        self.app.push(AddrQrScreen, str(item.get("address", "")), str(item.get("path", "")))

    def on_button(self, id: int) -> None:
        if id in (HOT_CHAIN0, HOT_CHAIN0 + 1):
            self.chain = id - HOT_CHAIN0
            self.off = 0.0
            self._load(0, append=False)
        elif id == HOT_MORE:
            self._load(len(self.addrs), append=True)


class AddrQrScreen(kit.KitScreen):
    """Full-screen QR code for one derived Bitcoin address."""
    name = "addr_qr"

    address: str = ""
    path: str = ""

    def __init__(self, app: slate.App, address: str, path: str) -> None:
        super().__init__(app)
        self.address = address
        self.path = path

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Receive Address")
        qsz = 520.0
        d.qr((DW - qsz) / 2, HEADER_H + 56, qsz, f"bitcoin:{self.address}")
        d.text_box(SEMI, 11, MARGIN, HEADER_H + 600, DW - 2 * MARGIN, 34, CENTRE, DARK, self.path)
        d.text_wrap(MONO, 10, MARGIN, HEADER_H + 644, DW - 2 * MARGIN, 3, 0, CENTRE, BLACK, self.address)


class WatchXpubScreen(kit.KitScreen):
    """Add a watch-only extended public key (xpub / zpub / tpub / vpub)."""
    name = "watch_xpub"

    xpub: str = ""
    status: str = ""
    ed_id: str = "watch-xpub-1"

    def __init__(self, app: slate.App) -> None:
        super().__init__(app)
        self.xpub = ""
        self.status = ""
        self.ed_id = f"watch-xpub-{id(self)}"

    def enter(self) -> None:
        self.app.text = self.xpub

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Watch xpub", "Save", HOT_WATCH_SAVE)
        y = HEADER_H + 22
        d.text_wrap(SANS, 10, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
                    "Paste or type a BIP-84 xpub, zpub, tpub, or vpub. Watch-only accounts hold no private keys.")
        y += 68
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, 150, 12, 2, BLACK)
        d.editor(self.ed_id, MARGIN + 14, DW - 2 * MARGIN - 28, 10, y + 10, y + 140, y + 140,
                 kb=True, text=self.xpub, single=0, plain=1)
        if self.status:
            d.text_wrap(SANS, 10, MARGIN, y + 166, DW - 2 * MARGIN, 3, 0, LEFT, DARK, self.status)

    def _save(self) -> None:
        val = (self.app.text or self.xpub).strip()
        if not val:
            self.status = "Enter an xpub / zpub / tpub / vpub"
            self.app.redraw(RD_FAST)
            return

        def done(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.app.toast("Watch account added")
                self.app.pop()
            else:
                self.status = str(data.get("error", "Invalid xpub"))
                self.app.redraw(RD_FAST)

        self.app.vault("seeds_watch_add", {"label": "Watch-only", "xpub": val}, done)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_WATCH_SAVE:
            self._save()
