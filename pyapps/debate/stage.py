"""
stage.py — what Debate's spoken modes share (2026-12-09): Street Epistemology (square.py), the Oral exam
(exam.py) and the Job interview (interview.py). The user, after a game on the Kindle: "really powerful … the biggest
clumsy point … is the pauses that happen for the text to speech … The text from the facilitator and the opponent
appeared on screen a while before I started hearing the voice … I would love an adjuster such that I can make the
text to speech go 1.2 or 1.4 normal speed … show one person's text response at a time … underline the sentence that
is currently being read aloud … the page to flip when we reach the end"; and "it did take a beat for me to hear the
beep".

A Stage is one screen with:
  the speaker   one person's words at a time, the whole screen (their name above), the sentence being said underlined,
                the page turning as the voice reaches the next one; a tap on the words turns the page (when not said)
  voices        each speaker a Studio voice (voiceover.py), sentence by sentence; every sentence's audio is asked for
                as soon as it is known: while a model's answer streams in (request()), and the next speaker's while
                this one speaks (the subclass asks ahead); two at a time. The speed (the header's 1.0× … 1.6×) is the
                player's rate, kept in app.data/stage.json
  the mic       push to talk as in a call: the voice's glyph held to talk, each hold's words kept grey until Send.
                When it is the user's turn (your_turn()), the recording starts at once, so the headset's microphone
                is open and the beep has sounded before the finger comes: a hold then only marks where the words
                are (the file is cut to it before it is transcribed). A free answer (free()): the recording runs from
                the question for up to N seconds, "I'm done" ends it sooner, the minutes left on the screen
  the end       the subclass's own foot (draw_end) under the last words (the coach's, the panel's)
Without a voice (no headphones, the Studio unreachable, the Mac) the words stay on the screen long enough to be read.
"""
import json
import os
import re
import time

import kit
import slate
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, RIGHT, SANS, SEMI, WHITE, Draw, Ev)

import voiceover

W = DW - 2 * MARGIN
GLYPH_H = 7 * 12.0 + 24                     # the voice's glyph in its frame (kit.CallScreen's push to talk)
GLYPH_Y = DH - 24 - GLYPH_H
SEND_W = 150.0
DONE_W = 200.0                              # (I'm done: "I'm d…" at 150)
FOOT_Y = GLYPH_Y - 56                       # the line of what's happening, over the glyph
TEXT_PT = 12.0                              # a speaker's words
RATES = [1.0, 1.2, 1.4, 1.6]
HOT_SEND, HOT_RATE, HOT_RIGHT, HOT_WORDS, HOT_DONE = 2, 3, 4, 6, 7   # (a subclass's own: 10 and up)
PACE = float(os.environ.get("SPECTRUM_PACE", "0.25"))   # seconds a word, to read words that can't be heard (tests: 0)
HEARD = [t for t in os.environ.get("SPECTRUM_HEARD", "").split("|") if t]   # (tests only: what each hold "hears")
PREOPEN_S = 90                              # a recording opened for the user's turn, given up after this long unused
TAGS = re.compile(
    r"^\s*(?:\*\*|__)?(?:NEXT|ASK|MOVE|END|APORIA|VERDICT|SOLO|LAST_TURN|SCHEME|PROBE_TARGET|"
    r"REFLECTED_FAIRLY|GAP_REACHED|TRIGGER_HIT|STANCE|SCORES|COMMIT)\b.*$",
    re.I | re.M,
)
SPEAK_TAG = re.compile(r"^\s*(?:\*\*|__)?SPEAK(?:\*\*|__)?\s*[:=]\s*", re.I | re.M)


def spoken_stream(text: str) -> str:
    """Strip Diagnose-Before-Speak headers and trailing control tags from a streaming buffer before TTS prefetch."""
    t = TAGS.sub("", text or "")
    t = SPEAK_TAG.sub("", t)
    return t.strip()


