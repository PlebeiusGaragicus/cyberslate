"""
study.py — the base of the slate's practice apps: an app that drills skills by level, plays short narrated lessons on
the board, and has a model write an explainer for any question (Math and Logic are the examples). Kept in its own
module, separate from kit.py, because it brings the scene engine with it (py/scene.py, sceneplay.py, voiceover.py).

    reg = study.Registry(["Middle school", "High school", "College"])      # an app's skills (its skills.py)
    @reg.skill("ms-two-step", 0, "Equations", "Two steps: ax + b = c")
    def _(r): ...                       # r: a random.Random → the app's own Problem (None: draw again)
    p = reg.make("ms-two-step", seed)   # the same seed, the same problem

    class Skills(study.SkillsScreen): problem = Problem                     # the skills by level, a streak's dots each
    class Problem(study.ProblemScreen): ...                                 # one problem: the app draws it and its answer
    class Solution(study.SolutionScreen): ...                               # a scene played: all of it, or a step at a time
    class Lessons(study.LessonsScreen): lesson, ask = Lesson, Ask           # lessons/NAME.py as cards with a picture
    class Lesson(study.LessonScreen): ...                                   # one played, read aloud
    class Ask(study.AskScreen): ...                                         # a question → an explainer a model writes
    class Home(study.Home): parts = [("Practice", "…", Skills), …]          # the first screen: a card a part

    class Math(study.App):              # app.progress (a Progress) and app.skills (the Registry) are what the screens read
        id, home, settings, skills = "math", Home, MathSettings, reg

What an app of this shape keeps (app.data): progress.json (per skill: streak, best, right, tries), asked/ID.py + ID.json
(an explainer asked for: its scene and its card), vo/ (the voice's audio), scenes/ (a lesson's frames, made once).
"""
import json
import os
import random
import re
import time
from typing import Any, Callable, NamedTuple, TypedDict

import kit
import slate
from slate import BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, PALE, SANS, SEMI, WHITE, Draw, Ev

MASTERED = 5                                               # right in a row: a skill is mastered
CAP_H = 170.0                                              # a lesson's caption strip (portrait)
_BOARD_H = DH - HEADER_H - 12.0
if DW > DH:
    # Landscape (1024 × 758): give the 8×8 scene a full-height ~1:1 board on the left and a spoken-caption column on the right
    BOX = ((DW - _BOARD_H) / 2.0, HEADER_H + 6.0, _BOARD_H, _BOARD_H)
    _LW = min(_BOARD_H, DW - 2 * MARGIN - 300.0)
    BOX_CAP = (MARGIN, HEADER_H + 6.0, _LW, _BOARD_H)
    CAP = (MARGIN + _LW + 16.0, HEADER_H + 6.0, DW - 2 * MARGIN - _LW - 16.0, _BOARD_H)
else:
    BOX = (0.0, HEADER_H + 4, DW, DH - HEADER_H - 4)
    BOX_CAP = (0.0, HEADER_H + 4, DW, DH - HEADER_H - 4 - CAP_H)
    CAP = (0.0, DH - CAP_H, DW, CAP_H - 36)
KEEP_SCENES = 40   # (lessons' frames kept in app.data/scenes/: the newest; each ~30–90 KB)
CAPTION_MAX = 110  # (letters of a caption the strip shows whole: three lines, sceneplay.draw_caption)
# touch ids the base's screens draw with (an app's own start at 20: its choices, its tabs)
HOT_HINT, HOT_NEXT, HOT_HOW, HOT_AGAIN, HOT_GO = 1, 3, 4, 5, 7
HOT_PART0, HOT_EX0, HOT_CARD0 = 10, 40, 100


# ---- an app's skills ---------------------------------------------------------------------------------------------------

class Skill(NamedTuple):
    id: str                  # "hs-both-sides": kept in progress.json, so never renamed
    level: int               # an index into the registry's levels
    unit: str                # the line under its title ("Linear equations")
    title: str
    make: Callable           # (random.Random) → a problem, or None to draw again


