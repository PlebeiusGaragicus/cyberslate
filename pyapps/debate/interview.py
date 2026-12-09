"""
interview.py — the Agora's Job interview: a panel of three, one multipart question each, five minutes an answer, cut
off at five; then the panel's honest feedback (2026-12-09; the shared screen: stage.py). The user: "the user should
initially say this is the job that I am trying to be hired for … If the user doesn't know, the facilitator should say
hey I have three options for jobs so click one"; "it should be a panel interview … three individuals that ask a
question that is a multi part question and that requires you to answer everything in five minutes … you are cut off
… you don't touch and hold to record but rather it is a free and open recording for five minutes. The goal is to make
this honestly as accurate as possible with panel interviews."

How it goes, on one screen:
  welcome   the panel's chair (the hiring manager) says what's coming and asks for the job; three jobs as cards (tap
            one), or hold the glyph, say your own, Send
  panel     the panel is made for that job (one request): three people (the chair, a senior peer, someone from
            people/HR or a partner team), each with one multipart question in two or three parts
  ask       each in turn introduces themselves and asks (said aloud, the sentence underlined)
  answer    the recording runs at once (Stage.free): five minutes, cut off then; "I'm done" ends it sooner. The
            question's parts stay on the screen with the minutes left. No follow-ups: the next one asks
  feedback  the chair's spoken feedback on each answer (what landed, what was missing, every part answered or not, the
            time used) and the panel's read: forward, or not yet, and why. Interview again
Voices: the Studio's kokoro voices (about a second a sentence), a different one each. The next question's audio is
asked for while you answer the one before.

Data (app.data): sessions/interview-YYYY-MM-DD-HHMMSS.json as it goes: job, company, panel, answers (words, seconds),
feedback, verdict.
"""
import json
import os
import re
import time

import slate
from slate import BLACK, BOLD, DARK, DH, DW, GRAY, LEFT, MARGIN, SANS, SEMI, Draw, Ev

import stage
from stage import W

HOT_JOB0, HOT_AGAIN = 10, 20
ANSWER_S = 300                                # five minutes an answer, cut off then
VOICES = {"woman": ["af_heart", "bf_emma", "af_bella"], "man": ["bm_lewis", "am_michael", "bm_george"]}
CHAIR = "chair"                               # who the welcome is said by, before the panel has names

RULES = ("Everything you write is said aloud by a voice, so write plain speech: whole sentences, no lists, no "
         "headings, no Markdown, no stage directions.")


def welcome_system() -> str:
    return (
        "You chair a job interview panel; you are the hiring manager. A candidate has just sat down to practise a panel "
        "interview. " + RULES + " In three or four sentences: welcome them warmly but briefly, say how this goes (three "
        "of you will each ask one question with a few parts; they have five minutes to answer each one, and at five "
        "minutes they're cut off, as in a real panel; then you'll give them honest feedback), and ask what job they're "
        "interviewing for; say that if they're not sure, they can pick one of the three on the screen. Offer three jobs "
        "that are different in kind (for example one office or tech role, one hands-on or public-facing role, one "
        "leadership role), each a short title with the kind of employer.\n\n"
        "Answer with JSON only: {\"name\": \"your first name\", \"voice\": \"woman|man\", \"say\": \"what you say aloud\", "
        "\"jobs\": [\"…\", \"…\", \"…\"]}")


def panel_system() -> str:
    return (
        "You assemble a realistic interview panel for a job and write their questions. The panel is three people: the "
        "hiring manager (who chairs), a senior peer the candidate would work alongside, and either someone from people "
        "and HR or a leader from a partner team, whichever this employer would really send. Give the employer a "
        "plausible one-line description (made up, not a real company). Each panelist asks ONE question with two or three "
        "parts, the way real panels ask: across the three, one behavioural (a time you…: situation, what you did, the "
        "result), one about the craft of this specific job (technical or role-specific, at the level the job needs), and "
        "one situational or about values and working with others (what would you do if…). The parts should need "
        "real thought and fit into a five-minute answer. Each panelist introduces themselves in one sentence (name, "
        "role, how long they've been there) before asking. " + RULES + "\n\n"
        "Answer with JSON only: {\"company\": \"one line\", \"panel\": [{\"name\": \"first name\", \"role\": \"their "
        "title\", \"voice\": \"woman|man\", \"intro\": \"one sentence, said aloud\", \"question\": \"the whole question "
        "as they'd ask it aloud, every part in it\", \"parts\": [\"part one, short\", \"part two, short\", \"…\"]}, {…}, "
        "{…}]}")


