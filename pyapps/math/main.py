"""
Math — learn and practise math, middle school to college, on the board (2026-12-07; docs/proposal-practice.md, from
lab/scene's demos). Three parts:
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
import json
import os
import threading
import time

import kit
import slate
from slate import (BLACK, BOLD, CENTRE, DARK, DW, DH, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, MONO, PALE, SANS,
                   SEMI, WHITE, Draw, Ev, Screen)

import ask
import scene
import sceneplay
import skills
import voiceover as vo

HERE = os.path.dirname(os.path.abspath(__file__))
CAP_H = 170.0                                              # a lesson's caption strip (its narration's words)
BOX = (0.0, HEADER_H + 4, DW, DH - HEADER_H - 4)           # a solution's board
BOX_CAP = (0.0, HEADER_H + 4, DW, DH - HEADER_H - 4 - CAP_H)
CAP = (0.0, DH - CAP_H, DW, CAP_H - 36)
MASTERED = 5                                                # right in a row
HOT_PART0, HOT_SKILL0, HOT_CHOICE0, HOT_MODE0, HOT_EX0 = 10, 100, 20, 30, 40
HOT_RIGHT, HOT_CHECK, HOT_NEXT, HOT_HOW, HOT_AGAIN, HOT_SAY, HOT_GO = 1, 2, 3, 4, 5, 6, 7
MODES = [("choices", "Choices"), ("type", "Type"), ("say", "Say")]
EXAMPLES = ["Why is 0.999… equal to 1?", "What does a derivative mean?", "How do I complete the square?",
            "Why can't we divide by zero?"]


class MathSettings(kit.Settings):
    title = "Math"
    answer: str = kit.Choice("Answer by", ["choices", "type", "say"], default="choices", names=["Choices", "Typing", "Saying it"],
                             heading="Practice", note="How a problem first asks for its answer.")
    voice: str = kit.VoicePick("Voice", default=vo.VOICE, default_name=vo.VOICE_NAME, heading="Lessons",
                               note="Reads the lessons aloud, through headphones.")
    model: str = kit.ModelPick("Model", heading="Ask", note="Writes the explainers you ask for.")

    def lesson_voice(self) -> str:
        """The voice's id; "" for none (a value from before 2026-12-07, when this was a switch: "1" on, "0" off)."""
        v = self.voice
        return vo.VOICE if v in ("", "1") else "" if v in (kit.NO_VOICE, "0") else v


KEEP_SCENES = 40   # (lessons' frames kept in app.data/scenes/: the newest; each ~30–90 KB)


def run_scene(code: str, box, on_done=None, keep: "str | None" = None):
    """CODE made into a scene in a thread (its frames appear in sc.frames as they are made; sc.done once all are).
    KEEP: a folder where the frames are kept once made, and read from the next time (a lesson: made in ~2 s on the
    Kindle, read in well under one; the user, 2026-12-07: "Why can't we cache it so it only builds once?")."""
    aspect = box[3] / box[2]
    sc = scene.Scene(aspect=aspect)
    sc.done, sc.ms, sc.kept = False, 0.0, False

    def make():
        t = time.monotonic()
        path = os.path.join(keep, scene.frames_key(code, aspect) + ".frames") if keep else None
        try:
            frames = scene.load_frames(path) if path else None
            if frames: sc.frames, sc.kept = frames, True
            else:
                sc.run(code)
                if path and sc.frames and not sc.errors: keep_frames(sc.frames, keep, path)
        except Exception as e: sc.errors.append("the scene stopped: %s" % e)
        finally:
            sc.ms, sc.done = (time.monotonic() - t) * 1000, True
            slate.log("scene: %d frames %s in %.0f ms; errors: %s" % (len(sc.frames), "read" if sc.kept else "made", sc.ms, sc.errors[:3]))
            if on_done: on_done(sc)
    threading.Thread(target=make, daemon=True).start()
    return sc


