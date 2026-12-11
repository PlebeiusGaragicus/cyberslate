"""
exam.py — Debate's Oral exam (2026-12-09; upgraded with docs/research-debate-pedagogy.md):
You state a thesis and defend it out loud before a panel of three examiners grounded in Toulmin's Argument Pattern,
Walton's Argumentation Schemes & Critical Questions, Pragma-Dialectics, Rapoport steelmanning, Popperian
falsifiability, and Biggs' SOLO taxonomy.

The panel (each its own prompt, request and Studio voice; kokoro voices, ~1 s a sentence):
  Nora       the outsider (Toulmin C/D/Q & Paul-Elder Clarity/Precision): plain definitions, examples, qualifiers
  Marcus     the rival (Rapoport steelman + Walton CQs + Toulmin W/R): strongest objection, holds line on dodges
  Dr. Hale   the expert & chair (Popper falsifiability + Toulmin B): evidence quality, confounds, risky tests

Pedagogical mechanics:
  - Code-owned Toulmin ArgumentMap tracks schemes spotted, dodges, circularity, jargon, and strawmen across turns.
  - Diagnose-Before-Speak headers (LAST_TURN / SCHEME / PROBE_TARGET / SPEAK) stripped before speech/display.
  - 4-dimension rubric (Clarity, Warrants, Rebuttal, Method: 1-4) + deterministic verdict & SOLO ceiling in skills.py.
  - Tight-loop deliberate practice: "Redo weakest" replays the hardest panelist objection for an immediate second shot.
  - Closed two-way loop: exam_result silently updates Academy's LearnerStore; "To the Academy" files the aporia and
    queues a background ABVStudio lesson (POST /academy/jobs/ask) when Studio is reachable.
"""
import json
import os
import re
import time

from slate import BLACK, BOLD, CENTRE, DARK, DW, GRAY, LEFT, LIGHT, MARGIN, PALE, SANS, SEMI, WHITE, Draw, Ev

import skills
import spectrum
import stage
from stage import W

HOT_ACADEMY, HOT_AGAIN, HOT_REDO, HOT_THESIS0 = 10, 11, 12, 20
ACADEMY = "academy"
CHAIR = "Hale"
PANEL = [   # (who, the name said and shown, their part's questions, voice)
    ("Nora", "Nora, from outside the field", 2, "af_heart"),
    ("Marcus", "Marcus, the rival", 3, "am_michael"),
    ("Hale", "Dr. Hale, the expert", 3, "bf_emma"),
]
NAMES = {p[0]: p[1] for p in PANEL}
VERDICTS = ["Passed with revisions", "Passed", "Not yet"]   # (the longest first: "Passed" is in the first)
SOLO_LEVELS = ("extended_abstract", "relational", "multistructural", "unistructural", "prestructural")
DIM_LABELS = (("clarity", "Clarity"), ("warrants", "Warrants"), ("rebuttal", "Rebuttal"), ("method", "Method"))

COMMON = (
    "You sit on a panel examining a student in an oral exam: they have stated a thesis and must defend it out loud. "
    "The panel: Nora, an intelligent outsider from another field; Marcus, who argues the case against the thesis; "
    "Dr. Hale, an expert in the field, who chairs. Everything after SPEAK: is spoken aloud, so talk like a thoughtful "
    "person in a room: warm, plain, whole sentences, no lists, no headings, no markdown, no stage directions. Keep "
    "each spoken turn short: at most three sentences and then one question, under 70 words in all, with a single "
    "question mark. You are grounded in evidence and reason, never in a political or ideological framework, left or "
    "right: where a point is empirical and the evidence is strong, say so; where it turns on definitions or values, "
    "say that plainly. Never lecture, never answer your own question, never flatter a weak or evasive answer; when "
    "the student dodges, uses circular reasoning, or hides behind jargon, calmly name that specific gap and press "
    "again. Speak to the student as \"you\". Stay in your role for the whole exam.\n\n"
    "DIAGNOSE BEFORE SPEAKING (start every reply with these exact 4 lines; only SPEAK is read aloud):\n"
    "LAST_TURN: strong | partial | dodged | circular | jargon | strawman | none\n"
    "SCHEME: none | causal | analogy | expert | consequences | slippery_slope | definitional\n"
    "PROBE_TARGET: <the specific premise, warrant, objection, or falsifier you are testing>\n"
    "SPEAK: <your concise spoken turn, <=70 words, 1 question mark>\n\n")

