"""
talk.py — raising your hand & live Socratic tutoring with a deterministic 4-step Scaffolding Ladder FSM.

Two ways in, one conversation:
- Ask / Quote (raised hand or unpacking a quote mid-lesson): direct warm explanation tied back to the lesson. The
  teacher has the book's own paragraphs for the part being heard (the step's `from`: booklook.py) and can look
  further into the book itself (ls, read, grep, search); its answer says where it came from (SOURCE:), and a tap
  opens the book there.
- Answer (Thinking pause): deterministic code owns the scaffolding rung (1..4) and mastery state while the local
  LLM performs scoped diagnostic grading against the step's look_for & misconceptions (never sycophantic, never
  trapped in infinite Socratic loops).

Hidden trailer lines emitted by the teacher and stripped cleanly before display or TTS:
  VERDICT: correct | partial | misconception | off_topic | predicted | explained
  MISCONCEPTION: <short phrase or none>
  LATER: <off-topic question the learner chose to save for a future lesson>
  SOURCE: <path:N of the book's line the answer rests on> | lesson | outside
"""
import os
import re
from typing import TypedDict

import agentkit
import booklook
import kit
import slate
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, PALE, SANS, SEMI, WHITE, Draw, Ev)

import visuals
import voiceover

HOT_MIC, HOT_TYPE, HOT_LESSON, HOT_PREREQ, HOT_SOURCE = 1, 2, 3, 4, 5
W = DW - 2 * MARGIN
MIC_Y, MIC_H = DH - 150, 104.0          # the talk button

LATER_RE = re.compile(r"(?:^|\n|\s)LATER:\s*(.+?)(?:\n|$)", re.I)
VERDICT_RE = re.compile(r"^\s*VERDICT:\s*([a-z_\- ]+?)\s*$", re.M | re.I)
MISC_RE = re.compile(r"^\s*MISCONCEPTION:\s*(.+?)\s*$", re.M | re.I)
SPEAK_RE = re.compile(r"^\s*SPEAK:\s*", re.M | re.I)
SOURCE_RE = re.compile(r"^\s*SOURCE:\s*(.+?)\s*$", re.M | re.I)
META_LINE_RE = re.compile(r"^\s*(?:VERDICT|MISCONCEPTION|LATER|SOURCE)\s*:.*$", re.M | re.I)
INLINE_LATER_RE = re.compile(r"(?:\bSo,?\s*)?\bLATER:\s*[^\n]+", re.I)
# Hide incomplete tag prefixes while tokens are actively streaming
STREAM_TAG_RE = re.compile(
    r"(?:\n|^)\s*(?:V(?:E(?:R(?:D(?:I(?:C(?:T)?)?)?)?)?)?|M(?:I(?:S(?:C(?:O(?:N(?:C(?:E(?:P(?:T(?:I(?:O(?:N)?)?)?)?)?)?)?)?)?)?)?)?|S(?:P(?:E(?:A(?:K)?)?)?)?|S(?:O(?:U(?:R(?:C(?:E)?)?)?)?)?|L(?:A(?:T(?:E(?:R)?)?)?)?)\s*:?[^\n]*$",
    re.I,
)

VALID_VERDICTS = ("correct", "partial", "misconception", "off_topic", "predicted", "explained", "discussed")


class TutorOutcome(TypedDict, total=False):
    verdict: str         # correct | partial | misconception | off_topic | predicted | explained | discussed
    attempts: int        # learner attempts on this pause
    rung: int            # current scaffolding rung (1..4)
    resolved: bool       # True when ready to advance (correct / predicted / Rung-4 escape hatch)
    fragile: bool        # True when resolved via Rung-4 direct explanation (schedule FSRS re-check!)
    misconception: str   # diagnosed misconception phrase ("" if none)


LADDER_RULES = {
    1: (
        "SCAFFOLDING STEP 1 OF 4 (Metacognitive Nudge):\n"
        "- If the student genuinely nails the core mechanism in their own words: confirm plainly (\"Yes, you've got it\"), "
        "name specifically what they got right, and invite them back to the lesson. Emit VERDICT: correct.\n"
        "- If they have PART of it: name ONLY what they genuinely got right (zero fake praise), name what's missing, and "
        "ask ONE crisp question nudging them toward the missing piece. Do NOT give away the full answer. Emit VERDICT: partial.\n"
        "- If they hold a misconception, repeat buzzwords without mechanism, or beg for the answer: NEVER praise it (do NOT "
        "say 'great point', 'good thinking', or 'you're close' when the core mechanism is wrong). Kindly name the exact snag "
        "and ask ONE short diagnostic question to surface the flaw. Do NOT give the answer yet. Emit VERDICT: misconception "
        "(or VERDICT: partial if they simply said 'I don't know' / asked for the answer).\n"
        "- If they talk about something completely off-topic (e.g. a sandwich, their car): redirect warmly without grading "
        "it right, offer to save it for later, and invite a quick try at the question. Emit VERDICT: off_topic."
    ),
    2: (
        "SCAFFOLDING STEP 2 OF 4 (Point to Exact Passage / Scene):\n"
        "- If they nailed it now: confirm plainly (\"Yes, you've got it\") and name why. Emit VERDICT: correct.\n"
        "- If still partial or holding a misconception: point them directly to the specific scene, line, or quotation in the "
        "lesson above that holds the key, and narrow the question to one small, concrete piece. Do NOT hand over the full "
        "answer yet. Emit VERDICT: partial or VERDICT: misconception.\n"
        "- If completely off-topic: redirect warmly and emit VERDICT: off_topic."
    ),
    3: (
        "SCAFFOLDING STEP 3 OF 4 (Partial Worked Analogy):\n"
        "- If they nailed it now: confirm plainly (\"Yes, you've got it\") and name why. Emit VERDICT: correct.\n"
        "- If still partial or stuck: give a short, concrete, HALF-FINISHED analogy or worked example that makes the "
        "mechanism obvious, and ask them to finish just the final step. Emit VERDICT: partial or VERDICT: misconception.\n"
        "- If completely off-topic: redirect warmly and emit VERDICT: off_topic."
    ),
    4: (
        "SCAFFOLDING STEP 4 OF 4 (Direct Explanation Escape Hatch — NO INFINITE LOOP):\n"
        "- If they nailed it now: confirm plainly (\"Yes, you've got it\") and name why. Emit VERDICT: correct.\n"
        "- If they are STILL stuck or wrong: STOP quizzing. Give a warm, concise direct explanation (3 to 5 spoken "
        "sentences, strictly under 115 words) grounded in the lesson, state the key takeaway in one plain sentence, "
        "and tell them we'll revisit it in a short review later so it sticks. Emit VERDICT: explained.\n"
        "- If completely off-topic: redirect warmly and emit VERDICT: off_topic."
    ),
}

