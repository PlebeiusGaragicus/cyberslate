"""Bitcoin Seeds & Watch-Only xpub screens (testnet seeds + watch-only xpubs; mainnet seeds NEVER saved)."""
from typing import Any

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN,
    MONO, PALE, RD_FAST, RD_FULL, RIGHT, SANS, SEMI, WHITE, Draw, Ev,
)
from helpers import fmt_sats, fmt_time_full

HOT_GEN = 300
HOT_WATCH = 301
HOT_FOLLOW = 310
HOT_XPUB = 311
HOT_ADDRS = 312
HOT_WORDS = 313
HOT_DEL = 314
HOT_NEXT_QR = 315
HOT_XPUB_MODE0 = 320
HOT_CHAIN0 = 330
HOT_MORE = 335
HOT_WATCH_SAVE = 340
HOT_WATCH_MODE0 = 341
HOT_WATCH_LBL = 343
HOT_WATCH_KEY = 344


def _draw_main_pill(d: Draw, x: float, y: float, w: float = 82.0, h: float = 34.0) -> None:
    d.round_rect(x, y, w, h, h / 2.0, BLACK)
    d.text_box(BOLD, 8.5, x, y, w, h, CENTRE, WHITE, "MAIN")


class SeedsScreen(kit.ListScreen):
    """Saved testnet seeds and watch-only xpubs, plus seed tools (+) and Watch xpub."""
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
        return 112.0

    def draw_row(self, d: Draw, item: dict[str, Any], y: float, h: float) -> None:
        is_seed = item.get("kind") == "seed"
        is_main = item.get("net") == "main"
        fp = str(item.get("fp", ""))
        nwords = int(item.get("nwords", 0) or 0)
        label = str(item.get("label", "")) or (f"Seed {fp}" if is_seed and fp else "Watch-only xpub")
        followed = item.get("followed") if isinstance(item.get("followed"), dict) else None

        right_w = 240.0 if (followed is not None and followed.get("balance") is not None) else 0.0
        if is_main:
            _draw_main_pill(d, DW - MARGIN - 82.0, y + 54.0, 82.0, 32.0)
        d.text_box(SEMI, 13, MARGIN, y + 12, DW - 2 * MARGIN - right_w - 10, 34, LEFT, BLACK, label)
        if followed is not None and followed.get("balance") is not None:
            d.text_box(BOLD, 12, DW - MARGIN - 240, y + 12, 240, 34, RIGHT, BLACK,
                       f"{fmt_sats(int(followed['balance']))} sat")

        net_lbl = "Mainnet" if is_main else "Testnet"
        if is_seed:
            nw_txt = f"{nwords} words · " if nwords > 0 else ""
            sub1 = f"Testnet seed · {nw_txt}{net_lbl}"
        else:
            sub1 = f"Watch-only xpub · {net_lbl}"
        d.text_box(SANS, 9.5, MARGIN, y + 50, DW - 2 * MARGIN - (96 if is_main else 0), 26, LEFT, DARK, sub1)

        path = str(item.get("path", ""))
        sub2 = f"FP {fp} · {path}" if fp else path
        d.text_box(MONO, 9, MARGIN, y + 78, DW - 2 * MARGIN - (96 if is_main else 0), 24, LEFT, GRAY, sub2)
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, LIGHT)

    def draw_empty(self, d: Draw) -> None:
        d.text_box(SEMI, 13, MARGIN, 320, DW - 2 * MARGIN, 44, CENTRE, DARK, "No seeds or watch accounts")
        d.text_wrap(SANS, 10, MARGIN + 40, 376, DW - 2 * MARGIN - 80, 4, 0, CENTRE, GRAY,
                    "Tap + to generate or check a seed (words, dice, coins, or RNG — mainnet words are never saved) or Watch to follow any xpub/zpub.")

    def on_row(self, item: dict[str, Any]) -> None:
        self.app.push(SeedDetailScreen, item)

    def on_button(self, id: int) -> None:
        if id == HOT_GEN:
            self.app.secure("seeds_gen", {}, lambda ok, _: self._load() if ok else None)
        elif id == HOT_WATCH:
            self.app.push(WatchXpubScreen)


