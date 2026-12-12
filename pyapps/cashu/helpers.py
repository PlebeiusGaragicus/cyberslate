"""Shared formatting, coin rendering, exact-change, and persisted UI state helpers for the Cashu core app."""
import json
import os
import time
from typing import Any

from slate import BLACK, BOLD, CENTRE, DARK, GRAY, LEFT, SANS, SEMI, WHITE, Draw


def fmt_sats(n: int) -> str:
    """Format an integer satoshi amount with thousands separators."""
    return f"{int(n):,}"


def fmt_fee_ppk(ppk: int) -> str:
    """Human-readable Cashu swap fee alongside raw ppk."""
    p = int(ppk)
    if p <= 0:
        return "none (0 ppk)"
    sats = p / 1000.0
    return f"{sats:g} sat/coin rounded up ({p} ppk)"


def load_selected_mint(data_dir: str) -> str:
    """Return last-selected mint URL from app.data/state.json (or empty string)."""
    if not data_dir:
        return ""
    try:
        with open(os.path.join(data_dir, "state.json"), "r", encoding="utf-8") as f:
            st = json.load(f)
        return str(st.get("mint", "")) if isinstance(st, dict) else ""
    except (OSError, ValueError):
        return ""


def save_selected_mint(data_dir: str, url: str) -> None:
    """Persist selected mint URL atomically to app.data/state.json."""
    if not data_dir or not url:
        return
    try:
        os.makedirs(data_dir, exist_ok=True)
        dst = os.path.join(data_dir, "state.json")
        tmp = dst + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump({"mint": url}, f)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, dst)
    except OSError:
        pass


def short_mint(url: str) -> str:
    """Short human-friendly hostname from a mint URL."""
    s = (url or "").strip()
    for p in ("https://", "http://"):
        if s.startswith(p):
            s = s[len(p):]
    return s.split("/", 1)[0] or url


def is_test_mint(url: str, name: str = "") -> bool:
    """Return True when a mint URL or name indicates a test/play-money mint."""
    host = short_mint(url).lower()
    nm = (name or "").lower()
    return (
        "testnut" in host
        or "testnet" in host
        or "test." in host
        or host.startswith("127.0.0.1")
        or host.startswith("localhost")
        or "fake bitcoin" in nm
        or "test mint" in nm
        or "testnut" in nm
    )


def short_hex(h: str) -> str:
    """Abbreviate a long hex/bech32 string to head…tail for metadata rows."""
    s = (h or "").strip()
    if len(s) <= 22:
        return s
    return f"{s[:12]}…{s[-8:]}"


def fmt_time(ts: int) -> str:
    """Format a unix timestamp concisely for history rows."""
    if not ts:
        return ""
    try:
        return time.strftime("%b %d · %H:%M", time.localtime(int(ts)))
    except (OSError, ValueError, OverflowError):
        return ""


def fmt_time_full(ts: int) -> str:
    """Format a unix timestamp with weekday, year, and seconds for Tx Detail."""
    if not ts:
        return "—"
    try:
        lt = time.localtime(int(ts))
        day = time.strftime("%a %d %b %Y", lt)
        hm = time.strftime("%I:%M:%S %p", lt)
        if hm.startswith("0"):
            hm = hm[1:]
        return f"{day}, {hm}"
    except (OSError, ValueError, OverflowError):
        return "—"


def format_tidy_status(data: dict[str, Any]) -> str:
    """Human-readable summary of a `tidy` result with concrete counts."""
    parts: list[str] = []
    claimed = int(data.get("claimed", 0) or 0)
    redeemed = int(data.get("redeemed", 0) or 0)
    restocked = bool(data.get("restocked", False))
    if claimed > 0:
        parts.append(f"Claimed {fmt_sats(claimed)} sat")
    if redeemed > 0:
        parts.append(f"{fmt_sats(redeemed)} sat redeemed")
    if restocked:
        parts.append("Restocked small change")
    if not parts:
        return "Up to date"
    return " · ".join(parts)


COIN_D = 68.0


def draw_coin(d: Draw, cx: float, cy: float, diam: float, val: int, filled: bool = False) -> None:
    """Draw one tactile rimmed e-ink coin (filled=True for solid black 'To pay' coins, val=0 for coins behind)."""
    k = diam / 74.0
    d.disc(cx, cy, diam / 2.0, BLACK)
    if not filled:
        d.disc(cx, cy, diam / 2.0 - 3.0 * k, WHITE)
        d.disc(cx, cy, diam / 2.0 - 8.0 * k, BLACK)
        d.disc(cx, cy, diam / 2.0 - 9.5 * k, WHITE)
    if val > 0:
        lbl = str(val)
        n = len(lbl)
        base_pt = 14.0 if n == 1 else 11.5 if n == 2 else 8.6 if n == 3 else 7.0 if n == 4 else 6.0
        pt = (0.35 + 0.65 * k) * base_pt
        d.text_box(BOLD, pt, cx - diam / 2.0, cy - diam / 2.0, diam, diam, CENTRE, WHITE if filled else BLACK, lbl)


