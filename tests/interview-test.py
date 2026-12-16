#!/usr/bin/env python3
"""tests/interview-test.py — Debate's Job interview (pyapps/debate/interview.py) driven by taps on the Mac
(cyberslate-host), every model call answered by tests/fake_interview.py (CYBERSLATE_LLM_STREAM_CMD), no voice
(SPECTRUM_PACE=0) and no microphone (SPECTRUM_HEARD: each free answer, heard at once): the chair's welcome with three
jobs, a tap on one makes the panel of three, each asks in turn and each answer is kept (words, seconds), the panel's
feedback is given all three answers and its VERDICT is read, the session file holds it all, Interview again starts over.
Run: python3 -I tests/interview-test.py [BUILD_DIR/cyberslate-host] [--shots DIR]."""
import glob, json, os, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
JOB0, AGAIN = (379, 263), (379, 946)
SAID = ["At my last company our billing launch slipped by three weeks because of a vendor, so I re-planned the scope.",
        "I would cut by user impact and risk, keep what customers asked for, and move the rest to the next release.",
        "I would talk to them afterwards in private, listen first, and agree how we disagree in meetings."]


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
    env = {"CYBERSLATE_LLM_STREAM_CMD": os.path.join(ROOT, "tests/fake_interview.py"), "SPECTRUM_PACE": "0",
           "SPECTRUM_HEARD": "|".join(SAID)}
    s = Slate("debate:interview", env=env, **({"host": host} if host else {}))
    fails = []

    def shot(name):
        if shots: os.makedirs(shots, exist_ok=True); s.shot(os.path.join(shots, name + ".png"))
    try:
        if not wait_for(s, "interview: welcome, 3 jobs"): fails.append("no welcome"); return
        time.sleep(0.8)
        shot("1-welcome")
        s.tap(*JOB0)
        if not wait_for(s, "interview: the job chosen (6 words)"): fails.append("a job's tap did nothing"); return
        if not wait_for(s, "interview: panel Dana (hiring manager), Raj (senior engineer), Mei (people partner)"): fails.append("no panel"); return
        for k in (1, 2, 3):
            if not wait_for(s, "interview: question %d asked" % k): fails.append("question %d never asked" % k); return
            if not wait_for(s, "interview: answer %d (%d words" % (k, len(SAID[k - 1].split()))): fails.append("answer %d not kept" % k); return
        if not wait_for(s, "interview: feedback (", 30): fails.append("no feedback"); return
        if not s.logged("verdict forward"): fails.append("the VERDICT line wasn't read")
        ses = sorted(glob.glob(os.path.join(s.home, "debate", "sessions", "interview-*.json")))
        d = json.load(open(ses[-1])) if ses else {}
        if [x.get("text") for x in d.get("answers", [])] != SAID: fails.append("the session's answers: %r" % d.get("answers"))
        if "You gave us 3 answers, 0 of them empty" not in d.get("feedback", ""): fails.append("the feedback wasn't given the answers: %r" % d.get("feedback"))
        if len(d.get("panel", [])) != 3 or d.get("job") != "Product manager at a software company": fails.append("the session's panel or job")
        time.sleep(1.5)
        shot("2-end")
        s.tap(*AGAIN)
        if not wait_for(s, "interview: again"): fails.append("Interview again did nothing")
        elif not wait_for(s, "interview: welcome, 3 jobs", 10) or s.logtext().count("interview: welcome, 3 jobs") < 2: fails.append("no second welcome")
    finally:
        s.close()
        print("interview-test: " + ("ok" if not fails else "FAILED: " + "; ".join(fails)))
        sys.exit(1 if fails else 0)


main()