def keep_frames(frames, folder, path):
    """FRAMES kept at PATH; the folder trimmed to the newest KEEP_SCENES (a lesson changed, or the engine: old keys)."""
    try:
        os.makedirs(folder, exist_ok=True)
        scene.save_frames(frames, path)
        fs = sorted((os.path.join(folder, f) for f in os.listdir(folder) if f.endswith(".frames")), key=os.path.getmtime)
        for f in fs[:-KEEP_SCENES]: os.remove(f)
    except OSError as e: slate.log("scene: not kept (%s)" % e)


def header_comment(code: str, key: str) -> str:
    for l in code.splitlines()[:6]:
        if l.startswith("# %s:" % key): return l.split(":", 1)[1].strip()
    return ""


# ---- the first screen ------------------------------------------------------------------------------------------------

class Home(kit.KitScreen):
    name = "math"
    app: "MathApp"
    PARTS = [("Practice", "Problems at your level, solved step by step"),
             ("Lessons", "Short animated explainers, read aloud"),
             ("Ask", "Any math question, explained on the board")]

    def resume(self) -> None: self.app.redraw(slate.RD_FLASH)   # (back from a board: its ghosts flashed away)

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Math")
        y = HEADER_H + 28
        for i, (t, line) in enumerate(self.PARTS):
            h = 170.0
            d.round_frame(MARGIN, y, DW - 2 * MARGIN, h, 26, 3, BLACK)
            d.text_box(BOLD, 15, MARGIN + 30, y + 22, DW - 2 * MARGIN - 60, 56, LEFT, BLACK, t)
            d.text_box(SANS, 10.5, MARGIN + 30, y + 80, DW - 2 * MARGIN - 60, 40, LEFT, DARK, line)
            if i == 0:
                done = sum(1 for s in a.progress.values() if s.get("tries"))
                m = sum(1 for s in a.progress.values() if s.get("best", 0) >= MASTERED)
                d.text_box(SANS, 9.5, MARGIN + 30, y + 122, DW - 2 * MARGIN - 60, 32, LEFT, GRAY,
                           "%d of %d skills tried · %d mastered" % (done, len(skills.SKILLS), m) if done else "%d skills, from middle school to college" % len(skills.SKILLS))
            d.hot(HOT_PART0 + i, MARGIN, y, DW - 2 * MARGIN, h, 26)
            y += h + 24

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_PART0: self.app.push(Skills)
        elif hot == HOT_PART0 + 1: self.app.push(Lessons)
        elif hot == HOT_PART0 + 2: self.app.push(Ask)


# ---- practice ---------------------------------------------------------------------------------------------------------

class Skills(kit.ListScreen):
    """The skills, by level: each with its streak's dots."""
    name = "math_skills"
    title = "Practice"
    app: "MathApp"

    def resume(self) -> None: self.app.redraw(slate.RD_FLASH)
    def items(self): return list(skills.SKILLS)
    def section(self, item): return skills.LEVELS[item[1]]
    def row_h(self, item): return 104.0

    def draw_row(self, d: Draw, item, y: float, h: float) -> None:
        sid, _lv, unit, title, _fn = item
        st = self.app.progress.get(sid, {})
        d.text_box(SEMI, 12.5, MARGIN, y + 14, DW - 2 * MARGIN - 170, 44, LEFT, BLACK, title)
        d.text_box(SANS, 9.5, MARGIN, y + 58, DW - 2 * MARGIN - 170, 32, LEFT, GRAY, unit + (" · %d of %d right" % (st.get("right", 0), st.get("tries", 0)) if st.get("tries") else ""))
        if st.get("best", 0) >= MASTERED:
            d.text_box(BOLD, 10, DW - MARGIN - 160, y + 30, 160, 44, 2, BLACK, "Mastered ✓")
        else:
            k = min(st.get("streak", 0), MASTERED)
            for i in range(MASTERED):   # (the streak: five dots)
                cx = DW - MARGIN - 12 - (MASTERED - 1 - i) * 30
                if i < k: d.disc(cx, y + h / 2, 10, BLACK)
                else: d.ring(cx, y + h / 2, 10, 2, LIGHT)
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, PALE)

    def on_row(self, item) -> None: self.app.push(Problem, item[0])