class Registry:
    """An app's skills, in the order they are declared. A maker builds a problem *and* its worked solution from the same
    random draws, so what is shown as right is right by construction: no model answers anything."""
    def __init__(self, levels: "list[str]") -> None:
        self.levels = levels
        self.all: "list[Skill]" = []

    def skill(self, id: str, level: int, unit: str, title: str) -> Callable:
        """The decorator of a skill's maker."""
        def wrap(fn: Callable) -> Callable:
            self.all.append(Skill(id, level, unit, title, fn))
            return fn
        return wrap

    def by_id(self, id: str) -> Skill:
        return next(s for s in self.all if s.id == id)

    def make(self, id: str, seed: "int | None" = None) -> Any:
        """A problem of skill ID (the same SEED, the same problem), its `skill` and `seed` set."""
        r = random.Random(seed)
        fn = self.by_id(id).make
        for _ in range(200):
            p = fn(r)
            if p is not None: p.skill, p.seed = id, seed; return p
        raise RuntimeError("skill %s: no problem in 200 draws" % id)


class Stat(TypedDict):
    streak: int   # right in a row, now
    best: int     # the longest streak
    right: int
    tries: int    # problems answered (each counts once: its first answer)


class Progress:
    """How each skill has gone, kept in app.data/progress.json as it changes."""
    def __init__(self, app: "slate.App") -> None:
        self.path = os.path.join(app.data, "progress.json")
        self.by: "dict[str, Stat]" = {}
        try:
            with open(self.path) as f: self.by = json.load(f)
        except (OSError, ValueError): pass

    def of(self, sid: str) -> Stat:
        """A skill's numbers (zeros when it was never tried); not kept until count()."""
        return self.by.get(sid) or {"streak": 0, "best": 0, "right": 0, "tries": 0}

    def count(self, sid: str, ok: bool) -> Stat:
        """One more answer of skill SID, right or not: counted and written."""
        st = self.by.setdefault(sid, {"streak": 0, "best": 0, "right": 0, "tries": 0})
        st["tries"] += 1
        if ok: st["right"] += 1; st["streak"] += 1
        else: st["streak"] = 0
        st["best"] = max(st["best"], st["streak"])
        with open(self.path + ".tmp", "w") as f: json.dump(self.by, f)
        os.replace(self.path + ".tmp", self.path)
        return st

    def mastered(self, sid: str) -> bool: return self.of(sid)["best"] >= MASTERED
    def tried(self) -> int: return sum(1 for s in self.by.values() if s.get("tries"))
    def mastered_n(self) -> int: return sum(1 for s in self.by.values() if s.get("best", 0) >= MASTERED)


class App(kit.App):
    """A practice app: set `skills` (its Registry) beside kit.App's `id`, `home` and `settings`. Its settings may have
    `voice` (a kit.VoicePick: who reads the lessons) and `model` (a kit.ModelPick: who writes what is asked)."""
    skills: "Registry"
    progress: "Progress"

    def setup(self) -> None:
        self.progress = Progress(self)


def lesson_voice(app: "slate.App") -> str:
    """The voice that reads the app's lessons (its setting `voice`): an id; "" for none. ("1" and "0" are handled for
    older settings files where the voice setting was a switch.)"""
    import voiceover as vo
    v = getattr(app.settings, "voice", "") if app.settings is not None else ""
    return vo.VOICE if v in ("", "1") else "" if v in (kit.NO_VOICE, "0") else v


# ---- the first screen ------------------------------------------------------------------------------------------------

class Home(kit.KitScreen):
    """The app's parts, a card each. Set `title`, `parts` [(title, line, the screen it opens)] and `skills_line` (what
    the first card says before anything was tried: "%d skills, from middle school to college"). The first part is the
    practice: its card says how many skills were tried and mastered."""
    title: str = ""
    parts: "list[tuple[str, str, type]]" = []
    skills_line: str = "%d skills"
    app: "App"

    def resume(self) -> None: self.app.redraw(slate.RD_FLASH)   # (back from a board: its ghosts flashed away)

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header(self.title)
        y = HEADER_H + 28
        for i, (t, line, _screen) in enumerate(self.parts):
            h = 170.0
            d.round_frame(MARGIN, y, DW - 2 * MARGIN, h, 26, 3, BLACK)
            d.text_box(BOLD, 15, MARGIN + 30, y + 22, DW - 2 * MARGIN - 60, 56, LEFT, BLACK, t)
            d.text_box(SANS, 10.5, MARGIN + 30, y + 80, DW - 2 * MARGIN - 60, 40, LEFT, DARK, line)
            if i == 0:
                done, n = a.progress.tried(), len(a.skills.all)
                d.text_box(SANS, 9.5, MARGIN + 30, y + 122, DW - 2 * MARGIN - 60, 32, LEFT, GRAY,
                           "%d of %d skills tried · %d mastered" % (done, n, a.progress.mastered_n()) if done else self.skills_line % n)
            d.hot(HOT_PART0 + i, MARGIN, y, DW - 2 * MARGIN, h, 26)
            y += h + 24

    def tap(self, hot: int, e: Ev) -> None:
        if HOT_PART0 <= hot < HOT_PART0 + len(self.parts): self.app.push(self.parts[hot - HOT_PART0][2])


