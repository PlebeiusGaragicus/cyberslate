"""Cashu Receive screen: offline Wi-Fi receive (Steps 1-3, works while locked!), Lightning, and Online Token Paste."""
import json
import time
from typing import Any

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN,
    MONO, PALE, RD_FAST, RD_FULL, RIGHT, SANS, SEMI, WHITE, Draw, Ev,
)
from helpers import (
    COIN_D, draw_coin, draw_test_mint_banner, draw_test_mint_pill,
    fmt_sats, is_test_mint, load_selected_mint, save_selected_mint, short_mint,
)

HOT_TAB0 = 100
HOT_PRESET0 = 110
HOT_START_RX = 120
HOT_STOP_RX = 121
HOT_STEP0 = 124
HOT_PAY_MODE0 = 127
HOT_RX_DONE = 129
HOT_MINT_NEXT = 130
HOT_KEY0 = 140
HOT_DEL = 155
HOT_CLR = 156
HOT_LN_CREATE = 160
HOT_LN_CHECK = 161
HOT_LN_NEW = 162
HOT_UNLOCK = 170
HOT_PASTE_REDEEM = 175

PRESETS = [100, 500, 1000, 5000]


class ReceiveScreen(kit.KitScreen):
    """Receive ecash offline over the Kindle's own Wi-Fi, via Lightning, or by pasting an online token."""
    name = "receive"
    ticks = True

    tab: int = 0                    # 0 = Offline Wi-Fi, 1 = Lightning, 2 = Paste Token
    locked: bool = False
    mints: list[dict[str, Any]]
    mint_idx: int = 0
    amount_str: str = "500"
    # Offline Wi-Fi receive state (Steps 1 -> 2 -> 3)
    rx_active: bool = False
    rx_step: int = 0                # 0 = Step 1 (Join Wi-Fi), 1 = Step 2 (Pay QR)
    rx_pay_mode: int = 0            # 0 = direct NUT-18 cashu:<creq> QR, 1 = http://10.42.0.1/ browser fallback
    rx_auto_advanced: bool = False
    rx_ap: dict[str, str]
    rx_pubkey: str = ""
    rx_creq: str = ""
    rx_asked: int = 0
    rx_receipt: dict[str, Any] | None = None
    rx_stop_at: float = 0.0
    rx_want_claim: bool = False
    rx_claiming: bool = False
    rx_claimed_sats: int = 0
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
    # Online token paste state
    paste_text: str = ""
    paste_ed_id: str = "cashu-paste-1"
    paste_busy: bool = False
    paste_status: str = ""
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
        self.rx_step = 0
        self.rx_pay_mode = 0
        self.rx_auto_advanced = False
        self.rx_ap = {}
        self.rx_pubkey = ""
        self.rx_creq = ""
        self.rx_asked = 0
        self.rx_receipt = None
        self.rx_stop_at = 0.0
        self.rx_want_claim = False
        self.rx_claiming = False
        self.rx_claimed_sats = 0
        self.rx_status = ""
        self.ln_quote = ""
        self.ln_invoice = ""
        self.ln_amount = 0
        self.ln_over_cap = False
        self.ln_cap = 0
        self.ln_state = ""
        self.ln_busy = False
        self.ln_tick_n = 0
        self.paste_text = ""
        self.paste_ed_id = f"cashu-paste-{id(self)}"
        self.paste_busy = False
        self.paste_status = ""
        self.inbox_sats = 0

    def enter(self) -> None:
        self._load_mints()

    def leave(self) -> None:
        if self.rx_active:
            self.app.cashu_rx_stop()
            self.rx_active = False
        if self.rx_receipt is not None or self.rx_want_claim:
            setattr(self.app, "need_tidy", True)

    def _cur_mint_obj(self) -> dict[str, Any] | None:
        if not self.mints:
            return None
        return self.mints[self.mint_idx % len(self.mints)]

    def _cur_mint(self) -> str:
        cm = self._cur_mint_obj()
        return str(cm.get("url", "")) if cm else self.init_mint

    def _load_mints(self) -> None:
        def got_status(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.locked = bool(data.get("locked", self.locked))
                self.inbox_sats = int(data.get("inbox_sats", 0))
            self.app.redraw(RD_FAST)

        def got_mints(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.mints = list(data.get("mints", []))
                want = self.init_mint or load_selected_mint(self.app.data)
                if want:
                    for i, m in enumerate(self.mints):
                        if m.get("url") == want:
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
        self.rx_asked = amt
        self.rx_receipt = None
        self.rx_stop_at = 0.0
        self.rx_want_claim = False
        self.rx_claiming = False
        self.rx_claimed_sats = 0
        self.rx_status = "Preparing locked receive address…"
        self.app.redraw(RD_FAST)

        def got_req(ok: bool, data: dict[str, Any]) -> None:
            if not ok:
                self.rx_status = str(data.get("error", "Could not create receive request"))
                self.app.redraw(RD_FAST)
                return
            self.rx_pubkey = str(data.get("pubkey", ""))
            self.rx_creq = str(data.get("request", ""))
            self.rx_active = True
            self.rx_step = 0
            self.rx_pay_mode = 0
            self.rx_auto_advanced = False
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
            self.rx_status = "Moves on automatically once a phone joins."
            self.app.redraw(RD_FULL)
            return
        if "joined" in ev:
            if not self.rx_auto_advanced and self.rx_step == 0 and self.rx_receipt is None:
                self.rx_step = 1
                self.rx_auto_advanced = True
                self.rx_status = "Phone joined — scan to pay"
                self.app.redraw(RD_FULL)
            return
        if "error" in ev:
            self.rx_status = str(ev["error"])
            if self.rx_receipt is None:
                self.rx_active = False
                self.rx_ap = {}
            self.app.redraw(RD_FAST)
            return
        line = str(ev.get("line", ""))
        if line.startswith("receipt "):
            try:
                raw = json.loads(line[8:])
                res = raw.get("result") if isinstance(raw.get("result"), dict) else raw
                sent = int(res.get("accepted", 0))
                fee = int(res.get("fee", 0))
                keep = int(res.get("keep", max(0, sent - fee)))
                coins = [int(c) for c in res.get("coins", [])]
                mint = str(res.get("mint", self._cur_mint()))
                self.rx_receipt = {
                    "asked": self.rx_asked,
                    "sent": sent,
                    "fee": fee,
                    "keep": keep,
                    "coins": coins,
                    "mint": mint,
                    "when": int(time.time()),
                }
            except (ValueError, TypeError, AttributeError):
                pass
            return
        if line.startswith("received "):
            try:
                got = int(line.split()[1])
            except (IndexError, ValueError):
                got = 0
            if self.rx_receipt is None:
                self.rx_receipt = {
                    "asked": self.rx_asked,
                    "sent": got,
                    "fee": 0,
                    "keep": got,
                    "coins": [],
                    "mint": self._cur_mint(),
                    "when": int(time.time()),
                }
            self.inbox_sats += int(self.rx_receipt.get("keep", got))
            self.rx_stop_at = time.time() + 8.0
            self.rx_want_claim = True
            self.rx_status = ""
            setattr(self.app, "need_tidy", True)
            self.app.toast(f"Received {fmt_sats(int(self.rx_receipt['keep']))} sat")
            self.app.redraw(RD_FULL)
        elif line.startswith("refused "):
            self.rx_status = "Not taken: " + line[8:]
            self.app.redraw(RD_FAST)
        elif line.startswith("ready"):
            if self.rx_ap and not self.rx_receipt:
                self.rx_status = "Ready on " + self.rx_ap.get("ssid", "")
            self.app.redraw(RD_FAST)

    def _stop_offline(self) -> None:
        self.app.cashu_rx_stop()
        self.rx_active = False
        self.rx_ap = {}
        self.rx_stop_at = 0.0
        self.rx_status = ""
        self.app.redraw(RD_FAST)

    def _try_auto_claim(self) -> None:
        if not self.rx_want_claim or self.rx_claiming or self.locked or self.rx_active or self.app.preview:
            return
        _, online, _ = self.app.wifi()
        if not online:
            return
        self.rx_claiming = True
        self.rx_status = "Wi-Fi back — claiming at mint…"
        self.app.redraw(RD_FAST)

        def done(ok: bool, data: dict[str, Any]) -> None:
            self.rx_claiming = False
            if ok:
                got = int(data.get("claimed", 0))
                self.rx_want_claim = False
                self.rx_claimed_sats = got
                self.rx_status = f"Claimed {fmt_sats(got)} sat at the mint!" if got > 0 else "Claimed at the mint."
                setattr(self.app, "need_tidy", True)
            else:
                self.rx_status = str(data.get("error", "Will retry claim when online"))
            self.app.redraw(RD_FAST)

        self.app.vault("claim", {}, done)

    def _create_ln_quote(self) -> None:
        mint = self._cur_mint()
        amt = int(self.amount_str) if self.amount_str.isdigit() else 0
        if not mint or amt <= 0:
            self.ln_state = "Enter an amount in sats first"
            self.app.redraw(RD_FAST)
            return
        if not self.app.preview:
            _, online, _ = self.app.wifi()
            if not online:
                self.ln_state = "Wi-Fi is offline — connect to create a Lightning invoice"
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
                setattr(self.app, "need_tidy", True)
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

    def _redeem_paste(self) -> None:
        tok = (self.app.text or self.paste_text).strip()
        if not tok:
            self.paste_status = "Paste or type a cashuB… or cashuA… token first"
            self.app.redraw(RD_FAST)
            return
        if not self.app.preview:
            _, online, _ = self.app.wifi()
            if not online:
                self.paste_status = "Wi-Fi is offline — connect to redeem online tokens"
                self.app.redraw(RD_FAST)
                return
        self.paste_busy = True
        self.paste_status = "Redeeming token at mint…"
        self.app.redraw(RD_FAST)

        def done(ok: bool, data: dict[str, Any]) -> None:
            self.paste_busy = False
            if ok:
                got = int(data.get("received", 0))
                self.paste_text = ""
                self.paste_ed_id += "r"
                self.app.text = ""
                self.paste_status = f"Received {fmt_sats(got)} sat!"
                setattr(self.app, "need_tidy", True)
                self.app.toast(f"Received {fmt_sats(got)} sat")
            else:
                self.paste_status = str(data.get("error", "Could not redeem token"))
            self.app.redraw(RD_FAST)

        self.app.vault("receive_online", {"mint": self._cur_mint(), "token": tok}, done)

    def tick(self) -> None:
        if self.rx_active:
            self.app.keep_awake()
            if self.rx_stop_at > 0 and time.time() >= self.rx_stop_at:
                self.rx_stop_at = 0.0
                self.app.cashu_rx_stop()
                self.rx_active = False
                self.rx_ap = {}
                self.app.redraw(RD_FAST)
        elif self.rx_want_claim:
            self._try_auto_claim()

        if self.tab == 1 and self.ln_quote:
            self.app.keep_awake()
            if not self.ln_busy and not self.app.preview:
                self.ln_tick_n += 1
                if self.ln_tick_n % 4 == 0:
                    self._check_ln_quote()

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Receive")
        if self.rx_receipt is not None and self.tab == 0:
            self._draw_receipt(d, HEADER_H + 14)
            return
        d.text_tabs(HOT_TAB0, ["Offline (Wi-Fi)", "Lightning", "Paste Token"], self.tab)
        y = HEADER_H + 68

        if self.tab == 0:
            self._draw_offline(d, y)
        elif self.tab == 1:
            self._draw_lightning(d, y)
        else:
            self._draw_paste(d, y)

    def _draw_mint_row(self, d: Draw, y: float) -> float:
        cm = self._cur_mint_obj()
        mint = self._cur_mint()
        label = short_mint(mint) if mint else "No mint configured"
        name = str(cm.get("name", "")) if cm else ""
        d.text_box(SEMI, 10, MARGIN, y, 76, 44, LEFT, GRAY, "Mint")
        right_reserve = 120.0 if (len(self.mints) > 1 and not self.rx_active and not self.ln_quote) else 0.0
        if mint and is_test_mint(mint, name):
            draw_test_mint_pill(d, DW - MARGIN - right_reserve - 144, y + 6, 140, 32)
            right_reserve += 150
        d.text_box(SEMI, 11, MARGIN + 72, y, DW - 2 * MARGIN - 76 - right_reserve, 44, LEFT, BLACK, label)
        if len(self.mints) > 1 and not self.rx_active and not self.ln_quote:
            d.small_button(HOT_MINT_NEXT, DW - MARGIN - 110, y, 110, 44, "Switch")
        return y + 54

    def _draw_receipt(self, d: Draw, y: float) -> None:
        rc = self.rx_receipt
        assert rc is not None
        bw = DW - 2 * MARGIN
        keep = int(rc.get("keep", 0))
        sent = int(rc.get("sent", keep))
        fee = int(rc.get("fee", 0))
        asked = int(rc.get("asked", 0))
        coins = [int(c) for c in rc.get("coins", [])]
        mint = str(rc.get("mint", ""))
        when = int(rc.get("when", 0))

        d.text_box(BOLD, 30, MARGIN, y, bw, 74, CENTRE, BLACK, f"+{fmt_sats(keep)} sat")
        y += 74
        if when:
            lt = time.localtime(when)
            hm = time.strftime("%I:%M %p", lt)
            if hm.startswith("0"):
                hm = hm[1:]
            wstr = f"Received {hm} · {time.strftime('%a %d %b', lt)}"
        else:
            wstr = "Received offline"
        d.text_box(SANS, 10.5, MARGIN, y, bw, 32, CENTRE, DARK, wstr)
        y += 38

        if is_test_mint(mint):
            draw_test_mint_banner(d, MARGIN, y, bw, 38)
            y += 48

        if asked > 0 and keep < asked:
            short = asked - keep
            d.round_rect(MARGIN, y, bw, 54, 12, BLACK)
            d.text_box(BOLD, 11.5, MARGIN + 14, y, bw - 28, 54, CENTRE, WHITE,
                       f"SHORT PAYMENT: {fmt_sats(short)} sat short of {fmt_sats(asked)} sat asked")
            y += 64

        # Drawn coins breakdown
        if coins:
            diam = 62.0 if len(coins) <= 8 else 48.0
            sp = diam + 10.0
            per = max(1, int((bw + 10.0) // sp))
            rows_n = min(2, (len(coins) + per - 1) // per)
            for idx, val in enumerate(coins[:per * rows_n]):
                r, c = divmod(idx, per)
                in_row = min(per, len(coins) - r * per)
                x0 = DW / 2.0 - (in_row - 1) * sp / 2.0
                draw_coin(d, x0 + c * sp, y + diam / 2.0 + r * sp, diam, val, filled=False)
            y += rows_n * sp + 10

        rows = [
            ("Asked for", f"{fmt_sats(asked)} sat" if asked > 0 else "Any amount"),
            ("They sent", f"{fmt_sats(sent)} sat in {len(coins)} coin{'s' if len(coins) != 1 else ''}" if coins else f"{fmt_sats(sent)} sat"),
            ("Mint's fee to claim", f"−{fmt_sats(fee)} sat" if fee > 0 else "0 sat"),
            ("You keep", f"{fmt_sats(keep)} sat"),
            ("Mint", ("TEST · " if is_test_mint(mint) else "") + short_mint(mint)),
            ("Checked offline", "DLEQ + P2PK verified"),
        ]
        for i, (k, v) in enumerate(rows):
            if i == 3:
                d.hline(MARGIN, DW - MARGIN, y - 2, 2, BLACK)
                y += 4
            d.text_box(SANS, 10.5, MARGIN, y, bw * 0.48, 42, LEFT, DARK, k)
            d.text_box(BOLD if i == 3 else SEMI, 11.5 if i == 3 else 10.5, MARGIN + bw * 0.42, y, bw * 0.58, 42, RIGHT, BLACK, v)
            y += 44

        note = self.rx_status
        if not note:
            if self.rx_active:
                note = "CyberSlate Wi-Fi stops in a few seconds; coins claim automatically once back on Wi-Fi."
            elif self.locked:
                note = "Saved to locked inbox. Unlock on Wi-Fi to claim at the mint."
            else:
                note = "Back on Wi-Fi, CyberSlate claims these coins at the mint automatically."
        d.text_wrap(SANS, 9.5, MARGIN, min(y + 10, DH - 178), bw, 3, 0, CENTRE, DARK if self.rx_status else GRAY, note)
        d.button(HOT_RX_DONE, MARGIN, DH - 104, bw, 74, "Done", 1)

    def _draw_offline(self, d: Draw, y: float) -> None:
        if not self.rx_active:
            y = self._draw_mint_row(d, y)
            d.text_box(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 44, LEFT, DARK,
                       "Receives locked ecash from a phone — works offline")
            y += 50
            amt = int(self.amount_str) if self.amount_str.isdigit() else 0
            d.round_frame(MARGIN, y, DW - 2 * MARGIN, 92, 14, 2, BLACK)
            d.text_box(BOLD, 28, MARGIN + 20, y + 6, DW - 2 * MARGIN - 40, 80, CENTRE, BLACK,
                       f"{fmt_sats(amt)} sat" if amt > 0 else "Any amount")
            y += 108
            pw = (DW - 2 * MARGIN - 30) / 4
            for i, p in enumerate(PRESETS):
                d.small_button(HOT_PRESET0 + i, MARGIN + i * (pw + 10), y, pw, 48, fmt_sats(p), amt == p)
            y += 64
            self._draw_keypad(d, y)
            if self.rx_status:
                d.text_box(SANS, 9.5, MARGIN, DH - 142, DW - 2 * MARGIN, 32, CENTRE, DARK, self.rx_status)
            d.button(HOT_START_RX, MARGIN, DH - 102, DW - 2 * MARGIN, 72, "Start Offline Receive", 1)
            return

        # Active offline receive session (Step 1: Join Wi-Fi -> Step 2: Pay QR)
        bw = DW - 2 * MARGIN
        d.segmented_pill(HOT_STEP0, MARGIN, y, bw, 50, ["1. Join Wi-Fi", "2. Pay"], self.rx_step)
        y += 62
        ssid = self.rx_ap.get("ssid", "")
        psk = self.rx_ap.get("psk", "")
        ip = self.rx_ap.get("ip", "10.42.0.1")

        if self.rx_step == 0:
            qsz = 430.0
            qx = (DW - qsz) / 2.0
            if ssid:
                wifi_qr = f"WIFI:T:WPA;S:{ssid};P:{psk};;"
                d.qr(qx, y, qsz, wifi_qr)
                d.text_box(SEMI, 12, MARGIN, y + qsz + 14, bw, 34, CENTRE, BLACK, f"Wi-Fi: {ssid}")
                d.text_box(MONO, 10, MARGIN, y + qsz + 48, bw, 30, CENTRE, DARK, f"Password: {psk}")
            else:
                d.round_frame(qx, y, qsz, qsz, 14, 2, LIGHT)
                d.text_box(SEMI, 13, qx, y + qsz / 2 - 24, qsz, 48, CENTRE, GRAY, "Starting Wi-Fi AP…")
            if self.rx_status:
                d.text_wrap(SANS, 9.5, MARGIN, DH - 182, bw - 208, 2, 0, LEFT, DARK, self.rx_status)
            d.small_button(HOT_STEP0 + 1, DW - MARGIN - 190, DH - 184, 190, 50, "Joined ›")
        else:
            # Step 2: default direct NUT-18 cashu:<creq> QR, toggleable to http://10.42.0.1/ web fallback
            d.segmented_pill(HOT_PAY_MODE0, MARGIN + 80, y, bw - 160, 44, ["Cashu QR", "Web page"], self.rx_pay_mode)
            y += 54
            qsz = 410.0
            qx = (DW - qsz) / 2.0
            if self.rx_pay_mode == 0 and self.rx_creq:
                uri = self.rx_creq if self.rx_creq.startswith("cashu:") else f"cashu:{self.rx_creq}"
                d.qr(qx, y, qsz, uri)
                d.text_box(SEMI, 11.5, MARGIN, y + qsz + 10, bw, 32, CENTRE, BLACK, "Scan in Cashu wallet (cashu.me)")
            else:
                pay_url = f"http://{ip}/"
                d.qr(qx, y, qsz, pay_url)
                d.text_box(SEMI, 12, MARGIN, y + qsz + 10, bw, 32, CENTRE, BLACK, pay_url)
            amt_lbl = f"{fmt_sats(self.rx_asked)} sat" if self.rx_asked > 0 else "Any amount"
            d.text_box(SANS, 10, MARGIN, y + qsz + 44, bw, 30, CENTRE, DARK,
                       f"{amt_lbl} · {short_mint(self._cur_mint())}")
            if self.rx_status:
                d.text_wrap(SANS, 9.5, MARGIN, DH - 150, bw, 2, 0, CENTRE, DARK, self.rx_status)
        d.button(HOT_STOP_RX, MARGIN, DH - 98, bw, 68, "Stop Receive", 0)

    def _draw_lightning(self, d: Draw, y: float) -> None:
        if self.locked:
            self._draw_locked_tab(d, y, "Unlock Cashu to create a Lightning mint invoice, or switch to Offline (Wi-Fi) to receive locked ecash now.")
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
        qx = (DW - qsz) / 2.0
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

    def _draw_paste(self, d: Draw, y: float) -> None:
        if self.locked:
            self._draw_locked_tab(d, y, "Unlock Cashu to redeem an ordinary cashuB… token online over Wi-Fi.")
            return
        y = self._draw_mint_row(d, y)
        y = d.text_wrap(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
                        "Paste or type a cashuB… / cashuA… token to redeem online.") + 14
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, 150, 12, 2, BLACK)
        d.editor(self.paste_ed_id, MARGIN + 14, DW - 2 * MARGIN - 28, 10, y + 10, y + 140, y + 140,
                 kb=True, text=self.paste_text, single=0, plain=1)
        y += 164
        if self.paste_status:
            d.text_wrap(SANS, 10, MARGIN, y, DW - 2 * MARGIN, 3, 0, LEFT, DARK, self.paste_status)
        d.button(0 if self.paste_busy else HOT_PASTE_REDEEM, MARGIN, y + 54, DW - 2 * MARGIN, 68,
                 "Redeeming…" if self.paste_busy else "Redeem Online", 1)

    def _draw_locked_tab(self, d: Draw, y: float, msg: str) -> None:
        d.round_frame(MARGIN, y + 60, DW - 2 * MARGIN, 240, 16, 2, LIGHT)
        d.text_box(SEMI, 15, MARGIN + 24, y + 100, DW - 2 * MARGIN - 48, 44, CENTRE, BLACK, "Vault is locked")
        d.text_wrap(SANS, 10.5, MARGIN + 36, y + 154, DW - 2 * MARGIN - 72, 3, 0, CENTRE, DARK, msg)
        d.button(HOT_UNLOCK, MARGIN, y + 340, DW - 2 * MARGIN, 72, "Unlock Cashu", 1)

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
        if hot in (HOT_TAB0, HOT_TAB0 + 1, HOT_TAB0 + 2):
            nt = hot - HOT_TAB0
            if nt != self.tab:
                if self.rx_active:
                    self._stop_offline()
                self.tab = nt
                if nt == 2:
                    self.app.text = self.paste_text
                self.app.redraw(RD_FAST)
            return
        if hot == HOT_MINT_NEXT and self.mints:
            self.mint_idx = (self.mint_idx + 1) % len(self.mints)
            save_selected_mint(self.app.data, self._cur_mint())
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
        elif hot == HOT_RX_DONE:
            if self.rx_active:
                self.app.cashu_rx_stop()
                self.rx_active = False
            self.app.pop()
        elif hot in (HOT_STEP0, HOT_STEP0 + 1):
            self.rx_step = hot - HOT_STEP0
            self.rx_auto_advanced = True
            if self.rx_step == 1 and self.rx_status.startswith("Moves on automatically"):
                self.rx_status = "Waiting for payment…"
            self.app.redraw(RD_FULL)
        elif hot in (HOT_PAY_MODE0, HOT_PAY_MODE0 + 1):
            self.rx_pay_mode = hot - HOT_PAY_MODE0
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
        elif hot == HOT_PASTE_REDEEM:
            self._redeem_paste()
        elif hot == HOT_UNLOCK:
            self.app.secure("unlock", {}, lambda ok, _: self._load_mints() if ok else None)
