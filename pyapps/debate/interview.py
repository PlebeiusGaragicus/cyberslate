"""
interview.py — Debate's Job interview (2026-12-09; upgraded with docs/research-debate-pedagogy.md):
A structured panel interview grounded in I-O psychology (Sackett et al. 2022, Campion/Palmer/Campion 1997,
Levashina et al. 2014, Latham & Saari 1980, Janz 1982, Smith & Kendall 1963 BARS, Minto Pyramid Principle):
  - Pre-anchored job-analysis panel: 3 panelists (1 PBDI behavioral, 1 role-craft, 1 situational), each with
    an explicit competency and hidden Behaviorally Anchored Rating Scale (1 / 3 / 5) generated BEFORE you speak.
  - Objective delivery telemetry: seconds, cut-off, words/min, and I-vs.-We individual ownership ratio.
  - Independent blind per-answer BARS grading (1 small isolated pass per answer — eliminates cross-question halo
    and verbosity bias) + deterministic completeness/ownership caps + mechanical verdict rule (Campion #15).
  - Tight-loop deliberate practice (Ericsson 1993; Sadler 1989): "Redo Q<N>" gives an immediate second shot at
    your weakest answer, re-grades blindly against the same BARS, and displays the Before -> After delta.
"""
import json
import os
import re
import time

import slate
from slate import BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, LEFT, LIGHT, MARGIN, PALE, SANS, SEMI, WHITE, Draw, Ev

import skills
import stage
from stage import W

HOT_JOB0, HOT_AGAIN, HOT_REDO, HOT_RETRY_MIC = 10, 20, 21, 22
ANSWER_S = 300                                # five minutes an answer, cut off then
VOICES = {"woman": ["af_heart", "bf_emma", "af_bella"], "man": ["bm_lewis", "am_michael", "bm_george"]}
CHAIR = "chair"                               # who the welcome is said by, before the panel has names
QTYPES = ("behavioral_pbdi", "role_craft", "situational")

RULES = ("Everything you write is said aloud by a voice, so write plain speech: whole sentences, no lists, no "
         "headings, no Markdown, no stage directions.")


def welcome_system() -> str:
    return (
        "You chair a job interview panel; you are the hiring manager. A candidate has just sat down to practise a panel "
        "interview. " + RULES + " In three or four sentences: welcome them warmly but briefly, say how this goes (three "
        "of you will each ask one question with a few parts; they have five minutes to answer each one, and at five "
        "minutes they're cut off, as in a real panel; then you'll give them honest structured feedback), and ask what job "
        "they're interviewing for; say that if they're not sure, they can pick one of the three on the screen. Offer three "
        "jobs that are different in kind (for example one office or tech role, one hands-on or public-facing role, one "
        "leadership role), each a short title with the kind of employer.\n\n"
        "Answer with JSON only: {\"name\": \"your first name\", \"voice\": \"woman|man\", \"say\": \"what you say aloud\", "
        "\"jobs\": [\"…\", \"…\", \"…\"]}")


def panel_system() -> str:
    return (
        "You assemble a realistic interview panel (structured Campion/BARS standard) for a job and write their questions "
        "AND pre-anchored rating rubrics before the candidate speaks. The panel is three people: the hiring manager (who "
        "chairs), a senior peer the candidate would work alongside, and either someone from people/HR or a leader from a "
        "partner team. Give the employer a plausible one-line description (made up, not a real company). Across the three, "
        "include:\n"
        "1. type=\"behavioral_pbdi\": a past-behavior question ('Tell us about a specific time when…') requiring Situation, "
        "individual Action ('I', not just 'we'), and measurable Result.\n"
        "2. type=\"role_craft\": a job-specific technical or craft problem-solving question.\n"
        "3. type=\"situational\": a future hypothetical ('What would you do if…') testing judgment, trade-offs, and collaboration.\n"
        "Each panelist asks ONE multipart question (2 or 3 parts) fitting a five-minute spoken answer, introduces themselves "
        "in one sentence, and defines concrete Behaviorally Anchored Rating Scales (BARS: 1=weak/red-flag, 3=meets bar, "
        "5=strong hire). For intro and question: " + RULES + "\n\n"
        "Answer with JSON only:\n"
        "{\"company\": \"one line\", \"panel\": [{\"name\": \"first name\", \"role\": \"their title\", "
        "\"voice\": \"woman|man\", \"type\": \"behavioral_pbdi|role_craft|situational\", "
        "\"competency\": \"short competency name\", \"intro\": \"one sentence, said aloud\", "
        "\"question\": \"the whole question as asked aloud, every part in it\", "
        "\"parts\": [\"part 1\", \"part 2\", \"part 3\"], "
        "\"bars\": {\"1\": \"weak/red-flag anchor\", \"3\": \"meets-bar anchor\", \"5\": \"strong-hire anchor\"}}, {…}, {…}]}")


