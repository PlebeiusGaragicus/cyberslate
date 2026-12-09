#!/usr/bin/env python3
"""tools/spectrum-test.py — the Agora's Street Epistemology (Boghossian's Spectrum game, pyapps/debate/square.py)
driven by taps on the Mac (rossini-host), every model call answered by tools/fake_spectrum.py (ROSSINI_LLM_STREAM_CMD),
no voice (SPECTRUM_PACE=0) and no microphone (SPECTRUM_HEARD: what each hold of the glyph "hears"): the card opens it,
the welcome's three claims come, a tap on one shows the lines, a tap on a line puts the user there and casts one
person across from them (the model put him on the user's side: the game mirrors him), the turns go round (his refusal
is asked again; his step toward true is taken), a hold of the glyph keeps its words grey until Send sends them, Wrap
up closes it, the coach's debrief comes with its aporia, and To the Academy hands it over.
Run: python3 -I tools/spectrum-test.py [BUILD_DIR/rossini-host] [--shots DIR]."""
import os, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CARD = (379, 424)          # Home's second card: Street Epistemology
CLAIM0 = (379, 250)        # the welcome's first claim (under its two lines of words)
GLYPH, SEND, WRAP, ACADEMY = (200, 946), (653, 946), (488, 44), (200, 946)   # (Wrap up: left of the status panel)
SAID = ["Ben, why would a dog be better for someone who lives alone?", "I'm staying where I am."]


def wait_for(s, text, secs=20.0):
    t = time.monotonic() + secs
    while time.monotonic() < t:
        if s.logged(text): return True
        time.sleep(0.25)
    return False


def main():
    a = sys.argv[1:]
    shots = ""
    if "--shots" in a: i = a.index("--shots"); shots = a[i + 1]; del a[i:i + 2]
    host = a[0] if a else None
    env = {"ROSSINI_LLM_STREAM_CMD": os.path.join(ROOT, "tools/fake_spectrum.py"), "SPECTRUM_PACE": "0",
           "SPECTRUM_HEARD": "|".join(SAID)}
    s = Slate("debate", env=env, **({"host": host} if host else {}))
    fails = []

    def shot(name):
        if shots: os.makedirs(shots, exist_ok=True); s.shot(os.path.join(shots, name + ".png"))

    def say():
        n = s.logtext().count("spectrum: heard")
        s.hold(*GLYPH, secs=0.5)
        t = time.monotonic()
        while s.logtext().count("spectrum: heard") == n and time.monotonic() - t < 10: time.sleep(0.2)
        shot("draft")
        s.tap(*SEND)
    try:
        s.tap(*CARD)
        if not wait_for(s, "spectrum: welcome, 3 claims"): fails.append("no welcome"); return
        shot("1-welcome")
        s.tap(*CLAIM0)
        if not wait_for(s, "spectrum: the claim chosen"): fails.append("a claim's tap did nothing"); return
        time.sleep(1)
        shot("2-lines")
        top = 88 + 20 + 50 + 10 + 46      # (header, gap, a claim of one line, its gap, the note)
        rh = min(92.0, (1024 - 40 - top - 7 * 12) / 7)
        s.tap(379, int(top + 2 * (rh + 12) + rh / 2))   # (the third row: Slightly agree)
        if not wait_for(s, "spectrum: the user stands on Slightly agree"): fails.append("the line's tap did nothing"); return
        if not wait_for(s, "spectrum: cast Ben on Disagree"): fails.append("Ben wasn't put across from the user"); return
        if not wait_for(s, "spectrum: the facilitator speaks"): fails.append("the facilitator didn't begin"); return
        if not wait_for(s, "a participant speaks"): fails.append("no participant spoke")
        if not s.logged("stepped out of the game; asked again"): fails.append("the refusal wasn't asked again")
        if not wait_for(s, "spectrum: the user's turn", 30): fails.append("the user was never asked"); return
        shot("3-talk")
        say()
        if not wait_for(s, "spectrum: the user speaks (12 words)"): fails.append("the held words weren't sent")
        if not wait_for(s, "and steps to Slightly disagree", 40): fails.append("Ben's step toward true wasn't taken")
        s.tap(*WRAP)
        if not wait_for(s, "spectrum: wrap up"): fails.append("Wrap up did nothing")
        n = s.logtext().count("spectrum: the user's turn")
        t = time.monotonic()
        while time.monotonic() - t < 40 and s.logtext().count("spectrum: the user's turn") == n and not s.logged("the coach's debrief"):
            time.sleep(0.25)
        if not s.logged("the coach's debrief"): say()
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
