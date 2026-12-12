"""Cashu Receive screen: offline Wi-Fi receive (works while locked!) + online Lightning mint quotes."""
import json
from typing import Any

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN,
    MONO, PALE, RD_FAST, RD_FULL, RIGHT, SANS, SEMI, WHITE, Draw, Ev,
)
from helpers import fmt_sats, short_mint

HOT_TAB0 = 100
HOT_PRESET0 = 110
HOT_START_RX = 120
HOT_STOP_RX = 121
HOT_QR_MODE0 = 125
HOT_MINT_NEXT = 130
HOT_KEY0 = 140
HOT_DEL = 155
HOT_CLR = 156
HOT_LN_CREATE = 160
HOT_LN_CHECK = 161
HOT_LN_NEW = 162
HOT_UNLOCK = 170
HOT_CLAIM = 171

PRESETS = [100, 500, 1000, 5000]


class ReceiveScreen(kit.KitScreen):
    """Receive ecash offline over the Kindle's own Wi-Fi (even while locked) or load sats via Lightning."""
    name = "receive"
    ticks = True

    tab: int = 0                    # 0 = Offline Wi-Fi, 1 = Lightning
    locked: bool = False
    mints: list[dict[str, Any]]
    mint_idx: int = 0
    amount_str: str = "500"
    # Offline Wi-Fi receive state
    rx_active: bool = False
    rx_qr_mode: int = 0             # 0 = Join Wi-Fi QR, 1 = Pay Page QR
    rx_ap: dict[str, str]
    rx_pubkey: str = ""
    rx_creq: str = ""
    rx_got: int = 0
    rx_status: str = ""
    # Lightning quote state
    ln_quote: str = ""
    ln_invoice: str = ""
    ln_amount: int = 0
    ln_over_cap: bool = False
    ln_cap: int = 0
    ln_state: str = ""
    ln_busy: bool = False
    ln_tick_n: int = 0
    inbox_sats: int = 0

    def __init__(self, app: slate.App, mint_url: str = "", locked: bool = False, tab: int = 0) -> None:
        super().__init__(app)
        self.init_mint = mint_url
        self.locked = locked
        self.tab = tab
        self.mints = []
        self.mint_idx = 0
        self.amount_str = "500"
        self.rx_active = False
        self.rx_qr_mode = 0
        self.rx_ap = {}
        self.rx_pubkey = ""
        self.rx_creq = ""
        self.rx_got = 0
        self.rx_status = ""
        self.ln_quote = ""
        self.ln_invoice = ""
        self.ln_amount = 0
        self.ln_over_cap = False
        self.ln_cap = 0
        self.ln_state = ""
        self.ln_busy = False
        self.ln_tick_n = 0
        self.inbox_sats = 0

    def enter(self) -> None:
        self._load_mints()

    def leave(self) -> None:
        if self.rx_active:
            self.app.cashu_rx_stop()
            self.rx_active = False

    def _cur_mint(self) -> str:
        if not self.mints:
            return self.init_mint
        return str(self.mints[self.mint_idx % len(self.mints)].get("url", ""))

    def _load_mints(self) -> None:
        def got_status(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.locked = bool(data.get("locked", self.locked))
                self.inbox_sats = int(data.get("inbox_sats", 0))
            self.app.redraw(RD_FAST)

        def got_mints(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.mints = list(data.get("mints", []))
                if self.init_mint:
                    for i, m in enumerate(self.mints):
                        if m.get("url") == self.init_mint:
                            self.mint_idx = i
                            break
            self.app.redraw(RD_FAST)

        self.app.vault("status", {}, got_status)
        self.app.vault("mints_public", {}, got_mints)

    def _start_offline(self) -> None:
        mint = self._cur_mint()
        if not mint:
            self.rx_status = "Add a Cashu mint first"
            self.app.redraw(RD_FAST)
            return
        amt = int(self.amount_str) if self.amount_str.isdigit() else 0
        self.rx_status = "Preparing locked receive address…"
        self.rx_got = 0
        self.app.redraw(RD_FAST)

        def got_req(ok: bool, data: dict[str, Any]) -> None:
            if not ok:
                self.rx_status = str(data.get("error", "Could not create receive request"))
                self.app.redraw(RD_FAST)
                return
            self.rx_pubkey = str(data.get("pubkey", ""))
            self.rx_creq = str(data.get("request", ""))
            self.rx_active = True
            self.rx_qr_mode = 0
            self.rx_status = "Starting CyberSlate Wi-Fi…"
            self.app.cashu_rx_start(
                mint=mint,
                amount=amt,
                pubkey=self.rx_pubkey,
                creq=self.rx_creq,
                port=80,
                ap=True,
                on_event=self._on_rx_event,
            )
            self.app.redraw(RD_FAST)

        self.app.vault("request", {"mint": mint, "amount": amt, "url": "http://10.42.0.1/pay"}, got_req)

    def _on_rx_event(self, ev: dict[str, Any]) -> None:
        if "ap" in ev and isinstance(ev["ap"], dict):
            self.rx_ap = {k: str(v) for k, v in ev["ap"].items()}
            self.rx_status = "1) Scan Wi-Fi QR on phone, then 2) tap Pay Page"
            self.app.redraw(RD_FULL)
            return
        if "error" in ev:
            self.rx_status = str(ev["error"])
            self.app.redraw(RD_FAST)
            return
        line = str(ev.get("line", ""))
        if line.startswith("received "):
            try:
                got = int(line.split()[1])
            except (IndexError, ValueError):
                got = 0
            self.rx_got += got
            self.inbox_sats += got
            self.rx_status = f"Received {fmt_sats(self.rx_got)} sat — verified offline!"
            self.app.toast(f"Received {fmt_sats(got)} sat")
            self.app.redraw(RD_FULL)
        elif line.startswith("refused "):
            self.rx_status = "Refused: " + line[8:]
            self.app.redraw(RD_FAST)
        elif line.startswith("ready"):
            if self.rx_ap:
                self.rx_status = "Ready for payment on " + self.rx_ap.get("ssid", "")
            self.app.redraw(RD_FAST)

    def _stop_offline(self) -> None:
        self.app.cashu_rx_stop()
        self.rx_active = False
        self.rx_ap = {}
        self.rx_status = ""
        self.app.redraw(RD_FAST)

    def _create_ln_quote(self) -> None:
        mint = self._cur_mint()
        amt = int(self.amount_str) if self.amount_str.isdigit() else 0
        if not mint or amt <= 0:
            self.ln_state = "Enter an amount in sats first"
            self.app.redraw(RD_FAST)
            return
        self.ln_busy = True
        self.ln_state = "Requesting Lightning invoice…"
        self.app.redraw(RD_FAST)

        def got(ok: bool, data: dict[str, Any]) -> None:
            self.ln_busy = False
            if not ok:
                self.ln_state = str(data.get("error", "Mint quote failed"))
                self.app.redraw(RD_FAST)
                return
            self.ln_quote = str(data.get("quote", ""))
            self.ln_invoice = str(data.get("invoice", ""))
            self.ln_amount = int(data.get("amount", amt))
            self.ln_over_cap = bool(data.get("advisory_over_cap", False))
            self.ln_cap = int(data.get("advisory_cap_sats", 0))
            self.ln_state = "Waiting for Lightning payment…"
            self.app.redraw(RD_FULL)

        self.app.vault("mint_quote_create", {"mint": mint, "amount": amt}, got)

    def _check_ln_quote(self) -> None:
        if not self.ln_quote or self.ln_busy:
            return
        mint = self._cur_mint()
        self.ln_busy = True
        self.ln_state = "Checking payment…"
        self.app.redraw(RD_FAST)

        def got_mint(ok: bool, data: dict[str, Any]) -> None:
            self.ln_busy = False
            if ok:
                got = int(data.get("minted", self.ln_amount))
                self.ln_state = f"Minted {fmt_sats(got)} sat!"
                self.ln_quote = ""
                self.ln_invoice = ""
                self.ln_over_cap = False
                self.app.toast(f"Loaded {fmt_sats(got)} sat")
            else:
                self.ln_state = str(data.get("error", "Could not mint"))
            self.app.redraw(RD_FULL)

        def got_check(ok: bool, data: dict[str, Any]) -> None:
            if not ok:
                self.ln_busy = False
                self.ln_state = str(data.get("error", "Check failed"))
                self.app.redraw(RD_FAST)
                return
            if data.get("paid") or str(data.get("state", "")).upper() == "PAID":
                self.ln_state = "Paid! Minting blind ecash coins…"
                self.app.redraw(RD_FAST)
                self.app.vault("mint_quote_mint", {"mint": mint, "quote": self.ln_quote, "wait_secs": 0}, got_mint)
            else:
                self.ln_busy = False
                self.ln_state = "Still unpaid — scan the invoice to pay"
                self.app.redraw(RD_FAST)

        self.app.vault("mint_quote_check", {"mint": mint, "quote": self.ln_quote}, got_check)

    def tick(self) -> None:
        if self.tab == 1 and self.ln_quote and not self.ln_busy and not self.app.preview:
            self.ln_tick_n += 1
            if self.ln_tick_n % 4 == 0:
                self._check_ln_quote()

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Receive")
        d.text_tabs(HOT_TAB0, ["Offline (Wi-Fi)", "Lightning"], self.tab)
        y = HEADER_H + 68

        if self.tab == 0:
            self._draw_offline(d, y)
        else:
            self._draw_lightning(d, y)

    def _draw_mint_row(self, d: Draw, y: float) -> float:
        mint = self._cur_mint()
        label = short_mint(mint) if mint else "No mint configured"
        d.text_box(SEMI, 10, MARGIN, y, 100, 44, LEFT, GRAY, "Mint")
        d.text_box(SEMI, 11, MARGIN + 80, y, DW - 2 * MARGIN - 200, 44, LEFT, BLACK, label)
        if len(self.mints) > 1 and not self.rx_active and not self.ln_quote:
            d.small_button(HOT_MINT_NEXT, DW - MARGIN - 110, y, 110, 44, "Switch")
        return y + 54

    def _draw_offline(self, d: Draw, y: float) -> None:
        if not self.rx_active:
            y = self._draw_mint_row(d, y)
            d.text_box(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 44, LEFT, DARK,
                       "Receives P2PK-locked ecash directly from a phone — works even while locked.")
            y += 50
            amt = int(self.amount_str) if self.amount_str.isdigit() else 0
            d.round_frame(MARGIN, y, DW - 2 * MARGIN, 92, 14, 2, BLACK)
            d.text_box(BOLD, 28, MARGIN + 20, y + 6, DW - 2 * MARGIN - 40, 80, CENTRE, BLACK,
                       f"{fmt_sats(amt)} sat" if amt > 0 else "Any amount")
            y += 108
            # Quick preset pills
            pw = (DW - 2 * MARGIN - 30) / 4
            for i, p in enumerate(PRESETS):
                d.small_button(HOT_PRESET0 + i, MARGIN + i * (pw + 10), y, pw, 48, fmt_sats(p), amt == p)
            y += 64
            self._draw_keypad(d, y)
            if self.rx_status:
                d.text_box(SANS, 9.5, MARGIN, DH - 142, DW - 2 * MARGIN, 32, CENTRE, DARK, self.rx_status)
            d.button(HOT_START_RX, MARGIN, DH - 102, DW - 2 * MARGIN, 72, "Start Offline Receive", 1)
            return

        # Active offline receive session
        d.segmented_pill(HOT_QR_MODE0, MARGIN, y, DW - 2 * MARGIN, 52, ["1. Join Wi-Fi", "2. Pay Page"], self.rx_qr_mode)
        y += 68
        ssid = self.rx_ap.get("ssid", "")
        psk = self.rx_ap.get("psk", "")
        ip = self.rx_ap.get("ip", "10.42.0.1")

        if self.rx_got > 0:
            d.round_rect(MARGIN, y, DW - 2 * MARGIN, 74, 14, PALE)
            d.round_frame(MARGIN, y, DW - 2 * MARGIN, 74, 14, 2, BLACK)
            d.text_box(BOLD, 16, MARGIN + 16, y + 12, DW - 2 * MARGIN - 32, 50, CENTRE, BLACK,
                       f"Received {fmt_sats(self.rx_got)} sat")
            y += 88

        qsz = 430.0 if self.rx_got == 0 else 360.0
        qx = (DW - qsz) / 2
        if self.rx_qr_mode == 0:
            if ssid:
                wifi_qr = f"WIFI:T:WPA;S:{ssid};P:{psk};;"
                d.qr(qx, y, qsz, wifi_qr)
                d.text_box(SEMI, 12, MARGIN, y + qsz + 12, DW - 2 * MARGIN, 34, CENTRE, BLACK, f"Wi-Fi: {ssid}")
                d.text_box(MONO, 10, MARGIN, y + qsz + 46, DW - 2 * MARGIN, 30, CENTRE, DARK, f"Password: {psk}")
            else:
                d.round_frame(qx, y, qsz, qsz, 14, 2, LIGHT)
                d.text_box(SEMI, 13, qx, y + qsz / 2 - 24, qsz, 48, CENTRE, GRAY, "Starting Wi-Fi AP…")
        else:
            pay_url = f"http://{ip}/"
            d.qr(qx, y, qsz, pay_url)
            d.text_box(SEMI, 12, MARGIN, y + qsz + 12, DW - 2 * MARGIN, 34, CENTRE, BLACK, pay_url)
            amt = int(self.amount_str) if self.amount_str.isdigit() else 0
            d.text_box(SANS, 10, MARGIN, y + qsz + 46, DW - 2 * MARGIN, 30, CENTRE, DARK,
                       f"{fmt_sats(amt)} sat · {short_mint(self._cur_mint())}")

        if self.rx_status:
            d.text_wrap(SANS, 9.5, MARGIN, DH - 150, DW - 2 * MARGIN, 2, 0, CENTRE, DARK, self.rx_status)
        d.button(HOT_STOP_RX, MARGIN, DH - 98, DW - 2 * MARGIN, 68, "Stop Receive", 0)

    def _draw_lightning(self, d: Draw, y: float) -> None:
        if self.locked:
            d.round_frame(MARGIN, y + 60, DW - 2 * MARGIN, 240, 16, 2, LIGHT)
            d.text_box(SEMI, 15, MARGIN + 24, y + 100, DW - 2 * MARGIN - 48, 44, CENTRE, BLACK,
                       "Vault is locked")
            d.text_wrap(SANS, 10.5, MARGIN + 36, y + 154, DW - 2 * MARGIN - 72, 3, 0, CENTRE, DARK,
                        "Unlock Cashu to create a Lightning mint invoice, or switch to Offline (Wi-Fi) to receive locked ecash now.")
            d.button(HOT_UNLOCK, MARGIN, y + 340, DW - 2 * MARGIN, 72, "Unlock Cashu", 1)
            return

        if not self.ln_invoice:
            y = self._draw_mint_row(d, y)
            amt = int(self.amount_str) if self.amount_str.isdigit() else 0
            d.round_frame(MARGIN, y, DW - 2 * MARGIN, 92, 14, 2, BLACK)
            d.text_box(BOLD, 28, MARGIN + 20, y + 6, DW - 2 * MARGIN - 40, 80, CENTRE, BLACK,
                       f"{fmt_sats(amt)} sat")
            y += 108
            pw = (DW - 2 * MARGIN - 30) / 4
            for i, p in enumerate(PRESETS):
                d.small_button(HOT_PRESET0 + i, MARGIN + i * (pw + 10), y, pw, 48, fmt_sats(p), amt == p)
            y += 64
            self._draw_keypad(d, y)
            if self.ln_state:
                d.text_box(SANS, 9.5, MARGIN, DH - 142, DW - 2 * MARGIN, 32, CENTRE, DARK, self.ln_state)
            d.button(HOT_LN_CREATE if not self.ln_busy else 0, MARGIN, DH - 102, DW - 2 * MARGIN, 72,
                     "Creating…" if self.ln_busy else "Create Lightning Invoice", 1)
            return

        # Showing BOLT11 QR with LIGHTNING: URI prefix
        d.text_box(SEMI, 14, MARGIN, y, DW - 2 * MARGIN, 40, CENTRE, BLACK,
                   f"Pay {fmt_sats(self.ln_amount)} sat via Lightning")
        y += 46
        if self.ln_over_cap:
            d.round_rect(MARGIN, y, DW - 2 * MARGIN, 42, 10, PALE)
            d.round_frame(MARGIN, y, DW - 2 * MARGIN, 42, 10, 1.5, BLACK)
            cap_txt = f" ({fmt_sats(self.ln_cap)} sat)" if self.ln_cap > 0 else ""
            d.text_box(SEMI, 9.5, MARGIN + 14, y + 5, DW - 2 * MARGIN - 28, 32, CENTRE, BLACK,
                       f"Advisory: exceeds pocket-money cap{cap_txt}")
            y += 52
        qsz = 420.0 if self.ln_over_cap else 460.0
        qx = (DW - qsz) / 2
        inv_qr = self.ln_invoice.upper()
        if not inv_qr.startswith("LIGHTNING:"):
            inv_qr = "LIGHTNING:" + inv_qr
        d.qr(qx, y, qsz, inv_qr)
        d.text_box(SANS, 10, MARGIN, y + qsz + 14, DW - 2 * MARGIN, 34, CENTRE, DARK,
                   self.ln_state or short_mint(self._cur_mint()))
        bw = (DW - 2 * MARGIN - 16) / 2
        d.button(HOT_LN_NEW, MARGIN, DH - 102, bw, 70, "New amount", 0)
        d.button(HOT_LN_CHECK if not self.ln_busy else 0, MARGIN + bw + 16, DH - 102, bw, 70,
                 "Checking…" if self.ln_busy else "Check & Mint", 1)

    def _draw_keypad(self, d: Draw, y: float) -> None:
        keys = ["1", "2", "3", "4", "5", "6", "7", "8", "9", "Clear", "0", "⌫"]
        cw = (DW - 2 * MARGIN - 24) / 3
        ch = 72.0
        for i, k in enumerate(keys):
            r, c = divmod(i, 3)
            kx = MARGIN + c * (cw + 12)
            ky = y + r * (ch + 10)
            hid = HOT_CLR if k == "Clear" else HOT_DEL if k == "⌫" else HOT_KEY0 + int(k)
            d.small_button(hid, kx, ky, cw, ch, k)

    def tap(self, hot: int, e: Ev) -> None:
        if hot in (HOT_TAB0, HOT_TAB0 + 1):
            nt = hot - HOT_TAB0
            if nt != self.tab:
                if self.rx_active:
                    self._stop_offline()
                self.tab = nt
                self.app.redraw(RD_FAST)
            return
        if hot == HOT_MINT_NEXT and self.mints:
            self.mint_idx = (self.mint_idx + 1) % len(self.mints)
            self.app.redraw(RD_FAST)
            return
        if HOT_PRESET0 <= hot < HOT_PRESET0 + len(PRESETS):
            self.amount_str = str(PRESETS[hot - HOT_PRESET0])
            self.app.redraw(RD_FAST)
            return
        if HOT_KEY0 <= hot <= HOT_KEY0 + 9:
            digit = str(hot - HOT_KEY0)
            if self.amount_str == "0":
                self.amount_str = digit
            elif len(self.amount_str) < 8:
                self.amount_str += digit
            self.app.redraw(RD_FAST)
            return
        if hot == HOT_DEL:
            self.amount_str = self.amount_str[:-1]
            self.app.redraw(RD_FAST)
            return
        if hot == HOT_CLR:
            self.amount_str = ""
            self.app.redraw(RD_FAST)
            return
        if hot == HOT_START_RX:
            self._start_offline()
        elif hot == HOT_STOP_RX:
            self._stop_offline()
        elif hot in (HOT_QR_MODE0, HOT_QR_MODE0 + 1):
            self.rx_qr_mode = hot - HOT_QR_MODE0
            self.app.redraw(RD_FULL)
        elif hot == HOT_LN_CREATE:
            self._create_ln_quote()
        elif hot == HOT_LN_CHECK:
            self._check_ln_quote()
        elif hot == HOT_LN_NEW:
            self.ln_quote = ""
            self.ln_invoice = ""
            self.ln_over_cap = False
            self.ln_state = ""
            self.app.redraw(RD_FAST)
        elif hot == HOT_UNLOCK:
            self.app.secure("unlock", {}, lambda ok, _: self._load_mints() if ok else None)
