"""
Math — learn and practise math, middle school to college, on the board. Three parts:
  Practice   skills by level (skills.py: templates that make a problem and its worked solution from the same
             numbers: never a model). Answer by choices, typed, or said aloud; Hint plays the solution a step at a
             time, Show me how all of it (each step's sentence beside its line, a copy of the line above flying down
             to become the next). Five right in a row: mastered.
  Lessons    short animated explainers (lessons/*.py: py/scene.py's manim-style scenes), read aloud in the settings'
             voice (Micah v1's unless changed: py/voiceover.py; captions on the screen without headphones or Wi-Fi); cards
             with each one's last picture.
  Ask        any math question: a model writes an explainer as a scene (ask.py), checked by running it (one round
             of its errors sent back), kept with the lessons as a card of its own.
TeX is set by texd (MathJax 4 in QuickJS) beside this file. Data (app.data): progress.json (per skill: streak, best,
right, tries), asked/ID.py + ID.json (an explainer asked for: its scene and card), vo/ (the voice's audio, kept),
scenes/ (a lesson's frames, made once: scene.frames_key).
"""
import os

import kit
import slate
from slate import BLACK, CENTRE, DARK, DH, DW, GRAY, LEFT, MARGIN, MONO, SANS, SEMI, WHITE, Draw, Ev

import skills
import study
import voiceover as vo

HERE = os.path.dirname(os.path.abspath(__file__))
HOT_CHECK, HOT_SAY, HOT_CHOICE0, HOT_MODE0 = 2, 6, 20, 30   # (the screens' own; the base's: study.HOT_…)
MODES = [("choices", "Choices"), ("type", "Type"), ("say", "Say")]


class MathSettings(kit.Settings):
    title = "Math"
    answer: str = kit.Choice("Answer by", ["choices", "type", "say"], default="choices", names=["Choices", "Typing", "Saying it"],
                             heading="Practice", note="How a problem first asks for its answer.")
    voice: str = kit.VoicePick("Voice", default=vo.VOICE, default_name=vo.VOICE_NAME, heading="Lessons",
                               note="Reads the lessons aloud, through headphones.")
    model: str = kit.ModelPick("Model", heading="Ask", note="Writes the explainers you ask for.")


# ---- practice ---------------------------------------------------------------------------------------------------------

