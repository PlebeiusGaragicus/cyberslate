#!/usr/bin/env python3
"""tests/academy-test.py — The Academy by real touches on the Mac (cyberslate-host; no voice there, so it plays silent,
step by step via ⏭):
  Home's first book -> its lessons (Answer aloud and back to Pause and think; the Book Overview opened and left, if
  the book has one) -> Lesson 01 -> its contents -> Begin lesson -> the lesson player:
    - the voice dropdown and the Aa card each opened, and closed by a tap outside
    - the microphone glyph held: the teacher (a raised hand), and back
    - every passage and quote stepped through with ⏭; the glyph held once on a quote (unpacking it) and once on a
      thinking pause (answering it); each pause left by its right button (Skip / Continue)
    - Socrates' questions at the end.
Run: python3 -I tests/academy-test.py [BUILD_DIR/cyberslate-host]."""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
_ARTS = [
    json.load(open(os.path.join(ROOT, "pyapps/academy/artifacts", n), encoding="utf-8"))
    for n in sorted(os.listdir(os.path.join(ROOT, "pyapps/academy/artifacts"))) if n.endswith(".json")
]


def _shelf_key(a):
    b = a.get("sources", {}).get(a.get("book", ""), {})
    return "From %s" % (b.get("short") or b.get("title", "")) if b else "Topics"


_FIRST_SHELF = min(_ARTS, key=lambda a: (_shelf_key(a) == "Topics", _shelf_key(a).lower()))
_SHELF_ARTS = sorted(
    [a for a in _ARTS if _shelf_key(a) == _shelf_key(_FIRST_SHELF) and (a.get("style") or "course") == "course"],
    key=lambda a: (a.get("order", 99), a["id"]),
)
HAS_OVERVIEW = bool(_SHELF_ARTS and (_SHELF_ARTS[0].get("order") == 0 or _SHELF_ARTS[0].get("kind") == "overview"))
ART = _SHELF_ARTS[1] if (HAS_OVERVIEW and len(_SHELF_ARTS) > 1) else _SHELF_ARTS[0]   # Lesson 01 on the first book's shelf

# pyapps/academy/main.py's ids for what has no words
BOOK0 = 100          # Home: the first book's cover
MODE0 = 30           # the lessons screen's pill: 30 Listen, 31 Pause and think, 32 Answer aloud
TTS, AA = 1, 60      # the player's header: the voice dropdown, the Aa card
TTS_OUT, AA_OUT = 9504, 62   # … and all the screen outside each, which closes it
PLAY, NEXT, GO = 2, 4, 8     # the dock's ▶ and ⏭; a pause card's right button (Skip / Continue)


def glyph(s):
    """The dock's microphone glyph, which has neither id nor words: left of ▶, in its row"""
    x, y = s.seen().hot(PLAY)
    return x / 2, y


def pause_glyph(s):
    """A pause card's glyph (no id, no words): under its prompt, half-way down to the buttons' row"""
    x, y = s.find("Hold glyph")
    return x, (y + s.seen().hot(GO)[1]) / 2


def main():
    host = sys.argv[1] if len(sys.argv) > 1 else None
    s = Slate("academy", host=host, env={"ACADEMY_HEARD": "Why does that happen?|In my own words it means self-interest guides trade.|He wants security and gain."})
    fails = []
    try:
        s.press_id(BOOK0)
        s.press("Answer aloud")
        if not s.logged("series: mode mastery"): fails.append("mode switch to mastery failed")
        s.press("Pause and think")
        if not s.logged("series: mode understand"): fails.append("mode switch to understand failed")
        if HAS_OVERVIEW:
            s.press("Book Overview")
            s.back()
        s.press(ART["title"])
        s.press("Begin lesson")
        s.press_id(TTS); s.press_id(TTS_OUT)
        s.press_id(AA); s.press_id(AA_OUT)
        s.hold(*glyph(s), secs=0.5)
        if not s.logged("step 0: a raised hand"): fails.append("Holding glyph didn't open Teacher (raised hand)")
        s.back()

        answered = False
        unpacked = False
        steps = [dict(st, part=p_idx, part_id=p["id"]) for p_idx, p in enumerate(ART["parts"]) for st in p["flow"]]
        i = 0
        while i < len(steps):
            st = steps[i]
            if not s.logged("step %d " % i) and not s.logged("step %d:" % i):
                fails.append("step %d never came" % i)
                break
            if "quote" in st:
                if not unpacked:
                    s.hold(*glyph(s), secs=0.5)
                    if not s.logged("step %d: unpacking the quote" % i): fails.append("Holding glyph on quote didn't open quote mode")
                    s.back()
                    unpacked = True
                if "think" in st:
                    tp_msg = "step %d (%s): a thinking pause" % (i, st["part_id"])
                    for _ in range(4):
                        s.press_id(NEXT)
                        if s.logged(tp_msg): break
                    if not s.logged(tp_msg):
                        fails.append("no thinking pause at %d" % i); break
                    if not answered:
                        s.hold(*pause_glyph(s), secs=0.5)
                        if not s.logged("step %d: answering the pause" % i): fails.append("Holding glyph during think pause didn't open answer mode")
                        s.back()
                        answered = True
                    s.press_id(GO)
                else:
                    s.press_id(NEXT)
                i += 1
            elif "think" in st:
                if not s.logged("step %d (%s): a thinking pause" % (i, st["part_id"])):
                    fails.append("think step %d" % i)
                if not answered:
                    s.hold(*pause_glyph(s), secs=0.5)
                    if not s.logged("step %d: answering the pause" % i): fails.append("Holding glyph during think pause didn't open answer mode")
                    s.back()
                    answered = True
                s.press_id(GO)
                i += 1
            else:
                # the 'say' steps of one part that follow each other are drawn as one block
                j = i
                while j + 1 < len(steps) and steps[j + 1]["part"] == st["part"] and steps[j + 1].get("say"):
                    j += 1
                nxt = j + 1
                for _ in range(5):
                    s.press_id(NEXT)
                    if nxt < len(steps) and (s.logged("step %d " % nxt) or s.logged("step %d:" % nxt)): break
                    if nxt == len(steps) and s.logged("the end: Socrates' questions"): break
                i = nxt
        if not s.logged("the end: Socrates' questions"): fails.append("never reached the end")
    finally:
        s.close()
    print("academy-test: " + ("ok" if not fails else "FAILED: " + "; ".join(fails)))
    sys.exit(1 if fails else 0)


main()