# ---- practice ---------------------------------------------------------------------------------------------------------

class SkillsScreen(kit.ListScreen):
    """The app's skills, by level: each with its streak's dots (five right in a row: Mastered ✓). Set `problem`: the
    ProblemScreen a row opens, with the skill's id."""
    title = "Practice"
    problem: "type[ProblemScreen]"
    app: "App"

    def resume(self) -> None: self.app.redraw(slate.RD_FLASH)
    def items(self): return list(self.app.skills.all)
    def section(self, item): return self.app.skills.levels[item.level]
    def row_h(self, item): return 104.0

    def draw_row(self, d: Draw, item: Skill, y: float, h: float) -> None:
        st = self.app.progress.of(item.id)
        d.text_box(SEMI, 12.5, MARGIN, y + 14, DW - 2 * MARGIN - 170, 44, LEFT, BLACK, item.title)
        d.text_box(SANS, 9.5, MARGIN, y + 58, DW - 2 * MARGIN - 170, 32, LEFT, GRAY, item.unit + (" · %d of %d right" % (st["right"], st["tries"]) if st["tries"] else ""))
        if st["best"] >= MASTERED:
            d.text_box(BOLD, 10, DW - MARGIN - 160, y + 30, 160, 44, 2, BLACK, "Mastered ✓")
        else:
            k = min(st["streak"], MASTERED)
            for i in range(MASTERED):   # (the streak: five dots)
                cx = DW - MARGIN - 12 - (MASTERED - 1 - i) * 30
                if i < k: d.disc(cx, y + h / 2, 10, BLACK)
                else: d.ring(cx, y + h / 2, 10, 2, LIGHT)
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, PALE)

    def on_row(self, item: Skill) -> None: self.app.push(self.problem, item.id)


