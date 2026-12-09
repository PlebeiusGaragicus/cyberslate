#!/usr/bin/env python3
"""tools/spectrum-test.py — the Agora's Spectrum game driven by taps on the Mac (rossini-host), every model call
answered by tools/fake_spectrum.py (ROSSINI_LLM_STREAM_CMD) and no voice (silent, SPECTRUM_PACE=0): the card opens
it, the welcome's three claims come, a tap on one casts two people, the facilitator's countdown, a tap on a line puts
the user there, the turns go round (a participant who steps out of the game is asked again; a step toward true is
taken), the user's typed words are a turn, Wrap up closes it, the coach's debrief comes with its aporia, and To the
Academy hands it over. Run: python3 -I tools/spectrum-test.py [BUILD_DIR/rossini-host] [--shots DIR]."""
import os, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CARD = (379, 424)          # Home's second card: Spectrum
CLAIM0 = (379, 250)        # the welcome's first claim (under its two lines of words)
SLIGHTLY_AGREE = None      # (found from the log: the lines' rows are laid out from the claim down)
TYPE, WRAP, ACADEMY = (85, 926), (488, 44), (200, 946)   # (Wrap up: left of the status panel)


def wait_for(s, text, secs=20.0):
    t = time.monotonic() + secs
    while time.monotonic() < t:
        if s.logged(text): return True
        time.sleep(0.25)
    return False


def main():
    a = [x for x in sys.argv[1:]]
    shots = ""
    if "--shots" in a: i = a.index("--shots"); shots = a[i + 1]; del a[i:i + 2]
    host = a[0] if a else None
    env = {"ROSSINI_LLM_STREAM_CMD": os.path.join(ROOT, "tools/fake_spectrum.py"), "SPECTRUM_PACE": "0"}
    s = Slate("debate", env=env, **({"host": host} if host else {}))
    fails = []

    def shot(name):
        if shots: os.makedirs(shots, exist_ok=True); s.shot(os.path.join(shots, name + ".png"))
    try:
        s.tap(*CARD)
        if not wait_for(s, "spectrum: welcome, 3 claims"): fails.append("no welcome"); return
        shot("1-welcome")
        s.tap(*CLAIM0)
        if not wait_for(s, "spectrum: the claim chosen"): fails.append("a claim's tap did nothing"); return
        if not wait_for(s, "spectrum: cast Ada on Agree, Ben on Slightly disagree"): fails.append("no cast"); return
        if not wait_for(s, "spectrum: the facilitator speaks"): fails.append("no countdown"); return
        time.sleep(1.5)
        shot("2-lines")
        # the lines: Strongly agree at the top; rows start under the claim and its note
        top = 88 + 20 + 50 + 10 + 46      # (header, gap, a claim of one line, its gap, the note)
        rh = min(92.0, (1024 - 150 + 104 - top - 7 * 12) / 7)
        y = top + 2 * (rh + 12) + rh / 2   # (the third row: Slightly agree)
        s.tap(379, int(y))
        if not wait_for(s, "spectrum: the user stands on Slightly agree"): fails.append("the line's tap did nothing"); return
        if not wait_for(s, "a participant speaks"): fails.append("no participant spoke")
        if not s.logged("stepped out of the game; asked again"): fails.append("the refusal wasn't asked again")
        if not wait_for(s, "spectrum: the user's turn", 30): fails.append("the user was never asked"); return
        shot("3-talk")
        s.tap(*TYPE, wait=1.0)
        s.type("Ada, why would a cat be better for someone who lives alone?", wait=0.6)
        shot("3b-typing")
        s.key("enter", wait=1.0)
        if not wait_for(s, "spectrum: the user speaks (12 words)"): fails.append("the typed turn wasn't taken")
        if not wait_for(s, "and steps to Neutral", 40): fails.append("Ben's step toward true wasn't taken")
        s.tap(*WRAP)
        if not wait_for(s, "spectrum: wrap up"): fails.append("Wrap up did nothing")
        n = s.logtext().count("spectrum: the user's turn")
        t = time.monotonic()
        while time.monotonic() - t < 40 and s.logtext().count("spectrum: the user's turn") == n and not s.logged("the coach's debrief"):
            time.sleep(0.25)
        if not s.logged("the coach's debrief"):
            s.tap(*TYPE)
            s.type("I'm staying where I am.")
            s.key("enter")
        if not wait_for(s, "spectrum: the coach's debrief", 60): fails.append("no debrief"); return
        if not s.logged("an aporia"): fails.append("the debrief's aporia was lost")
        time.sleep(1)
        shot("4-coach")
        s.tap(*ACADEMY)
        if not wait_for(s, "agora: an aporia to the Academy (spectrum)"): fails.append("To the Academy did nothing")
    finally:
        s.close()
        print("spectrum-test: " + ("ok" if not fails else "FAILED: " + "; ".join(fails)))
        sys.exit(1 if fails else 0)


main()