def sentences(text: str) -> "list[str]":
    """TEXT in sentences to be said one at a time (short ones joined to the next)."""
    parts = [p.strip() for p in re.split(r"(?<=[.!?…])\s+", " ".join(re.sub(r"[*_#`]+", "", text).split())) if p.strip()]
    out: "list[str]" = []
    for p in parts:
        if out and len(out[-1]) < 40: out[-1] += " " + p
        else: out.append(p)
    return out


def md_escape(t: str) -> str:
    """Plain words as rich text's Markdown would read them literally."""
    return re.sub(r"([\\`*_#>\[\]])", r"\\\1", t)


class Stage(kit.KitScreen):
    """The shared screen; a mode subclasses it (see the module's words)."""
    moves = True                 # (the finger's down and up on the glyph)
    title = "Debate"
    right_label = ""             # the header's text button (Wrap up, End): right_tap(). The speed: a pill at the foot

    def __init__(self, app) -> None:
        super().__init__(app)
        self.stage_reset()

    def stage_reset(self) -> None:
        self.voice: "dict[str, str]" = {}       # who → a Studio voice id
        self.vos: "dict[str, voiceover.VoiceOver]" = {}
        self.view: "dict | None" = None         # {"who", "text", "ss", "at": the sentence being said, -1 none, "page"}
        self.speaking = ""
        self.gen = 0                            # a newer generation drops callbacks from an older one
        self.mic = "idle"                       # idle · warming (opened for the user's turn) · ready · starting · listening · hearing
        self.held = False
        self.draft: "list[str]" = []
        self.rec_t0 = 0.0                       # when the recording began to hear (its "rec")
        self.press = (0.0, 0.0)                 # the hold's start and end, seconds into the recording
        self.preopen = False                    # the recording was opened ahead, for the user's turn
        self.free_: "dict | None" = None        # a free answer: {"until", "seconds", "done"}
        self.yours = False
        self.note = ""
        self.busy = ""
        self.wav = os.path.join(self.app.data, "said.wav")
        self.layout_key = None
        self.pages: "list[float]" = [0.0]
        self.boxes: "list[list[tuple]]" = []

    # ---- the speed ----

    def rate(self) -> float:
        try: r = float(json.load(open(os.path.join(self.app.data, "stage.json"))).get("rate", 1.0))
        except (OSError, ValueError): r = 1.0
        return r if r in RATES else 1.0

    def next_rate(self) -> None:
        r = RATES[(RATES.index(self.rate()) + 1) % len(RATES)]
        with open(os.path.join(self.app.data, "stage.json"), "w") as f: json.dump({"rate": r}, f)
        try: self.app.play_rate(r)
        except Exception: pass
        self.app.logm("stage: speed %g" % r)
        self.app.redraw()

    # ---- the voices ----

    def vo(self, who: str) -> voiceover.VoiceOver:
        v = self.voice.get(who, voiceover.VOICE)
        if v not in self.vos: self.vos[v] = voiceover.VoiceOver(self.app, v)
        return self.vos[v]

    def ahead(self, who: str, text: str) -> None:
        """WHO's words' audio asked for now, to be ready when they're said."""
        if text and not self.app.preview: self.vo(who).want(sentences(text))

    def show(self, who: str, text: str) -> None:
        """WHO's words on the screen, not said (the user's own, a note)."""
        self.view = {"who": who, "text": text, "ss": sentences(text), "at": -1, "page": 0}
        self.layout_key = None

    def say(self, who: str, text: str, then) -> None:
        """WHO's TEXT on the screen and said, a sentence at a time, the one being said underlined; THEN() after."""
        self.end_preopen()
        ss = sentences(text)
        self.view = {"who": who, "text": text, "ss": ss, "at": -1, "page": 0}
        self.layout_key = None
        gen = self.gen
        if not ss or self.app.preview:
            self.app.after(max(1.0, PACE * len(text.split())), lambda: gen == self.gen and then()); return
        vo = self.vo(who)
        if hasattr(vo, "clear_error"):
            vo.clear_error()
        vo.want(ss)
        self.speaking = who

        def nxt(k: int) -> None:
            if gen != self.gen: return
            if k >= len(ss):
                self.speaking, self.view["at"] = "", -1
                self.app.redraw()
                then(); return
            if not vo.ready(ss[k]): self.app.after(0.15, lambda: nxt(k)); return
            self.view["at"], self.view["frac"] = k, 0.0
            self.app.redraw(slate.RD_FAST)
            if vo.why or not vo.have(ss[k]):   # (no voice for it: time to read it, then on)
                self.app.after(max(0.6, PACE * len(ss[k].split())), lambda: nxt(k + 1)); return
            ln = [0.0]

            def pos(what: str, ms: float) -> None:   # (the player's length and its place, once a second)
                if gen != self.gen or self.view.get("at") != k: return
                if what == "len": ln[0] = float(ms or 0); return
                if ln[0] <= 0: return
                p0 = self.view.get("page")
                self.view["frac"] = min(1.0, float(ms) / ln[0])
                b = self.boxes[k] if k < len(self.boxes) else []
                if b and self.page_of(b[min(len(b) - 1, int(self.view["frac"] * len(b)))][1]) != p0: self.app.redraw(slate.RD_FAST)
            vo.say(ss[k], lambda: nxt(k + 1), self.rate(), pos)
        nxt(0)

    def hush(self) -> None:
        """What's being said stops (the user talks, or leaves)."""
        self.gen += 1
        for vo in self.vos.values(): vo.stop()
        self.speaking = ""
        if self.view: self.view["at"] = -1

    # ---- a model's answer, its sentences voiced as they stream in ----

    def request(self, who: str, system: str, user: str, done, max_tokens: int = 600, voiced: bool = True) -> int:
        """One request (the Studio's default model): DONE(ok, text) on the loop. VOICED: each whole sentence's audio
        asked for in WHO's voice as it arrives (the tags' lines left out), so the first is ready when it is said."""
        buf: "list[str]" = []
        seen = [0]

        def on(w, v):
            if w == "text":
                buf.append(v)
                if voiced and not self.app.preview:
                    t = spoken_stream("".join(buf))
                    cut = max(t.rfind(". "), t.rfind("? "), t.rfind("! "))
                    if cut > seen[0]:
                        ss = sentences(t[:cut + 1])
                        self.vo(who).want(ss[:-1] if len(ss) > 1 else [])   # (the last may still grow: joined to a short one)
                        seen[0] = cut
            elif w in ("done", "err", "stopped"):
                done(w == "done" and bool("".join(buf).strip()), "".join(buf) if w == "done" else str(v))
        return self.app.llm_turn({"model": "", "system": system, "effort": "none", "max_tokens": max_tokens,
                                  "messages": [{"role": "user", "content": user}]}, on)

    # ---- the mic ----

    def your_turn(self) -> None:
        """It's the user's turn: the recording opens now, ahead of the finger (the beep heard, the mic ready)."""
        self.yours = True
        a = self.app
        if HEARD or self.mic != "idle" or a.mic() < 2: a.redraw(); return
        self.preopen, self.mic, self.note = True, "warming", ""
        g = self.gen
        a.logm("stage: the mic opened ahead")

        def give_up():
            if self.preopen and self.mic in ("warming", "ready") and g == self.gen and not self.held:
                self.end_preopen()
                a.redraw()
        a.after(PREOPEN_S, give_up)
        self.record()

    def end_preopen(self) -> None:
        """A recording opened ahead and not used: stopped, its file not heard (a voice is about to speak)."""
        if self.preopen and self.mic in ("warming", "ready"):
            self.preopen, self.mic = False, "dropping"
            try: self.app.record_stop()
            except Exception: self.mic = "idle"

    def record(self, max_s: int = 180) -> None:
        a = self.app

        def on(what, v):
            if what == "rec":
                self.rec_t0 = time.monotonic()
                if self.mic == "warming": self.mic = "ready"
                elif self.mic == "starting": self.mic = "listening"; self.press = (0.0, 0.0)
                a.redraw()
            elif what == "done":
                if self.mic == "dropping": self.mic = "idle"; a.redraw(); return
                self.recorded(float(v or 0))
            elif what == "err":
                self.mic, self.preopen, self.note = "idle", False, str(v)
                if self.free_ is not None:   # (a free answer's recording failed: the mode goes on, with nothing heard)
                    f, self.free_ = self.free_, None
                    f["done"]("")
                a.redraw()
        a.record(self.wav, on, max_s=max_s, wave=True)

    def press_down(self) -> None:
        a = self.app
        if HEARD:   # (tests: no microphone on the Mac; the next words as if heard)
            self.hush()
            self.mic = "hearing"
            a.redraw()
            a.after(0.3, lambda: self.heard(True, HEARD.pop(0)))
            return
        self.hush()
        if self.mic == "ready":
            self.mic, self.press = "listening", (time.monotonic() - self.rec_t0, 0.0)
            a.redraw(); return
        if self.mic == "warming": self.mic = "starting"; a.redraw(); return
        if self.mic != "idle": return
        m = a.mic()
        if m < 2:
            self.held = False
            self.note = "Connect your headset to talk" if m == 1 else "No microphone here: the headset's is switched off"
            a.redraw(); return
        self.mic, self.note, self.preopen = "starting", "", False
        self.record()
        a.redraw()

    def press_up(self) -> None:
        if self.mic in ("starting", "listening"):
            if self.mic == "listening" and self.preopen: self.press = (self.press[0], time.monotonic() - self.rec_t0)
            self.app.record_stop()
        self.app.redraw()

    def recorded(self, seconds: float) -> None:
        """The hold's recording is written: cut to where the finger was (opened ahead), then transcribed."""
        a = self.app
        start = max(0.0, self.press[0] - 0.4) if self.preopen else 0.0
        self.preopen = False
        if seconds - start < 0.6:
            if self.free_ is not None: self.heard(True, ""); return
            self.mic, self.note = "idle", "That was too short: hold while you talk"
            a.redraw(); return
        if start > 0.5:
            try:
                info = slate.wav_info(self.wav)
                if info:
                    rate, _, n = info
                    at = int(start * rate)
                    slate.wav_write(self.wav, slate.wav_read(self.wav, info, at, n - at), rate)
            except Exception as e: a.logm("stage: the cut failed (%s)" % e)
        self.mic = "hearing"
        a.redraw()
        a.transcribe(self.wav, lambda ok, text, *r: self.heard(ok, text))

    def heard(self, ok: bool, text: str) -> None:
        """A hold's words (kept with the others not sent yet), or a free answer's (sent at once)."""
        self.mic = "idle"
        t = " ".join((text or "").split())
        if self.free_ is not None:
            f, self.free_ = self.free_, None
            self.app.logm("stage: a free answer heard (%d words)" % len(t.split()))
            f["done"](t if ok else "")
            return
        if not ok or not t:
            self.note = text if not ok else "I didn't catch that. Try again?"
            self.app.redraw(); return
        self.note = ""
        self.draft.append(t)
        self.app.logm("spectrum: heard %d words (not sent)" % len(t.split()))
        self.app.redraw()

    def free(self, seconds: int, done) -> None:
        """A free answer: the recording runs from now for up to SECONDS (cut off then), or until "I'm done";
        DONE(text) with what was heard ("" if nothing)."""
        a = self.app
        self.free_ = {"until": time.monotonic() + seconds, "seconds": seconds, "done": done}
        if HEARD:
            self.mic = "listening"
            a.redraw()
            a.after(0.5, lambda: self.heard(True, HEARD.pop(0)))
            return
        if a.mic() < 2:
            f, self.free_ = self.free_, None
            self.note = "Connect your headset to answer"
            f["done"](""); return
        self.mic, self.preopen = "starting", False
        self.record(max_s=seconds)
        self.tick_free()
        a.redraw()

    def tick_free(self) -> None:
        """The minutes left, redrawn once a minute (and at 30 s, 10 s): e-ink, no running clock."""
        f = self.free_
        if not f: return
        left = f["until"] - time.monotonic()
        self.app.redraw()
        if left <= 0: return
        nxt = left - (int(left) // 60) * 60 if left > 60 else (left - 30 if left > 30 else left - 10 if left > 10 else left)
        self.app.after(max(1.0, nxt + 0.05), self.tick_free)

    def free_left(self) -> str:
        f = self.free_
        if not f: return ""
        left = max(0, int(f["until"] - time.monotonic() + 0.5))
        return "%d min left" % ((left + 59) // 60) if left > 60 else "%d seconds left" % left

    def send(self) -> None:
        if self.draft and self.mic == "idle":
            t, self.draft = " ".join(self.draft), []
            self.yours = False
            self.sent(t)

    # ---- for a mode to fill in ----

    def sent(self, text: str) -> None: pass           # the user's words, sent
    def right_tap(self) -> None: pass                 # the header's text button
    def tap_own(self, hot: int, e: Ev) -> None: pass   # a touch area of the mode's own (10 and up)
    def draw_body(self, d: Draw, top: float, bottom: float) -> bool: return False   # the mode's own screen instead of the speaker's
    def draw_top(self, d: Draw, top: float) -> float: return top   # a band of the mode's over the speaker (the claim): its foot
    def foot(self) -> str: return "ptt"               # "ptt" (the glyph and Send), "free" (a running answer), "end", "" (none)
    def draw_end(self, d: Draw, y: float) -> None: pass

    def foot_now(self) -> str:
        """The foot as drawn: the glyph only when it's the user's turn, or they're talking or have words to send (the
        user, 2026-12-09: "when it's the human's turn to speak … the visual glyph appear … Otherwise, we can use the
        full screen to show the dialogue")."""
        f = self.foot()
        if f == "ptt" and not (self.yours or self.draft or self.held or self.mic != "idle" or self.note): return ""
        return f
    def name_of(self, who: str) -> str: return who

    # ---- what's on the screen ----

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        if self.right_label: d.header(self.title, self.right_label, HOT_RIGHT)
        else: d.header(self.title)
        top = self.draw_top(d, HEADER_H + 18)
        f = self.foot_now()
        bottom = FOOT_Y - 12 if f in ("ptt", "free") else DH - 130 - 58 if f == "end" else DH - 84
        if not self.draw_body(d, top, bottom): self.draw_speaker(d, top, bottom)
        if f == "ptt": self.draw_ptt(d)
        elif f == "free": self.draw_free(d)
        elif f == "end":
            self.draw_rate(d, DH - 120 - 58)
            self.draw_end(d, DH - 120)
        else: self.draw_rate(d, DH - 64)   # (the speed, while someone speaks and nothing else is at the foot)

    def lay_out(self, w: float, band: float) -> None:
        """The speaker's words in pages BAND high, and each sentence's word boxes (for the underline)."""
        v = self.view
        key = (id(v), v["text"], w, band)
        if key == self.layout_key: return
        self.layout_key = key
        a, md = self.app, md_escape(v["text"])
        cuts = a.rich_cuts(w, md, TEXT_PT, 1.0)
        height = float(cuts[0]) if cuts else 0.0
        lines = sorted(float(c) for c in cuts[1:]) + [height]
        words = a.rich_words(w, md, TEXT_PT, 0.0, height + 1)
        boxes: "list[list[tuple]]" = [[] for _ in v["ss"]]
        k, need, got = 0, [len(re.sub(r"\s", "", s)) for s in v["ss"]], 0
        for wd in words:
            if k >= len(boxes): break
            boxes[k].append((wd[0], wd[1], wd[2], wd[3]))
            got += len(re.sub(r"\s", "", wd[5].replace("\\", "")))
            if got >= need[k]: k, got = k + 1, 0
        self.boxes = boxes
        starts, prev = [0.0], 0.0
        for t in lines:
            if t - starts[-1] > band: starts.append(prev if prev > starts[-1] else t)
            prev = t
        if len(starts) > 1 and height - starts[-1] < 1: starts.pop()
        self.pages = starts + [height + 1]

    def page_of(self, y: float) -> int:
        n = 0
        while n + 2 < len(self.pages) and self.pages[n + 1] <= y + 0.5: n += 1
        return n

    def draw_speaker(self, d: Draw, top: float, bottom: float) -> None:
        """One person's words, the whole screen: their name, the page of words, the sentence being said underlined."""
        v = self.view
        if not v:
            if self.busy: d.text_wrap(SANS, 11, MARGIN, top + 20, W, 0, 0, LEFT, GRAY, self.busy)
            return
        a = self.app
        d.text_box(SEMI, 10, MARGIN, top, W, 34, LEFT, GRAY, self.name_of(v["who"]))
        y = top + 44
        draft_h = 0.0
        if self.draft:
            draft_h = min(4, a.text_lines(SANS, 10.5, W - 60, " ".join(self.draft))) * a.line_h(SANS, 10.5) + 40
        band = bottom - y - draft_h
        self.lay_out(W, band)
        if v["at"] >= 0 and self.boxes and v["at"] < len(self.boxes) and self.boxes[v["at"]]:
            b = self.boxes[v["at"]]   # (the word being said, by how far into the sentence the player is: the page turns
            v["page"] = self.page_of(b[min(len(b) - 1, int(v.get("frac", 0.0) * len(b)))][1])   # as it runs off, 2026-12-09)
        n = len(self.pages) - 1
        p = max(0, min(v["page"], n - 1))
        y0, y1 = self.pages[p], self.pages[p + 1]
        d.rich(MARGIN, y, W, md_escape(v["text"]), TEXT_PT, y0, y1)
        if 0 <= v["at"] < len(self.boxes):
            lines: "dict[float, list[float]]" = {}
            for bx, by, bw, bh in self.boxes[v["at"]]:
                if not (y0 - 0.5 <= by < y1 - 0.5): continue
                l = lines.setdefault(round(by, 1), [bx, bx + bw, bh])
                l[0], l[1], l[2] = min(l[0], bx), max(l[1], bx + bw), max(l[2], bh)
            for by, (lx0, lx1, bh) in lines.items(): d.hline(MARGIN + lx0, MARGIN + lx1, y + by - y0 + bh * 0.93, 2.5, BLACK)
        if n > 1:
            d.text_box(SANS, 8.5, MARGIN, y + band + 2, W / 2, 26, LEFT, GRAY, "Page %d of %d" % (p + 1, n))
            if self.speaking != v["who"]: d.hot_plain(HOT_WORDS, 0, y, DW, band)
        if self.draft:
            dy = y + band + 8
            d.text_box(SEMI, 9, MARGIN + 60, dy, W - 60, 28, LEFT, GRAY, "You, not sent yet: Send, or hold to say more")
            d.text_wrap(SANS, 10.5, MARGIN + 60, dy + 30, W - 60, 4, 0, LEFT, DARK, " ".join(self.draft))

    def foot_line(self) -> str:
        if self.note: return self.note
        if self.mic == "warming": return "Opening the mic…"
        if self.mic == "starting": return "Wait for the beep…"
        if self.mic == "listening": return "Listening… let go when you're done"
        if self.mic == "hearing": return "Hearing you…"
        if self.busy: return self.busy
        if self.speaking: return "%s is speaking" % self.name_of(self.speaking)
        if self.draft: return "Send it, or hold the glyph to say more"
        if self.yours: return "Your turn: hold the glyph and talk" + (" (the mic is open)" if self.mic == "ready" else "")
        return "Hold the glyph to talk"

    def draw_rate(self, d: Draw, y: float) -> float:
        """The voices' speed, a pill at the right of the foot's line (1.0× … 1.6×, a tap the next): its left edge."""
        label = "Speed %g×" % self.rate()
        pw, ph = self.app.text_w(SANS, 8.5, label) + 36, 44.0
        px = DW - MARGIN - pw
        d.round_frame(px, y, pw, ph, ph / 2, 2, BLACK)
        d.text_box(SANS, 8.5, px, y, pw, ph, CENTRE, BLACK, label)
        d.hot_shape(HOT_RATE, px - 10, y - 10, pw + 20, ph + 20, px, y, pw, ph, ph / 2)
        return px

    def draw_ptt(self, d: Draw) -> None:
        """Push to talk as in a call (kit.CallScreen): the voice's glyph, held to talk (its frame thick while held or
        while it's the user's turn, its dots moving with the voice); Send sends what was said."""
        cols = int((W - SEND_W - 20 - 24) / 12)
        gw = cols * 12 + 24
        px = self.draw_rate(d, FOOT_Y)
        d.text_box(SEMI, 10, MARGIN, FOOT_Y, px - MARGIN - 12, 44, LEFT, BLACK, self.foot_line())
        d.round_frame(MARGIN, GLYPH_Y, gw, GLYPH_H, 22, 7 if self.held or (self.yours and not self.draft) else 2.5, BLACK)
        d.vglyph(MARGIN + 12, GLYPH_Y + 12, 3, cols)
        d.button(HOT_SEND, DW - MARGIN - SEND_W, GLYPH_Y, SEND_W, GLYPH_H, "Send", 1 if self.draft else 0)

    def draw_free(self, d: Draw) -> None:
        """A free answer: the glyph moving with the voice the whole time, the minutes left, I'm done."""
        cols = int((W - DONE_W - 20 - 24) / 12)
        gw = cols * 12 + 24
        line = self.foot_line() if self.mic in ("starting", "hearing") or self.note else "Answer now: %s" % self.free_left() if self.free_ else self.foot_line()
        px = self.draw_rate(d, FOOT_Y)
        d.text_box(SEMI, 10, MARGIN, FOOT_Y, px - MARGIN - 12, 44, LEFT, BLACK, line)
        d.round_frame(MARGIN, GLYPH_Y, gw, GLYPH_H, 22, 7 if self.free_ else 2.5, BLACK)
        d.vglyph(MARGIN + 12, GLYPH_Y + 12, 3, cols)
        d.button(HOT_DONE, DW - MARGIN - DONE_W, GLYPH_Y, DONE_W, GLYPH_H, "I'm done", 1 if self.free_ else 0)

    def in_glyph(self, e: Ev) -> bool:
        cols = int((W - SEND_W - 20 - 24) / 12)
        x, y = getattr(e, "x0", e.x), getattr(e, "y0", e.y)
        return MARGIN <= x < MARGIN + cols * 12 + 24 and GLYPH_Y <= y < GLYPH_Y + GLYPH_H

    # ---- taps and the finger ----

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_SEND: self.send(); return
        if hot == HOT_RATE: self.next_rate(); return
        if hot == HOT_RIGHT: self.right_tap(); return
        if hot == HOT_DONE:
            if self.free_ and self.mic in ("starting", "listening"): self.app.record_stop()
            return
        if hot == HOT_WORDS and self.view:
            n = len(self.pages) - 1
            self.view["page"] = (self.view["page"] + 1) % max(1, n)
            self.app.redraw(); return
        self.tap_own(hot, e)

    def other(self, e: Ev) -> None:
        if self.foot_now() != "ptt" or self.free_: return
        if e.type == "down" and self.in_glyph(e) and self.mic in ("idle", "warming", "ready"):
            self.held = True
            self.press_down()
        elif e.type == "up" and self.held:
            self.held = False
            self.press_up()

    def leave(self) -> None:
        """Before the screen closes: everything stops."""
        self.hush()
        if self.mic in ("warming", "ready", "starting", "listening"):
            self.preopen, self.mic = False, "dropping"
            try: self.app.record_stop()
            except Exception: pass