class ProblemScreen(kit.KitScreen):
    """A problem of one skill, then another: the header (the skill's title, Hint), the problem, the way to answer, and
    once answered Right or Not quite with the answer, Show me how, and Next problem or Try again.

    The app's part, to override:
      fresh()                    a new problem is in self.p: reset what the screen keeps for one (what was typed, picked)
      draw_problem(d, y) → y     draw it from y down; return where the answer's part starts
      draw_answer(d, y)          the way to answer (choices, a field): its taps come to tap(); it ends in
                                 self.answered(right?, why)
      answer_line() → str        the right answer in words ("x = 3"), for the result
      show_how(hints)            open the worked solution: a step at a time (Hint) or all of it (Show me how)
    tap() of a subclass calls result_tap(hot) first: True when it was one of the base's buttons."""
    how_label: str = "Show me how"
    app: "App"
    p: Any                       # the problem now (what the skill's maker gave)
    result: "tuple[bool, str] | None"   # (right?, why not) once answered

    def __init__(self, app: "App", sid: str, seed: "int | None" = None):
        super().__init__(app)
        self.sid = sid
        self.title = app.skills.by_id(sid).title
        self.new(seed)

    def new(self, seed: "int | None" = None) -> None:
        """The next problem (SEED: that one, as a picture or a test asks)."""
        self.seed = seed if seed is not None else int(time.time() * 1000) % 1000003
        self.p = self.app.skills.make(self.sid, self.seed)
        self.result, self.counted = None, False
        self.fresh()

    def fresh(self) -> None: pass
    def draw_problem(self, d: Draw, y: float) -> float: return y
    def draw_answer(self, d: Draw, y: float) -> None: pass
    def answer_line(self) -> str: return ""
    def show_how(self, hints: bool) -> None: pass

    def resume(self) -> None: self.app.redraw(slate.RD_FLASH)   # (back from its solution's board)

    def answered(self, ok: bool, why: str = "") -> None:
        """The problem was answered, right or not (WHY: a usual mistake's words). It counts once: its first answer."""
        self.result = (ok, why)
        if not self.counted:
            self.counted = True
            self.app.progress.count(self.sid, ok)
        self.app.redraw()

    def streak_line(self) -> str:
        st = self.app.progress.of(self.sid)
        return "Streak %d · best %d%s" % (st["streak"], st["best"], " · mastered" if st["best"] >= MASTERED else "")

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(self.title, "Hint", HOT_HINT)
        y = self.draw_problem(d, HEADER_H + (10 if DW > DH else 20))
        if self.result is None: self.draw_answer(d, y)
        else: self.draw_result(d, y)

    def draw_result(self, d: Draw, y: float) -> None:
        w = DW - 2 * MARGIN
        ok, why = self.result
        land = DW > DH
        d.text_box(BOLD, 16 if land else 18, MARGIN, y, w, 44 if land else 60, CENTRE, BLACK, "Right!  ✓" if ok else "Not quite")
        y += 46 if land else 64
        line = ("" if ok or not why else why + " ") + self.answer_line()
        y = max(y + (64 if land else 110), d.text_wrap(SANS, 10.5 if land else 11, MARGIN, y, w, 3 if land else 4, 0, CENTRE, DARK, line) + (14 if land else 22))
        bw, bh = (w - 20) / 2, 70 if land else 84
        d.button(HOT_HOW, MARGIN, y, bw, bh, self.how_label)
        d.button(HOT_NEXT if ok else HOT_AGAIN, MARGIN + bw + 20, y, bw, bh, "Next problem" if ok else "Try again", 1)
        if not ok: d.small_button(HOT_NEXT, MARGIN + bw + 20, y + bh + (10 if land else 16), bw, 52 if land else 60, "Skip to a new one")

    def result_tap(self, hot: int) -> bool:
        a = self.app
        if hot == HOT_HINT: self.show_how(True)
        elif hot == HOT_HOW: self.show_how(False)
        elif hot == HOT_NEXT: self.new(); a.redraw(slate.RD_FULL)
        elif hot == HOT_AGAIN: self.result = None; a.redraw()
        else: return False
        return True

    def tap(self, hot: int, e: Ev) -> None: self.result_tap(hot)


# ---- the board: a scene made, kept, played -----------------------------------------------------------------------------

def run_scene(code: str, box, on_done=None, keep: "str | None" = None):
    """CODE made into a scene in a thread (its frames appear in sc.frames as they are made; sc.done once all are).
    KEEP: a folder where the frames are kept once made, and read from the next time (a lesson builds in ~2 s on the
    Kindle and reads from cache in well under one)."""
    import threading
    import scene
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


def keep_frames(frames, folder: str, path: str) -> None:
    """FRAMES kept at PATH; the folder trimmed to the newest KEEP_SCENES (a lesson changed, or the engine: old keys)."""
    import scene
    try:
        os.makedirs(folder, exist_ok=True)
        scene.save_frames(frames, path)
        fs = sorted((os.path.join(folder, f) for f in os.listdir(folder) if f.endswith(".frames")), key=os.path.getmtime)
        for f in fs[:-KEEP_SCENES]: os.remove(f)
    except OSError as e: slate.log("scene: not kept (%s)" % e)


