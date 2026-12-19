"""
sitting.py — Interactive sitting screens for Pray:
  - SpokenSitting(stage.Stage): headset voice conversation with sentence underlining & VoiceOver prefetch
  - QuietSitting(kit.KitScreen): calm silent reading & prayer-book written reflection screen
  - HallScreen(kit.KitScreen): 3-part Meditation Hall (1. Short talk -> 2. Timed silence w/ bell -> 3. 1-on-1)
  - FeedbackSheet / RewriteScreen: optional local thumbs up/down + 'say it like this' preference logging
"""
import time
from typing import Callable

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT,
    MARGIN, PALE, RD_FAST, RIGHT, SANS, SEMI, WHITE, Draw, Ev,
)

import personas
import stage
import store
import voiceover

W = DW - 2 * MARGIN
_EDS = [0]

HOT_FEEDBACK = 10
HOT_FB_UP = 11
HOT_FB_DOWN = 12
HOT_FB_NOTE = 13
HOT_FB_DONE = 14
HOT_RW_SAVE = 15

HOT_Q_WRITE = 20
HOT_Q_SEND = 21
HOT_Q_CANCEL = 22
HOT_Q_SPOKEN = 23
HOT_Q_PREV = 24
HOT_Q_NEXT = 25

HOT_H_THEME = 30
HOT_H_BEGIN = 31
HOT_H_START = 32
HOT_H_SKIP = 33
HOT_H_DUR0 = 40    # 40..44: 1m, 2m, 3m, 5m, 10m
HOT_H_PREV = 46
HOT_H_NEXT = 47

HALL_DURS = [1, 2, 3, 5, 10]


def _next_ed(prefix: str) -> str:
    _EDS[0] += 1
    return "%s-%d" % (prefix, _EDS[0])


def _chime(app) -> None:
    """Gentle temple bell fifth chord through headphones (silent no-op if no headphones)."""
    if app.preview:
        return
    try:
        app.note(261.63, 1800, 0.42, "bell", 0)
        app.note(392.00, 1500, 0.26, "bell", 180)
    except Exception:
        pass


def _api_messages(sit: store.Sitting, limit: int = 24) -> "list[dict]":
    """Convert stored sitting messages into Anthropic-shaped role/content dicts for app.llm_turn."""
    raw = (sit.get("messages") or [])[-limit:]
    out: "list[dict]" = []
    for m in raw:
        role = "assistant" if m.get("role") == "assistant" else "user"
        txt = str(m.get("text") or "").strip()
        if not txt:
            continue
        if out and out[-1]["role"] == role:
            out[-1]["content"] = out[-1]["content"] + "\n\n" + txt
        else:
            out.append({"role": role, "content": txt})
    # Ensure conversation ends with a user turn when asking the model
    if not out or out[-1]["role"] != "user":
        out.append({"role": "user", "content": "Please begin warmly."})
    # Anthropic/endpoint convention: first turn must be user
    if out and out[0]["role"] == "assistant":
        out.insert(0, {"role": "user", "content": "(I have sat down quietly.)"})
    return out


# ---- Local Feedback & 'Say it like this' Rewrite ---------------------------------------------------------------------

class RewriteScreen(kit.KitScreen):
    """Focused text screen for writing a 'say it like this' preference rewrite."""
    name = "pray_rewrite"

    def __init__(self, app, initial: str, on_save: Callable[[str], None]) -> None:
        super().__init__(app)
        self.text0 = initial or ""
        self.on_save = on_save
        self.ed = _next_ed("prayrw")
        self.app.text = self.text0

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Say it like this", "Save", HOT_RW_SAVE)
        y = d.text_wrap(
            SANS, 9.8, MARGIN, HEADER_H + 18, W, 0, 0, LEFT, DARK,
            "Write how you wish the guide had responded. Saved locally in feedback.jsonl for future tuning.",
        ) + 18
        d.hline(MARGIN, DW - MARGIN, y - 8, 1.5, BLACK)
        d.editor(self.ed, MARGIN, W, 11.2, y, DH - 36, slate.KB_TOP - 18, kb=True, text=self.text0)
        with d.when("empty"):
            d.text(SANS, 11.2, MARGIN, y, GRAY, "Example: Shorter, warmer, fewer questions…")

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_RW_SAVE:
            self.on_save((self.app.text or "").strip())
            self.app.pop()


