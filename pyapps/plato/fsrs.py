"""
fsrs.py — Deterministic FSRS spaced-repetition scheduler & review deck for the Academy (2026-12-09).

Keeps all forgetting-curve math in deterministic Python code (never in an LLM prompt; see
docs/research-ai-tutor-pedagogy.md). Implements core FSRS-4.5 / FSRS-5 scheduling (stability, difficulty,
retrievability, reps, lapses, due epoch) with zero third-party dependencies so it runs identically on the Kindle's
CPython 3.14 and on the Mac.

Ratings: 1 = Again, 2 = Hard, 3 = Good, 4 = Easy.
"""
import json
import math
import os
import time
from typing import TypedDict

DAY = 86400.0
REQUEST_RETENTION = 0.90
FACTOR = 19.0 / 81.0
DECAY = -0.5

# Standard FSRS-4.5 default parameters (open-spaced-repetition)
W = (
    0.40255, 1.18385, 3.173, 15.69105,     # initial stability S0 for Again, Hard, Good, Easy (days)
    7.1949, 0.5345, 1.4604, 0.0046,        # initial difficulty & mean reversion
    1.54575, 0.1192, 1.01925,              # recall stability growth
    1.9395, 0.11, 0.29605, 2.2698,         # lapse stability
    0.2315, 2.9898,                        # hard penalty, easy bonus
)


class Card(TypedDict, total=False):
    id: str
    art_id: str
    art_title: str
    part_id: str
    objective: str
    prompt: str
    answer: str
    stability: float
    difficulty: float
    reps: int
    lapses: int
    last_review: float
    due: float
    state: str        # "new" | "review" | "relearning"
    misconception: str


def retrievability(stability: float, elapsed_days: float) -> float:
    if stability <= 0 or elapsed_days <= 0: return 1.0
    return (1.0 + FACTOR * elapsed_days / stability) ** DECAY


def next_interval(stability: float, retention: float = REQUEST_RETENTION) -> float:
    iv = stability / FACTOR * (retention ** (1.0 / DECAY) - 1.0)
    return max(1.0, min(3650.0, round(iv)))


def schedule(card: Card, rating: int, now: "float | None" = None) -> "tuple[Card, float]":
    """Apply FSRS rating (1=Again, 2=Hard, 3=Good, 4=Easy) to CARD at timestamp NOW.
    Returns (updated_card_copy, interval_days)."""
    t = time.time() if now is None else float(now)
    r = max(1, min(4, int(rating)))
    c: Card = dict(card)  # type: ignore[assignment]
    reps = int(c.get("reps", 0))
    lapses = int(c.get("lapses", 0))

    if reps == 0 or c.get("state", "new") == "new":
        s = W[r - 1]
        d = W[4] - math.exp(W[5] * (r - 1)) + 1.0
        d = max(1.0, min(10.0, d))
        if r == 1:
            iv = 10.0 / 1440.0   # 10 minutes
            c["state"] = "relearning"
            lapses += 1
        else:
            iv = next_interval(s)
            c["state"] = "review"
    else:
        prev_s = max(0.1, float(c.get("stability", 1.0)))
        prev_d = max(1.0, min(10.0, float(c.get("difficulty", 5.0))))
        elapsed = max(0.0, (t - float(c.get("last_review", t))) / DAY)
        ret = retrievability(prev_s, elapsed)
        d0_good = W[4] - math.exp(W[5] * 2) + 1.0
        d = prev_d - W[6] * (r - 3)
        d = W[7] * d0_good + (1.0 - W[7]) * d
        d = max(1.0, min(10.0, d))

        if r == 1:
            s = W[11] * (d ** -W[12]) * ((prev_s + 1.0) ** W[13] - 1.0) * math.exp(W[14] * (1.0 - ret))
            s = max(0.1, min(prev_s, s))
            iv = 10.0 / 1440.0
            c["state"] = "relearning"
            lapses += 1
        else:
            hard_pen = W[15] if r == 2 else 1.0
            easy_bon = W[16] if r == 4 else 1.0
            s = prev_s * (
                1.0 + math.exp(W[8]) * (11.0 - d) * (prev_s ** -W[9]) * (math.exp(W[10] * (1.0 - ret)) - 1.0)
                * hard_pen * easy_bon
            )
            s = max(0.1, s)
            iv = next_interval(s)
            c["state"] = "review"

    c["stability"] = round(s, 4)
    c["difficulty"] = round(d, 4)
    c["reps"] = reps + 1
    c["lapses"] = lapses
    c["last_review"] = t
    c["due"] = t + iv * DAY
    return c, iv


def fmt_interval(days: float) -> str:
    if days < 1.0:
        mins = max(1, int(round(days * 1440)))
        return "%dm" % mins
    if days < 30.0:
        return "%dd" % int(round(days))
    if days < 365.0:
        return "%.1fmo" % (days / 30.0)
    return "%.1fy" % (days / 365.0)