class SolutionScreen(kit.KitScreen):
    """A worked solution on the board, a scene (CODE: py/scene.py's manim-style Python, a `self.next_slide()` after
    each step): all of it (HINTS False), or a step at a time, the header's Next step for each (Hint). STILL: frame
    number STILL as a picture, made at once, nothing played (the guide's and the shots')."""
    hint_title: str = "Hint"
    how_title: str = "How to solve it"

    def __init__(self, app: "slate.App", code: str, hints: bool, still: "int | None" = None):
        super().__init__(app)
        self.code, self.hints, self.still = code, hints, still
        self.label = ""
        if still is None: self.start()
        else:
            import scene, sceneplay
            self.sc = scene.Scene(aspect=BOX[3] / BOX[2]).run(self.code)
            self.pb = sceneplay.Playback(app, BOX)
            self.pb.show(self.sc.frames[min(still if still >= 0 else len(self.sc.frames) - 1, len(self.sc.frames) - 1)])

    def start(self) -> None:
        import sceneplay
        self.sc = run_scene(self.code, BOX)
        self.taken, self.label = 0, ""
        self.pb = sceneplay.Playback(self.app, BOX, None, on_pause=self.paused if self.hints else None, more=self.feed)

    def enter(self) -> None:
        if self.still is None: self.app.after(0.4, self.go)

    def leave(self) -> None: self.pb.stop()

    def go(self) -> None:
        self.pb.playing = True
        self.pb.gen += 1
        self.app.after(0.05, lambda g=self.pb.gen: self.pb.step(g))

    def feed(self) -> bool:
        fs = self.sc.frames
        upto = len(fs) if self.sc.done else len(fs) - 1
        if upto > self.taken:
            self.pb.queue.extend(fs[self.taken:upto])
            self.taken = upto
        done = self.sc.done and self.taken >= len(fs)
        if done and not self.pb.queue: self.label = "Again"; self.app.after(0.1, self.app.redraw)
        return not done

    def paused(self) -> None:
        self.label = "Next step"
        self.app.redraw()

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        title = self.hint_title if self.hints else self.how_title
        d.header(title, None if self.pb.playing or not self.label else self.label, HOT_HINT)
        if self.pb.current is not None:
            import scene
            scene.draw_frame(d, self.pb.current, BOX, only=self.pb.take_only())

    def tap(self, hot: int, e: Ev) -> None:
        if hot != HOT_HINT: return
        if self.pb.paused: self.label = ""; self.pb.resume(); self.app.redraw()
        elif not self.pb.playing:
            self.pb.stop(); self.pb.show(None); self.start()
            self.app.redraw(slate.RD_FULL)
            self.app.after(0.4, self.go)

    def back(self) -> None:
        self.pb.stop()
        self.app.pop()


# ---- lessons ----------------------------------------------------------------------------------------------------------

class Card(TypedDict):
    path: str            # the lesson's scene (a .py)
    mine: bool           # asked for by the user (app.data/asked/), not one the app came with
    title: str           # its `# title:` line
    line: str            # its `# line:` line: what it shows
    thumb: Any           # its last picture (scene.frame_json), or None
    secs: int            # how long it plays


def header_comment(code: str, key: str) -> str:
    for l in code.splitlines()[:6]:
        if l.startswith("# %s:" % key): return l.split(":", 1)[1].strip()
    return ""


def card(path: str, mine: bool) -> Card:
    """The card of the lesson at PATH: its title and line from its first comments, its picture and length from the
    .json beside it (a built-in lesson's: made on the Mac; an asked one's: kept when it is first played)."""
    c: Card = {"path": path, "mine": mine, "title": os.path.basename(path)[:-3], "line": "", "thumb": None, "secs": 0}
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


def lesson_cards(app: "slate.App") -> "list[Card]":
    """The lessons as cards: the built-in ones (the app's lessons/NAME.py, by name), then the ones asked for
    (app.data/asked/), newest first."""
    out = []
    ld = os.path.join(app.folder, "lessons")
    for f in sorted(os.listdir(ld)) if os.path.isdir(ld) else []:
        if f.endswith(".py") and not f.startswith("."):
            out.append(card(os.path.join(ld, f), False))
    ad = os.path.join(app.data, "asked")
    asked = sorted((f for f in os.listdir(ad) if f.endswith(".py")), reverse=True) if os.path.isdir(ad) else []
    return out + [card(os.path.join(ad, f), True) for f in asked]