class FeedbackSheet(kit.SheetScreen):
    """Subtle local preference capture (thumbs up/down + optional rewrite) saved to feedback.jsonl."""
    name = "pray_feedback"
    title = "How did that feel?"

    def __init__(self, app, sit: store.Sitting, on_saved: "Callable[[], None] | None" = None) -> None:
        super().__init__(app)
        self.sit = sit
        self.on_saved = on_saved
        self.rating: str = str(sit.get("rating") or "")
        self.note: str = str(sit.get("feedback_note") or "")

    def body(self, d: Draw, x: float, y: float, w: float, foot: float) -> None:
        d.text_wrap(
            SANS, 9.6, x, y, w, 2, 0, CENTRE, DARK,
            "Saved only on this CyberSlate to help shape future prompts or local tuning.",
        )
        by = y + 74
        bw = (w - 18) / 2.0
        d.button(HOT_FB_UP, x, by, bw, 82, "Helpful", 1 if self.rating == "up" else 0)
        d.button(HOT_FB_DOWN, x + bw + 18, by, bw, 82, "Off-tone", 1 if self.rating == "down" else 0)

        ny = by + 106
        d.text_box(SEMI, 9.4, x, ny, w, 30, LEFT, GRAY, "Say it like this (optional)")
        box_y = ny + 34
        box_h = 112.0
        d.round_rect(x, box_y, w, box_h, 14, PALE)
        d.round_frame(x, box_y, w, box_h, 14, 1.8, BLACK)
        if self.note:
            d.text_wrap(SANS, 9.8, x + 16, box_y + 14, w - 32, 3, 0, LEFT, BLACK, self.note)
        else:
            d.text_wrap(SANS, 9.6, x + 16, box_y + 18, w - 32, 2, 0, LEFT, GRAY, "Tap to write a preferred phrasing…")
        d.hot_shape(HOT_FB_NOTE, x, box_y, w, box_h, x, box_y, w, box_h, 14)

        d.button(HOT_FB_DONE, x, foot - 34 - 84, w, 84, "Save & Close", 1)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_FB_UP:
            self.rating = "" if self.rating == "up" else "up"
            self.app.redraw(RD_FAST)
        elif hot == HOT_FB_DOWN:
            self.rating = "" if self.rating == "down" else "down"
            self.app.redraw(RD_FAST)
        elif hot == HOT_FB_NOTE:
            def got(txt: str) -> None:
                self.note = txt
                self.app.redraw()
            self.app.push(RewriteScreen, self.note, got)
        elif hot == HOT_FB_DONE:
            if self.rating or self.note:
                self.app.store.record_feedback(self.sit, self.rating or "note", self.note)
                self.app.logm("pray: feedback saved (%s)" % (self.rating or "note"))
                self.app.toast("Saved locally")
            self.app.pop()
            if self.on_saved:
                self.on_saved()


# ---- Spoken Sitting (Headset Voice Stage) ----------------------------------------------------------------------------

class SpokenSitting(stage.Stage):
    """One-on-one spoken contemplation on stage.Stage, with VoiceOver & instant Type fallback."""
    name = "pray_spoken"
    right_label = "Note"
    show_type_switch = True

    def __init__(
        self,
        app,
        persona: personas.Persona,
        sit: store.Sitting,
        tradition_note: str = "",
    ) -> None:
        super().__init__(app)
        self.persona = persona
        self.sit = sit
        self.tradition_note = tradition_note
        self.title = persona["short"]
        self.voice = {persona["id"]: persona["voice"]}

    def name_of(self, who: str) -> str:
        if who == self.persona["id"]:
            return self.persona["name"]
        return who

    def draw_top(self, d: Draw, top: float) -> float:
        parts = []
        if self.sit.get("style") == "hall":
            parts.append("Meditation Hall · 1-on-1")
        elif self.sit.get("style") == "learn":
            parts.append("Learning Mode")
        else:
            parts.append(self.persona["tradition"])
        if self.sit.get("theme"):
            parts.append(self.sit["theme"])
        line = " · ".join(parts)
        d.text_box(SANS, 8.6, MARGIN, top - 6, W, 28, LEFT, GRAY, self.app.fit_text(line, SANS, 8.6, W))
        d.hline(MARGIN, DW - MARGIN, top + 24, 1.0, LIGHT)
        return top + 36

    def enter(self) -> None:
        msgs = self.sit.get("messages") or []
        if not msgs:
            if self.sit.get("style") == "hall" and self.sit.get("talk"):
                opening = (
                    "Welcome back from silence. What stayed with you from the talk or the quiet practice?"
                )
            else:
                opening = self.persona["opening"]
            msgs.append({"role": "assistant", "text": opening, "at": time.time()})
            self.sit["messages"] = msgs
            self.app.store.save_sitting(self.sit)
            if self.app.preview:
                self.show(self.persona["id"], opening)
                self.yours = True
                self.app.redraw()
            else:
                self.say(self.persona["id"], opening, self.your_turn)
        else:
            last_a = ""
            for m in reversed(msgs):
                if m.get("role") == "assistant":
                    last_a = str(m.get("text") or "")
                    break
            self.show(self.persona["id"], last_a or self.persona["opening"])
            self.your_turn()

    def sent(self, text: str) -> None:
        self.sit["messages"].append({"role": "user", "text": text, "at": time.time()})
        self.app.store.save_sitting(self.sit)
        self.busy = "%s is reflecting…" % self.persona["short"]
        self.show("You", text)
        self.app.redraw(RD_FAST)

        sys_prompt = personas.build_system_prompt(
            self.persona,
            style=self.sit.get("style") or "open",
            spoken=True,
            hall_phase="dialogue" if self.sit.get("style") == "hall" else "",
            theme=self.sit.get("theme") or "",
            tradition_note=self.tradition_note,
        )
        req_msgs = _api_messages(self.sit)
        if self.sit.get("talk"):
            sys_prompt += "\n\nSHORT TALK JUST GIVEN:\n" + self.sit["talk"][:1200]

        def got(ok: bool, reply: str) -> None:
            self.busy = ""
            if not ok or not reply.strip():
                self.note = reply if not ok and reply else "Model didn't respond. Try again or switch to Type."
                self.yours = True
                self.app.redraw()
                return
            self.sit["messages"].append({"role": "assistant", "text": reply.strip(), "at": time.time()})
            self.app.store.save_sitting(self.sit)
            self.app.logm("pray: spoken reply (%d chars)" % len(reply.strip()))
            self.say(self.persona["id"], reply.strip(), self.your_turn)

        self.request_chat(self.persona["id"], sys_prompt, req_msgs, got, max_tokens=500, voiced=True)

    def right_tap(self) -> None:
        self.hush()
        FeedbackSheet.over(self.app, self.sit)

    def type_tap(self) -> None:
        self.sit["mode"] = "quiet"
        self.app.store.save_sitting(self.sit)
        self.app.replace_top(QuietSitting, self.persona, self.sit, self.tradition_note)


