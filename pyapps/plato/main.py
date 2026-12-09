"""
The Academy — where Plato teaches us: ask a question, get a lesson, meet Socrates (2026-12-08;
../docs/proposal-plato.md in kindle-hacking). Named "Plato" until the user, 2026-12-08: "Agora is where we debate
Socrates.. and the Academy is where Plato teaches us! … Two apps that work off each other!" (its id stays "plato").
Debate (app id "debate") hands it the questions a dialogue left open (aporia: inbox kind "question", filed with
the saved ones); a finished lesson's "Defend it in an oral exam" (Teach it to Socrates until 2026-12-09) hands the
Debate the lesson (../docs/proposal-agora.md).

A lesson here is an **artifact**: a JSON file in artifacts/ (made for you, out of sources, kept), not code. Its parts
each have an id; each part's flow is a list of steps:
  {"say": TEXT}                               narration, said in the artifact's voice (py/voiceover.py: Micah v1)
  {"quote": TEXT, "source": ID, "cite": "Book IV, Chapter 2", "plain": "Said another way: …", "think": QUESTION}
                                              a source's own words, said, shown as a quotation; then a Thinking pause
  {"think": QUESTION}                         a Thinking pause by itself (a question to chew on)
and its "socrates" questions each name the parts that teach them (the way back from a gap: the next step).

**Thinking pauses** (the user, 2026-12-08: "an on-by-default 'Thinking Pause' … I can say 'continue' or 'Say this
another way' - and the menu holding until I tap can be my 'Pause' where I digest what's being said … it's almost
asking 'hey, student.. are you still there?'"): after a quotation and at a think step the lesson stops and waits for
a tap: Another way (the quotation in today's words: its "plain", said; then "Hear it again", the quotation once more),
Answer it (the student tries the pause's question aloud and the teacher says what they've got: talk.py), Continue.
The settings' Thinking pauses turns them off. The header's Ask (raising your hand: talk.py) and Pause work anywhere.
Without headphones, Wi-Fi or the voice's key the lesson goes on silent, a passage at a time, by Next.

Home groups the lessons by where they come from (the user, 2026-12-08: "we have a source book … by which we extract
lessons **out of it**"): an artifact with "book": SOURCE_ID is filed under that book's title, the rest under Topics.

Data (app.data): artifacts/ (lessons made out of the reader's own books: bookmaker.py), vo/ (the voice's audio, kept:
voiceover.py), progress.json ({artifact id: the step reached}),
talks/ (each step's conversation with the teacher), later.json (questions saved for a lesson of their own).
"""
import json
import os

import kit
import slate
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, SANS, SEMI, SERIF_I, WHITE,
                   Draw, Ev)

import talk
import voiceover

HERE = os.path.dirname(os.path.abspath(__file__))
HOT_ART0, HOT_PAUSE, HOT_GO, HOT_PLAIN, HOT_AGAIN, HOT_NEXT, HOT_RESTART, HOT_ASK, HOT_ANSWER, HOT_TEACH = 100, 1, 2, 3, 4, 5, 6, 7, 8, 9
AGORA = "debate"                     # Debate's app id (Socrates' conversations)
TEXT_Y = HEADER_H + 96               # the passage's top
W = DW - 2 * MARGIN


def artifacts(data: str = "") -> "list[dict]":
    """The artifacts shipped in artifacts/, then those made for this reader in DATA/artifacts/ (a series made out of
    one of their books: bookmaker.py; never in git: the book is theirs). Each read whole; a broken one is left out and
    logged; one made with a shipped one's id is left out."""
    out, seen = [], set()
    for d in (os.path.join(HERE, "artifacts"), os.path.join(data, "artifacts") if data else ""):
        for n in sorted(os.listdir(d)) if d and os.path.isdir(d) else []:   # (sorted by shelf below, then by file name)
            if not n.endswith(".json"): continue
            try:
                with open(os.path.join(d, n)) as f: a = json.load(f)
                if a["id"] in seen: continue
                a["steps"] = steps(a)
                seen.add(a["id"])
                out.append(a)
            except (OSError, ValueError, KeyError, TypeError) as e:
                slate.log("artifact %s: %s" % (n, e))
    out.sort(key=lambda a: (shelf_of(a) == "Topics", shelf_of(a), a.get("order", 99)))
    return out


def steps(a: dict) -> "list[dict]":
    """The artifact's flow, flat: each step with its part's index, id and title."""
    out = []
    for k, p in enumerate(a["parts"]):
        for s in p["flow"]:
            out.append(dict(s, part=k, part_id=p["id"], part_title=p["title"]))
    return out


