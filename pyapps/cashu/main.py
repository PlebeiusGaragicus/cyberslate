"""
Cashu & Seeds — CyberSlate core app.

All cryptographic keys, passphrase KDF, blind signing, and seed derivation live in the isolated
`cyberslate-vault` process. All sensitive user input and bearer QR screens live in `.secure` C screens
(`vault_ui.c`). This Python app renders the everyday UI and calls `app.vault(...)` / `app.secure(...)`.
"""
import time
from typing import Any

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN,
    MONO, PALE, RD_FAST, RD_FULL, RIGHT, SANS, SEMI, WHITE, Draw, Ev,
)
from helpers import (
    COIN_D, draw_coin, draw_coin_stack, draw_test_mint_banner, draw_test_mint_pill,
    fmt_sats, fmt_time_full, format_tidy_status, group_coins, is_test_mint,
    load_selected_mint, nearest_over, pick_coins, save_selected_mint, short_hex,
    short_mint, tx_summary,
)

# Home hot IDs
HOT_LOCK = 10
HOT_SETTINGS = 11
HOT_UNLOCK = 12
HOT_INIT = 13
HOT_RESTORE = 14
HOT_SEED_GEN = 15
HOT_RECEIVE = 16
HOT_SEND = 17
HOT_COINS = 18
HOT_MINTS = 19
HOT_SEEDS = 20
HOT_CLAIM = 21
HOT_MINT_SWITCH = 22
HOT_ALL_HIST = 23
HOT_BACKUP_NOW = 24
HOT_HIST_ROW0 = 40

# Send hot IDs
HOT_S_KEY0 = 50
HOT_S_DEL = 65
HOT_S_CLR = 66
HOT_S_PAY = 67
HOT_S_PICK = 68
HOT_S_MINT = 69
HOT_S_OVER = 70
HOT_S_RESTOCK = 71

# Coins hot IDs
HOT_C_PURSE0 = 80
HOT_C_PILE0 = 100
HOT_C_SEND = 120
HOT_C_CLEAR = 121
HOT_C_TIDY = 122
HOT_C_RESTOCK = 123
HOT_C_MINT = 124

# Tx detail hot IDs
HOT_TX_QR = 130
HOT_TX_BACK = 131

# Vault settings hot IDs
HOT_VS_CAP0 = 140
HOT_VS_BACKUP = 150
HOT_VS_PASS = 151
HOT_VS_RESTORE = 152
HOT_VS_LOCK = 153
HOT_VS_WIPE = 154

CAP_PRESETS = [10000, 50000, 100000, 250000, 0]


