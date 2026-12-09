#!/usr/bin/env python3
"""tools/plato-test.py — The Academy driven by taps on the Mac (rossini-host; no voice there, so it plays silent,
step by step via ›):
  Bookshelf Home -> tap book cover -> SeriesScreen (switch study mode Explore/Understand/Mastery) -> tap Lesson 01
  -> LessonOverview (contents) -> Begin lesson -> Lesson player:
    - open & close Agent TTS voice/speed dropdown
    - tap Type (raised hand) -> Teacher -> Back to lesson
    - step through every passage & multi-page quote via ›
    - on Thinking Pauses: Another way -> Hear it again (#191) -> Type to answer -> Back -> Continue
    - reach Socrates' questions at the end.
Run: python3 -I tools/plato-test.py [BUILD_DIR/rossini-host]."""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
_ARTS = [
    json.load(open(os.path.join(ROOT, "pyapps/plato/artifacts", n), encoding="utf-8"))
    for n in os.listdir(os.path.join(ROOT, "pyapps/plato/artifacts")) if n.endswith(".json")
]
ART = min(_ARTS, key=lambda a: a.get("order", 99))   # Lesson 01 on the first book's shelf

# Coordinates in 758x1024 design space
BOOK0 = (190, 260)         # First book cover on Home bookshelf
MODE_MASTERY = (620, 160)  # Mastery segment in SeriesScreen study-mode pill
MODE_UNDER = (380, 160)    # Understand segment
LESSON0 = (380, 320)       # First lesson card on SeriesScreen
BEGIN = (260, 965)         # Begin lesson button on LessonOverview
BACK = (40, 44)            # Header ‹ Back
TTS_PILL = (510, 44)       # Header Agent TTS dropdown pill
TTS_DISMISS = (200, 500)   # Tap outside TTS dropdown to dismiss
TYPE_BTN = (674, 870)      # Compact Type pill on status line
NEXT_BTN = (687, 948)      # Right dock › page/step turn button
PAUSE_LEFT = (200, 800)    # Pause card left button (Another way / Hear it again)
PAUSE_RIGHT = (550, 800)   # Pause card right button (Continue)
PAUSE_CONT = (380, 800)    # Pause card single Continue button (standalone think)


def main():
    host = sys.argv[1] if len(sys.argv) > 1 else None
    s = Slate("plato", **({"host": host} if host else {}))
    fails = []
    try:
        # 1. Bookshelf Home -> SeriesScreen
        s.tap(*BOOK0)
        # 2. Switch study mode to Mastery and back to Understand
        s.tap(*MODE_MASTERY)
        if not s.logged("series: mode mastery"): fails.append("mode switch to mastery failed")
        s.tap(*MODE_UNDER)
        if not s.logged("series: mode understand"): fails.append("mode switch to understand failed")
        # 3. Tap first lesson -> LessonOverview -> Begin lesson
        s.tap(*LESSON0)
        s.tap(*BEGIN)
        # 4. Open & close Agent TTS dropdown in header
        s.tap(*TTS_PILL)
        s.tap(*TTS_DISMISS)
        # 5. Raised hand via Type pill -> Teacher -> Back
        s.tap(*TYPE_BTN)
        if not s.logged("step 0: a raised hand"): fails.append("Type didn't open Teacher (raised hand)")
        s.tap(*BACK)

        answered = False
        steps = [st for p in ART["parts"] for st in p["flow"]]
        for i, st in enumerate(steps):
            if not s.logged("step %d " % i) and not s.logged("step %d:" % i):
                fails.append("step %d never came" % i)
                break
            if "quote" in st:
                # Advance through any extra pages of the quote until the pause opens
                for _ in range(4):
                    s.tap(*NEXT_BTN)
                    if s.logged("step %d: a thinking pause after the quotation" % i): break
                if not s.logged("step %d: a thinking pause after the quotation" % i):
                    fails.append("no pause after quotation %d" % i); break
                s.tap(*PAUSE_LEFT)
                if not s.logged("step %d: another way" % i): fails.append("Another way at %d" % i)
                s.tap(*PAUSE_LEFT)   # now Hear it again (#191)
                if not s.logged("step %d: again" % i): fails.append("Hear it again at %d" % i)
                if not answered:
                    s.tap(*TYPE_BTN)
                    if not s.logged("step %d: answering the pause" % i): fails.append("Type during pause didn't open answer mode")
                    s.tap(*BACK)
                    answered = True
                s.tap(*PAUSE_RIGHT)
            elif "think" in st:
                if not s.logged("step %d (" % i) or not s.logged("a thinking pause"):
                    fails.append("think step %d" % i)
                s.tap(*PAUSE_CONT)
            else:
                for _ in range(4):
                    s.tap(*NEXT_BTN)
                    if i + 1 < len(steps) and (s.logged("step %d " % (i + 1)) or s.logged("step %d:" % (i + 1))): break
                    if i + 1 == len(steps) and s.logged("the end: Socrates' questions"): break
        if not s.logged("the end: Socrates' questions"): fails.append("never reached the end")
    finally:
        s.close()
    print("plato-test: " + ("ok" if not fails else "FAILED: " + "; ".join(fails)))
    sys.exit(1 if fails else 0)


main()