FEW_SHOTS = (
    "\nCALIBRATION EXAMPLES (always diagnose FIRST, then write SPEAK: — never flatter wrong answers):\n"
    "1) Misconception on Step 1 — Student: \"An infinite game is just a really long finite game.\"\n"
    "   BAD (sycophantic): \"Great intuition! You're really close, infinite games do last much longer.\"\n"
    "   GOOD:\n"
    "   VERDICT: misconception\n"
    "   MISCONCEPTION: treating infinite games as longer finite games\n"
    "   SPEAK: That is the most common mix-up, because the word infinite sounds like forever. Think back to Carse's "
    "opening line: if a chess tournament added ten extra rounds, would that change what the players are trying to do?\n"
    "2) Answer-beggar on Step 1 — Student: \"I don't know, just tell me the answer.\"\n"
    "   GOOD:\n"
    "   VERDICT: partial\n"
    "   MISCONCEPTION: none\n"
    "   SPEAK: I won't spoil it just yet, because you can spot this straight from Carse's sentence. Between playing "
    "to declare a winner and playing to keep the play alive, which one needs fixed boundaries to finish?\n"
    "3) Off-topic tangent — Student: \"How do I make a great peanut butter sandwich?\"\n"
    "   GOOD:\n"
    "   VERDICT: off_topic\n"
    "   MISCONCEPTION: none\n"
    "   SPEAK: That is a great question for the kitchen, not this lesson! Want me to save it for another day, or take "
    "a quick swing at our question first?\n"
    "4) Casual but genuinely correct answer — Student: \"League ball is about ending with a winner; pickup is about keeping everyone playing.\"\n"
    "   GOOD:\n"
    "   VERDICT: correct\n"
    "   MISCONCEPTION: none\n"
    "   SPEAK: Yes, you've got it. You went straight to the purpose of the game—producing a winner versus keeping play "
    "alive. You're ready to jump back into the lesson.\n"
)


class TutorFSM:
    """Deterministic Python state machine for the 4-step Scaffolding Escalation Ladder."""

    def __init__(self, mode: str, kind: str = "") -> None:
        self.mode = mode
        self.kind = kind
        self.rung = 1
        self.attempts = 0
        self.verdict = ""
        self.misconception = ""
        self.resolved = False
        self.fragile = False

    def is_graded(self) -> bool:
        return self.mode == "answer" and self.kind != "predict"

    def apply(self, verdict: str, misconception: str = "") -> TutorOutcome:
        v = (verdict or "").strip().lower()
        if v not in VALID_VERDICTS:
            v = "predicted" if (self.mode == "answer" and self.kind == "predict") else ("discussed" if self.mode != "answer" else "partial")
        m = "" if (not misconception or misconception.strip().lower() in ("none", "n/a", "null", "-")) else misconception.strip()[:160]

        if self.mode != "answer":
            self.verdict = v
            return {"verdict": v, "attempts": self.attempts, "rung": self.rung,
                    "resolved": False, "fragile": False, "misconception": ""}

        if self.kind == "predict":
            if v == "off_topic":
                self.verdict = "off_topic"
                return {"verdict": "off_topic", "attempts": self.attempts, "rung": 1,
                        "resolved": False, "fragile": False, "misconception": ""}
            self.attempts += 1
            self.verdict = "predicted"
            self.resolved = True
            return {"verdict": "predicted", "attempts": self.attempts, "rung": 1,
                    "resolved": True, "fragile": False, "misconception": ""}

        # Post-instruction check / apply pause
        if v == "off_topic":
            # Never burn a scaffolding rung or resolve mastery on a peanut-butter-sandwich tangent
            self.verdict = "off_topic"
            return {"verdict": "off_topic", "attempts": self.attempts, "rung": self.rung,
                    "resolved": False, "fragile": False, "misconception": ""}

        self.attempts += 1
        if m:
            self.misconception = m
        if v == "correct":
            self.verdict = "correct"
            self.resolved = True
            self.fragile = False
            return {"verdict": "correct", "attempts": self.attempts, "rung": self.rung,
                    "resolved": True, "fragile": False, "misconception": self.misconception}

        if self.rung >= 4 or v == "explained":
            self.verdict = "explained"
            self.resolved = True
            self.fragile = True
            return {"verdict": "explained", "attempts": self.attempts, "rung": 4,
                    "resolved": True, "fragile": True, "misconception": self.misconception}

        self.verdict = "misconception" if v == "misconception" else "partial"
        self.rung = min(4, self.rung + 1)
        self.resolved = False
        return {"verdict": self.verdict, "attempts": self.attempts, "rung": self.rung,
                "resolved": False, "fragile": False, "misconception": self.misconception}

    def badge(self) -> str:
        """Short e-ink diagnostic status pill shown on the Talk screen."""
        if self.mode != "answer" or not self.verdict:
            return ""
        if self.verdict == "correct":
            return "Got it · tap Continue when ready"
        if self.verdict == "predicted":
            return "Guess noted · return to hear the author's take"
        if self.verdict == "explained":
            return "Explained · scheduled for quick review"
        if self.verdict == "off_topic":
            return "Off-topic · try the pause question when ready"
        if self.rung == 4:
            return "One last try (step 4 of 4) · or I'll explain it clearly"
        return "Try again · hint %d of 4" % self.rung


