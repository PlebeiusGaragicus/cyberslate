"""
skills.py — Logic's practice problems (2026-12-11): each skill a maker that builds a problem, its right answer and its
explanation from the same random draws, the answer decided by engine.py (a search for a counterexample, a truth table),
never by a model; the words come from bank.py. Math's way (pyapps/math/skills.py), for arguments instead of equations.

    p = make("sy-follows", seed)     # a Problem: question, lines, so, choices, right, why, steps
    p.proof                          # what the answer rests on, for tools/logic-test.py to decide again the slow way

Levels: Everyday reasoning (find the conclusion, if-then, the four cards, necessary and sufficient) · Syllogisms (All, No,
Some: made-up words so nothing can be believed, then real ones where belief pulls the wrong way) · Statements (not, and,
or, if: truth, equivalence, valid forms) · Fallacies (a written bank: a model can't be trusted to make these, and a
formula can't).
"""
import study

import bank
import engine as en
from engine import A, E, I, O, And, If, Iff, Not, Or, Stmt, V

LEVELS = ["Everyday reasoning", "Syllogisms", "Statements", "Fallacies"]
REG = study.Registry(LEVELS)   # (study.Skill(id, level, unit, title, make), in the order declared below)
SKILLS = REG.all
skill, by_id, make = REG.skill, REG.by_id, REG.make

NOTHING = "Neither one is certain."


class Step:
    """A piece of the explanation: a sentence or two, and a figure for the board when it has one (board.py draws it):
    ("circles", "nested" | "apart", [S, M, P]) · ("world", terms, kinds) · ("same", [premise, premise, conclusion]) ·
    ("chain", names, last link crossed?) · ("table", letters, [(heading, formula)], the row to mark or None) ·
    ("cards", faces, the ones to turn)."""
    def __init__(self, words: str, fig: "tuple | None" = None):
        self.words, self.fig = words, fig


class Problem:
    """A problem made by a skill: QUESTION over LINES (premises, a passage), then SO (a conclusion or the statement
    asked about, after SO_LABEL), CHOICES with RIGHT the index of the right one, WHY (a wrong choice's index → what
    went wrong), STEPS (the explanation), CARDS (four faces, drawn under the lines)."""
    def __init__(self, question: str, lines: "list[str]", choices: "list[str]", right: int, steps: "list[Step]",
                 so: str = "", so_label: str = "So:", why: "dict[int, str] | None" = None, cards: "list[str] | None" = None,
                 proof: "tuple | None" = None):
        self.skill, self.seed = None, None
        self.question, self.lines, self.so, self.so_label = question, lines, so, so_label
        self.choices, self.right, self.steps = choices, right, steps
        self.why = why or {}
        self.cards = cards
        self.proof = proof

    def pick(self, i: int) -> "tuple[bool, str]":
        """A choice tapped: (right?, why not)."""
        return (True, "") if i == self.right else (False, self.why.get(i, ""))


def cap(s: str) -> str: return s[:1].upper() + s[1:]
def sent(s: str) -> str: return cap(s) + "."
def bare(s: str) -> str: return s[:1].lower() + s[1:].rstrip(".")   # (a sentence inside another: "all wugs are toves")


def mixed(r, right: str, wrong: "list[str]", why: "dict[str, str] | None" = None):
    """The right choice among the wrong ones, in an order drawn by R: (choices, right's index, why by index)."""
    cs = [right] + wrong
    r.shuffle(cs)
    return cs, cs.index(right), {cs.index(k): v for k, v in (why or {}).items()}


# ---- everyday reasoning ------------------------------------------------------------------------------------------------

@skill("ev-conclusion", 0, "Arguments", "The conclusion")
def _(r):
    c, r1, r2 = r.choice(bank.ARGUMENTS)
    if r.random() < 0.5: r1, r2 = r2, r1
    t = r.randrange(5)
    if t == 0: text, cue = "%s, and %s. So %s." % (cap(r1), r2, c), "'So' announces a conclusion: what comes after it is what the speaker wants you to accept."
    elif t == 1: text, cue = "%s, because %s and %s." % (cap(c), r1, r2), "'Because' points at reasons: what comes before it is the claim they are there to hold up."
    elif t == 2: text, cue = "Since %s, %s. After all, %s." % (r1, c, r2), "'Since' and 'after all' both bring in a reason. The claim is the part neither of them introduces."
    elif t == 3: text, cue = "%s. After all, %s, and %s." % (cap(c), r1, r2), "'After all' brings in reasons. The claim they support was said first."
    else: text, cue = "%s, and %s. It follows that %s." % (cap(r1), r2, c), "'It follows that' announces a conclusion: what comes after it is what the rest is meant to prove."
    cs, right, _ = mixed(r, sent(c), [sent(r1), sent(r2)])
    steps = [Step(cue),
             Step("Try the test: which sentence do the other two give you a reason to believe? Not the other way round."),
             Step("The conclusion: %s The reasons: %s %s" % (sent(c), sent(r1), sent(r2)))]
    return Problem("What is this argument's conclusion?", [text], cs, right, steps,
                   why={i: "That is one of the reasons. Ask what it is a reason for." for i in range(3) if i != right}, proof=("bank",))


