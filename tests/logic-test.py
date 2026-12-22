#!/usr/bin/env python3
"""
tests/logic-test.py [BUILD_DIR/cyberslate-host] [N] — the Logic app (pyapps/logic): every answer it calls right, decided
again here the slow way, by code that shares nothing with pyapps/logic/engine.py but the statements' meaning:
  1. the engine against every world (all 256 sets of kinds for three terms, all 65,536 for four) and every row;
  2. each skill drawn N times (1,000): the choices distinct, the right one among them, and its `proof` holds: a
     syllogism called valid has no world against it, one called invalid has one in which every term has members; of the
     conclusions offered exactly the right one follows; "sound" is valid with premises true of bank.THINGS (read here
     as sets of names); statements called the same agree on every row; a form called valid has no bad row;
  3. the written bank: every fallacy has passages, every kind in a sentence is a kind;
  4. each skill's explanation runs on the board with no error and nothing off it (needs cyberslate-texd:
     tools/build-texd.sh .build/cyberslate);
  5. the lessons run, their captions fit the strip, their cards are made; Ask's instructions are whole;
  6. the app by taps: a right answer counts once (progress.json), Show me why opens the board, Home's parts open.
"""
import itertools, json, os, sys, time
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [f"{ROOT}/tests", f"{ROOT}/py", f"{ROOT}/pyapps/logic"]
import bank, board, engine as en, scene, skills  # noqa: E402
from drive import Slate  # noqa: E402

args = sys.argv[1:]
host = args[0] if args and not args[0].isdigit() else None
N = int(next((a for a in args if a.isdigit()), 1000))
oks = []
FIRST_ROW = 9201    # Practice's first skill, under the list's first heading (the words of a pyapp's list are seen
                    # above where they are drawn)
FIRST_CARD = 100    # the Lessons shelf's first card


def check(name, good, why=""):
    oks.append(bool(good))
    print(("ok   " if good else "FAIL ") + name + ("" if good else "   " + str(why)[:400]))


# ---- the slow way: every world --------------------------------------------------------------------------------------------

def masks(st, n):
    """(the kinds a statement forbids, the kinds that show it): a world is a set of kinds, a bit a kind."""
    forbid = show = 0
    for k in range(1 << n):
        s, p = k >> st.s & 1, k >> st.p & 1
        if st.form == "A" and s and not p: forbid |= 1 << k
        if st.form == "E" and s and p: forbid |= 1 << k
        if st.form == "I" and s and p: show |= 1 << k
        if st.form == "O" and s and not p: show |= 1 << k
    return forbid, show


def holds(st, n, world):
    forbid, show = masks(st, n)
    return not (world & forbid) if st.form in "AE" else bool(world & show)


_memo = {}


def worlds_against(premises, conclusion, n):
    """(is there a world with the premises true and the conclusion false, is there one where every term has members)."""
    key = (tuple(premises), conclusion, n)
    if key not in _memo:
        ms = [(st.form in "AE",) + masks(st, n) for st in premises]
        cu, cf, cs = (conclusion.form in "AE",) + masks(conclusion, n)
        member = [sum(1 << k for k in range(1 << n) if k >> t & 1) for t in range(n)]
        some = full = False
        for w in range(1 << (1 << n)):
            if not all((not (w & f)) if u else (w & s) for u, f, s in ms): continue
            if (not (w & cf)) if cu else (w & cs): continue
            some = True
            if all(w & m for m in member): full = True; break
        _memo[key] = (some, full)
    return _memo[key]


def table_value(f, env):
    op = f[0]
    if op == "v": return env[f[1]]
    if op == "not": return not table_value(f[1], env)
    a, b = table_value(f[1], env), table_value(f[2], env)
    return {"and": a and b, "or": a or b, "if": b or not a, "iff": a == b}[op]


def all_rows(*fs):
    names = sorted({x[1] for f in fs for x in walk(f) if x[0] == "v"})
    return [dict(zip(names, vs)) for vs in itertools.product([True, False], repeat=len(names))]


def walk(f):
    yield f
    for g in f[1:]:
        if isinstance(g, tuple): yield from walk(g)


def true_of_things(st, t):
    """A statement about two of bank.KINDS, by the names in bank.THINGS."""
    s = {x for x, ks in bank.THINGS.items() if t[st.s] in ks}
    p = {x for x, ks in bank.THINGS.items() if t[st.p] in ks}
    return {"A": s <= p, "E": not (s & p), "I": bool(s & p), "O": bool(s - p)}[st.form]