def lesson_text(art: dict) -> str:
    """The artifact as the teacher reads it: each part's id and title, then what is said and quoted, in order."""
    out = []
    for p in art["parts"]:
        out.append("[%s] %s" % (p["id"], p["title"]))
        for s in p["flow"]:
            if s.get("say"): out.append(s["say"])
            if isinstance(s.get("worked_example"), dict):
                out.append("WORKED EXAMPLE:\n" + visuals.worked_example_summary(s["worked_example"]))
            if s.get("quote"): out.append('QUOTED (%s): "%s"' % (s.get("cite", ""), s["quote"]))
            if s.get("plain"): out.append(s["plain"])
            if s.get("think"): out.append("(Thinking pause: %s)" % s["think"])
    return "\n".join(out)


def source_of(text: str) -> str:
    """What the teacher's answer says it rests on (its SOURCE: line): a book line "path:N", "lesson", "outside", or ""."""
    m = SOURCE_RE.findall(text or "")
    return m[-1].strip().strip("<>") if m else ""


BOOK_RULES = """
THE BOOK
- You can look in the book itself with your tools: grep for a name or an exact phrase, search for a theme, read around
  a line. Its lines are cited as path:N. Look before you answer whenever the question is about something the lesson
  passed over or left out, or you are not sure. A question the lesson or the paragraphs above already answer needs no
  looking.
- Say which of three things an answer is. What the book reports: state it. What the author argues: say it is the
  author's ("Restall argues"). Outside the book: if the book does not answer the question, say so first ("The book
  doesn't say"), then you may answer from general knowledge, and say that is what it is.
- Quote only words that are in the lesson above or in book lines you have read.
- For a question about what the book says you may take up to 160 words.
- After what you say, add one last line that is not spoken:
  SOURCE: <the path:N of the one book line your answer most rests on> | lesson (it is in the lesson) | outside"""

NO_BOOK_RULES = """
THE BOOK
- The book itself is not on this slate, so you cannot look anything up. If the lesson above does not answer the
  question, say that, and say the lesson left it out; you may then answer from general knowledge, and say that is what
  it is.
- Quote the source only with words that are in the lesson above."""


def heard_steps(art: dict, i: int) -> "list[dict]":
    """The steps on screen with step I: itself, and the plain narration that follows it in its part (the player shows
    and says such a run as one block, so a hand raised during it may be about any of it)."""
    st = art["steps"]
    plain = lambda s: bool(s.get("say")) and not any(s.get(k) for k in ("quote", "points", "cast", "worked_example", "scene", "scene_frame"))
    out = [st[i]]
    if plain(st[i]):
        j = i
        while j + 1 < len(st) and st[j + 1]["part"] == st[i]["part"] and plain(st[j + 1]):
            j += 1
            out.append(st[j])
    return out


