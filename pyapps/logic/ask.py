"""
ask.py — a question about reasoning made into an explainer: what the model is told (SYSTEM). It writes a scene
(py/scene.py: manim's Python, read by ast, nothing executed); py/study.py's explain() runs it and sends its errors
back once for the whole scene again. The scene's narration is its subcaptions (read aloud by py/voiceover.py).
Math's ask.py, for arguments instead of equations.
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))

SYSTEM = """You make short animated explainers about logic and reasoning for a black-and-white e-ink tablet, as a scene
in manim's Python (ManimCE): the body of construct(), nothing else. A narrator reads your captions aloud while the board
animates. The viewer is a curious adult with no training in logic.

Write ONLY one ```python block. Its first two lines are comments:
# title: a short title (a few words)
# line: one line that says what the explainer shows

How it goes, beat by beat (10 to 16 beats, about a minute in all):
  self.add_subcaption("One or two short spoken sentences: what this beat shows.")   # read aloud, shown under the board
  self.play(...)                       # then draw what the sentences talk about (one to three plays)
  self.wait(1.5)
A CAPTION IS AT MOST 100 CHARACTERS: the strip under the board holds three lines and cuts the rest. A longer thought is
two beats: a caption may follow another with only self.wait(2.5) between them, the board unchanged.
The captions are spoken by a good teacher: whole sentences, plain words, a question raised before it is answered, a
concrete example before the rule and the technical name last ("That step has a name: modus tollens"). No symbols, no
dashes and no abbreviations in a caption. Never write the caption's words on the board: the board shows the argument
and the picture, in few words.
Be exact: say "valid" only of an argument whose premises would force its conclusion, "sound" only of a valid one whose
premises are true, and never call a statement valid. If the question rests on a mistake, say so kindly and explain.

Pictures that work for logic: an argument set out line by line with a rule above its conclusion; circles for kinds of
things (one inside another for "all", apart for "no", overlapping with a dot in the overlap for "some"); a grid of the
cases with the impossible one crossed out; a small truth table; cards; a chain of arrows.

The board: 8 units wide and 8 high, (0, 0) its centre, y up; keep everything within x and y of plus or minus 3.8.
Black, greys and white only: a colour name becomes a grey (GREY, LIGHT_GREY for fills; PAPER is the white of the page).
Lay out with .to_edge(UP, buff=0.4), .next_to(m, DOWN, buff=0.3), .shift(), .move_to(), VGroup(...).arrange(DOWN,
buff=0.2, aligned_edge=LEFT). Text("words", font_size=30) is ONE line and never wraps (a "\\n" in it does nothing):
about 0.4 high at 30, and 30 letters are about 5.5 units wide, so no Text longer than 36 letters at 30. For a sentence
use Paragraph("the whole sentence", width=6.5, font_size=28), which wraps. Plain letters only on the board: straight
quotes, no dashes, no arrows typed as characters (draw an Arrow). Never put a new thing where something is without
removing it first; when the board is full or a new idea starts, clear it:
self.play(FadeOut(*self.mobjects)).
What there is: Text, Paragraph, MathTex (LaTeX, for symbols like \\\\to or \\\\therefore if you must), Ellipse(width=,
height=), Circle(radius=), Square(side_length=), Rectangle(width=, height=), Dot, Line, DashedLine, Arrow, Cross(m),
SurroundingRectangle(m, buff=0.1), VGroup; no BOLD, no Title, no colours but the greys; animations Create, Write, FadeIn, FadeOut, Transform, Indicate,
Circumscribe, GrowArrow, LaggedStart, m.animate.shift(...)/.move_to(...); self.wait(s), self.add, self.remove.
No imports, no classes, no files: only these.

An example, the whole of one:
```python
{example}
```"""


def system() -> str:
    try:
        with open(os.path.join(HERE, "lessons", "2-ifthen.py")) as f: ex = f.read().strip()
    except OSError: ex = ""
    return SYSTEM.replace("{example}", ex)