def panel_request(job: str, chair: dict) -> str:
    return ("The job: %s\nThe chair, who must be the first of the three: %s, the hiring manager (a %s)."
            % (job, chair.get("name", "Sam"), chair.get("voice", "woman")))


def feedback_system() -> str:
    return (
        "You chaired a job interview panel and now give the candidate the panel's feedback, aloud, as a good hiring "
        "manager would to someone practising: honest, specific and kind, never inflated. " + RULES + " Go through the "
        "three answers in order. For each: what landed (quote their words where it helps), what was missing, whether "
        "they answered every part of the question (name any part they skipped), whether a behavioural answer had a "
        "real situation, what they did and the result, and how they used the five minutes (rushed, rambling, cut off, "
        "about right). Then the panel's overall read: would you move them forward to the next round, or not yet, and "
        "the one or two things that would change that. Under 450 words. If an answer is empty, say plainly that the "
        "panel didn't hear an answer. End with one last line by itself: VERDICT: forward or VERDICT: not yet")


def feedback_request(job: str, company: str, panel: "list[dict]", answers: "list[dict]") -> str:
    out = ["The job: %s at %s." % (job, company), ""]
    for i, (p, a) in enumerate(zip(panel, answers)):
        out.append("Question %d, asked by %s (%s): %s" % (i + 1, p["name"], p["role"], p["question"]))
        out.append("Its parts: " + " | ".join(p.get("parts", [])))
        out.append("The candidate's answer (%d seconds of five minutes%s): %s"
                   % (a.get("seconds", 0), ", cut off at five minutes" if a.get("cut") else "",
                      a.get("text") or "(nothing was heard)"))
        out.append("")
    out.append("(Give the panel's feedback now, as the chair.)")
    return "\n".join(out)


def parse_json(text: str) -> dict:
    m = re.search(r"\{.*\}", text, re.S)
    if not m: raise ValueError("no JSON in the answer")
    return json.loads(m.group(0))


