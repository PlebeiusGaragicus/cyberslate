"""
board.py — a Logic problem's explanation as a scene for the board (py/scene.py's manim-style Python, 2026-12-11): the
argument small at the top, then each step's sentences under the last, with its figure when it has one (skills.Step.fig):
circles inside circles, the same shape in words you know, a world that breaks the form, a chain, a truth table, the
four cards. A `self.next_slide()` after each step: the player stops there for Hint, goes straight on for Show me why.

    code = solution_code(p)        # p: a skills.Problem
"""
import re

import engine as en

X0, W = -3.6, 7.2   # the column the words are set in (scene units; the board is 8 wide)


def _q(s) -> str:
    """S as a string in the scene's code, an opening ' made TeX's (`quoted')."""
    return repr(re.sub(r"(^|[\s(])'(?=\w)", r"\1`", str(s)))


class _Code:
    """The scene's lines as they are made, and where the next thing goes: under the last."""
    def __init__(self):
        self.out, self.n, self.first = [], 0, True

    def name(self) -> str:
        self.n += 1
        return "m%d" % self.n

    def add(self, *lines: str) -> None: self.out += lines

    def put(self, v: str, gap: float, centre: bool = False) -> None:
        """Mobject V under what came before, GAP below it, at the column's left (or centred)."""
        if self.first:
            self.add("%s.to_edge(UP, buff=0.3)" % v)
            self.first = False
        else:
            self.add("%s.move_to(UP * (bottom - %.2f - %s.height / 2))" % (v, gap, v))
        self.add("%s.set_x(0)" % v if centre else "%s.align_to(LEFT * %.2f, LEFT)" % (v, -X0))
        self.add("bottom = %s.get_bottom()[1]" % v)


def solution_code(p) -> str:
    c = _Code()
    head = list(p.lines) + ([("%s %s" % (p.so_label, p.so)).strip()] if p.so else [])
    if head and sum(len(h) for h in head) <= 170:   # (a long passage stays on the problem's screen: the board is for the why)
        top = []
        for h in head:
            v = c.name()
            c.add("%s = Paragraph(%s, width=%.1f, font_size=23, color=GREY)" % (v, _q(h), W))
            c.put(v, 0.14)
            top.append(v)
        v = c.name()
        c.add("%s = Line(LEFT * %.2f, RIGHT * %.2f, stroke_width=2, color=GREY)" % (v, -X0, -X0))
        c.put(v, 0.22, True)
        c.add("self.play(FadeIn(VGroup(%s, %s)), run_time=0.6)" % (", ".join(top), v))   # (played, not added: a frame's refresh covers only what a play moved)
    for s in p.steps:
        v = c.name()
        c.add("%s = Paragraph(%s, width=%.1f, font_size=25)" % (v, _q(s.words), W))
        c.put(v, 0.34)
        c.add("self.play(Write(%s), run_time=1.2)" % v)
        if s.fig:
            g = c.name()
            FIGS[s.fig[0]](c, g, *s.fig[1:])
            c.add("if %s.width > %.1f: %s.scale_to_fit_width(%.1f)" % (g, W, g, W))
            c.put(g, 0.3, True)
            c.add("self.play(FadeIn(%s), run_time=1.0)" % g)
        c.add("self.wait(1.2)", "self.next_slide()")
    return "\n".join(c.out) + "\n"


# ---- the figures: each makes a VGroup named G ----------------------------------------------------------------------------

def circles(c: _Code, g: str, how: str, t: "list[str]") -> None:
    """All S are M, and then all M are P ("nested": three rings, one in the next) or no M are P ("apart")."""
    s, m, p = (_q(x) for x in t)
    if how == "nested":
        c.add("%s = VGroup(Ellipse(width=5.4, height=3.0), Ellipse(width=4.0, height=2.0).shift(DOWN * 0.35), Ellipse(width=2.7, height=1.0).shift(DOWN * 0.75),"
              " Text(%s, font_size=24).shift(UP * 1.08), Text(%s, font_size=24).shift(UP * 0.2), Text(%s, font_size=24).shift(DOWN * 0.75))" % (g, p, m, s))
    else:
        c.add("%s = VGroup(Ellipse(width=3.4, height=2.4).shift(LEFT * 1.75), Ellipse(width=2.4, height=1.0).shift(LEFT * 1.75 + DOWN * 0.45),"
              " Ellipse(width=2.8, height=1.8).shift(RIGHT * 1.9), Text(%s, font_size=24).shift(LEFT * 1.75 + UP * 0.65),"
              " Text(%s, font_size=24).shift(LEFT * 1.75 + DOWN * 0.45), Text(%s, font_size=24).shift(RIGHT * 1.9))" % (g, m, s, p))


