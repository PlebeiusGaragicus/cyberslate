"""
square.py — Street Epistemology in Debate, played as Peter Boghossian's Spectrum game, by voice (2026-12-08; the
game and its prompts: spectrum.py). The user: "the user should play against a pretend participant and there should
be an AI facilitator … the agent facilitator should probably come up with a few possibility subjects"; then "play with
one other participant instead of two", push to talk "with the visual glyph" as in the other apps, no typing ("the act
of speaking out loud is so important"), and the name stays Street Epistemology.

How it goes, on one screen:
  topics   the facilitator welcomes the user (said aloud) and offers three claims as cards; tap one, or hold the
           glyph, say your own, Send
  lines    the facilitator reads the claim and counts down; the seven lines; tap yours
  casting  one everyday person is cast (spectrum.cast_one_request): on Neutral or across from the user, with the
           reasons and blind spots such a person really has; the lines show both of you until the facilitator begins
  talk     the facilitator asks, the participant answers and asks; "Your turn" when someone asks you. Hold the glyph
           to talk at any time (what's being said stops); each hold's words wait, grey, until Send. A name first
           ("Dolores, …") asks that person; "I'm stepping to Neutral" moves you. Wrap up (the header) closes it.
  coach    the coach's debrief, said aloud, with each one's path across the lines; a gap the user found goes To the
           Academy (on their tap, as Debate's aporia does); Play again.
The screen and its voices are stage.py's (one person's words at a time, the sentence being said underlined, the
speed in the header, the mic opened ahead for the user's turn). Each agent's turn is one request (the Studio's default
model) with its own prompt and walls; the next one is asked for (its words and their audio) while this one is said.
Voices: the facilitator and the coach bm_george, the participant a woman's or a man's kokoro voice, as cast.

Data (app.data): sessions/spectrum-YYYY-MM-DD-HHMMSS.json, the whole game as it goes: claim, cast (the card), said,
paths, coach. The voices' audio is kept in vo/ (voiceover.py).
"""
import json
import os
import re
import time

import slate
from slate import BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, LEFT, LIGHT, MARGIN, PALE, RIGHT, SANS, SEMI, WHITE, Draw, Ev

import skills
import spectrum as sp
import stage

SPECTRUM_DIMS = (("method", "Method"), ("reflection", "Reflect"), ("depth", "Depth"), ("calibration", "Calib"))

HOT_ACADEMY, HOT_AGAIN, HOT_CLAIM0, HOT_LINE0 = 11, 12, 20, 30
W = DW - 2 * MARGIN
ACADEMY = "academy"
VOICES = {"woman": ["af_heart", "bf_emma"], "man": ["am_michael", "bm_lewis"]}   # (the Studio's kokoro voices)
FACILITATOR_VOICE = "bm_george"   # (kokoro: ~1 s a sentence; Micah v1, cloned, ~3 s: too slow between turns, 2026-12-09)