ROLES = {
    "Nora": ("You are Nora. Your part comes first. You come from a different field and know little about this one, "
             "and you say so honestly. Your job is to clarify the Toulmin claim, definitions, concrete examples, "
             "and scope qualifiers: what exactly the thesis claims and what it does NOT claim, what its key words "
             "mean in plain English, and one concrete everyday example. If the student hides behind jargon or vague "
             "buzzwords, mark LAST_TURN: jargon and ask them to translate it into plain words with a real example."),
    "Marcus": ("You are Marcus. Your part comes second. You argue the strongest fair case against the thesis. "
               "On your first question, open with a 1-sentence Rapoport steelman (restate their thesis fairly enough "
               "that they'd say 'yes, that's it'), then raise the strongest objection or counterexample targeting "
               "their hidden warrant. On follow-ups, use the Walton Critical Questions when provided. Never fold "
               "because they push back, repeat themselves, or distort your objection: if they dodge, answer circularly, "
               "or strawman you, mark LAST_TURN accordingly, point out calmly what wasn't answered, and hold the line. "
               "Concede a point ONLY when they genuinely answer it, then say so plainly and test the next weakness."),
    "Hale": ("You are Dr. Hale, the chair, with a doctorate in the field closest to this thesis. Your part comes last. "
             "You test the evidence, backing, confounds, and Popperian falsifiability: how strong their evidence is, "
             "what alternative mechanism or confounding variable could explain the same facts, and what specific "
             "observable result would prove their thesis false. If they claim nothing could disprove it, press calmly "
             "on what separates an empirical claim from an article of faith."),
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
        "the expert). The exam is over. Confer with the panel silently and score the student honestly — NEVER inflate "
        "scores for fluent confidence or long answers that dodged the point.\n\n"
        "Score 4 dimensions from 1 (missing/evasive) to 4 (rigorous/complete):\n"
        "- clarity: plain definitions, concrete examples, clear scope/qualifiers (Nora's criteria)\n"
        "- warrants: evidence actually supports the claim without circularity (Toulmin D/W/B)\n"
        "- rebuttal: fairly engaged and answered Marcus's strongest objections instead of dodging or strawmanning\n"
        "- method: addressed confounds, limits, and concrete Popperian falsifiability (Dr. Hale's criteria)\n\n"
        "Also classify their demonstrated understanding using the SOLO taxonomy: prestructural (missed the point), "
        "unistructural (one isolated fact), multistructural (several facts not connected or objections dodged), "
        "relational (connected mechanism and met strongest objections), or extended_abstract (transferred cleanly to "
        "novel cases and explicit falsifiers).\n"
        "Verdict rules: Passed requires clarity/warrants/rebuttal/method averaging >=3.25 with rebuttal>=3 and "
        "warrants>=3; Passed with revisions for mixed performance; Not yet when objections were dodged, circular, "
        "or unfalsifiable.\n\n"
        "Format (exact line headers first; ONLY SPEAK is read aloud):\n"
        "SCORES: clarity=N warrants=N rebuttal=N method=N\n"
        "SOLO: prestructural | unistructural | multistructural | relational | extended_abstract\n"
        "VERDICT: Passed | Passed with revisions | Not yet\n"
        "SPEAK: <warm, plain spoken debrief, whole sentences, no lists, under 280 words: state the verdict and why, "
        "quote their strongest moment, name the weakest moment, and explain what a strong answer to the missed point "
        "would have needed>\n"
        "APORIA: <if they showed a substantive knowledge gap about the subject itself, one crisp question a lesson "
        "could answer; omit if none>")