def sentence(st, t):
    return {"A": "All %s are %s.", "E": "No %s are %s.", "I": "Some %s are %s.", "O": "Some %s are not %s."}[st.form] % (t[st.s], t[st.p])


# ---- 1. the engine ----------------------------------------------------------------------------------------------------------

t0 = time.monotonic()
bad = []
forms3 = [en.Stmt(f, a, b) for f in "AEIO" for a in range(3) for b in range(3) if a != b]
for major in forms3:
    for minor in forms3:
        for concl in forms3:
            some, full = worlds_against([major, minor], concl, 3)
            if en.follows([major, minor], concl, 3) != (not some) or en.follows([major, minor], concl, 3, True) != (not full):
                bad.append((major, minor, concl))
            ce = en.counterexample([major, minor], concl, 3, True)
            if ce is not None and not (all(en.true_in(p, ce) for p in (major, minor)) and not en.true_in(concl, ce)): bad.append(("world", major, minor, concl))
check("the engine agrees with every world: %d three-term forms" % len(forms3) ** 3, not bad, bad[:3])
bad = []
import random  # noqa: E402
r = random.Random(4)
forms4 = [en.Stmt(f, a, b) for f in "AEIO" for a in range(4) for b in range(4) if a != b]
for _ in range(150):
    ps, concl = r.sample(forms4, 3), r.choice(forms4)
    some, full = worlds_against(ps, concl, 4)
    if en.follows(ps, concl, 4) != (not some) or en.follows(ps, concl, 4, True) != (not full): bad.append((ps, concl))
check("… and 150 four-term ones (65,536 worlds each)", not bad, bad[:2])
valid = sum(1 for a in "AEIO" for b in "AEIO" for c in "AEIO" for fig in range(4)
            if en.follows([en.Stmt(a, *[(1, 2), (2, 1), (1, 2), (2, 1)][fig]), en.Stmt(b, *[(0, 1), (0, 1), (1, 0), (1, 0)][fig])], en.Stmt(c, 0, 2), 3))
check("15 of the 256 moods are valid, as the books say", valid == 15, valid)
bad = []
P, Q, R = en.V("P"), en.V("Q"), en.V("R")
pool = [P, Q, R, en.Not(P), en.Not(Q), en.And(P, Q), en.Or(Q, R), en.If(P, Q), en.If(Q, P), en.Iff(P, R), en.Not(en.And(P, Q)), en.Or(en.Not(P), en.Not(Q)),
        en.If(en.Not(Q), en.Not(P)), en.And(en.If(P, Q), en.If(Q, R)), en.Not(en.If(P, R))]
for f in pool:
    for g in pool:
        same = all(table_value(f, e) == table_value(g, e) for e in all_rows(f, g))
        if en.equivalent(f, g) != same: bad.append((f, g))
        row = en.breaks([f, g], P)
        slow = [e for e in all_rows(f, g, P) if table_value(f, e) and table_value(g, e) and not table_value(P, e)]
        if (row is None) != (not slow) or (row is not None and row not in slow): bad.append(("breaks", f, g))
check("truth tables: %d pairs" % len(pool) ** 2, not bad, bad[:2])
print("     (%.1f s)" % (time.monotonic() - t0))

# ---- 2. the skills ----------------------------------------------------------------------------------------------------------