def system_prompt(art: dict, step: dict, mode: str = "ask", rung: int = 1, source: str = "", book: "bool | None" = None) -> str:
    """The teacher's instructions. SOURCE: the book's own paragraphs for the part being heard (booklook's render).
    BOOK: True when the teacher has the book's tools, False when the book isn't on the slate, None for a teacher who
    only has the lesson (grading a pause)."""
    src = "; ".join("%s, %s (%s)" % (v.get("by", ""), v.get("title", ""), v.get("where", "")) for v in art.get("sources", {}).values())
    here = step.get("say") or step.get("quote") or ""
    if step in art.get("steps", []) and step.get("say"):
        here = " ".join(s["say"] for s in heard_steps(art, art["steps"].index(step)))
    r = max(1, min(4, int(rung)))
    pause = ""
    trailer = ""
    if mode == "quote" and step.get("quote"):
        pause = (
            '\nThe student is unpacking a quotation from the text to make sure it clicks before moving on: "%s"'
            '\nThey may be trying to put it in their own words, asking for a clearer explanation, or asking follow-up questions. '
            'Confirm specifically what they got right, clarify anything fuzzy in plain everyday words with a fresh concrete example '
            'if helpful, and invite any follow-up question. Do not turn this into a quiz.\n'
            % step["quote"]
        )
    elif step.get("think") and mode != "quote":
        kind = step.get("kind", "")
        mis = "; ".join(step.get("misconceptions") or art.get("misconceptions") or [])
        hint = step.get("hint") or ""
        if kind == "predict":
            pause = (
                '\nThe lesson is stopped at a PRE-INSTRUCTION PREDICTION pause (before the concept is taught).\n'
                'Question: "%s"\n'
                'What to notice in a guess: %s\n'
                'RULES FOR PREDICTION:\n'
                '- Wrong guesses are expected and valuable (productive failure). NEVER tell the student they are wrong and '
                'NEVER spoil the lesson\'s upcoming explanation yet.\n'
                '- Name what is sharp or interesting in their intuition, and invite them back to the lesson to compare with '
                'the author\'s answer.\n'
                '- ONLY if they talk about something totally unrelated to the lesson (e.g. a recipe, peanut butter sandwich, '
                'their car): redirect warmly without grading it, offer to save it for later, and emit VERDICT: off_topic.\n'
                % (step["think"], step.get("look_for", "(welcome any genuine intuition)"))
            )
            trailer = (
                "\nOUTPUT FORMAT (strict — diagnose FIRST, then speak):\n"
                "VERDICT: predicted  (or off_topic for a completely unrelated tangent)\n"
                "SPEAK: <2 to 4 warm spoken sentences directly to the student, under 95 words, plain words, no markdown>\n"
                "(Never write LATER: inside SPEAK; only if the student already said yes to saving an off-topic topic, add a final line: LATER: <topic>)\n"
            )
        else:
            kind_hdr = (
                "FADED WORKED-EXAMPLE COMPLETION: the student has seen the opening steps of a worked example and must "
                "complete the missing final step + explain why it holds."
                if kind == "faded" else
                "PERSONAL APPLICATION pause: their own everyday example is up to them, but judge honestly whether they "
                "applied the concept's real mechanism and boundaries accurately."
                if kind == "apply" else
                "DIAGNOSTIC MASTERY CHECK on material ALREADY taught in the lesson above."
            )
            we_ctx = ""
            if isinstance(step.get("worked_example"), dict):
                we = step["worked_example"]
                we_ctx = "Worked example steps:\n%s\n" % visuals.worked_example_summary(we, we.get("faded_from"))
            pause = (
                '\nThe lesson is stopped at a %s\n'
                '%s'
                'Question: "%s"\n'
                'What a genuinely correct answer must capture: %s\n'
                '%s%s\n%s\n%s'
                % (
                    kind_hdr,
                    we_ctx,
                    step["think"],
                    step.get("look_for", "(use the lesson)"),
                    ("Common misconceptions to watch for: %s\n" % mis) if mis else "",
                    ("Lesson hint (useful on Steps 1–2 without giving the full answer): %s\n" % hint) if hint else "",
                    LADDER_RULES[r],
                    FEW_SHOTS,
                )
            )
            trailer = (
                "\nOUTPUT FORMAT (strict — diagnose FIRST, then ALWAYS write SPEAK:):\n"
                "VERDICT: <exactly one of: correct | partial | misconception | off_topic | explained>\n"
                "MISCONCEPTION: <short phrase naming the specific misconception, or none>\n"
                "SPEAK: <2 to 4 warm spoken sentences directly to the student, under 95 words (under 115 on Step 4), plain words, no markdown>\n"
                "(Never write LATER: inside SPEAK; only if the student already said yes to saving an off-topic topic, add a final line: LATER: <topic>)\n"
            )
    if book is None:
        book_rules = "\n- Quote the source only with words that are in the lesson above."
    else:
        book_rules = BOOK_RULES if book else NO_BOOK_RULES
    over = next((s["over"] for s in heard_steps(art, art["steps"].index(step)) if isinstance(s.get("over"), dict)), None) if step in art.get("steps", []) else None
    passed = ("\nThe lesson passed over a stretch of the book here in a sentence (%s, about %d words): its opening is among the "
              "paragraphs below." % (over.get("title", ""), int(over.get("words") or 0))) if over else ""
    book_src = ("\nTHE BOOK'S OWN WORDS for what the student just heard (path:N: paragraph):%s\n<source>\n%s\n</source>\n"
                % (passed, source)) if source else ""
    return """You are the teacher of a short spoken lesson on an e-reader, talking with one student who has raised their hand.

THE LESSON: "%s" (%s)
Its sources: %s
%s

WHERE THE STUDENT IS: part "%s". What they just heard: "%s"
%s%s
HOW YOU TALK
- Everything you write (before the hidden metadata footer) is spoken aloud in a warm human voice. Speak in whole thoughts
  (think of Grant Sanderson): plain words, warm, honest, never clipped or list-like. No Markdown, no bullet points, no
  numbered lists, no headings, no emoji, no scores or grades.
- Keep it concise: two to five spoken sentences (under 95 words), unless the student explicitly asks you to go deeper.
- Ground what you say in the lesson and its sources. If you aren't sure of a fact or quotation, say so and say where
  to check.
- A question about the lesson, a word in it, an example from their own life, or a related idea: answer it clearly, then
  tie it back to what they just heard.
- A question far from the lesson (a recipe, their car, a sandwich): be kind, say it's a good question for another day,
  and offer to save it as a lesson for later. Never say the word "LATER:" aloud in your reply; only if they say yes,
  put a separate final line: LATER: <their question>%s%s""" % (
        art["title"], art.get("question", ""), src, lesson_text(art), step["part_title"], here, book_src, pause,
        book_rules, trailer)


def clean(text: str, streaming: bool = False) -> str:
    """The teacher's spoken/displayed words: hidden metadata lines (VERDICT/MISCONCEPTION/SPEAK/LATER) and Markdown stripped."""
    t = text or ""
    m = SPEAK_RE.search(t)
    if m:
        t = t[m.end():]
    t = META_LINE_RE.sub("", t)
    t = INLINE_LATER_RE.sub("", t)
    if streaming:
        t = STREAM_TAG_RE.sub("", t)
    t = re.sub(r"[*_#`>]+", "", t)
    return re.sub(r"\n{3,}", "\n\n", t).strip()


