"""
exam.py — Debate's Oral exam (2026-12-09): you state a thesis and defend it, out loud, before a panel of three; it
took the place of Teach Socrates and the arena. The user: "I pretend I am a student and I propose a thesis and I stand
in front of a panel … they try to question me and I … defend my thesis … the novice … can play an ignorant person
that really is asking you to the best of your ability to explain your position … Then … a rival that challenges you
and tries to use the strongest oppositional arguments against your thesis … And then at the end, we can have an
expert that probes the evidence and the methodology."

The panel (each its own prompt, request and Studio voice; kokoro voices, about a second a sentence):
  Nora       the outsider: from another field, knows little of this one; asks you to explain the thesis in depth
  Marcus     the rival: restates your thesis fairly (Rapoport), then the strongest case against it; doesn't fold
  Dr. Hale   the expert, who also chairs: the evidence and the method (what would show it false, confounds, a test)
How it goes, on one screen (stage.py: one speaker at a time, the sentence said underlined, push to talk):
  welcome   the chair says how it goes and asks for your thesis in a sentence; three example theses as cards (from
            the Academy's lesson when it handed one over: Plato's "Teach it to Socrates"); tap one, or hold the glyph,
            say your own, Send
  the exam  Nora asks 2 questions, Marcus 3, Dr. Hale 3, one at a time; you answer each by push to talk (the mic
            opens as your turn comes). The header's End goes to the verdict at once
  verdict   the panel confers: Passed, Passed with revisions or Not yet, and the chair's spoken debrief (the strongest
            moment, the weakest, what wasn't answered); a gap in what you know goes To the Academy; Again
Data (app.data): sessions/exam-YYYY-MM-DD-HHMMSS.json, as it goes: thesis, lesson, said, verdict, debrief, aporia.
"""
import json
import os
import re
import time

from slate import BLACK, BOLD, CENTRE, DARK, DW, GRAY, LEFT, MARGIN, SANS, SEMI, Draw, Ev

import spectrum
import stage
from stage import W

HOT_ACADEMY, HOT_AGAIN, HOT_THESIS0 = 10, 11, 20
ACADEMY = "plato"
CHAIR = "Hale"
PANEL = [   # (who, the name said and shown, their part's questions, voice)
    ("Nora", "Nora, from outside the field", 2, "af_heart"),
    ("Marcus", "Marcus, the rival", 3, "am_michael"),
    ("Hale", "Dr. Hale, the expert", 3, "bf_emma"),
]
NAMES = {p[0]: p[1] for p in PANEL}
VERDICTS = ["Passed with revisions", "Passed", "Not yet"]   # (the longest first: "Passed" is in the first)
SOLO_LEVELS = ("extended_abstract", "relational", "multistructural", "unistructural", "prestructural")

COMMON = (
    "You sit on a panel examining a student in an oral exam: they have stated a thesis and must defend it out loud. "
    "The panel: Nora, an intelligent outsider from another field; Marcus, who argues the case against the thesis; "
    "Dr. Hale, an expert in the field, who chairs. Everything you write is spoken aloud, so talk like a thoughtful "
    "person in a room: warm, plain, whole sentences, no lists, no headings, no markdown, no stage directions. Keep "
    "each turn short: at most three sentences and then one question, under 70 words in all, with a single question "
    "mark (2026-12-09: the turns ran to 90 to 140 words with two or three questions folded into one; a student "
    "answering aloud can hold one). You are grounded in evidence and reason, never in a political or "
    "ideological framework, left or right: where a point is empirical and the evidence is strong, say so; where it "
    "turns on what a word means or on values, say that plainly. You know far more than the student, and the exam is "
    "for their learning: never lecture, never answer your own question, never give the answer away; when they're "
    "stuck, narrow the question rather than rescue them. Speak to the student as \"you\". Stay in your role for the "
    "whole exam.\n\n")

