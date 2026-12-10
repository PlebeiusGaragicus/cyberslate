"""
stage.py — Contemplative spoken stage for Pray (adapted from Debate's stage.py, self-contained).

One speaker's words at a time, generous e-ink margins, the sentence being spoken underlined,
automatic page turns as the voice progresses, Studio VoiceOver prefetching sentence-by-sentence
while the model streams, 1.0x–1.6x playback speed, pre-opened push-to-talk mic glyph, and a
graceful 'Type' switch to Quiet mode whenever headphones aren't connected.
"""
import json
import os
import re
import time

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN,
    RIGHT, SANS, SEMI, WHITE, Draw, Ev,
)

import voiceover

W = DW - 2 * MARGIN
GLYPH_H = 7 * 12.0 + 24
GLYPH_Y = DH - 24 - GLYPH_H
SEND_W = 150.0
FOOT_Y = GLYPH_Y - 56
TEXT_PT = 12.2
RATES = [1.0, 1.2, 1.4, 1.6]
HOT_SEND, HOT_RATE, HOT_RIGHT, HOT_WORDS, HOT_TYPE = 2, 3, 4, 6, 8
PACE = float(os.environ.get("PRAY_PACE", "0.22"))
HEARD = [t for t in os.environ.get("PRAY_HEARD", "").split("|") if t]
PREOPEN_S = 90


def sentences(text: str) -> "list[str]":
    """Split TEXT into speakable sentences, joining very short fragments onto the previous one."""
    cleaned = " ".join(re.sub(r"[*_#`]+", "", text or "").split())
    parts = [p.strip() for p in re.split(r"(?<=[.!?…])\s+", cleaned) if p.strip()]
    out: "list[str]" = []
    for p in parts:
        if out and len(out[-1]) < 40:
            out[-1] += " " + p
        else:
            out.append(p)
    return out


def md_escape(t: str) -> str:
    return re.sub(r"([\\`*_#>\[\]])", r"\\\1", t or "")