def panel_request(job: str, chair: dict) -> str:
    return ("The job: %s\nThe chair, who must be the first of the three: %s, the hiring manager (a %s)."
            % (job, chair.get("name", "Sam"), chair.get("voice", "woman")))


def grade_answer_system() -> str:
    return (
        "You are an objective Industrial-Organizational (I-O) psychology interview rater scoring ONE candidate answer "
        "blindly against its pre-anchored Behaviorally Anchored Rating Scale (BARS). Guard strictly against:\n"
        "- Verbosity bias: NEVER reward long rambling answers over crisp, answer-first (Minto Pyramid) answers. "
        "A rambling answer cut off at 5 minutes that misses a sub-part is mediocre or weak (<=3), never a 5.\n"
        "- 'We'-hiding on behavioral questions: if the candidate only says 'we did X' without stating their own "
        "specific decisions and actions, set individual_action=false and score <=2.\n"
        "- Empty or evasive answers: score 1.\n\n"
        "Respond with JSON only:\n"
        "{\n"
        "  \"parts_covered\": [{\"part\": \"short part\", \"status\": \"full|partial|missed\"}],\n"
        "  \"star_check\": {\"situation\": true, \"task\": true, \"individual_action\": true, \"measurable_result\": true},\n"
        "  \"pyramid_clarity\": 1,\n"
        "  \"bars_score\": 1,\n"
        "  \"evidence_quote\": \"short verbatim quote from candidate's answer\",\n"
        "  \"strongest\": \"one crisp sentence of what landed\",\n"
        "  \"gap\": \"one crisp sentence of the single biggest missing element or red flag\"\n"
        "}\n"
        "(pyramid_clarity: 1-4; bars_score: integer 1 to 5 strictly anchored to the BARS provided.)")


def grade_answer_request(job: str, company: str, panelist: dict, answer: dict, telem: dict) -> str:
    bars = panelist.get("bars") if isinstance(panelist.get("bars"), dict) else {}
    return (
        "Job: %s at %s\n"
        "Panelist: %s (%s) | Type: %s | Competency: %s\n"
        "Question: %s\n"
        "Required parts: %s\n"
        "BARS anchors:\n"
        "  1 (Weak): %s\n"
        "  3 (Meets bar): %s\n"
        "  5 (Strong hire): %s\n"
        "Delivery telemetry: %d seconds of 300%s, %d words (%d wpm), personal 'I' count=%d vs 'we' count=%d%s\n"
        "Candidate answer:\n%s"
        % (
            job, company, panelist.get("name", ""), panelist.get("role", ""),
            panelist.get("type", "behavioral_pbdi"), panelist.get("competency", "core role skill"),
            panelist.get("question", ""), " | ".join(panelist.get("parts") or []),
            bars.get("1", "Vague, misses parts, no concrete evidence or ownership."),
            bars.get("3", "Answers all parts clearly with concrete reasoning and real outcome."),
            bars.get("5", "Answer-first Pyramid structure, clear personal 'I' ownership, trade-offs, measurable impact under 4:30."),
            telem["seconds"], " (CUT OFF AT 5 MIN)" if telem["cut"] else "",
            telem["words"], telem["wpm"], telem["i_count"], telem["we_count"],
            " [HEAVY 'WE' — CHECK INDIVIDUAL OWNERSHIP]" if telem["we_heavy"] else "",
            answer.get("text") or "(nothing was heard)",
        )
    )