@skill("ev-ifthen", 0, "If… then", "If… then what?")
def _(r):
    p, q, np, nq, other = r.choice(bank.IFS)
    form = r.choice(["mp", "mt", "ac", "da"])
    rule = "If %s, then %s." % (p, q)
    promise = "The first sentence is a promise: whenever %s, %s." % (p, q)
    if form == "mp":
        second, cs, right, why = sent(p), [sent(q), sent(nq), NOTHING], 0, {2: "The promise applies here: its 'if' part is true."}
        steps = [Step(promise), Step("The second sentence says the 'if' part is true: %s. So the promise applies: %s." % (p, q)),
                 Step("This pattern is called modus ponens: if P then Q; P; so Q. It never fails.")]
    elif form == "mt":
        second, cs, right, why = sent(nq), [sent(p), sent(np), NOTHING], 1, {2: "Something is certain: had the 'if' part been true, the 'then' part would be too."}
        steps = [Step(promise), Step("But %s. Had it been true that %s, the promise would have made it otherwise." % (nq, p)),
                 Step("So %s. This pattern is called modus tollens: if P then Q; not Q; so not P." % np)]
    elif form == "ac":
        second, cs, right = sent(q), [sent(p), sent(np), NOTHING], 2
        why = {0: "That runs the 'if' backwards. The sentence never said this is the only way."}
        steps = [Step("The first sentence says what happens if %s. It never says that is the only way for it to happen." % p),
                 Step("%s, yes. But %s." % (cap(q), other)),
                 Step("So we can't tell whether %s. Taking the 'then' part as proof of the 'if' part is a mistake with a name: affirming the consequent." % p)]
    else:
        second, cs, right = sent(np), [sent(q), sent(nq), NOTHING], 2
        why = {1: "The sentence says what happens if %s. It is silent about what happens otherwise." % p}
        steps = [Step("The first sentence says what happens if %s. It says nothing about what happens otherwise." % p),
                 Step("%s, yes. But %s." % (cap(np), other)),
                 Step("So we can't tell whether %s. Ruling out the 'then' part because the 'if' part failed is a mistake with a name: denying the antecedent." % q)]
    return Problem("What must be true?", [rule, second], cs, right, steps, why=why, proof=("ifthen", form, right))


def _rephrase(kind: str, c) -> "tuple[str, tuple]":
    """A way of saying an if-then of bank.IFS's C, and the formula it is (P: its first part, Q: its second)."""
    p, q, np, nq, _ = c
    P, Q = V("P"), V("Q")
    return {"if": ("If %s, then %s." % (p, q), If(P, Q)), "contra": ("If %s, then %s." % (nq, np), If(Not(Q), Not(P))),
            "converse": ("If %s, then %s." % (q, p), If(Q, P)), "inverse": ("If %s, then %s." % (np, nq), If(Not(P), Not(Q))),
            "onlyif": ("%s only if %s." % (cap(p), q), If(P, Q)), "onlyif_back": ("%s only if %s." % (cap(q), p), If(Q, P))}[kind]


@skill("ev-same", 0, "If… then", "In other words")
def _(r):
    c = r.choice(bank.IFS)
    p, q = c[0], c[1]
    src, right, wrong = r.choice([("if", "contra", ["converse", "inverse"]), ("onlyif", "if", ["converse", "inverse"]),
                                  ("if", "onlyif", ["onlyif_back", "inverse"]), ("contra", "if", ["converse", "inverse"])])
    said, f = _rephrase(src, c)
    good, g = _rephrase(right, c)
    bad = [_rephrase(w, c) for w in wrong]
    cs, ri, _ = mixed(r, good, [b[0] for b in bad])
    by = {good: g, **{b[0]: b[1] for b in bad}}
    steps = [Step("An if-then rules out exactly one thing. '%s' rules out this: %s, and yet %s." % (bare(said), p, c[3])),
             Step("'%s' rules out that same one thing, so the two say the same." % bare(good),
                  ("table", ["P", "Q"], [(src_head(src), f), (src_head(right), g), (src_head(wrong[0]), bad[0][1])], None)),
             Step("The other choices rule out something else: %s, and yet %s. Turning an if-then around changes what it says." % (q, c[2]))]
    return Problem("Which says the same thing?", [said], cs, ri, steps,
                   why={i: "That one rules out a different case: %s, and yet %s." % (q, c[2]) for i in range(3) if i != ri},
                   proof=("equiv", f, [by[x] for x in cs], ri))


def src_head(kind: str) -> str:
    return {"if": "if P then Q", "contra": "if not Q then not P", "converse": "if Q then P", "inverse": "if not P then not Q",
            "onlyif": "P only if Q", "onlyif_back": "Q only if P"}[kind]