class LessonsScreen(kit.ListScreen):
    """The lessons as cards with a picture, two a row. Set `lesson` (the LessonScreen a card opens), `ask` (the header's
    Ask: an AskScreen, or None) and `glyph` (a card with no picture yet)."""
    title = "Lessons"
    row_hot = False
    lesson: "type[LessonScreen]"
    ask: "type[AskScreen] | None" = None
    glyph: str = ""
    CARD_H = 380.0

    def enter(self) -> None:
        kit.ListScreen.enter(self)
        self.load()
        self.thumbs = {}

    def load(self) -> None:
        self.cards = lesson_cards(self.app)
        for i, c in enumerate(self.cards): c["i"] = i

    def resume(self) -> None: self.load(); self.app.redraw(slate.RD_FLASH)
    def buttons(self): return [("Ask", HOT_HINT)] if self.ask else []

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
            if fr:
                import scene
                scene.draw_fit(d, fr, (x + 14, y + 22, cw - 28, 196))
            else: d.text_box(SANS, 10, x, y + 22, cw, 196, CENTRE, LIGHT, self.glyph)
            d.hline(x + 14, x + cw - 14, y + 230, 1, PALE)
            ty = d.text_wrap(BOLD, 11, x + 18, y + 242, cw - 36, 2, 0, LEFT, BLACK, c["title"])
            d.text_wrap(SANS, 9, x + 18, ty + 8, cw - 36, 2 if ty < y + 285 else 1, 0, LEFT, GRAY, c["line"] or ("%d s" % c["secs"] if c["secs"] else ""))
            d.hot_plain(HOT_CARD0 + c["i"], x, y + 8, cw, self.CARD_H)   # (in a list's row only a plain touch area works)

    def thumb(self, c):
        if c["path"] not in self.thumbs:
            if c["thumb"]:
                import scene
                self.thumbs[c["path"]] = scene.frame_from_json(c["thumb"])
            else:
                self.thumbs[c["path"]] = None
        return self.thumbs[c["path"]]

    def draw_empty(self, d: Draw) -> None:
        d.text_box(SANS, 11, MARGIN, 300, DW - 2 * MARGIN, 60, CENTRE, GRAY, "No lessons here")

    def tap(self, hot: int, e: Ev) -> None:
        if hot >= HOT_CARD0:
            i = hot - HOT_CARD0
            if i < len(self.cards): self.app.push(self.lesson, self.cards[i])
        else: super().tap(hot, e)

    def on_button(self, id: int) -> None:
        if id == HOT_HINT and self.ask: self.app.push(self.ask)


class LessonScreen(kit.KitScreen):
    """A lesson played: made (a thread), its narration fetched in the settings' voice (once: kept), then played, each
    caption said as it appears; its words in the strip at the foot. C: its Card; CODE: its scene when it is already
    read; STILL: frame STILL as a picture, made at once (the guide's and the shots')."""

    def __init__(self, app: "slate.App", c: Card, code: "str | None" = None, still: "int | None" = None):
        import sceneplay
        import voiceover as vo
        super().__init__(app)
        self.c = c
        if code is None:
            with open(c["path"]) as f: code = f.read()
        self.code = code
        self.vo = vo.VoiceOver(app, lesson_voice(app) or vo.VOICE)
        self.state, self.note, self.label = "making", "", ""
        self.pb = sceneplay.Playback(app, BOX_CAP, CAP, on_idle=self.ended)
        if still is None:
            self.sc = run_scene(code, BOX_CAP, on_done=lambda sc: app.after(0, self.made), keep=os.path.join(app.data, "scenes"))
        else:
            import scene
            self.sc = scene.Scene(aspect=BOX_CAP[3] / BOX_CAP[2]).run(code)
            self.state = "done"
            self.pb.show(self.sc.frames[min(still if still >= 0 else len(self.sc.frames) - 1, len(self.sc.frames) - 1)])

    def leave(self) -> None:
        self.pb.stop(); self.vo.stop()

    def made(self) -> None:
        if self.state != "making": return
        self.keep_card()
        self.texts = [f.caption for f in self.sc.frames if f.caption]
        if lesson_voice(self.app) and self.texts and not self.app.preview:
            self.state = "voice"   # (until the first sentence's audio is here: the rest come while it plays)
            self.vo.prepare(self.texts, self.preparing, self.prepared)
        else: self.play(False)
        self.app.redraw()

    def keep_card(self) -> None:   # (an asked lesson's card: its last picture, kept beside it)
        if not self.c.get("mine") or not self.sc.frames: return
        import scene
        try:
            with open(self.c["path"][:-3] + ".json", "w") as f:
                json.dump({"thumb": scene.frame_json(self.sc.frames[-1], 2), "secs": round(sum(0.2 + x.hold for x in self.sc.frames))}, f)
        except OSError: pass

    def preparing(self, k, n) -> None:
        if self.state != "voice" or self.app.top() is not self: return   # (fetching on after Skip voice or Back: kept)
        if self.vo.ready(self.texts[0]): self.play(True); return   # (the first sentence is here: go)
        self.note = "Getting the voice ready"
        self.app.redraw()

    def prepared(self, ok, why) -> None:
        if not ok and (self.state == "voice" or self.pb.voice):
            self.note = why + (": the lesson plays silent" if self.state == "voice" else ": the rest plays silent")
        if self.state == "voice" and self.app.top() is self: self.play(ok)

    def play(self, voiced: bool) -> None:
        self.state, self.label = "playing", ""
        self.pb.stop()
        self.pb.voice = self.vo.say if voiced else None
        self.pb.ready = self.vo.ready if voiced else None   # (a sentence still being fetched: the board waits for it)
        self.pb.show(None)
        self.app.redraw(slate.RD_FULL)
        frames = list(self.sc.frames)
        self.app.after(0.5, lambda: self.pb.add(frames))

    def ended(self) -> None:
        self.state, self.label = "done", "Again"
        self.app.redraw()

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        right = "Skip voice" if self.state == "voice" else self.label or None
        d.header(self.c["title"], right, HOT_HINT)
        fr = self.pb.current
        if fr is not None:
            import scene, sceneplay
            scene.draw_frame(d, fr, BOX_CAP, only=self.pb.take_only())
            sceneplay.draw_caption(d, fr, CAP)
        elif self.state in ("making", "voice"):
            d.text_box(SANS, 11, MARGIN, 380, DW - 2 * MARGIN, 60, CENTRE, DARK,
                       "Drawing the lesson…" if self.state == "making" else self.note)
        if self.note and self.state != "voice" and fr is not None and not self.pb.playing:
            d.text_box(SANS, 9, MARGIN, DH - 30, DW - 2 * MARGIN, 26, LEFT, GRAY, self.note)

    def tap(self, hot: int, e: Ev) -> None:
        if hot != HOT_HINT: return
        if self.state == "voice": self.state = "skipped"; self.play(False)
        elif self.state == "done": self.play(self.pb.voice is not None)

    def back(self) -> None:
        self.pb.stop(); self.vo.stop()
        self.app.pop()


