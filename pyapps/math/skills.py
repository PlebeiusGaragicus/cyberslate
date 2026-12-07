"""
skills.py — the Math app's practice problems: each skill a template that makes a problem *and* its worked solution from
the same random numbers (Khan Academy's khan-exercises idea, written fresh: docs/proposal-practice.md), so the solution
shown is right by construction. No model solves anything here.

    p = make("hs-both-sides", seed)     # a Problem: question, the problem's TeX parts, answer, choices, steps
    p.check("7/2")                      # (True, "") or (False, why: a usual mistake's words, or "")
    solution_code(p, hints=False)       # the steps as a scene (py/scene.py): the problem's line at the top, each step's
                                        # sentence beside the line it gives, a copy of the line above flying down to it

A step is a sentence and the line it gives: TeX parts, one of them "=" (the lines' = stand one under another), so
TransformMatchingTex moves the parts two lines share. tools/math-test.py draws every skill 1,000 times: the answer
put back in, the choices distinct, the solution's scene made with no error.
"""
from fractions import Fraction
import math
import random
import re
import zlib

LEVELS = ["Middle school", "High school", "College"]


# ---- formatting: numbers and terms as TeX parts ---------------------------------------------------------------------

def tex(v) -> str:
    """A number as TeX: 3, -3, \\frac{3}{2}, -\\frac{3}{2}."""
    v = Fraction(v)
    if v.denominator == 1: return str(v.numerator)
    return ("-" if v < 0 else "") + "\\frac{%d}{%d}" % (abs(v.numerator), v.denominator)


def plain(v) -> str:
    """A number as typed: 3, -3, 3/2, -3/2."""
    v = Fraction(v)
    return str(v.numerator) if v.denominator == 1 else "%d/%d" % (v.numerator, v.denominator)


def said(v) -> str:
    """A number in a sentence: 3, minus 3, 3/2."""
    v = Fraction(v)
    s = plain(abs(v))
    return ("minus " if v < 0 else "") + s


def coef(a, var="x") -> str:
    """a·x as one part: x, -x, 3x, -3x, \\frac{1}{2}x."""
    a = Fraction(a)
    if a == 1: return var
    if a == -1: return "-" + var
    return tex(a) + var


def lin(a, b, var="x") -> list:
    """ax + b as parts: ["3x", "+", "5"], ["3x", "-", "5"], ["5"], ["x"]."""
    a, b = Fraction(a), Fraction(b)
    if a == 0: return [tex(b)]
    out = [coef(a, var)]
    if b > 0: out += ["+", tex(b)]
    elif b < 0: out += ["-", tex(-b)]
    return out


def side(*parts) -> list:
    out = []
    for p in parts: out += p if isinstance(p, list) else [p]
    return out


class Step:
    """A sentence, and the line it gives (parts, `eq` the index of its "=")."""
    def __init__(self, words: str, parts: list, eq: int = -1):
        self.words, self.parts = words, [str(p) for p in parts]
        self.eq = eq if eq >= 0 else (self.parts.index("=") if "=" in self.parts else 0)


def line(left: list, right: list) -> tuple:
    """left = right as (parts, index of =)."""
    return left + ["="] + right, len(left)


