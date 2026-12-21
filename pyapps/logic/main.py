"""
Logic — practise reasoning, from everyday arguments to syllogisms, statements and fallacies.
Built on py/study.py, as Math is.
  Practice   skills by level (skills.py: makers that build a problem, its answer and its explanation from the same
             draws; engine.py decides every answer by a search for a counterexample or a truth table: never a model).
             Answered by a tap on a choice. Hint plays the explanation a step at a time, Show me why all of it
             (board.py: circles, the same shape in words you know, a truth table). Five right in a row: mastered.
  Lessons    short animated explainers (lessons/*.py: scenes), read aloud in the settings' voice; cards with each
             one's last picture (made on the Mac: tools/math-lessons.py logic).
  Ask        any question about reasoning: a model writes an explainer as a scene (ask.py's instructions), checked
             by running it, kept with the lessons.
Opening the app turns no radio on: the drills need none. Lessons and Ask turn Wi-Fi on when they are opened (the
voice and the model are the Studio's). TeX for the board: texd in this folder (the deploy's copy).
Data (app.data): progress.json (per skill: streak, best, right, tries), asked/, vo/, scenes/ (as Math's: py/study.py).
"""
import os

import kit
from slate import BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, LEFT, MARGIN, SANS, SEMI, Draw, Ev

import skills
import study
import voiceover as vo

HERE = os.path.dirname(os.path.abspath(__file__))

HOT_CHOICE0 = 20          # (the screens' own; the base's: study.HOT_…)
PT, PAD = 12.0, 22.0      # an argument's type, and the room inside its box
CARD_W, CARD_H = 132.0, 150.0


class LogicSettings(kit.Settings):
    title = "Logic"
    voice: str = kit.VoicePick("Voice", default=vo.VOICE, default_name=vo.VOICE_NAME, heading="Lessons",
                               note="Reads the lessons aloud, through headphones.")
    model: str = kit.ModelPick("Model", heading="Ask", note="Writes the explainers you ask for.")


class Problem(study.ProblemScreen):
    """A problem of one skill: the question, the argument in its box (premises, then the conclusion under a rule), and
    the choices to tap."""
    name = "logic_problem"
    how_label = "Show me why"
    app: "LogicApp"

    def box_h(self) -> float:
        """The argument's box: its lines, the cards, the conclusion."""
        land = DW > 900
        pad = 16.0 if land else PAD
        card_h = 112.0 if land else CARD_H
        a, p, w = self.app, self.p, DW - 2 * MARGIN - 2 * pad
        reqs = [(SANS, PT, w, l) for l in p.lines]
        if p.so: reqs.append((BOLD, PT, w - (64 if p.so_label else 0), p.so))
        if reqs: a.text_lines_many(reqs)
        lh = a.line_h(SANS, PT)
        h = sum(a.text_lines(SANS, PT, w, l) * lh + (6 if land else 8) for l in p.lines)
        if p.cards: h += card_h + (14 if land else 20)
        if p.so: h += (14 if land and p.lines else 18 if p.lines else 0) + a.text_lines(BOLD, PT, w - (64 if p.so_label else 0), p.so) * a.line_h(BOLD, PT)
        return h + 2 * pad - ((6 if land else 8) if p.lines and not p.so and not p.cards else 0)

    def draw_problem(self, d: Draw, y: float) -> float:
        land = DW > 900
        pad = 16.0 if land else PAD
        card_h = 112.0 if land else CARD_H
        p, w = self.p, DW - 2 * MARGIN
        d.text_box(SANS, 11, MARGIN, y - 6, w, 34 if land else 40, CENTRE, DARK, p.question)
        y += 34 if land else 46
        h = self.box_h()
        d.round_frame(MARGIN, y, w, h, 22, 2.5, BLACK)
        x, iw, yy = MARGIN + pad, w - 2 * pad, y + pad
        for l in p.lines:
            yy = d.text_wrap(SANS, PT, x, yy, iw, 0, 0, LEFT, BLACK, l) + (6 if land else 8)
        if p.cards:
            gap = (iw - 4 * CARD_W) / 3
            for i, f in enumerate(p.cards):
                cx = x + i * (CARD_W + gap)
                d.round_frame(cx, yy + 4, CARD_W, card_h, 14, 3, BLACK)
                d.text_box(BOLD, 13 if len(f) < 6 else 10.5, cx, yy + 4, CARD_W, card_h, CENTRE, BLACK, f)
            yy += card_h + (14 if land else 20)
        if p.so:
            if p.lines:
                d.hline(x, x + iw, yy + 4, 1.5, GRAY)
                yy += 14 if land else 18
            if p.so_label:
                d.text(SANS, PT, x, yy, GRAY, p.so_label)
                d.text_wrap(BOLD, PT, x + 64, yy, iw - 64, 0, 0, LEFT, BLACK, p.so)
            else: d.text_wrap(BOLD, PT, x, yy, iw, 0, 0, LEFT if p.lines else CENTRE, BLACK, p.so)
        y += h + (8 if land else 14)
        d.text_box(SANS, 9.5, MARGIN, y, w, 26 if land else 30, CENTRE, GRAY, self.streak_line())
        return y + (32 if land else 44)

    def side_by_side(self) -> bool:
        cs = self.p.choices
        return len(cs) == 2 and all(len(c) <= 20 for c in cs)

    def draw_answer(self, d: Draw, y: float) -> None:
        land = DW > 900
        a, cs, w = self.app, self.p.choices, DW - 2 * MARGIN
        if self.side_by_side():
            cw, ch = (w - 20) / 2, (96 if land else 120)
            for i, c in enumerate(cs):
                x = MARGIN + i * (cw + 20)
                d.round_frame(x, y, cw, ch, 22, 3, BLACK)
                d.text_box(SEMI, 13, x, y, cw, ch, CENTRE, BLACK, c)
                d.hot(HOT_CHOICE0 + i, x, y, cw, ch, 22)
            return
        counts = a.text_lines_many([(SEMI, 11, w - 2 * PAD, c) for c in cs]) if cs else []
        clh = a.line_h(SEMI, 11)
        base_h, gap = (58.0, 9.0) if land else (72.0, 12.0)
        for i, c in enumerate(cs):   # (a row each: a choice may be a whole sentence, on two lines)
            n = counts[i]
            h = base_h if n <= 1 else base_h + (n - 1) * clh
            d.round_frame(MARGIN, y, w, h, 20, 2.5, BLACK)
            if n <= 1: d.text_box(SEMI, 11, MARGIN + PAD, y, w - 2 * PAD, h, LEFT, BLACK, c)
            else: d.text_wrap(SEMI, 11, MARGIN + PAD, y + (11 if land else 16), w - 2 * PAD, 0, 0, LEFT, BLACK, c)
            d.hot(HOT_CHOICE0 + i, MARGIN, y, w, h, 20)
            y += h + gap

    def answer_line(self) -> str: return "The answer: %s" % self.p.choices[self.p.right]
    def show_how(self, hints: bool) -> None: self.app.push(Solution, self.p, hints)

    def tap(self, hot: int, e: Ev) -> None:
        if self.result_tap(hot): return
        if HOT_CHOICE0 <= hot < HOT_CHOICE0 + len(self.p.choices) and self.result is None:
            self.answered(*self.p.pick(hot - HOT_CHOICE0))