def feedback_system() -> str:
    return (
        "You chaired a job interview panel (structured Campion/BARS standard) and now give the candidate the panel's feedback, aloud, as a good "
        "hiring manager would to someone practising: honest, specific, and kind — never inflated. " + RULES + " "
        "If independent per-question BARS scorecards are provided below, stay 100% faithful to those scores and the "
        "panel's mechanical verdict (do not soften a weak score into praise). Go through the three answers in order: "
        "quote what landed, name any missed part, flag 'we'-hiding or rambling/cut-off pacing where present, and finish "
        "with the panel's decision and the one or two highest-leverage changes to practice next. Under 380 words. "
        "If an answer is empty, say plainly that the panel didn't hear an answer. "
        "End with one last line by itself: VERDICT: forward or VERDICT: not yet")


def feedback_request(job: str, company: str, panel: "list[dict]", answers: "list[dict]", grades: "list[dict] | None" = None,
                     mech_verdict: str = "") -> str:
    out = ["The job: %s at %s." % (job, company), ""]
    for i, (p, a) in enumerate(zip(panel, answers)):
        out.append("Question %d, asked by %s (%s): %s" % (i + 1, p["name"], p["role"], p["question"]))
        out.append("Its parts: " + " | ".join(p.get("parts", [])))
        out.append("The candidate's answer (%d seconds of five minutes%s): %s"
                   % (a.get("seconds", 0), ", cut off at five minutes" if a.get("cut") else "",
                      a.get("text") or "(nothing was heard)"))
        if grades and i < len(grades) and isinstance(grades[i], dict) and grades[i].get("bars_score"):
            g = grades[i]
            missed = [x.get("part", "") for x in (g.get("parts_covered") or []) if isinstance(x, dict) and x.get("status") == "missed"]
            out.append("Blind BARS score: %d/5 | Strongest: %s | Gap: %s%s" % (
                g["bars_score"], g.get("strongest", ""), g.get("gap", ""),
                (" | Missed parts: " + ", ".join(missed)) if missed else "",
            ))
        out.append("")
    if mech_verdict:
        out.append("Mechanical panel decision (from BARS scores): VERDICT: %s" % mech_verdict)
    out.append("(Give the panel's feedback now, as the chair.)")
    return "\n".join(out)


def redo_summary_system() -> str:
    return (
        "You are the hiring manager coaching a candidate who just retried their weakest interview question. " + RULES + " "
        "In 3 to 4 crisp spoken sentences (under 90 words), state their Before -> After BARS score, quote specifically "
        "what improved, and note any single remaining gap.")


def parse_json(text: str) -> dict:
    m = re.search(r"\{.*\}", text, re.S)
    if not m: raise ValueError("no JSON in the answer")
    return json.loads(m.group(0))


def parse_grade_json(text: str, telem: dict, qtype: str) -> "dict | None":
    try:
        g = parse_json(text)
    except ValueError:
        return None
    if not isinstance(g, dict) or not isinstance(g.get("bars_score"), (int, float)):
        return None
    raw_sc = int(round(float(g["bars_score"])))
    g["raw_bars_score"] = max(1, min(5, raw_sc))
    g["bars_score"] = skills.cap_bars_score(raw_sc, g, telem, qtype)
    g["telemetry"] = telem
    return g