class HomeScreen(kit.KitScreen):
    """Main Cashu screen: uninitialized setup, locked privacy view, or unlocked purse dashboard."""
    name = "home"
    ticks = True

    loaded: bool = False
    initialized: bool = False
    locked: bool = True
    inbox_count: int = 0
    inbox_sats: int = 0
    balance: int = 0
    out_sats: int = 0
    advisory_cap: int = 50000
    over_cap: bool = False
    backup_verified: bool = False
    mints: list[dict[str, Any]]
    mint_idx: int = 0
    history: list[dict[str, Any]]
    status_msg: str = ""
    tidying: bool = False

    def __init__(self, app: slate.App) -> None:
        super().__init__(app)
        self.loaded = False
        self.initialized = False
        self.locked = True
        self.inbox_count = 0
        self.inbox_sats = 0
        self.balance = 0
        self.out_sats = 0
        self.advisory_cap = 50000
        self.over_cap = False
        self.backup_verified = False
        self.mints = []
        self.mint_idx = 0
        self.history = []
        self.status_msg = ""
        self.tidying = False

    def enter(self) -> None:
        self._refresh(allow_tidy=True)

    def resume(self) -> None:
        self._refresh(allow_tidy=True)

    def tick(self) -> None:
        if (
            self.loaded
            and self.initialized
            and not self.locked
            and not self.tidying
            and not self.app.preview
            and self.mints
        ):
            last = float(getattr(self.app, "last_tidy_at", 0.0))
            need = bool(getattr(self.app, "need_tidy", False))
            if need or (time.time() - last >= 60.0):
                self._maybe_auto_tidy()

    def _cur_mint(self) -> dict[str, Any] | None:
        if not self.mints:
            return None
        return self.mints[self.mint_idx % len(self.mints)]

    def _refresh(self, allow_tidy: bool = False) -> None:
        def got_status(ok: bool, data: dict[str, Any]) -> None:
            self.loaded = True
            if not ok:
                self.status_msg = str(data.get("error", "Vault unavailable"))
                self.app.redraw(RD_FAST)
                return
            self.initialized = bool(data.get("initialized", False))
            self.locked = bool(data.get("locked", True))
            self.inbox_count = int(data.get("inbox_count", 0))
            self.inbox_sats = int(data.get("inbox_sats", 0))
            if self.initialized and not self.locked:
                self._load_unlocked(allow_tidy=allow_tidy)
            else:
                self.balance = 0
                self.history = []
                self.status_msg = ""
                self.app.redraw(RD_FAST)

        self.app.vault("status", {}, got_status)

    def _load_unlocked(self, allow_tidy: bool = False) -> None:
        def got_sum(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.balance = int(data.get("balance", 0))
                self.out_sats = int(data.get("out", 0))
                self.inbox_sats = int(data.get("inbox", self.inbox_sats))
                self.inbox_count = int(data.get("inbox_count", self.inbox_count))
                self.advisory_cap = int(data.get("advisory_cap_sats", 50000))
                self.over_cap = bool(data.get("over_cap", False))
                self.backup_verified = bool(data.get("backup_verified", False))
                self.mints = list(data.get("mints", []))
                want_url = load_selected_mint(self.app.data)
                if want_url:
                    for i, m in enumerate(self.mints):
                        if str(m.get("url", "")) == want_url:
                            self.mint_idx = i
                            break
                if allow_tidy and self.mints:
                    self._maybe_auto_tidy()
            self.app.redraw(RD_FAST)

        def got_hist(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.history = list(data.get("history", []))
            self.app.redraw(RD_FAST)

        self.app.vault("summary", {}, got_sum)
        self.app.vault("history", {"limit": 12}, got_hist)

    def _maybe_auto_tidy(self) -> None:
        if self.tidying or self.app.preview or self.locked or not self.mints:
            return
        last = float(getattr(self.app, "last_tidy_at", 0.0))
        need = bool(getattr(self.app, "need_tidy", False))
        if not need and time.time() - last < 60.0:
            return
        _, online, _ = self.app.wifi()
        if not online:
            return
        cm = self._cur_mint()
        urls: list[str] = []
        if cm and cm.get("url"):
            urls.append(str(cm["url"]))
        for m in self.mints:
            u = str(m.get("url", ""))
            if u and u not in urls and (int(m.get("inbox", 0)) > 0 or int(m.get("out", 0)) > 0):
                urls.append(u)
        if not urls:
            return
        self.tidying = True
        setattr(self.app, "need_tidy", False)
        setattr(self.app, "last_tidy_at", time.time())
        totals: dict[str, Any] = {"claimed": 0, "redeemed": 0, "restocked": False}

        def run_next(idx: int) -> None:
            if idx >= len(urls):
                self.tidying = False
                msg = format_tidy_status(totals)
                if msg != "Up to date":
                    self.status_msg = msg
                self._load_unlocked(allow_tidy=False)
                return

            def one_done(ok: bool, data: dict[str, Any]) -> None:
                if ok:
                    totals["claimed"] = int(totals["claimed"]) + int(data.get("claimed", 0) or 0)
                    totals["redeemed"] = int(totals["redeemed"]) + int(data.get("redeemed", 0) or 0)
                    if data.get("restocked"):
                        totals["restocked"] = True
                run_next(idx + 1)

            self.app.vault("tidy", {"mint": urls[idx]}, one_done)

        run_next(0)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        if not self.loaded:
            d.header("Cashu")
            d.text_box(SANS, 12, MARGIN, 420, DW - 2 * MARGIN, 48, CENTRE, GRAY, "Opening vault…")
            return

        if not self.initialized:
            self._draw_setup(d)
            return

        if self.locked:
            self._draw_locked(d)
            return

        self._draw_unlocked(d)

    def _draw_setup(self, d: Draw) -> None:
        d.header("Cashu")
        y = HEADER_H + 80
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, 230, 18, 2, BLACK)
        d.text_box(BOLD, 20, MARGIN + 24, y + 32, DW - 2 * MARGIN - 48, 52, CENTRE, BLACK, "Cashu & Seeds")
        d.text_wrap(SANS, 11, MARGIN + 36, y + 98, DW - 2 * MARGIN - 72, 4, 0, CENTRE, DARK,
                    "Hardware-isolated ecash purse, offline Wi-Fi receive, and Bitcoin seed tools. Pocket money only — start with a test mint.")
        y += 270
        d.button(HOT_INIT, MARGIN, y, DW - 2 * MARGIN, 76, "Set up Cashu Vault", 1)
        d.button(HOT_RESTORE, MARGIN, y + 96, DW - 2 * MARGIN, 72, "Restore from 12-word Seed", 0)
        d.button(HOT_SEED_GEN, MARGIN, y + 188, DW - 2 * MARGIN, 72, "Seed Tools (Generate without Vault)", 0)
        if self.status_msg:
            d.text_wrap(SANS, 10, MARGIN, y + 284, DW - 2 * MARGIN, 2, 0, CENTRE, DARK, self.status_msg)

    def _draw_locked(self, d: Draw) -> None:
        # Hide balance and history while locked; only show incoming badge & unlock/receive/seed tools
        d.header("Cashu")
        y = HEADER_H + 84
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, 230, 18, 2, BLACK)
        d.text_box(BOLD, 24, MARGIN + 24, y + 48, DW - 2 * MARGIN - 48, 56, CENTRE, BLACK, "Locked")
        d.text_box(SANS, 10.5, MARGIN + 24, y + 114, DW - 2 * MARGIN - 48, 36, CENTRE, GRAY,
                   "Balance and history are hidden until unlocked")
        if self.inbox_count > 0:
            d.round_rect(MARGIN + 110, y + 162, DW - 2 * MARGIN - 220, 44, 22, PALE)
            d.text_box(SEMI, 10, MARGIN + 120, y + 168, DW - 2 * MARGIN - 240, 32, CENTRE, BLACK,
                       f"Incoming: {self.inbox_count} ({fmt_sats(self.inbox_sats)} sat)")
        y += 274
        d.button(HOT_UNLOCK, MARGIN, y, DW - 2 * MARGIN, 78, "Unlock", 1)
        d.button(HOT_RECEIVE, MARGIN, y + 98, DW - 2 * MARGIN, 74, "Receive Offline (Wi-Fi)", 0)
        d.button(HOT_SEED_GEN, MARGIN, y + 190, DW - 2 * MARGIN, 70, "Seed Tools (Ephemeral)", 0)
        if self.status_msg:
            d.text_wrap(SANS, 10, MARGIN, y + 286, DW - 2 * MARGIN, 2, 0, CENTRE, DARK, self.status_msg)

    def _draw_unlocked(self, d: Draw) -> None:
        d.header_n("Cashu", [("…", HOT_SETTINGS), ("Lock", HOT_LOCK)])
        y = HEADER_H + 18

        # Balance card
        cm = self._cur_mint()
        cm_url = str(cm.get("url", "")) if cm else ""
        cm_name = str(cm.get("name", "")) if cm else ""
        bal = int(cm.get("balance", self.balance)) if cm else self.balance
        card_h = 186.0 if self.over_cap else 148.0
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, card_h, 16, 2, BLACK)
        if cm and is_test_mint(cm_url, cm_name):
            draw_test_mint_pill(d, DW - MARGIN - 160, y + 18, 140, 32)
        d.text_box(BOLD, 34, MARGIN + 24, y + 16, DW - 2 * MARGIN - 196, 66, LEFT, BLACK, f"{fmt_sats(bal)} sat")
        sub_parts: list[str] = []
        if cm:
            sub_parts.append(cm_name or short_mint(cm_url))
        else:
            sub_parts.append("No mints added")
        cur_out = int(cm.get("out", 0)) if cm else self.out_sats
        if cur_out > 0:
            sub_parts.append(f"{fmt_sats(cur_out)} out")
        d.text_box(SANS, 10, MARGIN + 24, y + 92, DW - 2 * MARGIN - 160, 34, LEFT, DARK, " · ".join(sub_parts))
        if len(self.mints) > 1:
            d.small_button(HOT_MINT_SWITCH, DW - MARGIN - 126, y + 86, 106, 42, "Next mint")
        if self.over_cap:
            d.round_rect(MARGIN + 20, y + 134, DW - 2 * MARGIN - 40, 38, 10, PALE)
            d.text_box(SEMI, 9.5, MARGIN + 30, y + 138, DW - 2 * MARGIN - 60, 30, LEFT, BLACK,
                       f"Advisory cap ({fmt_sats(self.advisory_cap)} sat) exceeded — consider sweeping excess")
        y += card_h + 16

        # Unverified seed backup reminder banner
        if not self.backup_verified:
            d.round_rect(MARGIN, y, DW - 2 * MARGIN, 58, 12, BLACK)
            d.text_box(SEMI, 10, MARGIN + 18, y + 12, DW - 2 * MARGIN - 168, 34, LEFT, WHITE,
                       "Seed backup not verified — write down 12 words")
            d.small_button(HOT_BACKUP_NOW, DW - MARGIN - 136, y + 8, 122, 42, "Verify", 0)
            y += 70

        # Unclaimed inbox banner
        if self.inbox_count > 0:
            d.round_rect(MARGIN, y, DW - 2 * MARGIN, 62, 12, PALE)
            d.round_frame(MARGIN, y, DW - 2 * MARGIN, 62, 12, 1.5, BLACK)
            d.text_box(SEMI, 10.5, MARGIN + 18, y + 14, DW - 2 * MARGIN - 180, 34, LEFT, BLACK,
                       f"{self.inbox_count} unclaimed · {fmt_sats(self.inbox_sats)} sat")
            d.small_button(HOT_CLAIM, DW - MARGIN - 144, y + 9, 130, 44, "Claim", 1)
            y += 76

        # Primary Receive / Send buttons
        bw = (DW - 2 * MARGIN - 16) / 2
        d.button(HOT_RECEIVE, MARGIN, y, bw, 76, "Receive", 0)
        d.button(HOT_SEND, MARGIN + bw + 16, y, bw, 76, "Send", 1)
        y += 92

        # Secondary nav row: Coins · Mints · Seeds
        nw = (DW - 2 * MARGIN - 24) / 3
        d.small_button(HOT_COINS, MARGIN, y, nw, 54, "Coins")
        d.small_button(HOT_MINTS, MARGIN + nw + 12, y, nw, 54, f"Mints ({len(self.mints)})")
        d.small_button(HOT_SEEDS, MARGIN + 2 * (nw + 12), y, nw, 54, "Seeds")
        y += 72

        # Recent activity
        d.text_box(SEMI, 10, MARGIN, y, 360, 32, LEFT, GRAY, "RECENT ACTIVITY")
        if self.history:
            d.small_button(HOT_ALL_HIST, DW - MARGIN - 130, y - 6, 130, 40, "All ›")
        y += 38
        d.hline(MARGIN, DW - MARGIN, y, 1.5, BLACK)
        y += 8

        if not self.history:
            d.text_box(SANS, 10.5, MARGIN, y + 36, DW - 2 * MARGIN, 40, CENTRE, GRAY,
                       "No transactions yet — receive via Wi-Fi or Lightning")
        else:
            shown = self.history[:4]
            for i, tx in enumerate(shown):
                if y + 72 > DH - 20:
                    break
                head, sub = tx_summary(tx)
                d.text_box(SEMI, 12.5, MARGIN, y + 8, 260, 32, LEFT, BLACK, head)
                d.text_box(SANS, 9.5, MARGIN, y + 40, DW - 2 * MARGIN, 26, LEFT, DARK, sub)
                d.text_box(SANS, 9, DW - MARGIN - 260, y + 12, 260, 28, RIGHT, GRAY, short_mint(str(tx.get("mint", ""))))
                d.hline(MARGIN, DW - MARGIN, y + 71, 1, LIGHT)
                d.hot_plain(HOT_HIST_ROW0 + i, MARGIN, y, DW - 2 * MARGIN, 72)
                y += 72

        if self.status_msg:
            d.footer_note(self.status_msg)

    def tap(self, hot: int, e: Ev) -> None:
        cm = self._cur_mint()
        cur_url = str(cm.get("url", "")) if cm else ""
        if hot == HOT_INIT:
            def after_init(ok: bool, _d: dict[str, Any]) -> None:
                if ok:
                    self.app.secure("backup_words", {}, lambda _ok2, _d2: self._refresh(allow_tidy=True))

            self.app.secure("init", {}, after_init)
        elif hot == HOT_BACKUP_NOW:
            self.app.secure("backup_words", {}, lambda _ok, _d: self._refresh(allow_tidy=False))
        elif hot == HOT_RESTORE:
            self.app.secure("restore", {}, lambda ok, _: self._refresh() if ok else None)
        elif hot == HOT_UNLOCK:
            self.app.secure("unlock", {}, lambda ok, _: self._refresh() if ok else None)
        elif hot == HOT_LOCK:
            self.app.vault("lock", {}, lambda ok, _: self._refresh())
        elif hot == HOT_SETTINGS:
            self.app.push(VaultSettingsScreen, self.advisory_cap, self.backup_verified)
        elif hot == HOT_SEED_GEN:
            self.app.secure("seeds_gen", {})
        elif hot == HOT_RECEIVE:
            from receive import ReceiveScreen
            self.app.push(ReceiveScreen, cur_url, self.locked)
        elif hot == HOT_SEND:
            self.app.push(SendScreen, self.mints, self.mint_idx)
        elif hot == HOT_COINS:
            self.app.push(CoinsScreen, cur_url)
        elif hot == HOT_MINTS:
            from mints import MintsScreen
            self.app.push(MintsScreen)
        elif hot == HOT_SEEDS:
            from seeds_ui import SeedsScreen
            self.app.push(SeedsScreen)
        elif hot == HOT_ALL_HIST:
            self.app.push(HistoryScreen, self.history)
        elif hot == HOT_MINT_SWITCH and self.mints:
            self.mint_idx = (self.mint_idx + 1) % len(self.mints)
            cm_next = self._cur_mint()
            if cm_next and cm_next.get("url"):
                save_selected_mint(self.app.data, str(cm_next["url"]))
            self.app.redraw(RD_FAST)
        elif hot == HOT_CLAIM:
            self.status_msg = "Claiming inbox…"
            self.app.redraw(RD_FAST)

            def claimed(ok: bool, data: dict[str, Any]) -> None:
                if ok:
                    self.app.toast(f"Claimed {fmt_sats(int(data.get('claimed', 0)))} sat")
                    self._refresh()
                else:
                    self.status_msg = str(data.get("error", "Claim failed"))
                    self.app.redraw(RD_FAST)

            self.app.vault("claim", {}, claimed)
        elif HOT_HIST_ROW0 <= hot < HOT_HIST_ROW0 + len(self.history):
            self.app.push(TxDetailScreen, self.history[hot - HOT_HIST_ROW0])