class Skills(study.SkillsScreen):
    name = "logic_skills"
    problem = Problem


class Solution(study.SolutionScreen):
    """A problem's explanation on the board: all of it (Show me why), or a step at a time (Hint: Next step)."""
    name = "logic_solution"
    how_title = "Why"

    def __init__(self, app: "LogicApp", p: "skills.Problem", hints: bool, still: "int | None" = None):
        import board
        super().__init__(app, board.solution_code(p), hints, still)
        self.p = p


class Lesson(study.LessonScreen):
    name = "logic_lesson"


class Ask(study.AskScreen):
    """A question about reasoning → an explainer: a model writes the scene (ask.py's instructions)."""
    name = "logic_ask"
    intro = "Ask anything about reasoning: it is explained on the board, read aloud, and kept with the lessons."
    examples = ["What is a straw man?", "What is modus tollens?", "What does 'begging the question' mean?",
                "Why isn't correlation causation?"]
    lesson = Lesson

    def system(self) -> str:
        import ask
        return ask.system()

    def enter(self) -> None:
        study.AskScreen.enter(self)
        self.app.wifi_do("auto_on")   # (the model is the Studio's: the drills needed no Wi-Fi)


class Lessons(study.LessonsScreen):
    name = "logic_lessons"
    lesson, ask, glyph = Lesson, Ask, "∴"

    def enter(self) -> None:
        study.LessonsScreen.enter(self)
        self.app.wifi_do("auto_on")   # (a lesson's voice is fetched: Wi-Fi comes up while its card is chosen)


class Home(study.Home):
    name = "logic"
    title = "Logic"
    parts = [("Practice", "Arguments to test, explained step by step", Skills),
             ("Lessons", "Short animated explainers, read aloud", Lessons),
             ("Ask", "Any reasoning question, on the board", Ask)]
    skills_line = "%d skills, from everyday arguments to fallacies"


class LogicApp(study.App):
    id = "logic"
    home = Home
    settings = LogicSettings
    skills = skills.REG


app = LogicApp()


def goto_practice(a: LogicApp) -> None: a.push(Skills)
def goto_lessons(a: LogicApp) -> None: a.push(Lessons)
def goto_ask(a: LogicApp) -> None: a.push(Ask)


def goto_problem(a: LogicApp, sid: str = "sy-follows", seed: str = "2") -> None:
    a.push(Problem, sid, int(seed))


def goto_solution(a: LogicApp, sid: str = "sy-follows", seed: str = "2", n: str = "-1") -> None:
    """(`shot logic+solution:SKILL:SEED:N`: frame N of the explanation, made at once)"""
    a.push(Solution, skills.make(sid, int(seed)), False, int(n))


def goto_lesson(a: LogicApp, name: str = "1-valid", n: str = "-1") -> None:
    """(`shot logic+lesson:NAME:N`: a lesson's frame N, made at once)"""
    a.push(Lesson, study.card(os.path.join(HERE, "lessons", name + ".py"), False), None, int(n))
