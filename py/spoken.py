"""
spoken.py — text cut for a voice: what several apps say aloud a sentence at a time.
"""
import re


def sentences(text: str, plain: bool = False) -> "list[str]":
    """TEXT in sentences to be said one at a time, a short one (under 40 characters) joined to the next. PLAIN: the
    Markdown marks (*, _, #, `) taken out first."""
    t = text or ""
    if plain: t = re.sub(r"[*_#`]+", "", t)
    parts = [p.strip() for p in re.split(r"(?<=[.!?…])\s+", " ".join(t.split())) if p.strip()]
    out: "list[str]" = []
    for p in parts:
        if out and len(out[-1]) < 40: out[-1] += " " + p
        else: out.append(p)
    return out