# ---- Quiet / Written Prayer & Reflection Sitting ---------------------------------------------------------------------

class QuietSitting(kit.KitScreen):
    """Silent prayer-book dialogue screen with generous e-ink typography and clean compose view."""
    name = "pray_quiet"

    def __init__(
        self,
        app,
        persona: personas.Persona,
        sit: store.Sitting,
        tradition_note: str = "",
    ) -> None:
        super().__init__(app)
        self.persona = persona
        self.sit = sit
        self.tradition_note = tradition_note
        self.composing: bool = False
        self.ed: str = _next_ed("prayq")
        self.draft_text: str = ""
        self.streaming: str = ""
        self.busy: bool = False
        self.error: str = ""
        self._job: int = 0
        self._last_stream_draw: float = 0.0
        self.page: int = -1   # -1 means jump to last page on layout
        self._pages: "list[list[dict]]" = []
        self._layout_sig = None

    def enter(self) -> None:
        msgs = self.sit.get("messages") or []
        if not msgs:
            if self.sit.get("style") == "hall" and self.sit.get("talk"):
                opening = "Welcome back from silence. What stayed with you from the talk or the quiet practice?"
            else:
                opening = self.persona["opening"]
            msgs.append({"role": "assistant", "text": opening, "at": time.time()})
            self.sit["messages"] = msgs
            self.app.store.save_sitting(self.sit)
        self.page = -1
        self._layout_sig = None

    def _display_msgs(self) -> "list[dict]":
        out = [dict(m) for m in (self.sit.get("messages") or [])]
        if self.streaming:
            out.append({"role": "assistant", "text": self.streaming, "at": time.time()})
        elif self.busy:
            out.append({"role": "status", "text": "%s is reflecting…" % self.persona["short"], "at": time.time()})
        return out

    def _paginate(self, band_h: float) -> None:
        msgs = self._display_msgs()
        sig = (len(msgs), msgs[-1]["text"] if msgs else "", round(band_h, 1))
        if sig == self._layout_sig and self._pages:
            return
        self._layout_sig = sig
        a = self.app
        blocks: "list[dict]" = []
        for m in msgs:
            role = m.get("role") or "assistant"
            txt = str(m.get("text") or "").strip()
            if not txt:
                continue
            if role == "user":
                uw = W - 64.0
                h = a.rich_h(uw - 28.0, stage.md_escape(txt), 10.6) + 34.0
                blocks.append({"role": "user", "text": txt, "h": h, "w": uw})
            elif role == "status":
                blocks.append({"role": "status", "text": txt, "h": 42.0, "w": W})
            else:
                h = 30.0 + a.rich_h(W, txt, 11.4) + 18.0
                blocks.append({"role": "assistant", "text": txt, "h": h, "w": W})

        pages: "list[list[dict]]" = []
        cur: "list[dict]" = []
        used = 0.0
        gap = 16.0
        for blk in blocks:
            need = blk["h"] + (gap if cur else 0.0)
            if cur and used + need > band_h:
                pages.append(cur)
                cur = [blk]
                used = blk["h"]
            else:
                cur.append(blk)
                used += need
        if cur or not pages:
            pages.append(cur)
        self._pages = pages
        if self.page < 0 or self.page >= len(pages):
            self.page = len(pages) - 1

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header(self.persona["short"], "Note", HOT_FEEDBACK)

        # Subtle context strip under header
        sub_y = HEADER_H + 8.0
        tag = "Learning Mode" if self.sit.get("style") == "learn" else (
            "Meditation Hall · 1-on-1" if self.sit.get("style") == "hall" else self.persona["tradition"]
        )
        if self.sit.get("theme"):
            tag = "%s · %s" % (tag, self.sit["theme"])
        d.text_box(SANS, 8.6, MARGIN, sub_y, W, 26, LEFT, GRAY, a.fit_text(tag, SANS, 8.6, W))
        d.hline(MARGIN, DW - MARGIN, sub_y + 28, 1.0, LIGHT)
        top = sub_y + 38.0

        if self.composing:
            # Show the last assistant message above a clean full-width composer (action bar sits above editor Y band)
            bar_y = slate.KB_TOP - 200.0
            last_a = ""
            for m in reversed(self.sit.get("messages") or []):
                if m.get("role") == "assistant":
                    last_a = str(m.get("text") or "")
                    break
            with d.clip(0, top, DW, max(60.0, bar_y - top - 12)):
                d.text_box(SEMI, 9.0, MARGIN, top, W, 26, LEFT, GRAY, self.persona["name"])
                d.rich(MARGIN, top + 30, W, last_a or self.persona["opening"], 10.6)

            d.hline(0, DW, bar_y - 8, 1.5, BLACK)
            send_w, cancel_w, bh = 140.0, 102.0, 50.0
            d.text_box(BOLD, 9.4, MARGIN, bar_y + 2, W - send_w - cancel_w - 24, bh, LEFT, DARK, "Your reply")
            cx = DW - MARGIN - send_w - 12.0 - cancel_w
            d.small_button(HOT_Q_CANCEL, cx, bar_y + 2, cancel_w, bh, "Hide")
            d.button(HOT_Q_SEND, DW - MARGIN - send_w, bar_y + 2, send_w, bh, "Send", 1)

            ed_y = bar_y + bh + 14.0
            ed_bot = slate.KB_TOP - 12.0
            d.hline(MARGIN, DW - MARGIN, ed_y - 6, 1.0, LIGHT)
            d.editor(
                self.ed, MARGIN, W, 11.0,
                ed_y, ed_bot, ed_bot,
                kb=True, text=self.draft_text, page_keys=0,
            )
            with d.when("empty"):
                d.text(SANS, 10.8, MARGIN, ed_y, GRAY, "Write a reflection or prayer…")
            return

        # Full-screen serene reading mode
        foot_h = 112.0
        pager_h = 46.0
        band_h = DH - foot_h - pager_h - top
        self._paginate(band_h)
        cur_blocks = self._pages[self.page] if self._pages else []

        y = top
        with d.clip(0, top, DW, band_h + 6):
            for blk in cur_blocks:
                role = blk["role"]
                if role == "user":
                    uw = blk["w"]
                    ux = DW - MARGIN - uw
                    bh = blk["h"]
                    d.round_rect(ux, y, uw, bh, 16, PALE)
                    d.round_frame(ux, y, uw, bh, 16, 1.5, BLACK)
                    d.rich(ux + 14, y + 14, uw - 28, stage.md_escape(blk["text"]), 10.6)
                    y += bh + 16.0
                elif role == "status":
                    d.text_box(SEMI, 10.0, MARGIN, y + 6, W, 32, LEFT, GRAY, blk["text"])
                    y += blk["h"] + 12.0
                else:
                    d.text_box(SEMI, 9.2, MARGIN, y, W, 26, LEFT, GRAY, self.persona["name"])
                    ny = d.rich(MARGIN, y + 30, W, blk["text"], 11.4)
                    y = max(y + blk["h"], ny + 14.0) + 14.0

        # Subtle pager / error row above compose bar
        py = DH - foot_h - pager_h + 4.0
        if self.error:
            d.text_box(SANS, 8.8, MARGIN, py, W, 34, LEFT, DARK, a.fit_text(self.error, SANS, 8.8, W))
        elif len(self._pages) > 1:
            n = len(self._pages)
            d.text_box(SANS, 8.8, MARGIN, py + 4, 180, 32, LEFT, GRAY, "Page %d of %d" % (self.page + 1, n))
            bw = 92.0
            if self.page > 0:
                d.small_button(HOT_Q_PREV, DW - MARGIN - 2 * bw - 10, py, bw, 38, "Prev")
            if self.page + 1 < n:
                d.small_button(HOT_Q_NEXT, DW - MARGIN - bw, py, bw, 38, "Next")

        # Bottom calm write bar + Spoken switch
        fy = DH - foot_h + 10.0
        d.hline(0, DW, fy - 10.0, 1.2, LIGHT)
        sp_w = 134.0
        bar_w = W - sp_w - 14.0
        d.round_rect(MARGIN, fy, bar_w, 82, 18, WHITE)
        d.round_frame(MARGIN, fy, bar_w, 82, 18, 2.2, BLACK)
        lbl = "Reflecting…" if self.busy else "Write a reflection or prayer…"
        d.text_box(SANS, 10.4, MARGIN + 20, fy, bar_w - 40, 82, LEFT, GRAY, lbl)
        if not self.busy:
            d.hot_shape(HOT_Q_WRITE, MARGIN, fy, bar_w, 82, MARGIN, fy, bar_w, 82, 18)
        d.button(HOT_Q_SPOKEN, MARGIN + bar_w + 14.0, fy, sp_w, 82, "Speak", 0)

    def _send_text(self, text: str) -> None:
        t = " ".join(text.split())
        if not t:
            return
        self.composing = False
        self.draft_text = ""
        self.app.text = ""
        self.app.keyboard(False)
        self.error = ""
        self.sit["messages"].append({"role": "user", "text": t, "at": time.time()})
        self.app.store.save_sitting(self.sit)
        self.busy = True
        self.streaming = ""
        self.page = -1
        self._layout_sig = None
        self.app.redraw(RD_FAST)

        sys_prompt = personas.build_system_prompt(
            self.persona,
            style=self.sit.get("style") or "open",
            spoken=False,
            hall_phase="dialogue" if self.sit.get("style") == "hall" else "",
            theme=self.sit.get("theme") or "",
            tradition_note=self.tradition_note,
        )
        if self.sit.get("talk"):
            sys_prompt += "\n\nSHORT TALK JUST GIVEN:\n" + self.sit["talk"][:1200]
        req_msgs = _api_messages(self.sit)
        buf: "list[str]" = []

        def on(w, v):
            if w == "text":
                buf.append(v)
                self.streaming = "".join(buf)
                now = time.monotonic()
                if now - self._last_stream_draw > 0.85:
                    self._last_stream_draw = now
                    self.page = -1
                    self._layout_sig = None
                    self.app.redraw(RD_FAST)
            elif w in ("done", "err", "stopped"):
                self._job = 0
                self.busy = False
                self.streaming = ""
                txt = "".join(buf).strip()
                if w == "done" and txt:
                    self.sit["messages"].append({"role": "assistant", "text": txt, "at": time.time()})
                    self.app.store.save_sitting(self.sit)
                    self.app.logm("pray: quiet reply (%d chars)" % len(txt))
                elif w == "err":
                    self.error = str(v or "Could not reach the model.")
                self.page = -1
                self._layout_sig = None
                self.app.redraw()

        self._job = self.app.llm_turn(
            {
                "model": "",
                "system": sys_prompt,
                "effort": "none",
                "max_tokens": 600,
                "messages": req_msgs,
            },
            on,
        )

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_FEEDBACK:
            if self.composing:
                self.draft_text = self.app.text or ""
                self.composing = False
                self.app.keyboard(False)
            FeedbackSheet.over(self.app, self.sit)
        elif hot == HOT_Q_WRITE:
            self.composing = True
            self.ed = _next_ed("prayq")
            self.app.text = self.draft_text
            self.app.redraw(RD_FAST)
        elif hot == HOT_Q_CANCEL:
            self.draft_text = self.app.text or ""
            self.composing = False
            self.app.keyboard(False)
            self.app.redraw(RD_FAST)
        elif hot == HOT_Q_SEND:
            self._send_text(self.app.text or self.draft_text)
        elif hot == HOT_Q_SPOKEN:
            self.sit["mode"] = "spoken"
            self.app.store.save_sitting(self.sit)
            self.app.replace_top(SpokenSitting, self.persona, self.sit, self.tradition_note)
        elif hot == HOT_Q_PREV and self.page > 0:
            self.page -= 1
            self.app.redraw(RD_FAST)
        elif hot == HOT_Q_NEXT and self.page + 1 < len(self._pages):
            self.page += 1
            self.app.redraw(RD_FAST)

    def other(self, e: Ev) -> None:
        if e.type == "enter" and self.composing:
            self._send_text(e.text or self.app.text or "")
        elif e.type == "kb" and not e.kb and self.composing:
            self.draft_text = self.app.text or ""
            self.composing = False
            self.app.redraw(RD_FAST)
        elif (e.type == "swipe" or e.type == "key") and not self.composing:
            nxt = e.dir == "left" if e.type == "swipe" else e.key == "pagedown"
            prv = e.dir == "right" if e.type == "swipe" else e.key == "pageup"
            if nxt and self.page + 1 < len(self._pages):
                self.page += 1
                self.app.redraw(RD_FAST)
            elif prv and self.page > 0:
                self.page -= 1
                self.app.redraw(RD_FAST)

    def leave(self) -> None:
        if self._job:
            try:
                self.app.cancel(self._job)
            except Exception:
                pass
            self._job = 0