class Square(stage.Stage):
    """One game of Street Epistemology (the Spectrum game): the user on a line, one cast participant, a facilitator, a coach."""
    name = "debate_spectrum"
    title = "Street Epistemology"

    def __init__(self, app) -> None:
        super().__init__(app)
        self.reset()

    def reset(self) -> None:
        """A new game, from the welcome."""
        self.stage_reset()
        self.phase = "topics"     # topics · lines · casting · placed · talk · coach
        self.welcome: dict = {}   # {"say", "claims"}
        self.claim = ""
        self.player_line = -1     # the line the user stepped onto
        self.opening = ""         # the facilitator's countdown, said when the claim is chosen
        self.game: "sp.Game | None" = None
        self.pre: "dict | None" = None   # the next agent's turn, asked for ahead: {"key", "who", "direction", "text", "status", "job", "again"}
        self.waiting = False      # the game waits for self.pre
        self.coach = ""
        self.stance = ""
        self.scores: "dict[str, int]" = {}
        self.gap = ""             # the coach's APORIA line
        self.sent_ = False
        self.file = ""

    @property
    def right_label(self) -> str:   # (Wrap up while the game is on)
        return "Wrap up" if self.phase == "talk" and self.game and not self.game.closing else ""

    def right_tap(self) -> None: self.wrap()

    def name_of(self, who: str) -> str:
        return {sp.FACILITATOR: "The facilitator", sp.PLAYER: "You", "Coach": "The coach"}.get(who, who)

    # ---- the flow ----

    def enter(self) -> None:
        if self.phase == "topics" and not self.welcome and not self.busy: self.ask_topics()

    def ask_topics(self) -> None:
        self.busy = "The facilitator is coming over…"
        self.request(sp.FACILITATOR, sp.topics_system(), "(A person has just walked up. Welcome them.)", self.got_topics, 1200, voiced=False)

    def got_topics(self, ok: bool, text: str) -> None:
        if not ok: self.busy, self.note = "", "The facilitator didn't come: %s" % text; self.app.redraw(); return
        try: self.welcome = sp.parse_topics(text)
        except ValueError: self.busy, self.note = "", "The facilitator lost their words: go back and try again"; self.app.redraw(); return
        self.busy = ""
        self.app.logm("spectrum: welcome, %d claims" % len(self.welcome["claims"]))
        self.say(sp.FACILITATOR, self.welcome["say"], self.your_turn)   # (then the glyph: a claim of your own, or tap one)
        self.app.redraw()

    def choose(self, claim: str) -> None:
        """The claim the game is about: a card tapped, or the user's own words."""
        self.hush()
        self.claim, self.phase, self.busy = claim, "lines", ""
        self.opening = "The claim is: %s Three, two, one: step onto the line where you stand." % claim.rstrip() \
            if claim.rstrip()[-1:] in ".!?" else "The claim is: %s. Three, two, one: step onto the line where you stand." % claim.rstrip()
        self.app.logm("spectrum: the claim chosen (%d words)" % len(claim.split()))
        self.say(sp.FACILITATOR, self.opening, lambda: None)
        self.app.redraw()

    def cast(self, again: bool = True) -> None:
        self.request("", sp.cast_system(), sp.cast_one_request(self.claim, self.player_line),
                     lambda ok, t: self.got_cast(ok, t, again), 2500, voiced=False)

    def got_cast(self, ok: bool, text: str, again: bool = True) -> None:
        if ok:
            try: cast = sp.parse_cast(text)
            except ValueError: cast = None
            if cast and cast.get("participants"): return self.cast_ready(cast)
            if again: self.cast(False); return   # (2026-12-08: once its JSON broke off; asked again)
        self.busy, self.phase, self.note = "", "topics", "Nobody stepped up for that one: try another claim"
        self.app.redraw()

    def cast_ready(self, cast: dict) -> None:
        cast = sp.opposite(cast, self.player_line)
        g = sp.Game(cast, "participant", self.player_line)
        self.game, self.claim = g, cast.get("claim") or self.claim
        used: set = set()
        self.voice = {sp.FACILITATOR: FACILITATOR_VOICE, "Coach": FACILITATOR_VOICE}
        for n, c in g.cards.items():
            pick = next((v for v in VOICES.get(str(c.get("voice", "")).lower(), VOICES["woman"] + VOICES["man"]) if v not in used and v != FACILITATOR_VOICE),
                        VOICES["man"][-1])
            used.add(pick)
            self.voice[n] = pick
        self.file = os.path.join(self.app.data, "sessions", time.strftime("spectrum-%Y-%m-%d-%H%M%S.json"))
        self.app.logm("spectrum: cast %s" % ", ".join("%s on %s" % (n, c["line"]) for n, c in g.cards.items()))
        g.said.append({"who": sp.FACILITATOR, "text": self.opening})
        g.stepped()
        self.busy, self.phase = "", "placed"   # (the lines, both on them, until the facilitator begins)
        self.save()
        self.ask_next()
        self.app.redraw()

    def stand(self, i: int) -> None:
        """The user stepped onto line I: the other one is cast to stand on Neutral or across from them."""
        if self.phase != "lines": return
        self.player_line, self.phase, self.busy = i, "casting", "Someone is stepping into the square…"
        self.app.logm("spectrum: the user stands on %s" % sp.LINES[i])
        self.cast()
        self.app.redraw()

    def ask_next(self) -> None:
        """Whose turn it is now: the user's (wait for them), an agent's (its answer, asked for ahead or now), or the end."""
        g = self.game
        if not g: return
        if g.over: return self.ask_coach()
        who, direction = g.next()
        if g.over: return self.ask_coach()
        if g.user_turn(who):
            self.busy = ""
            self.app.logm("spectrum: the user's turn")
            self.your_turn()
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
        user = sp.turn_request(g.claim, g.where, g.said, direction, g.commitments.render()) + (("\n\n" + again) if again else "")
        p = {"key": key, "who": who, "direction": direction, "text": "", "status": "running", "again": again}
        self.pre = p
        gen = self.gen

        def done(ok: bool, t: str) -> None:
            if gen != self.gen or self.pre is not p: return
            if ok and not again and (sp.refused(t) or not sp.parse_turn(t, who, g.people()).get("text")):
                self.app.logm("spectrum: %s stepped out of the game; asked again" % who)
                return self.agent(who, direction, key, sp.STAY)
            p["status"], p["text"] = ("done" if ok else "err"), t
            if ok: self.ahead(who, self.speech(p))   # (every sentence's audio, before its turn comes)
            if self.waiting: self.deliver()
        p["job"] = self.request(who, self.system_for(who), user, done, 600)

    def deliver(self) -> None:
        """The awaited turn has come: kept, shown, said; the one after it asked for ahead."""
        g, p = self.game, self.pre
        self.waiting, self.pre = False, None
        if p["status"] != "done":
            self.busy, self.note = "", "%s didn't answer (%s): hold to talk, or Wrap up" % (p["who"], p["text"][:80])
            self.yours = True
            self.app.redraw(); return
        s = self.turn_of(p)
        g.add(s)
        if self.phase == "placed": self.phase = "talk"
        mv = " and steps to %s" % sp.LINES[s["move"]] if "move" in s else ""
        self.app.logm("spectrum: %s speaks (%d words)%s" % ("the facilitator" if p["who"] == sp.FACILITATOR else "a participant",
                                                            len(s.get("text", "").split()), mv))
        self.busy = ""
        self.save()
        self.prefetch()
        self.say(p["who"], s.get("text", ""), self.ask_next)
        self.app.redraw()

    def turn_of(self, p: dict) -> "sp.Said":
        """A model's turn as it is kept and said: its tags taken out, whom it addressed, "Player, …" not said."""
        g = self.game
        s = sp.parse_turn(p["text"], p["who"], g.people())
        if p["who"] == sp.FACILITATOR and not s.get("to"): s["to"] = sp.addressed(s.get("text", ""), g.people())
        if not s.get("to"): s.pop("to", None)
        s["text"] = sp.spoken(s.get("text", ""))
        return s

    def speech(self, p: dict) -> str:
        return sp.spoken(sp.parse_turn(p["text"], p["who"], self.game.people()).get("text", ""))

    def prefetch(self) -> None:
        """While a turn is being said, the next agent's turn is asked for (the e-ink and the voice both take seconds)."""
        g = self.game
        if not g or g.over: return
        snap = (g.closing, g.closed_at, g.over)
        who, direction = g.next()
        g.closing, g.closed_at, g.over = snap   # (only looking ahead: the game moves on when the turn is taken)
        if who and not g.user_turn(who) and direction: self.agent(who, direction, len(g.said))

    def sent(self, text: str) -> None:
        """The user's words, sent, at any moment: a turn of theirs (a step said aloud counts)."""
        g = self.game
        self.hush()
        if self.phase == "topics": self.choose(text); return
        if not g or self.phase not in ("talk", "placed"): return
        if self.phase == "placed": self.phase = "talk"
        s = sp.parse_turn(text, sp.PLAYER, g.people())
        to = sp.vocative(text, list(g.cards) + [sp.FACILITATOR])
        if to and to != sp.FACILITATOR: s["to"] = to
        else: s.pop("to", None)
        g.add(s)
        self.yours = False
        self.show(sp.PLAYER, s.get("text", ""))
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
        self.request("Coach", sp.coach_system(), sp.coach_request(g.claim, "participant", g.cast, g.said, g.paths), self.got_coach, 1800)
        self.app.redraw()

    def got_coach(self, ok: bool, text: str) -> None:
        self.busy = ""
        if not ok: self.coach = "The coach couldn't be reached (%s)." % text
        else:
            tags, body = skills.parse_diag_headers(text)
            self.gap = " ".join((tags.get("aporia") or "").split())
            st = (tags.get("stance") or "").strip().lower()
            self.stance = next((x for x in ("evaluativist", "multiplist", "absolutist") if x in st), "")
            self.scores = skills.parse_kv_scores(tags.get("scores", ""), ("method", "reflection", "depth", "calibration"), 1, 4)
            self.coach = re.sub(r"[*_#`]+", "", body).strip()
            self.say("Coach", self.coach, lambda: None)
            try:
                g = self.game
                skills.SkillStore(self.app.data).record_spectrum(
                    g.claim if g else self.claim, self.scores, self.stance, self.gap
                )
            except Exception:
                pass
        self.app.logm("spectrum: the coach's debrief (%d words)%s%s" % (
            len(self.coach.split()), ", an aporia" if self.gap else "",
            ", stance=%s" % self.stance if self.stance else "",
        ))
        self.save()
        self.app.redraw()

    def drop_pre(self) -> None:
        if self.pre and self.pre.get("job") and self.pre["status"] == "running":
            try: self.app.cancel(self.pre["job"])
            except Exception: pass
        self.pre, self.waiting = None, False

    def hush(self) -> None:
        """What's being said stops (the user talks, or leaves); a turn asked for ahead is dropped."""
        super().hush()
        if self.pre and self.pre["status"] == "running": self.drop_pre()
        self.waiting = False

    def save(self) -> None:
        g = self.game
        if not self.file or not g: return
        os.makedirs(os.path.dirname(self.file), exist_ok=True)
        with open(self.file, "w", encoding="utf-8") as f:
            json.dump({"claim": g.claim, "cast": g.cast, "said": g.said, "paths": g.paths,
                       "commitments": g.commitments.to_dict(), "scores": self.scores, "stance": self.stance,
                       "coach": self.coach, "aporia": self.gap}, f, ensure_ascii=False, indent=1)

    # ---- what's on the screen ----

    def foot(self) -> str:
        if self.phase == "topics": return "ptt" if self.welcome else ""
        if self.phase == "talk": return "ptt"
        if self.phase == "coach": return "end" if self.coach else ""
        return ""

    def draw_top(self, d: Draw, top: float) -> float:
        if self.phase not in ("talk", "coach") or not self.game: return top
        g = self.game
        y = d.text_wrap(BOLD, 11.5, MARGIN, top, W, 2, 0, LEFT, BLACK, "\u201c%s\u201d" % self.claim) + 6
        if self.phase == "coach":
            for n, p in g.paths.items():
                d.text_wrap(SANS, 9, MARGIN, y, W, 1, 0, LEFT, DARK, "%s: %s" % ("You" if n == sp.PLAYER else n, " \u2192 ".join(sp.LINES[i] for i in p)))
                y += 30
            if self.scores:
                pw = (W - 24.0) / 4.0
                for idx, (k, lbl) in enumerate(SPECTRUM_DIMS):
                    px = MARGIN + idx * (pw + 8.0)
                    v = self.scores.get(k, 0)
                    d.round_rect(px, y + 4, pw, 58, 12, PALE if v < 3 else WHITE)
                    d.round_frame(px, y + 4, pw, 58, 12, 1.5, BLACK if v >= 3 else GRAY)
                    d.text_box(SEMI, 8.0, px + 4, y + 8, pw - 8, 22, CENTRE, GRAY, lbl)
                    d.text_box(BOLD, 9.2, px + 4, y + 32, pw - 8, 24, CENTRE, BLACK, "%d/4" % v if v else "-")
                y += 68
            if self.stance:
                d.text_box(SANS, 8.5, MARGIN, y, W, 26, LEFT, GRAY, "Epistemic stance: %s" % self.stance.title())
                y += 28
        else:
            d.text_wrap(SANS, 9, MARGIN, y, W, 1, 0, LEFT, GRAY, "   ".join("%s: %s" % ("You" if n == sp.PLAYER else n, sp.LINES[i]) for n, i in g.where.items()))
            y += 32
        d.hline(MARGIN, DW - MARGIN, y + 4, 1.5, LIGHT)
        return y + 18

    def draw_body(self, d: Draw, top: float, bottom: float) -> bool:
        if self.phase == "topics": self.draw_topics(d, top); return True
        if self.phase in ("lines", "casting", "placed"):
            y = d.text_wrap(BOLD, 12.5, MARGIN, top, W, 3, 0, LEFT, BLACK, "\u201c%s\u201d" % self.claim) + 10
            self.draw_lines(d, y)
            return True
        if self.phase == "coach" and not self.coach:
            d.text_wrap(SANS, 11, MARGIN, top + 10, W, 0, 0, LEFT, GRAY, self.busy); return True
        return False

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
        if self.draft:
            d.text_wrap(SANS, 11, MARGIN, y + 6, W, 3, 0, LEFT, DARK, "Your own: " + " ".join(self.draft))
        else:
            d.text_wrap(SANS, 10, MARGIN, y + 6, W, 2, 0, LEFT, GRAY, "Or hold the glyph below, say a claim of your own, then Send.")

    def draw_lines(self, d: Draw, y: float) -> None:
        g = self.game
        word = {"lines": "Tap the line you stand on", "casting": self.busy or "Someone is stepping into the square…",
                "placed": ""}[self.phase]
        if self.phase == "placed" and g:
            n = next(iter(g.cards), "")
            word = "%s steps onto %s" % (n, g.cards[n]["line"]) if n else ""
        d.text_box(SEMI, 10, MARGIN, y, W, 34, LEFT, GRAY, word)
        y += 46
        rh = min(92.0, (DH - 40 - y - 7 * 12) / 7)
        for i in range(len(sp.LINES) - 1, -1, -1):   # (Strongly agree at the top)
            who = [n for n, k in (g.where.items() if g else []) if k == i and n != sp.PLAYER]
            mine = i == self.player_line
            if mine: who = ["You"] + who
            d.round_frame(MARGIN, y, W, rh, 18, 4 if i == sp.NEUTRAL_LINE else 3, BLACK)
            if mine: d.round_rect(MARGIN, y, W, rh, 18, BLACK)
            d.text_box(BOLD if i == sp.NEUTRAL_LINE else SANS, 11, MARGIN + 26, y, W / 2, rh, LEFT, WHITE if mine else BLACK, sp.LINES[i])
            if who: d.text_box(SEMI, 10, MARGIN + W / 2, y, W / 2 - 26, rh, RIGHT, WHITE if mine else DARK, ", ".join(who))
            if self.phase == "lines": d.hot(HOT_LINE0 + i, MARGIN, y, W, rh, 18)
            y += rh + 12

    def draw_end(self, d: Draw, y: float) -> None:
        bw = (W - 20) / 2
        if self.gap:
            if self.sent_: d.text_box(SANS, 10, MARGIN, y, bw, 84, 1, GRAY, "In the Academy")
            else: d.button(HOT_ACADEMY, MARGIN, y, bw, 84, "To the Academy")
        d.button(HOT_AGAIN, MARGIN + bw + 20, y, bw, 84, "Play again", 1)

    # ---- taps ----

    def tap_own(self, hot: int, e: Ev) -> None:
        a = self.app
        if HOT_CLAIM0 <= hot < HOT_CLAIM0 + 3 and self.welcome and self.phase == "topics":
            self.draft = []
            self.choose(self.welcome["claims"][hot - HOT_CLAIM0]); return
        if HOT_LINE0 <= hot < HOT_LINE0 + len(sp.LINES): self.stand(hot - HOT_LINE0); return
        if hot == HOT_ACADEMY and self.gap and not self.sent_:
            self.sent_ = True
            skills.send_aporia_to_academy(a, self.gap, "spectrum", self.claim)
            a.redraw(); return
        if hot == HOT_AGAIN:
            self.hush()
            self.reset()
            a.logm("spectrum: play again")
            self.ask_topics()
            a.redraw()

    def back(self) -> None:
        self.leave()
        self.drop_pre()
        self.save()
        self.app.pop()
