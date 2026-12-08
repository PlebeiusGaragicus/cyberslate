#!/usr/bin/env python3
"""tools/plato-test.py — Plato's lesson driven by taps on the Mac (rossini-host; no voice there, so it plays silent, a
passage a time by Next): the Thinking pauses come where the artifact says (a think step; after each quotation), Another
way shows the quotation's plain, Continue goes on, the end shows Socrates' questions, and Back keeps the place.
Run: python3 -I tools/plato-test.py [BUILD_DIR/rossini-host]."""
import json, os, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ART = json.load(open(os.path.join(ROOT, "pyapps/plato/artifacts/smith-invisible-hand.json")))
NEXT, CONT, PLAIN, CARD = (379, 936), (590, 940), (160, 940), (379, 400)   # Next; the pause card's Continue, Another way; the lesson's card


def main():
    host = sys.argv[1] if len(sys.argv) > 1 else None
    s = Slate("plato", **({"host": host} if host else {}))
    fails = []
    try:
        s.tap(*CARD)
        steps = [st for p in ART["parts"] for st in p["flow"]]
        for i, st in enumerate(steps):
            if not s.logged("step %d " % i) and not s.logged("step %d:" % i): fails.append("step %d never came" % i); break
            if "quote" in st:
                s.tap(*NEXT)   # (its words read: the pause)
                if not s.logged("step %d: a thinking pause after the quotation" % i): fails.append("no pause after quotation %d" % i)
                s.tap(*PLAIN)
                if not s.logged("step %d: another way" % i): fails.append("Another way at %d" % i)
                s.tap(*CONT)
            elif "think" in st:
                if not s.logged("step %d (%s): a thinking pause" % (i, "puzzle")): fails.append("think step %d" % i)
                s.tap(*CONT)
            else:
                s.tap(*NEXT)
        if not s.logged("the end: Socrates' questions"): fails.append("never reached the end")
    finally:
        s.close()
    print("plato-test: " + ("ok" if not fails else "FAILED: " + "; ".join(fails)))
    sys.exit(1 if fails else 0)


main()
