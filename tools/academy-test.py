#!/usr/bin/env python3
"""tools/academy-test.py — The Academy driven by taps on the Mac (rossini-host; no voice there, so it plays silent,
step by step via ›):
  Bookshelf Home -> tap book cover -> SeriesScreen (More and back; Answer aloud and back to Pause and think) -> tap Lesson 01
  -> LessonOverview (contents) -> Begin lesson -> Lesson player:
    - open & close Agent TTS voice/speed dropdown
    - tap Type (raised hand) -> Teacher -> Back to lesson
    - step through every passage & multi-page quote via ›
    - on Thinking Pauses: Another way -> Hear it again -> Type to answer -> Back -> Continue
    - reach Socrates' questions at the end.
Run: python3 -I tools/academy-test.py [BUILD_DIR/rossini-host]."""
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

# Coordinates in 758x1024 design space
BOOK0 = (190, 310)         # First book cover on Home bookshelf (below 2-button action row)
ED_MORE = (550, 123)       # More: the editions the book could have, on SeriesScreen (y=100..146)
ED_COURSE = (200, 123)     # Course edition tab on SeriesScreen
MODE_MASTERY = (620, 178)  # Answer aloud, in SeriesScreen's engagement pill (y=156..200)
MODE_UNDER = (380, 178)    # Pause and think
LESSON0 = (380, 320)       # First lesson card on SeriesScreen (y=242..402)
LESSON1 = (380, 490)       # Second lesson card on SeriesScreen (y=414..574)
BEGIN = (260, 965)         # Begin lesson button on LessonOverview
BACK = (40, 44)            # Header ‹ Back
TTS_PILL = (136, 44)       # Left-aligned header Agent TTS dropdown pill (x=84..188)
AA_PILL = (243, 44)        # Header (Aa) font adjuster pill right beside TTS (x=202..280)
TTS_DISMISS = (200, 500)   # Tap outside TTS/Aa dropdown to dismiss
GLYPH = (230, 948)         # Left dock Visual Microphone Glyph (press & hold)
NEXT_BTN = (680, 948)      # Right dock ⏭ next section/block button
PAU_GLYPH = (379, 858)     # Pause card full-width Visual Microphone Glyph (y=804..912)
PAUSE_LEFT = (215, 956)    # Pause card left button (Another way / Original quote / Hint / Hear again)
PAUSE_RIGHT = (543, 956)   # Pause card right button (Continue / Skip)


def main():
    host = sys.argv[1] if len(sys.argv) > 1 else None
    s = Slate("academy", env={"ACADEMY_HEARD": "Why does that happen?|In my own words it means self-interest guides trade.|He wants security and gain."}, **({"host": host} if host else {}))
    fails = []
    try:
        # 1. Bookshelf Home -> SeriesScreen
        s.tap(*BOOK0)
        # 2. More (what else the book could have) and back to its Course
        s.tap(*ED_MORE)
        if not s.logged("series: edition more"): fails.append("the More tab didn't open")
        s.tap(*ED_COURSE)
        if not s.logged("series: edition course"): fails.append("edition switch to course failed")
        # 3. Switch study mode to Mastery and back to Understand
        s.tap(*MODE_MASTERY)
        if not s.logged("series: mode mastery"): fails.append("mode switch to mastery failed")
        s.tap(*MODE_UNDER)
        if not s.logged("series: mode understand"): fails.append("mode switch to understand failed")
        # 4. If Book Overview (00) exists, open it once and return; then tap Lesson 01 -> LessonOverview -> Begin lesson
        if HAS_OVERVIEW:
            s.tap(*LESSON0)
            s.tap(*BACK)
            s.tap(*LESSON1)
        else:
            s.tap(*LESSON0)
        s.tap(*BEGIN)
        # 4. Open & close left-aligned Agent TTS dropdown and (Aa) font adjuster in header
        s.tap(*TTS_PILL)
        s.tap(*TTS_DISMISS)
        s.tap(*AA_PILL)
        s.tap(*TTS_DISMISS)
        # 5. Raised hand by holding the Visual Microphone Glyph -> Teacher -> Back
        s.hold(*GLYPH, secs=0.5)
        if not s.logged("step 0: a raised hand"): fails.append("Holding glyph didn't open Teacher (raised hand)")
        s.tap(*BACK)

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
                    s.hold(*GLYPH, secs=0.5)
                    if not s.logged("step %d: unpacking the quote" % i): fails.append("Holding glyph on quote didn't open quote mode")
                    s.tap(*BACK)
                    unpacked = True
                if "think" in st:
                    tp_msg = "step %d (%s): a thinking pause" % (i, st["part_id"])
                    for _ in range(4):
                        s.tap(*NEXT_BTN)
                        if s.logged(tp_msg): break
                    if not s.logged(tp_msg):
                        fails.append("no thinking pause at %d" % i); break
                    if not answered:
                        s.hold(*PAU_GLYPH, secs=0.5)
                        if not s.logged("step %d: answering the pause" % i): fails.append("Holding glyph during think pause didn't open answer mode")
                        s.tap(*BACK)
                        answered = True
                    s.tap(*PAUSE_RIGHT)  # Skip / Continue -> next step
                else:
                    s.tap(*NEXT_BTN)
                i += 1
            elif "think" in st:
                if not s.logged("step %d (%s): a thinking pause" % (i, st["part_id"])):
                    fails.append("think step %d" % i)
                if not answered:
                    s.hold(*PAU_GLYPH, secs=0.5)
                    if not s.logged("step %d: answering the pause" % i): fails.append("Holding glyph during think pause didn't open answer mode")
                    s.tap(*BACK)
                    answered = True
                s.tap(*PAUSE_RIGHT)
                i += 1
            else:
                # Contiguous 'say' steps in the same part render as one flowing textbook block!
                j = i
                while j + 1 < len(steps) and steps[j + 1]["part"] == st["part"] and steps[j + 1].get("say"):
                    j += 1
                nxt = j + 1
                for _ in range(5):
                    s.tap(*NEXT_BTN)
                    if nxt < len(steps) and (s.logged("step %d " % nxt) or s.logged("step %d:" % nxt)): break
                    if nxt == len(steps) and s.logged("the end: Socrates' questions"): break
                i = nxt
        if not s.logged("the end: Socrates' questions"): fails.append("never reached the end")
    finally:
        s.close()
    print("academy-test: " + ("ok" if not fails else "FAILED: " + "; ".join(fails)))
    sys.exit(1 if fails else 0)


main()