class Problem:
    """A problem made by a skill. kind: "num" (a number), "pair" ((x, y) in order), "set" (roots, any order)."""
    def __init__(self, skill, question, parts, answer, steps, kind="num", eq=-1, choices=(), wrong=None,
                 answer_tex="", var="x", ask=""):
        self.skill, self.question = skill, question
        self.parts = [str(p) for p in parts]
        self.eq = eq if eq >= 0 else (self.parts.index("=") if "=" in self.parts else 0)
        self.answer, self.kind, self.steps = answer, kind, steps
        self.var = var
        self.ask = ask or {"num": "%s = ?" % var, "pair": "(x, y) = ?", "set": "x = ? (both)"}[kind]
        self.answer_tex = answer_tex or self.show(answer)
        self.wrong = wrong or {}
        self.choices, self.right = self._choices(list(choices))

    def show(self, v) -> str:
        """A value as TeX, as an answer reads."""
        if self.kind == "pair": return "(%s, %s)" % (tex(v[0]), tex(v[1]))
        if self.kind == "set": return ",\\ ".join("%s = %s" % (self.var, tex(x)) for x in sorted(v))
        return "%s = %s" % (self.var, tex(v)) if self.var else tex(v)

    def _choices(self, near):
        """Four answers to pick from as TeX: the right one, the usual mistakes, then numbers nearby."""
        r = random.Random(zlib.crc32(self.answer_tex.encode()))   # (the same problem, the same order: never hash(), which differs by run)
        vals = [self.answer]
        for v in list(self.wrong.keys()) + near:
            if len(vals) >= 4: break
            if v not in vals and _ok(v): vals.append(v)
        k = 1
        while len(vals) < 4 and k < 40:
            v = _nudge(self.answer, k, self.kind, r)
            if v not in vals: vals.append(v)
            k += 1
        r.shuffle(vals)
        return [self.show(v) for v in vals], vals.index(self.answer)

    def check(self, typed: str):
        """(right?, why: the mistake's words when it is a usual one, else "")."""
        v = parse(typed, self.kind)
        if v is None: return False, "That isn't a %s I can read." % {"num": "number", "pair": "pair like (2, -1)", "set": "pair of numbers"}[self.kind]
        if self.kind == "set": ok = sorted(v) == sorted(self.answer)
        else: ok = v == self.answer
        if ok: return True, ""
        key = tuple(sorted(v)) if self.kind == "set" else v
        for w, why in self.wrong.items():
            if (tuple(sorted(w)) if self.kind == "set" else w) == key: return False, why
        return False, ""

    def pick(self, i: int):
        """A choice tapped: (right?, why)."""
        if i == self.right: return True, ""
        return False, ""   # (the reason, if it is a usual mistake: the screen asks check() with the value)


def _ok(v):
    try:
        if isinstance(v, tuple): return all(abs(Fraction(x)) < 10000 for x in v)
        return abs(Fraction(v)) < 10000
    except (TypeError, ValueError): return False