class Problem(study.ProblemScreen):
    """A problem of one skill: the question, the problem, and the answer by choices, typed or said."""
    name = "math_problem"
    app: "MathApp"

    def __init__(self, app: "MathApp", sid: str, seed: "int | None" = None):
        self.mode = app.settings.answer if app.settings.answer in dict(MODES) else "choices"
        super().__init__(app, sid, seed)

    def fresh(self) -> None:
        self.picked = -1
        self.typed, self.heard, self.rec = "", "", "off"
        self.ed = "math-%d" % self.seed
        self.app.text = ""
        try:
            import scene
            self.problem = scene.still(scene.MathTex(*self.p.parts))
            self.choice_frames = [scene.still(scene.MathTex(c)) for c in self.p.choices]
            self.q = scene.still(scene.Tex(self.p.question)) if "$" in self.p.question else None
            self.why_not = ""
        except ValueError as e:   # (no texd here: the problem as text)
            self.problem = self.q = None
            self.choice_frames = [None] * 4
            self.why_not = str(e)

    def leave(self) -> None:
        if self.app.recording(): self.app.record_stop()

    def draw_problem(self, d: Draw, y: float) -> float:
        w = DW - 2 * MARGIN
        land = DW > DH
        qh, ph = (34, 124) if land else (44, 180)
        if self.q or self.problem:
            import scene
        if self.q: scene.draw_fit(d, self.q, (MARGIN, y, w, qh), max_u=62 if land else 70)
        else: d.text_box(SANS, 11.5 if land else 12, MARGIN, y, w, qh, CENTRE, DARK, self.p.question.replace("$", ""))
        y += qh + (6 if land else 10)
        if self.problem: scene.draw_fit(d, self.problem, (MARGIN, y, w, ph), max_u=82 if land else 96)
        else: d.text_box(MONO, 14, MARGIN, y, w, ph, CENTRE, BLACK, " ".join(self.p.parts))
        y += ph + (8 if land else 16)
        d.text_box(SANS, 9.5, MARGIN, y, w, 26 if land else 30, CENTRE, GRAY, self.streak_line())
        y += 30 if land else 44
        self.tabs(d, y, [m for m, _ in MODES].index(self.mode))
        return y + (56 if land else 70)

    def draw_answer(self, d: Draw, y: float) -> None:
        if self.mode == "choices": self.draw_choices(d, y)
        elif self.mode == "type": self.draw_type(d, y)
        else: self.draw_say(d, y)

    def tabs(self, d, y, sel):
        tw = (DW - 2 * MARGIN) / 3
        th = 44 if DW > DH else 50
        for i, (_m, name) in enumerate(MODES):
            x = MARGIN + i * tw
            if i == sel: d.round_rect(x + 6, y, tw - 12, th, th / 2, BLACK)
            else: d.round_frame(x + 6, y, tw - 12, th, th / 2, 2, BLACK)
            d.text_box(SEMI, 10.5, x + 6, y, tw - 12, th, CENTRE, WHITE if i == sel else BLACK, name)
            d.hot(HOT_MODE0 + i, x + 6, y, tw - 12, th, th / 2)

    def draw_choices(self, d, y):
        land = DW > DH
        cw, ch, gap = (DW - 2 * MARGIN - 20) / 2, (120.0 if land else 150.0), (14.0 if land else 20.0)
        if any(self.choice_frames):
            import scene
        for i, fr in enumerate(self.choice_frames):
            x, yy = MARGIN + (i % 2) * (cw + 20), y + (i // 2) * (ch + gap)
            d.round_frame(x, yy, cw, ch, 22, 3, BLACK)
            if fr: scene.draw_fit(d, fr, (x + 16, yy + 14, cw - 32, ch - 28), max_u=72 if land else 80)
            else: d.text_box(MONO, 12, x, yy, cw, ch, CENTRE, BLACK, self.p.choices[i])
            d.hot(HOT_CHOICE0 + i, x, yy, cw, ch, 22)

    def draw_type(self, d, y):
        w = DW - 2 * MARGIN
        land = DW > DH
        d.text_wrap(SANS, 9.5, MARGIN, y - (6 if land else 8), w, 1 if land else 2, 0, LEFT, GRAY,
                    "%s   (a fraction as 3/4, a pair as 2, -1)" % self.p.ask.replace("?", "…"))
        y += 28 if land else 40
        bh = 72 if land else 84
        d.round_frame(MARGIN - 10, y, w - 170, bh, 14, 2.5, BLACK)
        d.editor(self.ed, MARGIN + 6, w - 196, 14, y + 10, y + bh - 4, y + bh - 4, kb=True, text=self.typed, page_keys=0, single=1,
                 fx=MARGIN - 6, fw=w - 178,
                 keys="number")   # (the ten-key pad, no suggestions: the field ends above slate.KB_KEYS)
        d.button(HOT_CHECK, DW - MARGIN - 150, y, 150, bh, "Check", 1)

    def draw_say(self, d, y):
        a = self.app
        w = DW - 2 * MARGIN
        if self.rec == "on":
            d.round_frame(MARGIN, y, w, 7 * 12 + 24, 22, 3, BLACK)
            d.vglyph(MARGIN + 12, y + 12, 3, int((w - 24) / 12))   # (the mic is on: its glyph, the rule)
            d.button(HOT_SAY, MARGIN, y + 130, w, 84, "Done", 1)
            d.text_box(SANS, 10, MARGIN, y + 230, w, 40, CENTRE, DARK, "Say your answer, then Done")
        elif self.rec == "busy":
            d.text_box(SANS, 11, MARGIN, y + 40, w, 60, CENTRE, DARK, "Listening to what you said…")
        else:
            d.button(HOT_SAY, MARGIN, y, w, 96, "Tap, then say your answer", 1)
            note = ("Heard: “%s”. " % self.heard if self.heard else "") + ("Needs a headset with a mic." if a.mic() <= 0 else 'Say it as "x equals minus three halves" or "two and minus one".')
            d.text_wrap(SANS, 9.5, MARGIN, y + 116, w, 3, 0, CENTRE, GRAY, note)

    def answer_line(self) -> str: return "The answer: %s" % self.plain_answer()

    def plain_answer(self):
        p = self.p
        if p.kind == "pair": return "x = %s, y = %s" % (skills.plain(p.answer[0]), skills.plain(p.answer[1]))
        if p.kind == "set": return " or ".join("x = %s" % skills.plain(v) for v in p.answer)
        return "%s = %s" % (p.var, skills.plain(p.answer))

    def show_how(self, hints: bool) -> None: self.app.push(Solution, self.p, hints)

    def tap(self, hot: int, e: Ev) -> None:
        a = self.app
        if self.result_tap(hot): return
        if HOT_MODE0 <= hot < HOT_MODE0 + 3:
            self.mode = MODES[hot - HOT_MODE0][0]
            if a.recording(): a.record_stop()
            self.rec = "off"
            a.redraw()
        elif HOT_CHOICE0 <= hot < HOT_CHOICE0 + 4 and self.result is None:
            i = hot - HOT_CHOICE0
            ok = i == self.p.right
            why = "" if ok else self.p.check(self.choice_value(i))[1]
            self.answered(ok, why)
        elif hot == HOT_CHECK: self.check_typed(a.text or "")
        elif hot == HOT_SAY: self.say()

    def choice_value(self, i):   # (a choice's value, for the reason a usual mistake has)
        tex = self.p.choices[i]
        return tex.replace("\\frac{", "").replace("}{", "/").replace("}", "").replace("x = ", "").replace(",\\ ", ",").replace("(", "").replace(")", "")

    def check_typed(self, text):
        if not text.strip(): return
        self.typed = text
        self.answered(*self.p.check(text))

    def say(self):
        a = self.app
        if self.rec == "on": a.record_stop(); return
        if a.mic() <= 0: a.toast("A headset with a mic is needed"); return
        path = os.path.join(a.data, "answer.wav")

        def on(what, v):
            if what == "done":
                self.rec = "busy"
                a.transcribe(path, heard)
            elif what == "err": self.rec = "off"; a.toast(str(v))
            a.redraw()

        def heard(ok, text):
            self.rec = "off"
            if not ok: a.toast(str(text)); a.redraw(); return
            self.heard = text.strip()
            v = skills.parse(self.heard, self.p.kind)
            if v is None: a.redraw(); return
            self.answered(*self.p.check(self.heard))
        self.rec = "on"
        a.record(path, on, max_s=30, wave=True)
        a.redraw()

    def other(self, e: Ev) -> None:
        if e.type == "enter": self.check_typed(e.text or "")
        elif e.type == "kb": self.app.redraw()


class Skills(study.SkillsScreen):
    name = "math_skills"
    problem = Problem


class Solution(study.SolutionScreen):
    """A problem's worked solution on the board: all of it (Show me how), or a step at a time (Hint: Next step)."""
    name = "math_solution"

    def __init__(self, app: "MathApp", p: "skills.Problem", hints: bool, still: "int | None" = None):
        super().__init__(app, skills.solution_code(p), hints, still)
        self.p = p


# ---- lessons and ask ---------------------------------------------------------------------------------------------------

class Lesson(study.LessonScreen):
    name = "math_lesson"


class Ask(study.AskScreen):
    """A math question → an explainer: a model writes the scene (ask.py's instructions), kept with the lessons."""
    name = "math_ask"
    intro = "Ask any math question: it is explained on the board, read aloud, and kept with the lessons."
    examples = ["Why is 0.999… equal to 1?", "What does a derivative mean?", "How do I complete the square?",
                "Why can't we divide by zero?"]
    lesson = Lesson

    def system(self) -> str:
        import ask
        return ask.system()


class Lessons(study.LessonsScreen):
    name = "math_lessons"
    lesson, ask, glyph = Lesson, Ask, "∑"


# ---- the app ----------------------------------------------------------------------------------------------------------

class Home(study.Home):
    name = "math"
    title = "Math"
    parts = [("Practice", "Problems at your level, solved step by step", Skills),
             ("Lessons", "Short animated explainers, read aloud", Lessons),
             ("Ask", "Any math question, explained on the board", Ask)]
    skills_line = "%d skills, from middle school to college"


class MathApp(study.App):
    id = "math"
    home = Home
    settings = MathSettings
    skills = skills.REG


app = MathApp()


def goto_practice(a: MathApp) -> None: a.push(Skills)
def goto_lessons(a: MathApp) -> None: a.push(Lessons)
def goto_ask(a: MathApp) -> None: a.push(Ask)


def goto_problem(a: MathApp, sid: str = "hs-both-sides", seed: str = "7", mode: str = "") -> None:
    a.push(Problem, sid, int(seed))
    if mode: a.top().mode = mode


def goto_solution(a: MathApp, sid: str = "hs-brackets", seed: str = "3", n: str = "-1") -> None:
    """(`shot math+solution:SKILL:SEED:N`: frame N of the solution, made at once: the guide's pictures)"""
    a.push(Solution, skills.make(sid, int(seed)), False, int(n))


def goto_lesson(a: MathApp, name: str = "limits", n: str = "-1") -> None:
    """(`shot math+lesson:NAME:N`: a lesson's frame N, made at once)"""
    a.push(Lesson, study.card(os.path.join(HERE, "lessons", name + ".py"), False), None, int(n))