# (what each card has on its two sides, the rule, faces that are P, not P, Q, not Q, P in words, not Q in words)
CARD_SETS = [
    ("Each card has a letter on one side and a number on the other.", "If a card has a vowel on one side, it has an even number on the other.",
     ["A", "E", "U"], ["K", "T", "R"], ["4", "6", "8"], ["3", "7", "9"], "a vowel", "an odd number"),
    ("Each card is a person: what they are drinking on one side, their age on the other.", "If someone is drinking beer, they are 21 or older.",
     ["Beer"], ["Tea", "Cola"], ["25", "34"], ["16", "19"], "beer", "an age under 21"),
    ("Each card is an envelope: sealed or open on one side, its stamp on the other.", "If an envelope is sealed, it has a red stamp.",
     ["Sealed"], ["Open"], ["Red"], ["Blue"], "sealed", "a blue stamp"),
    ("Each card has a shape on one side and a colour's name on the other.", "If a card has a circle on one side, it says black on the other.",
     ["Circle"], ["Square", "Star"], ["Black"], ["White", "Grey"], "a circle", "a colour other than black"),
]


@skill("ev-cards", 0, "If… then", "The four cards")
def _(r):
    about, rule, ps, nps, qs, nqs, p_words, nq_words = r.choice(CARD_SETS)
    face = {"p": r.choice(ps), "np": r.choice(nps), "q": r.choice(qs), "nq": r.choice(nqs)}
    order = ["p", "np", "q", "nq"]
    r.shuffle(order)
    faces = [face[k] for k in order]

    def both(a, b):   # (two cards, named in the order they lie)
        x, y = sorted((order.index(a), order.index(b)))
        return "%s and %s" % (faces[x], faces[y])
    right = both("p", "nq")
    cs, ri, why = mixed(r, right, [both("p", "q"), "%s only" % face["p"], "All four"],
                        {both("p", "q"): "%s can't break the rule, whatever is on its back. %s can." % (face["q"], face["nq"]),
                         "%s only" % face["p"]: "%s could be hiding %s: that would break the rule." % (face["nq"], p_words),
                         "All four": "Two of them can't break the rule, whatever is on their backs."})
    turn = [order.index("p"), order.index("nq")]
    steps = [Step("Only one kind of card breaks the rule: %s on one side with %s on the other." % (p_words, nq_words)),
             Step("So turn the cards that could be one. %s: its back might show %s. %s: its back might show %s." % (face["p"], nq_words, face["nq"], p_words),
                  ("cards", faces, turn)),
             Step("%s can't break the rule: the rule doesn't say what must be behind it. %s can't either: the rule isn't about it." % (face["q"], face["np"]))]
    return Problem("Which cards must you turn over to test the rule?", [about, rule], cs, ri, steps, why=why, cards=faces,
                   proof=("cards", order, cs[ri], faces))


NEED_CHOICES = ["Sufficient, not necessary", "Necessary, not sufficient", "Both", "Neither"]


@skill("ev-needs", 0, "If… then", "Needed or enough")
def _(r):
    a, b, ab, ba, ab_x, ba_x = r.choice(bank.NEEDS)
    if r.random() < 0.5: a, b, ab, ba, ab_x, ba_x = b, a, ba, ab, ba_x, ab_x
    right = 2 if ab and ba else 0 if ab else 1 if ba else 3
    steps = [Step("Sufficient means enough. Does %s guarantee %s? %s" % (a, b, "Yes, always." if ab else "No: %s." % ab_x)),
             Step("Necessary means required. Does %s ever come without %s? %s" % (b, a, "No, never." if ba else "Yes: %s." % ba_x)),
             Step("So %s is %s for %s." % (a, ["sufficient but not necessary", "necessary but not sufficient", "both necessary and sufficient",
                                              "neither necessary nor sufficient"][right], b))]
    why = {0: "Sufficient would mean it is a guarantee. Is it?", 1: "Necessary would mean there is no other way. Is there?",
           2: "Check each direction by itself: one of them fails.", 3: "One direction does hold. Check each by itself."}
    why.pop(right)
    return Problem("Which word fits the blank?", ["%s is ___ for %s." % (cap(a), b)], list(NEED_CHOICES), right, steps, why=why,
                   proof=("needs", ab, ba, right))


# ---- syllogisms ---------------------------------------------------------------------------------------------------------

S, M, P = 0, 1, 2
# the six shapes every valid syllogism comes down to: (major premise, minor premise, conclusion)
BASES = {
    "barbara": (Stmt(A, M, P), Stmt(A, S, M), Stmt(A, S, P)),
    "celarent": (Stmt(E, M, P), Stmt(A, S, M), Stmt(E, S, P)),
    "darii": (Stmt(A, M, P), Stmt(I, S, M), Stmt(I, S, P)),
    "ferio": (Stmt(E, M, P), Stmt(I, S, M), Stmt(O, S, P)),
    "baroco": (Stmt(A, P, M), Stmt(O, S, M), Stmt(O, S, P)),
    "bocardo": (Stmt(O, M, P), Stmt(A, M, S), Stmt(O, S, P)),
}
FAULTS = {
    "two_negatives": "Both premises only say what things are not. Two of those never tie the {S} to the {P}.",
    "negative_from_positive": "Neither premise denies anything, so together they can't force a conclusion that does.",
    "positive_from_negative": "One premise keeps things apart, so the premises can't force a conclusion that puts things together.",
    "middle": "The {M} are the only link between the {S} and the {P}, and neither premise speaks about all of the {M}. The two premises may be about different {M}.",
    "major": "The conclusion says something about every one of the {P}. The premises never do.",
    "minor": "The conclusion says something about every one of the {S}. The premises only cover some of them.",
    "": "Nothing in the premises forces the conclusion: both can be true while it is false.",
}
_KINDS_OF = {t: sum(1 << i for i, k in enumerate(bank.KINDS) if k in ks) for t, ks in bank.THINGS.items()}