def proven(sid, p):
    """"" when P's answer holds, else what is wrong."""
    kind = p.proof[0]
    if kind == "syllogism":
        _, ps, concl, valid, t = p.proof
        some, full = worlds_against(ps, concl, 3)
        if valid and some: return "called valid, and a world breaks it"
        if not valid and not full: return "called invalid, and no world with every term in it breaks it"
        if p.lines != [sentence(x, t) for x in ps] or p.so != sentence(concl, t): return "what is shown isn't what was decided"
        if p.right != (0 if valid else 1): return "the choice"
    elif kind == "pick":
        _, ps, cands, right, t = p.proof
        n = 1 + max(max(s.s, s.p) for s in ps)
        if p.lines != [sentence(x, t) for x in ps] or right != p.right: return "what is shown isn't what was decided"
        if [c for c in p.choices[:len(cands)]] != [sentence(c, t) if c else p.choices[i] for i, c in enumerate(cands)]: return "the choices shown"
        ends = (0, n - 1)
        for i, c in enumerate(cands):
            if c is None: continue
            some, full = worlds_against(ps, c, n)
            if i == right and some: return "the right choice doesn't follow"
            if i != right and not full: return "a wrong choice follows (%s)" % (c,)
        if cands[right] is None:
            for f in "AEIO":
                for a, b in (ends, ends[::-1]):
                    if not worlds_against(ps, en.Stmt(f, a, b), n)[1]: return "something follows: %s" % (en.Stmt(f, a, b),)
    elif kind == "sound":
        _, ps, concl, t, k = p.proof
        some, full = worlds_against(ps, concl, 3)
        truths = [true_of_things(s, t) for s in ps]
        want = 2 if full else 0 if (not some and all(truths)) else 1 if not some else -1
        if want != k: return "valid: %s, premises %s, called %s" % (not some, truths, skills.SOUND[k])
        if k == 0 and not true_of_things(concl, t): return "sound with a false conclusion"
        if any({t[s.s], t[s.p]} in bank.SKIP for s in ps + [concl]): return "a pair the bank says to skip"
        if p.lines != [sentence(x, t) for x in ps] or p.so != sentence(concl, t) or p.right != k: return "what is shown isn't what was decided"
    elif kind == "equiv":
        _, f, options, right = p.proof
        same = [all(table_value(f, e) == table_value(g, e) for e in all_rows(f, g)) for g in options]
        if same != [i == right for i in range(len(options))]: return "the same as it: %s" % same
    elif kind == "form":
        _, ps, concl, valid = p.proof
        slow = [e for e in all_rows(concl, *ps) if all(table_value(x, e) for x in ps) and not table_value(concl, e)]
        if valid != (not slow): return "called %s, rows against it: %d" % (valid, len(slow))
    elif kind == "truth":
        _, f, env, v = p.proof
        if table_value(f, env) != v or p.right != (0 if v else 1): return "its value"
    elif kind == "cards":
        _, order, said, faces = p.proof
        want = " and ".join(faces[i] for i in sorted((order.index("p"), order.index("nq"))))
        if said != want: return "turn %s, not %s" % (want, said)
    elif kind == "needs":
        _, ab, ba, right = p.proof
        if right != {(True, False): 0, (False, True): 1, (True, True): 2, (False, False): 3}[(ab, ba)]: return "the word"
    elif kind == "ifthen":
        _, form, right = p.proof
        want = {"mp": 0, "mt": 1, "ac": 2, "da": 2}[form] if sid == "ev-ifthen" else ["mp", "mt", "ac", "da"].index(form)
        if right != want: return "the pattern"
        if sid == "ev-ifthen" and (p.choices[2] != skills.NOTHING): return "the last choice"
    return ""


for sk in skills.SKILLS:
    t0, bad, rights = time.monotonic(), [], set()
    for i in range(N):
        p = skills.make(sk.id, i)
        why = ""
        if len(set(p.choices)) != len(p.choices) or not (0 <= p.right < len(p.choices)) or not (2 <= len(p.choices) <= 4): why = "its choices: %s" % p.choices
        elif not p.steps or not p.question or not (p.lines or p.so): why = "nothing to show"
        elif p.pick(p.right) != (True, "") or any(p.pick(j)[0] for j in range(len(p.choices)) if j != p.right): why = "pick()"
        elif p.right in p.why: why = "a reason against the right choice"
        elif any(ord(ch) > 126 for s in p.steps for ch in s.words): why = "a letter the board's TeX may not have: %r" % [s.words for s in p.steps]
        else: why = proven(sk.id, p)
        if why: bad.append((i, why))
        rights.add(p.right)
    check("%-14s %-20s %-18s %d draws, %.1f s" % (sk.id, skills.LEVELS[sk.level], sk.title, N, time.monotonic() - t0), not bad, bad[:3])
    if len(rights) < 2: check("%s: the right choice isn't always in one place" % sk.id, False, rights)

# ---- 3. the bank ----------------------------------------------------------------------------------------------------------------

n_by = {k: sum(1 for f, _t, _w in bank.PASSAGES if f == k) for k in bank.FALLACIES}
check("every fallacy has three passages or more", all(n >= 3 for n in n_by.values()) and all(f in bank.FALLACIES for f, _t, _w in bank.PASSAGES), n_by)
check("the small world's kinds", all(k in bank.KINDS for ks in bank.THINGS.values() for k in ks) and all(s <= set(bank.KINDS) for s in bank.SKIP))
check("skill titles fit a header (16 letters)", all(len(s.title) <= 16 for s in skills.SKILLS), [s.title for s in skills.SKILLS if len(s.title) > 16])

# ---- 4, 5. the explanations and the lessons on the board ---------------------------------------------------------------------------------------------