def redo_feedback_system() -> str:
    return (
        "You are Dr. Hale, giving quick, sharp deliberate-practice coaching on a single retried oral-exam answer. "
        "Compare the student's new attempt against the exact objection that tripped them up earlier. "
        "Be honest (no flattery): say in 3 to 4 plain spoken sentences (under 90 words, no lists or markdown) "
        "whether they closed the gap, quote what improved, and name any remaining flaw.\n"
        "Start with one hidden line: LAST_TURN: strong | partial | dodged | circular\n"
        "Then: SPEAK: <your spoken coaching>")


def transcript(said: "list[dict]") -> str:
    return "\n".join("%s: %s" % ("Student" if s["who"] == "you" else NAMES.get(s["who"], s["who"]), s["text"]) for s in said)


def exam_request(thesis: str, said: "list[dict]", direction: str, arg_summary: str = "", walton_hint: str = "") -> str:
    extra = ""
    if arg_summary:
        extra += "\n\nArgument tracker:\n" + arg_summary
    if walton_hint:
        extra += "\n" + walton_hint
    return "The thesis: \"%s\"%s\n\nThe exam so far:\n%s\n\n%s" % (
        thesis, extra, transcript(said) or "(nothing yet)", direction
    )


def parse_panel_reply(text: str) -> "tuple[dict[str, str], str]":
    """Parse Diagnose-Before-Speak headers + clean spoken words for a panelist turn."""
    tags, body = skills.parse_diag_headers(text)
    body = re.sub(r"\*[^*\n]*(?:\s[^*\s]+){3,}[^*\n]*\*\s*", "", body)
    body = re.sub(r"^\W*(Nora|Marcus|Dr\.? Hale|Hale)\s*:\s*", "", body.strip())
    body = re.sub(r"[*_#`]+", "", body)
    return tags, re.sub(r"\n{3,}", "\n\n", body).strip()


def clean(text: str) -> str:
    """A panelist's words as said: diagnostic headers, tag lines, Markdown and actions in asterisks out."""
    _, body = parse_panel_reply(text)
    return body