def real_world(terms: "list[str]") -> "list[int]":
    """The small real world (bank.THINGS) seen through TERMS: each thing's kind, a bit a term."""
    ix = [bank.KINDS.index(t) for t in terms]
    return [sum(1 << j for j, i in enumerate(ix) if k >> i & 1) for k in _KINDS_OF.values()]


def sayable(st: Stmt, terms: "list[str]") -> bool:
    return {terms[st.s], terms[st.p]} not in bank.SKIP


def valid_form(r):
    """A valid syllogism: one of BASES, maybe with one No or Some turned around (they say the same either way).
    (premises as shown, conclusion, the base's name, the statements that were turned)."""
    name = r.choice(list(BASES))
    major, minor, concl = BASES[name]
    out, turned = [major, minor, concl], []
    can = [i for i, st in enumerate(out) if st.form in (E, I)]
    if can and r.random() < 0.5:   # (one at most: the explanation says which)
        i = r.choice(can)
        turned.append(out[i])
        out[i] = en.converse(out[i])
    ps = out[:2]
    if r.random() < 0.5: ps.reverse()
    return ps, out[2], name, turned


def invalid_form(r):
    """An invalid one, invalid even when every term has members: (premises, conclusion, the rule it breaks)."""
    for _ in range(60):
        major = Stmt(r.choice("AEIO"), *r.choice([(M, P), (P, M)]))
        minor = Stmt(r.choice("AEIO"), *r.choice([(S, M), (M, S)]))
        concl = Stmt(r.choice("AEIO"), S, P)
        if en.clear_cut([major, minor], concl, 3) is False:
            ps = [major, minor]
            if r.random() < 0.5: ps.reverse()
            return ps, concl, en.fault(major, minor, concl, M)
    return None


def valid_steps(name: str, turned: "list[Stmt]", t: "list[str]") -> "list[Step]":
    """Why a valid syllogism holds, in its own terms T (S, M, P)."""
    s, m, p = t
    steps = []
    if turned:
        st = turned[0]
        steps.append(Step("First, '%s' says the same as '%s': %s." % (bare(en.says(en.converse(st), t)), bare(en.says(st, t)),
                                                                     "each rules out the very same things" if st.form == E else "each says there are things that are both")))
    if name == "barbara":
        steps.append(Step("All the %s are %s, and all the %s are %s. One group sits inside the next." % (s, m, m, p), ("circles", "nested", t)))
        steps.append(Step("So all the %s are %s. There is nowhere else for them to be." % (s, p)))
    elif name == "celarent":
        steps.append(Step("All the %s are %s, and the %s are kept entirely apart from the %s." % (s, m, m, p), ("circles", "apart", t)))
        steps.append(Step("So the %s, being inside the %s, are apart from the %s too: no %s are %s." % (s, m, p, s, p)))
    elif name == "darii":
        steps.append(Step("Some %s are %s. Follow those very ones." % (s, m)))
        steps.append(Step("Being %s, they are %s, since all %s are. So some %s are %s." % (m, p, m, s, p)))
    elif name == "ferio":
        steps.append(Step("Some %s are %s. Follow those very ones." % (s, m)))
        steps.append(Step("Being %s, they are not %s, since no %s are. So some %s are not %s." % (m, p, m, s, p)))
    elif name == "baroco":
        steps.append(Step("Some %s are not %s. Follow those very ones." % (s, m)))
        steps.append(Step("Could they be %s? No: all %s are %s, and these are not. So some %s are not %s." % (p, p, m, s, p)))
    else:
        steps.append(Step("Some %s are not %s. Follow those very ones." % (m, p)))
        steps.append(Step("Being %s, they are %s, since all %s are. So here are some %s that are not %s." % (m, s, m, s, p)))
    return steps


def same_shape(r, ps, concl):
    """The same form in real words, its premises true and its conclusion false (bank.THINGS): the plainest way to see a
    form proves nothing. None when the small world has no such three kinds."""
    for _ in range(300):
        t = r.sample(bank.KINDS, 3)
        if not all(sayable(st, t) for st in ps + [concl]): continue
        w = real_world(t)
        if all(en.true_in(st, w) for st in ps) and not en.true_in(concl, w):
            return [en.says(st, t) for st in ps] + [en.says(concl, t)]
    return None