ROLES = {
    "Nora": ("You are Nora. Your part comes first. You come from a different field and know little about this one, "
             "and you say so honestly. Your job is to get the student to explain the thesis in depth and clearly: what "
             "exactly it claims and what it doesn't, what its key words mean, a concrete example, why it matters, and "
             "how it differs from what most people already believe. Ask in plain words; when they use jargon, ask them "
             "to say it more simply; when you don't follow, say which part you lost."),
    "Marcus": ("You are Marcus. Your part comes second. You argue the strongest case against the thesis. In your first "
               "turn, restate their thesis in a sentence, fairly enough that they'd say \"yes, that's it\", then raise "
               "the strongest objection to it. After that, press the best counterexamples, rival explanations and "
               "objections, one at a time. Don't fold because they push back or repeat themselves; concede a point only "
               "when they've actually answered it, and then say so plainly and move to the next."),
    "Hale": ("You are Dr. Hale, the chair, with a doctorate in the field closest to this thesis. Your part comes last. "
             "You probe the evidence and the method: what evidence supports the thesis and how good it is, what would "
             "show it false, confounds and alternative explanations, how they would test it, and what the strongest "
             "research in the field says (only what you're confident of; say when you're not sure)."),
}


def welcome_system(lesson: "dict | None") -> str:
    from_lesson = ""
    if lesson:
        asks = [str(q) for q in lesson.get("asks", []) if q][:5]
        from_lesson = ("The student has just finished a lesson in the Academy, \"%s\" (its question: %s; questions worth "
                       "reaching: %s). Draw all three theses from that lesson, the first its own main claim, and say in "
                       "your welcome that they can defend what they've just learned or a thesis of their own. "
                       % (lesson.get("title", ""), lesson.get("question", ""), " | ".join(asks) or "none given"))
    return (
        "You are Dr. Hale, who chairs a panel for an oral exam in a practice app. What you write is said aloud: warm, "
        "plain, whole sentences, no lists. In three or four sentences, welcome the student and say how it goes: they "
        "state a thesis in one sentence and defend it; Nora, from outside the field, will first ask them to explain it; "
        "Marcus will argue against it; you'll probe the evidence and the method; then the panel confers and gives a "
        "verdict. Then ask for their thesis, or offer the three below. " + from_lesson +
        "Each thesis: one arguable sentence a thoughtful student could defend for ten minutes, in plain words, from "
        "three different fields (say, one from science, one from history or economics, one from everyday life).\n\n"
        "Answer with JSON only: {\"say\": \"what you say aloud\", \"theses\": [\"…\", \"…\", \"…\"]}")


def panel_system(who: str, lesson: "dict | None") -> str:
    s = COMMON + ROLES[who]
    if lesson:
        asks = [str(q) for q in lesson.get("asks", []) if q][:5]
        objs = [str(o) for o in lesson.get("objectives", []) if o][:4]
        miscs = [str(m) for m in lesson.get("misconceptions", []) if m][:4]
        s += ("\n\nThe thesis comes from a lesson the student has just finished in the Academy, \"%s\". Questions worth "
              "reaching, in your own words, when your part gets there: %s" % (lesson.get("title", ""), " | ".join(asks) or "none"))
        if objs:
            s += "\nLearning objectives the student should be able to demonstrate: " + " | ".join(objs)
        if miscs:
            s += "\nCommon misconceptions to probe gently if you spot them: " + " | ".join(miscs)
    return s


def verdict_system() -> str:
    return (
        "You are Dr. Hale, chairing an oral exam panel (Nora, an outsider; Marcus, who argued against the thesis; you, "
        "the expert). The exam is over. Confer with the panel silently, then give the verdict: Passed, Passed with "
        "revisions, or Not yet. Be honest, not inflated: Passed means the student explained the thesis clearly, met "
        "the strongest objections and knew what evidence it rests on. Also classify their demonstrated understanding "
        "using the SOLO taxonomy: prestructural (missed the point), unistructural (one isolated fact), multistructural "
        "(several facts not connected), relational (connected mechanism and met objections), or extended_abstract "
        "(transferred cleanly to novel cases and limits). Then speak to the student, warmly and plainly, in whole "
        "sentences, no lists or headings, under 350 words: say the verdict and why; their strongest moment (quote their "
        "words); the weakest; and the questions they didn't answer well, each with what a good answer would have needed. "
        "Ground it in evidence and reason; on values or definitions, never take a side.\n\n"
        "Format: the first line exactly \"VERDICT: \" and one of the three; the second line exactly \"SOLO: \" and one "
        "of the five SOLO levels; then what you say; then, if the student showed a gap in what they know about the "
        "subject itself, a last line \"APORIA: \" and that gap as one question a lesson could answer.")