class Interview(stage.Stage):
    """A practice panel interview (see the module's words)."""
    name = "debate_interview"
    title = "Job interview"

    def __init__(self, app) -> None:
        super().__init__(app)
        self.reset()

    def reset(self) -> None:
        self.phase = "welcome"        # welcome · panel · ask · answer · hearing · feedback · end
        self.welcome: dict = {}       # {"name", "voice", "say", "jobs"}
        self.job = ""
        self.company = ""
        self.panel: "list[dict]" = []
        self.answers: "list[dict]" = []
        self.q = -1                   # the question being asked or answered
        self.started = 0.0            # when the answer's recording was started
        self.feedback = ""
        self.verdict = ""
        self.gone = False
        self.file = os.path.join(self.app.data, "sessions", time.strftime("interview-%Y-%m-%d-%H%M%S.json"))
        self.voice = {}
        self.busy = "The panel is coming in…"

    # ---- the flow ----

    def enter(self) -> None:
        if self.phase == "welcome" and not self.welcome and self.busy and not getattr(self, "asked", False):
            self.asked = True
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
                     2500, voiced=False)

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
        self.phase, self.started = "answer", time.monotonic()
        self.free(ANSWER_S, lambda text: self.answered(i, text))
        self.app.redraw()

    def answered(self, i: int, text: str) -> None:
        if self.gone: return
        secs = time.monotonic() - self.started
        try:
            info = slate.wav_info(self.wav) if not stage.HEARD and os.path.exists(self.wav) else None
            if info: secs = info[2] / float(info[0])
        except Exception: pass
        secs = min(float(ANSWER_S), secs)
        a = {"text": text, "seconds": int(round(secs)), "cut": secs >= ANSWER_S - 2}
        self.answers.append(a)
        self.app.logm("interview: answer %d (%d words, %d s%s)" % (i + 1, len(text.split()), a["seconds"], ", cut off" if a["cut"] else ""))
        self.save()
        thanks = "That's time. Thank you." if a["cut"] else "Thank you."
        if i + 1 < len(self.panel):
            self.say(self.panel[i]["key"], thanks, lambda: self.ask(i + 1))
        else:
            self.phase, self.busy = "feedback", "The panel is talking it over…"
            self.say(self.panel[i]["key"], thanks + " That's all our questions. Give us a moment.", lambda: None)
            self.request(self.panel[0]["key"], feedback_system(), feedback_request(self.job, self.company, self.panel, self.answers),
                         self.got_feedback, 1500)
        self.app.redraw()

    def got_feedback(self, ok: bool, text: str) -> None:
        if self.gone: return
        self.busy = ""
        m = re.search(r"^\W*VERDICT:\s*(.+)$", text, re.M | re.I) if ok else None
        self.verdict = " ".join(m.group(1).split()).strip(" .").lower() if m else ""
        self.feedback = re.sub(r"[*_#`]+", "", text[:m.start()] if m else text).strip() if ok else \
            "The panel couldn't give its feedback (%s)." % text[:80]
        self.app.logm("interview: feedback (%d words)%s" % (len(self.feedback.split()), ", verdict %s" % self.verdict if self.verdict else ""))
        self.save()

        def done():
            self.phase = "end"
            self.app.redraw()
        self.say(self.panel[0]["key"], self.feedback, done)
        self.app.redraw()

    def sent(self, text: str) -> None:
        if self.phase == "welcome" and self.welcome: self.choose(text)

    def again(self) -> None:
        self.hush()
        self.stage_reset()
        self.reset()
        self.asked = True
        self.app.logm("interview: again")
        self.ask_welcome()
        self.app.redraw()

    def save(self) -> None:
        os.makedirs(os.path.dirname(self.file), exist_ok=True)
        with open(self.file, "w", encoding="utf-8") as f:
            json.dump({"job": self.job, "company": self.company,
                       "panel": [{k: v for k, v in x.items() if k != "key"} for x in self.panel],
                       "answers": self.answers, "feedback": self.feedback, "verdict": self.verdict},
                      f, ensure_ascii=False, indent=1)

    # ---- the screen ----

    def name_of(self, who: str) -> str:
        if who == CHAIR: return "%s, the hiring manager" % self.welcome.get("name", "The chair")
        for x in self.panel:
            if x["key"] == who: return "%s, %s" % (x["name"], x["role"])
        return who

    def foot(self) -> str:
        if self.phase == "welcome": return "ptt" if self.welcome else ""
        if self.phase == "answer": return "free"
        if self.phase == "end": return "end"
        return ""

    def draw_body(self, d: Draw, top: float, bottom: float) -> bool:
        if self.phase == "welcome": self.draw_welcome(d, top); return True
        if self.phase == "panel":
            d.text_wrap(BOLD, 12, MARGIN, top, W, 3, 0, LEFT, BLACK, self.job)
            d.text_wrap(SANS, 11, MARGIN, top + 80, W, 0, 0, LEFT, GRAY, self.busy or self.note)
            return True
        if self.phase == "feedback" and not self.feedback and not self.speaking:
            d.text_wrap(SANS, 11, MARGIN, top + 20, W, 0, 0, LEFT, GRAY, self.busy)
            return True
        if self.phase in ("answer",) and 0 <= self.q < len(self.panel):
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
        d.text_box(SEMI, 10, MARGIN, top, W, 34, LEFT, GRAY, "Question %d of %d · %s" % (self.q + 1, len(self.panel), self.name_of(x["key"])))
        y = top + 50
        parts = x.get("parts") or [x["question"]]
        for k, p in enumerate(parts):
            if y > bottom - 60: break
            d.text_box(BOLD, 12, MARGIN, y, 50, 40, LEFT, BLACK, "%d." % (k + 1))
            y = d.text_wrap(SANS, 12, MARGIN + 50, y, W - 50, 5, 0, LEFT, BLACK, p) + 22
        if y < bottom - 80:
            d.text_wrap(SANS, 9.5, MARGIN, y + 10, W, int((bottom - y - 10) // self.app.line_h(SANS, 9.5)), 0, LEFT, GRAY, x["question"])

    def draw_end(self, d: Draw, y: float) -> None:
        if self.verdict:   # (on the speed pill's row, left of it)
            d.text_box(SEMI, 10, MARGIN, y - 58, W - 190, 44, LEFT, GRAY, "Panel: %s" % ("move you forward" if self.verdict.startswith("forward") else "not yet"))
        d.button(HOT_AGAIN, MARGIN, y + 6, W, 84, "Interview again", 1)

    def tap_own(self, hot: int, e: Ev) -> None:
        if HOT_JOB0 <= hot < HOT_JOB0 + 3 and self.phase == "welcome" and self.welcome:
            self.choose(self.welcome["jobs"][hot - HOT_JOB0]); return
        if hot == HOT_AGAIN and self.phase == "end": self.again()

    def back(self) -> None:
        self.gone = True
        self.leave()
        self.save()
        self.app.pop()