def said_texts(a: dict) -> "list[str]":
    """Everything the voice says, in the order it's needed: each step's words, a quotation's plain after it."""
    out = []
    for s in a["steps"]:
        t = s.get("say") or s.get("quote")
        if t: out.append(t)
        if s.get("plain"): out.append(s["plain"])
    return out


def shelf_of(a: dict) -> str:
    """Where Home files it: "From <the book>" for a lesson drawn out of one source book, else "Topics"."""
    b = a.get("sources", {}).get(a.get("book", ""), {})
    return "From %s" % (b.get("short") or b.get("title", "")) if b else "Topics"


def minutes(a: dict) -> int:
    return max(1, round(sum(len(t.split()) for t in said_texts(a) if not t.startswith("Said another way")) / 180))


class Home(kit.ListScreen):
    """The lessons there are, as cards filed under where they come from (a source book, or Topics), scrolled; Ask
    Plato anything (any question becomes an artifact) is the next step, greyed until then."""
    name = "plato"
    title = "Academy"
    app: "PlatoApp"
    ASK = "ask"

    def items(self) -> list: return [self.ASK] + self.app.arts

    def section(self, item) -> str: return "" if item == self.ASK else shelf_of(item)

    def draw_head(self, d, label, y, h):
        if label: kit.ListScreen.draw_head(self, d, label, y, h)

    def row_h(self, item) -> float:
        if item == self.ASK: return 136.0
        a = self.app
        return 76 + min(2, a.text_lines(SANS, 11, W - 60, item["question"])) * a.line_h(SANS, 11) + 70 + 24

    def draw_row(self, d: Draw, item, y: float, h: float) -> None:
        a = self.app
        if item == self.ASK:
            d.round_frame(MARGIN, y + 8, W, 120, 26, 2, LIGHT)
            d.text_box(BOLD, 13, MARGIN + 30, y + 26, W - 60, 46, LEFT, GRAY, "Ask Plato anything")
            n = len(a.later)
            d.text_box(SANS, 9.5, MARGIN + 30, y + 74, W - 60, 34, LEFT, GRAY,
                       "Soon: any question becomes a lesson like these" + (" · %d saved for later" % n if n else ""))
            return
        art = item
        h -= 24
        d.round_frame(MARGIN, y, W, h, 26, 3, BLACK)
        d.text_box(BOLD, 15, MARGIN + 30, y + 20, W - 60, 50, LEFT, BLACK, art["title"])
        y2 = d.text_wrap(SANS, 11, MARGIN + 30, y + 76, W - 60, 2, 0, LEFT, DARK, art["question"])
        at = a.progress.get(art["id"], 0)
        n = len(art["steps"])
        where = ("Part %d of %d" % (art["steps"][at]["part"] + 1, len(art["parts"]))) if 0 < at < n else \
                "Finished" if at >= n else "About %d min" % minutes(art)
        d.text_box(SANS, 9.5, MARGIN + 30, y2 + 12, W - 60, 32, LEFT, GRAY,
                   "%s · %s" % (art.get("series", ""), where) if art.get("series") else where)

    def on_row(self, item) -> None:
        if item == self.ASK: self.app.toast("Coming soon: ask anything and it becomes a lesson")
        else: self.app.push(Lesson, item)

    def resume(self) -> None: self.app.redraw(slate.RD_FLASH)