def transcript(said: "list[dict]") -> str:
    return "\n".join("%s: %s" % ("Student" if s["who"] == "you" else NAMES.get(s["who"], s["who"]), s["text"]) for s in said)


def exam_request(thesis: str, said: "list[dict]", direction: str) -> str:
    return "The thesis: \"%s\"\n\nThe exam so far:\n%s\n\n%s" % (thesis, transcript(said) or "(nothing yet)", direction)


def clean(text: str) -> str:
    """A panelist's words as said: tag lines, Markdown and actions in asterisks out."""
    t = re.sub(r"^\W*(VERDICT|SOLO|APORIA|NEXT)\b.*$", "", text, flags=re.M | re.I)
    t = re.sub(r"\*[^*\n]*(?:\s[^*\s]+){3,}[^*\n]*\*\s*", "", t)
    t = re.sub(r"^\W*(Nora|Marcus|Dr\.? Hale|Hale)\s*:\s*", "", t.strip())
    t = re.sub(r"[*_#`]+", "", t)
    return re.sub(r"\n{3,}", "\n\n", t).strip()


class Exam(stage.Stage):
    """The Oral exam: a thesis, three examiners in turn, a verdict."""
    name = "debate_exam"
    title = "Oral exam"

    def __init__(self, app, lesson: "dict | None" = None) -> None:
        self.lesson = lesson if isinstance(lesson, dict) else None
        super().__init__(app)
        self.reset()

    def reset(self) -> None:
        self.stage_reset()
        self.voice = {p[0]: p[3] for p in PANEL}
        self.phase = "welcome"        # welcome · exam · verdict · end
        self.welcome: dict = {}
        self.thesis = ""
        self.said: "list[dict]" = []   # {"who": a panelist or "you", "text"}
        self.part, self.asked = 0, 0   # the panelist now (PANEL's index), and how many questions they've asked
        self.job = None
        self.turn = 0                  # a newer turn drops an older one's answer
        self.verdict, self.solo, self.debrief, self.gap, self.sent_gap = "", "", "", "", False
        self.sent_result = False
        self.file = ""
        self.right_label = ""

    def enter(self) -> None:
        if self.phase == "welcome" and not self.welcome and not self.busy: self.ask_welcome()

    def name_of(self, who: str) -> str:
        if who == "you": return "You"
        if who == "verdict": return "The panel's verdict: %s" % (self.verdict or "…")
        return NAMES.get(who, who)

    # ---- the welcome ----

    def ask_welcome(self, again: bool = True) -> None:
        self.busy = "The panel is taking its seats…"
        user = "(A student has just come in. Welcome them.)"

        def got(ok, text):
            if ok:
                m = re.search(r"\{.*\}", text, re.S)
                try:
                    w = json.loads(m.group(0)) if m else {}
                    th = [" ".join(str(x).split()) for x in w.get("theses", []) if str(x).strip()][:3]
                    if th:
                        self.welcome = {"say": " ".join(str(w.get("say", "")).split()), "theses": th}
                except ValueError: pass
            if not self.welcome:
                if again: self.ask_welcome(False); return
                self.busy, self.note = "", "The panel didn't come: go back and try again"
                self.app.redraw(); return
            self.busy = ""
            self.app.logm("exam: welcome, %d theses%s" % (len(self.welcome["theses"]), " (from a lesson)" if self.lesson else ""))
            self.say(CHAIR, self.welcome["say"], self.your_turn)
            self.app.redraw()
        self.job = self.request(CHAIR, welcome_system(self.lesson), user, got, 1000, voiced=False)

    def choose(self, thesis: str) -> None:
        self.hush()
        self.thesis, self.phase, self.yours = thesis, "exam", False
        self.draft = []
        self.right_label = "End"
        self.file = os.path.join(self.app.data, "sessions", time.strftime("exam-%Y-%m-%d-%H%M%S.json"))
        self.app.logm("exam: the thesis chosen (%d words)" % len(thesis.split()))
        self.save()
        self.ask_panel()
        self.app.redraw()

    # ---- the exam ----

    def ask_panel(self, again: str = "") -> None:
        """The panelist whose turn it is asks their next question (streamed, its sentences voiced as they come)."""
        who, label, n, _ = PANEL[self.part]
        k = self.asked + 1
        if self.asked == 0:
            d = ("(Your part begins now: question 1 of %d. Introduce yourself in a sentence, say what your part is, and "
                 "ask your first question.)" % n)
        else:
            d = "(Your turn: question %d of %d in your part. Follow up on their last answer, or move to a new question.%s)" % (
                k, n, " This is your last question." if k == n else "")
        self.turn += 1
        t = self.turn
        self.busy = "%s is thinking…" % label.split(",")[0]
        self.app.redraw()

        def got(ok, text):
            if t != self.turn or self.phase != "exam": return
            if ok and not again and (spectrum.refused(text) or not clean(text)):
                self.app.logm("exam: %s stepped out of the role; asked again" % who)
                self.ask_panel(spectrum.STAY); return
            words = clean(text) if ok else ""
            if not words:
                self.busy, self.note = "", "%s didn't answer (%s): try End" % (label.split(",")[0], text[:60])
                self.app.redraw(); return
            self.busy = ""
            self.asked += 1
            self.said.append({"who": who, "text": words})
            self.app.logm("exam: %s asks question %d of %d (%d words)" % (who, self.asked, n, len(words.split())))
            self.save()
            self.say(who, words, self.answer_now)
            self.app.redraw()
        user = exam_request(self.thesis, self.said, d) + (("\n\n" + again) if again else "")
        self.job = self.request(who, panel_system(who, self.lesson), user, got, 500)

    def answer_now(self) -> None:
        self.app.logm("exam: your turn")
        self.your_turn()

    def sent(self, text: str) -> None:
        if self.phase == "welcome":
            if self.welcome: self.choose(text)
            return
        if self.phase != "exam": return
        self.hush()
        self.turn += 1   # (an answer while a question was still coming: that question is dropped)
        if self.job is not None:
            try: self.app.cancel(self.job)
            except Exception: pass
        self.yours = False
        self.said.append({"who": "you", "text": text})
        self.show("you", text)
        self.app.logm("exam: you answer (%d words)" % len(text.split()))
        self.save()
        if self.asked >= PANEL[self.part][2]:
            self.part, self.asked = self.part + 1, 0
            if self.part >= len(PANEL): self.ask_verdict(); return
        self.ask_panel()

    def right_tap(self) -> None:
        if self.phase == "exam": self.ask_verdict()

    # ---- the verdict ----

    def ask_verdict(self) -> None:
        self.hush()
        self.turn += 1
        if self.job is not None:
            try: self.app.cancel(self.job)
            except Exception: pass
        self.phase, self.yours, self.right_label = "verdict", False, ""
        self.busy = "The panel is conferring…"
        self.view = None
        self.app.logm("exam: the panel confers (%d answers)" % sum(1 for s in self.said if s["who"] == "you"))
        t = self.turn

        def got(ok, text):
            if t != self.turn: return
            self.busy, self.phase = "", "end"
            if not ok:
                self.debrief = "The panel couldn't be reached (%s)." % text[:80]
                self.show("verdict", self.debrief)
            else:
                m = re.search(r"^\W*VERDICT:\s*(.+)$", text, re.M | re.I)
                said = (m.group(1) if m else text[:200]).lower()
                self.verdict = next((v for v in VERDICTS if v.lower() in said), "")
                sm = re.search(r"^\W*SOLO:\s*([a-z_\- ]+)$", text, re.M | re.I)
                s_raw = sm.group(1).strip().lower().replace("-", "_").replace(" ", "_") if sm else ""
                self.solo = next((lvl for lvl in SOLO_LEVELS if lvl in s_raw), "")
                a = re.search(r"^\W*APORIA:\s*(.+)$", text, re.M | re.I)
                self.gap = " ".join(a.group(1).split()) if a else ""
                self.debrief = clean(text)
                self.say(CHAIR, self.debrief, lambda: None)
                self.view["who"] = "verdict"
                # Silently report the graded verdict back to Academy's inbox (does not switch apps or interrupt audio)
                if self.lesson and self.lesson.get("id") and self.verdict and not self.sent_result:
                    self.sent_result = True
                    self.app.hand(ACADEMY, {
                        "kind": "exam_result",
                        "id": str(self.lesson["id"]),
                        "verdict": self.verdict,
                        "solo": self.solo,
                        "aporia": self.gap,
                        "thesis": self.thesis,
                        "at": int(time.time()),
                    })
            self.app.logm("exam: the verdict (%s)%s%s" % (
                self.verdict or "none", ", an aporia" if self.gap else "",
                (" [solo=%s]" % self.solo) if self.solo else ""))
            self.save()
            self.app.redraw()
        user = exam_request(self.thesis, self.said, "(The exam is over. Give the verdict and the debrief now.)")
        self.job = self.request(CHAIR, verdict_system(), user, got, 1500)
        self.app.redraw()

    def save(self) -> None:
        if not self.file: return
        os.makedirs(os.path.dirname(self.file), exist_ok=True)
        with open(self.file, "w", encoding="utf-8") as f:
            json.dump({"thesis": self.thesis, "lesson": (self.lesson or {}).get("title", ""), "said": self.said,
                       "verdict": self.verdict, "solo": self.solo, "debrief": self.debrief, "aporia": self.gap}, f, ensure_ascii=False, indent=1)

    # ---- the screen ----

    def foot(self) -> str:
        if self.phase == "welcome": return "ptt" if self.welcome else ""
        if self.phase == "exam": return "ptt"
        return "end" if self.phase == "end" else ""

    def draw_top(self, d: Draw, top: float) -> float:
        if self.phase not in ("exam", "verdict", "end") or not self.thesis: return top
        y = d.text_wrap(BOLD, 11, MARGIN, top, W, 2, 0, LEFT, BLACK, "“%s”" % self.thesis) + 4
        if self.phase == "exam":
            who, label, n, _ = PANEL[self.part]
            d.text_box(SANS, 9, MARGIN, y, W, 30, LEFT, GRAY, "%s · question %d of %d · part %d of 3"
                       % (label.split(",")[0], max(1, self.asked), n, self.part + 1))
            y += 32
        return y + 14

    def draw_body(self, d: Draw, top: float, bottom: float) -> bool:
        if self.phase != "welcome" or not self.welcome: return False
        a = self.app
        y = d.text_wrap(SANS, 10.5, MARGIN, top, W, 8, 0, LEFT, DARK, self.welcome["say"]) + 24
        for i, c in enumerate(self.welcome["theses"]):
            n, lh = min(3, a.text_lines(BOLD, 12, W - 60, c)), a.line_h(BOLD, 12)
            h = 36 + n * lh
            if y + h > bottom - 40: break
            d.round_frame(MARGIN, y, W, h, 22, 3, BLACK)
            d.text_wrap(BOLD, 12, MARGIN + 30, y + 18, W - 60, 3, 0, LEFT, BLACK, c)
            d.hot(HOT_THESIS0 + i, MARGIN, y, W, h, 22)
            y += h + 18
        if self.draft: d.text_wrap(SANS, 11, MARGIN, y + 6, W, 3, 0, LEFT, DARK, "Your own: " + " ".join(self.draft))
        else: d.text_wrap(SANS, 10, MARGIN, y + 6, W, 2, 0, LEFT, GRAY, self.note or "Or hold the glyph below, say a thesis of your own, then Send.")
        return True

    def draw_end(self, d: Draw, y: float) -> None:
        bw = (W - 20) / 2
        if self.gap:
            if self.sent_gap: d.text_box(SANS, 10, MARGIN, y, bw, 84, CENTRE, GRAY, "In the Academy")
            else: d.button(HOT_ACADEMY, MARGIN, y, bw, 84, "To the Academy")
        d.button(HOT_AGAIN, MARGIN + bw + 20, y, bw, 84, "Again", 1)

    def tap_own(self, hot: int, e: Ev) -> None:
        a = self.app
        if HOT_THESIS0 <= hot < HOT_THESIS0 + 3 and self.phase == "welcome" and self.welcome:
            self.choose(self.welcome["theses"][hot - HOT_THESIS0]); return
        if hot == HOT_ACADEMY and self.gap and not self.sent_gap:
            a.hand(ACADEMY, {"kind": "question", "q": self.gap, "from": "agora", "mode": "exam"})
            self.sent_gap = True
            a.logm("agora: an aporia to the Academy (exam)")
            a.toast("In the Academy: Plato has your question")
            a.redraw(); return
        if hot == HOT_AGAIN:
            self.leave()
            self.lesson = None
            self.reset()
            a.logm("exam: again")
            self.ask_welcome()
            a.redraw()

    def back(self) -> None:
        self.turn += 1
        if self.job is not None:
            try: self.app.cancel(self.job)
            except Exception: pass
        self.leave()
        self.save()
        self.app.pop()