# ---- 3-Part Meditation Hall (Talk -> Timed Practice w/ Bell -> 1-on-1) -----------------------------------------------

class HallScreen(kit.KitScreen):
    """Meditation Hall flow: 1. Short talk -> 2. Quiet practice timer with bell -> 3. One-on-one sitting."""
    name = "pray_hall"

    def __init__(
        self,
        app,
        persona: personas.Persona,
        spoken: bool = False,
        tradition_note: str = "",
        initial_phase: str = "talk",
    ) -> None:
        super().__init__(app)
        self.persona = persona
        self.spoken = spoken
        self.tradition_note = tradition_note
        self.phase: str = initial_phase          # "talk" | "practice"
        self.theme_idx: int = 0
        self.talk_text: str = ""
        self.talk_busy: bool = False
        self.talk_err: str = ""
        self.talk_page: int = 0
        self._talk_pages: "list[float]" = [0.0, 1.0]
        self._talk_key = None
        self._job: int = 0
        self._vo: "voiceover.VoiceOver | None" = None
        self._gen: int = 0

        # Practice timer state
        self.dur_min: int = 3
        self.timer_state: str = "ready"          # "ready" | "running" | "paused" | "done"
        self.left_s: float = float(self.dur_min * 60)
        self._tick_t0: float = 0.0

    def theme(self) -> str:
        ts = self.persona.get("themes") or ["Presence and compassion"]
        return ts[self.theme_idx % len(ts)]

    def enter(self) -> None:
        if not self.app.preview:
            try:
                self.app.tone_events(lambda _w, _v: None)
            except Exception:
                pass
        if self.phase == "talk":
            if self.app.preview:
                self.talk_text = (
                    "When you sit down for a few quiet minutes, you do not have to force the mind to be empty. "
                    "Notice the breath arriving on its own, and notice every time attention drifts into tomorrow's plans.\n\n"
                    "Each return—gentle, unhurried, without scolding yourself—is the practice itself. "
                    "Let us sit together for a few quiet minutes now, and then talk about whatever surfaced."
                )
            else:
                self._fetch_talk()

    def _stop_talk_audio(self) -> None:
        self._gen += 1
        if self._vo:
            self._vo.stop()
        if self._job:
            try:
                self.app.cancel(self._job)
            except Exception:
                pass
            self._job = 0

    def _fetch_talk(self) -> None:
        self._stop_talk_audio()
        self.talk_busy = True
        self.talk_err = ""
        self.talk_text = ""
        self.talk_page = 0
        self._talk_key = None
        self.app.redraw(RD_FAST)

        sys_prompt = personas.build_system_prompt(
            self.persona,
            style="hall",
            spoken=self.spoken,
            hall_phase="talk",
            theme=self.theme(),
            tradition_note=self.tradition_note,
        )
        buf: "list[str]" = []
        gen = self._gen

        def on(w, v):
            if gen != self._gen:
                return
            if w == "text":
                buf.append(v)
            elif w in ("done", "err", "stopped"):
                self._job = 0
                self.talk_busy = False
                txt = "".join(buf).strip()
                if w == "done" and txt:
                    self.talk_text = txt
                    self._talk_key = None
                    self.app.logm("pray: hall talk ready (%d chars)" % len(txt))
                    if self.spoken:
                        self._speak_talk(txt)
                else:
                    self.talk_err = str(v or "")
                    self.talk_text = (
                        "Take a quiet seat and let the noise of the day settle around you. "
                        "Today's theme is '%s'. Notice what is already here—breath, body, and sound—without needing "
                        "to fix it first.\n\nWhen you are ready, tap Begin Practice for a few minutes of quiet."
                        % self.theme()
                    )
                self.app.redraw()

        self._job = self.app.llm_turn(
            {
                "model": "",
                "system": sys_prompt,
                "effort": "none",
                "max_tokens": 480,
                "messages": [{"role": "user", "content": "Please share today's short talk on: %s" % self.theme()}],
            },
            on,
        )

    def _speak_talk(self, txt: str) -> None:
        if self.app.preview:
            return
        ss = stage.sentences(txt)
        if not ss:
            return
        if self._vo is None:
            self._vo = voiceover.VoiceOver(self.app, self.persona["voice"])
        vo = self._vo
        vo.want(ss)
        gen = self._gen

        def nxt(k: int) -> None:
            if gen != self._gen or self.phase != "talk" or k >= len(ss):
                return
            if not vo.ready(ss[k]):
                self.app.after(0.2, lambda: nxt(k))
                return
            if vo.why or not vo.have(ss[k]):
                return
            vo.say(ss[k], lambda: nxt(k + 1), 1.0)

        nxt(0)

    # ---- Practice timer ----

    def _start_timer(self) -> None:
        if self.timer_state == "done":
            self.left_s = float(self.dur_min * 60)
        self.timer_state = "running"
        self._tick_t0 = time.monotonic()
        _chime(self.app)
        self.app.logm("pray: hall timer started (%dm)" % self.dur_min)
        self.app.redraw(RD_FAST)
        self._schedule_timer_tick()

    def _pause_timer(self) -> None:
        if self.timer_state == "running":
            self.left_s = max(0.0, self.left_s - (time.monotonic() - self._tick_t0))
            self.timer_state = "paused"
            self.app.redraw(RD_FAST)

    def _schedule_timer_tick(self) -> None:
        if self.timer_state != "running" or self.phase != "practice":
            return
        gen = self._gen
        # E-ink calm cadence: refresh every 15s when > 60s left, every 5s in final minute
        step = 15.0 if self.left_s > 60.0 else min(5.0, max(1.0, self.left_s))

        def tick() -> None:
            if gen != self._gen or self.timer_state != "running" or self.phase != "practice":
                return
            now = time.monotonic()
            self.left_s = max(0.0, self.left_s - (now - self._tick_t0))
            self._tick_t0 = now
            if self.left_s <= 0.4:
                self.left_s = 0.0
                self.timer_state = "done"
                _chime(self.app)
                self.app.redraw()
                return
            self.app.redraw(RD_FAST)
            self._schedule_timer_tick()

        self.app.after(step, tick)

    def _continue_to_sitting(self) -> None:
        self._stop_talk_audio()
        sit = self.app.store.new_sitting(
            self.persona,
            style="hall",
            mode="spoken" if self.spoken else "quiet",
            theme=self.theme(),
            talk=self.talk_text,
            practice_min=self.dur_min,
        )
        self.app.store.save_sitting(sit)
        cls = SpokenSitting if self.spoken else QuietSitting
        self.app.replace_top(cls, self.persona, sit, self.tradition_note)

    def _draw_steps(self, d: Draw, y: float) -> float:
        steps = [("1 Talk", self.phase == "talk"), ("2 Practice", self.phase == "practice"), ("3 Sit", False)]
        sw = W / 3.0
        d.round_rect(MARGIN, y, W, 42, 14, PALE)
        d.round_frame(MARGIN, y, W, 42, 14, 1.5, BLACK)
        for i, (lbl, active) in enumerate(steps):
            sx = MARGIN + i * sw
            if active:
                d.round_rect(sx + 2, y + 2, sw - 4, 38, 12, BLACK)
                d.text_box(BOLD, 9.2, sx, y, sw, 42, CENTRE, WHITE, lbl)
            else:
                d.text_box(SEMI, 9.2, sx, y, sw, 42, CENTRE, DARK, lbl)
        return y + 58.0

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(self.persona["short"])
        top = self._draw_steps(d, HEADER_H + 12.0)

        if self.phase == "talk":
            d.text_box(SEMI, 9.2, MARGIN, top, W - 208, 30, LEFT, GRAY, "SHORT TALK · THEME")
            d.small_button(HOT_H_THEME, DW - MARGIN - 196, top - 6, 196, 40, "New theme")
            ty = d.text_wrap(BOLD, 11.4, MARGIN, top + 34, W, 2, 0, LEFT, BLACK, self.theme()) + 12.0
            d.hline(MARGIN, DW - MARGIN, ty, 1.2, LIGHT)
            body_y = ty + 16.0
            foot_y = DH - 118.0
            band = foot_y - body_y - 44.0

            if self.talk_busy:
                d.text_wrap(SANS, 10.6, MARGIN, body_y + 24, W, 2, 0, LEFT, GRAY,
                            "%s is preparing a short talk…" % self.persona["name"])
            else:
                md = self.talk_text or ""
                key = (md, round(band, 1))
                if key != self._talk_key:
                    self._talk_key = key
                    cuts = self.app.rich_cuts(W, md, 11.6, 1.0)
                    h = float(cuts[0]) if cuts else 0.0
                    lines = sorted(float(c) for c in cuts[1:]) + [h]
                    starts, prev = [0.0], 0.0
                    for t in lines:
                        if t - starts[-1] > band:
                            starts.append(prev if prev > starts[-1] else t)
                        prev = t
                    if len(starts) > 1 and h - starts[-1] < 1:
                        starts.pop()
                    self._talk_pages = starts + [h + 1]
                    self.talk_page = max(0, min(self.talk_page, max(0, len(self._talk_pages) - 2)))
                n = max(1, len(self._talk_pages) - 1)
                p = max(0, min(self.talk_page, n - 1))
                d.rich(MARGIN, body_y, W, md, 11.6, self._talk_pages[p], self._talk_pages[p + 1])
                if n > 1:
                    py = foot_y - 42.0
                    d.text_box(SANS, 8.6, MARGIN, py + 4, 180, 30, LEFT, GRAY, "Page %d of %d" % (p + 1, n))
                    if p > 0:
                        d.small_button(HOT_H_PREV, DW - MARGIN - 194, py, 92, 36, "Prev")
                    if p + 1 < n:
                        d.small_button(HOT_H_NEXT, DW - MARGIN - 92, py, 92, 36, "Next")

            d.button(HOT_H_BEGIN, MARGIN, foot_y, W, 86, "Begin Quiet Practice", 1)
            return

        # ---- Phase 2: Guided Silence & Breathing Timer ----
        # Duration pills
        d.text_box(SEMI, 9.2, MARGIN, top, W, 28, CENTRE, GRAY, "SILENT PRACTICE DURATION")
        py = top + 36.0
        pw = (W - 4 * 10.0) / 5.0
        for i, mins in enumerate(HALL_DURS):
            px = MARGIN + i * (pw + 10.0)
            sel = (self.dur_min == mins)
            d.round_rect(px, py, pw, 48, 14, BLACK if sel else WHITE)
            d.round_frame(px, py, pw, 48, 14, 2, BLACK)
            d.text_box(BOLD if sel else SEMI, 9.6, px, py, pw, 48, CENTRE, WHITE if sel else BLACK, "%d m" % mins)
            d.hot_shape(HOT_H_DUR0 + i, px, py, pw, 48, px, py, pw, 48, 14)

        # Serene concentric ring & countdown clock
        cx, cy = DW / 2.0, py + 230.0
        d.ring(cx, cy, 134, 2.0, LIGHT)
        d.ring(cx, cy, 116, 4.0 if self.timer_state == "running" else 2.5, BLACK)
        rem = int(self.left_s + 0.5)
        clock = "%d:%02d" % (rem // 60, rem % 60)
        d.text_box(BOLD, 30.0, cx - 108, cy - 42, 216, 68, CENTRE, BLACK, clock)
        status_lbl = (
            "In stillness…" if self.timer_state == "running" else
            "Practice complete" if self.timer_state == "done" else
            "Paused" if self.timer_state == "paused" else
            "Bell sounds at start & end"
        )
        d.text_box(SANS, 9.0, cx - 104, cy + 32, 208, 30, CENTRE, GRAY, status_lbl)

        # Gentle practice cue
        cue_y = cy + 168.0
        d.round_rect(MARGIN, cue_y, W, 128, 18, PALE)
        d.round_frame(MARGIN, cue_y, W, 128, 18, 1.5, BLACK)
        d.text_wrap(SANS, 10.4, MARGIN + 24, cue_y + 20, W - 48, 4, 0, CENTRE, DARK, self.persona["practice"])

        # Footer controls
        fy = DH - 118.0
        bw = (W - 16.0) / 2.0
        if self.timer_state == "running":
            d.button(HOT_H_START, MARGIN, fy, bw, 86, "Pause", 0)
            d.button(HOT_H_SKIP, MARGIN + bw + 16.0, fy, bw, 86, "1-on-1 Now", 1)
        elif self.timer_state == "done":
            d.button(HOT_H_START, MARGIN, fy, bw, 86, "Sit Again", 0)
            d.button(HOT_H_SKIP, MARGIN + bw + 16.0, fy, bw, 86, "Continue to 1-on-1", 1)
        else:
            lbl = "Resume" if self.timer_state == "paused" else "Start Bell"
            d.button(HOT_H_START, MARGIN, fy, bw, 86, lbl, 1)
            d.button(HOT_H_SKIP, MARGIN + bw + 16.0, fy, bw, 86, "Skip to 1-on-1", 0)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_H_THEME:
            self.theme_idx += 1
            self._fetch_talk()
        elif hot == HOT_H_BEGIN:
            self._stop_talk_audio()
            self.phase = "practice"
            self.left_s = float(self.dur_min * 60)
            self.timer_state = "ready"
            self.app.redraw()
        elif hot == HOT_H_PREV and self.talk_page > 0:
            self.talk_page -= 1
            self.app.redraw(RD_FAST)
        elif hot == HOT_H_NEXT and self.talk_page + 1 < len(self._talk_pages) - 1:
            self.talk_page += 1
            self.app.redraw(RD_FAST)
        elif HOT_H_DUR0 <= hot < HOT_H_DUR0 + len(HALL_DURS):
            self.dur_min = HALL_DURS[hot - HOT_H_DUR0]
            self.timer_state = "ready"
            self._gen += 1
            self.left_s = float(self.dur_min * 60)
            self.app.redraw(RD_FAST)
        elif hot == HOT_H_START:
            if self.timer_state == "running":
                self._pause_timer()
            else:
                self._start_timer()
        elif hot == HOT_H_SKIP:
            self._continue_to_sitting()

    def leave(self) -> None:
        self._stop_talk_audio()
        try:
            self.app.hush()
        except Exception:
            pass
