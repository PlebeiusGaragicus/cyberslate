"""
Cashu & Seeds — CyberSlate core app.

All cryptographic keys, passphrase KDF, blind signing, and seed derivation live in the isolated
`rossini-vault` process. All sensitive user input and bearer QR screens live in `.secure` C screens
(`vault_ui.c`). This Python app renders the everyday UI and calls `app.vault(...)` / `app.secure(...)`.
"""
from typing import Any

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN,
    MONO, PALE, RD_FAST, RD_FULL, RIGHT, SANS, SEMI, WHITE, Draw, Ev,
)
from helpers import fmt_sats, group_coins, nearest_over, pick_coins, short_mint, tx_summary
from mints import MintsScreen
from receive import ReceiveScreen
from seeds_ui import SeedsScreen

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
HOT_C_CHIP0 = 80
HOT_C_SEND = 120
HOT_C_CLEAR = 121
HOT_C_TIDY = 122
HOT_C_RESTOCK = 123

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

    def enter(self) -> None:
        self._refresh()

    def resume(self) -> None:
        self._refresh()

    def _cur_mint(self) -> dict[str, Any] | None:
        if not self.mints:
            return None
        return self.mints[self.mint_idx % len(self.mints)]

    def _refresh(self) -> None:
        def got_status(ok: bool, data: dict[str, Any]) -> None:
            self.loaded = True
            if not ok:
                self.status_msg = str(data.get("error", "Vault unavailable"))
                self.app.redraw(RD_FAST)
                return
            self.status_msg = ""
            self.initialized = bool(data.get("initialized", False))
            self.locked = bool(data.get("locked", True))
            self.inbox_count = int(data.get("inbox_count", 0))
            self.inbox_sats = int(data.get("inbox_sats", 0))
            if self.initialized and not self.locked:
                self._load_unlocked()
            else:
                self.balance = 0
                self.history = []
                self.app.redraw(RD_FAST)

        self.app.vault("status", {}, got_status)

    def _load_unlocked(self) -> None:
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
            self.app.redraw(RD_FAST)

        def got_hist(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.history = list(data.get("history", []))
            self.app.redraw(RD_FAST)

        self.app.vault("summary", {}, got_sum)
        self.app.vault("history", {"limit": 12}, got_hist)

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
        bal = int(cm.get("balance", self.balance)) if cm else self.balance
        card_h = 186.0 if self.over_cap else 148.0
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, card_h, 16, 2, BLACK)
        d.text_box(BOLD, 34, MARGIN + 24, y + 16, DW - 2 * MARGIN - 48, 66, LEFT, BLACK, f"{fmt_sats(bal)} sat")
        sub_parts: list[str] = []
        if cm:
            sub_parts.append(str(cm.get("name") or short_mint(str(cm.get("url", "")))))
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
            self.app.secure("init", {}, lambda ok, _: self._refresh() if ok else None)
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
            self.app.push(ReceiveScreen, cur_url, self.locked)
        elif hot == HOT_SEND:
            self.app.push(SendScreen, self.mints, self.mint_idx)
        elif hot == HOT_COINS:
            self.app.push(CoinsScreen, cur_url)
        elif hot == HOT_MINTS:
            self.app.push(MintsScreen)
        elif hot == HOT_SEEDS:
            self.app.push(SeedsScreen)
        elif hot == HOT_ALL_HIST:
            self.app.push(HistoryScreen, self.history)
        elif hot == HOT_MINT_SWITCH and self.mints:
            self.mint_idx = (self.mint_idx + 1) % len(self.mints)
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
    """View coin denominations, build a manual pile to send offline, or Tidy/Restock."""
    name = "coins"

    mint_url: str = ""
    coins: list[int]
    selected: list[int]
    balance: int = 0
    status: str = ""

    def __init__(self, app: slate.App, mint_url: str = "") -> None:
        super().__init__(app)
        self.mint_url = mint_url
        self.coins = []
        self.selected = []
        self.balance = 0
        self.status = ""

    def enter(self) -> None:
        self._load()

    def _load(self) -> None:
        if not self.mint_url:
            def got_s(ok: bool, data: dict[str, Any]) -> None:
                if ok and data.get("mints"):
                    self.mint_url = str(data["mints"][0]["url"])
                    self._load()
                else:
                    self.app.redraw(RD_FAST)

            self.app.vault("summary", {}, got_s)
            return

        def got(ok: bool, data: dict[str, Any]) -> None:
            if ok:
                self.coins = [int(c) for c in data.get("coins", [])]
                self.balance = int(data.get("balance", sum(self.coins)))
                self.selected = []
            else:
                self.status = str(data.get("error", ""))
            self.app.redraw(RD_FAST)

        self.app.vault("coins", {"mint": self.mint_url}, got)

    def _remaining_groups(self) -> list[tuple[int, int]]:
        rem = list(self.coins)
        for c in self.selected:
            if c in rem:
                rem.remove(c)
        return group_coins(rem)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Coins")
        y = HEADER_H + 18
        d.text_box(SEMI, 11, MARGIN, y, DW - 2 * MARGIN, 34, LEFT, DARK,
                   f"{short_mint(self.mint_url)} · {fmt_sats(self.balance)} sat ({len(self.coins)} coins)")
        y += 44

        # Coin pile summary bar
        pile = sum(self.selected)
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, 76, 14, 2, BLACK if pile else LIGHT)
        if pile > 0:
            d.text_box(BOLD, 16, MARGIN + 18, y + 18, 360, 40, LEFT, BLACK,
                       f"Pile: {fmt_sats(pile)} sat ({len(self.selected)})")
            d.small_button(HOT_C_CLEAR, DW - MARGIN - 250, y + 14, 96, 48, "Clear")
            d.small_button(HOT_C_SEND, DW - MARGIN - 144, y + 14, 130, 48, "Send pile", 1)
        else:
            d.text_box(SANS, 10.5, MARGIN + 18, y + 20, DW - 2 * MARGIN - 36, 36, LEFT, GRAY,
                       "Tap coins below to build an exact offline pile")
        y += 96

        # Denomination chips grid (3 columns)
        groups = self._remaining_groups()
        if not groups:
            d.text_box(SANS, 11, MARGIN, y + 80, DW - 2 * MARGIN, 44, CENTRE, GRAY, "No coins remaining")
        else:
            cw = (DW - 2 * MARGIN - 24) / 3
            ch = 72.0
            for i, (denom, count) in enumerate(groups[:18]):
                r, c = divmod(i, 3)
                cx = MARGIN + c * (cw + 12)
                cy = y + r * (ch + 12)
                if cy + ch > DH - 140:
                    break
                d.small_button(HOT_C_CHIP0 + i, cx, cy, cw, ch, f"{fmt_sats(denom)} ×{count}")

        if self.status:
            d.text_box(SANS, 9.5, MARGIN, DH - 140, DW - 2 * MARGIN, 30, CENTRE, DARK, self.status)
        bw = (DW - 2 * MARGIN - 16) / 2
        d.button(HOT_C_TIDY, MARGIN, DH - 98, bw, 68, "Tidy", 0)
        d.button(HOT_C_RESTOCK, MARGIN + bw + 16, DH - 98, bw, 68, "Restock small", 0)

    def tap(self, hot: int, e: Ev) -> None:
        groups = self._remaining_groups()
        if HOT_C_CHIP0 <= hot < HOT_C_CHIP0 + len(groups):
            denom = groups[hot - HOT_C_CHIP0][0]
            self.selected.append(denom)
            self.app.redraw(RD_FAST)
        elif hot == HOT_C_CLEAR:
            self.selected = []
            self.app.redraw(RD_FAST)
        elif hot == HOT_C_SEND and self.selected:
            amt = sum(self.selected)

            def done(ok: bool, data: dict[str, Any]) -> None:
                if ok:
                    self.app.toast(f"Paid {fmt_sats(amt)} sat")
                    self._load()
                elif not data.get("cancelled"):
                    self.status = str(data.get("error", "Payment failed"))
                    self.app.redraw(RD_FAST)

            self.app.secure("pay", {"mint": self.mint_url, "coins": list(self.selected), "amount": amt}, done)
        elif hot == HOT_C_TIDY and self.mint_url:
            self.status = "Tidying…"
            self.app.redraw(RD_FAST)
            self.app.vault("tidy", {"mint": self.mint_url}, lambda ok, d: (setattr(self, "status", "Tidied" if ok else str(d.get("error", "Failed"))), self._load()))
        elif hot == HOT_C_RESTOCK and self.mint_url:
            self.status = "Restocking…"
            self.app.redraw(RD_FAST)
            self.app.vault("restock", {"mint": self.mint_url}, lambda ok, d: (setattr(self, "status", "Restocked" if ok else str(d.get("error", "Failed"))), self._load()))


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
    """Details of one transaction; outgoing pending tokens can show QR again or be reclaimed."""
    name = "tx_detail"

    tx: dict[str, Any]
    status: str = ""

    def __init__(self, app: slate.App, tx: dict[str, Any]) -> None:
        super().__init__(app)
        self.tx = dict(tx)
        self.status = ""

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Transaction")
        y = HEADER_H + 28
        head, sub = tx_summary(self.tx)
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, 150, 16, 2, BLACK)
        d.text_box(BOLD, 28, MARGIN + 24, y + 22, DW - 2 * MARGIN - 48, 60, CENTRE, BLACK, head)
        d.text_box(SANS, 11, MARGIN + 24, y + 92, DW - 2 * MARGIN - 48, 36, CENTRE, DARK, sub)
        y += 176

        rows = [
            ("Mint", str(self.tx.get("mint", ""))),
            ("State", str(self.tx.get("state", ""))),
            ("Method", str(self.tx.get("how", "ecash"))),
            ("Coins", ", ".join(str(c) for c in self.tx.get("coins", [])) or str(self.tx.get("ncoins", "—"))),
        ]
        if self.tx.get("fee"):
            rows.append(("Fee", f"{self.tx['fee']} sat"))
        for k, v in rows:
            d.text_box(SEMI, 10, MARGIN, y, 130, 36, LEFT, GRAY, k)
            d.text_box(SANS, 10, MARGIN + 136, y, DW - 2 * MARGIN - 136, 36, LEFT, BLACK, v)
            d.hline(MARGIN, DW - MARGIN, y + 42, 1, LIGHT)
            y += 50

        if self.status:
            d.text_wrap(SANS, 10, MARGIN, y + 12, DW - 2 * MARGIN, 2, 0, LEFT, DARK, self.status)

        if self.tx.get("state") == "out" and self.tx.get("id"):
            d.button(HOT_TX_QR, MARGIN, DH - 190, DW - 2 * MARGIN, 70, "Show Send QR Again", 1)
            d.button(HOT_TX_BACK, MARGIN, DH - 104, DW - 2 * MARGIN, 70, "Take Back Unclaimed Coins", 0)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_TX_QR:
            self.app.secure("pending_qr", {"mint": str(self.tx.get("mint", "")), "id": str(self.tx.get("id", "")),
                                           "amount": int(self.tx.get("amount", 0))})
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
    links = {
        "send": SendScreen,
        "receive": ReceiveScreen,
        "coins": CoinsScreen,
        "mints": MintsScreen,
        "seeds": SeedsScreen,
        "history": HistoryScreen,
        "settings": VaultSettingsScreen,
    }


app = CashuApp()
if __name__ == "__main__":
    app.run()
