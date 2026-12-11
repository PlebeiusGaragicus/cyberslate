"""
engine.py — Logic's two deciders: what makes a problem's answer right by construction (2026-12-11). No model, no slate.

Statements about kinds of things ("All wugs are toves"): a Stmt, its terms numbers. counterexample() looks for a world
where the premises are true and the conclusion false; None means there is none: the conclusion follows.

    ps = [Stmt("A", 1, 2), Stmt("A", 0, 1)]            # All M are P. All S are M.   (terms: 0 S, 1 M, 2 P)
    follows(ps, Stmt("A", 0, 2), 3)                     # True: All S are P
    counterexample(ps, Stmt("A", 2, 0), 3, True)        # [4, 7]: a P that is neither S nor M, and one that is all three

Statements joined by not, and, or, if (letters P, Q, R): a formula is a nested tuple, made by V, Not, And, Or, If, Iff.

    f = If(V("P"), V("Q"))
    words(f)                                            # "if P then Q"
    equivalent(f, Or(Not(V("P")), V("Q")))              # True
    breaks([f, V("Q")], V("P"))                         # {"P": False, "Q": True}: the row where the form fails

tools/logic-test.py checks both against the slow way: every world, every row.
"""
from typing import NamedTuple

# ---- kinds of things: All, No, Some, Some…not ------------------------------------------------------------------------------

A, E, I, O = "A", "E", "I", "O"   # All S are P · No S are P · Some S are P · Some S are not P


class Stmt(NamedTuple):
    form: str   # A, E, I or O
    s: int      # its subject: a term's number
    p: int      # its predicate


def says(st: Stmt, terms: "list[str]") -> str:
    """The statement as a sentence, TERMS its plural names: "All wugs are toves." """
    s, p = terms[st.s], terms[st.p]
    return {A: "All %s are %s.", E: "No %s are %s.", I: "Some %s are %s.", O: "Some %s are not %s."}[st.form] % (s, p)


def universal(st: Stmt) -> bool: return st.form in (A, E)
def negative(st: Stmt) -> bool: return st.form in (E, O)


def negation(st: Stmt) -> Stmt:
    """What is true exactly when ST is false: All ↔ Some…not, No ↔ Some."""
    return Stmt({A: O, O: A, E: I, I: E}[st.form], st.s, st.p)


def converse(st: Stmt) -> Stmt: return Stmt(st.form, st.p, st.s)


def distributes(st: Stmt, term: int) -> bool:
    """ST says something about every one of TERM: the subject of All and No, the predicate of No and Some…not."""
    return (st.s == term and st.form in (A, E)) or (st.p == term and st.form in (E, O))


def _is(kind: int, term: int) -> bool: return bool(kind >> term & 1)


def allows(st: Stmt, kind: int) -> bool:
    """A universal statement lets a thing of KIND exist (KIND: a bit a term, set when the thing is one of them)."""
    if st.form == A: return not (_is(kind, st.s) and not _is(kind, st.p))
    return not (_is(kind, st.s) and _is(kind, st.p))


def shows(st: Stmt, kind: int) -> bool:
    """A thing of KIND makes a Some statement true."""
    return _is(kind, st.s) and (_is(kind, st.p) if st.form == I else not _is(kind, st.p))


def true_in(st: Stmt, world: "list[int]") -> bool:
    """ST in WORLD (the kinds of thing that exist there)."""
    if universal(st): return all(allows(st, k) for k in world)
    return any(shows(st, k) for k in world)


def counterexample(premises: "list[Stmt]", conclusion: Stmt, n: int, inhabited: bool = False) -> "list[int] | None":
    """A small world of N terms where every premise is true and the conclusion false: the kinds of thing in it, sorted.
    None: no such world, so the conclusion follows. INHABITED: only worlds where every term has a member (the everyday
    reading: nobody says "all wugs" of an empty set)."""
    laws = [p for p in premises if universal(p)]
    needs = [p for p in premises if not universal(p)]
    no = negation(conclusion)
    (laws if universal(no) else needs).append(no)
    allowed = sorted((k for k in range(1 << n) if all(allows(l, k) for l in laws)), key=lambda k: (bin(k).count("1"), k))
    world: "list[int]" = []
    for nd in needs:
        if any(shows(nd, k) for k in world): continue
        w = next((k for k in allowed if shows(nd, k)), None)
        if w is None: return None
        world.append(w)
    if inhabited:
        for t in range(n):
            if any(_is(k, t) for k in world): continue
            w = next((k for k in allowed if _is(k, t)), None)
            if w is None: return None
            world.append(w)
    return sorted(world)