class Stage(kit.KitScreen):
    """Spoken single-speaker stage with sentence underlining, VoiceOver prefetch, and PTT."""
    moves = True
    title = "Pray"
    right_label = ""
    show_type_switch = True

    def __init__(self, app) -> None:
        super().__init__(app)
        self.stage_reset()

    def stage_reset(self) -> None:
        self.voice: "dict[str, str]" = {}
        self.vos: "dict[str, voiceover.VoiceOver]" = {}
        self.view: "dict | None" = None
        self.speaking = ""
        self.gen = 0
        self.mic = "idle"
        self.held = False
        self.draft: "list[str]" = []
        self.rec_t0 = 0.0
        self.press = (0.0, 0.0)
        self.preopen = False
        self.yours = False
        self.note = ""
        self.busy = ""
        self.wav = os.path.join(self.app.data, "said.wav")
        self.layout_key = None
        self.pages: "list[float]" = [0.0]
        self.boxes: "list[list[tuple]]" = []
        self._job: int = 0

    # ---- speed ----

    def rate(self) -> float:
        try:
            r = float(json.load(open(os.path.join(self.app.data, "stage.json"))).get("rate", 1.0))
        except (OSError, ValueError):
            r = 1.0
        return r if r in RATES else 1.0

    def next_rate(self) -> None:
        r = RATES[(RATES.index(self.rate()) + 1) % len(RATES)]
        try:
            with open(os.path.join(self.app.data, "stage.json"), "w") as f:
                json.dump({"rate": r}, f)
        except OSError:
            pass
        try:
            self.app.play_rate(r)
        except Exception:
            pass
        self.app.redraw()

    # ---- voices ----

    def vo(self, who: str) -> voiceover.VoiceOver:
        v = self.voice.get(who, voiceover.VOICE)
        if v not in self.vos:
            self.vos[v] = voiceover.VoiceOver(self.app, v)
        return self.vos[v]

    def show(self, who: str, text: str) -> None:
        self.view = {"who": who, "text": text, "ss": sentences(text), "at": -1, "page": 0}
        self.layout_key = None

    def say(self, who: str, text: str, then) -> None:
        """Display WHO's TEXT and read it sentence by sentence, underlining the active sentence."""
        self.end_preopen()
        ss = sentences(text)
        self.view = {"who": who, "text": text, "ss": ss, "at": -1, "page": 0}
        self.layout_key = None
        gen = self.gen
        if not ss or self.app.preview:
            if not self.app.preview:
                self.app.after(max(0.2, PACE * len((text or "").split())), lambda: gen == self.gen and then())
            else:
                self.app.redraw()
            return
        vo = self.vo(who)
        if hasattr(vo, "clear_error"):
            vo.clear_error()
        vo.want(ss)
        self.speaking = who

        def nxt(k: int) -> None:
            if gen != self.gen:
                return
            if k >= len(ss):
                self.speaking = ""
                if self.view:
                    self.view["at"] = -1
                self.app.redraw()
                then()
                return
            if not vo.ready(ss[k]):
                self.app.after(0.15, lambda: nxt(k))
                return
            if self.view:
                self.view["at"], self.view["frac"] = k, 0.0
            self.app.redraw(slate.RD_FAST)
            if vo.why or not vo.have(ss[k]):
                delay = max(0.05, PACE * len(ss[k].split())) if PACE > 0 else 0.05
                self.app.after(delay, lambda: nxt(k + 1))
                return
            ln = [0.0]

            def pos(what: str, ms: float) -> None:
                if gen != self.gen or not self.view or self.view.get("at") != k:
                    return
                if what == "len":
                    ln[0] = float(ms or 0)
                    return
                if ln[0] <= 0:
                    return
                p0 = self.view.get("page")
                self.view["frac"] = min(1.0, float(ms) / ln[0])
                b = self.boxes[k] if k < len(self.boxes) else []
                if b and self.page_of(b[min(len(b) - 1, int(self.view["frac"] * len(b)))][1]) != p0:
                    self.app.redraw(slate.RD_FAST)

            vo.say(ss[k], lambda: nxt(k + 1), self.rate(), pos)

        nxt(0)

    def hush(self) -> None:
        self.gen += 1
        for vo in self.vos.values():
            vo.stop()
        self.speaking = ""
        if self.view:
            self.view["at"] = -1

    # ---- streaming LLM request with VoiceOver prefetch ----

    def request_chat(
        self,
        who: str,
        system: str,
        messages: "list[dict]",
        done,
        max_tokens: int = 500,
        voiced: bool = True,
    ) -> int:
        buf: "list[str]" = []
        seen = [0]

        def on(w, v):
            if w == "text":
                buf.append(v)
                if voiced and not self.app.preview:
                    t = "".join(buf).strip()
                    cut = max(t.rfind(". "), t.rfind("? "), t.rfind("! "))
                    if cut > seen[0]:
                        ss = sentences(t[:cut + 1])
                        self.vo(who).want(ss[:-1] if len(ss) > 1 else [])
                        seen[0] = cut
            elif w in ("done", "err", "stopped"):
                self._job = 0
                txt = "".join(buf).strip()
                done(w == "done" and bool(txt), txt if w == "done" else str(v))

        self._job = self.app.llm_turn(
            {
                "model": "",
                "system": system,
                "effort": "none",
                "max_tokens": max_tokens,
                "messages": messages,
            },
            on,
        )
        return self._job

    # ---- mic & push to talk ----

    def your_turn(self) -> None:
        self.yours = True
        a = self.app
        if HEARD or self.mic != "idle" or a.mic() < 2:
            a.redraw()
            return
        self.preopen, self.mic, self.note = True, "warming", ""
        g = self.gen

        def give_up():
            if self.preopen and self.mic in ("warming", "ready") and g == self.gen and not self.held:
                self.end_preopen()
                a.redraw()

        a.after(PREOPEN_S, give_up)
        self.record()

    def end_preopen(self) -> None:
        if self.preopen and self.mic in ("warming", "ready"):
            self.preopen, self.mic = False, "dropping"
            try:
                self.app.record_stop()
            except Exception:
                self.mic = "idle"

    def record(self, max_s: int = 180) -> None:
        a = self.app

        def on(what, v):
            if what == "rec":
                self.rec_t0 = time.monotonic()
                if self.mic == "warming":
                    self.mic = "ready"
                elif self.mic == "starting":
                    self.mic = "listening"
                    self.press = (0.0, 0.0)
                a.redraw()
            elif what == "done":
                if self.mic == "dropping":
                    self.mic = "idle"
                    a.redraw()
                    return
                self.recorded(float(v or 0))
            elif what == "err":
                self.mic, self.preopen, self.note = "idle", False, str(v)
                a.redraw()

        a.record(self.wav, on, max_s=max_s, wave=True)

    def press_down(self) -> None:
        a = self.app
        if HEARD:
            self.hush()
            self.mic = "hearing"
            a.redraw()
            a.after(0.15, lambda: self.heard(True, HEARD.pop(0)))
            return
        self.hush()
        if self.mic == "ready":
            self.mic, self.press = "listening", (time.monotonic() - self.rec_t0, 0.0)
            a.redraw()
            return
        if self.mic == "warming":
            self.mic = "starting"
            a.redraw()
            return
        if self.mic != "idle":
            return
        m = a.mic()
        if m < 2:
            self.held = False
            self.note = "Connect headset to talk, or tap Type" if m == 1 else "Headset mic is off — tap Type to write"
            a.redraw()
            return
        self.mic, self.note, self.preopen = "starting", "", False
        self.record()
        a.redraw()

    def press_up(self) -> None:
        if self.mic in ("starting", "listening"):
            if self.mic == "listening" and self.preopen:
                self.press = (self.press[0], time.monotonic() - self.rec_t0)
            self.app.record_stop()
        self.app.redraw()

    def recorded(self, seconds: float) -> None:
        a = self.app
        start = max(0.0, self.press[0] - 0.4) if self.preopen else 0.0
        self.preopen = False
        if seconds - start < 0.6:
            self.mic, self.note = "idle", "Hold the glyph while you speak"
            a.redraw()
            return
        if start > 0.5:
            try:
                info = slate.wav_info(self.wav)
                if info:
                    rate, _, n = info
                    at = int(start * rate)
                    slate.wav_write(self.wav, slate.wav_read(self.wav, info, at, n - at), rate)
            except Exception as e:
                a.logm("pray stage: wav trim failed (%s)" % e)
        self.mic = "hearing"
        a.redraw()
        a.transcribe(self.wav, lambda ok, text, *r: self.heard(ok, text))

    def heard(self, ok: bool, text: str) -> None:
        self.mic = "idle"
        t = " ".join((text or "").split())
        if not ok or not t:
            self.note = text if not ok else "Didn't catch that. Try again?"
            self.app.redraw()
            return
        self.note = ""
        self.draft.append(t)
        self.app.logm("pray: heard %d words" % len(t.split()))
        self.app.redraw()

    def send(self) -> None:
        if self.draft and self.mic == "idle":
            t, self.draft = " ".join(self.draft), []
            self.yours = False
            self.sent(t)

    # ---- subclass hooks ----

    def sent(self, text: str) -> None:
        pass

    def right_tap(self) -> None:
        pass

    def type_tap(self) -> None:
        pass

    def tap_own(self, hot: int, e: Ev) -> None:
        pass

    def draw_top(self, d: Draw, top: float) -> float:
        return top

    def name_of(self, who: str) -> str:
        return who

    def foot_now(self) -> str:
        if self.yours or self.draft or self.held or self.mic != "idle" or self.note:
            return "ptt"
        return ""

    # ---- drawing ----

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        if self.right_label:
            d.header(self.title, self.right_label, HOT_RIGHT)
        else:
            d.header(self.title)
        top = self.draw_top(d, HEADER_H + 18)
        f = self.foot_now()
        bottom = FOOT_Y - 12 if f == "ptt" else DH - 84
        self.draw_speaker(d, top, bottom)
        if f == "ptt":
            self.draw_ptt(d)
        else:
            self.draw_controls_row(d, DH - 64)

    def lay_out(self, w: float, band: float) -> None:
        v = self.view
        if not v:
            return
        key = (id(v), v["text"], w, band)
        if key == self.layout_key:
            return
        self.layout_key = key
        a, md = self.app, md_escape(v["text"])
        cuts = a.rich_cuts(w, md, TEXT_PT, 1.0)
        height = float(cuts[0]) if cuts else 0.0
        lines = sorted(float(c) for c in cuts[1:]) + [height]
        words = a.rich_words(w, md, TEXT_PT, 0.0, height + 1)
        boxes: "list[list[tuple]]" = [[] for _ in v["ss"]]
        k, need, got = 0, [len(re.sub(r"\s", "", s)) for s in v["ss"]], 0
        for wd in words:
            if k >= len(boxes):
                break
            boxes[k].append((wd[0], wd[1], wd[2], wd[3]))
            got += len(re.sub(r"\s", "", wd[5].replace("\\", "")))
            if got >= need[k]:
                k, got = k + 1, 0
        self.boxes = boxes
        starts, prev = [0.0], 0.0
        for t in lines:
            if t - starts[-1] > band:
                starts.append(prev if prev > starts[-1] else t)
            prev = t
        if len(starts) > 1 and height - starts[-1] < 1:
            starts.pop()
        self.pages = starts + [height + 1]

    def page_of(self, y: float) -> int:
        n = 0
        while n + 2 < len(self.pages) and self.pages[n + 1] <= y + 0.5:
            n += 1
        return n

    def draw_speaker(self, d: Draw, top: float, bottom: float) -> None:
        v = self.view
        if not v:
            if self.busy:
                d.text_wrap(SANS, 11, MARGIN, top + 24, W, 0, 0, LEFT, GRAY, self.busy)
            return
        a = self.app
        d.text_box(SEMI, 10, MARGIN, top, W, 34, LEFT, GRAY, self.name_of(v["who"]))
        y = top + 44
        draft_h = 0.0
        if self.draft:
            draft_h = min(4, a.text_lines(SANS, 10.5, W - 40, " ".join(self.draft))) * a.line_h(SANS, 10.5) + 42
        band = max(120.0, bottom - y - draft_h)
        self.lay_out(W, band)
        if v["at"] >= 0 and self.boxes and v["at"] < len(self.boxes) and self.boxes[v["at"]]:
            b = self.boxes[v["at"]]
            v["page"] = self.page_of(b[min(len(b) - 1, int(v.get("frac", 0.0) * len(b)))][1])
        n = max(1, len(self.pages) - 1)
        p = max(0, min(v["page"], n - 1))
        y0, y1 = self.pages[p], self.pages[p + 1]
        d.rich(MARGIN, y, W, md_escape(v["text"]), TEXT_PT, y0, y1)
        if 0 <= v["at"] < len(self.boxes):
            lines: "dict[float, list[float]]" = {}
            for bx, by, bw, bh in self.boxes[v["at"]]:
                if not (y0 - 0.5 <= by < y1 - 0.5):
                    continue
                l = lines.setdefault(round(by, 1), [bx, bx + bw, bh])
                l[0], l[1], l[2] = min(l[0], bx), max(l[1], bx + bw), max(l[2], bh)
            for by, (lx0, lx1, bh) in lines.items():
                d.hline(MARGIN + lx0, MARGIN + lx1, y + by - y0 + bh * 0.93, 2.5, BLACK)
        if n > 1:
            d.text_box(SANS, 8.5, MARGIN, y + band + 2, W / 2, 26, LEFT, GRAY, "Page %d of %d" % (p + 1, n))
            if self.speaking != v["who"]:
                d.hot_plain(HOT_WORDS, 0, y, DW, band)
        if self.draft:
            dy = y + band + 8
            d.text_box(SEMI, 9, MARGIN + 24, dy, W - 24, 28, LEFT, GRAY, "You · Send, or hold glyph to add more")
            d.text_wrap(SANS, 10.5, MARGIN + 24, dy + 30, W - 24, 4, 0, LEFT, DARK, " ".join(self.draft))

    def foot_line(self) -> str:
        if self.note:
            return self.note
        if self.mic == "warming":
            return "Opening the mic…"
        if self.mic == "starting":
            return "Wait for the beep…"
        if self.mic == "listening":
            return "Listening… let go when done"
        if self.mic == "hearing":
            return "Hearing you…"
        if self.busy:
            return self.busy
        if self.speaking:
            return "%s is speaking" % self.name_of(self.speaking)
        if self.draft:
            return "Tap Send, or hold glyph to add"
        if self.yours:
            if not HEARD and self.app.mic() < 2:
                return "No headset mic · tap Type to write"
            return "Hold glyph to speak" + (" (mic ready)" if self.mic == "ready" else "")
        return "Hold glyph to speak"

    def draw_controls_row(self, d: Draw, y: float) -> float:
        """Draw Speed pill (and optional Type pill) at right of Y; returns leftmost X."""
        label = "%g×" % self.rate()
        pw, ph = self.app.text_w(SANS, 8.5, label) + 34, 44.0
        px = DW - MARGIN - pw
        d.round_frame(px, y, pw, ph, ph / 2, 2, BLACK)
        d.text_box(SANS, 8.5, px, y, pw, ph, CENTRE, BLACK, label)
        d.hot_shape(HOT_RATE, px - 8, y - 8, pw + 16, ph + 16, px, y, pw, ph, ph / 2)
        if self.show_type_switch:
            tl = "Type"
            tw = self.app.text_w(SEMI, 8.5, tl) + 34
            tx = px - 12 - tw
            d.round_frame(tx, y, tw, ph, ph / 2, 2, BLACK)
            d.text_box(SEMI, 8.5, tx, y, tw, ph, CENTRE, BLACK, tl)
            d.hot_shape(HOT_TYPE, tx - 8, y - 8, tw + 16, ph + 16, tx, y, tw, ph, ph / 2)
            return tx
        return px

    def draw_ptt(self, d: Draw) -> None:
        cols = int((W - SEND_W - 20 - 24) / 12)
        gw = cols * 12 + 24
        px = self.draw_controls_row(d, FOOT_Y)
        d.text_box(SEMI, 9.6, MARGIN, FOOT_Y, max(120.0, px - MARGIN - 12), 44, LEFT, BLACK, self.foot_line())
        d.round_frame(MARGIN, GLYPH_Y, gw, GLYPH_H, 22, 6.5 if self.held or (self.yours and not self.draft) else 2.5, BLACK)
        d.vglyph(MARGIN + 12, GLYPH_Y + 12, 3, cols)
        d.button(HOT_SEND, DW - MARGIN - SEND_W, GLYPH_Y, SEND_W, GLYPH_H, "Send", 1 if self.draft else 0)

    def in_glyph(self, e: Ev) -> bool:
        cols = int((W - SEND_W - 20 - 24) / 12)
        x, y = getattr(e, "x0", e.x), getattr(e, "y0", e.y)
        return MARGIN <= x < MARGIN + cols * 12 + 24 and GLYPH_Y <= y < GLYPH_Y + GLYPH_H

    # ---- events ----

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_SEND:
            self.send()
            return
        if hot == HOT_RATE:
            self.next_rate()
            return
        if hot == HOT_RIGHT:
            self.right_tap()
            return
        if hot == HOT_TYPE:
            self.type_tap()
            return
        if hot == HOT_WORDS and self.view:
            n = max(1, len(self.pages) - 1)
            self.view["page"] = (self.view["page"] + 1) % n
            self.app.redraw()
            return
        self.tap_own(hot, e)

    def other(self, e: Ev) -> None:
        if self.foot_now() != "ptt":
            return
        if e.type == "down" and self.in_glyph(e) and self.mic in ("idle", "warming", "ready"):
            self.held = True
            self.press_down()
        elif e.type == "up" and self.held:
            self.held = False
            self.press_up()

    def leave(self) -> None:
        self.hush()
        if self._job:
            try:
                self.app.cancel(self._job)
            except Exception:
                pass
            self._job = 0
        if self.mic in ("warming", "ready", "starting", "listening"):
            self.preopen, self.mic = False, "dropping"
            try:
                self.app.record_stop()
            except Exception:
                pass