class SendScreen(kit.KitScreen):
    """Numeric amount entry with instant exact-change feedback; hands off to trusted C confirm + QR."""
    name = "send"

    mints: list[dict[str, Any]]
    mint_idx: int = 0
    amount_str: str = ""
    status: str = ""
    restocking: bool = False

    def __init__(self, app: slate.App, mints: list[dict[str, Any]] | None = None, mint_idx: int = 0) -> None:
        super().__init__(app)
        self.mints = list(mints) if mints else []
        self.mint_idx = mint_idx
        self.amount_str = ""
        self.status = ""
        self.restocking = False

    def enter(self) -> None:
        if not self.mints:
            self.app.vault("summary", {}, self._got_summary)

    def _got_summary(self, ok: bool, data: dict[str, Any]) -> None:
        if ok:
            self.mints = list(data.get("mints", []))
        self.app.redraw(RD_FAST)

    def _cur(self) -> dict[str, Any] | None:
        if not self.mints:
            return None
        return self.mints[self.mint_idx % len(self.mints)]

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Send", "Pick coins", HOT_S_PICK)
        y = HEADER_H + 18
        cm = self._cur()
        bal = int(cm.get("balance", 0)) if cm else 0
        coins = [int(c) for c in (cm.get("coins", []) if cm else [])]
        mname = str(cm.get("name") or short_mint(str(cm.get("url", "")))) if cm else "No mint"

        d.text_box(SEMI, 10.5, MARGIN, y, DW - 2 * MARGIN - 130, 40, LEFT, DARK, f"{mname} · {fmt_sats(bal)} sat")
        if len(self.mints) > 1:
            d.small_button(HOT_S_MINT, DW - MARGIN - 118, y - 4, 118, 44, "Switch")
        y += 52

        amt = int(self.amount_str) if self.amount_str.isdigit() else 0
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, 112, 16, 2, BLACK)
        d.text_box(BOLD, 34, MARGIN + 20, y + 14, DW - 2 * MARGIN - 40, 84, CENTRE,
                   BLACK if amt > 0 else GRAY, f"{fmt_sats(amt)} sat" if amt > 0 else "0 sat")
        y += 126

        # Exact-change preview (Send is strictly offline-exact)
        picked: list[int] | None = None
        over: int | None = None
        hint = "Enter amount to pay"
        if amt > bal:
            hint = f"Exceeds balance ({fmt_sats(bal)} sat available)"
        elif amt > 0:
            picked = pick_coins(coins, amt)
            if picked:
                hint = f"Exact offline coins ({len(picked)}): " + " + ".join(str(c) for c in picked[:6]) + ("…" if len(picked) > 6 else "")
            else:
                over = nearest_over(coins, amt)
                if over is not None:
                    hint = f"No exact change — next exact amount is {fmt_sats(over)} sat"
                else:
                    hint = "No exact change available"
        d.text_box(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 34, CENTRE, DARK, hint)
        y += 46

        # Numeric keypad
        keys = ["1", "2", "3", "4", "5", "6", "7", "8", "9", "Clear", "0", "⌫"]
        cw = (DW - 2 * MARGIN - 24) / 3
        ch = 84.0
        for i, k in enumerate(keys):
            r, c = divmod(i, 3)
            kx = MARGIN + c * (cw + 12)
            ky = y + r * (ch + 12)
            hid = HOT_S_CLR if k == "Clear" else HOT_S_DEL if k == "⌫" else HOT_S_KEY0 + int(k)
            d.button(hid, kx, ky, cw, ch, k, 0)

        if self.status:
            d.text_box(SANS, 9.5, MARGIN, DH - 144, DW - 2 * MARGIN, 30, CENTRE, DARK, self.status)
        can_pay = cm is not None and 0 < amt <= bal and picked is not None
        if can_pay:
            d.button(HOT_S_PAY, MARGIN, DH - 102, DW - 2 * MARGIN, 74, f"Pay {fmt_sats(amt)} sat", 1)
        elif cm is not None and 0 < amt <= bal and picked is None:
            _, online, _ = self.app.wifi()
            if online and over is not None:
                bw = (DW - 2 * MARGIN - 16) / 2
                d.button(HOT_S_OVER, MARGIN, DH - 102, bw, 74, f"Use {fmt_sats(over)} sat", 1)
                d.button(0 if self.restocking else HOT_S_RESTOCK, MARGIN + bw + 16, DH - 102, bw, 74,
                         "Restocking…" if self.restocking else "Restock small", 0)
            elif online:
                d.button(0 if self.restocking else HOT_S_RESTOCK, MARGIN, DH - 102, DW - 2 * MARGIN, 74,
                         "Restocking…" if self.restocking else "Restock small", 0)
            elif over is not None:
                d.button(HOT_S_OVER, MARGIN, DH - 102, DW - 2 * MARGIN, 74, f"Use {fmt_sats(over)} sat", 1)
            else:
                d.button(0, MARGIN, DH - 102, DW - 2 * MARGIN, 74, "No exact change", 0)
        else:
            d.button(0, MARGIN, DH - 102, DW - 2 * MARGIN, 74, "Pay", 0)

    def tap(self, hot: int, e: Ev) -> None:
        if HOT_S_KEY0 <= hot <= HOT_S_KEY0 + 9:
            digit = str(hot - HOT_S_KEY0)
            if self.amount_str == "0":
                self.amount_str = digit
            elif len(self.amount_str) < 8:
                self.amount_str += digit
            self.status = ""
            self.app.redraw(RD_FAST)
        elif hot == HOT_S_DEL:
            self.amount_str = self.amount_str[:-1]
            self.status = ""
            self.app.redraw(RD_FAST)
        elif hot == HOT_S_CLR:
            self.amount_str = ""
            self.status = ""
            self.app.redraw(RD_FAST)
        elif hot == HOT_S_MINT and self.mints:
            self.mint_idx = (self.mint_idx + 1) % len(self.mints)
            cm_next = self._cur()
            if cm_next and cm_next.get("url"):
                save_selected_mint(self.app.data, str(cm_next["url"]))
            self.status = ""
            self.app.redraw(RD_FAST)
        elif hot == HOT_S_PICK:
            cm = self._cur()
            self.app.push(CoinsScreen, str(cm.get("url", "")) if cm else "")
        elif hot == HOT_S_OVER:
            cm = self._cur()
            amt = int(self.amount_str) if self.amount_str.isdigit() else 0
            if cm and amt > 0:
                over = nearest_over([int(c) for c in cm.get("coins", [])], amt)
                if over is not None:
                    self.amount_str = str(over)
                    self.status = ""
                    self.app.redraw(RD_FAST)
        elif hot == HOT_S_RESTOCK and not self.restocking:
            cm = self._cur()
            if not cm:
                return
            self.restocking = True
            self.status = "Restocking small coins…"
            self.app.redraw(RD_FAST)

            def restocked(ok: bool, data: dict[str, Any]) -> None:
                self.restocking = False
                if ok:
                    self.status = "Restocked small change"
                    self.app.vault("summary", {}, self._got_summary)
                else:
                    self.status = str(data.get("error", "Restock failed"))
                    self.app.redraw(RD_FAST)

            self.app.vault("restock", {"mint": str(cm["url"])}, restocked)
        elif hot == HOT_S_PAY:
            cm = self._cur()
            amt = int(self.amount_str) if self.amount_str.isdigit() else 0
            if not cm or amt <= 0:
                return

            def done(ok: bool, data: dict[str, Any]) -> None:
                if ok:
                    self.app.pop()
                elif not data.get("cancelled"):
                    self.status = str(data.get("error", "Payment failed"))
                    self.app.redraw(RD_FAST)

            self.app.secure("pay_amount", {"mint": str(cm["url"]), "amount": amt}, done)