def follows(premises: "list[Stmt]", conclusion: Stmt, n: int, inhabited: bool = False) -> bool:
    return counterexample(premises, conclusion, n, inhabited) is None


def clear_cut(premises: "list[Stmt]", conclusion: Stmt, n: int) -> "bool | None":
    """True: it follows on every reading. False: it fails even when every term has members. None: the two readings
    disagree (it leans on something existing: "All unicorns… so some…"): not a problem to set."""
    strict, loose = follows(premises, conclusion, n), follows(premises, conclusion, n, True)
    return strict if strict == loose else None


def fault(major: Stmt, minor: Stmt, conclusion: Stmt, m: int) -> str:
    """Which rule of the syllogism a form breaks, M its middle term: "two_negatives", "negative_from_positive",
    "positive_from_negative", "middle", "major", "minor", or "" (none of them)."""
    ps = [major, minor]
    neg = sum(1 for p in ps if negative(p))
    if neg == 2: return "two_negatives"
    if neg == 0 and negative(conclusion): return "negative_from_positive"
    if neg == 1 and not negative(conclusion): return "positive_from_negative"
    if not any(distributes(p, m) for p in ps): return "middle"
    for term, name in ((conclusion.p, "major"), (conclusion.s, "minor")):
        if distributes(conclusion, term) and not any(distributes(p, term) for p in ps if term in (p.s, p.p)): return name
    return ""


# ---- statements joined: not, and, or, if ---------------------------------------------------------------------------------

def V(name: str) -> tuple: return ("v", name)
def Not(a: tuple) -> tuple: return ("not", a)
def And(a: tuple, b: tuple) -> tuple: return ("and", a, b)
def Or(a: tuple, b: tuple) -> tuple: return ("or", a, b)
def If(a: tuple, b: tuple) -> tuple: return ("if", a, b)
def Iff(a: tuple, b: tuple) -> tuple: return ("iff", a, b)


def value(f: tuple, env: "dict[str, bool]") -> bool:
    """F's truth with each letter's truth in ENV."""
    op = f[0]
    if op == "v": return env[f[1]]
    if op == "not": return not value(f[1], env)
    a, b = value(f[1], env), value(f[2], env)
    if op == "and": return a and b
    if op == "or": return a or b
    if op == "if": return (not a) or b
    return a == b


def letters(*fs: tuple) -> "list[str]":
    out = set()

    def walk(f):
        if f[0] == "v": out.add(f[1])
        else:
            for g in f[1:]: walk(g)
    for f in fs: walk(f)
    return sorted(out)


def words(f: tuple, inner: bool = False) -> str:
    """F in words: "not P", "P and Q", "if P then Q", "not (P or Q)". INNER: it is part of a bigger one: bracketed
    unless it is a letter or a "not"."""
    op = f[0]
    if op == "v": return f[1]
    if op == "not": return "not " + words(f[1], True)
    a, b = words(f[1], True), words(f[2], True)
    s = {"and": "%s and %s", "or": "%s or %s", "if": "if %s then %s", "iff": "%s if and only if %s"}[op] % (a, b)
    return "(%s)" % s if inner else s


def rows(names: "list[str]") -> "list[dict[str, bool]]":
    """Every way the letters can be true or false, as a truth table lists them: all true first."""
    out = []
    for i in range(1 << len(names)):
        out.append({n: not (i >> (len(names) - 1 - k) & 1) for k, n in enumerate(names)})
    return out


def equivalent(f: tuple, g: tuple) -> bool:
    return all(value(f, r) == value(g, r) for r in rows(letters(f, g)))


def breaks(premises: "list[tuple]", conclusion: tuple) -> "dict[str, bool] | None":
    """The first row where every premise is true and the conclusion false; None: there is none, the form is valid."""
    for r in rows(letters(conclusion, *premises)):
        if all(value(p, r) for p in premises) and not value(conclusion, r): return r
    return None