class Problem(kit.KitScreen):
    """A problem of one skill: the question, the problem, and the answer by choices, typed or said."""
    name = "math_problem"
    app: "MathApp"

    def __init__(self, app: "MathApp", sid: str, seed: "int | None" = None):
        super().__init__(app)
        self.sid = sid
        self.title = skills.by_id(sid)[3]
        self.mode = app.settings.answer if app.settings.answer in dict(MODES) else "choices"
        self.new(seed)

    def new(self, seed=None):
        a = self.app
        self.seed = seed if seed is not None else int(time.time() * 1000) % 1000003
        self.p = skills.make(self.sid, self.seed)
        self.result, self.picked, self.counted = None, -1, False
        self.typed, self.heard, self.rec = "", "", "off"
        self.ed = "math-%d" % self.seed
        a.text = ""
        try:
            self.problem = scene.still(scene.MathTex(*self.p.parts))
            self.choice_frames = [scene.still(scene.MathTex(c)) for c in self.p.choices]
            self.q = scene.still(scene.Tex(self.p.question)) if "$" in self.p.question else None
            self.why_not = ""
        except ValueError as e:   # (no texd here: the problem as text)
            self.problem = self.q = None
            self.choice_frames = [None] * 4
            self.why_not = str(e)

    def resume(self) -> None: self.app.redraw(slate.RD_FLASH)   # (back from its solution's board)
    def leave(self) -> None:
        if self.app.recording(): self.app.record_stop()

    def answered(self, ok: bool, why: str) -> None:
        self.result = (ok, why)
        if not self.counted:   # (a problem counts once: its first answer)
            self.counted = True
            st = self.app.progress.setdefault(self.sid, {"streak": 0, "best": 0, "right": 0, "tries": 0})
            st["tries"] += 1
            if ok: st["right"] += 1; st["streak"] += 1
            else: st["streak"] = 0
            st["best"] = max(st["best"], st["streak"])
            self.app.save_progress()
        self.app.redraw()

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header(self.title, "Hint", HOT_RIGHT)
        w = DW - 2 * MARGIN
        y = HEADER_H + 20
        if self.q: scene.draw_fit(d, self.q, (MARGIN, y, w, 44), max_u=70)
        else: d.text_box(SANS, 12, MARGIN, y, w, 44, CENTRE, DARK, self.p.question.replace("$", ""))
        y += 54
        if self.problem: scene.draw_fit(d, self.problem, (MARGIN, y, w, 180), max_u=96)
        else: d.text_box(MONO, 14, MARGIN, y, w, 180, CENTRE, BLACK, " ".join(self.p.parts))
        y += 196
        st = a.progress.get(self.sid, {})
        d.text_box(SANS, 9.5, MARGIN, y, w, 30, CENTRE, GRAY, "Streak %d · best %d%s" % (st.get("streak", 0), st.get("best", 0), " · mastered" if st.get("best", 0) >= MASTERED else ""))
        y += 44
        sel = [m for m, _ in MODES].index(self.mode)
        self.tabs(d, y, sel)
        y += 70
        if self.result is None:
            if self.mode == "choices": self.draw_choices(d, y)
            elif self.mode == "type": self.draw_type(d, y)
            else: self.draw_say(d, y)
        else: self.draw_result(d, y)

    def tabs(self, d, y, sel):
        tw = (DW - 2 * MARGIN) / 3
        for i, (_m, name) in enumerate(MODES):
            x = MARGIN + i * tw
            if i == sel: d.round_rect(x + 6, y, tw - 12, 50, 25, BLACK)
            else: d.round_frame(x + 6, y, tw - 12, 50, 25, 2, BLACK)
            d.text_box(SEMI, 10.5, x + 6, y, tw - 12, 50, CENTRE, WHITE if i == sel else BLACK, name)
            d.hot(HOT_MODE0 + i, x + 6, y, tw - 12, 50, 25)

    def draw_choices(self, d, y):
        cw, ch = (DW - 2 * MARGIN - 20) / 2, 150.0
        for i, fr in enumerate(self.choice_frames):
            x, yy = MARGIN + (i % 2) * (cw + 20), y + (i // 2) * (ch + 20)
            d.round_frame(x, yy, cw, ch, 22, 3, BLACK)
            if fr: scene.draw_fit(d, fr, (x + 16, yy + 16, cw - 32, ch - 32), max_u=80)
            else: d.text_box(MONO, 12, x, yy, cw, ch, CENTRE, BLACK, self.p.choices[i])
            d.hot(HOT_CHOICE0 + i, x, yy, cw, ch, 22)

    def draw_type(self, d, y):
        a = self.app
        w = DW - 2 * MARGIN
        d.text_wrap(SANS, 9.5, MARGIN, y - 8, w, 2, 0, LEFT, GRAY, "%s   (a fraction as 3/4, a pair as 2, -1)" % self.p.ask.replace("?", "…"))
        y += 40
        d.round_frame(MARGIN - 10, y, w - 170, 84, 14, 2.5, BLACK)
        d.editor(self.ed, MARGIN + 6, w - 196, 14, y + 12, y + 80, y + 80, kb=True, text=self.typed, page_keys=0, single=1,
                 fx=MARGIN - 6, fw=w - 178,
                 keys="number")   # (the ten-key pad, no suggestions: the field ends above slate.KB_KEYS)
        d.button(HOT_CHECK, DW - MARGIN - 150, y, 150, 84, "Check", 1)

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

    def draw_result(self, d, y):
        w = DW - 2 * MARGIN
        ok, why = self.result
        d.text_box(BOLD, 18, MARGIN, y, w, 60, CENTRE, BLACK, "Right!  ✓" if ok else "Not quite")
        y += 64
        if ok: line = "The answer: %s" % self.plain_answer()
        else: line = (why + " " if why else "") + "The answer: %s" % self.plain_answer()
        d.text_wrap(SANS, 11, MARGIN, y, w, 3, 0, CENTRE, DARK, line)
        y += 110
        bw = (w - 20) / 2
        d.button(HOT_HOW, MARGIN, y, bw, 84, "Show me how")
        d.button(HOT_NEXT if ok else HOT_AGAIN, MARGIN + bw + 20, y, bw, 84, "Next problem" if ok else "Try again", 1)
        if not ok: d.small_button(HOT_NEXT, MARGIN + bw + 20, y + 100, bw, 60, "Skip to a new one")

    def plain_answer(self):
        p = self.p
        if p.kind == "pair": return "x = %s, y = %s" % (skills.plain(p.answer[0]), skills.plain(p.answer[1]))
        if p.kind == "set": return " or ".join("x = %s" % skills.plain(v) for v in p.answer)
        return "%s = %s" % (p.var, skills.plain(p.answer))

    def tap(self, hot: int, e: Ev) -> None:
        a = self.app
        if hot == HOT_RIGHT: a.push(Solution, self.p, True)
        elif HOT_MODE0 <= hot < HOT_MODE0 + 3:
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
        elif hot == HOT_HOW: a.push(Solution, self.p, False)
        elif hot == HOT_NEXT: self.new(); a.redraw(slate.RD_FULL)
        elif hot == HOT_AGAIN: self.result = None; a.redraw()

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


class Solution(kit.KitScreen):
    """A problem's worked solution on the board: all of it (Show me how), or a step at a time (Hint: Next step)."""
    name = "math_solution"
    app: "MathApp"

    def __init__(self, app: "MathApp", p: "skills.Problem", hints: bool, still: "int | None" = None):
        super().__init__(app)
        self.p, self.hints, self.still = p, hints, still
        self.code = skills.solution_code(p)
        self.label = ""
        if still is None: self.start()
        else:   # (a picture of frame STILL: the guide's; made at once, nothing plays)
            self.sc = scene.Scene(aspect=BOX[3] / BOX[2]).run(self.code)
            self.pb = sceneplay.Playback(app, BOX)
            self.pb.show(self.sc.frames[min(still if still >= 0 else len(self.sc.frames) - 1, len(self.sc.frames) - 1)])

    def start(self):
        self.sc = run_scene(self.code, BOX)
        self.taken, self.label = 0, ""
        self.pb = sceneplay.Playback(self.app, BOX, None, on_pause=self.paused if self.hints else None, more=self.feed)

    def enter(self):
        if self.still is None: self.app.after(0.4, self.go)

    def leave(self): self.pb.stop()

    def go(self):
        self.pb.playing = True
        self.pb.gen += 1
        self.app.after(0.05, lambda g=self.pb.gen: self.pb.step(g))

    def feed(self):
        fs = self.sc.frames
        upto = len(fs) if self.sc.done else len(fs) - 1
        if upto > self.taken:
            self.pb.queue.extend(fs[self.taken:upto])
            self.taken = upto
        done = self.sc.done and self.taken >= len(fs)
        if done and not self.pb.queue: self.label = "Again"; self.app.after(0.1, self.app.redraw)
        return not done

    def paused(self):
        self.label = "Next step"
        self.app.redraw()

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        title = "Hint" if self.hints else "How to solve it"
        d.header(title, None if self.pb.playing or not self.label else self.label, HOT_RIGHT)
        if self.pb.current is not None: scene.draw_frame(d, self.pb.current, BOX, only=self.pb.take_only())

    def tap(self, hot: int, e: Ev) -> None:
        if hot != HOT_RIGHT: return
        if self.pb.paused: self.label = ""; self.pb.resume(); self.app.redraw()
        elif not self.pb.playing:
            self.pb.stop(); self.pb.show(None); self.start()
            self.app.redraw(slate.RD_FULL)
            self.app.after(0.4, self.go)

    def back(self) -> None:
        self.pb.stop()
        self.app.pop()


# ---- lessons ----------------------------------------------------------------------------------------------------------

def lessons(app) -> list:
    """The lessons as cards: the built-in ones (lessons/NAME.py, their cards lessons/NAME.json made on the Mac by
    tools/math-lessons.py), then the ones asked for (app.data/asked/), newest first."""
    out = []
    ld = os.path.join(HERE, "lessons")
    for f in sorted(os.listdir(ld)) if os.path.isdir(ld) else []:
        if f.endswith(".py") and not f.startswith("."):
            out.append(card(os.path.join(ld, f), False))
    ad = os.path.join(app.data, "asked")
    asked = sorted((f for f in os.listdir(ad) if f.endswith(".py")), reverse=True) if os.path.isdir(ad) else []
    return out + [card(os.path.join(ad, f), True) for f in asked]


def card(path, mine):
    c = {"path": path, "mine": mine, "title": os.path.basename(path)[:-3], "line": "", "thumb": None, "secs": 0}
    try:
        with open(path) as f: code = f.read(2000)
        c["title"] = header_comment(code, "title") or c["title"]
        c["line"] = header_comment(code, "line")
    except OSError: pass
    try:
        with open(path[:-3] + ".json") as f: j = json.load(f)
        c["thumb"], c["secs"] = j.get("thumb"), j.get("secs", 0)
    except (OSError, ValueError): pass
    return c


class Lessons(kit.ListScreen):
    """The lessons as cards with a picture, two a row (the user, 2026-12-07: "I'd like the lessons to show as cards
    instead of rows. Cards with a picture")."""
    name = "math_lessons"
    title = "Lessons"
    row_hot = False
    app: "MathApp"
    CARD_H = 380.0

    def enter(self):
        kit.ListScreen.enter(self)
        self.load()
        self.thumbs = {}

    def load(self):
        self.cards = lessons(self.app)
        for i, c in enumerate(self.cards): c["i"] = i

    def resume(self): self.load(); self.app.redraw(slate.RD_FLASH)
    def buttons(self): return [("Ask", HOT_RIGHT)]

    def items(self):   # (two cards a row, the built-in ones and yours apart)
        rows = []
        for mine in (False, True):
            cs = [c for c in self.cards if c["mine"] == mine]
            rows += [cs[i:i + 2] for i in range(0, len(cs), 2)]
        return rows
    def section(self, item): return "Asked by you" if item[0]["mine"] else "Lessons"
    def row_h(self, item): return self.CARD_H + 24

    def draw_row(self, d: Draw, item, y: float, h: float) -> None:
        cw = (DW - 2 * MARGIN - 20) / 2
        for k, c in enumerate(item):
            x = MARGIN + k * (cw + 20)
            d.round_frame(x, y + 8, cw, self.CARD_H, 22, 2.5, BLACK)
            fr = self.thumb(c)
            if fr: scene.draw_fit(d, fr, (x + 14, y + 22, cw - 28, 196))
            else: d.text_box(SANS, 10, x, y + 22, cw, 196, CENTRE, LIGHT, "∑")
            d.hline(x + 14, x + cw - 14, y + 230, 1, PALE)
            ty = d.text_wrap(BOLD, 11, x + 18, y + 242, cw - 36, 2, 0, LEFT, BLACK, c["title"])
            d.text_wrap(SANS, 9, x + 18, ty + 8, cw - 36, 2 if ty < y + 285 else 1, 0, LEFT, GRAY, c["line"] or ("%d s" % c["secs"] if c["secs"] else ""))
            d.hot_plain(HOT_SKILL0 + c["i"], x, y + 8, cw, self.CARD_H)   # (in a list's row only a plain touch area works)

    def thumb(self, c):
        if c["path"] not in self.thumbs:
            self.thumbs[c["path"]] = scene.frame_from_json(c["thumb"]) if c["thumb"] else None
        return self.thumbs[c["path"]]

    def draw_empty(self, d: Draw) -> None:
        d.text_box(SANS, 11, MARGIN, 300, DW - 2 * MARGIN, 60, CENTRE, GRAY, "No lessons here")

    def tap(self, hot: int, e: Ev) -> None:
        if hot >= HOT_SKILL0:
            i = hot - HOT_SKILL0
            if i < len(self.cards): self.app.push(Lesson, self.cards[i])
        else: super().tap(hot, e)

    def on_button(self, id: int) -> None:
        if id == HOT_RIGHT: self.app.push(Ask)


class Lesson(kit.KitScreen):
    """A lesson played: made (a thread), its narration fetched in the settings' voice (once: kept), then played, each
    caption said as it appears; its words in the strip at the foot."""
    name = "math_lesson"
    app: "MathApp"

    def __init__(self, app: "MathApp", c: dict, code: "str | None" = None, still: "int | None" = None):
        super().__init__(app)
        self.c = c
        if code is None:
            with open(c["path"]) as f: code = f.read()
        self.code = code
        self.vo = vo.VoiceOver(app, app.settings.lesson_voice() or vo.VOICE)
        self.state, self.note, self.label = "making", "", ""
        self.pb = sceneplay.Playback(app, BOX_CAP, CAP, on_idle=self.ended)
        if still is None:
            self.sc = run_scene(code, BOX_CAP, on_done=lambda sc: app.after(0, self.made), keep=os.path.join(app.data, "scenes"))
        else:   # (a picture of frame STILL: the guide's; made at once, nothing plays)
            self.sc = scene.Scene(aspect=BOX_CAP[3] / BOX_CAP[2]).run(code)
            self.state = "done"
            self.pb.show(self.sc.frames[min(still if still >= 0 else len(self.sc.frames) - 1, len(self.sc.frames) - 1)])

    def leave(self):
        self.pb.stop(); self.vo.stop()

    def made(self):
        if self.state != "making": return
        self.keep_card()
        self.texts = [f.caption for f in self.sc.frames if f.caption]
        if self.app.settings.lesson_voice() and self.texts and not self.app.preview:
            self.state = "voice"   # (until the first sentence's audio is here: the rest come while it plays)
            self.vo.prepare(self.texts, self.preparing, self.prepared)
        else: self.play(False)
        self.app.redraw()

    def keep_card(self):   # (an asked lesson's card: its last picture, kept beside it)
        if not self.c.get("mine") or not self.sc.frames: return
        try:
            with open(self.c["path"][:-3] + ".json", "w") as f:
                json.dump({"thumb": scene.frame_json(self.sc.frames[-1], 2), "secs": round(sum(0.2 + x.hold for x in self.sc.frames))}, f)
        except OSError: pass

    def preparing(self, k, n):
        if self.state != "voice" or self.app.top() is not self: return   # (fetching on after Skip voice or Back: kept)
        if self.vo.ready(self.texts[0]): self.play(True); return   # (the first sentence is here: go)
        self.note = "Getting the voice ready"
        self.app.redraw()

    def prepared(self, ok, why):
        if not ok and (self.state == "voice" or self.pb.voice):
            self.note = why + (": the lesson plays silent" if self.state == "voice" else ": the rest plays silent")
        if self.state == "voice" and self.app.top() is self: self.play(ok)

    def play(self, voiced: bool):
        self.state, self.label = "playing", ""
        self.pb.stop()
        self.pb.voice = self.vo.say if voiced else None
        self.pb.ready = self.vo.ready if voiced else None   # (a sentence still being fetched: the board waits for it)
        self.pb.show(None)
        self.app.redraw(slate.RD_FULL)
        frames = list(self.sc.frames)
        self.app.after(0.5, lambda: self.pb.add(frames))

    def ended(self):
        self.state, self.label = "done", "Again"
        self.app.redraw()

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        right = "Skip voice" if self.state == "voice" else self.label or None
        d.header(self.c["title"], right, HOT_RIGHT)
        fr = self.pb.current
        if fr is not None:
            scene.draw_frame(d, fr, BOX_CAP, only=self.pb.take_only())
            sceneplay.draw_caption(d, fr, CAP)
        elif self.state in ("making", "voice"):
            d.text_box(SANS, 11, MARGIN, 380, DW - 2 * MARGIN, 60, CENTRE, DARK,
                       "Drawing the lesson…" if self.state == "making" else self.note)
        if self.note and self.state != "voice" and fr is not None and not self.pb.playing:
            d.text_box(SANS, 9, MARGIN, DH - 30, DW - 2 * MARGIN, 26, LEFT, GRAY, self.note)

    def tap(self, hot: int, e: Ev) -> None:
        if hot != HOT_RIGHT: return
        if self.state == "voice": self.state = "skipped"; self.play(False)
        elif self.state == "done": self.play(self.pb.voice is not None)

    def back(self) -> None:
        self.pb.stop(); self.vo.stop()
        self.app.pop()


# ---- ask ---------------------------------------------------------------------------------------------------------------

class Ask(kit.KitScreen):
    """A math question → an explainer: a model writes the scene (ask.py), it is run here, its errors sent back once."""
    name = "math_ask"
    app: "MathApp"

    def enter(self):
        self.state, self.note, self.chars, self.q = "idle", "", 0, ""
        self.app.text = ""

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Ask", "Explain" if self.state == "idle" else None, HOT_GO)
        w = DW - 2 * MARGIN
        y = HEADER_H + 24
        if self.state == "idle":
            d.text_wrap(SANS, 10.5, MARGIN, y, w, 2, 0, LEFT, DARK, "Ask any math question: it is explained on the board, read aloud, and kept with the lessons.")
            y += 92
            d.round_frame(MARGIN - 10, y - 10, w + 20, 104, 14, 2.5, BLACK)
            with d.when("empty"): d.text(SANS, 12, MARGIN, y + 26, LIGHT, "Your question")
            d.editor("math-ask", MARGIN, w, 12, y, y + 84, y + 84, kb=True, text=self.q, page_keys=0)
            y += 106
            d.text_box(SEMI, 9.5, MARGIN, y, w, 30, LEFT, GRAY, "OR TRY")
            y += 34
            for i, ex in enumerate(EXAMPLES):   # (above the keyboard)
                d.small_button(HOT_EX0 + i, MARGIN, y, w, 56, ex)
                y += 64
        else:
            d.text_wrap(BOLD, 13, MARGIN, y, w, 3, 0, LEFT, BLACK, self.q)
            y += 140
            d.text_wrap(SANS, 11, MARGIN, y, w, 4, 0, LEFT, DARK, self.note)

    def tap(self, hot: int, e: Ev) -> None:
        if self.state != "idle": return
        if hot == HOT_GO: self.go(self.app.text or "")
        elif hot >= HOT_EX0: self.go(EXAMPLES[hot - HOT_EX0])

    def other(self, e: Ev) -> None:
        if e.type == "kb": self.app.redraw()

    def go(self, q: str) -> None:
        q = " ".join(q.split())
        if not q: return
        self.q, self.state, self.note = q, "writing", "Writing the explainer…"
        self.app.redraw()
        ask.explain(self.app, q, self.app.settings.model or "", self.progress, self.written)

    NOTE_Y = HEADER_H + 24 + 140   # (where draw() puts the note)

    def progress(self, note: str) -> None:
        """The note under the question, changed while the model writes: called for every piece of text it streams, so
        the screen is touched only when the words change, at most every 2 s, and only the note's box, in GL16 (a full
        redraw each time made the panel flash itself clean again and again)."""
        if note == self.note: return
        self.note = note
        now = time.monotonic()
        wait = getattr(self, "shown", 0.0) + 2.0 - now
        if wait > 0:
            if not getattr(self, "pending", False):
                self.pending = True
                self.app.after(wait, self.show_note)
            return
        self.show_note()

    def show_note(self) -> None:
        self.pending = False
        if self.state == "idle" or self.app.top() is not self: return
        self.shown = time.monotonic()
        self.app.redraw(slate.RD_QUIET)
        self.app.update(0, self.NOTE_Y - 40, DW, 220, "GL16")

    def written(self, ok: bool, code_or_why: str) -> None:
        a = self.app
        if not ok:
            self.state, self.note = "failed", code_or_why
            a.redraw()
            return
        d = os.path.join(a.data, "asked")
        os.makedirs(d, exist_ok=True)
        path = os.path.join(d, time.strftime("%Y%m%d-%H%M%S") + ".py")
        with open(path, "w") as f: f.write(code_or_why)
        self.state = "idle"
        a.replace_top(Lesson, card(path, True), code_or_why)


# ---- the app ----------------------------------------------------------------------------------------------------------

class MathApp(kit.App):
    id = "math"
    home = Home
    settings = MathSettings
    progress: "dict[str, dict]"   # per skill: streak, best, right, tries

    def setup(self) -> None:
        self.progress = {}
        try:
            with open(os.path.join(self.data, "progress.json")) as f: self.progress = json.load(f)
        except (OSError, ValueError): pass

    def save_progress(self) -> None:
        p = os.path.join(self.data, "progress.json")
        with open(p + ".tmp", "w") as f: json.dump(self.progress, f)
        os.replace(p + ".tmp", p)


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
    a.push(Lesson, card(os.path.join(HERE, "lessons", name + ".py"), False), None, int(n))
