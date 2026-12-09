"""
square.py — Spectrum Street Epistemology in the Agora, by voice (2026-12-08; the game and its prompts: spectrum.py).
The user: "the user should play against a pretend participant and there should be an AI facilitator … I don't think
that we'd necessarily need a user interface that shows the mat other than initially when the conversation begins. I
think that the agent facilitator should probably come up with a few possibility subjects and should open it up to the
participant to what they should like to discuss." It replaces the Agora's Street Epistemology mode.

How it goes, on one screen:
  topics   the facilitator welcomes the user (said aloud) and offers three claims as cards; tap one, or hold the
           button and say your own (or Type it)
  casting  two people are cast for the claim (spectrum's casting call: their hidden cards)
  lines    the facilitator reads the claim and counts down; the seven lines show who stands where; tap yours
  talk     the game: the facilitator asks, the two participants answer and ask each other; when someone asks you,
           "Your turn"; hold the button to talk at any time (what's being said stops). Say "I'm stepping to Neutral"
           to move. Wrap up (the header) starts the closing round.
  coach    the coach's debrief, said aloud, with each one's path across the lines; a gap the user found in what they
           know goes To the Academy (on their tap, as the Agora's aporia does); Play again.
Each agent's turn is one request (slate's app.llm_turn, the Studio's default model), with its own prompt and walls;
the next agent's turn is asked for while this one is being said. Voices (voiceover.py, the Studio): the facilitator
and the coach in Micah v1, the participants in two of the Studio's voices, a woman's or a man's as cast. Without a
headset or the voice, the game goes on silent, its words on the screen.

Data (app.data): sessions/spectrum-YYYY-MM-DD-HHMMSS.json, the whole game as it goes: claim, cast (the cards), said,
paths, coach. The voices' audio is kept in vo/ (voiceover.py).
"""
import json
import os
import re
import time

import kit
import slate
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, SANS, SEMI, WHITE, Draw, Ev)

import spectrum as sp
import voiceover

HOT_MIC, HOT_TYPE, HOT_WRAP, HOT_ACADEMY, HOT_AGAIN, HOT_CLAIM0, HOT_LINE0 = 1, 2, 3, 4, 5, 10, 20
W = DW - 2 * MARGIN
MIC_Y, MIC_H = DH - 150, 104.0
ACADEMY = "plato"
VOICES = {"woman": ["af_heart", "bf_emma"], "man": ["am_michael", "bm_lewis"]}   # (the Studio's kokoro voices)
MODEL = ""          # the Studio's default model (never a paid one unless asked)
PACE = float(os.environ.get("SPECTRUM_PACE", "0.25"))   # seconds a word, to read a turn that can't be heard (tests: 0)


def sentences(text: str) -> "list[str]":
    """TEXT in sentences to be said one at a time (short ones joined to the next)."""
    parts = [p.strip() for p in re.split(r"(?<=[.!?…])\s+", " ".join(re.sub(r"[*_#`]+", "", text).split())) if p.strip()]
    out: "list[str]" = []
    for p in parts:
        if out and len(out[-1]) < 40: out[-1] += " " + p
        else: out.append(p)
    return out