def parse_reply(text: str, mode: str, kind: str = "", rung: int = 1) -> "tuple[str, str, str, str]":
    """Parse raw LLM output into (spoken_text, verdict, misconception, later_topic)."""
    raw = text or ""
    later_m = LATER_RE.findall(raw)
    later = later_m[-1].strip() if later_m else ""
    misc_m = MISC_RE.findall(raw)
    misc = misc_m[-1].strip() if misc_m else ""
    if misc.lower() in ("none", "n/a", "null", "-"):
        misc = ""

    vm = VERDICT_RE.findall(raw)
    verdict = ""
    if vm:
        tok = vm[-1].strip().lower().replace("-", "_").replace(" ", "_")
        for cand in VALID_VERDICTS:
            if tok == cand or tok.startswith(cand):
                verdict = cand
                break

    spoken = clean(raw, streaming=False)

    # Conservative deterministic fallback if a modest local model omits the VERDICT: footer
    if not verdict:
        if mode != "answer":
            verdict = "discussed"
        elif kind == "predict":
            verdict = "predicted"
        elif rung >= 4:
            verdict = "explained"
        else:
            low = spoken.lower()
            if ("you've got it" in low or "you nailed" in low or "spot on" in low) and not spoken.rstrip().endswith("?"):
                verdict = "correct"
            elif "save it for later" in low or "another day" in low:
                verdict = "off_topic"
            else:
                verdict = "partial"

    return spoken, verdict, misc, later


def sentences(text: str) -> "list[str]":
    """TEXT in sentences to be said one at a time (short ones joined to the next)."""
    parts = [p.strip() for p in re.split(r"(?<=[.!?…])\s+", " ".join(text.split())) if p.strip()]
    out = []
    for p in parts:
        if out and len(out[-1]) < 40: out[-1] += " " + p
        else: out.append(p)
    return out