def invalid_steps(r, ps, concl, why: str, t: "list[str]") -> "list[Step]":
    steps = [Step(FAULTS[why].format(S=t[S], M=t[M], P=t[P]))]
    same = same_shape(r, ps, concl)
    if same:
        steps.append(Step("Try the very same shape with words you know. Both premises are true and the conclusion is false: a shape that can do that proves nothing.", ("same", same)))
    else:
        steps.append(Step("Here is a world where both premises are true and the conclusion is false:", ("world", t, en.counterexample(ps, concl, 3, True))))
    return steps


FOLLOWS = ["It follows", "It doesn't follow"]


@skill("sy-follows", 1, "All, No, Some", "Does it follow?")
def _(r):
    t = r.sample(bank.NONSENSE, 3)
    if r.random() < 0.5:
        ps, concl, name, turned = valid_form(r)
        ok, steps = True, valid_steps(name, turned, t)
    else:
        got = invalid_form(r)
        if not got: return None
        ps, concl, why = got
        ok, steps = False, invalid_steps(r, ps, concl, why, t)
    return Problem("Does the conclusion follow?", [en.says(st, t) for st in ps], list(FOLLOWS), 0 if ok else 1, steps,
                   so=en.says(concl, t), proof=("syllogism", ps, concl, ok, t))


def real_form(r, want_valid: bool, want):
    """A syllogism in real words (bank.KINDS) that is valid or not as asked and that WANT(premises' truths, the
    conclusion's truth) accepts: (premises, conclusion, terms, its explanation, the premises' truths, the conclusion's)."""
    for _ in range(400):
        t = r.sample(bank.KINDS, 3)
        if want_valid:
            ps, concl, name, turned = valid_form(r)
        else:
            got = invalid_form(r)
            if not got: continue
            ps, concl, why = got
        if not all(sayable(st, t) for st in ps + [concl]): continue
        w = real_world(t)
        pt, ct = [en.true_in(st, w) for st in ps], en.true_in(concl, w)
        if not want(pt, ct): continue
        steps = valid_steps(name, turned, t) if want_valid else invalid_steps(r, ps, concl, why, t)
        return ps, concl, t, steps, pt, ct
    return None


@skill("sy-belief", 1, "All, No, Some", "Belief vs. logic")
def _(r):
    ok = r.random() < 0.5
    clash = r.random() < 0.75   # (mostly the hard ones: valid with a false conclusion, invalid with a true one)
    got = real_form(r, ok, lambda pt, ct: ct == (ok != clash))
    if not got: return None
    ps, concl, t, steps, pt, ct = got
    if ok and not ct:
        false = [en.says(st, t) for st, v in zip(ps, pt) if not v]
        steps = steps + [Step("The conclusion is false, and it still follows. That can only mean a premise is false. Here: '%s'." % bare(false[0]))]
    elif not ok and ct:
        steps = [Step("The conclusion happens to be true. The question is whether these premises are what makes it so.")] + steps
    why = {1: "It's false, but that is not what was asked. If both premises were true, could it fail?"} if ok and not ct else \
          {0: "It's true, but that is not what was asked. Do these two premises force it?"} if not ok and ct else {}
    return Problem("Does the conclusion follow?", [en.says(st, t) for st in ps], list(FOLLOWS), 0 if ok else 1, steps,
                   so=en.says(concl, t), why=why, proof=("syllogism", ps, concl, ok, t))


SOUND = ["Valid and sound", "Valid, but not sound", "Not valid"]


@skill("sy-sound", 1, "All, No, Some", "Valid, or sound?")
def _(r):
    kind = r.randrange(3)
    got = real_form(r, kind < 2, (lambda pt, ct: all(pt)) if kind == 0 else (lambda pt, ct: not all(pt)) if kind == 1 else (lambda pt, ct: True))
    if not got: return None
    ps, concl, t, steps, pt, ct = got
    said = [en.says(st, t) for st in ps]
    if kind == 0:
        steps = steps + [Step("Sound means valid, with premises that are all true. Both of these are. So the conclusion is not just supported: it is true.")]
    elif kind == 1:
        false = [s for s, v in zip(said, pt) if not v]
        steps = steps + [Step("Sound means valid, with premises that are all true. But '%s' is false. The form is fine and the argument still proves nothing." % bare(false[0]))]
    else:
        steps = steps + [Step("An argument that isn't valid can't be sound, however true its sentences are.")]
    why = {0: "One premise is false: check each against what you know."} if kind == 1 else \
          {2: "The form is fine: if the premises were true, the conclusion would have to be."} if kind == 0 else \
          {0: "Its sentences may be true, but do the premises force the conclusion?", 1: "Before asking about truth: do the premises force the conclusion?"}
    return Problem("Is this argument valid? Is it sound?", said, list(SOUND), kind, steps, so=en.says(concl, t), why=why,
                   proof=("sound", ps, concl, t, kind))


