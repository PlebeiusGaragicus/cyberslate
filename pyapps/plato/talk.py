"""
talk.py — raising your hand: a live back-and-forth with the lesson's teacher, by voice (typing too), over the lesson
and back to it (the user, 2026-12-08: "I'd like to be able to *raise my hand* and ask the teacher a question myself
… it's a live back and forth"; and "a 'Let me try to answer' option … the teacher can say 'yes, you've got it' or
something else").

Two ways in, one conversation: Ask (the header's ✋, anywhere in the lesson) and Answer it (a Thinking pause: the
student tries the pause's question; the teacher judges it against the step's "look_for", no score). The teacher
knows the whole artifact, its sources and where the student is; it answers in a few spoken sentences, said in the
lesson's voice (Micah v1: voiceover.py, the text on the screen first); adjacent questions answered and tied back,
off-topic ones met kindly and offered a place in "saved for later" (a line LATER: … in its answer, which the app
keeps in data/later.json and never shows or says).

Speaking: hold the button while you talk (push to talk, the settings' default), or tap to start and tap to stop; the
recording goes to the transcriber, then to the teacher. Each step's conversation is kept: data/talks/ID-STEP.jsonl
(agentkit.Conversation), so Socrates can later see what was asked and answered there.
"""
import json
import os
import re

import agentkit
import kit
import slate
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, SANS, SEMI, WHITE, Draw, Ev)

import voiceover

HOT_MIC, HOT_TYPE, HOT_LESSON = 1, 2, 3
W = DW - 2 * MARGIN
MIC_Y, MIC_H = DH - 150, 104.0          # the talk button
LATER = re.compile(r"^\s*LATER:\s*(.+)$", re.M)


def lesson_text(art: dict) -> str:
    """The artifact as the teacher reads it: each part's id and title, then what is said and quoted, in order."""
    out = []
    for p in art["parts"]:
        out.append("[%s] %s" % (p["id"], p["title"]))
        for s in p["flow"]:
            if s.get("say"): out.append(s["say"])
            if s.get("quote"): out.append('QUOTED (%s): "%s"' % (s.get("cite", ""), s["quote"]))
            if s.get("plain"): out.append(s["plain"])
            if s.get("think"): out.append("(Thinking pause: %s)" % s["think"])
    return "\n".join(out)


def system_prompt(art: dict, step: dict, mode: str = "ask") -> str:
    src = "; ".join("%s, %s (%s)" % (v.get("by", ""), v.get("title", ""), v.get("where", "")) for v in art.get("sources", {}).values())
    here = step.get("say") or step.get("quote") or ""
    pause = ""
    if mode == "quote" and step.get("quote"):
        pause = (
            '\nThe student is paused on a quotation from the text to make sure they understand it before moving on: "%s"'
            '\nThey may be trying to put it in their own words, asking for a clearer explanation, or asking follow-up questions. '
            'Confirm specifically what they got right, clarify anything fuzzy in plain everyday words with a fresh concrete example '
            'if helpful, and invite any follow-up question until it clicks. Do not jump ahead to quiz questions yet.\n'
            % step["quote"]
        )
    elif step.get("think"):
        kind = step.get("kind", "")
        mis = "; ".join(step.get("misconceptions") or [])
        hint = step.get("hint") or ""
        kind_note = {
            "predict": "Pause type: PRE-INSTRUCTION PREDICTION (before teaching). Wrong guesses are expected and valuable: never tell them they are wrong; acknowledge what's sharp in their intuition, gently redirect pure off-topic tangents, and invite them to continue to see the author's answer.",
            "check": "Pause type: DIAGNOSTIC CHECK (on material already taught). Never be harsh and never praise a wrong answer (no sycophancy): confirm specifically what they got right, diagnose any misconception kindly, give one small hint rather than handing over the full answer, and invite another try.",
            "apply": "Pause type: PERSONAL APPLICATION. Their own example is up to them, but check honestly whether they applied the concept's real mechanism and boundaries accurately.",
        }.get(kind, "")
        pause = (
            "\nThe lesson is stopped at a Thinking pause. Its question: \"%s\"\nA good answer: %s\n%s%s%s"
            % (
                step["think"],
                step.get("look_for", "(use the lesson)"),
                (kind_note + "\n") if kind_note else "",
                ("Common misconceptions to watch for: %s\n" % mis) if mis else "",
                ("Helpful hint if they're stuck (don't give the whole answer): %s\n" % hint) if hint else "",
            )
        )
    return """You are the teacher of a short spoken lesson on a Kindle, talking with one student who has raised their hand.

THE LESSON: "%s" (%s)
Its sources: %s
%s

WHERE THE STUDENT IS: part "%s". What they just heard: "%s"
%s
HOW YOU TALK
- Everything you write is said aloud in a warm human voice. Speak in whole thoughts, the way a good teacher does
  (think of Grant Sanderson): plain words, a question back when it helps, never clipped or list-like. No Markdown,
  no bullet points, no headings, no emoji.
- Keep it short: two to five sentences, unless they ask you to go deeper.
- Ground what you say in the lesson and its sources. Quote the source only with words that are in the lesson above;
  if you aren't sure of a fact or a quotation, say so and say where to check (the book, its chapter).
- A question about the lesson, a word in it, an example from their own life, or a related idea: answer it, then tie
  it back to what they just heard.
- A question far from the lesson (a recipe, their car): be kind, say it's a good question for another day, and offer
  to save it as a lesson for later. Only if they say yes, add one last line by itself: LATER: <their question>
- When the student answers the Thinking pause's question: if they have it, say so plainly ("Yes, you've got it")
  and name exactly what they got right. If they have part of it, say what they got, then ask one small question
  that nudges them to the rest. If they're off track, don't say "wrong": point them back to the line that answers
  it, and invite another try. Never give a score.
- When they seem satisfied, you may say they can go back to the lesson whenever they're ready.""" % (
        art["title"], art.get("question", ""), src, lesson_text(art), step["part_title"], here, pause)


