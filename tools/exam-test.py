#!/usr/bin/env python3
"""tools/exam-test.py — the Agora's Oral exam (pyapps/debate/exam.py) driven by taps on the Mac (rossini-host), every
model call answered by tools/fake_exam.py (ROSSINI_LLM_STREAM_CMD), no voice (SPECTRUM_PACE=0) and no microphone
(SPECTRUM_HEARD: what each hold of the glyph "hears"):
  1. the welcome's three theses come; a tap on one starts the exam; Nora asks 2, Marcus 3 (his first a refusal, asked
     again), Dr. Hale 3, each answered by a hold of the glyph and Send; the verdict comes (Passed with revisions) with
     its aporia, and To the Academy hands it over;
  2. Again, a thesis said (held and sent) instead of tapped, one answer, then End: the verdict at once.
Run: python3 -I tools/exam-test.py [BUILD_DIR/rossini-host] [--shots DIR]."""
import os, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
THESIS0 = (379, 300)        # the welcome's first thesis card (under its words)
GLYPH, SEND, END, ACADEMY, AGAIN = (200, 946), (653, 946), (518, 44), (200, 946), (560, 946)
ANSWERS = ["Answer %d, about teams and ideas." % i for i in range(1, 9)] + ["Cities should be car free.", "Because of the air."]


def wait_for(s, text, secs=20.0, n=1):
    t = time.monotonic() + secs
    while time.monotonic() < t:
        if s.logtext().count(text) >= n: return True
        time.sleep(0.2)
    return False


def main():
    a = sys.argv[1:]
    shots = ""
    if "--shots" in a: i = a.index("--shots"); shots = a[i + 1]; del a[i:i + 2]
    host = a[0] if a else None
    env = {"ROSSINI_LLM_STREAM_CMD": os.path.join(ROOT, "tools/fake_exam.py"), "SPECTRUM_PACE": "0",
           "SPECTRUM_HEARD": "|".join(ANSWERS)}
    s = Slate("debate:exam", env=env, **({"host": host} if host else {}))
    fails = []

    def shot(name):
        if shots: os.makedirs(shots, exist_ok=True); s.shot(os.path.join(shots, name + ".png"))

    def say():
        n = s.logtext().count("spectrum: heard")
        s.hold(*GLYPH, secs=0.5)
        if not wait_for(s, "spectrum: heard", 10, n + 1): fails.append("a hold heard nothing")
        s.tap(*SEND)
    try:
        if not wait_for(s, "exam: welcome, 3 theses"): fails.append("no welcome"); return
        time.sleep(0.5)
        shot("1-welcome")
        s.tap(*THESIS0)
        if not wait_for(s, "exam: the thesis chosen (6 words)"): fails.append("a thesis card's tap did nothing"); return
        for k in range(1, 9):
            if not wait_for(s, "exam: your turn", 20, k): fails.append("turn %d never came" % k); return
            if k == 3: shot("2-marcus")
            say()
            if not wait_for(s, "exam: you answer", 10, k): fails.append("answer %d wasn't taken" % k); return
        lt = s.logtext()
        if lt.count("exam: Nora asks") != 2 or lt.count("exam: Marcus asks") != 3 or lt.count("exam: Hale asks") != 3:
            fails.append("the parts weren't 2, 3 and 3 questions")
        if "exam: Marcus stepped out of the role; asked again" not in lt: fails.append("the refusal wasn't asked again")
        if not wait_for(s, "exam: the verdict (Passed with revisions), an aporia"): fails.append("no verdict"); return
        time.sleep(0.5)
        shot("3-verdict")
        s.tap(*ACADEMY)
        if not wait_for(s, "agora: an aporia to the Academy (exam)"): fails.append("To the Academy did nothing")
        time.sleep(2.5)   # (the toast's time)
        s.tap(*AGAIN)
        if not wait_for(s, "exam: welcome, 3 theses", 20, 2):
            fails.append("Again brought no welcome"); print(s.logtext()[-1500:]); return
        time.sleep(1.5)   # (the welcome said: the glyph shows only on the user's turn, since 2026-12-09)
        say()
        if not wait_for(s, "exam: the thesis chosen (5 words)"): fails.append("a said thesis wasn't taken"); return
        if not wait_for(s, "exam: your turn", 20, 9): fails.append("no question after a said thesis"); return
        say()
        if not wait_for(s, "exam: you answer", 10, 9): fails.append("the answer wasn't taken")
        time.sleep(0.3)
        s.tap(*END)
        if not wait_for(s, "exam: the panel confers (1 answers)"): fails.append("End didn't go to the verdict")
        if not wait_for(s, "exam: the verdict", 20, 2): fails.append("no verdict after End")
    finally:
        s.close()
        print("exam-test: " + ("ok" if not fails else "FAILED: " + "; ".join(fails)))
        sys.exit(1 if fails else 0)


main()