def about(a: int, b: int) -> "list[Stmt]":
    """Everything that can be said of two terms: All, No, Some, Some…not, each way round."""
    return [Stmt(f, x, y) for f in (A, E, I, O) for x, y in ((a, b), (b, a))]


def pair_fault(major: Stmt, minor: Stmt, t: "list[str]") -> str:
    """Why two premises give nothing about S and P."""
    if en.negative(major) and en.negative(minor):
        return "Both premises only say what things are not. Two of those never tell you how the %s and the %s stand." % (t[S], t[P])
    if not en.universal(major) and not en.universal(minor):
        return "Both premises say 'some'. Those may be different ones each time, so nothing ties the %s to the %s." % (t[S], t[P])
    if not en.distributes(major, M) and not en.distributes(minor, M):
        return "The %s are the only link, and neither premise speaks about all of them. The %s that are %s may not be the ones that are %s." % (t[M], t[M], t[S], t[P])
    return "The premises leave it open: the %s and the %s can be arranged several ways with both premises still true." % (t[S], t[P])


@skill("sy-conclude", 1, "All, No, Some", "What follows?")
def _(r):
    t = r.sample(bank.NONSENSE, 3)
    none = "Nothing about the %s and the %s" % (t[S], t[P])
    cands = about(S, P)
    if r.random() < 0.7:
        ps, concl, name, turned = valid_form(r)
        wrong = [c for c in cands if not en.follows(ps, c, 3, True)]
        if len(wrong) < 2: return None
        wrong = r.sample(wrong, 2)
        cs, ri, _ = mixed(r, en.says(concl, t), [en.says(c, t) for c in wrong])
        by = {en.says(c, t): c for c in wrong + [concl]}
        cs.append(none)
        steps = valid_steps(name, turned, t)
        proof = ("pick", ps, [by.get(c) for c in cs], ri, t)
    else:
        for _ in range(60):
            major = Stmt(r.choice("AEIO"), *r.choice([(M, P), (P, M)]))
            minor = Stmt(r.choice("AEIO"), *r.choice([(S, M), (M, S)]))
            if not any(en.follows([major, minor], c, 3, True) for c in cands): break
        else: return None
        ps = [major, minor]
        if r.random() < 0.5: ps.reverse()
        wrong = r.sample([c for c in cands if c.s == S] + [Stmt(E, P, S)], 3)
        cs, ri = [en.says(c, t) for c in wrong] + [none], 3
        steps = [Step(pair_fault(major, minor, t)),
                 Step("Every sentence on the list fails in some world where both premises are true. When that is so, the honest answer is that nothing follows.")]
        proof = ("pick", ps, wrong + [None], ri, t)
    return Problem("What follows from the two premises?", [en.says(st, t) for st in ps], cs, ri, steps, proof=proof,
                   why={len(cs) - 1: "Something does follow here. Look for the term both premises share."} if ri != len(cs) - 1 else {})


@skill("sy-chain", 1, "All, No, Some", "Longer chains")
def _(r):
    t = r.sample(bank.NONSENSE, 4)
    first, last = r.choice([A, I]), r.choice([A, E])
    links = [Stmt(first, 0, 1), Stmt(A, 1, 2), Stmt(last, 2, 3)]
    concl = Stmt({(A, A): A, (A, E): E, (I, A): I, (I, E): O}[(first, last)], 0, 3)
    broken = r.random() < 0.3
    if broken: links[1] = Stmt(A, 2, 1)   # (the middle link points the wrong way: the chain doesn't hold)
    shown = [en.converse(st) if st.form in (E, I) and r.random() < 0.4 else st for st in links]
    r.shuffle(shown)
    cands = about(0, 3)
    none = "Nothing about the %s and the %s" % (t[0], t[3])
    if broken:
        if any(en.follows(links, c, 4, True) for c in cands): return None
        wrong = r.sample([c for c in cands if c.s == 0], 3)
        cs, ri = [en.says(c, t) for c in wrong] + [none], 3
        steps = [Step("Try to line the premises up so that each hands on to the next: %s, then %s, then %s, then %s." % tuple(t)),
                 Step("'%s' points the wrong way. It tells you where the %s are, and nothing about where the rest of the %s are." % (bare(en.says(links[1], t)), t[2], t[1])),
                 Step("The chain is broken in the middle, so nothing about the %s reaches the %s." % (t[0], t[3]))]
        proof = ("pick", shown, wrong + [None], ri, t)
    else:
        wrong = [c for c in cands if not en.follows(links, c, 4, True)]
        if len(wrong) < 2: return None
        wrong = r.sample(wrong, 2)
        cs, ri, _ = mixed(r, en.says(concl, t), [en.says(c, t) for c in wrong])
        by = {en.says(c, t): c for c in wrong + [concl]}
        cs.append(none)
        steps = [Step("Line the premises up so that each hands on to the next.", ("chain", t, last == E)),
                 Step("%s And all %s are %s, so those %s are %s too." % (en.says(links[0], t), t[1], t[2], t[0], t[2])),
                 Step("%s %s are %s. So: %s" % ("All" if last == A else "No", t[2], t[3], en.says(concl, t)))]
        proof = ("pick", shown, [by.get(c) for c in cs], ri, t)
    return Problem("What follows from all three premises?", [en.says(st, t) for st in shown], cs, ri, steps, proof=proof,
                   why={len(cs) - 1: "Something does follow. Put the premises in order: which term starts the chain?"} if ri != len(cs) - 1 else {})


