"""Shared formatting and exact-change helpers for the Cashu core app."""
import time
from typing import Any


def fmt_sats(n: int) -> str:
    """Format an integer satoshi amount with thousands separators."""
    return f"{int(n):,}"


def short_mint(url: str) -> str:
    """Short human-friendly hostname from a mint URL."""
    s = (url or "").strip()
    for p in ("https://", "http://"):
        if s.startswith(p):
            s = s[len(p):]
    return s.split("/", 1)[0] or url


def fmt_time(ts: int) -> str:
    """Format a unix timestamp concisely for history rows."""
    if not ts:
        return ""
    try:
        return time.strftime("%b %d · %H:%M", time.localtime(int(ts)))
    except (OSError, ValueError, OverflowError):
        return ""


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