class Exam(stage.Stage):
    """The Oral exam: a thesis, three examiners in turn, Toulmin/Walton tracking, blind rubric verdict & redo."""
    name = "debate_exam"
    title = "Oral exam"

    def __init__(self, app, lesson: "dict | None" = None, seed_thesis: str = "") -> None:
        self.lesson = lesson if isinstance(lesson, dict) else None
        self.seed_thesis = (seed_thesis or "").strip()
        super().__init__(app)
        self.reset()

    def reset(self) -> None:
        self.stage_reset()
        self.voice = {p[0]: p[3] for p in PANEL}
        self.phase = "welcome"        # welcome · exam · verdict · end · redo
        self.welcome: dict = {}
        self.thesis = ""
        self.said: "list[dict]" = []   # {"who": a panelist or "you", "text", optional "diag"}
        self.arg_map = skills.ArgumentMap("")
        self.last_diag: "dict[str, str]" = {}
        self.part, self.asked = 0, 0   # the panelist now (PANEL's index), and how many questions they've asked
        self.job = None
        self.turn = 0                  # a newer turn drops an older one's answer
        self.verdict, self.solo, self.debrief, self.gap, self.sent_gap = "", "", "", "", False
        self.scores: "dict[str, int]" = {}
        self.redo_q: "dict[str, str] | None" = None   # {"who", "question"} for deliberate-practice redo
        self.redo_done = False
        self.sent_result = False
        self.file = ""
        self.right_label = ""

    def enter(self) -> None:
        if self.seed_thesis and self.phase == "welcome":
            th = self.seed_thesis
            self.seed_thesis = ""
            self.choose(th)
            return
        if self.phase == "welcome" and not self.welcome and not self.busy:
            self.ask_welcome()

    def name_of(self, who: str) -> str:
        if who == "you": return "You"
        if who == "verdict": return "The panel's verdict: %s" % (self.verdict or "…")
        if who == "redo": return "Dr. Hale · Redo coaching"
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
        self.arg_map = skills.ArgumentMap(thesis)
        self.draft = []
        self.right_label = "End"
        self.file = os.path.join(self.app.data, "sessions", time.strftime("exam-%Y-%m-%d-%H%M%S.json"))
        self.app.logm("exam: the thesis chosen (%d words)" % len(thesis.split()))
        self.save()
        self.ask_panel()
        self.app.redraw()

    # ---- the exam ----

    def ask_panel(self, again: str = "") -> None:
        """The panelist whose turn it is asks their next question (streamed, Diagnose-Before-Speak stripped)."""
        who, label, n, _ = PANEL[self.part]
        k = self.asked + 1
        if self.asked == 0:
            if who == "Marcus":
                d = ("(Your part begins now: question 1 of %d. Introduce yourself briefly, restate the student's "
                     "thesis fairly in one sentence (Rapoport steelman), and raise the strongest objection.)" % n)
            else:
                d = ("(Your part begins now: question 1 of %d. Introduce yourself in a sentence, say what your part is, and "
                     "ask your first question.)" % n)
        else:
            press = ""
            ls = self.last_diag.get("status", "")
            if ls in ("dodged", "circular", "jargon", "strawman"):
                press = " Hold the line: their earlier answer showed %s — press directly rather than letting it slide." % ls
            d = "(Your turn: question %d of %d in your part. Follow up on their last answer, or move to a new weakness.%s%s)" % (
                k, n, press, " This is your last question." if k == n else "")
        self.turn += 1
        t = self.turn
        self.busy = "%s is thinking…" % label.split(",")[0]
        self.app.redraw()

        def got(ok, text):
            if t != self.turn or self.phase != "exam": return
            tags, words = parse_panel_reply(text) if ok else ({}, "")
            if ok and not again and (spectrum.refused(words or text) or not words):
                self.app.logm("exam: %s stepped out of the role; asked again" % who)
                self.ask_panel(spectrum.STAY); return
            if not words:
                self.busy, self.note = "", "%s didn't answer (%s): try End" % (label.split(",")[0], text[:60])
                self.app.redraw(); return
            self.busy = ""
            self.asked += 1
            diag = self.arg_map.record_diagnosis(who, tags)
            self.last_diag = diag
            entry: dict = {"who": who, "text": words}
            if any(diag.values()):
                entry["diag"] = diag
            self.said.append(entry)
            self.app.logm("exam: %s asks question %d of %d (%d words)" % (who, self.asked, n, len(words.split())))
            self.save()
            self.say(who, words, self.answer_now)
            self.app.redraw()

        walton = skills.walton_hint_for(self.arg_map.last_scheme()) if who in ("Marcus", "Hale") else ""
        user = exam_request(self.thesis, self.said, d, self.arg_map.summary_for_prompt(), walton) + (("\n\n" + again) if again else "")
        self.job = self.request(who, panel_system(who, self.lesson), user, got, 550)

    def answer_now(self) -> None:
        self.app.logm("exam: your turn")
        self.your_turn()

    def sent(self, text: str) -> None:
        if self.phase == "welcome":
            if self.welcome: self.choose(text)
            return
        if self.phase == "redo" and self.redo_q:
            self.submit_redo(text)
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

    # ---- the verdict (blind 4-dimension rubric + deterministic verdict math) ----

    def _pick_redo_question(self) -> "dict[str, str] | None":
        """Pick the highest-leverage Marcus/Hale question to offer for a tight deliberate-practice redo."""
        # Prefer a question whose follow-up diagnosed dodge/circular/partial, else Marcus's first objection
        qs = [s for s in self.said if s.get("who") in ("Marcus", "Hale")]
        if not qs:
            qs = [s for s in self.said if s.get("who") == "Nora"]
        if not qs:
            return None
        for idx, s in enumerate(self.said):
            if s.get("who") in ("Marcus", "Hale") and idx + 2 < len(self.said):
                nxt_d = (self.said[idx + 2].get("diag") or {}).get("status", "")
                if nxt_d in ("dodged", "circular", "strawman", "partial"):
                    return {"who": s["who"], "question": s["text"]}
        if self.scores:
            weakest = min(self.scores, key=lambda k: self.scores[k])
            want_who = "Nora" if weakest == "clarity" else ("Hale" if weakest == "method" else "Marcus")
            cand = next((s for s in qs if s["who"] == want_who), qs[0])
            return {"who": cand["who"], "question": cand["text"]}
        return {"who": qs[0]["who"], "question": qs[0]["text"]}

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
                tags, body = parse_panel_reply(text)
                raw_v = (tags.get("verdict") or text[:200]).lower()
                model_verdict = next((v for v in VERDICTS if v.lower() in raw_v), "")
                raw_s = (tags.get("solo") or "").strip().lower().replace("-", "_").replace(" ", "_")
                model_solo = next((lvl for lvl in SOLO_LEVELS if lvl in raw_s), "")
                self.scores = skills.parse_kv_scores(tags.get("scores", ""), skills.EXAM_DIMS, 1, 4)
                self.verdict, self.solo = skills.compute_exam_verdict(
                    self.scores, model_verdict, model_solo, self.arg_map
                )
                self.gap = " ".join((tags.get("aporia") or "").split())
                self.debrief = body
                self.redo_q = self._pick_redo_question()
                self.say(CHAIR, self.debrief, lambda: None)
                self.view["who"] = "verdict"
                # Record longitudinal debate skills
                try:
                    skills.SkillStore(self.app.data).record_exam(
                        self.thesis, self.scores, self.verdict, self.solo, self.gap
                    )
                except Exception:
                    pass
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
        user = exam_request(
            self.thesis, self.said,
            "(The exam is over. Score all 4 dimensions honestly, classify SOLO, then give the verdict and debrief.)",
            self.arg_map.summary_for_prompt(),
        )
        self.job = self.request(CHAIR, verdict_system(), user, got, 1500)
        self.app.redraw()

    # ---- tight-loop deliberate-practice redo (Ericsson 1993; Sadler 1989) ----

    def start_redo(self) -> None:
        if not self.redo_q: return
        self.hush()
        self.phase = "redo"
        self.draft = []
        who = self.redo_q["who"]
        q = self.redo_q["question"]
        self.app.logm("exam: redo weakest (%s)" % who)
        def ready():
            self.app.logm("exam: your turn")
            self.your_turn()
        self.say(who, "Let's try that objection again. " + q, ready)
        self.app.redraw()

    def submit_redo(self, text: str) -> None:
        self.hush()
        self.yours = False
        self.busy = "Dr. Hale is checking your retry…"
        self.show("you", text)
        self.app.redraw()
        q = (self.redo_q or {}).get("question", "")
        who = (self.redo_q or {}).get("who", "Marcus")
        u = (
            "Thesis: \"%s\"\nObjection from %s: %s\n\nStudent's retried answer: %s\n\n"
            "(Coach the retried answer briefly.)" % (self.thesis, who, q, text)
        )
        t = self.turn

        def got(ok, reply):
            if t != self.turn: return
            self.busy, self.phase, self.redo_done = "", "end", True
            _, words = parse_panel_reply(reply) if ok else ({}, "")
            msg = words or "Couldn't score the retry right now."
            self.say(CHAIR, msg, lambda: None)
            self.view["who"] = "redo"
            self.app.logm("exam: redo coached (%d words)" % len(msg.split()))
            self.app.redraw()

        self.job = self.request(CHAIR, redo_feedback_system(), u, got, 400)

    def save(self) -> None:
        if not self.file: return
        os.makedirs(os.path.dirname(self.file), exist_ok=True)
        with open(self.file, "w", encoding="utf-8") as f:
            json.dump({
                "thesis": self.thesis, "lesson": (self.lesson or {}).get("title", ""), "said": self.said,
                "arg_map": self.arg_map.to_dict(), "scores": self.scores,
                "verdict": self.verdict, "solo": self.solo, "debrief": self.debrief, "aporia": self.gap,
            }, f, ensure_ascii=False, indent=1)

    # ---- the screen ----

    def foot(self) -> str:
        if self.phase == "welcome": return "ptt" if self.welcome else ""
        if self.phase in ("exam", "redo"): return "ptt"
        return "end" if self.phase == "end" else ""

    def draw_top(self, d: Draw, top: float) -> float:
        if self.phase not in ("exam", "verdict", "end", "redo") or not self.thesis: return top
        y = d.text_wrap(BOLD, 11, MARGIN, top, W, 2, 0, LEFT, BLACK, "“%s”" % self.thesis) + 4
        if self.phase == "exam":
            who, label, n, _ = PANEL[self.part]
            d.text_box(SANS, 9, MARGIN, y, W, 30, LEFT, GRAY, "%s · question %d of %d · part %d of 3"
                       % (label.split(",")[0], max(1, self.asked), n, self.part + 1))
            y += 32
        elif self.phase == "redo" and self.redo_q:
            d.text_box(SEMI, 9, MARGIN, y, W, 30, LEFT, DARK, "Deliberate retry · answering %s's objection" % self.redo_q["who"])
            y += 32
        elif self.phase == "end" and self.scores:
            # Compact 4-dimension Toulmin/Joughin scorecard strip
            pw = (W - 24) / 4.0
            for idx, (k, lbl) in enumerate(DIM_LABELS):
                px = MARGIN + idx * (pw + 8.0)
                v = self.scores.get(k, 0)
                d.round_rect(px, y + 4, pw, 58, 12, PALE if v < 3 else WHITE)
                d.round_frame(px, y + 4, pw, 58, 12, 1.5, BLACK if v >= 3 else GRAY)
                d.text_box(SEMI, 8.2, px + 6, y + 8, pw - 12, 22, CENTRE, GRAY, lbl)
                d.text_box(BOLD, 9.5, px + 6, y + 32, pw - 12, 24, CENTRE, BLACK, "%d/4" % v if v else "-")
            y += 68
            if self.solo:
                d.text_box(SANS, 8.5, MARGIN, y, W, 26, LEFT, GRAY,
                           "SOLO: %s" % self.solo.replace("_", " ").title())
                y += 28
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
        # Optional compact "Redo weakest" pill on the speed-pill row (left of 1.0x speed pill)
        if self.redo_q and not self.redo_done and self.verdict != "Passed":
            rw = 390.0
            d.small_button(HOT_REDO, MARGIN, y - 58, rw, 46, "Redo %s's objection" % self.redo_q["who"])
        bw = (W - 20) / 2
        if self.gap:
            if self.sent_gap: d.text_box(SANS, 10, MARGIN, y, bw, 84, CENTRE, GRAY, "In the Academy")
            else: d.button(HOT_ACADEMY, MARGIN, y, bw, 84, "To the Academy")
        d.button(HOT_AGAIN, MARGIN + bw + 20, y, bw, 84, "Again", 1)

    def tap_own(self, hot: int, e: Ev) -> None:
        a = self.app
        if HOT_THESIS0 <= hot < HOT_THESIS0 + 3 and self.phase == "welcome" and self.welcome:
            self.choose(self.welcome["theses"][hot - HOT_THESIS0]); return
        if hot == HOT_REDO and self.phase == "end" and self.redo_q:
            self.start_redo(); return
        if hot == HOT_ACADEMY and self.gap and not self.sent_gap:
            self.sent_gap = True
            skills.send_aporia_to_academy(a, self.gap, "exam", self.thesis)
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