class Square(kit.KitScreen):
    """One game of Spectrum Street Epistemology: the user on a line, two cast participants, a facilitator, a coach."""
    name = "debate_spectrum"
    moves = True   # (the finger's down and up: push to talk)

    def __init__(self, app) -> None:
        super().__init__(app)
        self.reset()

    def reset(self) -> None:
        """A new game, from the welcome."""
        app = self.app
        self.phase = "topics"     # topics · casting · lines · talk · coach
        self.state = "idle"       # the user's mic: idle · starting · listening · hearing
        self.busy = ""            # what's being waited for, shown at the foot ("Dolores is thinking…")
        self.note = ""            # why something didn't work
        self.welcome: dict = {}   # {"say", "claims"}
        self.claim = ""
        self.game: "sp.Game | None" = None
        self.voice: dict[str, str] = {}   # who → a Studio voice id
        self.vos: dict[str, voiceover.VoiceOver] = {}
        self.speaking = ""        # who is being heard now
        self.pre: "dict | None" = None   # the next agent's turn, asked for ahead: {"key", "who", "text", "status", "job", "again"}
        self.waiting = False      # the game waits for self.pre
        self.yours = False        # someone asked the user
        self.coach = ""
        self.gap = ""             # the coach's APORIA line
        self.sent = False
        self.scroll = 0           # the coach's text: lines scrolled
        self.typing = False
        self.gen = 0              # a newer generation cancels callbacks from an older one (the user cut in)
        self.wav = os.path.join(app.data, "said.wav")
        self.file = ""

    # ---- the flow ----

    def enter(self) -> None:
        if self.phase == "topics" and not self.welcome and not self.busy: self.ask_topics()

    def ask_topics(self) -> None:
        self.busy = "The facilitator is coming over…"
        self.one("topics", sp.topics_system(), "(A person has just walked up. Welcome them.)", 1200, self.got_topics)

    def got_topics(self, ok: bool, text: str) -> None:
        if not ok: self.busy, self.note = "", "The facilitator didn't come: %s" % text; self.app.redraw(); return
        try: self.welcome = sp.parse_topics(text)
        except ValueError: self.busy, self.note = "", "The facilitator lost their words: go back and try again"; self.app.redraw(); return
        self.busy = ""
        self.app.logm("spectrum: welcome, %d claims" % len(self.welcome["claims"]))
        self.say(sp.FACILITATOR, self.welcome["say"], lambda: None)
        self.app.redraw()

    def choose(self, claim: str) -> None:
        """The claim the game is about: a card tapped, or the user's own words."""
        self.hush()
        self.claim, self.phase, self.busy = claim, "casting", "Finding two people who see it differently…"
        self.app.logm("spectrum: the claim chosen (%d words)" % len(claim.split()))
        self.one("casting", sp.cast_system(), sp.cast_request(claim, "participant"), 4000, self.got_cast)
        self.app.redraw()

    def got_cast(self, ok: bool, text: str, again: bool = True) -> None:
        if ok:
            try: cast = sp.parse_cast(text)
            except ValueError: cast = None
            if cast and len(cast.get("participants", [])) >= 2: return self.cast_ready(cast)
            if again:   # (2026-12-08: once its JSON broke off; asked again)
                self.one("casting", sp.cast_system(), sp.cast_request(self.claim, "participant"), 4000,
                         lambda ok2, t2: self.got_cast(ok2, t2, False))
                return
        self.busy, self.phase, self.note = "", "topics", "Nobody could be found for that one: try another claim"
        self.app.redraw()

    def cast_ready(self, cast: dict) -> None:
        cast["participants"] = cast["participants"][:2]
        g = sp.Game(cast, "participant", sp.NEUTRAL_LINE)
        self.game, self.claim = g, cast.get("claim") or self.claim
        used: set = set()
        self.voice = {sp.FACILITATOR: voiceover.VOICE}
        for n, c in g.cards.items():
            pick = next((v for v in VOICES.get(str(c.get("voice", "")).lower(), VOICES["woman"] + VOICES["man"]) if v not in used),
                        VOICES["man"][-1])
            used.add(pick)
            self.voice[n] = pick
        self.file = os.path.join(self.app.data, "sessions", time.strftime("spectrum-%Y-%m-%d-%H%M%S.json"))
        self.app.logm("spectrum: cast %s" % ", ".join("%s on %s" % (n, c["line"]) for n, c in g.cards.items()))
        self.busy, self.phase = "", "lines"
        self.save()
        self.ask_next()   # (the facilitator's opening: the claim and the countdown)
        self.app.redraw()

    def stand(self, i: int) -> None:
        """The user stepped onto line I: the game begins."""
        g = self.game
        if not g or self.phase != "lines" or any(s.get("who") == sp.PLAYER for s in g.said): return
        if not any(s.get("who") for s in g.said): return   # (not before the countdown)
        g.where[sp.PLAYER], g.paths[sp.PLAYER] = i, [i]
        g.stepped()
        self.phase = "talk"
        self.app.logm("spectrum: the user stands on %s" % sp.LINES[i])
        self.save()
        if not self.speaking: self.ask_next()
        self.app.redraw()

    def ask_next(self) -> None:
        """Whose turn it is now: the user's (wait for them), an agent's (its answer, asked for ahead or now), or the end."""
        g = self.game
        if not g: return
        if self.phase == "lines" and any(s.get("who") for s in g.said): return   # (the countdown is done: waiting for a tap)
        if g.over: return self.ask_coach()
        who, direction = g.next()
        if g.over: return self.ask_coach()
        if g.user_turn(who):
            self.yours, self.busy = True, ""
            self.app.logm("spectrum: the user's turn")
            self.app.redraw(); return
        self.yours = False
        key = len(g.said)
        if not (self.pre and self.pre["key"] == key and self.pre["who"] == who): self.agent(who, direction, key)
        if self.pre["status"] == "done": self.deliver()
        else:
            self.waiting, self.busy = True, "%s is thinking…" % ("The facilitator" if who == sp.FACILITATOR else who)
            self.app.redraw()

    def system_for(self, who: str) -> str:
        g = self.game
        if who == sp.FACILITATOR: return sp.facilitator_system(list(g.cards), "participant")
        return sp.participant_system(g.cards[who], [x for x in g.people() if x != who])

    def agent(self, who: str, direction: str, key: int, again: str = "") -> None:
        """WHO's next turn asked for (self.pre); AGAIN: a note added when it stepped out of the game."""
        g = self.game
        if self.pre and self.pre is not None and self.pre.get("status") == "running" and not again: self.drop_pre()
        user = sp.turn_request(g.claim, g.where, g.said, direction) + (("\n\n" + again) if again else "")
        p = {"key": key, "who": who, "direction": direction, "text": "", "status": "running", "again": again}
        self.pre = p
        gen = self.gen

        def on(what, v):
            if gen != self.gen or self.pre is not p: return
            if what == "text": p["text"] += v
            elif what in ("done", "err", "stopped"):
                t = p["text"]
                if what == "done" and not again and (sp.refused(t) or not sp.parse_turn(t, who, g.people()).get("text")):
                    self.app.logm("spectrum: %s stepped out of the game; asked again" % who)
                    return self.agent(who, direction, key, sp.STAY)
                p["status"] = "done" if what == "done" and t.strip() else "err"
                if what == "err": p["text"] = str(v)
                if self.waiting: self.deliver()
        p["job"] = self.app.llm_turn({"model": MODEL, "system": self.system_for(who), "effort": "none", "max_tokens": 600,
                                      "messages": [{"role": "user", "content": user}]}, on)

    def deliver(self) -> None:
        """The awaited turn has come: kept, shown, said; the one after it asked for ahead."""
        g, p = self.game, self.pre
        self.waiting, self.pre = False, None
        if p["status"] != "done":
            self.busy, self.note = "", "%s didn't answer (%s): hold to talk, or Wrap up" % (p["who"], p["text"][:80])
            self.yours = True
            self.app.redraw(); return
        s = sp.parse_turn(p["text"], p["who"], g.people())
        if p["who"] == sp.FACILITATOR and not s.get("to"): s["to"] = sp.addressed(s.get("text", ""), g.people())   # (before "Player, …" goes)
        if not s.get("to"): s.pop("to", None)
        s["text"] = sp.spoken(s.get("text", ""))
        g.add(s)
        mv = " and steps to %s" % sp.LINES[s["move"]] if "move" in s else ""
        self.app.logm("spectrum: %s speaks (%d words)%s" % ("the facilitator" if p["who"] == sp.FACILITATOR else "a participant",
                                                            len(s.get("text", "").split()), mv))
        self.busy = ""
        self.save()
        self.prefetch()
        self.say(p["who"], s.get("text", ""), self.ask_next)
        self.app.redraw()

    def prefetch(self) -> None:
        """While a turn is being said, the next agent's turn is asked for (the e-ink and the voice both take seconds)."""
        g = self.game
        if not g or g.over or self.phase == "lines" and len([s for s in g.said if s.get("who")]) <= 1: return
        snap = (g.closing, g.closed_at, g.over)
        who, direction = g.next()
        g.closing, g.closed_at, g.over = snap   # (only looking ahead: the game moves on when the turn is taken)
        if who and not g.user_turn(who) and direction: self.agent(who, direction, len(g.said))

    def user_said(self, text: str) -> None:
        """The user's words, said or typed, at any moment: a turn of theirs (a step said aloud counts)."""
        g = self.game
        self.hush()
        if self.phase == "topics": self.choose(text); return
        if not g or self.phase != "talk": return
        s = sp.parse_turn(text, sp.PLAYER, g.people())
        to = sp.vocative(text, list(g.cards) + [sp.FACILITATOR])
        if to and to != sp.FACILITATOR: s["to"] = to
        else: s.pop("to", None)
        g.add(s)
        self.yours = False
        self.app.logm("spectrum: the user speaks (%d words)%s" % (len(text.split()), " and steps to %s" % sp.LINES[s["move"]] if "move" in s else ""))
        self.save()
        self.ask_next()
        self.app.redraw()

    def wrap(self) -> None:
        g = self.game
        if not g or g.closing or self.phase != "talk": return
        g.closing, g.closed_at = True, len([s for s in g.said if s.get("who")])
        g.said.append({"who": "", "text": "The user asked to wrap up."})
        self.app.logm("spectrum: wrap up")
        if self.pre and not self.waiting: self.drop_pre()
        if not self.speaking and not self.waiting and not self.yours: self.ask_next()
        elif self.yours: self.ask_next()
        self.app.redraw()

    def ask_coach(self) -> None:
        g = self.game
        self.phase, self.busy, self.yours = "coach", "The coach is looking back over it…", False
        self.drop_pre()
        self.app.logm("spectrum: the game is over; the coach")
        self.one("coach", sp.coach_system(), sp.coach_request(g.claim, "participant", g.cast, g.said, g.paths), 1800, self.got_coach)
        self.app.redraw()

    def got_coach(self, ok: bool, text: str) -> None:
        self.busy = ""
        if not ok: self.coach = "The coach couldn't be reached (%s)." % text
        else:
            m = re.search(r"^\W*APORIA:\s*(.+)$", text, re.M)
            self.gap = " ".join(m.group(1).split()) if m else ""
            self.coach = re.sub(r"[*_#`]+", "", text[:m.start()] if m else text).strip()
            self.say(sp.FACILITATOR, self.coach, lambda: None)
        self.app.logm("spectrum: the coach's debrief (%d words)%s" % (len(self.coach.split()), ", an aporia" if self.gap else ""))
        self.save()
        self.app.redraw()

    def one(self, what: str, system: str, user: str, max_tokens: int, done) -> None:
        """A single request (the welcome, the casting, the coach): DONE(ok, text) on the loop."""
        buf: list[str] = []
        gen = self.gen

        def on(w, v):
            if w == "text": buf.append(v)
            elif w in ("done", "err", "stopped"):
                if what != "coach" and gen != self.gen: return
                done(w == "done" and bool("".join(buf).strip()), "".join(buf) if w == "done" else str(v))
        self.app.llm_turn({"model": MODEL, "system": system, "effort": "none", "max_tokens": max_tokens,
                           "messages": [{"role": "user", "content": user}]}, on)

    def drop_pre(self) -> None:
        if self.pre and self.pre.get("job") and self.pre["status"] == "running":
            try: self.app.cancel(self.pre["job"])
            except Exception: pass
        self.pre, self.waiting = None, False

    def save(self) -> None:
        g = self.game
        if not self.file or not g: return
        os.makedirs(os.path.dirname(self.file), exist_ok=True)
        with open(self.file, "w", encoding="utf-8") as f:
            json.dump({"claim": g.claim, "cast": g.cast, "said": g.said, "paths": g.paths, "coach": self.coach,
                       "aporia": self.gap}, f, ensure_ascii=False, indent=1)

    # ---- the voices ----

    def vo(self, who: str) -> voiceover.VoiceOver:
        v = self.voice.get(who, voiceover.VOICE)
        if v not in self.vos: self.vos[v] = voiceover.VoiceOver(self.app, v)
        return self.vos[v]

    def say(self, who: str, text: str, then) -> None:
        """TEXT said in WHO's voice, a sentence at a time; THEN() after (at once when it can't be heard)."""
        ss = sentences(text)
        gen = self.gen
        quiet = max(1.0, PACE * len(text.split()))   # (no voice: time to read it)
        if not ss or self.app.preview: self.app.after(quiet, lambda: gen == self.gen and then()); return
        vo = self.vo(who)
        self.speaking = who
        vo.prepare(ss, lambda k, n: None, lambda ok, why: None)

        def nxt(k):
            if gen != self.gen: return
            if k >= len(ss):
                self.speaking = ""
                then(); return
            if vo.ready(ss[k]) and not vo.have(ss[k]) or vo.why:   # (the voice failed: the words are on the screen)
                self.speaking = ""
                rest = " ".join(ss[k:])
                self.app.after(max(1.0, PACE * len(rest.split())), lambda: gen == self.gen and then()); return
            if not vo.ready(ss[k]): self.app.after(0.3, lambda: nxt(k)); return
            vo.say(ss[k], lambda: nxt(k + 1))
        nxt(0)

    def hush(self) -> None:
        """What's being said stops (the user talks, types, or leaves); the game goes on from where it is."""
        self.gen += 1
        for vo in self.vos.values(): vo.stop()
        self.speaking = ""
        if self.pre and self.pre["status"] == "running": self.drop_pre()
        self.waiting = False

    # ---- what's on the screen ----

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        right = ("Wrap up", HOT_WRAP) if self.phase == "talk" and self.game and not self.game.closing else (None, 0)
        d.header("Spectrum", right[0], right[1])
        y = HEADER_H + 20
        if self.phase == "topics": self.draw_topics(d, y)
        elif self.phase == "coach": self.draw_coach(d, y)
        else:
            y = d.text_wrap(BOLD, 12.5, MARGIN, y, W, 3, 0, LEFT, BLACK, "“%s”" % self.claim) + 10
            if self.phase == "casting": d.text_wrap(SANS, 11, MARGIN, y + 30, W, 0, 0, LEFT, GRAY, self.busy)
            elif self.phase == "lines": self.draw_lines(d, y)
            else: self.draw_talk(d, y)
        if self.phase in ("topics", "talk") and not self.typing: self.draw_mic(d)
        if self.typing: self.draw_editor(d)

    def draw_topics(self, d: Draw, y: float) -> None:
        if not self.welcome:
            d.text_wrap(SANS, 11, MARGIN, y + 20, W, 0, 0, LEFT, GRAY, self.busy or self.note)
            return
        y = d.text_wrap(SANS, 10.5, MARGIN, y, W, 7, 0, LEFT, DARK, self.welcome["say"]) + 24
        for i, c in enumerate(self.welcome["claims"]):
            n, lh = min(3, self.app.text_lines(BOLD, 12, W - 60, c)), self.app.line_h(BOLD, 12)
            h = 36 + n * lh
            d.round_frame(MARGIN, y, W, h, 22, 3, BLACK)
            d.text_wrap(BOLD, 12, MARGIN + 30, y + 18, W - 60, 3, 0, LEFT, BLACK, c)
            d.hot(HOT_CLAIM0 + i, MARGIN, y, W, h, 22)
            y += h + 18
        d.text_wrap(SANS, 10, MARGIN, y + 6, W, 2, 0, LEFT, GRAY, self.note or "Or hold the button and say a claim of your own.")

    def draw_lines(self, d: Draw, y: float) -> None:
        g = self.game
        counted = any(s.get("who") for s in g.said)
        d.text_box(SEMI, 10, MARGIN, y, W, 34, LEFT, GRAY, "Tap the line you stand on" if counted else "The facilitator is reading the claim…")
        y += 46
        rh = min(92.0, (MIC_Y + MIC_H - y - 7 * 12) / 7)
        for i in range(len(sp.LINES) - 1, -1, -1):   # (Strongly agree at the top)
            who = [("You" if n == sp.PLAYER else n) for n, k in g.where.items() if k == i and (n != sp.PLAYER or len(g.paths.get(n, [])) > 0 and self.phase != "lines")]
            mine = sp.PLAYER in g.where and g.where[sp.PLAYER] == i and self.phase != "lines"
            d.round_frame(MARGIN, y, W, rh, 18, 3 if i != sp.NEUTRAL_LINE else 4, BLACK)
            if mine: d.round_rect(MARGIN, y, W, rh, 18, BLACK)
            d.text_box(BOLD if i == sp.NEUTRAL_LINE else SANS, 11, MARGIN + 26, y, W / 2, rh, LEFT, WHITE if mine else BLACK, sp.LINES[i])
            if who: d.text_box(SEMI, 10, MARGIN + W / 2, y, W / 2 - 26, rh, slate.RIGHT if hasattr(slate, "RIGHT") else LEFT,
                               WHITE if mine else DARK, ", ".join(who))
            if counted: d.hot(HOT_LINE0 + i, MARGIN, y, W, rh, 18)
            y += rh + 12

    def standing_line(self) -> str:
        g = self.game
        return "   ".join("%s: %s" % ("You" if n == sp.PLAYER else n, sp.LINES[i]) for n, i in g.where.items())

    def draw_talk(self, d: Draw, y: float) -> None:
        d.text_wrap(SANS, 9, MARGIN, y, W, 2, 0, LEFT, GRAY, self.standing_line())
        y += 44
        d.hline(MARGIN, DW - MARGIN, y, 1.5, LIGHT)
        self.draw_messages(d, y + 14, (slate.KB_TOP - 150) if self.typing else (MIC_Y - 54))

    def draw_messages(self, d: Draw, top: float, bottom: float) -> None:
        """The newest turns that fit, bottom up: each with its speaker's name; the user's grey and indented."""
        a = self.app
        ms = [(s["who"], s.get("text", ""), s.get("move")) for s in self.game.said if s.get("who") and s.get("text")]
        y = bottom
        name_h = 30.0
        rows = []
        for who, t, mv in reversed(ms):
            you = who == sp.PLAYER
            x, w, pt, g = (MARGIN + 60, W - 60, 10.5, DARK) if you else (MARGIN, W, 11, BLACK)
            label = ("You" if you else who) + ("  · steps to %s" % sp.LINES[mv] if mv is not None else "")
            lh = a.line_h(SANS, pt)
            n = a.text_lines(SANS, pt, w, t)
            h = n * lh + name_h
            if y - h < top:
                k = int((y - top - name_h) // lh)
                if k > 0: rows.append((x, y - k * lh - name_h, w, pt, g, t, k, n, label))
                break
            y -= h
            rows.append((x, y, w, pt, g, t, 0, n, label))
            y -= 20
        for x, yy, w, pt, g, t, k, n, label in rows:
            d.text_box(SEMI, 9, x, yy, w, name_h, LEFT, GRAY, label)
            if k:
                lh = a.line_h(SANS, pt)
                with d.clip(0, yy + name_h, DW, k * lh):
                    d.text_wrap(SANS, pt, x, yy + name_h - (n - k) * lh, w, 0, 0, LEFT, g, t)
            else: d.text_wrap(SANS, pt, x, yy + name_h, w, 0, 0, LEFT, g, t)

    def draw_mic(self, d: Draw) -> None:
        if self.phase == "topics" and not self.welcome: return
        words = {"idle": "Your turn: hold to talk" if self.yours else "Hold to talk",
                 "starting": "Wait for the beep…", "listening": "Listening… let go to send", "hearing": "Hearing you…"}[self.state]
        x, w = MARGIN + 130, W - 130
        on = self.state in ("starting", "listening") or (self.yours and self.state == "idle")
        d.round_rect(x, MIC_Y, w, MIC_H, MIC_H / 2, BLACK if on else WHITE)
        d.round_frame(x, MIC_Y, w, MIC_H, MIC_H / 2, 3, BLACK)
        d.text_box(BOLD, 12, x, MIC_Y, w, MIC_H, CENTRE, WHITE if on else BLACK, words)
        d.hot(HOT_MIC, x, MIC_Y, w, MIC_H, MIC_H / 2)
        d.small_button(HOT_TYPE, MARGIN, MIC_Y + (MIC_H - 64) / 2, 110, 64, "Type")
        status = self.note or self.busy or (("%s is speaking" % ("The facilitator" if self.speaking == sp.FACILITATOR else self.speaking))
                                             if self.speaking and self.phase == "talk" else "")
        if status: d.text_box(SANS, 9, MARGIN, MIC_Y + MIC_H + 8, W, 30, CENTRE, GRAY, status)

    def draw_editor(self, d: Draw) -> None:
        ey = slate.KB_TOP - 130
        d.round_frame(MARGIN - 10, ey - 10, W + 20, 104, 14, 2.5, BLACK)
        with d.when("empty"): d.text(SANS, 11, MARGIN, ey + 24, LIGHT, "Type, then Enter")
        d.editor("spectrum-say", MARGIN, W, 11, ey, ey + 84, ey + 84, kb=True, single=1)

    def draw_coach(self, d: Draw, y: float) -> None:
        a, g = self.app, self.game
        y = d.text_wrap(BOLD, 12, MARGIN, y, W, 2, 0, LEFT, BLACK, "“%s”" % g.claim) + 10
        for n, p in g.paths.items():
            d.text_wrap(SANS, 9.5, MARGIN, y, W, 1, 0, LEFT, DARK, "%s: %s" % ("You" if n == sp.PLAYER else n, " → ".join(sp.LINES[i] for i in p)))
            y += 32
        y += 8
        d.hline(MARGIN, DW - MARGIN, y, 1.5, LIGHT)
        y += 16
        foot = DH - 130
        if not self.coach:
            d.text_wrap(SANS, 11, MARGIN, y + 10, W, 0, 0, LEFT, GRAY, self.busy)
            return
        lh = a.line_h(SANS, 10.5)
        n = a.text_lines(SANS, 10.5, W, self.coach)
        rows = int((foot - 20 - y) // lh)
        self.scroll = max(0, min(self.scroll, n - rows))
        with d.clip(0, y, DW, rows * lh):
            d.text_wrap(SANS, 10.5, MARGIN, y - self.scroll * lh, W, 0, 0, LEFT, BLACK, self.coach)
        if n > rows: d.text_box(SANS, 8.5, MARGIN, y + rows * lh, W, 22, slate.RIGHT if hasattr(slate, "RIGHT") else LEFT, GRAY,
                                "swipe up for more" if self.scroll < n - rows else "")
        bw = (W - 20) / 2
        if self.gap:
            if self.sent: d.text_box(SANS, 10, MARGIN, foot + 10, bw, 84, CENTRE, GRAY, "In the Academy")
            else: d.button(HOT_ACADEMY, MARGIN, foot + 10, bw, 84, "To the Academy")
        d.button(HOT_AGAIN, MARGIN + bw + 20, foot + 10, bw, 84, "Play again", 1)

    # ---- taps and the finger ----

    def tap(self, hot: int, e: Ev) -> None:
        a = self.app
        if hot == HOT_TYPE: self.typing = True; a.redraw(); return
        if hot == HOT_WRAP: self.wrap(); return
        if HOT_CLAIM0 <= hot < HOT_CLAIM0 + 3 and self.welcome and self.phase == "topics":
            self.choose(self.welcome["claims"][hot - HOT_CLAIM0]); return
        if HOT_LINE0 <= hot < HOT_LINE0 + len(sp.LINES): self.stand(hot - HOT_LINE0); return
        if hot == HOT_ACADEMY and self.gap and not self.sent:
            a.hand(ACADEMY, {"kind": "question", "q": self.gap, "from": "agora", "mode": "spectrum"})
            self.sent = True
            a.logm("agora: an aporia to the Academy (spectrum)")
            a.toast("In the Academy: Plato has your question")
            a.redraw(); return
        if hot == HOT_AGAIN: self.again(); return

    def again(self) -> None:
        self.hush()
        self.reset()
        self.app.logm("spectrum: play again")
        self.ask_topics()
        self.app.redraw()

    def on_mic(self, e: Ev) -> bool:
        return MARGIN + 130 <= e.x <= DW - MARGIN and MIC_Y <= e.y <= MIC_Y + MIC_H and self.phase in ("topics", "talk")

    def other(self, e: Ev) -> None:
        a = self.app
        if e.type == "enter":
            t = " ".join((e.text or "").split())
            self.typing = False
            a.keyboard(False)
            if t: self.user_said(t)
            else: a.redraw()
            return
        if e.type == "kb":
            if not getattr(e, "kb", True) and self.typing: self.typing = False
            a.redraw(); return
        if e.type == "swipe" and self.phase == "coach":
            self.scroll += 8 if e.dir == "u" else -8 if e.dir == "d" else 0
            a.redraw(); return
        if self.typing: return
        if e.type == "down" and self.on_mic(e) and self.state == "idle": self.listen()
        elif e.type == "up" and self.state in ("starting", "listening"): a.record_stop()

    # ---- listening ----

    def listen(self) -> None:
        m = self.app.mic()
        if m < 2:
            self.note = "Connect your headset to talk (or tap Type)" if m == 1 else "No microphone here: tap Type"
            self.app.redraw(); return
        self.hush()
        self.note, self.state = "", "starting"
        g = self.gen

        def on(what, v):
            if what == "rec": self.state = "listening"; self.app.redraw()
            elif what == "done":
                if float(v or 0) < 0.6: self.state, self.note = "idle", "That was too short: hold while you talk"; self.app.redraw(); return
                self.state = "hearing"; self.app.redraw()
                self.app.transcribe(self.wav, lambda ok, text, *r: self.heard(ok, text))
            elif what == "err": self.state, self.note = "idle", str(v); self.app.redraw()
        self.app.record(self.wav, on, max_s=180)
        self.app.redraw()

    def heard(self, ok: bool, text: str) -> None:
        self.state = "idle"
        t = " ".join((text or "").split())
        if not ok or not t:
            self.note = text if not ok else "I didn't catch that. Try again?"
            self.app.redraw(); return
        self.user_said(t)

    def back(self) -> None:
        self.hush()
        self.drop_pre()
        if self.state in ("starting", "listening"):
            try: self.app.record_stop()
            except Exception: pass
        self.app.keyboard(False)
        self.save()
        self.app.pop()