def draw_coin_stack(
    d: Draw, x: float, cy: float, w: float, diam: float, val: int, count: int, filled: bool = False
) -> None:
    """Draw N coins of `val` as an overlapping side-view stack, front coin at X, others peeking right."""
    if count <= 0:
        return
    step = (w - diam - 58.0) / (count - 1) if count > 1 else 0.0
    step = max(3.0, min(13.0, step))
    for i in range(count - 1, -1, -1):
        cx = x + diam / 2.0 + i * step
        d.disc(cx, cy, diam / 2.0 + 2.5, WHITE)
        draw_coin(d, cx, cy, diam, 0 if i else val, filled)
    d.text_box(SEMI, 10, x + diam + (count - 1) * step + 8.0, cy - 20.0, 56.0, 40.0, LEFT, GRAY, f"×{count}")


def draw_test_mint_banner(d: Draw, x: float, y: float, w: float, h: float = 42.0) -> None:
    """High-contrast black banner warning that the mint uses play money / test sats."""
    d.round_rect(x, y, w, h, 10, BLACK)
    d.text_box(SEMI, 10, x + 12, y, w - 24, h, CENTRE, WHITE, "TEST MINT · play money, not real sat")


def draw_test_mint_pill(d: Draw, x: float, y: float, w: float = 140.0, h: float = 32.0) -> None:
    """Compact high-contrast black pill for TEST MINT."""
    d.round_rect(x, y, w, h, 8, BLACK)
    d.text_box(BOLD, 7.5, x + 4, y, w - 8, h, CENTRE, WHITE, "TEST MINT")


def pick_coins(have: list[int], target: int) -> list[int] | None:
    """Exact subset-sum coin picker (mirrors vault/src/wallet.rs::pick_coins) for instant Send UI feedback."""
    if target <= 0:
        return None
    avail = sorted((int(c) for c in have if int(c) > 0), reverse=True)
    if sum(avail) < target:
        return None
    # Greedy first (fast path for power-of-two Cashu coins)
    rem = target
    chosen: list[int] = []
    for c in avail:
        if c <= rem:
            chosen.append(c)
            rem -= c
            if rem == 0:
                return chosen
    # Bounded DP fallback (up to 64 coins)
    coins = avail[:64]
    dp: dict[int, list[int]] = {0: []}
    for c in coins:
        nxt = dict(dp)
        for s, seq in dp.items():
            ns = s + c
            if ns <= target and (ns not in nxt or len(seq) + 1 < len(nxt[ns])):
                nxt[ns] = seq + [c]
        dp = nxt
        if target in dp:
            return dp[target]
    return dp.get(target)


def group_coins(coins: list[int]) -> list[tuple[int, int]]:
    """Return sorted [(denomination, count), ...] descending."""
    counts: dict[int, int] = {}
    for c in coins:
        v = int(c)
        if v > 0:
            counts[v] = counts.get(v, 0) + 1
    return sorted(counts.items(), key=lambda kv: kv[0], reverse=True)


def nearest_over(have: list[int], target: int) -> int | None:
    """Smallest exact sum > target achievable with coins in `have` (fast O(denominations) for power-of-2 Cashu coins)."""
    groups = group_coins(have)
    if not groups:
        return None
    total = sum(d * cnt for d, cnt in groups)
    if target <= 0:
        return groups[-1][0]
    if total <= target:
        return None
    # Suffix sums from each group index onward
    suffix = [0] * (len(groups) + 1)
    for i in range(len(groups) - 1, -1, -1):
        suffix[i] = suffix[i + 1] + groups[i][0] * groups[i][1]
    want = target + 1
    best: int | None = None
    cur = 0
    for i, (d, cnt) in enumerate(groups):
        need = want - cur
        if need <= 0:
            best = cur if best is None or cur < best else best
            break
        k = min(cnt, need // d)
        if k < cnt:
            cand = cur + (k + 1) * d
            if best is None or cand < best:
                best = cand
        if cur + k * d >= want:
            cand = cur + k * d
            if best is None or cand < best:
                best = cand
            break
        if cur + k * d + suffix[i + 1] >= want:
            cur += k * d
        else:
            break
    return best


def tx_summary(tx: dict[str, Any]) -> tuple[str, str]:
    """Return (primary_label, subtitle) for a history entry."""
    amt = int(tx.get("amount", 0))
    d = tx.get("dir", "in")
    how = tx.get("how", "ecash")
    st = tx.get("state", "done")
    sign = "+" if d == "in" else "−"
    head = f"{sign}{fmt_sats(amt)} sat"
    state_label = {
        "unclaimed": "Unclaimed in inbox",
        "out": "Pending pickup",
        "redeemed": "Redeemed",
        "back": "Reclaimed",
        "done": "Lightning" if how == "lightning" else "Received" if d == "in" else "Sent",
    }.get(st, st)
    when = fmt_time(int(tx.get("t", 0)))
    sub = f"{state_label} · {when}" if when else state_label
    return head, sub