def clean(text: str) -> str:
    """The teacher's words as they are shown and said: LATER lines out, Markdown's marks out."""
    t = LATER.sub("", text)
    t = re.sub(r"[*_#`>]+", "", t)
    return re.sub(r"\n{3,}", "\n\n", t).strip()


def sentences(text: str) -> "list[str]":
    """TEXT in sentences to be said one at a time (short ones joined to the next)."""
    parts = [p.strip() for p in re.split(r"(?<=[.!?…])\s+", " ".join(text.split())) if p.strip()]
    out = []
    for p in parts:
        if out and len(out[-1]) < 40: out[-1] += " " + p
        else: out.append(p)
    return out


class Talk(kit.KitScreen):
    """The conversation, over the lesson. MODE "ask" (raised hand) or "answer" (trying the pause's question)."""
    name = "plato_talk"
    moves = True   # (the finger's down and up: push to talk)

    def __init__(self, app, art: dict, i: int, mode: str, initial_question: str = "", on_answered=None):
        super().__init__(app)
        self.art, self.i, self.mode = art, i, mode
        self.initial_question = " ".join((initial_question or "").split())
        self.on_answered = on_answered
        self.step = art["steps"][i]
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

    def enter(self) -> None:
        if self.initial_question:
            q, self.initial_question = self.initial_question, ""
            self.ask(q)

    # ---- what's on the screen ----

    def messages(self) -> "list[tuple[str, str]]":
        """(who, text) of the conversation, as shown: the student's as typed or said, the teacher's cleaned."""
        out = []
        for k, m in enumerate(self.conv.messages):
            if m["role"] == "user": out.append(("you", self.conv.shown(k)))
            elif m["role"] == "assistant": out.append(("teacher", clean(self.conv.shown(k))))
        if self.state == "thinking" and self.reply: out.append(("teacher", clean(self.reply)))
        return out

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Teacher", "Back to lesson", HOT_LESSON)
        y = HEADER_H + 20
        if self.step.get("think") and self.mode == "answer":
            d.text_box(SEMI, 9.5, MARGIN, y, W, 28, LEFT, GRAY, "Your turn")
            y = d.text_wrap(BOLD, 11, MARGIN, y + 30, W, 3, 0, LEFT, BLACK, self.step["think"]) + 16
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
            d.editor("plato-talk", MARGIN, W, 11, ey, ey + 84, ey + 84, kb=True, single=1)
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
            "thinking": "Thinking…",
            "speaking": "Speaking… hold glyph to cut in",
        }[self.state]
        d.text_box(SEMI, 9.5, MARGIN, MIC_Y - 40, W, 32, LEFT, DARK, status)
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
            self.note = "Connect your headset to talk (or tap Type)" if m == 1 else "No microphone here: tap Type"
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
        first = not any(m["role"] == "user" for m in self.conv.messages)
        if first and self.mode == "answer":
            sent = '(My answer to the Thinking pause\'s question: "%s")\n%s' % (self.step.get("think", ""), text)
        elif first and self.mode == "quote":
            sent = '(About this quote from the book: "%s")\n%s' % (self.step.get("quote", ""), text)
        else:
            sent = text
        self.conv.user(text, sent=sent)
        self.state, self.reply, self.note = "thinking", "", ""
        self.app.logm("talk at step %d (%s): %d words asked" % (self.i, self.mode, len(text.split())))
        g = self.gen

        def on(what, v):
            if g != self.gen: return
            if what == "text":
                self.reply += v
                self.soon()
            elif what == "done": self.answered(g)
            elif what == "err": self.state, self.note = "idle", "The teacher didn't answer: %s" % v; self.app.redraw()
        self.turn = agentkit.run_turn(self.app, self.conv, model=self.app.settings.model or "",
                                      system=system_prompt(self.art, self.step, self.mode), on=on, effort="none", max_tokens=900, think=False)
        self.app.redraw()

    def soon(self) -> None:   # (a redraw at most every 0.8 s while the answer streams: e-ink)
        if self.redraw_due: return
        self.redraw_due = True

        def go():
            self.redraw_due = False
            if self.state == "thinking": self.app.redraw()
        self.app.after(0.8, go)

    def answered(self, g: int) -> None:
        if self.on_answered:
            try: self.on_answered()
            except Exception: pass
        later = LATER.findall(self.reply)
        if later: self.app.keep_later(later[-1].strip(), self.art["id"])
        said = clean(self.reply)
        self.app.logm("talk at step %d: answered, %d words%s" % (self.i, len(said.split()), ", one saved for later" if later else ""))
        self.reply = ""
        ss = sentences(said)
        if not ss: self.state = "idle"; self.app.redraw(); return
        self.state = "speaking"
        self.app.redraw()
        vid = self.app.active_voice() if hasattr(self.app, "active_voice") else self.app.settings.voice_id()
        if not vid: self.state = "idle"; return
        if self.vo.voice != vid: self.vo = voiceover.VoiceOver(self.app, vid)
        self.vo.want(ss, parallel=2)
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