class CoinsScreen(kit.KitScreen):
    """Tactile two-column coin stacks (Purse | To pay), pending out/inbox display, mint switcher, and Tidy/Restock."""
    name = "coins"

    mints: list[dict[str, Any]]
    mint_idx: int = 0
    mint_url: str = ""
    coins: list[int]
    selected: list[int]
    balance: int = 0
    out_sats: int = 0
    inbox_sats: int = 0
    status: str = ""
    busy: bool = False

    def __init__(self, app: slate.App, mint_url: str = "") -> None:
        super().__init__(app)
        self.mints = []
        self.mint_idx = 0
        self.mint_url = mint_url
        self.coins = []
        self.selected = []
        self.balance = 0
        self.out_sats = 0
        self.inbox_sats = 0
        self.status = ""
        self.busy = False

    def enter(self) -> None:
        self._load_mints_and_coins()

    def _load_mints_and_coins(self) -> None:
        def got_s(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.mints = list(data.get("mints", []))
                if self.mint_url:
                    for i, m in enumerate(self.mints):
                        if m.get("url") == self.mint_url:
                            self.mint_idx = i
                            break
                elif self.mints:
                    self.mint_idx = 0
                    self.mint_url = str(self.mints[0].get("url", ""))
            if self.mint_url:
                self._load()
            else:
                self.app.redraw(RD_FAST)

        self.app.vault("summary", {}, got_s)

    def _load(self) -> None:
        if not self.mint_url:
            self.app.redraw(RD_FAST)
            return

        def got(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.coins = [int(c) for c in data.get("coins", [])]
                self.balance = int(data.get("balance", sum(self.coins)))
                self.out_sats = int(data.get("out", 0))
                self.inbox_sats = int(data.get("inbox", 0))
                self.selected = []
            else:
                self.status = str(data.get("error", ""))
            self.app.redraw(RD_FAST)

        self.app.vault("coins", {"mint": self.mint_url}, got)

    def _denoms(self) -> list[int]:
        return sorted({int(c) for c in self.coins if int(c) > 0}, reverse=True)

    def _counts_for(self, denom: int) -> tuple[int, int]:
        total = sum(1 for c in self.coins if c == denom)
        pile = sum(1 for c in self.selected if c == denom)
        return max(0, total - pile), pile

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        if len(self.mints) > 1:
            d.header("Coins", "Next mint", HOT_C_MINT)
        else:
            d.header("Coins")
        y = HEADER_H + 10
        bw = DW - 2 * MARGIN
        d.text_box(SEMI, 11.5, MARGIN, y, bw, 32, CENTRE, BLACK,
                   f"{fmt_sats(self.balance)} sat in {len(self.coins)} coin{'s' if len(self.coins) != 1 else ''}")
        y += 32
        sub_bits = [short_mint(self.mint_url) if self.mint_url else "No mint"]
        if self.out_sats > 0:
            sub_bits.append(f"{fmt_sats(self.out_sats)} out")
        if self.inbox_sats > 0:
            sub_bits.append(f"{fmt_sats(self.inbox_sats)} unclaimed")
        d.text_box(SANS, 9.5, MARGIN, y, bw, 26, CENTRE, DARK if (self.out_sats or self.inbox_sats) else GRAY,
                   " · ".join(sub_bits))
        y += 34

        # Two-column visual coin-stack layout (Purse | To pay)
        denoms = self._denoms()
        colw = (bw - 24.0) / 2.0
        rx = MARGIN + colw + 24.0
        bottom = DH - 208.0
        if denoms:
            d.text_box(SEMI, 10, MARGIN, y, colw, 28, LEFT, GRAY, "Purse")
            d.text_box(SEMI, 10, rx, y, colw, 28, LEFT, GRAY, "To pay" if self.selected else "To pay: tap a stack")
            d.line(MARGIN + colw + 12.0, y + 4.0, MARGIN + colw + 12.0, bottom - 4.0, 1.5, LIGHT)
            ry = y + 34.0
            shown = denoms[:14]
            rh = min(84.0, (bottom - ry) / max(1, len(shown)))
            diam = min(COIN_D, max(34.0, rh - 10.0))
            active_rows = [idx for idx, dv in enumerate(shown) if self._counts_for(dv)[1] > 0]
            last_active = active_rows[-1] if active_rows else -1
            for r, dv in enumerate(shown):
                have, pile = self._counts_for(dv)
                cy = ry + (r + 0.5) * rh
                draw_coin_stack(d, MARGIN, cy, colw, diam, dv, have, filled=False)
                draw_coin_stack(d, rx, cy, colw - 92.0, diam, dv, pile, filled=True)
                if pile > 0:
                    prefix = "+ " if (r == last_active and len(active_rows) > 1) else ""
                    d.text_box(SEMI, 11.5, rx, cy - 20.0, colw, 40.0, RIGHT, BLACK, f"{prefix}{fmt_sats(dv * pile)}")
                if have > 0:
                    d.hot_plain(HOT_C_PURSE0 + r, MARGIN, cy - rh / 2.0, colw, rh)
                if pile > 0:
                    d.hot_plain(HOT_C_PILE0 + r, rx, cy - rh / 2.0, colw, rh)
        else:
            d.text_box(SANS, 11.5, MARGIN, y + 120, bw, 44, CENTRE, GRAY, "No coins yet")

        # Bottom pile summary & actions
        bar_y = DH - 196.0
        pile_sum = sum(self.selected)
        if pile_sum > 0:
            d.hline(MARGIN, rx - 24.0, bar_y, 1.5, LIGHT)
            d.hline(rx, DW - MARGIN, bar_y, 2.5, BLACK)
            d.small_button(HOT_C_CLEAR, MARGIN, bar_y + 12.0, 140.0, 50.0, "Clear")
            d.text_box(SANS, 10, rx, bar_y + 8.0, colw, 54.0, LEFT, GRAY,
                       f"{len(self.selected)} coin{'s' if len(self.selected) != 1 else ''}")
            d.text_box(BOLD, 15, rx, bar_y + 8.0, colw, 54.0, RIGHT, BLACK, f"{fmt_sats(pile_sum)} sat")
            d.button(HOT_C_SEND, MARGIN, DH - 106.0, bw, 76.0, f"Send {fmt_sats(pile_sum)} sat", 1)
        else:
            d.hline(MARGIN, DW - MARGIN, bar_y, 1.5, LIGHT)
            tip = self.status or "Tap Purse to add a coin · tap To pay to return it"
            d.text_box(SANS, 9.5, MARGIN, bar_y + 14.0, bw, 48.0, CENTRE, DARK if self.status else GRAY, tip)
            bw2 = (bw - 16.0) / 2.0
            d.button(0 if self.busy else HOT_C_TIDY, MARGIN, DH - 104.0, bw2, 72.0,
                     "Tidying…" if self.busy else "Tidy", 0)
            d.button(0 if self.busy else HOT_C_RESTOCK, MARGIN + bw2 + 16.0, DH - 104.0, bw2, 72.0,
                     "Restock small", 0)

    def tap(self, hot: int, e: Ev) -> None:
        denoms = self._denoms()[:14]
        if HOT_C_PURSE0 <= hot < HOT_C_PURSE0 + len(denoms):
            dv = denoms[hot - HOT_C_PURSE0]
            have, _ = self._counts_for(dv)
            if have > 0:
                self.selected.append(dv)
                self.app.redraw(RD_FAST)
        elif HOT_C_PILE0 <= hot < HOT_C_PILE0 + len(denoms):
            dv = denoms[hot - HOT_C_PILE0]
            if dv in self.selected:
                self.selected.remove(dv)
                self.app.redraw(RD_FAST)
        elif hot == HOT_C_MINT and len(self.mints) > 1:
            self.mint_idx = (self.mint_idx + 1) % len(self.mints)
            self.mint_url = str(self.mints[self.mint_idx].get("url", ""))
            save_selected_mint(self.app.data, self.mint_url)
            self.status = ""
            self._load()
        elif hot == HOT_C_CLEAR:
            self.selected = []
            self.app.redraw(RD_FAST)
        elif hot == HOT_C_SEND and self.selected:
            amt = sum(self.selected)

            def done(ok: bool, data: dict[str, Any]) -> None:
                if ok:
                    if data.get("action") == "taken_back":
                        self.app.toast(f"Reclaimed {fmt_sats(amt)} sat")
                    else:
                        self.app.toast(f"Paid {fmt_sats(amt)} sat")
                    self._load()
                elif not data.get("cancelled"):
                    self.status = str(data.get("error", "Payment failed"))
                    self.app.redraw(RD_FAST)

            self.app.secure("pay", {"mint": self.mint_url, "coins": list(self.selected), "amount": amt}, done)
        elif hot == HOT_C_TIDY and self.mint_url and not self.busy:
            self.busy = True
            self.status = "Tidying…"
            self.app.redraw(RD_FAST)

            def tidy_done(ok: bool, data: dict[str, Any]) -> None:
                self.busy = False
                self.status = format_tidy_status(data) if ok else str(data.get("error", "Tidy failed"))
                self._load()

            self.app.vault("tidy", {"mint": self.mint_url}, tidy_done)
        elif hot == HOT_C_RESTOCK and self.mint_url and not self.busy:
            self.busy = True
            self.status = "Restocking…"
            self.app.redraw(RD_FAST)

            def rs_done(ok: bool, data: dict[str, Any]) -> None:
                self.busy = False
                if ok:
                    nc = len(data.get("coins", []))
                    self.status = f"Restocked: {nc} coins ready for exact change"
                else:
                    self.status = str(data.get("error", "Restock failed"))
                self._load()

            self.app.vault("restock", {"mint": self.mint_url}, rs_done)


class HistoryScreen(kit.ListScreen):
    """Full scrollable history list."""
    name = "history"
    title = "History"

    txs: list[dict[str, Any]]

    def __init__(self, app: slate.App, txs: list[dict[str, Any]] | None = None) -> None:
        super().__init__(app)
        self.txs = list(txs) if txs else []

    def enter(self) -> None:
        kit.ListScreen.enter(self)
        self.app.vault("history", {"limit": 60}, self._got)

    def resume(self) -> None:
        self.app.vault("history", {"limit": 60}, self._got)

    def _got(self, ok: bool, data: dict[str, Any]) -> None:
        if ok:
            self.txs = list(data.get("history", []))
        self.app.redraw(RD_FAST)

    def items(self) -> list[dict[str, Any]]:
        return self.txs

    def row_h(self, item: dict[str, Any]) -> float:
        return 84.0

    def draw_row(self, d: Draw, item: dict[str, Any], y: float, h: float) -> None:
        head, sub = tx_summary(item)
        d.text_box(SEMI, 13, MARGIN, y + 12, 260, 34, LEFT, BLACK, head)
        d.text_box(SANS, 9.5, MARGIN, y + 46, DW - 2 * MARGIN, 26, LEFT, DARK, sub)
        d.text_box(SANS, 9, DW - MARGIN - 260, y + 14, 260, 28, RIGHT, GRAY, short_mint(str(item.get("mint", ""))))
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, LIGHT)

    def on_row(self, item: dict[str, Any]) -> None:
        self.app.push(TxDetailScreen, item)


class TxDetailScreen(kit.KitScreen):
    """Full transaction detail: timestamp with year & seconds, state prose, all metadata rows, drawn coins."""
    name = "tx_detail"

    tx: dict[str, Any]
    status: str = ""

    def __init__(self, app: slate.App, tx: dict[str, Any]) -> None:
        super().__init__(app)
        self.tx = dict(tx)
        self.status = ""

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        out = self.tx.get("dir") == "out"
        st = str(self.tx.get("state", "done"))
        how = str(self.tx.get("how", "ecash"))
        back = st == "back"
        mint = str(self.tx.get("mint", ""))
        bw = DW - 2 * MARGIN
        d.header("Sent" if out else "Received")
        y = HEADER_H + 14

        head, _ = tx_summary(self.tx)
        d.text_box(BOLD, 30, MARGIN, y, bw, 66, CENTRE, GRAY if back else BLACK, head)
        y += 78
        if is_test_mint(mint):
            draw_test_mint_banner(d, MARGIN, y, bw, 36)
            y += 46

        explain = {
            "out": "Not yet redeemed: the recipient has the QR. Until redeemed at the mint, you can show the QR again or take the coins back.",
            "redeemed": "Redeemed: their wallet cashed these coins at the mint.",
            "back": "Taken back before anyone redeemed it: the coins are back in your purse.",
            "unclaimed": "Yours already: verified offline and locked to this vault. Claimed at the mint automatically when online.",
        }.get(st, "Paid by Lightning: the mint issued these coins to your purse." if how == "lightning" else "Claimed at the mint: the coins are in your purse.")
        y = d.text_wrap(SANS, 9.5, MARGIN, y, bw, 3, 0, LEFT, DARK, explain) + 10
        d.hline(MARGIN, DW - MARGIN, y, 2, BLACK)
        y += 6

        rows: list[tuple[str, str, int]] = []
        rows.append(("When", fmt_time_full(int(self.tx.get("t", 0))), SANS))
        if how == "lightning":
            meth = str(self.tx.get("method", ""))
            rows.append(("How", f"Lightning ({meth})" if meth else "Lightning", SANS))
        else:
            rows.append(("How", "Ecash (Cashu)", SANS))
        if not out:
            fee = int(self.tx.get("fee", 0) or 0)
            rows.append(("Mint's fee", f"{fmt_sats(fee)} sat" + (" (to claim)" if st == "unclaimed" else ""), SANS))
        rows.append(("Mint", ("TEST · " if is_test_mint(mint) else "") + short_mint(mint), SANS))
        ks = self.tx.get("keysets")
        if isinstance(ks, list) and ks:
            ks_txt = short_hex(str(ks[0])) + (f" +{len(ks) - 1}" if len(ks) > 1 else "")
            rows.append(("Keyset", ks_txt, MONO))
        if self.tx.get("quote"):
            rows.append(("Quote", short_hex(str(self.tx["quote"])), MONO))
        if self.tx.get("invoice"):
            rows.append(("Invoice", short_hex(str(self.tx["invoice"])), MONO))
        if self.tx.get("memo"):
            rows.append(("Memo", str(self.tx["memo"]), SANS))
        if self.tx.get("chars"):
            rows.append(("Token", f"{int(self.tx['chars'])} characters", SANS))
        if self.tx.get("id"):
            rows.append(("ID", short_hex(str(self.tx["id"])), MONO))

        for k, v, fnt in rows:
            if y > DH - (250 if st == "out" else 170):
                break
            d.text_box(SANS, 9.5, MARGIN, y, 140, 38, LEFT, DARK, k)
            d.text_box(fnt, 9.0 if fnt == MONO else 9.5, MARGIN + 144, y, bw - 144, 38, RIGHT, BLACK, v)
            d.hline(MARGIN, DW - MARGIN, y + 38, 1, LIGHT)
            y += 40

        # Drawn coins grid
        coins = [int(c) for c in self.tx.get("coins", []) if int(c) > 0]
        ncoins = int(self.tx.get("ncoins", len(coins)) or len(coins))
        coin_hdr = f"{ncoins} coin{'s' if ncoins != 1 else ''}" if ncoins else "Coins: not known"
        if coins:
            coin_hdr += " (given)" if out else " (received)"
        d.text_box(SANS, 9.5, MARGIN, y + 6, bw, 30, LEFT, DARK, coin_hdr)
        y += 40
        max_y = DH - (196 if st == "out" else 34)
        if coins and y + 42 <= max_y:
            diam = 62.0 if len(coins) <= 8 else 48.0 if len(coins) <= 14 else 40.0
            step = diam + 10.0
            per = max(1, int((bw + 10.0) // step))
            for idx, val in enumerate(coins):
                r, c = divmod(idx, per)
                cy = y + diam / 2.0 + r * step
                if cy + diam / 2.0 > max_y:
                    break
                draw_coin(d, MARGIN + diam / 2.0 + c * step, cy, diam, val, filled=back)

        if self.status:
            d.text_wrap(SANS, 9.5, MARGIN, DH - 224, bw, 2, 0, LEFT, BLACK, self.status)

        if st == "out" and self.tx.get("id"):
            d.button(HOT_TX_QR, MARGIN, DH - 182, bw, 68, "Show Send QR Again", 1)
            d.button(HOT_TX_BACK, MARGIN, DH - 100, bw, 68, "Take Back Unclaimed Coins", 0)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_TX_QR:
            def after_qr(ok: bool, data: dict[str, Any]) -> None:
                if ok and data.get("action") == "taken_back":
                    self.app.toast(f"Reclaimed {fmt_sats(int(data.get('amount', 0)))} sat")
                    self.app.pop()

            self.app.secure(
                "pending_qr",
                {"mint": str(self.tx.get("mint", "")), "id": str(self.tx.get("id", "")), "amount": int(self.tx.get("amount", 0))},
                after_qr,
            )
        elif hot == HOT_TX_BACK:
            kit.Confirm.ask(
                self.app,
                e,
                "Take back coins?",
                "Swap these outgoing coins back into your wallet (invalidates the old QR if unclaimed).",
                self._do_takeback,
                yes="Take back",
            )

    def _do_takeback(self) -> None:
        def done(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                got = int(data.get("back", data.get("reclaimed", 0)))
                self.app.toast(f"Reclaimed {fmt_sats(got)} sat")
                self.app.pop()
            else:
                self.status = str(data.get("error", "Could not reclaim"))
                self.app.redraw(RD_FAST)

        self.app.vault("takeback", {"mint": str(self.tx.get("mint", "")), "id": str(self.tx.get("id", ""))}, done)


class VaultSettingsScreen(kit.KitScreen):
    """Advisory pocket-money cap, paper backup, passphrase change, NUT-13 restore, lock, and wipe."""
    name = "vault_settings"

    advisory_cap: int = 50000
    backup_verified: bool = False
    status: str = ""

    def __init__(self, app: slate.App, advisory_cap: int = 50000, backup_verified: bool = False) -> None:
        super().__init__(app)
        self.advisory_cap = advisory_cap
        self.backup_verified = backup_verified
        self.status = ""

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Vault Settings")
        y = HEADER_H + 22

        d.text_box(SEMI, 10.5, MARGIN, y, DW - 2 * MARGIN, 30, LEFT, GRAY, "ADVISORY POCKET-MONEY CAP")
        y += 34
        d.text_wrap(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
                    "Shows a reminder when your Cashu balance exceeds this cap (never blocks receiving).")
        y += 52
        pw = (DW - 2 * MARGIN - 32) / 5
        for i, cap in enumerate(CAP_PRESETS):
            lbl = "Off" if cap == 0 else f"{cap // 1000}k"
            d.small_button(HOT_VS_CAP0 + i, MARGIN + i * (pw + 8), y, pw, 50, lbl, self.advisory_cap == cap)
        y += 74

        d.hline(MARGIN, DW - MARGIN, y, 1, LIGHT)
        y += 22
        b_lbl = "Wallet Seed Backup (Verified ✓)" if self.backup_verified else "Backup Wallet Seed Words (Required)"
        d.button(HOT_VS_BACKUP, MARGIN, y, DW - 2 * MARGIN, 70, b_lbl, 0 if self.backup_verified else 1)
        d.button(HOT_VS_PASS, MARGIN, y + 86, DW - 2 * MARGIN, 70, "Change Passphrase", 0)
        d.button(HOT_VS_RESTORE, MARGIN, y + 172, DW - 2 * MARGIN, 70, "Restore Coins From Mints (NUT-13)", 0)
        d.button(HOT_VS_LOCK, MARGIN, y + 258, DW - 2 * MARGIN, 70, "Lock Vault Now", 0)

        if self.status:
            d.text_wrap(SANS, 10, MARGIN, y + 344, DW - 2 * MARGIN, 2, 0, LEFT, DARK, self.status)

        d.text_box(SANS, 9.5, MARGIN, DH - 86, DW - 2 * MARGIN - kit.TRASH_W - 20, 48, LEFT, GRAY,
                   "Wipe encrypted vault from this Kindle")
        kit.trash_button(d, HOT_VS_WIPE, DW - MARGIN - kit.TRASH_W, DH - 94)

    def tap(self, hot: int, e: Ev) -> None:
        if HOT_VS_CAP0 <= hot < HOT_VS_CAP0 + len(CAP_PRESETS):
            cap = CAP_PRESETS[hot - HOT_VS_CAP0]

            def set_done(ok: bool, data: dict[str, Any]) -> None:
                if ok:
                    self.advisory_cap = cap
                    self.app.toast("Cap updated")
                self.app.redraw(RD_FAST)

            self.app.vault("set_advisory_cap", {"cap_sats": cap}, set_done)
        elif hot == HOT_VS_BACKUP:
            def bk_done(ok: bool, data: dict[str, Any]) -> None:
                if ok:
                    self.backup_verified = True
                    self.app.toast("Backup verified")
                    self.app.redraw(RD_FAST)

            self.app.secure("backup_words", {}, bk_done)
        elif hot == HOT_VS_PASS:
            self.app.secure("change_passphrase", {}, lambda ok, _: self.app.toast("Passphrase changed") if ok else None)
        elif hot == HOT_VS_RESTORE:
            def r_done(ok: bool, data: dict[str, Any]) -> None:
                if ok:
                    self.status = f"Restored {fmt_sats(int(data.get('restored', 0)))} sat"
                elif not data.get("cancelled"):
                    self.status = str(data.get("error", "Restore failed"))
                self.app.redraw(RD_FAST)

            self.app.secure("restore_mints", {}, r_done)
        elif hot == HOT_VS_LOCK:
            self.app.vault("lock", {}, lambda ok, _: self.app.pop())
        elif hot == HOT_VS_WIPE:
            kit.Confirm.ask(
                self.app,
                e,
                "Wipe Cashu vault?",
                "Erases the encrypted vault from this Kindle. Opens a second trusted confirmation.",
                lambda: self.app.secure("wipe", {}, lambda ok, _: self.app.pop() if ok else None),
                yes="Continue",
            )


class CashuApp(kit.App):
    id = "cashu"
    home = HomeScreen
    need_tidy: bool = False
    last_tidy_at: float = 0.0
    links = {
        "send": SendScreen,
        "coins": CoinsScreen,
        "history": HistoryScreen,
        "settings": VaultSettingsScreen,
    }


def goto_receive(a: CashuApp, *args: Any) -> None:
    from receive import ReceiveScreen
    a.push(ReceiveScreen, *args)


def goto_mints(a: CashuApp, *args: Any) -> None:
    from mints import MintsScreen
    a.push(MintsScreen, *args)


def goto_seeds(a: CashuApp, *args: Any) -> None:
    from seeds_ui import SeedsScreen
    a.push(SeedsScreen, *args)


app = CashuApp()
if __name__ == "__main__":
    app.run()