class ReviewDeck:
    """Persistent per-learner FSRS deck stored in app.data/review.json."""

    def __init__(self, data_dir: str) -> None:
        self.path = os.path.join(data_dir, "review.json")
        self.cards: "dict[str, Card]" = {}
        self.load()

    def load(self) -> None:
        try:
            with open(self.path, encoding="utf-8") as f:
                raw = json.load(f)
            if isinstance(raw, dict):
                self.cards = {str(k): v for k, v in raw.items() if isinstance(v, dict)}
        except (OSError, ValueError):
            self.cards = {}

    def save(self) -> None:
        try:
            os.makedirs(os.path.dirname(self.path), exist_ok=True)
            with open(self.path + ".tmp", "w", encoding="utf-8") as f:
                json.dump(self.cards, f, ensure_ascii=False, indent=1)
            os.replace(self.path + ".tmp", self.path)
        except OSError:
            pass

    def enroll_artifact(self, art: dict, now: "float | None" = None) -> int:
        """Enroll retrieval cards from a finished lesson (uses v2 retrieval[] if present, else socrates[])."""
        t = time.time() if now is None else float(now)
        aid = art["id"]
        title = art.get("title", aid)
        items = art.get("retrieval") or []
        added = 0
        if items:
            for k, r in enumerate(items):
                cid = "%s:r%d" % (aid, k + 1)
                if cid in self.cards or not r.get("prompt") or not r.get("answer"): continue
                self.cards[cid] = {
                    "id": cid, "art_id": aid, "art_title": title,
                    "part_id": str(r.get("part", "")), "objective": str(r.get("objective", "")),
                    "prompt": str(r["prompt"]), "answer": str(r["answer"]),
                    "stability": 0.0, "difficulty": 5.0, "reps": 0, "lapses": 0,
                    "last_review": 0.0, "due": t, "state": "new",
                }
                added += 1
        else:
            for k, q in enumerate(art.get("socrates") or []):
                cid = "%s:s%d" % (aid, k + 1)
                if cid in self.cards or not q.get("ask") or not q.get("look_for"): continue
                parts = q.get("parts") or []
                self.cards[cid] = {
                    "id": cid, "art_id": aid, "art_title": title,
                    "part_id": str(parts[0]) if parts else "", "objective": str(q.get("objective", "")),
                    "prompt": str(q["ask"]), "answer": str(q["look_for"]),
                    "stability": 0.0, "difficulty": 5.0, "reps": 0, "lapses": 0,
                    "last_review": 0.0, "due": t, "state": "new",
                }
                added += 1
        if added: self.save()
        return added

    def enroll_fragile(self, art: dict, step: dict, step_idx: int, misconception: str = "",
                       now: "float | None" = None) -> str:
        """Schedule a targeted FSRS re-check card when the live tutor reaches Rung 4 (direct explanation)."""
        t = time.time() if now is None else float(now)
        aid = art["id"]
        cid = "%s:p%d" % (aid, int(step_idx))
        prompt = str(step.get("think") or art.get("question") or "").strip()
        answer = str(step.get("look_for") or step.get("plain") or "").strip()
        if not prompt: return ""
        if cid in self.cards:
            updated, _ = schedule(self.cards[cid], 1, now=t)
            if misconception: updated["misconception"] = misconception[:160]
            self.cards[cid] = updated
        else:
            c: Card = {
                "id": cid, "art_id": aid, "art_title": str(art.get("title", aid)),
                "part_id": str(step.get("part_id", "")),
                "objective": str(step.get("objective", "")),
                "prompt": prompt, "answer": answer,
                "stability": W[0], "difficulty": 7.0, "reps": 1, "lapses": 1,
                "last_review": t, "due": t + 600.0, "state": "relearning",
            }
            if misconception: c["misconception"] = misconception[:160]
            self.cards[cid] = c
        self.save()
        return cid

    def record_exam(self, art_id: str, verdict: str, now: "float | None" = None) -> int:
        """Sync FSRS review stability for ART_ID after a Debate Oral Exam verdict."""
        t = time.time() if now is None else float(now)
        v = (verdict or "").strip().lower()
        rating = 3 if v == "passed" else (2 if "revision" in v else 1)
        n = 0
        for cid, c in list(self.cards.items()):
            if c.get("art_id") != art_id: continue
            updated, _ = schedule(c, rating, now=t)
            self.cards[cid] = updated
            n += 1
        if n: self.save()
        return n

    def remove_artifact(self, art_id: str) -> int:
        """Delete all review cards belonging to ART_ID."""
        if not art_id: return 0
        pref = art_id + ":"
        drop = [k for k, c in self.cards.items() if c.get("art_id") == art_id or k.startswith(pref)]
        for k in drop:
            self.cards.pop(k, None)
        if drop:
            self.save()
        return len(drop)

    def due_cards(self, now: "float | None" = None) -> "list[Card]":
        t = time.time() if now is None else float(now)
        due = [c for c in self.cards.values() if float(c.get("due", 0.0)) <= t]
        due.sort(key=lambda c: (c.get("state") == "new", float(c.get("due", 0.0))))
        return due

    def rate(self, cid: str, rating: int, now: "float | None" = None) -> "tuple[Card, float]":
        c = self.cards[cid]
        updated, iv = schedule(c, rating, now=now)
        self.cards[cid] = updated
        self.save()
        return updated, iv