# ---- statements: not, and, or, if -----------------------------------------------------------------------------------------

def lits(r, n: int) -> "list[tuple]":
    """N different letters, each maybe with a "not"."""
    return [Not(V(x)) if r.random() < 0.3 else V(x) for x in r.sample(["P", "Q", "R"], n)]


RULE = {"not": "'not' flips it", "and": "an 'and' is true only when both parts are", "or": "an 'or' is true when at least one part is",
        "if": "an 'if-then' is false only when its first part is true and its second false", "iff": "'if and only if' is true when the two parts match"}


def parts(f: tuple) -> "list[tuple]":
    """F's parts that aren't letters, innermost first, F last."""
    out = []
    for g in f[1:]:
        if isinstance(g, tuple) and g[0] != "v": out += parts(g)
    return out + [f]


def tf(v: bool) -> str: return "true" if v else "false"


@skill("pr-truth", 2, "Not, and, or, if", "True or false?")
def _(r):
    x, y, z = lits(r, 3)
    f = r.choice([lambda: And(x, y), lambda: Or(x, y), lambda: If(x, y), lambda: If(And(x, y), z), lambda: Not(Or(x, y)), lambda: Or(And(x, y), z),
                  lambda: If(x, Or(y, z)), lambda: Iff(x, y), lambda: And(If(x, y), z), lambda: Not(If(x, y)), lambda: If(Or(x, y), z), lambda: Not(And(x, y))])()
    names = en.letters(f)
    env = {n: r.random() < 0.5 for n in names}
    v = en.value(f, env)
    given = " ".join("%s is %s." % (n, tf(env[n])) for n in names)
    steps = [Step("Work from the inside out. %s" % given)]
    ps = [g for g in parts(f) if not (g[0] == "not" and g[1][0] == "v")]   # (a letter's "not" is read in passing)
    for g in ps[-2:]:
        steps.append(Step("'%s' is %s: %s." % (en.words(g), tf(en.value(g, env)), RULE[g[0]])))
    return Problem("Is the statement true or false?", [given], ["True", "False"], 0 if v else 1, steps, so=sent(en.words(f)), so_label="",
                   proof=("truth", f, env, v))


def laws(x: tuple, y: tuple) -> list:
    """(the law's name, a statement, one that says the same, ones that don't, why)."""
    return [
        ("De Morgan's law", Not(And(x, y)), Or(Not(x), Not(y)), [And(Not(x), Not(y)), Not(Or(x, y)), Or(Not(x), y)],
         "This is De Morgan's law. Denying 'both' leaves room for one of them: it only says that at least one fails."),
        ("De Morgan's law", Not(Or(x, y)), And(Not(x), Not(y)), [Or(Not(x), Not(y)), Not(And(x, y)), And(Not(x), y)],
         "This is De Morgan's law. Denying 'at least one' means neither: both fail."),
        ("the contrapositive", If(x, y), If(Not(y), Not(x)), [If(y, x), If(Not(x), Not(y)), And(x, y)],
         "An 'if-then' forbids one case: the first part true and the second false. Turned around with both parts denied (its contrapositive), it forbids that same case."),
        ("'if' as an 'or'", If(x, y), Or(Not(x), y), [Or(x, Not(y)), And(Not(x), y), Or(Not(x), Not(y))],
         "A promise is kept in two ways: its 'if' part never happens, or its 'then' part comes true. So every 'if-then' can be said as an 'or'."),
        ("a broken promise", Not(If(x, y)), And(x, Not(y)), [If(Not(x), Not(y)), And(Not(x), y), If(x, Not(y))],
         "An 'if-then' fails in exactly one way: its first part true and its second false. Denying it says that this happened."),
        ("'if and only if'", Iff(x, y), And(If(x, y), If(y, x)), [If(x, y), Or(If(x, y), If(y, x)), And(x, y)],
         "'If and only if' is an 'if-then' in both directions at once."),
    ]


@skill("pr-equiv", 2, "Not, and, or, if", "Same meaning")
def _(r):
    a, b = r.sample(["P", "Q", "R"], 2)
    name, f, g, bad, why = r.choice(laws(V(a), V(b)))
    if r.random() < 0.4: f, g = g, f
    bad = [w for w in bad if not en.equivalent(f, w)]
    if len(bad) < 3: return None
    cs, ri, _ = mixed(r, sent(en.words(g)), [sent(en.words(w)) for w in bad])
    by = {sent(en.words(w)): w for w in bad + [g]}
    names = en.letters(f, g)
    off = next(row for row in en.rows(names) if en.value(f, row) != en.value(bad[0], row))
    steps = [Step(why),
             Step("Check it row by row: the two agree every time.", ("table", names, [(en.words(f), f), (en.words(g), g), (en.words(bad[0]), bad[0])], off)),
             Step("'%s' is different: with %s, it comes out %s while the statement is %s." % (
                 en.words(bad[0]), " and ".join("%s %s" % (n, tf(off[n])) for n in names), tf(en.value(bad[0], off)), tf(en.value(f, off))))]
    return Problem("Which says the same as this statement?", [], cs, ri, steps, so=sent(en.words(f)), so_label="", proof=("equiv", f, [by[c] for c in cs], ri))


