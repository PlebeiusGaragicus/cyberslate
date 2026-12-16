#!/usr/bin/env python3
"""
tests/math-test.py [BUILD_DIR/cyberslate-host] [N] — the Math app's skills (pyapps/math/skills.py), each drawn N times (1,000): the answer reads
back right (typed as a fraction, and said in words where it's a number), four distinct choices with the right one
among them, every usual mistake is wrong, and (for 6 draws a skill) the worked solution's scene runs with no error;
the lessons (pyapps/math/lessons/*.py) run with no error. Needs cyberslate-texd (tools/build-texd.sh .build/cyberslate).
"""
import os, sys, time
from fractions import Fraction
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [f"{ROOT}/py", f"{ROOT}/pyapps/math"]
import scene, skills  # noqa: E402

N = int(next((a for a in sys.argv[1:] if a.isdigit()), 1000))   # (tools/check.sh hands every test the host's path: not a number)
bad = 0


def fail(*m):
    global bad
    bad += 1
    if bad < 40: print("FAIL", *m)


def typed(p):
    if p.kind == "num": return skills.plain(p.answer)
    if p.kind == "pair": return "(%s, %s)" % (skills.plain(p.answer[0]), skills.plain(p.answer[1]))
    return "%s, %s" % (skills.plain(p.answer[1]), skills.plain(p.answer[0]))


for sid, level, unit, title, _fn in skills.SKILLS:
    t = time.monotonic()
    for i in range(N):
        p = skills.make(sid, i)
        ok, _ = p.check(typed(p))
        if not ok: fail(sid, i, "typed answer", typed(p), p.answer)
        if p.kind == "num" and p.answer.denominator == 1 and abs(p.answer) <= 20:
            words = {v: k for k, v in skills.WORDS.items()}
            n = abs(p.answer.numerator)
            if n in words and not p.check(("negative " if p.answer < 0 else "") + words[n])[0]: fail(sid, i, "said", p.answer)
        if len(set(p.choices)) != 4 or not (0 <= p.right < 4): fail(sid, i, "choices", p.choices)
        for w in p.wrong:
            if p.check(typed(type("P", (), {"kind": p.kind, "answer": w})()))[0] and w != p.answer and \
                    not (p.kind == "set" and sorted(w) == sorted(p.answer)): fail(sid, i, "a usual mistake reads right", w)
        if not p.steps: fail(sid, i, "no steps")
        if i < 6:
            sc = scene.Scene(aspect=1.2).run(skills.solution_code(p, cover=i % 2 == 0))
            if sc.errors: fail(sid, i, "solution scene:", sc.errors[:2])
    print("%-22s %-14s %-26s %d draws in %.1f s" % (sid, skills.LEVELS[level], title, N, time.monotonic() - t))

ld = f"{ROOT}/pyapps/math/lessons"
for f in sorted(os.listdir(ld)) if os.path.isdir(ld) else []:
    if f.endswith(".py") and not f.startswith("."):
        sc = scene.Scene(aspect=1.2).run(open(os.path.join(ld, f)).read())
        if sc.errors: fail("lesson", f, sc.errors[:3])
        print("lesson %-28s %d frames" % (f, len(sc.frames)))
print("FAILED: %d" % bad if bad else "ok")
sys.exit(1 if bad else 0)