class Talk(kit.KitScreen):
    """The conversation, over the lesson. MODE "ask" (raised hand), "quote" (unpack quote), or "answer" (pause check)."""
    name = "academy_talk"
    moves = True   # (the finger's down and up: push to talk)

    def __init__(self, app, art: dict, i: int, mode: str, initial_question: str = "", on_answered=None,
                 on_turn=None, prereq_art: "dict | None" = None, on_detour=None):
        super().__init__(app)
        self.art, self.i, self.mode = art, i, mode
        self.initial_question = " ".join((initial_question or "").split())
        self.on_answered = on_answered
        self.on_turn = on_turn
        self.prereq_art = prereq_art
        self.on_detour = on_detour
        self.step = art["steps"][i]
        self.fsm = TutorFSM(mode, self.step.get("kind", ""))
        os.makedirs(os.path.join(app.data, "talks"), exist_ok=True)
        self.conv = agentkit.Conversation(os.path.join(app.data, "talks", "%s-%d.jsonl" % (art["id"], i)))
        vid = app.active_voice() if hasattr(app, "active_voice") else app.settings.voice_id()
        self.vo = voiceover.VoiceOver(app, vid or voiceover.VOICE)
        self.state = "idle"      # idle · starting (the mic opening) · listening · hearing (transcribing) · thinking · speaking
        self.note = ""           # a line under the button (why something didn't work)
        self.reply = ""          # the teacher's answer as it streams
        self.typing = False
        self.turn = None
        self.gen = 0
        self.wav = os.path.join(app.data, "talks", "said.wav")
        self.redraw_due = False
        # The book, for a raised hand (a pause's answer is graded from the lesson alone, with no tools)
        self.waiting = ""        # a question asked while the book was still being opened
        self.looked = False      # this turn: "Let me look" was said
        self.source = ""         # the paragraph (a compiler id) the last answer rests on, or "outside"
        self.book: "booklook.BookText | None" = None
        if mode != "answer": self.book = booklook.book_of(app, art, self.book_ready)

    def enter(self) -> None:
        if self.initial_question:
            q, self.initial_question = self.initial_question, ""
            self.ask(q)

    def book_ready(self) -> None:
        """The book has been read (on its own thread): a question that waited for it is asked now."""
        b = self.book
        if b is not None and b.err: self.app.logm("talk: the book can't be read: %s" % b.err)   # (the teacher goes on without it)
        if self.waiting:
            q, self.waiting = self.waiting, ""
            self.app.after(0, lambda: self.ask(q))

    def has_book(self) -> bool:
        return self.book is not None and self.book.ready and not self.book.err

    def prompt(self) -> str:
        if self.mode == "answer":
            return system_prompt(self.art, self.step, self.mode, rung=self.fsm.rung)
        if not self.has_book():   # (only a lesson that records its paragraphs says the book is missing)
            return system_prompt(self.art, self.step, self.mode, book=False if (self.art.get("made") or {}).get("pipeline") == "lesson-v1" else None)
        assert self.book is not None
        pids: "list[str]" = []
        for s in heard_steps(self.art, self.i):
            pids += [p for p in self.book.step_pids(s) if p not in pids]
        return system_prompt(self.art, self.step, self.mode, source=self.book.render(pids), book=True)

    # ---- what's on the screen ----

    def messages(self) -> "list[tuple[str, str]]":
        """(who, text) of the conversation, as shown: the student's as typed or said, the teacher's cleaned."""
        out = []
        for k, m in enumerate(self.conv.messages):
            if m["role"] == "user": out.append(("you", self.conv.shown(k)))
            elif m["role"] == "assistant": out.append(("teacher", clean(self.conv.shown(k))))
        if self.state == "thinking" and self.reply: out.append(("teacher", clean(self.reply, streaming=True)))
        return out

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        hdr_btn = "Continue ›" if self.fsm.resolved else "Back to lesson"
        d.header("Teacher", hdr_btn, HOT_LESSON)
        y = HEADER_H + 20
        if self.step.get("think") and self.mode == "answer":
            k = self.step.get("kind")
            lbl = "Guess first" if k == "predict" else ("Complete the step" if k == "faded" else "Your turn")
            d.text_box(SEMI, 9.5, MARGIN, y, W, 28, LEFT, GRAY, lbl)
            y = d.text_wrap(BOLD, 10.5, MARGIN, y + 28, W, 4, 0, LEFT, BLACK, self.step["think"]) + 10
            badge = self.fsm.badge()
            if badge:
                is_done = self.fsm.resolved and not self.fsm.fragile
                d.round_rect(MARGIN, y, W, 38, 12, BLACK if is_done else PALE)
                if not is_done: d.round_frame(MARGIN, y, W, 38, 12, 1.5, GRAY)
                d.text_box(SEMI, 8.8, MARGIN + 14, y, W - 28, 38, LEFT, WHITE if is_done else DARK, badge)
                y += 46
            if (self.prereq_art and self.on_detour
                    and (self.fsm.verdict in ("misconception", "explained") or self.fsm.rung >= 2)):
                ptit = str(self.prereq_art.get("title") or "earlier lesson")
                plbl = "Review prerequisite: %s ›" % (ptit[:42] + ("…" if len(ptit) > 42 else ""))
                d.round_rect(MARGIN, y, W, 42, 14, WHITE)
                d.round_frame(MARGIN, y, W, 42, 14, 2, BLACK)
                d.text_box(SEMI, 8.8, MARGIN + 14, y, W - 28, 42, LEFT, BLACK, plbl)
                d.hot_shape(HOT_PREREQ, MARGIN - 4, y - 4, W + 8, 50, MARGIN, y, W, 42, 14)
                y += 50
            elif not badge:
                y += 4
        elif self.step.get("quote") and self.mode == "quote":
            d.text_box(SEMI, 9.5, MARGIN, y, W, 28, LEFT, GRAY, "Unpacking the quote")
            y = d.text_wrap(SANS, 10, MARGIN, y + 30, W, 3, 0, LEFT, DARK, "“%s”" % self.step["quote"]) + 16
        else:
            about = self.step.get("say") or self.step.get("quote") or self.step.get("think") or ""
            d.text_box(SEMI, 9.5, MARGIN, y, W, 28, LEFT, GRAY, "About: %s" % self.step["part_title"])
            y = d.text_wrap(SANS, 10, MARGIN, y + 30, W, 2, 0, LEFT, GRAY, about) + 16
        d.hline(MARGIN, DW - MARGIN, y, 1.5, LIGHT)
        top = y + 16
        bottom = (slate.KB_TOP - 150) if self.typing else (MIC_Y - 50)
        self.draw_messages(d, top, bottom)
        if self.typing:
            ey = slate.KB_TOP - 130
            d.round_frame(MARGIN - 10, ey - 10, W + 20, 104, 14, 2.5, BLACK)
            with d.when("empty"): d.text(SANS, 11, MARGIN, ey + 24, LIGHT, "Type, then Enter")
            d.editor("academy-talk", MARGIN, W, 11, ey, ey + 84, ey + 84, kb=True, single=1)
            return
        self.draw_mic(d)

    def draw_messages(self, d: Draw, top: float, bottom: float) -> None:
        """The newest messages that fit, bottom up: the student's grey and indented, the teacher's black."""
        a = self.app
        ms = self.messages()
        if not ms:
            if self.mode == "answer":
                hint = "Say your answer, in your own words. The teacher will tell you what you've got."
            elif self.mode == "quote":
                hint = "Say what the quote means in your own words, or ask anything that feels unclear."
            else:
                hint = "Ask anything about what you just heard: a word, an example, a doubt."
            d.text_wrap(SANS, 11, MARGIN, top + 20, W, 0, 0, LEFT, GRAY, hint)
            return
        y = bottom
        rows = []
        for who, t in reversed(ms):
            x, w, f, pt, g = (MARGIN + 60, W - 60, SANS, 10.5, DARK) if who == "you" else (MARGIN, W, SANS, 11.5, BLACK)
            lh = a.line_h(f, pt)
            n = a.text_lines(f, pt, w, t)
            h = n * lh
            if y - h < top:   # (the oldest that fits: its last lines)
                k = int((y - top) // lh)
                if k > 0: rows.append((x, y - k * lh, w, f, pt, g, t, k, n))
                break
            y -= h
            rows.append((x, y, w, f, pt, g, t, 0, n))
            y -= 22
        for x, yy, w, f, pt, g, t, k, n in rows:
            if k:   # (only its end shows: drawn whole, clipped to the top)
                with d.clip(0, yy, DW, k * a.line_h(f, pt)):
                    d.text_wrap(f, pt, x, yy - (n - k) * a.line_h(f, pt), w, 0, 0, LEFT, g, t)
            else: d.text_wrap(f, pt, x, yy, w, 0, 0, LEFT, g, t)

    def draw_mic(self, d: Draw) -> None:
        ptt = self.app.settings.push_to_talk
        status = self.note or {
            "idle": "Hold the glyph to talk" if ptt else "Tap the glyph to talk",
            "starting": "Wait for the beep…",
            "listening": "Listening… let go to send" if ptt else "Listening… tap to send",
            "hearing": "Hearing you…",
            "thinking": "Looking in the book…" if self.looked else ("Opening the book…" if self.waiting else "Thinking…"),
            "speaking": "Speaking… hold glyph to cut in",
        }[self.state]
        sw = 0.0
        if self.source and self.state in ("idle", "speaking"):   # (where the last answer came from: a tap opens the book there)
            if self.source == "outside":
                lbl = "Outside the book"
                sw = self.app.text_w(SEMI, 8.8, lbl) + 26.0
                d.round_frame(DW - MARGIN - sw, MIC_Y - 44, sw, 38, 19, 1.5, GRAY)
                d.text_box(SEMI, 8.8, DW - MARGIN - sw, MIC_Y - 44, sw, 38, CENTRE, DARK, lbl)
            elif self.book is not None:
                ch = self.book.chapter_title(self.source).split(":", 1)[0]
                lbl = "%s · in the book ›" % (ch[:22] or "Open")
                sw = self.app.text_w(SEMI, 8.8, lbl) + 28.0
                sx = DW - MARGIN - sw
                d.round_frame(sx, MIC_Y - 44, sw, 38, 19, 2, BLACK)
                d.text_box(SEMI, 8.8, sx, MIC_Y - 44, sw, 38, CENTRE, BLACK, lbl)
                d.hot_shape(HOT_SOURCE, sx - 6, MIC_Y - 52, sw + 12, 54, sx, MIC_Y - 44, sw, 38, 19)
        d.text_box(SEMI, 9.5, MARGIN, MIC_Y - 40, W - sw - (12 if sw else 0), 32, LEFT, DARK, status)
        h = 108.0
        y = DH - 22 - h
        on = self.state in ("starting", "listening")
        cols = min(50, max(8, int((W - 24) / 12)))
        gw = cols * 12 + 24
        x = (DW - gw) / 2.0
        d.round_frame(x, y, gw, h, 24, 7 if on else 3, BLACK)
        d.vglyph(x + 12, y + 12, 3, cols)
        if not ptt:
            d.hot(HOT_MIC, x, y, gw, h, 24)

    # ---- taps and the finger ----

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_LESSON: self.back(); return
        if hot == HOT_PREREQ and self.prereq_art and self.on_detour:
            p, fn = self.prereq_art, self.on_detour
            self.back()
            try: fn(p)
            except Exception: pass
            return
        if hot == HOT_SOURCE and self.book is not None and self.source:
            made = self.art.get("made") or {}
            self.hush()
            self.app.logm("talk: open the book at %s" % self.source)
            self.app.open_book(file=str(made.get("from") or ""), title=self.book.title,
                               quote=" ".join(self.book.text(self.source).split())[:160], chapter=self.book.chapter_title(self.source))
            self.app.redraw(); return
        if hot == HOT_TYPE: self.hush(); self.typing = True; self.app.redraw(); return
        if hot == HOT_MIC and not self.app.settings.push_to_talk:
            if self.state in ("idle", "speaking"): self.listen()
            elif self.state == "listening": self.app.record_stop()

    def on_mic(self, e: Ev) -> bool:
        x, y = getattr(e, "x0", e.x), getattr(e, "y0", e.y)
        return MARGIN <= x <= DW - MARGIN and DH - 130 <= y <= DH - 22

    def other(self, e: Ev) -> None:
        if e.type == "enter":
            t = " ".join((e.text or "").split())
            self.typing = False
            self.app.keyboard(False)
            if t: self.ask(t)
            else: self.app.redraw()
            return
        if e.type == "kb":
            if not getattr(e, "kb", True) and self.typing: self.typing = False
            self.app.redraw(); return
        if not self.app.settings.push_to_talk or self.typing: return
        if e.type == "down" and self.on_mic(e) and self.state in ("idle", "speaking"): self.listen()
        elif e.type == "up" and self.state in ("starting", "listening"): self.app.record_stop()

    # ---- listening ----

    def listen(self) -> None:
        self.hush()
        m = self.app.mic()
        if m < 2:
            self.note = "Connect your headset to talk" if m == 1 else "No microphone connected"
            self.app.redraw(); return
        self.note, self.state = "", "starting"
        g = self.gen

        def on(what, v):
            if g != self.gen: return
            if what == "rec": self.state = "listening"; self.app.redraw()
            elif what == "done":
                if float(v or 0) < 0.6: self.state, self.note = "idle", "That was too short: hold while you talk"; self.app.redraw(); return
                self.state = "hearing"; self.app.redraw()
                self.app.transcribe(self.wav, lambda ok, text, *r: self.heard(g, ok, text))
            elif what == "err": self.state, self.note = "idle", str(v); self.app.redraw()
        self.app.record(self.wav, on, max_s=180, wave=True)
        self.app.redraw()

    def heard(self, g: int, ok: bool, text: str) -> None:
        if g != self.gen: return
        t = " ".join((text or "").split())
        if not ok or not t:
            self.state, self.note = "idle", (text if not ok else "I didn't catch that. Try again?")
            self.app.redraw(); return
        self.ask(t)

    # ---- the teacher ----

    def ask(self, text: str) -> None:
        self.hush()
        if self.book is not None and not self.book.ready:   # (the book is still being read: book_ready asks)
            self.waiting, self.state, self.note = text, "thinking", ""
            self.app.redraw(); return
        self.looked, self.source = False, ""
        first = not any(m["role"] == "user" for m in self.conv.messages)
        if first and self.mode == "answer":
            sent = '(My answer to the Thinking pause\'s question: "%s")\n%s' % (self.step.get("think", ""), text)
        elif first and self.mode == "quote":
            sent = '(About this quote from the book: "%s")\n%s' % (self.step.get("quote", ""), text)
        else:
            sent = text
        self.conv.user(text, sent=sent)
        self.state, self.reply, self.note = "thinking", "", ""
        self.app.logm("talk at step %d (%s, rung %d): %d words asked" % (self.i, self.mode, self.fsm.rung, len(text.split())))
        g = self.gen

        def on(what, v):
            if g != self.gen: return
            if what == "text":
                self.reply += v
                self.soon()
            elif what == "tool":          # (it is looking in the book: said once, and what it said before is dropped)
                self.reply = ""
                self.app.logm("talk: %s %s" % (v.get("name"), str(v.get("input"))[:120]))
                if not self.looked:
                    self.looked = True
                    self.say_aside(g, "Let me look.")
                    self.app.redraw()
            elif what == "done": self.answered(g)
            elif what == "err": self.state, self.note = "idle", "The teacher didn't answer: %s" % v; self.app.redraw()
        tools = self.book.tools() if (self.mode != "answer" and self.has_book() and self.book is not None) else None
        self.turn = agentkit.run_turn(self.app, self.conv, model=self.app.settings.model or "", system=self.prompt(),
                                      tools=tools, on=on, max_rounds=6, effort="none", max_tokens=1200 if tools else 900, think=False)
        self.app.redraw()

    def say_aside(self, g: int, text: str) -> None:
        """A few words said while the teacher works (nothing waits on them)."""
        vid = self.app.active_voice() if hasattr(self.app, "active_voice") else self.app.settings.voice_id()
        if not vid or self.app.preview: return
        if self.vo.voice != vid: self.vo = voiceover.VoiceOver(self.app, vid)
        self.vo.want([text], parallel=1, front=True)

        def go(tries: int) -> None:
            if g != self.gen or self.state != "thinking": return
            if not self.vo.ready(text):
                if tries: self.app.after(0.2, lambda: go(tries - 1))
                return
            if self.vo.have(text): self.vo.say(text, lambda: None, rate=self.app.active_rate() if hasattr(self.app, "active_rate") else 1.0)
        go(10)

    def soon(self) -> None:   # (a redraw at most every 0.8 s while the answer streams: e-ink)
        if self.redraw_due: return
        self.redraw_due = True

        def go():
            self.redraw_due = False
            if self.state == "thinking": self.app.redraw()
        self.app.after(0.8, go)

    def answered(self, g: int) -> None:
        said, verdict, misc, later = parse_reply(self.reply, self.mode, self.step.get("kind", ""), self.fsm.rung)
        src = source_of(self.reply)
        if self.mode != "answer" and src:
            self.source = "outside" if src.lower().startswith("outside") else (self.book.pid_of(src) if self.has_book() and self.book is not None else "")
            self.app.logm("talk: the answer rests on %s" % (self.source or src))
        outcome = self.fsm.apply(verdict, misc)
        if later:
            self.app.keep_later(later, self.art["id"])
        if self.on_turn:
            try: self.on_turn(outcome)
            except Exception: pass
        if self.on_answered and outcome.get("resolved"):
            try: self.on_answered(outcome)
            except TypeError:
                try: self.on_answered()
                except Exception: pass
            except Exception: pass
        self.app.logm("talk at step %d: verdict=%s rung=%d resolved=%s fragile=%s, %d words%s" % (
            self.i, outcome.get("verdict"), outcome.get("rung", 1),
            "1" if outcome.get("resolved") else "0", "1" if outcome.get("fragile") else "0",
            len(said.split()), ", one saved for later" if later else ""))
        self.reply = ""
        if not said and self.mode == "answer":
            # Defensive fallback if a local model emitted only metadata lines
            said = (self.step.get("hint") or "Let's pause and look closely at what the lesson just showed. Want to give it one more try?")
        ss = sentences(said)
        if not ss: self.state = "idle"; self.app.redraw(); return
        self.state = "speaking"
        self.app.redraw()
        vid = self.app.active_voice() if hasattr(self.app, "active_voice") else self.app.settings.voice_id()
        if not vid: self.state = "idle"; return
        if self.vo.voice != vid: self.vo = voiceover.VoiceOver(self.app, vid)
        self.vo.clear_error()
        self.vo.want(ss, parallel=2, front=True)
        self.say_next(g, ss, 0)

    def say_next(self, g: int, ss: "list[str]", k: int) -> None:
        if g != self.gen or self.state != "speaking": return
        if k >= len(ss):
            self.state = "idle"; self.app.redraw(); return
        if not self.vo.ready(ss[k]):
            self.app.after(0.25, lambda: self.say_next(g, ss, k)); return
        if not self.vo.have(ss[k]):   # (the voice failed: the rest is on the screen)
            self.state, self.note = "idle", "The voice isn't reachable: read the answer above"
            self.app.redraw(); return
        rate = self.app.active_rate() if hasattr(self.app, "active_rate") else 1.0
        self.vo.say(ss[k], lambda: self.say_next(g, ss, k + 1), rate=rate)

    def hush(self) -> None:
        """Whatever the teacher is saying stops (the student talks again, types, or leaves)."""
        self.gen += 1
        self.vo.stop()
        if self.state == "speaking": self.state = "idle"

    def back(self) -> None:
        self.gen += 1
        self.vo.stop()
        if self.state in ("starting", "listening"):
            try: self.app.record_stop()
            except Exception: pass
        self.app.keyboard(False)
        self.app.pop()