class Lesson(kit.KitScreen):
    """An artifact played: its narration said a passage at a time, the passage on the screen; a quotation shown as one
    and followed by a Thinking pause (Continue, Another way, Again); at the end, Socrates' questions.

    state: "voice" (the first passage's audio still coming), "playing", "waiting" (this passage's audio still coming),
    "held" (the header's Pause), "pause" (a Thinking pause), "plain" / "again" (said from a pause, back to it after),
    "silent" (no voice for this passage: Next), "end"."""
    name = "plato_lesson"
    app: "PlatoApp"

    def __init__(self, app: "PlatoApp", art: dict, at: "int | None" = None, state: str = ""):
        super().__init__(app)
        self.art, self.st = art, art["steps"]
        self.vo = voiceover.VoiceOver(app, app.settings.voice_id() or art.get("voice") or voiceover.VOICE)
        self.why = ""                 # why it's silent ("": it isn't)
        self.shown_plain = False      # the pause's plain is on the screen
        self.i = app.progress.get(art["id"], 0) if at is None else at
        if self.i >= len(self.st): self.i = 0
        if at is None and self.i:     # (back in a lesson left part-way: from the start of its part)
            p = self.st[self.i]["part"]
            while self.i and self.st[self.i - 1]["part"] == p: self.i -= 1
        self.state = state or "voice"
        self.replay = False           # (held after the teacher spoke: Resume says the passage again from its start)
        self.gen = 0                  # (a callback from a passage no longer playing finds another number here)

    # ---- the voice ----

    def enter(self) -> None:
        if self.state != "voice": return   # (a picture of a state: the shots')
        if self.app.preview: self.state = "silent"; return
        self.vo.prepare(said_texts(self.art)[self.text_index(self.i):], self.fetching, self.fetched)
        self.wait_first()

    def text_index(self, i: int) -> int:
        """Where step I's words are in said_texts (what comes before it is already there or isn't needed)."""
        n = 0
        for s in self.st[:i]: n += (1 if (s.get("say") or s.get("quote")) else 0) + (1 if s.get("plain") else 0)
        return n

    def wait_first(self) -> None:
        if self.state != "voice" or self.app.top() is not self: return
        t = self.text(self.i)
        if not t or self.vo.ready(t): self.go(self.i); return
        self.app.after(0.4, self.wait_first)

    def fetching(self, k: int, n: int) -> None:
        if self.state == "voice": self.app.redraw()

    def fetched(self, ok: bool, why: str) -> None:
        if not ok: self.why = why

    def leave(self) -> None:
        self.gen += 1
        self.vo.stop()
        self.app.keep_progress(self.art["id"], self.i)

    def text(self, i: int) -> str:
        s = self.st[i]
        return s.get("say") or s.get("quote") or ""

    def speak(self, text: str, then) -> bool:
        """TEXT said, THEN() when it ends; False (nothing said) when it can't be: no voice for it."""
        if self.why or self.vo.why or not self.vo.have(text): return False
        g = self.gen

        def done():
            if g != self.gen: return
            if self.vo.why: self.why = self.vo.why   # (no headphones: the rest silent)
            then()
        self.vo.say(text, done)
        return True

    # ---- the flow ----

    def go(self, i: int) -> None:
        self.gen += 1
        self.i, self.shown_plain = i, False
        if i >= len(self.st):
            self.state = "end"
            self.app.logm("the end: Socrates' questions")
            self.app.keep_progress(self.art["id"], i)
            self.app.redraw(slate.RD_FULL)
            return
        s = self.st[i]
        if "think" in s and not s.get("quote"):
            self.state = "pause" if self.app.pauses() else "playing"
            self.app.logm("step %d (%s): a thinking pause%s" % (i, s["part_id"], "" if self.state == "pause" else ", off"))
            if self.state == "playing": self.app.after(0, lambda: self.go(i + 1)); return
            self.app.redraw()
            return
        t = self.text(i)
        if not self.why and not self.vo.ready(t):   # (still coming: wait here)
            self.state = "waiting"
            g = self.gen
            self.app.after(0.4, lambda: g == self.gen and self.go(i))
            self.app.redraw()
            return
        self.state = "playing"
        if not self.speak(t, lambda: self.passage_said(i)): self.state = "silent"
        self.app.logm("step %d (%s): %s" % (i, s["part_id"], self.state))
        self.app.redraw()

    def passage_said(self, i: int) -> None:
        if self.why: self.state = "silent"; self.app.redraw(); return
        if self.st[i].get("quote") and self.app.pauses():
            self.state = "pause"
            self.app.logm("step %d: a thinking pause after the quotation" % i)
            self.app.redraw()
        else: self.go(i + 1)

    def from_pause(self, what: str) -> None:
        s = self.st[self.i]
        t = s.get("plain") if what == "plain" else self.text(self.i)
        self.shown_plain = what == "plain"
        self.app.logm("step %d: %s" % (self.i, "another way" if what == "plain" else "again"))
        self.gen += 1
        self.state = what

        def back():
            self.state = "pause"
            self.app.redraw()
        if not t or not self.speak(t, back): self.state = "pause"
        self.app.redraw()

    # ---- drawing ----

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(self.art["title"], "Ask" if self.state not in ("voice", "waiting") else None, HOT_ASK)
        n = len(self.st)
        d.progress_bar(MARGIN, HEADER_H + 12, W, 16, min(self.i, n) / n)
        if self.state == "end": self.draw_end(d); return
        if self.state == "voice":
            d.text_box(SANS, 11, MARGIN, 420, W, 60, CENTRE, DARK, "Getting the voice ready…")
            return
        s = self.st[self.i]
        d.text_box(SANS, 9.5, MARGIN, HEADER_H + 34, W, 34, LEFT, GRAY,
                   "Part %d of %d · %s" % (s["part"] + 1, len(self.art["parts"]), s["part_title"]))
        y = TEXT_Y
        room = (self.card_top(s) if self.state in ("pause", "plain", "again") else DH - 40) - y - 20
        if s.get("quote") and self.shown_plain:   # (today's words in front; Smith's below, small, for comparing)
            y = d.text_wrap(SANS, 12.5, MARGIN, y, W, 0, 0, LEFT, BLACK, s["plain"]) + 24
            y0 = y
            n = max(1, int((TEXT_Y + room - y) // self.app.line_h(SERIF_I, 9.5)) - 1)
            y = d.text_wrap(SERIF_I, 9.5, MARGIN + 24, y, W - 24, n, 0, LEFT, GRAY, "“%s”" % s["quote"])
            d.fill_rect(MARGIN, y0 + 4, 3, y - y0 - 4, GRAY)
        elif s.get("quote"):
            q = "“%s”" % s["quote"]
            qpt = self.fit(q, room - 50)
            y0 = y
            y = d.text_wrap(SERIF_I, qpt, MARGIN + 24, y, W - 24, 0, 0, LEFT, BLACK, q)
            d.fill_rect(MARGIN, y0 + 4, 4, y - y0 - 4, BLACK)
            d.text_box(SANS, 9, MARGIN + 24, y + 8, W - 24, 28, LEFT, GRAY, self.cite(s))
        elif s.get("say"):
            d.text_wrap(SANS, 12.5, MARGIN, y, W, 0, 0, LEFT, BLACK, s["say"])
        elif "think" in s and self.i and self.text(self.i - 1):   # (a pause by itself: what was just said, above it)
            d.text_wrap(SANS, 12.5, MARGIN, y, W, 0, 0, LEFT, GRAY, self.text(self.i - 1))
        if self.state in ("pause", "plain", "again"): self.draw_pause(d, s)
        elif self.state in ("playing", "held"):   # (Pause and Resume at the foot, where a thumb is)
            if self.state == "held": d.text_box(SANS, 9.5, MARGIN, DH - 176, W, 34, CENTRE, GRAY, "Paused. Take your time.")
            d.button(HOT_PAUSE, MARGIN + 140, DH - 130, W - 280, 84, "Pause" if self.state == "playing" else "Resume", self.state == "held")
        elif self.state == "silent":
            if self.why: d.text_box(SANS, 9, MARGIN, DH - 180, W, 30, CENTRE, GRAY, self.why + ": reading on silently")
            d.button(HOT_NEXT, MARGIN, DH - 130, W, 84, "Next", 1)
        elif self.state == "waiting":
            d.text_box(SANS, 9.5, MARGIN, DH - 70, W, 40, CENTRE, GRAY, "The voice is still coming…")

    def fit(self, quote: str, room: float) -> float:
        """The quotation's size: the largest whose lines fit ROOM high."""
        a = self.app
        for pt in (12.5, 11.5, 10.5, 9.5):
            if a.text_lines(SERIF_I, pt, W - 24, quote) * a.line_h(SERIF_I, pt) <= room: break
        return pt

    def cite(self, s: dict) -> str:
        src = self.art.get("sources", {}).get(s.get("source", ""), {})
        return ", ".join(x for x in (src.get("by", ""), src.get("short") or src.get("title", ""), s.get("cite", "")) if x)

    def think_text(self, s: dict) -> str: return s.get("think") or "Take a moment with that."

    def card_top(self, s: dict) -> float:
        n = self.app.text_lines(BOLD, 10.5, W - 56, self.think_text(s))
        return DH - 24 - (50 + n * self.app.line_h(BOLD, 10.5) + 24 + 72 + 24)

    def draw_pause(self, d: Draw, s: dict) -> None:
        """The Thinking pause: its question to chew on, and what next (tapped, not timed: it waits as long as you
        think)."""
        y = self.card_top(s)
        h = DH - 24 - y
        d.round_rect(MARGIN, y, W, h, 26, WHITE)
        d.round_frame(MARGIN, y, W, h, 26, 3, BLACK)
        d.text_box(SEMI, 9.5, MARGIN + 28, y + 16, W - 56, 30, LEFT, GRAY, "Thinking pause")
        d.text_wrap(BOLD, 10.5, MARGIN + 28, y + 50, W - 56, 0, 0, LEFT, BLACK, self.think_text(s))
        busy = self.state != "pause"
        by = y + h - 96
        bw = (W - 56 - 2 * 16) / 3
        x = MARGIN + 28
        if s.get("plain") and not self.shown_plain:
            d.small_button(HOT_PLAIN, x, by, bw, 72, "Saying it…" if self.state == "plain" else "Another way")
        elif s.get("quote"):   # (Another way heard: the slot says the quotation again; ticket #191)
            d.small_button(HOT_AGAIN, x, by, bw, 72, "Saying it…" if self.state == "again" else "Hear it again")
        d.small_button(HOT_ANSWER, x + bw + 16, by, bw, 72, "Answer it")
        d.small_button(HOT_GO, x + 2 * (bw + 16), by, bw, 72, "Continue", 0 if busy else 1)

    def draw_end(self, d: Draw) -> None:
        y = HEADER_H + 50
        d.text_box(BOLD, 15, MARGIN, y, W, 50, LEFT, BLACK, "Socrates would like a word")
        y = d.text_wrap(SANS, 10.5, MARGIN, y + 60, W, 0, 0, LEFT, DARK,
                        "He knows nothing about it, he says. In Debate, teach it to him: he'll ask until you find "
                        "what you can explain, and what you can't yet.") + 24
        a, stop = self.app, DH - 250   # (his questions, two lines each, as many as fit above the buttons)
        for k, q in enumerate(self.art.get("socrates", [])):
            if y + min(2, a.text_lines(SANS, 10.5, W - 44, q["ask"])) * a.line_h(SANS, 10.5) > stop: break
            d.text_box(BOLD, 10.5, MARGIN, y, 40, 32, LEFT, BLACK, "%d" % (k + 1))
            y = d.text_wrap(SANS, 10.5, MARGIN + 44, y, W - 44, 2, 0, LEFT, BLACK, q["ask"]) + 18
        d.button(HOT_TEACH, MARGIN, DH - 230, W, 84, "Defend it in an oral exam")
        d.small_button(HOT_RESTART, MARGIN, DH - 120, W, 72, "Hear the lesson again")

    # ---- taps ----

    def talk(self, mode: str) -> None:
        """The teacher, over the lesson (talk.py): what was being said stops; back here it is said again from its start."""
        if self.state in ("playing", "held", "plain", "again"):
            self.gen += 1
            self.vo.stop()
            if self.state in ("playing", "held"): self.state, self.replay = "held", True
            else: self.state = "pause"
        self.app.logm("step %d: %s" % (self.i, "a raised hand" if mode == "ask" else "answering the pause"))
        self.app.push(talk.Talk, self.art, min(self.i, len(self.st) - 1), mode)

    def resume(self) -> None: self.app.redraw(slate.RD_FLASH)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_ASK: self.talk("ask"); return
        if hot == HOT_ANSWER and self.state == "pause": self.talk("answer"); return
        if hot == HOT_PAUSE and self.state == "playing":
            self.app.play_pause(); self.state = "held"; self.app.redraw()
        elif hot == HOT_PAUSE and self.state == "held":
            if self.replay: self.replay = False; self.go(self.i)
            else: self.app.play_resume(); self.state = "playing"; self.app.redraw()
        elif hot == HOT_GO and self.state in ("pause", "plain", "again"):
            self.vo.stop(); self.go(self.i + 1)
        elif hot == HOT_PLAIN and self.state == "pause": self.from_pause("plain")
        elif hot == HOT_AGAIN and self.state == "pause": self.from_pause("again")
        elif hot == HOT_NEXT and self.state == "silent":
            if self.st[self.i].get("quote") and self.app.pauses():   # (silent too)
                self.state = "pause"; self.app.logm("step %d: a thinking pause after the quotation" % self.i); self.app.redraw()
            else: self.go(self.i + 1)
        elif hot == HOT_TEACH and self.state == "end": self.app.teach(self.art)
        elif hot == HOT_RESTART and self.state == "end":
            self.why = ""
            self.app.redraw(slate.RD_FLASH)
            self.go(0)

    def back(self) -> None:
        self.app.pop()


class PlatoSettings(kit.Settings):
    title = "Academy"
    pauses: bool = kit.Switch("Thinking pauses", default=True, heading="Lessons",
                              note="Stop after each quotation to chew on it, answer it, or hear it another way.")
    voice: str = kit.VoicePick("Voice", default=voiceover.VOICE, default_name=voiceover.VOICE_NAME,
                               note="The lessons' and the teacher's voice, through headphones.")
    push_to_talk: bool = kit.Switch("Push to talk", default=True, heading="Talking with the teacher",
                                    note=lambda on: "Hold the button while you talk." if on else "Tap to start talking, tap again to send.")
    model: str = kit.ModelPick("Model", note="The teacher who answers when you raise your hand.")

    def voice_id(self) -> str:
        v = self.voice
        return voiceover.VOICE if v in ("", "1") else "" if v == kit.NO_VOICE else v


class PlatoApp(kit.App):
    id = "plato"
    home = Home
    settings = PlatoSettings
    inbox = lambda a: a.file_inbox()   # (Debate's open questions: below)
    later: "list[dict]"           # questions saved for a lesson of their own: {"q", "from", "at"}
    arts: "list[dict]"            # the artifacts, read once as the app starts
    progress: "dict[str, int]"    # artifact id → the step reached

    def setup(self) -> None:
        self.arts = artifacts(self.data)
        self.later = []
        try:
            with open(os.path.join(self.data, "later.json")) as f: self.later = json.load(f)
        except (OSError, ValueError): pass
        self.progress = {}
        try:
            with open(os.path.join(self.data, "progress.json")) as f: self.progress = json.load(f)
        except (OSError, ValueError): pass

    def pauses(self) -> bool:
        """Thinking pauses on (the settings' switch; on unless turned off)."""
        return bool(self.settings.pauses)

    def keep_later(self, q: str, aid: str) -> None:
        """A question the teacher saved for a lesson of its own (talk.py: the student said yes)."""
        import time
        self.later.append({"q": q, "from": aid, "at": int(time.time())})
        self.toast("Saved for later: it can be a lesson of its own")
        self.save_later()

    def file_inbox(self) -> None:
        """What Debate handed over (its aporia's To the Academy): {"kind": "question", "q", "from": "agora"}, kept
        with the questions saved for a lesson of their own."""
        import time
        n = 0
        for path, it in self.inbox_items():
            q = " ".join(str(it.get("q", "")).split())[:300] if it.get("kind") == "question" else ""
            if q: self.later.append({"q": q, "from": str(it.get("from", "agora"))[:40], "at": int(time.time())}); n += 1
            try: os.unlink(path)
            except OSError: pass
        if n:
            self.save_later()
            self.logm("academy: %d question%s from Debate" % (n, "" if n == 1 else "s"))

    def save_later(self) -> None:
        p = os.path.join(self.data, "later.json")
        try:
            with open(p + ".tmp", "w") as f: json.dump(self.later, f, indent=1)
            os.replace(p + ".tmp", p)
        except OSError: pass

    def teach(self, art: dict) -> None:
        """Defend it in an oral exam: the lesson's title, question and Socrates' questions to Debate, which opens its
        Oral exam about it over the lesson (keep: back here when it closes; Teach Socrates until 2026-12-09)."""
        asks = [str(q.get("ask", "")) for q in art.get("socrates", []) if q.get("ask")][:5]
        self.logm("academy: %s, to the oral exam" % art["id"])
        self.hand(AGORA, {"kind": "teach", "id": art["id"], "title": art["title"], "question": art.get("question", ""),
                          "asks": asks}, open="teach", keep=True)

    def keep_progress(self, aid: str, i: int) -> None:
        self.progress[aid] = i
        p = os.path.join(self.data, "progress.json")
        try:
            with open(p + ".tmp", "w") as f: json.dump(self.progress, f)
            os.replace(p + ".tmp", p)
        except OSError: pass


app = PlatoApp()


def goto_lesson(a: PlatoApp, aid: str = "smith-invisible-hand", at: str = "0", state: str = "silent", plain: str = "") -> None:
    """(`shot plato+lesson:ID:STEP:STATE[:plain]`: a lesson at step STEP in STATE, nothing said: the shots')"""
    art = next(x for x in a.arts if x["id"] == aid)
    a.push(Lesson, art, int(at), state)
    a.top().shown_plain = bool(plain)


def goto_talk(a: PlatoApp, aid: str = "smith-invisible-hand", at: str = "11", mode: str = "answer") -> None:
    """(`shot plato+talk:ID:STEP:MODE`: the teacher's conversation at step STEP, as data/talks/ID-STEP.jsonl has it)"""
    art = next(x for x in a.arts if x["id"] == aid)
    a.push(talk.Talk, art, int(at), mode)