def _nudge(ans, k, kind, r):
    d = [1, -1, 2, -2, 3, -3, 5, -5][k % 8] * (1 + k // 8)
    if kind == "pair": return (ans[0] + (d if k % 2 else 0), ans[1] + (0 if k % 2 else d))
    if kind == "set": return tuple(sorted((ans[0] + d, ans[1] - d)))
    return Fraction(ans) + d


# ---- reading an answer: typed or said --------------------------------------------------------------------------------

WORDS = {"zero": 0, "one": 1, "two": 2, "three": 3, "four": 4, "five": 5, "six": 6, "seven": 7, "eight": 8, "nine": 9,
         "ten": 10, "eleven": 11, "twelve": 12, "thirteen": 13, "fourteen": 14, "fifteen": 15, "sixteen": 16,
         "seventeen": 17, "eighteen": 18, "nineteen": 19, "twenty": 20, "thirty": 30, "forty": 40, "fifty": 50,
         "sixty": 60, "seventy": 70, "eighty": 80, "ninety": 90, "hundred": 100}
PARTS = {"half": 2, "halves": 2, "third": 3, "thirds": 3, "quarter": 4, "quarters": 4, "fourth": 4, "fourths": 4,
         "fifth": 5, "fifths": 5, "sixth": 6, "sixths": 6, "seventh": 7, "sevenths": 7, "eighth": 8, "eighths": 8,
         "ninth": 9, "ninths": 9, "tenth": 10, "tenths": 10}


def spoken(s: str) -> str:
    """Words as a dictation gives them ("x equals negative three halves") → "x = -3/2"."""
    s = s.lower().replace("−", "-")
    s = re.sub(r"\b(minus|negative)\s+", "-", s)
    s = re.sub(r"\b(equals|is equal to|is)\b", "=", s)
    s = re.sub(r"\b(over|divided by)\b", "/", s)
    s = re.sub(r"\band\b", ",", s)
    s = re.sub(r"\bpoint\b", ".", s)

    def num_words(m):
        ws, total, cur = m.group(0).split(), 0, 0
        for w in ws:
            v = WORDS[w]
            if v == 100: cur = max(1, cur) * 100
            else: cur += v
        return str(total + cur)
    s = re.sub(r"\b(?:%s)(?:[\s-]+(?:%s))*\b" % ("|".join(WORDS), "|".join(WORDS)), lambda m: num_words(m).replace("-", " "), s)
    s = re.sub(r"(\d+)\s*(%s)\b" % "|".join(PARTS), lambda m: "%s/%d" % (m.group(1), PARTS[m.group(2)]), s)
    s = re.sub(r"\ba\s+(half|third|quarter|fourth|fifth)\b", lambda m: "1/%d" % PARTS[m.group(1)], s)
    return s


def _num(t: str):
    t = t.strip().replace(" ", "")
    if not t: return None
    try:
        if "/" in t:
            a, b = t.split("/", 1)
            return Fraction(Fraction(a), Fraction(b))
        return Fraction(t)
    except (ValueError, ZeroDivisionError): return None


def parse(typed: str, kind: str):
    """A typed (or said) answer → its value: a Fraction, a pair, or a pair of roots; None when it can't be read."""
    s = spoken(str(typed or "")).replace("−", "-").replace("÷", "/")
    s = re.sub(r"[a-z]\s*=", "", s)               # (x = 3, y = 2: the names go)
    s = re.sub(r"\bor\b", ",", s)
    s = s.strip().strip(".").strip("()[]{} ")
    nums = [p for p in re.split(r"[,;]|\s{2,}", s) if p.strip()]
    if kind == "num":
        return _num(nums[0]) if len(nums) == 1 else None
    vals = [_num(p) for p in nums]
    if len(vals) != 2 or None in vals: return None
    return tuple(vals) if kind == "pair" else tuple(sorted(vals))


# ---- the skills ----------------------------------------------------------------------------------------------------

SKILLS = []   # (id, level, unit, title, maker)


def skill(id, level, unit, title):
    def wrap(fn):
        SKILLS.append((id, level, unit, title, fn))
        return fn
    return wrap


def by_id(id):
    return next(s for s in SKILLS if s[0] == id)


def make(id, seed=None):
    """A problem of skill ID (the same SEED, the same problem)."""
    r = random.Random(seed)
    fn = by_id(id)[4]
    for _ in range(200):
        p = fn(r)
        if p is not None: p.skill, p.seed = id, seed; return p
    raise RuntimeError("skill %s: no problem in 200 draws" % id)


def nz(r, lo, hi, other_than=()):
    while True:
        v = r.randint(lo, hi)
        if v != 0 and v not in other_than: return v


# -- middle school

@skill("ms-one-step-add", 0, "Equations", "One step: add or subtract")
def _(r):
    a, x = nz(r, -15, 15), r.randint(-12, 15)
    b = x + a
    p, e = line(lin(1, a), [tex(b)])
    move = "Take %d away from both sides" % a if a > 0 else "Add %d to both sides" % -a
    steps = [Step(move + ", so x is on its own.", *line(["x"], [tex(b), "-" if a > 0 else "+", tex(abs(a))])),
             Step("Work out the right side.", *line(["x"], [tex(x)]))]
    return Problem(None, "Solve for $x$", p, Fraction(x), steps, eq=e, wrong={Fraction(b + a): "The %d went the wrong way: undo it with the opposite." % a})


@skill("ms-one-step-mul", 0, "Equations", "One step: multiply or divide")
def _(r):
    a, x = nz(r, -9, 12, (1,)), nz(r, -9, 12)
    b = a * x
    p, e = line([coef(a)], [tex(b)])
    steps = [Step("x is multiplied by %s: divide both sides by %s." % (said(a), said(a)), *line(["x"], ["\\frac{%s}{%s}" % (tex(b), tex(a))])),
             Step("Work out the division.", *line(["x"], [tex(x)]))]
    return Problem(None, "Solve for $x$", p, Fraction(x), steps, eq=e, wrong={Fraction(b * a): "Multiplied instead of divided: undo times %s by dividing." % said(a), Fraction(-x): "Check the sign: a minus divided by a minus is a plus."})


@skill("ms-two-step", 0, "Equations", "Two steps: ax + b = c")
def _(r):
    a, b, x = nz(r, -9, 9, (1, -1)), nz(r, -15, 15), r.randint(-9, 12)
    c = a * x + b
    p, e = line(lin(a, b), [tex(c)])
    move = "Take %d away from both sides" % b if b > 0 else "Add %d to both sides" % -b
    steps = [Step(move + ", to leave the x term alone.", *line([coef(a)], [tex(c), "-" if b > 0 else "+", tex(abs(b))])),
             Step("Work out the right side.", *line([coef(a)], [tex(c - b)])),
             Step("Divide both sides by %s." % said(a), *line(["x"], ["\\frac{%s}{%s}" % (tex(c - b), tex(a))])),
             Step("That leaves x.", *line(["x"], [tex(x)]))]
    return Problem(None, "Solve for $x$", p, Fraction(x), steps, eq=e,
                   wrong={Fraction(c + b, a): "The %d moved with the wrong sign." % b, Fraction(c - b): "Don't forget to divide by %s at the end." % said(a),
                          Fraction(c, a) - b: "Undo the adding before the multiplying: subtract %d first." % b})


@skill("ms-proportion", 0, "Ratios & percents", "Proportions")
def _(r):
    b = r.randint(2, 9); k = r.randint(2, 6); a = r.randint(1, 3 * b)
    c = b * k
    x = Fraction(a * c, b)
    if x.denominator != 1: return None
    p, e = line(["\\frac{%d}{%d}" % (a, b)], ["\\frac{x}{%d}" % c])
    steps = [Step("Multiply both sides by %d, to get x on its own." % c, *line(["\\frac{%d}{%d}" % (a, b), "\\cdot", str(c)], ["x"])),
             Step("%d divided by %d is %d; times %d." % (c, b, k, a), *line([str(a), "\\cdot", str(k)], ["x"])),
             Step("Multiply.", *line([tex(x)], ["x"]))]
    return Problem(None, "Solve for $x$", p, x, steps, eq=e, wrong={Fraction(a * b, c): "Cross-multiply the right way: %d times %d, over %d." % (a, c, b)})


@skill("ms-percent", 0, "Ratios & percents", "Percent of a number")
def _(r):
    pc = r.choice([5, 10, 15, 20, 25, 30, 40, 50, 60, 75, 80, 120, 150])
    n = r.choice([20, 40, 60, 80, 120, 160, 200, 240, 300, 360, 400, 500])
    x = Fraction(pc * n, 100)
    if x.denominator != 1: return None
    p, e = line(["x"], ["%d\\%%" % pc, "\\text{ of }", str(n)])
    steps = [Step("Percent means out of a hundred: %d%% is %d over 100." % (pc, pc), *line(["x"], ["\\frac{%d}{100}" % pc, "\\cdot", str(n)])),
             Step("%d divided by 100 is %s." % (n, plain(Fraction(n, 100))), *line(["x"], [str(pc), "\\cdot", tex(Fraction(n, 100))])),
             Step("Multiply.", *line(["x"], [tex(x)]))]
    return Problem(None, "What is %d%% of %d?" % (pc, n), p, x, steps, eq=e, wrong={Fraction(pc * n): "Divide by 100: a percent is out of a hundred."})


@skill("ms-negatives", 0, "Integers", "Negative numbers")
def _(r):
    a, b, c = nz(r, -9, 9), nz(r, -9, 9), nz(r, -12, 12)
    v = a * b - c
    p, e = line(["x"], ["(%d)" % a if a < 0 else str(a), "\\cdot", "(%d)" % b if b < 0 else str(b), "-", "(%d)" % c if c < 0 else str(c)])
    sign = "A minus times a minus is a plus" if a < 0 and b < 0 else "A minus times a plus is a minus" if a * b < 0 else "Multiply first"
    steps = [Step(sign + ": %s." % said(a * b), *line(["x"], [str(a * b), "-", "(%d)" % c if c < 0 else str(c)])),
             Step("Taking away %s is adding %d." % (said(c), -c) if c < 0 else "Subtract.", *line(["x"], [str(a * b), "+" if c < 0 else "-", str(abs(c))])),
             Step("Work it out.", *line(["x"], [str(v)]))]
    return Problem(None, "Work it out", p, Fraction(v), steps, eq=e, wrong={Fraction(-a * b - c): "Check the sign of %d times %d." % (a, b), Fraction(a * b + c): "Taking away %s: mind the sign." % said(c)})


# -- high school

@skill("hs-both-sides", 1, "Linear equations", "Variables on both sides")
def _(r):
    a, c = r.sample([n for n in range(-9, 10) if n not in (0,)], 2)
    if abs(a - c) < 2: return None
    b, d = nz(r, -12, 12), nz(r, -12, 12)
    x = Fraction(d - b, a - c)
    if x.denominator > 4: return None
    p, e = line(lin(a, b), lin(c, d))
    steps = [Step("Take %s away from both sides, so x is only on the left." % coef(c).replace("x", " x").strip(), *line(lin(a - c, b), [tex(d)])),
             Step(("Take %d away from both sides." % b) if b > 0 else ("Add %d to both sides." % -b), *line([coef(a - c)], [tex(d - b)])),
             Step("Divide both sides by %s." % said(a - c), *line(["x"], [tex(x)]))]
    if a - c == 1: steps.pop()
    return Problem(None, "Solve for $x$", p, x, steps, eq=e,
                   wrong={**({Fraction(d - b, a + c): "Take the x term away; adding it doesn't remove it."} if a + c else {}),
                          Fraction(d + b, a - c): "The %d changes sign when it moves." % b})


@skill("hs-brackets", 1, "Linear equations", "Equations with brackets")
def _(r):
    a, b = nz(r, 2, 6), nz(r, -8, 8)
    c, d = nz(r, -6, 9, (a,)), nz(r, -15, 15)
    if a == c: return None
    x = Fraction(d - a * b, a - c)
    if x.denominator != 1 or abs(x) > 20: return None
    inner = "(x+%d)" % b if b > 0 else "(x-%d)" % -b
    p, e = line(["%d%s" % (a, inner)], lin(c, d))
    steps = [Step("Multiply out the brackets: %d times x is %dx, %d times %s is %s." % (a, a, a, said(b), said(a * b)), *line(lin(a, a * b), lin(c, d))),
             Step("Take %s away from both sides, so x is only on the left." % coef(c), *line(lin(a - c, a * b), [tex(d)])),
             Step(("Take %d away from both sides." % (a * b)) if a * b > 0 else ("Add %d to both sides." % -(a * b)), *line([coef(a - c)], [tex(d - a * b)])),
             Step("Divide both sides by %s." % said(a - c), *line(["x"], [tex(x)]))]
    if a - c == 1: steps.pop()
    return Problem(None, "Solve for $x$", p, x, steps, eq=e, wrong={Fraction(d - b, a - c): "Multiply %s by %d too: the bracket's every term." % (said(b), a)})


@skill("hs-slope", 1, "Lines", "Slope from two points")
def _(r):
    x1, y1 = r.randint(-6, 6), r.randint(-6, 6)
    x2, y2 = r.randint(-6, 6), r.randint(-6, 6)
    if x1 == x2: return None
    m = Fraction(y2 - y1, x2 - x1)
    if m.denominator > 5: return None
    p, e = line(["m"], ["?"])
    q = "Find the slope through $(%d, %d)$ and $(%d, %d)$" % (x1, y1, x2, y2)

    def par(v): return "(%d)" % v if v < 0 else str(v)
    steps = [Step("Slope is rise over run: the change in y over the change in x.", *line(["m"], ["\\frac{y_2 - y_1}{x_2 - x_1}"])),
             Step("Put in the points.", *line(["m"], ["\\frac{%d - %s}{%d - %s}" % (y2, par(y1), x2, par(x1))])),
             Step("Work out the top and the bottom.", *line(["m"], ["\\frac{%d}{%d}" % (y2 - y1, x2 - x1)])),
             Step("Simplify.", *line(["m"], [tex(m)]))]
    return Problem(None, q, ["(%d, %d)" % (x1, y1), ",\\ ", "(%d, %d)" % (x2, y2)], m, steps, var="m", eq=0,
                   wrong={Fraction(x2 - x1, y2 - y1) if y2 != y1 else Fraction(99): "Upside down: rise (y) goes on top.", -m: "The order: subtract both in the same order."})


@skill("hs-system", 1, "Systems", "Two equations: elimination")
def _(r):
    x, y = r.randint(-6, 8), r.randint(-6, 8)
    a = nz(r, 1, 4); b = nz(r, 1, 4)
    s1, s2 = a * x + b * y, a * x - b * y
    sys_tex = "\\begin{aligned} %s &= %d \\\\ %s &= %d \\end{aligned}" % ("".join(lin(a, 0)) + " + " + coef(b, "y"), s1,
                                                                         "".join(lin(a, 0)) + " - " + coef(b, "y"), s2)
    steps = [Step("Add the two equations: the y terms cancel.", *line([coef(2 * a)], [tex(s1 + s2)])),
             Step("Divide both sides by %d." % (2 * a), *line(["x"], [tex(x)])),
             Step("Put x = %d into the first: %s + %s = %d." % (x, said(a * x), coef(b, "y"), s1), *line([coef(b, "y")], [tex(s1), "-" if a * x >= 0 else "+", tex(abs(a * x))])),
             Step("Work it out.", *line(["y"], [tex(y)]))]
    if b == 1: steps[-1].words = "Work out the right side."
    else: steps[-1].words = "Work out the right side, then divide by %d." % b
    return Problem(None, "Solve the system", [sys_tex], (Fraction(x), Fraction(y)), steps, kind="pair", eq=0,
                   wrong={(Fraction(y), Fraction(x)): "x first, then y."})


@skill("hs-factor", 1, "Quadratics", "Solve by factoring")
def _(r):
    p1, p2 = r.randint(-9, 9), r.randint(-9, 9)
    if p1 == p2: return None
    b, c = -(p1 + p2), p1 * p2
    left = ["x^2"] + (["+", coef(b)] if b > 0 else ["-", coef(-b)] if b < 0 else []) + (["+", str(c)] if c > 0 else ["-", str(-c)] if c < 0 else [])
    p, e = line(left, ["0"])

    def fac(q): return "x" if q == 0 else "(x-%d)" % q if q > 0 else "(x+%d)" % -q
    steps = [Step("Find two numbers that multiply to %s and add to %s: %s and %s." % (said(c), said(b), said(-p1), said(-p2)), *line([fac(p1) + fac(p2)], ["0"])),
             Step("A product is zero when one of its factors is zero.", ["x - %s" % tex(p1) if p1 >= 0 else "x + %s" % tex(-p1), "=", "0", "\\text{ or }", "x - %s" % tex(p2) if p2 >= 0 else "x + %s" % tex(-p2), "=", "0"], 1),
             Step("Solve each one.", ["x", "=", tex(p1), "\\text{ or }", "x", "=", tex(p2)], 1)]
    return Problem(None, "Solve for $x$", p, tuple(sorted((Fraction(p1), Fraction(p2)))), steps, kind="set", eq=e,
                   wrong={tuple(sorted((Fraction(-p1), Fraction(-p2)))): "The signs flip: x - 3 = 0 gives x = 3, not -3."})


@skill("hs-quadratic-formula", 1, "Quadratics", "The quadratic formula")
def _(r):
    a = r.choice([1, 2, 3]); p1, p2 = Fraction(r.randint(-6, 6), a), Fraction(r.randint(-6, 6))
    if p1 == p2: return None
    b, c = -a * (p1 + p2), a * p1 * p2
    if b.denominator != 1 or c.denominator != 1: return None
    b, c = int(b), int(c)
    D = b * b - 4 * a * c
    left = [coef(a, "x^2")] + (["+", coef(b)] if b > 0 else ["-", coef(-b)] if b < 0 else []) + (["+", str(c)] if c > 0 else ["-", str(-c)] if c < 0 else [])
    p, e = line(left, ["0"])
    sq = int(math.isqrt(D))
    steps = [Step("Here a = %d, b = %d, c = %d. The formula:" % (a, b, c), *line(["x"], ["\\frac{-b \\pm \\sqrt{b^2 - 4ac}}{2a}"])),
             Step("Put them in.", *line(["x"], ["\\frac{%d \\pm \\sqrt{%d - %d}}{%d}" % (-b, b * b, 4 * a * c, 2 * a)])),
             Step("Under the root: %d, whose root is %d." % (D, sq), *line(["x"], ["\\frac{%d \\pm %d}{%d}" % (-b, sq, 2 * a)])),
             Step("Plus gives one answer, minus the other.", ["x", "=", tex(Fraction(-b + sq, 2 * a)), "\\text{ or }", "x", "=", tex(Fraction(-b - sq, 2 * a))], 1)]
    return Problem(None, "Solve for $x$", p, tuple(sorted((p1, p2))), steps, kind="set", eq=e,
                   wrong={tuple(sorted((Fraction(b + sq, 2 * a), Fraction(b - sq, 2 * a)))): "The formula starts with minus b."})


@skill("hs-exponents", 1, "Exponents", "Exponent rules")
def _(r):
    a, b, c = r.randint(2, 9), r.randint(2, 9), r.randint(1, 9)
    n = a + b - c
    p, e = line(["\\frac{x^{%d} \\cdot x^{%d}}{x^{%d}}" % (a, b, c)], ["x^{n}"])
    steps = [Step("Multiplying powers of x adds the exponents: %d + %d = %d." % (a, b, a + b), *line(["\\frac{x^{%d}}{x^{%d}}" % (a + b, c)], ["x^{n}"])),
             Step("Dividing subtracts them: %d − %d = %d." % (a + b, c, n), *line(["x^{%d}" % n], ["x^{n}"])),
             Step("So n is %s." % said(n), *line(["n"], [str(n)]))]
    return Problem(None, "Find $n$", p, Fraction(n), steps, var="n", eq=e,
                   wrong={Fraction(a * b - c): "Multiplying powers adds the exponents (it doesn't multiply them).", Fraction(a + b + c): "Dividing subtracts the exponent below."})


# -- college

@skill("co-derivative", 2, "Calculus", "Derivative at a point")
def _(r):
    a, n = nz(r, -5, 5), r.randint(2, 4)
    b, k = nz(r, -9, 9), r.randint(-3, 3)
    v = a * n * k ** (n - 1) + b
    f = "".join(lin(a, 0, "x^{%d}" % n)) + ("+" if b > 0 else "-") + coef(abs(b))
    p, e = line(["f(x)"], [f])
    steps = [Step("The power rule: x to the n becomes n times x to the n minus 1.", *line(["f'(x)"], ["%s \\cdot %d x^{%d}" % (a, n, n - 1), "+" if b > 0 else "-", str(abs(b))])),
             Step("Tidy it up.", *line(["f'(x)"], [coef(a * n, "x^{%d}" % (n - 1)) if n > 2 else coef(a * n), "+" if b > 0 else "-", str(abs(b))])),
             Step("Put in x = %d." % k, *line(["f'(%d)" % k], ["%d \\cdot (%d)^{%d}" % (a * n, k, n - 1) if n > 2 else "%d \\cdot (%d)" % (a * n, k), "+" if b > 0 else "-", str(abs(b))])),
             Step("Work it out.", *line(["f'(%d)" % k], [str(v)]))]
    return Problem(None, "Find $f'(%d)$" % k, p, Fraction(v), steps, var="f'(%d)" % k, eq=e,
                   wrong={Fraction(a * k ** n + b * k): "That's f(%d): differentiate first." % k, Fraction(a * n * k ** (n - 1)): "The %s term's derivative is %s." % (coef(b), said(b))})


@skill("co-limit", 2, "Calculus", "Limits: factor and cancel")
def _(r):
    a = nz(r, -7, 7)
    v = 2 * a
    num = "x^2 - %d" % (a * a)
    den = "x - %d" % a if a > 0 else "x + %d" % -a
    p, e = line(["\\lim_{x \\to %d} \\frac{%s}{%s}" % (a, num, den)], ["L"])
    steps = [Step("Putting in x = %d gives 0 over 0: factor the top first." % a, *line(["\\lim_{x \\to %d} \\frac{(%s)(x %s %d)}{%s}" % (a, den, "+" if a > 0 else "-", abs(a), den)], ["L"])),
             Step("For x near %d (not at it), the (%s) cancels." % (a, den), *line(["\\lim_{x \\to %d} (x %s %d)" % (a, "+" if a > 0 else "-", abs(a))], ["L"])),
             Step("Now put in x = %d." % a, *line(["%d %s %d" % (a, "+" if a > 0 else "-", abs(a))], ["L"])),
             Step("So the limit is %s." % said(v), *line(["L"], [str(v)]))]
    return Problem(None, "Find the limit $L$", p, Fraction(v), steps, var="L", eq=e, wrong={Fraction(0): "0 over 0 isn't 0: it means simplify first.", Fraction(a): "After cancelling, it's x + %d at x = %d." % (a, a)})


@skill("co-integral", 2, "Calculus", "Definite integrals")
def _(r):
    n = r.randint(1, 3); b = r.randint(1, 4); c = r.randint(1, 6) * (n + 1)
    v = Fraction(c * b ** (n + 1), n + 1)
    p, e = line(["\\int_0^{%d} %d x^{%d} \\, dx" % (b, c, n) if n > 1 else "\\int_0^{%d} %d x \\, dx" % (b, c)], ["I"])
    steps = [Step("Raise the power by one and divide by the new power.", *line(["\\left[ \\frac{%d}{%d} x^{%d} \\right]_0^{%d}" % (c, n + 1, n + 1, b)], ["I"])),
             Step("Tidy the constant: %d over %d is %d." % (c, n + 1, c // (n + 1)), *line(["\\left[ %d x^{%d} \\right]_0^{%d}" % (c // (n + 1), n + 1, b)], ["I"])),
             Step("Top limit minus bottom limit.", *line(["%d \\cdot %d^{%d} - 0" % (c // (n + 1), b, n + 1)], ["I"])),
             Step("Work it out.", *line(["I"], [tex(v)]))]
    return Problem(None, "Find the integral $I$", p, v, steps, var="I", eq=e, wrong={Fraction(c * n * b ** (n - 1)): "That's the derivative: integrate instead (the power goes up)."})


@skill("co-geometric", 2, "Series", "Geometric series")
def _(r):
    a = r.randint(1, 9); k = r.randint(2, 5); sgn = r.choice([1, -1])
    q = Fraction(sgn, k)
    v = Fraction(a) / (1 - q)
    p, e = line(["\\sum_{n=0}^{\\infty} %d \\left(%s\\right)^n" % (a, tex(q))], ["S"])
    steps = [Step("A geometric series: first term a = %d, each term times r = %s." % (a, plain(q)), *line(["S"], ["\\frac{a}{1 - r}"])),
             Step("It adds up because r is between minus 1 and 1. Put them in.", *line(["S"], ["\\frac{%d}{1 - (%s)}" % (a, tex(q))])),
             Step("1 − (%s) is %s." % (plain(q), plain(1 - q)), *line(["S"], ["\\frac{%d}{%s}" % (a, tex(1 - q))])),
             Step("Divide.", *line(["S"], [tex(v)]))]
    return Problem(None, "Find the sum $S$", p, v, steps, var="S", eq=e, wrong={Fraction(a) / (1 + q): "It's 1 minus r on the bottom."})


# ---- the solution as a scene -----------------------------------------------------------------------------------------

def _q(s): return repr(s)


def solution_code(p: Problem, cover: bool = False) -> str:
    """The worked solution as a scene (py/scene.py), algebra-beside's layout: the problem's line at the top, each step's
    sentence written beside where its line will be, then a copy of the line above flying down to become it. A
    `self.next_slide()` after each step: the player stops there for Hint, goes straight on for Show me how. COVER: the
    question and the problem first, until Start."""
    out = ["EQ_X, NOTE_X, NOTE_W, FS = -1.3, 0.9, 2.95, 38",
           "def fit(m):",   # (a line wider than its column: moved left (its = out of line), then made smaller to fit)
           "    if m.get_right()[0] > NOTE_X - 0.25: m.shift(LEFT * (m.get_right()[0] - NOTE_X + 0.25))",
           "    if m.get_left()[0] < -3.85: m.scale_to_fit_width(NOTE_X - 0.25 + 3.85).align_to(RIGHT * (NOTE_X - 0.25), RIGHT)"]
    if cover:
        out += ["q = Tex(%s, font_size=40).shift(UP * 1.6)" % _q(p.question.replace("$x$", "$x$")),
                "pr = MathTex(%s, font_size=60)" % ", ".join(_q(s) for s in p.parts), "self.add(q, pr)", "self.next_slide()", "self.clear()"]
    out += ["l0 = MathTex(%s, font_size=FS).to_edge(UP, buff=0.5)" % ", ".join(_q(s) for s in p.parts),
            "l0.shift(RIGHT * (EQ_X - l0[%d].get_x()))" % p.eq,
            "fit(l0)",
            "self.play(Write(l0), run_time=1.2)",
            "prev, prev_note, prev_eq = l0, l0, %d" % p.eq]
    for i, s in enumerate(p.steps):
        out += ["l = MathTex(%s, font_size=FS)" % ", ".join(_q(x) for x in s.parts),
                "bottom = min(prev.get_bottom()[1], prev_note.get_bottom()[1])",
                "l.move_to(UP * (bottom - 0.45 - l.height / 2))",
                "l.shift(RIGHT * (prev[prev_eq].get_x() - l[%d].get_x()))" % s.eq,
                "fit(l)",
                "n = Paragraph(%s, width=NOTE_W, font_size=26)" % _q(s.words),
                "n.align_to(RIGHT * NOTE_X, LEFT).align_to(l, UP)",
                "self.play(Write(n), run_time=1.2)",
                "self.wait(1.2)",
                "self.play(TransformMatchingTex(prev.copy(), l, fade_transform_mismatches=True, morph_delay=0.35), run_time=2.2)",
                "prev, prev_note, prev_eq = l, n, %d" % s.eq]
        if i == len(p.steps) - 1: out += ["self.play(Create(SurroundingRectangle(l, buff=0.14)))"]
        out += ["self.next_slide()"]
    return "\n".join(out) + "\n"
