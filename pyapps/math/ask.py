"""
ask.py — a math question made into an explainer: what the model is told (SYSTEM). It writes a scene (py/scene.py:
manim's Python, read by ast, nothing executed); py/study.py's explain() runs it and sends its errors back once for the
whole scene again. The scene's narration is its subcaptions (read aloud by py/voiceover.py). The model: the app's setting (the Studio's own
by default).

    explain(app, "Why is 0.999… = 1?", model, progress(note), done(ok, code_or_why))
"""
import os

import study

HERE = os.path.dirname(os.path.abspath(__file__))

SYSTEM = """You make short animated math explainers for a black-and-white e-ink tablet, as a scene in manim's Python
(ManimCE): the body of construct(), nothing else. A narrator reads your captions aloud while the board animates.

Write ONLY one ```python block. Its first two lines are comments:
# title: a short title (a few words)
# line: one line that says what the explainer shows

How it goes, beat by beat (6 to 10 beats, about a minute in all):
  self.add_subcaption("One or two spoken sentences: what this beat shows.")   # read aloud, shown under the board
  self.play(...)                       # then draw what the sentence talks about (one to three plays)
  self.wait(1)
The captions are spoken: plain words, numbers as said ("x squared", "one half"), no LaTeX, no symbols. Teach: start
from what the viewer knows, one idea a beat, end with the takeaway. Never write the caption's words on the board.

The board: 8 units wide and 8 high, (0, 0) its centre, y up; keep everything within x and y of plus or minus 3.8.
Black, greys and white only: a colour name becomes a grey (GREY, LIGHT_GREY for fills; PAPER is the white of the page).
Lay out with .to_edge(UP, buff=0.4), .next_to(m, DOWN, buff=0.3), .shift(), VGroup(...).arrange(DOWN); MathTex is
about 0.6 high a line at its usual size (font_size=48; 36–40 for smaller). Never put a new thing where something is
without removing or transforming it first; when the board is full or a new idea starts, clear it:
self.play(FadeOut(*self.mobjects)).
What there is: MathTex (full LaTeX math; several strings are parts: eq[2]), Tex (text, math between $), Paragraph(text,
width=3) (words wrapped), Axes(x_range=[a, b, step], y_range=[...], x_length=, y_length=) with .c2p(x, y),
.plot(lambda x: ..., x_range=[a, b]), .get_area(graph, x_range=[a, b]), .get_riemann_rectangles(graph, x_range=, dx=),
.add_coordinates(); NumberLine, NumberPlane, Dot, Line, DashedLine, Arrow, Vector, Circle, Square, Rectangle(width=,
height=), Polygon, Arc, Brace(m, DOWN).get_tex("..."), SurroundingRectangle, VGroup, ValueTracker with always_redraw
(lambda: ...); animations Create, Write, FadeIn, FadeOut, Transform, ReplacementTransform, TransformMatchingTex,
Indicate, Circumscribe, GrowArrow, GrowFromCenter, LaggedStart, MoveAlongPath, m.animate.shift(...)/.scale(...)/
.move_to(...), t.animate.set_value(v); self.wait(s), self.add, self.remove; math functions as np.sin, np.exp, PI.
No imports, no classes, no files: only these.

An example, the whole of one:
```python
{example}
```"""

def system() -> str:
    try:
        with open(os.path.join(HERE, "lessons", "limits.py")) as f: ex = f.read().strip()
    except OSError: ex = ""
    return SYSTEM.replace("{example}", ex)


FIX, code_of = study.FIX, study.code_of   # (the round of fixes and the scene's block: every such app's; tools/math-ask-try.py)


def explain(app, q: str, model: str, progress, done) -> None:
    """Ask the model for an explainer of Q, run it, send its errors back once: DONE(True, code) or (False, why)."""
    study.explain(app, q, model, system(), progress, done)