class Interview(stage.Stage):
    """A structured practice panel interview with pre-anchored BARS, independent blind grading, and Redo loop."""
    name = "debate_interview"
    title = "Job interview"

    def __init__(self, app, scenario: "dict | None" = None) -> None:
        super().__init__(app)
        self._scenario = scenario
        self.reset()

    def reset(self) -> None:
        self.phase = "welcome"        # welcome · panel · ask · answer · answer_wait · hearing · grading · feedback · end · redo_ask · redo_answer · redo_grade
        self.welcome: dict = {}       # {"name", "voice", "say", "jobs"}
        self.job = ""
        self.company = ""
        self.panel: "list[dict]" = []
        self.answers: "list[dict]" = []
        self.grades: "list[dict]" = []
        self.avg_bars = 0.0
        self.redo_idx = -1
        self.redo_delta: "tuple[int, int, int] | None" = None   # (q_idx, before_score, after_score)
        self.q = -1                   # the question being asked or answered
        self.started = 0.0            # when the answer's recording was started
        self.feedback = ""
        self.verdict = ""
        self.gone = False
        self.file = os.path.join(self.app.data, "sessions", time.strftime("interview-%Y-%m-%d-%H%M%S.json"))
        self.voice = {}
        self.busy = "The panel is coming in…"
        if isinstance(self._scenario, dict) and self._scenario.get("questions"):
            self._load_scenario(self._scenario)

    def _load_scenario(self, sc: dict) -> None:
        self.title = str(sc.get("title") or "Job interview")[:24]
        self.job = str(sc.get("title") or "Panel interview")
        self.company = str(sc.get("subtitle") or "")
        used: set = set()
        panel: "list[dict]" = []
        for i, q in enumerate((sc.get("questions") or [])[:3]):
            key = "p%d" % i
            item = {
                "key": key,
                "name": str(q.get("speaker") or ("Panelist %d" % (i + 1))),
                "role": str(q.get("role") or "Panelist"),
                "voice": str(q.get("voice") or ("woman" if i % 2 == 0 else "man")),
                "type": str(q.get("type") or QTYPES[i % len(QTYPES)]),
                "competency": str(q.get("competency") or q.get("role") or "role skill"),
                "intro": str(q.get("intro") or ""),
                "question": str(q.get("question") or ""),
                "parts": [str(s) for s in (q.get("parts") or []) if str(s).strip()][:4],
                "bars": dict(q.get("bars")) if isinstance(q.get("bars"), dict) else {},
            }
            kok = str(q.get("kokoro") or "").strip()
            self.voice[key] = kok if kok else self.pick(item["voice"], used)
            used.add(self.voice[key])
            panel.append(item)
        self.panel = panel
        self.busy = ""

    # ---- the flow ----

    def enter(self) -> None:
        if self.phase == "welcome" and not getattr(self, "asked", False):
            self.asked = True
            if self.panel:
                self.app.logm("interview: scenario panel %s" % ", ".join("%s (%s)" % (x["name"], x["role"]) for x in self.panel))
                self.save()
                self.ahead(self.panel[0]["key"], self.spoken(0))
                self.ask(0)
            elif not self.welcome and self.busy:
                self.ask_welcome()

    def ask_welcome(self) -> None:
        self.request(CHAIR, welcome_system(), "(The candidate has sat down. Welcome them.)", self.got_welcome, 900, voiced=False)

    def got_welcome(self, ok: bool, text: str) -> None:
        if self.gone: return
        try:
            w = parse_json(text) if ok else {}
            jobs = [" ".join(str(j).split()) for j in w.get("jobs", []) if str(j).strip()][:3]
            if not jobs or not w.get("say"): raise ValueError("no jobs")
        except ValueError:
            self.busy, self.note = "", "The panel didn't come in (%s): go back and try again" % (text[:60] if not ok else "its words were garbled")
            self.app.redraw(); return
        w["jobs"] = jobs
        self.welcome, self.busy = w, ""
        self.voice[CHAIR] = self.pick(str(w.get("voice", "")), set())
        self.app.logm("interview: welcome, %d jobs" % len(jobs))
        self.say(CHAIR, w["say"], self.your_turn)   # (then the glyph: say a job of your own, or tap one)
        self.app.redraw()

    def pick(self, kind: str, used: set) -> str:
        vs = VOICES.get(kind.lower(), VOICES["woman"] + VOICES["man"])
        return next((v for v in vs if v not in used), next(v for v in VOICES["woman"] + VOICES["man"] if v not in used))

    def choose(self, job: str) -> None:
        self.hush()
        self.job, self.phase, self.busy = job, "panel", "The panel is taking their seats…"
        self.draft = []
        self.app.logm("interview: the job chosen (%d words)" % len(job.split()))
        self.view = None
        self.ask_panel(True)
        self.app.redraw()

    def ask_panel(self, again: bool) -> None:
        self.request("", panel_system(), panel_request(self.job, self.welcome), lambda ok, t: self.got_panel(ok, t, again),
                     2800, voiced=False)

    def got_panel(self, ok: bool, text: str, again: bool) -> None:
        if self.gone: return
        try:
            p = parse_json(text) if ok else {}
            panel = [x for x in p.get("panel", []) if x.get("name") and x.get("question")][:3]
            if len(panel) < 3: raise ValueError("not three")
        except ValueError:
            if again: self.ask_panel(False); return
            self.phase, self.busy, self.note = "welcome", "", "The panel couldn't be put together: try another job"
            self.app.redraw(); return
        self.company = " ".join(str(p.get("company", "")).split())
        used = {self.voice.get(CHAIR, "")}
        for i, x in enumerate(panel):
            x["parts"] = [" ".join(str(s).split()) for s in x.get("parts", []) if str(s).strip()][:4]
            x["type"] = str(x.get("type") or QTYPES[i]).strip()
            x["competency"] = str(x.get("competency") or x.get("role") or "role skill").strip()
            if not isinstance(x.get("bars"), dict):
                x["bars"] = {}
            x["key"] = "p%d" % i
            self.voice[x["key"]] = self.voice[CHAIR] if i == 0 else self.pick(str(x.get("voice", "")), used)
            used.add(self.voice[x["key"]])
        self.panel = panel
        self.app.logm("interview: panel %s" % ", ".join("%s (%s)" % (x["name"], x["role"]) for x in panel))
        self.save()
        self.ahead(panel[0]["key"], self.spoken(0))
        self.busy = ""
        self.ask(0)

    def spoken(self, i: int) -> str:
        x = self.panel[i]
        return "%s %s" % (x.get("intro", "").strip(), x["question"].strip())

    def ask(self, i: int) -> None:
        """Panelist I introduces themselves and asks; then the answer's five minutes."""
        if self.gone: return
        self.q, self.phase = i, "ask"
        self.app.logm("interview: question %d asked" % (i + 1))
        if i + 1 < len(self.panel): self.ahead(self.panel[i + 1]["key"], self.spoken(i + 1))
        self.say(self.panel[i]["key"], self.spoken(i), lambda: self.answer(i))
        self.app.redraw()

    def answer(self, i: int) -> None:
        if self.gone: return
        if not stage.HEARD and self.app.mic() < 2:
            self.phase = "answer_wait"
            self.note = "Connect Bluetooth headphones to answer" if self.app.mic() == 1 else "Headset mic is off (Settings: hold Bluetooth)"
            self.app.redraw()
            return
        self.phase, self.started, self.note = "answer", time.monotonic(), ""
        self.free(ANSWER_S, lambda text: self.answered(i, text))
        self.app.redraw()

    def _measure_answer(self, text: str) -> dict:
        secs = time.monotonic() - self.started
        try:
            info = slate.wav_info(self.wav) if not stage.HEARD and os.path.exists(self.wav) else None
            if info: secs = info[2] / float(info[0])
        except Exception: pass
        secs = min(float(ANSWER_S), secs)
        a = {"text": text, "seconds": int(round(secs)), "cut": secs >= ANSWER_S - 2}
        a["telemetry"] = skills.interview_telemetry(text, a["seconds"], a["cut"])
        return a

    def answered(self, i: int, text: str) -> None:
        if self.gone: return
        a = self._measure_answer(text)
        self.answers.append(a)
        self.app.logm("interview: answer %d (%d words, %d s%s)" % (i + 1, len(text.split()), a["seconds"], ", cut off" if a["cut"] else ""))
        self.save()
        thanks = "That's time. Thank you." if a["cut"] else "Thank you."
        if i + 1 < len(self.panel):
            self.say(self.panel[i]["key"], thanks, lambda: self.ask(i + 1))
        else:
            self.phase, self.busy = "grading", "Scoring each answer independently…"
            self.grades = []
            self.say(self.panel[i]["key"], thanks + " That's all our questions. Give us a moment.", lambda: None)
            self._grade_next(0)
        self.app.redraw()

    def _grade_next(self, idx: int) -> None:
        """Campion Component #8: score each answer independently against its pre-anchored BARS."""
        if self.gone: return
        if idx >= len(self.panel) or idx >= len(self.answers):
            self._ask_final_feedback()
            return
        p, a = self.panel[idx], self.answers[idx]
        telem = a.get("telemetry") or skills.interview_telemetry(a.get("text", ""), a.get("seconds", 0), a.get("cut", False))
        # Only run blind BARS passes when the panel carries BARS (or always, with graceful fallback on legacy mocks)
        self.busy = "Scoring question %d of %d…" % (idx + 1, len(self.panel))
        self.app.redraw()

        def got(ok: bool, text: str) -> None:
            if self.gone: return
            g = parse_grade_json(text, telem, p.get("type", "")) if ok else None
            if g is None:
                # Legacy mock / non-JSON fallback: skip straight to holistic feedback cleanly
                self.grades = []
                self._ask_final_feedback()
                return
            self.grades.append(g)
            self.app.logm("interview: q%d BARS %d/5 (raw=%d, words=%d)" % (
                idx + 1, g["bars_score"], g["raw_bars_score"], telem["words"]
            ))
            self._grade_next(idx + 1)

        req = grade_answer_request(self.job, self.company, p, a, telem)
        self.request("", grade_answer_system(), req, got, 700, voiced=False)

    def _ask_final_feedback(self) -> None:
        if self.gone: return
        self.phase, self.busy = "feedback", "The panel is talking it over…"
        mech_v = ""
        if len(self.grades) == len(self.panel):
            mech_v, self.avg_bars = skills.compute_interview_verdict(self.grades)
        req = feedback_request(self.job, self.company, self.panel, self.answers, self.grades or None, mech_v)
        self.request(self.panel[0]["key"], feedback_system(), req, lambda ok, t: self.got_feedback(ok, t, mech_v), 1500)
        self.app.redraw()

    def got_feedback(self, ok: bool, text: str, mech_verdict: str = "") -> None:
        if self.gone: return
        self.busy = ""
        m = re.search(r"^\W*VERDICT:\s*(.+)$", text, re.M | re.I) if ok else None
        model_v = " ".join(m.group(1).split()).strip(" .").lower() if m else ""
        # Campion Component #15: mechanical BARS verdict overrides LLM leniency when blind grades exist!
        self.verdict = mech_verdict or model_v
        self.feedback = re.sub(r"[*_#`]+", "", text[:m.start()] if m else text).strip() if ok else \
            "The panel couldn't give its feedback (%s)." % text[:80]
        if self.grades:
            worst = min(range(len(self.grades)), key=lambda i: int(self.grades[i].get("bars_score", 5)))
            self.redo_idx = worst if int(self.grades[worst].get("bars_score", 5)) < 5 else -1
            try:
                skills.SkillStore(self.app.data).record_interview(self.job, self.grades, self.verdict)
            except Exception:
                pass
        self.app.logm("interview: feedback (%d words)%s" % (len(self.feedback.split()), ", verdict %s" % self.verdict if self.verdict else ""))
        self.save()

        def done():
            self.phase = "end"
            self.app.redraw()
        self.say(self.panel[0]["key"], self.feedback, done)
        self.app.redraw()

    # ---- tight-loop deliberate-practice redo for weakest question (Ericsson 1993; Sadler 1989) ----

    def start_redo(self) -> None:
        if not (0 <= self.redo_idx < len(self.panel)): return
        self.hush()
        self.q = self.redo_idx
        self.phase = "redo_ask"
        p = self.panel[self.q]
        self.app.logm("interview: redo q%d" % (self.q + 1))
        self.say(p["key"], "Let's try that question again. " + p["question"], self.redo_answer)
        self.app.redraw()

    def redo_answer(self) -> None:
        if self.gone: return
        self.phase, self.started = "redo_answer", time.monotonic()
        self.free(ANSWER_S, self.redo_answered)
        self.app.redraw()

    def redo_answered(self, text: str) -> None:
        if self.gone: return
        idx = self.q
        p = self.panel[idx]
        a = self._measure_answer(text)
        telem = a["telemetry"]
        before = int(self.grades[idx].get("bars_score", 1)) if idx < len(self.grades) else 0
        self.phase, self.busy = "redo_grade", "Scoring your retry…"
        self.app.redraw()

        def got_grade(ok: bool, raw: str) -> None:
            if self.gone: return
            g = parse_grade_json(raw, telem, p.get("type", "")) if ok else None
            after = g["bars_score"] if g else before
            if g and idx < len(self.grades):
                self.grades[idx] = g
                self.verdict, self.avg_bars = skills.compute_interview_verdict(self.grades)
                self.redo_delta = (idx, before, after)
                self.app.logm("interview: redo q%d BARS %d -> %d/5" % (idx + 1, before, after))
                self.save()
            u = (
                "Question %d (%s): %s\nBefore BARS: %d/5 -> After BARS: %d/5\n"
                "New strongest: %s\nRemaining gap: %s\nCandidate's retried answer: %s"
                % (idx + 1, p.get("competency", ""), p.get("question", ""), before, after,
                   (g or {}).get("strongest", ""), (g or {}).get("gap", ""), text)
            )
            self.request(self.panel[0]["key"], redo_summary_system(), u, self.got_redo_coach, 350)

        self.request("", grade_answer_system(), grade_answer_request(self.job, self.company, p, a, telem),
                     got_grade, 700, voiced=False)

    def got_redo_coach(self, ok: bool, text: str) -> None:
        if self.gone: return
        self.busy = ""
        msg = re.sub(r"[*_#`]+", "", text).strip() if ok and text.strip() else "Retry recorded."
        self.redo_idx = -1
        self.app.logm("interview: redo coached (%d words)" % len(msg.split()))

        def done():
            self.phase = "end"
            self.app.redraw()
        self.say(self.panel[0]["key"], msg, done)
        self.app.redraw()

    def sent(self, text: str) -> None:
        if self.phase == "welcome" and self.welcome: self.choose(text)

    def again(self) -> None:
        self.hush()
        self.stage_reset()
        self.reset()
        self.asked = True
        self.app.logm("interview: again")
        if self.panel:
            self.ahead(self.panel[0]["key"], self.spoken(0))
            self.ask(0)
        else:
            self.ask_welcome()
        self.app.redraw()

    def save(self) -> None:
        os.makedirs(os.path.dirname(self.file), exist_ok=True)
        with open(self.file, "w", encoding="utf-8") as f:
            json.dump({
                "job": self.job, "company": self.company,
                "panel": [{k: v for k, v in x.items() if k != "key"} for x in self.panel],
                "answers": self.answers, "grades": self.grades, "avg_bars": self.avg_bars,
                "feedback": self.feedback, "verdict": self.verdict,
            }, f, ensure_ascii=False, indent=1)

    # ---- the screen ----

    def name_of(self, who: str) -> str:
        if who == CHAIR: return "%s, the hiring manager" % self.welcome.get("name", "The chair")
        for x in self.panel:
            if x["key"] == who: return "%s, %s" % (x["name"], x["role"])
        return who

    def foot(self) -> str:
        if self.phase == "welcome": return "ptt" if self.welcome else ""
        if self.phase in ("answer", "redo_answer"): return "free"
        if self.phase in ("end", "answer_wait"): return "end"
        return ""

    def draw_top(self, d: Draw, top: float) -> float:
        if self.phase in ("feedback", "end") and self.grades:
            pw = (W - 16.0) / 3.0
            for idx, g in enumerate(self.grades[:3]):
                px = MARGIN + idx * (pw + 8.0)
                sc = int(g.get("bars_score", 0))
                d.round_rect(px, top, pw, 58, 12, PALE if sc < 3 else WHITE)
                d.round_frame(px, top, pw, 58, 12, 1.5, BLACK if sc >= 3 else GRAY)
                lbl = "Q%d · %s" % (idx + 1, (self.panel[idx].get("name") or "")[:9])
                d.text_box(SEMI, 8.2, px + 6, top + 6, pw - 12, 22, CENTRE, GRAY, lbl)
                if self.redo_delta and self.redo_delta[0] == idx:
                    val = "%d → %d/5" % (self.redo_delta[1], self.redo_delta[2])
                else:
                    val = "%d/5" % sc if sc else "-"
                d.text_box(BOLD, 9.8, px + 6, top + 30, pw - 12, 24, CENTRE, BLACK, val)
            return top + 70.0
        return top

    def draw_body(self, d: Draw, top: float, bottom: float) -> bool:
        if self.phase == "welcome": self.draw_welcome(d, top); return True
        if self.phase == "panel":
            d.text_wrap(BOLD, 12, MARGIN, top, W, 3, 0, LEFT, BLACK, self.job)
            d.text_wrap(SANS, 11, MARGIN, top + 80, W, 0, 0, LEFT, GRAY, self.busy or self.note)
            return True
        if self.phase in ("grading", "redo_grade") or (self.phase == "feedback" and not self.feedback and not self.speaking):
            d.text_wrap(SANS, 11, MARGIN, top + 20, W, 0, 0, LEFT, GRAY, self.busy)
            return True
        if self.phase in ("answer", "answer_wait", "redo_answer") and 0 <= self.q < len(self.panel):
            self.draw_question(d, top, bottom); return True
        return False

    def draw_welcome(self, d: Draw, y: float) -> None:
        a = self.app
        if not self.welcome:
            d.text_wrap(SANS, 11, MARGIN, y + 20, W, 0, 0, LEFT, GRAY, self.note or self.busy)
            return
        d.text_box(SEMI, 10, MARGIN, y, W, 34, LEFT, GRAY, self.name_of(CHAIR))
        y = d.text_wrap(SANS, 10.5, MARGIN, y + 40, W, 8, 0, LEFT, DARK, self.welcome["say"]) + 24
        for i, j in enumerate(self.welcome["jobs"]):
            n, lh = min(3, a.text_lines(BOLD, 12, W - 60, j)), a.line_h(BOLD, 12)
            h = 36 + n * lh
            d.round_frame(MARGIN, y, W, h, 22, 3, BLACK)
            d.text_wrap(BOLD, 12, MARGIN + 30, y + 18, W - 60, 3, 0, LEFT, BLACK, j)
            d.hot(HOT_JOB0 + i, MARGIN, y, W, h, 22)
            y += h + 18
        if self.draft: d.text_wrap(SANS, 11, MARGIN, y + 6, W, 3, 0, LEFT, DARK, "Your own: " + " ".join(self.draft))
        else: d.text_wrap(SANS, 10, MARGIN, y + 6, W, 2, 0, LEFT, GRAY, self.note or "Or hold the glyph below, say the job you're going for, then Send.")

    def draw_question(self, d: Draw, top: float, bottom: float) -> None:
        """While the answer runs: who asked, which question, and its parts, numbered, to keep in mind."""
        x = self.panel[self.q]
        tag = "Retry Q%d" % (self.q + 1) if self.phase == "redo_answer" else "Question %d of %d" % (self.q + 1, len(self.panel))
        d.text_box(SEMI, 10, MARGIN, top, W, 34, LEFT, GRAY, "%s · %s" % (tag, self.name_of(x["key"])))
        y = top + 50
        parts = x.get("parts") or [x["question"]]
        for k, p in enumerate(parts):
            if y > bottom - 60: break
            d.text_box(BOLD, 12, MARGIN, y, 50, 40, LEFT, BLACK, "%d." % (k + 1))
            y = d.text_wrap(SANS, 12, MARGIN + 50, y, W - 50, 5, 0, LEFT, BLACK, p) + 22
        if y < bottom - 80:
            d.text_wrap(SANS, 9.5, MARGIN, y + 10, W, int((bottom - y - 10) // self.app.line_h(SANS, 9.5)), 0, LEFT, GRAY, x["question"])

    def draw_end(self, d: Draw, y: float) -> None:
        if self.phase == "answer_wait":
            d.text_box(SEMI, 9.6, MARGIN, y - 58, W - 190, 44, LEFT, DARK, self.note or "Connect Bluetooth headphones to answer")
            d.button(HOT_RETRY_MIC, MARGIN, y + 6, W, 84, "Record answer now", 1)
            return
        if self.verdict:   # (on the speed pill's row, left of it)
            lbl = "move you forward" if self.verdict.startswith("forward") else "not yet"
            if self.avg_bars > 0:
                lbl += " (%.1f/5)" % self.avg_bars
            d.text_box(SEMI, 9.8, MARGIN, y - 58, W - 360 if self.redo_idx >= 0 else W - 190, 44, LEFT, GRAY, "Panel: " + lbl)
        if 0 <= self.redo_idx < len(self.panel):
            d.small_button(HOT_REDO, DW - MARGIN - 160 - 156, y - 58, 144, 44, "Redo Q%d" % (self.redo_idx + 1))
        d.button(HOT_AGAIN, MARGIN, y + 6, W, 84, "Interview again", 1)

    def tap_own(self, hot: int, e: Ev) -> None:
        if HOT_JOB0 <= hot < HOT_JOB0 + 3 and self.phase == "welcome" and self.welcome:
            self.choose(self.welcome["jobs"][hot - HOT_JOB0]); return
        if hot == HOT_RETRY_MIC and self.phase == "answer_wait":
            self.answer(self.q); return
        if hot == HOT_REDO and self.phase == "end" and 0 <= self.redo_idx < len(self.panel):
            self.start_redo(); return
        if hot == HOT_AGAIN and self.phase == "end": self.again()

    def back(self) -> None:
        self.gone = True
        self.leave()
        self.save()
        self.app.pop()