class SeedDetailScreen(kit.KitScreen):
    """Account details, next receive address QR (tap to enlarge), background balance follow, xpub export, addresses."""
    name = "seed_detail"
    ticks = True

    item: dict[str, Any]
    followed: dict[str, Any] | None
    next_addr: str = ""
    next_idx: int = 0
    status: str = ""
    busy: bool = False
    polling: bool = False
    scan_n: int = 0

    def __init__(self, app: slate.App, item: dict[str, Any]) -> None:
        super().__init__(app)
        self.item = dict(item)
        f = self.item.get("followed")
        self.followed = dict(f) if isinstance(f, dict) else None
        self.next_addr = str(self.followed.get("next", "")) if self.followed else ""
        self.next_idx = int(self.followed.get("next_index", 0) or 0) if self.followed else 0
        self.status = ""
        self.busy = False
        self.polling = False
        self.scan_n = 0

    def enter(self) -> None:
        def got_followed(ok: bool, data: dict[str, Any]) -> None:
            if ok and not data.get("never") and data.get("at") is not None:
                self.followed = dict(data)
                if data.get("next"):
                    self.next_addr = str(data["next"])
                    self.next_idx = int(data.get("next_index", 0) or 0)
                    self.app.redraw(RD_FAST)
                    return
            self._load_next_addr()

        self.app.vault("seeds_followed", {"id": self.item["id"]}, got_followed)

    def _load_next_addr(self) -> None:
        idx = int(self.followed.get("next_index", 0) or 0) if self.followed else 0
        self.next_idx = idx

        def got(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                addrs = data.get("addresses", [])
                if addrs:
                    self.next_addr = str(addrs[0].get("address", ""))
            self.app.redraw(RD_FAST)

        self.app.vault("seeds_addresses", {"id": self.item["id"], "chain": 0, "from": idx, "count": 1}, got)

    def tick(self) -> None:
        if not self.busy or self.polling:
            return
        self.app.keep_awake()
        self.polling = True

        def polled(ok: bool, data: dict[str, Any]) -> None:
            self.polling = False
            if not ok:
                self.busy = False
                self.status = str(data.get("error", "Follow failed"))
                self.app.redraw(RD_FAST)
                return
            if data.get("running"):
                n = int(data.get("progress", 0) or 0)
                if n != self.scan_n:
                    self.scan_n = n
                    self.status = f"Scanning address {n}…" if n > 0 else "Connecting to mempool.space…"
                    self.app.redraw(RD_FAST)
                return
            self.busy = False
            if data.get("done") and isinstance(data.get("result"), dict):
                res = dict(data["result"])
                self.followed = res
                self.item["followed"] = res
                if res.get("next"):
                    self.next_addr = str(res["next"])
                    self.next_idx = int(res.get("next_index", 0) or 0)
                self.status = "Balance updated"
            self.app.redraw(RD_FAST)

        self.app.vault("seeds_follow_poll", {"id": self.item["id"]}, polled)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(str(self.item.get("label", "")) or "Account")
        y = HEADER_H + 16
        bw = DW - 2 * MARGIN
        is_seed = self.item.get("kind") == "seed"
        is_main = self.item.get("net") == "main"
        fp = str(self.item.get("fp", ""))
        nwords = int(self.item.get("nwords", 0) or 0)

        meta_parts: list[str] = []
        if is_seed:
            meta_parts.append(f"{nwords}-WORD TESTNET SEED" if nwords > 0 else "TESTNET SEED")
        else:
            meta_parts.append("MAINNET WATCH" if is_main else "TESTNET WATCH")
        if fp:
            meta_parts.append(f"FP {fp}")
        if self.item.get("path"):
            meta_parts.append(str(self.item["path"]))
        if is_main:
            _draw_main_pill(d, DW - MARGIN - 82.0, y - 2.0, 82.0, 32.0)
        d.text_box(SEMI, 9.5, MARGIN, y, bw - (92 if is_main else 0), 28, LEFT, GRAY, " · ".join(meta_parts))
        y += 34

        # Balance card
        f = self.followed
        bal = int(f.get("balance", 0)) if f else 0
        pend = int(f.get("pending", 0)) if f else 0
        used_n = int(f.get("used_count", 0)) if f else 0
        at_ts = int(f.get("at", 0) or 0) if f else 0
        d.round_frame(MARGIN, y, bw, 122, 14, 2, BLACK)
        d.text_box(BOLD, 22, MARGIN + 20, y + 10, bw - 190, 44, LEFT, BLACK,
                   f"{fmt_sats(bal)} sat" if f is not None else "Not checked")
        if f is not None:
            p_str = (f" · +{fmt_sats(pend)} pending" if pend > 0 else f" · {fmt_sats(pend)} pending" if pend < 0 else "")
            sub1 = f"{used_n} used addr{'s' if used_n != 1 else ''}{p_str}"
            sub2 = f"Checked {fmt_time_full(at_ts)}" if at_ts > 0 else "Cached balance"
        else:
            sub1 = "Offline — tap Follow to scan balance"
            sub2 = "Sends derived addresses to mempool.space"
        d.text_box(SANS, 9.5, MARGIN + 20, y + 60, bw - 186, 26, LEFT, DARK, sub1)
        d.text_box(SANS, 8.5, MARGIN + 20, y + 88, bw - 186, 24, LEFT, GRAY, sub2)
        d.small_button(HOT_FOLLOW if not self.busy else 0, DW - MARGIN - 150, y + 34, 130, 52,
                       "Checking…" if self.busy else "Follow")
        y += 132

        # Privacy note when already checked (short, single line)
        if f is not None:
            d.text_box(SANS, 8.5, MARGIN, y, bw, 22, LEFT, GRAY,
                       "Follow checks your derived addresses on mempool.space")
            y += 26

        # Next receive address QR (tap to enlarge)
        if self.next_addr:
            qsz = 290.0
            qx = (DW - qsz) / 2.0
            d.qr(qx, y, qsz, f"bitcoin:{self.next_addr}")
            d.hot_plain(HOT_NEXT_QR, qx - 10, y - 4, qsz + 20, qsz + 56)
            y += qsz + 8
            d.text_box(SANS, 9, MARGIN, y, bw, 24, CENTRE, GRAY,
                       f"Next receive address (#{self.next_idx}) · tap QR to enlarge")
            y += 24
            d.text_box(MONO, 9, MARGIN, y, bw, 28, CENTRE, BLACK, self.next_addr)
            y += 36

        bw2 = (bw - 16) / 2
        d.button(HOT_XPUB, MARGIN, y, bw2, 64, "Export xpub", 0)
        d.button(HOT_ADDRS, MARGIN + bw2 + 16, y, bw2, 64, "Addresses", 0)
        y += 78

        if is_seed:
            d.button(HOT_WORDS, MARGIN, y, bw - kit.TRASH_W - 16, 62, "Show testnet words", 0)
        if self.status:
            d.text_box(SANS, 9.5, MARGIN, DH - 126, bw - kit.TRASH_W - 16, 30, LEFT, DARK, self.status)
        kit.trash_button(d, HOT_DEL, DW - MARGIN - kit.TRASH_W, DH - 92)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_FOLLOW and not self.busy:
            if not self.app.preview:
                _, online, _ = self.app.wifi()
                if not online:
                    self.status = "Wi-Fi is offline — connect to check mempool.space"
                    self.app.redraw(RD_FAST)
                    return
            self.busy = True
            self.scan_n = 0
            self.status = "Scanning address 1…"
            self.app.redraw(RD_FAST)

            def started(ok: bool, data: dict[str, Any]) -> None:
                if not ok:
                    self.busy = False
                    self.status = str(data.get("error", "Follow failed"))
                    self.app.redraw(RD_FAST)

            self.app.vault("seeds_follow_start", {"id": self.item["id"]}, started)
        elif hot == HOT_NEXT_QR and self.next_addr:
            base = str(self.item.get("path", "m/84'/1'/0'"))
            self.app.push(AddrQrScreen, self.next_addr, f"{base}/0/{self.next_idx}")
        elif hot == HOT_XPUB:
            self.app.push(SeedXpubScreen, self.item["id"], str(self.item.get("label", "")), str(self.item.get("net", "test")))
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
    """Export zpub/vpub, xpub/tpub, or BIP-380 checksummed descriptor as a scannable QR code."""
    name = "seed_xpub"

    item_id: str = ""
    label: str = ""
    net: str = "test"
    mode: int = 0  # 0=zpub/vpub, 1=xpub/tpub, 2=descriptor
    info: dict[str, Any]

    def __init__(self, app: slate.App, item_id: str, label: str = "", net: str = "test") -> None:
        super().__init__(app)
        self.item_id = item_id
        self.label = label
        self.net = net
        self.mode = 0
        self.info = {}

    def enter(self) -> None:
        def got(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.info = data
                if data.get("net"):
                    self.net = str(data["net"])
            self.app.redraw(RD_FULL)

        self.app.vault("seeds_xpub", {"id": self.item_id}, got)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(f"Export · {self.label or 'xpub'}")
        y = HEADER_H + 18
        is_main = self.net == "main"
        tabs = ["zpub", "xpub", "Descriptor"] if is_main else ["vpub", "tpub", "Descriptor"]
        d.segmented_pill(HOT_XPUB_MODE0, MARGIN, y, DW - 2 * MARGIN, 52, tabs, self.mode)
        y += 66
        key = ("zpub", "xpub", "descriptor")[self.mode]
        val = str(self.info.get(key, ""))
        if val:
            fp = str(self.info.get("fp", ""))
            path = str(self.info.get("path", ""))
            meta = f"{'Mainnet' if is_main else 'Testnet'} · {path}" + (f" · FP {fp}" if fp else " · watch-only")
            d.text_box(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 26, CENTRE, GRAY, meta)
            y += 32
            qsz = 440.0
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
    """Add a watch-only xpub via phone Wi-Fi upload page (`seeds-serve`) or manual keyboard entry with custom label."""
    name = "watch_xpub"

    mode: int = 0  # 0=Phone (Wi-Fi QR), 1=Type manually
    url: str = ""
    label_val: str = ""
    xpub_val: str = ""
    focus: int = 1  # 0=label, 1=xpub
    status: str = ""
    ed_lbl_id: str = "watch-lbl-1"
    ed_key_id: str = "watch-key-1"

    def __init__(self, app: slate.App) -> None:
        super().__init__(app)
        self.mode = 0
        self.url = ""
        self.label_val = ""
        self.xpub_val = ""
        self.focus = 1
        self.status = ""
        self.ed_lbl_id = f"watch-lbl-{id(self)}"
        self.ed_key_id = f"watch-key-{id(self)}"

    def enter(self) -> None:
        self._start_serve()

    def leave(self) -> None:
        self.app.seeds_watch_stop()

    def _start_serve(self) -> None:
        self.url = ""
        self.status = "Starting Wi-Fi upload page…"
        self.app.seeds_watch_start(port=8081, on_event=self._on_watch_ev)
        self.app.redraw(RD_FAST)

    def _on_watch_ev(self, ev: dict[str, Any]) -> None:
        if "url" in ev:
            self.url = str(ev["url"])
            self.status = "Waiting for your phone…"
            self.app.redraw(RD_FULL)
        elif "watched" in ev:
            self.app.seeds_watch_stop()
            self.app.toast("Watch account added")
            self.app.pop()
        elif "refused" in ev:
            self.status = f"Refused: {ev['refused']}"
            self.app.redraw(RD_FAST)
        elif "error" in ev:
            self.status = str(ev["error"])
            self.app.redraw(RD_FAST)

    def _sync_active_editor(self) -> None:
        if self.mode == 1:
            if self.focus == 0:
                self.label_val = self.app.text
            else:
                self.xpub_val = self.app.text

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        if self.mode == 1:
            d.header("Watch xpub", "Save", HOT_WATCH_SAVE)
        else:
            d.header("Watch xpub")
        y = HEADER_H + 16
        bw = DW - 2 * MARGIN
        d.segmented_pill(HOT_WATCH_MODE0, MARGIN, y, bw, 50, ["From phone (Wi-Fi)", "Type manually"], self.mode)
        y += 66

        if self.mode == 0:
            d.text_wrap(SANS, 10, MARGIN, y, bw, 3, 0, LEFT, DARK,
                        "Scan with a phone on the same Wi-Fi to paste a BIP-84 xpub, zpub, tpub, or vpub and give it a name.")
            y += 72
            if self.url:
                qsz = 430.0
                d.qr((DW - qsz) / 2.0, y, qsz, self.url)
                y += qsz + 18
                d.text_wrap(MONO, 9, MARGIN, y, bw, 3, 0, CENTRE, DARK, self.url)
                y += 76
            else:
                d.round_frame(MARGIN, y, bw, 320, 14, 2, LIGHT)
                d.text_wrap(SANS, 11, MARGIN + 24, y + 126, bw - 48, 3, 0, CENTRE, DARK,
                            self.status or "Starting Wi-Fi page…")
                y += 340
            if self.status and self.url:
                d.text_wrap(SANS, 10, MARGIN, DH - 140, bw, 2, 0, CENTRE, DARK, self.status)
            d.text_box(SANS, 9, MARGIN, DH - 74, bw, 44, CENTRE, GRAY,
                       "Watch-only: holds no private keys and can never spend.")
            return

        # Manual mode: custom label + xpub editors
        d.text_box(SEMI, 9.5, MARGIN, y, bw, 26, LEFT, GRAY, "LABEL (OPTIONAL)")
        y += 28
        d.round_frame(MARGIN, y, bw, 56, 12, 2.5 if self.focus == 0 else 1.5, BLACK if self.focus == 0 else GRAY)
        if self.focus == 0:
            d.editor(self.ed_lbl_id, MARGIN + 14, bw - 28, 10.5, y + 8, y + 48, y + 48,
                     kb=True, text=self.label_val, single=1, plain=1)
        else:
            d.text_box(SANS, 10.5, MARGIN + 14, y, bw - 28, 56, LEFT, BLACK if self.label_val else GRAY,
                       self.label_val or "Sparrow wallet (tap to edit)")
            d.hot_plain(HOT_WATCH_LBL, MARGIN, y, bw, 56)
        y += 72

        d.text_box(SEMI, 9.5, MARGIN, y, bw, 26, LEFT, GRAY, "ACCOUNT XPUB / ZPUB / TPUB / VPUB")
        y += 28
        d.round_frame(MARGIN, y, bw, 134, 12, 2.5 if self.focus == 1 else 1.5, BLACK if self.focus == 1 else GRAY)
        if self.focus == 1:
            d.editor(self.ed_key_id, MARGIN + 14, bw - 28, 9.5, y + 8, y + 126, y + 126,
                     kb=True, text=self.xpub_val, single=0, plain=1)
        else:
            d.text_wrap(MONO, 9.5, MARGIN + 14, y + 10, bw - 28, 4, 0, LEFT, BLACK if self.xpub_val else GRAY,
                        self.xpub_val or "Tap to paste or type xpub…")
            d.hot_plain(HOT_WATCH_KEY, MARGIN, y, bw, 134)
        y += 146

        if self.status:
            d.text_wrap(SANS, 9.5, MARGIN, y, bw, 2, 0, LEFT, DARK, self.status)

    def _save(self) -> None:
        self._sync_active_editor()
        val = self.xpub_val.strip()
        lbl = self.label_val.strip() or "Watch-only"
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

        self.app.vault("seeds_watch_add", {"label": lbl, "xpub": val}, done)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_WATCH_MODE0:
            if self.mode != 0:
                self._sync_active_editor()
                self.mode = 0
                self._start_serve()
        elif hot == HOT_WATCH_MODE0 + 1:
            if self.mode != 1:
                self.app.seeds_watch_stop()
                self.mode = 1
                self.status = ""
                self.focus = 1
                self.app.text = self.xpub_val
                self.app.redraw(RD_FAST)
        elif hot == HOT_WATCH_LBL and self.mode == 1:
            self._sync_active_editor()
            self.focus = 0
            self.app.text = self.label_val
            self.app.redraw(RD_FAST)
        elif hot == HOT_WATCH_KEY and self.mode == 1:
            self._sync_active_editor()
            self.focus = 1
            self.app.text = self.xpub_val
            self.app.redraw(RD_FAST)
        elif hot == HOT_WATCH_SAVE and self.mode == 1:
            self._save()