def same(c: _Code, g: str, lines: "list[str]") -> None:
    """The same form in real words: two premises, a rule, the conclusion, in a box."""
    c.add("%s_t = VGroup(Text(%s, font_size=24), Text(%s, font_size=24), Text(%s, font_size=24)).arrange(DOWN, buff=0.16, aligned_edge=LEFT)"
          % (g, _q(lines[0]), _q(lines[1]), _q("So: " + lines[2])),
          "%s = VGroup(%s_t, SurroundingRectangle(%s_t, buff=0.22))" % (g, g, g))


def world(c: _Code, g: str, t: "list[str]", kinds: "list[int]") -> None:
    """A world as a table: a row a thing, a column a term, yes or no."""
    c.add("%s_h = VGroup(%s).arrange(RIGHT, buff=0.55)" % (g, ", ".join("Text(%s, font_size=20)" % _q(x) for x in t)))
    rows = []
    for i, k in enumerate(kinds):
        label = "one thing" if i == 0 else "another"
        c.add("%s_l%d = Text(%s, font_size=20, color=GREY)" % (g, i, _q(label)),
              "%s_l%d.next_to(%s_h, LEFT, buff=0.5).set_y(%s_h.get_y() - %.2f)" % (g, i, g, g, 0.5 * (i + 1)))
        cells = []
        for j in range(len(t)):
            v = "%s_c%d_%d" % (g, i, j)
            c.add("%s = Text(%s, font_size=22)" % (v, _q("yes" if k >> j & 1 else "no")),
                  "%s.set_x(%s_h[%d].get_x()).set_y(%s_h.get_y() - %.2f)" % (v, g, j, g, 0.5 * (i + 1)))
            cells.append(v)
        rows.append("%s_l%d, %s" % (g, i, ", ".join(cells)))
    c.add("%s = VGroup(%s_h, %s)" % (g, g, ", ".join(rows)))


def chain(c: _Code, g: str, t: "list[str]", cut: bool) -> None:
    """a → b → c → d; the last arrow struck through when the last link is a No."""
    parts = []
    for i, x in enumerate(t):
        parts.append("Text(%s, font_size=22)" % _q(x))
        if i < len(t) - 1: parts.append("Arrow(LEFT * 0.3, RIGHT * 0.3, buff=0)")
    c.add("%s = VGroup(%s).arrange(RIGHT, buff=0.16)" % (g, ", ".join(parts)))
    if cut: c.add("%s.add(Line(%s[5].get_center() + DOWN * 0.2 + LEFT * 0.1, %s[5].get_center() + UP * 0.2 + RIGHT * 0.1, stroke_width=4))" % (g, g, g))


def table(c: _Code, g: str, names: "list[str]", cols: "list[tuple]", mark) -> None:
    """A truth table: a column a letter, then a column each of COLS (heading, formula); MARK: the row to box."""
    heads = list(names) + [h for h, _f in cols]
    c.add("%s_h = VGroup(%s).arrange(RIGHT, buff=0.5)" % (g, ", ".join("Text(%s, font_size=20)" % _q(h) for h in heads)))
    rows, boxed = [], ""
    for i, env in enumerate(en.rows(names)):
        vals = [env[n] for n in names] + [en.value(f, env) for _h, f in cols]
        cells = []
        for j, v in enumerate(vals):
            x = "%s_c%d_%d" % (g, i, j)
            c.add("%s = Text(%s, font_size=22%s)" % (x, _q("T" if v else "F"), ", color=GREY" if j < len(names) else ""),
                  "%s.set_x(%s_h[%d].get_x()).set_y(%s_h.get_y() - %.2f)" % (x, g, j, g, 0.46 * (i + 1)))
            cells.append(x)
        c.add("%s_r%d = VGroup(%s)" % (g, i, ", ".join(cells)))
        rows.append("%s_r%d" % (g, i))
        if mark is not None and env == mark: boxed = "%s_r%d" % (g, i)
    c.add("%s = VGroup(%s_h, %s)" % (g, g, ", ".join(rows)))
    if boxed: c.add("%s.add(SurroundingRectangle(%s, buff=0.1))" % (g, boxed))


def cards(c: _Code, g: str, faces: "list[str]", turn: "list[int]") -> None:
    """The four cards, "turn" under the ones to turn over."""
    parts = []
    for i, f in enumerate(faces):
        v = "%s_k%d" % (g, i)
        c.add("%s = VGroup(RoundedRectangle(width=1.45, height=1.7, corner_radius=0.15), Text(%s, font_size=%d))" % (v, _q(f), 28 if len(f) < 6 else 22))
        parts.append(v)
    c.add("%s = VGroup(%s).arrange(RIGHT, buff=0.3)" % (g, ", ".join(parts)))
    for i in turn:
        c.add("%s.add(Text('turn', font_size=20).next_to(%s_k%d, DOWN, buff=0.15))" % (g, g, i))


FIGS = {"circles": circles, "same": same, "world": world, "chain": chain, "table": table, "cards": cards}