t0, bad, n = time.monotonic(), [], 0
aspect = (1024 - 88 - 4) / 758   # (study.BOX)
for sk in skills.SKILLS:
    for i in range(8):
        sc = scene.Scene(aspect=aspect).run(board.solution_code(skills.make(sk.id, i)))
        n += 1
        if sc.errors or sc.warnings: bad.append((sk.id, i, sc.errors[:2], sc.warnings[:2]))
check("%d explanations run on the board, nothing off it (%.0f s)" % (n, time.monotonic() - t0), not bad, bad[:3])

ld, bad, n = f"{ROOT}/pyapps/logic/lessons", [], 0
for f in sorted(os.listdir(ld)):
    if not f.endswith(".py"): continue
    src = open(f"{ld}/{f}").read()
    sc = scene.Scene(aspect=(1024 - 88 - 4 - 170) / 758).run(src)   # (study.BOX_CAP)
    caps = [fr.caption for fr in sc.frames if fr.caption]
    n += 1
    if sc.errors or sc.warnings: bad.append((f, sc.errors[:2], sc.warnings[:2]))
    if not src.startswith("# title:") or "\n# line:" not in src[:200]: bad.append((f, "no title and line"))
    if not os.path.exists(f"{ld}/{f[:-3]}.json"): bad.append((f, "no card: tools/math-lessons.py logic"))
    long = [c for c in caps if len(c) > 105]   # (the caption strip holds three lines: sceneplay.draw_caption)
    if long: bad.append((f, "a caption too long to show whole", long[0]))
check("%d lessons run, each caption short enough to show whole, each with its card" % n, n >= 4 and not bad, bad[:3])
sys.path.insert(0, f"{ROOT}/pyapps/logic")
import ask  # noqa: E402
check("Ask's instructions carry a whole lesson as their example", "self.add_subcaption" in ask.system() and "{example}" not in ask.system())

# ---- 6. by taps ---------------------------------------------------------------------------------------------------------------------

s = Slate("logic:problem:sy-follows:2", host)   # (No vooms are tibbles. All toves are vooms. So: No toves are tibbles: it follows)
prog = f"{s.home}/logic/progress.json"


def stat():
    try: return json.load(open(prog)).get("sy-follows", {})
    except (OSError, ValueError): return {}


def applog():
    try: return open(f"{s.home}/logs/pyapp-logic.txt").read()
    except OSError: return ""


def scene_made(): return "scene:" in applog() and "errors: []" in applog()


try:
    p = skills.make("sy-follows", 2)
    check("the problem the taps answer follows", p.right == 0 and p.choices[0] == "It follows", (p.right, p.choices))
    at = s.find("It follows")
    s.tap(*at); s.wait_for(lambda: stat().get("tries"), 3)
    check("a right answer counts", stat() == {"streak": 1, "best": 1, "right": 1, "tries": 1}, stat())
    s.tap(*at)                                # the same place (answered: the choices are gone, nothing counts twice)
    check("… once", stat().get("tries") == 1, stat())
    s.press("Show me why"); s.wait_for(scene_made, 6)
    log = applog()
    check("Show me why opens the board, its scene made with no error", "scene:" in log and "errors: []" in log and "Traceback" not in log, log[-300:])
    s.back()                                  # to the problem
    s.press("Next problem")                   # another one, unanswered
    s.press("It follows"); s.wait_for(lambda: stat().get("tries", 0) >= 2, 3)   # (right or wrong, it is counted)
    st = stat()
    check("the next problem counts too", st.get("tries") == 2 and st.get("best", 0) >= 1 and st.get("streak") in (0, 2), st)
finally:
    s.close()
s = Slate("logic", host)
try:
    s.press("Practice")
    s.press_id(FIRST_ROW); s.wait_sees("Streak")   # its first skill
    shot = f"{s.tmp}/p.png"
    s.shot(shot)
    check("Home, Practice, a skill: a problem opens with no error", s.sees("Streak") and os.path.getsize(shot) > 8000 and "Traceback" not in applog(), applog()[-300:])
    s.back(); s.back()
    s.press("Lessons"); s.wait_sees("Ask")
    s.press_id(FIRST_CARD); s.wait_for(scene_made, 8)   # the lesson is drawn (no voice here: no grant, no Wi-Fi)
    log = applog()
    check("Lessons, a card: the lesson's scene is made with no error", "scene:" in log and "errors: []" in log and "Traceback" not in log, log[-300:])
finally:
    s.close()
print("%d checks passed" % len(oks) if all(oks) else "NOT as expected")
sys.exit(0 if all(oks) else 1)