# ---- ask: a question made into an explainer ------------------------------------------------------------------------------

FIX = """Your scene, tried on the board, had these problems (a failed line was left out; "(layout)": things drawn on top
of one another or off the board, after that many plays; "(caption)": a caption too long for its strip):
{errors}
Write the whole scene again with those fixed, as one ```python block, the same title and line. Make room: put a new
line below the last (next_to(…, DOWN)), or clear the board for a new idea (self.play(FadeOut(*self.mobjects)))."""


def code_of(text: str) -> str:
    """The scene in a model's answer: its longest ```python block."""
    m = re.findall(r"```(?:python|py)?\s*\n(.*?)```", text, re.S)
    if m: return max(m, key=len).strip() + "\n"
    return text.strip() + "\n" if "self.play" in text else ""


def explain(app: "slate.App", q: str, model: str, system: str, progress: Callable[[str], None],
            done: Callable[[bool, str], None]) -> None:
    """Ask MODEL for an explainer of Q as a scene (SYSTEM: the app's instructions for one, with an example), run it
    (py/scene.py reads it by ast: nothing is executed), and send its errors back once for the whole scene again.
    PROGRESS(note) while it goes; DONE(True, code) or DONE(False, why)."""
    conv = [{"role": "user", "content": "Make an explainer for: " + q}]
    state = {"round": 0, "text": ""}

    def ask_model():
        state["text"] = ""
        app.llm_turn({"model": model, "system": system, "messages": conv, "max_tokens": 8000, "effort": "none"}, on)

    def on(what, v):
        if what == "text":
            state["text"] += v
            n = state["text"].count("self.play")
            progress(("Writing the explainer…" if state["round"] == 0 else "Fixing what didn't work…") +
                     (" %d animation%s so far" % (n, "" if n == 1 else "s") if n else ""))
        elif what == "message": conv.append(v)
        elif what == "err": done(False, "The model didn't answer: %s" % v)
        elif what == "done":
            code = code_of(state["text"])
            if not code: done(False, "The model's answer had no scene in it. Try asking again."); return
            progress("Trying it out on the board…")
            check(code)

    def check(code):
        box = {"sc": None}

        def run():
            import scene
            sc = scene.Scene(aspect=1.0)
            try: sc.run(code)
            except Exception as e: sc.errors.append("the scene stopped: %s" % e)
            box["sc"] = sc
        import threading
        threading.Thread(target=run, daemon=True).start()

        def wait():
            sc = box["sc"]
            if sc is None: app.after(0.3, wait); return
            plays = sc.n_play
            bad = sc.errors[:12] + ["(layout) " + w for w in sc.warnings[:8]]
            long = [c for c in dict.fromkeys(f.caption for f in sc.frames if f.caption) if len(c) > CAPTION_MAX]
            bad += ['(caption) %d characters, cut on the screen after about %d: make it two beats: "%s…"' % (len(c), CAPTION_MAX, c[:50]) for c in long[:6]]
            if bad and state["round"] == 0:
                state["round"] = 1
                conv.append({"role": "user", "content": FIX.replace("{errors}", "\n".join(bad))})
                progress("Some lines didn't work: asking for a fix…")
                ask_model()
                return
            if plays == 0: done(False, "The explainer came out empty (%s). Try asking again." % ("; ".join(sc.errors[:2]) or "no animation"))
            else: done(True, code)
        app.after(0.3, wait)

    ask_model()