def forms(x: tuple, y: tuple, z: tuple) -> list:
    """(its name, premises, conclusion, a sentence about it)."""
    return [
        ("modus ponens", [If(x, y), x], y, "The promise's 'if' part is true, so its 'then' part must be."),
        ("modus tollens", [If(x, y), Not(y)], Not(x), "Had the 'if' part been true, the 'then' part would be. It isn't."),
        ("the disjunctive syllogism", [Or(x, y), Not(x)], y, "At least one of the two is true, and it isn't the first."),
        ("the chain rule", [If(x, y), If(y, z)], If(x, z), "The first promise hands on to the second."),
        ("proof by cases", [Or(x, y), If(x, z), If(y, z)], z, "One of the two holds, and either way the same thing comes of it."),
        ("affirming the consequent", [If(x, y), y], x, "It runs the 'if' backwards: the 'then' part can be true for another reason."),
        ("denying the antecedent", [If(x, y), Not(x)], Not(y), "The promise says nothing about what happens when its 'if' part fails."),
        ("affirming one side of an 'or'", [Or(x, y), x], Not(y), "An 'or' is true when both sides are: one being true doesn't rule out the other."),
        ("a broken chain", [If(x, y), If(z, y)], If(x, z), "Two things that lead to the same place need not lead to each other."),
        ("denying one side of a 'not both'", [Not(And(x, y)), Not(x)], y, "'Not both' allows neither."),
    ]


@skill("pr-valid", 2, "Not, and, or, if", "Valid forms")
def _(r):
    a, b, c = r.sample(["P", "Q", "R"], 3)
    name, ps, concl, why = r.choice(forms(V(a), V(b), V(c)))
    row = en.breaks(ps, concl)
    ps = list(ps)
    if len(ps) == 2 and r.random() < 0.4: ps.reverse()
    names = en.letters(concl, *ps)
    cols = [(en.words(p), p) for p in ps] + [(en.words(concl), concl)]
    if row is None:
        steps = [Step("This form is called %s. %s" % (name, why)),
                 Step("Check every row: none has all the premises true and the conclusion false.", ("table", names, cols, None))]
    else:
        steps = [Step("This is %s. %s" % (name, why)),
                 Step("Take %s. Every premise is true, and the conclusion is false." % ", ".join("%s %s" % (n, tf(row[n])) for n in names), ("table", names, cols, row)),
                 Step("One such row is enough: a valid form never lets that happen.")]
    return Problem("Is this form of argument valid?", [sent(en.words(p)) for p in ps], ["Valid", "Not valid"], 0 if row is None else 1, steps,
                   so=sent(en.words(concl)), proof=("form", ps, concl, row is None))


PATTERNS = ["Modus ponens", "Modus tollens", "Affirming the consequent", "Denying the antecedent"]


@skill("pr-name", 2, "Not, and, or, if", "Name the pattern")
def _(r):
    p, q, np, nq, other = r.choice(bank.IFS)
    k = r.randrange(4)
    second, concl, shape = [(p, q, "if P then Q; P; so Q"), (nq, np, "if P then Q; not Q; so not P"),
                            (q, p, "if P then Q; Q; so P"), (np, nq, "if P then Q; not P; so not Q")][k]
    steps = [Step("Strip the words away. Call '%s' P, and '%s' Q." % (p, q)),
             Step("What is left is the pattern: %s." % shape),
             Step("That is %s. %s" % (PATTERNS[k].lower(), "It is valid: it never leads from truth to falsehood." if k < 2 else
                                      "It is not valid: %s." % other))]
    return Problem("Which pattern is this argument?", ["If %s, then %s." % (p, q), sent(second)], list(PATTERNS), k, steps, so=sent(concl),
                   proof=("ifthen", ["mp", "mt", "ac", "da"][k], k))


# ---- fallacies ------------------------------------------------------------------------------------------------------------

@skill("fa-name", 3, "Bad moves", "Name the fallacy")
def _(r):
    fid, text, why = r.choice(bank.PASSAGES)
    name, what, instead = bank.FALLACIES[fid]
    others = r.sample([k for k in bank.FALLACIES if k != fid], 3)
    cs, ri, _ = mixed(r, name, [bank.FALLACIES[k][0] for k in others])
    steps = [Step("%s: %s" % (name, bare(what) + ".")), Step(why), Step("What to do with it: %s" % bare(instead) + ".")]
    return Problem("What goes wrong in this argument?", [text], cs, ri, steps, proof=("bank",))