class AskScreen(kit.KitScreen):
    """A question → an explainer: a model writes the scene (explain()), it is run here, its errors sent back once, and
    it opens as a lesson, kept with the lessons. Set `intro` (the line above the field), `examples` (questions to try),
    `lesson` (the LessonScreen it opens as), and override system(): the instructions for writing one."""
    intro: str = ""
    examples: "list[str]" = []
    lesson: "type[LessonScreen]"

    def system(self) -> str: return ""

    def enter(self) -> None:
        self.state, self.note, self.chars, self.q = "idle", "", 0, ""
        self.app.text = ""

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Ask", "Explain" if self.state == "idle" else None, HOT_GO)
        w = DW - 2 * MARGIN
        y = HEADER_H + 24
        if self.state == "idle":
            land = DW > DH
            d.text_wrap(SANS, 10 if land else 10.5, MARGIN, y - (12 if land else 0), w, 2, 0, LEFT, DARK, self.intro)
            y += 82 if land else 92
            eh = 62 if land else 84
            d.round_frame(MARGIN - 10, y - 10, w + 20, eh + 20, 14, 2.5, BLACK)
            with d.when("empty"): d.text(SANS, 12, MARGIN, y + 16, LIGHT, "Your question")
            d.editor("%s-ask" % self.app.id, MARGIN, w, 12, y, y + eh, y + eh, kb=True, text=self.q, page_keys=0)
            y += eh + (14 if land else 22)
            d.text_box(SEMI, 9.5, MARGIN, y, w, 22 if land else 30, LEFT, GRAY, "OR TRY")
            y += 24 if land else 34
            if land:
                cw = (w - 16) / 2
                for i, ex in enumerate(self.examples):
                    d.small_button(HOT_EX0 + i, MARGIN + (i % 2) * (cw + 16), y + (i // 2) * 48, cw, 42, ex)
            else:
                for i, ex in enumerate(self.examples):   # (above the keyboard)
                    d.small_button(HOT_EX0 + i, MARGIN, y, w, 56, ex)
                    y += 64
        else:
            d.text_wrap(BOLD, 13, MARGIN, y, w, 3, 0, LEFT, BLACK, self.q)
            y += 140
            d.text_wrap(SANS, 11, MARGIN, y, w, 4, 0, LEFT, DARK, self.note)

    def tap(self, hot: int, e: Ev) -> None:
        if self.state != "idle": return
        if hot == HOT_GO: self.go(self.app.text or "")
        elif HOT_EX0 <= hot < HOT_EX0 + len(self.examples): self.go(self.examples[hot - HOT_EX0])

    def other(self, e: Ev) -> None:
        if e.type == "kb": self.app.redraw()

    def go(self, q: str) -> None:
        q = " ".join(q.split())
        if not q: return
        self.q, self.state, self.note = q, "writing", "Writing the explainer…"
        self.app.redraw()
        model = getattr(self.app.settings, "model", "") if self.app.settings is not None else ""
        explain(self.app, q, model or "", self.system(), self.progress, self.written)

    NOTE_Y = HEADER_H + 24 + 140   # (where draw() puts the note)

    def progress(self, note: str) -> None:
        """The note under the question, changed while the model writes: called for every piece of text it streams, so
        the screen is touched only when the words change, at most every 2 s, and only the note's box, in GL16 (a full
        redraw each time makes the panel flash clean repeatedly)."""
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
        a.replace_top(self.lesson, card(path, True), code_or_why)
