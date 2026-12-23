"""
kit_audio.py — audio Player, voice CallScreen, voice_card helpers, VoiceDock, and live streaming transcript text.
"""
import json
import os
import re
import time
from typing import Any, Callable

import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT,
    MARGIN, RD_FAST, RIGHT, SANS, SEMI, WHITE, Draw, Ev, Screen,
)
from kit_screens import App, CallButton, Confirm, KitScreen, trash_button, trash_icon

# ---- a recording's player, on a screen ----------------------------------------------------------------------------------
HOT_PLAY, HOT_SCRUB, HOT_PPREV, HOT_PBACK, HOT_PFWD, HOT_PNEXT, HOT_PSLOWER, HOT_PFASTER, HOT_PPAUSE = 9120, 9121, 9122, 9123, 9124, 9125, 9126, 9127, 9128
TRACK_X0, TRACK_X1 = MARGIN + 10, DW - MARGIN - 10


class Player:
    """The audio players' controls for one file, as a part of a screen: the scrubbing bar (a tap moves there), where
    it is and what is left, stateless [ « 15s | ⏸ Pause ] and [ ▶ Play | 15s » ] transport controls, and the speed.

        self.player = kit.Player(self.app, path, secs)        # in enter()
        self.player.draw(d, y)                                # in draw(): H high; beside its speed (at
                                                              # y + Player.SIDE_Y, right of x = 250) is the screen's
        if self.player.tap(e): redraw                          # in a tap
        self.player.stop()                                    # in leave()
    BUSY(): a sentence when it can't play now ("A recording is on"), else None. The speed is kept in app.data
    (player.json), for all of the app's recordings. `shown` False while another screen is over its own (it plays
    on: a memo's words read while it is heard): it keeps its place and draws nothing; True again at the resume.
    `on_pos(ms)`: called with each position (once a second) while it plays, shown or not (a transcript that follows
    along), and with -1 when it stops.
    COMPACT: H_COMPACT high: the scrubbing bar + speed pill on the left with stateless [ « 15s | ⏸ ] · [ ▶ | 15s » ]
    split pills on the right."""
    H = 250.0
    SIDE_Y = H - 46
    H_COMPACT = 118.0

    def __init__(self, app, path, secs, busy=None, compact=False, docked=False):
        self.app, self.path, self.secs, self.busy, self.compact = app, path, secs, busy, compact
        self.docked = docked   # its Pause, Play and skips are the dock's (the screen draws self.dock(d)): none here
        self.tx0, self.tx1 = (TRACK_X0, MARGIN + (DW - 2 * MARGIN) * 0.48 - 8) if compact and not docked else (TRACK_X0, TRACK_X1)
        self.playing, self.paused, self.ms, self.y = False, False, 0.0, 0.0
        self.shown = True
        self.on_pos: "Callable[[float], None] | None" = None
        self.rate = self.rate_ix()

    def rate_ix(self, set_to=None):
        p = os.path.join(self.app.data, "player.json")
        if set_to is not None:
            with open(p, "w") as f: json.dump({"rate": set_to}, f)
            return set_to
        try:
            with open(p) as f: r = int(json.load(f).get("rate", 2))
        except (OSError, ValueError, AttributeError): r = 2
        return max(0, min(len(slate.PLAYER_RATES) - 1, r))

    def pause_only(self):
        if self.playing and not self.paused:
            self.app.play_pause()
            self.paused = True
            return True
        return False

    def play_only(self):
        if self.playing and self.paused:
            self.app.play_resume()
            self.paused = False
            return True
        if not self.playing:
            self.play(self.ms if self.ms < self.secs * 1000 - 1000 else 0)
            return True
        return False

    def on_play(self, what, v):
        a = self.app
        if what == "len":
            if isinstance(v, (int, float)) and v > 0 and self.secs <= 0: self.secs = float(v) / 1000.0
            return
        if what == "button":
            b = int(v) if isinstance(v, (int, float)) else -1
            if b == 0:
                if self.playing and not self.paused: a.play_pause(); self.paused = True
                elif self.playing: a.play_resume(); self.paused = False
                else: self.play_only()
            elif b == 1:
                self.pause_only()
            elif b == 5:
                self.play_only()
            elif b == 2: self.stop()
            elif b in (3, 4) and self.playing: self.play(self.ms + (15000 if b == 3 else -15000))
            if self.shown or self.on_pos: a.redraw(RD_FAST)
            return
        if what == "pos":
            self.ms = float(v or 0)
            if self.on_pos: self.on_pos(self.ms)
            if not self.shown: return
            a.redraw(slate.RD_QUIET)   # (the bar and its times alone)
            if self.compact: a.update(MARGIN - 4, self.y, self.tx1 - MARGIN + 24, 104, "GL16")
            else: a.update(MARGIN - 4, self.y, DW - 2 * MARGIN + 8, 104, "GL16")
            return
        if what not in ("end", "err"): return
        if what == "end": self.ms = 0.0
        self.playing = self.paused = False
        if self.on_pos: self.on_pos(-1.0)   # (over: -1)
        if what == "err": a.toast(str(v))
        if self.shown: a.redraw(RD_FAST)

    def play(self, ms):   # from MS: playing (or moved there, if it plays)
        a = self.app
        ms = max(0.0, min(ms, self.secs * 1000 - 500))
        self.ms = ms
        why = self.busy() if self.busy else None
        if why: a.toast(why); return
        if self.playing and not self.paused: a.play_seek(ms)
        else:
            if self.paused: a.play_stop()
            self.playing, self.paused = True, False
            a.play(self.path, self.on_play, at=ms, rate=slate.PLAYER_RATES[self.rate])

    def stop(self):
        if self.playing or self.app._play == self.on_play:
            self.app.play_stop()
            self.playing = self.paused = False

    def _draw_spatial_pills(self, d, x0, x1, cy, h):
        is_play = self.playing and not self.paused
        is_pause = not is_play
        gap = 12.0
        pw = (x1 - x0 - gap) / 2.0
        r = h / 2.0
        y = cy - r
        # Left pill: [ « 15s | ⏸ Pause ]
        sw = pw * 0.39
        mw = pw - sw
        d.round_rect(x0, y, pw, h, r, WHITE)
        if is_pause:
            d.round_rect(x0 + sw, y, mw, h, r, BLACK)
            d.fill_rect(x0 + sw, y, r, h, BLACK)
        else:
            d.line(x0 + sw, y + 12, x0 + sw, y + h - 12, 1.5, LIGHT)
        d.round_frame(x0, y, pw, h, r, 2.5, BLACK)
        d.text_box(SEMI, 8.4, x0 + 4, y, sw - 6, h, CENTRE, BLACK, "« 15s")
        fg_p = WHITE if is_pause else BLACK
        px = x0 + sw + 20.0
        d.fill_rect(px - 5.5, cy - 7.5, 4.2, 15.0, fg_p)
        d.fill_rect(px + 2.0, cy - 7.5, 4.2, 15.0, fg_p)
        d.text_box(BOLD, 8.8, px + 11.0, y, mw - 35.0, h, LEFT, fg_p, "Pause")
        d.hot(HOT_PBACK, x0, y, sw, h, r)
        d.hot(HOT_PPAUSE, x0 + sw, y, mw, h, r)

        # Right pill: [ ▶ Play | 15s » ]
        rx = x0 + pw + gap
        d.round_rect(rx, y, pw, h, r, WHITE)
        if is_play:
            d.round_rect(rx, y, mw, h, r, BLACK)
            d.fill_rect(rx + mw - r, y, r, h, BLACK)
        else:
            d.line(rx + mw, y + 12, rx + mw, y + h - 12, 1.5, LIGHT)
        d.round_frame(rx, y, pw, h, r, 2.5, BLACK)
        fg_r = WHITE if is_play else BLACK
        tx = rx + 24.0
        d.polygon([tx - 5.0, cy - 8.0, tx + 8.5, cy, tx - 5.0, cy + 8.0], fg_r)
        d.text_box(BOLD, 8.8, tx + 13.0, y, mw - 40.0, h, LEFT, fg_r, "Play")
        d.text_box(SEMI, 8.4, rx + mw + 2, y, sw - 6, h, CENTRE, BLACK, "15s »")
        d.hot(HOT_PLAY, rx, y, mw, h, r)
        d.hot(HOT_PFWD, rx + mw, y, sw, h, r)

    def draw(self, d, y):
        self.y = y
        ty = y + 26 if self.compact else y + 30
        x0, x1 = self.tx0, self.tx1
        f = min(1.0, self.ms / 1000 / self.secs) if self.secs > 0 else 0
        kx = x0 + (x1 - x0) * f
        d.line(x0, ty, x1, ty, 6, LIGHT)
        d.line(x0, ty, kx, ty, 8, BLACK)
        d.disc(kx, ty, 12, BLACK)
        d.hot_plain(HOT_SCRUB, MARGIN - 10, ty - 28, x1 - MARGIN + 20, 50 if self.compact else 64)
        tty = ty + 24 if self.compact else ty + 18
        d.text_box(SANS, 8.8, MARGIN, tty, 150, 36, LEFT, DARK, clock(self.ms / 1000))
        d.text_box(SANS, 8.8, x1 - 150, tty, 150, 36, slate.RIGHT, DARK, "-" + clock(max(0, self.secs - self.ms / 1000)))
        if self.compact:
            if not self.docked: self._draw_spatial_pills(d, x1 + 20, DW - MARGIN, y + self.H_COMPACT / 2 - 4, 62.0)
            d.pspeed((x0 + x1) / 2 - 95, tty + 18, self.rate, HOT_PSLOWER, HOT_PFASTER)
            return
        self._draw_spatial_pills(d, MARGIN + 48, DW - MARGIN - 48, y + 132, 68.0)
        d.pspeed(MARGIN, y + self.SIDE_Y, self.rate, HOT_PSLOWER, HOT_PFASTER)

    def dock(self, d, hold="Record", right_hold=None):
        """Its Pause, Play and skips as the front buttons' dock at the screen's foot (docked=True; see key)."""
        d.dock_player(self.playing and not self.paused, 15, 15, hold, right_hold)

    def key(self, e):
        """A key of the dock's (d.dock_player): done, True (draw again); not its: False."""
        if e.type != "key" or not e.key.startswith("dock_"): return False
        if e.key == "dock_pause": self.pause_only()
        elif e.key == "dock_play": self.play_only()
        elif e.key in ("dock_back", "dock_fwd"):
            if self.playing: self.play(self.ms + (15000 if e.key == "dock_fwd" else -15000))
        else: return False
        return True

    def tap(self, e):
        """A tap on one of its controls: done, True (draw again); not its: False."""
        h, a = e.hot, self.app
        if h == HOT_PPAUSE:
            self.pause_only()
        elif h == HOT_PLAY:
            self.play_only()
        elif h == HOT_SCRUB: self.play((min(max(e.x, self.tx0), self.tx1) - self.tx0) / (self.tx1 - self.tx0) * self.secs * 1000)
        elif h == HOT_PPREV: self.play(0)
        elif h in (HOT_PBACK, HOT_PFWD): self.play(self.ms + (15000 if h == HOT_PFWD else -15000))
        elif h in (HOT_PSLOWER, HOT_PFASTER):
            self.rate = max(0, min(len(slate.PLAYER_RATES) - 1, self.rate + (1 if h == HOT_PFASTER else -1)))
            self.rate_ix(self.rate)
            if self.playing: a.play_rate(slate.PLAYER_RATES[self.rate])
        else: return False
        return True


def clock(secs):   # "0:12", "12:05"
    s = int(round(secs))
    return "%d:%02d" % (s // 60, s % 60)


# ---- a voice call, as a screen ------------------------------------------------------------------------------------------
CALL_SPEEDS = [0.6, 0.8, 1.0, 1.2, 1.4, 1.6, 1.8, 2.0]   # (steps of 0.2, as the players')
STATE_WORD = {"starting": "Calling…", "ringing": "Ringing…", "listening": "Listening", "hearing": "Hearing you", "thinking": "Thinking…",
              "speaking": "Speaking: talk to cut in", "ending": "Ending…", "off": "Call"}
CALL_STATE = dict(STATE_WORD, speaking="Speaking")   # (the call's line at the foot: short)
HOT_CALL, HOT_SLOWER, HOT_FASTER, HOT_BTN0 = 9101, 9102, 9103, 9110
LINE_PT, BUB_PX, BUB_PY, TAIL_H, GAP = 9.0, 18.0, 10.0, 16.0, 18.0   # (LINE_PT: the Agent's chat's size)
ROW_Y = HEADER_H + 16
BTN_H = 64.0


class CallScreen(Screen):
    """A spoken call through the headset (app.call) as a whole screen, laid out like the Agent's call: ‹ End, the
    title and the voice ▾ in the header; what was said fills the screen; the buttons, a status line, Push to talk and
    the voice's glyph at the foot. Opening the screen starts the call; ‹ End, Apps or the slate asleep ends it.

    Set (class attributes, or in __init__ before it is entered):
      title         the header
      instructions  who Claude is and what the call is for (how to talk on a call it knows already)
      opening       a stage direction, not shown: Claude speaks first    | first: a first turn as if the user said it
      model         a model's id ("claude-opus-5-5", one of the Studio's); None: the Studio's default
      buttons       [(label, the typed turn it sends, the note shown for it)], three at most
      tools         Claude tool definitions; each call comes to on_tool()      can_end: Claude may hang up itself
      log_dir       a folder in app.data for a file per call; None: none kept
      meta          what the call's file says first, besides the model and when it started
      preview       [[who, text]…], who "you" | "agent" | "note": shown with no call (shots, a check)
      panel_h       the height of the app's own band under the header (a card, a board): draw_panel() draws it; 0: none
      voice_input   True: the glyph and push to talk (a call with Claude); False: neither (a Studio voice's: Talk)
    Override:
      on_tool(name, input) -> the tool's answer (a sentence for Claude), or an agentkit.Later when it must wait
      on_said(who, text)   each thing said, whole ("you", "agent", "note")
      draw_panel(d, x, y, w, h)   the band, drawn from the app's state at every draw
      on_tap(hot, e)       a tap on a touch area of the app's own (ids 1–8999), in the band
      place()              who is called (default Claude; Talk calls a Studio voice with app.talk)
      speed_pill(d, x, y, w, h)   what is drawn after the header's title (default the voice ▾)"""
    moves = True                                  # (a finger down on the glyph and its lift: push to talk)
    title: str = "Call"                           # the header
    instructions: str = ""                        # who Claude is and what the call is for
    opening: str | None = None                    # a stage direction, not shown: Claude speaks first
    first: str | None = None                      # … or a first turn as if the user said it
    model: str | None = None                      # a model's id; None: the Studio's default (never a paid one by itself)
    buttons: "tuple[CallButton, ...] | list[CallButton]" = ()   # the buttons at the foot, three at most
    tools: "list[dict] | None" = None             # Claude tool definitions; each call comes to on_tool()
    can_end: bool = False                         # Claude may hang up itself
    log_dir: str | None = "sessions"              # a folder in app.data for a file per call; None: none kept
    meta: "dict | None" = None                    # what the call's file says first, besides the model and when it started
    preview: "tuple | list" = ()                  # [[who, text], …], who "you" | "agent" | "note": shown with no call (shots, the guide, a check)
    panel_h: float = 0                            # a band of the app's own under the header, this high (draw_panel); 0: none
    voice_input: bool = True                      # the glyph and push to talk (False: a Studio voice's call)
    idle_hint = "Tap to call again"
    state_words: "dict[str, str]" = {}            # a state's word on the screen, where the app says it otherwise ({"speaking": "Speaking"})

    # ---- what the app overrides ----
    def on_tool(self, name: str, inp: dict) -> str: return "That can't be done here."   # (the result's text, for Claude)
    def on_said(self, who: str, text: str) -> None: pass                               # (who: "you" | "agent" | "note")
    def draw_panel(self, d: Draw, x: float, y: float, w: float, h: float) -> None: pass   # (the app's band: panel_h high)
    def on_tap(self, hot: int, e: Ev) -> None: pass                                    # (a touch area of the app's own)

    # ---- the call ----
    def enter(self):
        self.lines, self.state, self.note, self.turn, self.file = [], "off", "", None, None
        self.card, self.holding, self.pieces, self.draft, self.sending, self.gbox, self.vx = False, False, 0, None, False, None, 0.0
        if self.app.preview: self.lines, self.state = [list(l) for l in self.preview], "listening"
        else: self.start()

    def leave(self):   # (Back, Apps, the slate asleep: the call ends with its screen)
        if self.app.calling(): self.app.call_end()

    def settings(self, **kw) -> dict:   # (app.data/settings.json: push to talk; KW written)
        p = os.path.join(self.app.data, "settings.json")
        try:
            with open(p) as f: st = json.load(f)
        except (OSError, ValueError): st = {}
        if not isinstance(st, dict): st = {}
        if kw:
            st.update(kw)
            with open(p, "w") as f: json.dump(st, f)
        return st

    def ptt(self) -> bool: return bool(self.settings().get("ptt")) and self.voice_input

    def voice_now(self) -> "tuple[str | None, float]":   # (the Agent's read-aloud voice, a Studio one; its speed, 0.6–2)
        vid, _, r, rates = self.app.voice()
        f = rates[r] if 0 <= r < len(rates) else 1.0
        return (vid if vid and not vid.startswith("kindle:") else None), min(2.0, max(0.6, f))

    def start(self):
        a = self.app
        self.lines, self.note, self.turn, self.state = [], "", None, "starting"
        self.holding, self.pieces, self.draft, self.sending = False, 0, None, False
        self.file = None
        if self.log_dir:
            os.makedirs(os.path.join(a.data, self.log_dir), exist_ok=True)
            self.file = os.path.join(a.data, self.log_dir, time.strftime("%Y-%m-%d-%H%M%S.jsonl"))
            head = dict(self.meta or {}, model=self.model or "", started=time.strftime("%Y-%m-%d %H:%M"))
            with open(self.file, "w", encoding="utf-8") as f: f.write(json.dumps(head) + "\n")
        a.logm("%s: a call (%s)" % (a.id, self.title))
        self.place()

    def place(self):
        """The call itself is asked for (start() has cleared the screen and opened the call's file): Claude, with this
        screen's words. A screen that calls someone else (a Studio voice: app.talk) replaces this, with self.on_call
        as its `on`."""
        a = self.app
        voice, speed = self.voice_now()
        a.call(self.instructions, self.on_call, first=self.first, opening=self.opening, model=self.model, voice=voice,
               speed=speed, tools=self.tools, can_end=self.can_end, wave=self.voice_input, ptt=self.ptt())

    def keep(self, who, text):
        if self.file:
            with open(self.file, "a", encoding="utf-8") as f: f.write(json.dumps({"who": who, "text": text}, ensure_ascii=False) + "\n")
        self.on_said(who, text)

    def turn_over(self, cut=False):   # Claude's turn is whole (or was cut in on): kept
        if self.turn is None: return
        if cut: self.lines[self.turn][1] += " …"
        self.keep("agent", self.lines[self.turn][1])
        self.turn = None

    def draft_over(self):   # (push to talk: the words held, sent: kept as said)
        if self.draft is None: return
        self.keep("you", self.lines[self.draft][1])
        self.draft = None

    def on_call(self, what, v):
        a = self.app
        if what == "state":
            self.state, self.note = v, ""
            if v in ("listening", "hearing"): self.turn_over()
            if v == "thinking": self.draft_over(); self.sending = False
            elif v in ("speaking", "hearing"): self.sending = False
        elif what in ("you", "typed"):
            self.turn_over(); self.draft_over()
            if what == "you": self.lines.append(["you", v]); self.keep("you", v)   # (a typed turn is a button: its note is there already)
        elif what == "heard":   # (a held phrase's words: into the bubble that is open, not yet answered)
            self.pieces = max(0, self.pieces - 1)
            self.turn_over()
            if self.draft is not None and self.draft < len(self.lines): self.lines[self.draft][1] += " " + str(v)
            else: self.lines.append(["you", str(v)]); self.draft = len(self.lines) - 1
        elif what == "unheard":
            self.pieces = max(0, self.pieces - 1)
            if self.draft is None and self.pieces <= 0: self.sending = False
            self.note = "Nothing was heard: hold the dots while you speak"
        elif what == "agent":
            self.sending = False
            if self.turn is None: self.lines.append(["agent", v]); self.turn = len(self.lines) - 1
            else: self.lines[self.turn][1] += " " + v
        elif what == "cut": self.turn_over(cut=True)
        elif what == "tool":
            out = self.on_tool(v["name"], v["input"])
            if hasattr(out, "start"): out.start(lambda text, error=False, i=v["id"]: a.call_result(i, str(text or "")))   # (an agentkit.Later: answered when it has it)
            else: a.call_result(v["id"], str(out or ""))
        elif what == "err": self.note = str(v); self.sending = False
        elif what == "ending": self.state = "ending"
        elif what == "ended":
            self.turn_over(); self.draft_over()
            self.state, self.holding, self.pieces, self.sending = "off", False, 0, False
        if a.visible and a.top() is self: a.redraw(RD_FAST)

    def say(self, typed, note=""):
        """A typed turn in the call (a button's): answered aloud; NOTE shown in the conversation in its place."""
        self.turn_over(cut=self.state == "speaking")
        if note: self.lines.append(["note", note])
        self.keep("note", typed)
        self.app.call_say(typed)

    # ---- the screen ----
    def speed_pill(self, d, x, y, w, h):   # the voice ▾ (the Agent's: speaking head, ▾): its card has the speed and the voice
        d.round_rect(x, y, TTS_S + TTS_CARET, TTS_S, 16, BLACK)
        d.line(x + TTS_S, y + 14, x + TTS_S, y + TTS_S - 14, 1.5, GRAY)
        cx, cy = x + TTS_S + TTS_CARET / 2 - 2, y + TTS_S / 2 + 3
        d.polygon([cx - 9, cy - 5, cx + 9, cy - 5, cx, cy + 6], WHITE)
        d.glyph("speaking_head", x + TTS_S / 2, y + TTS_S / 2, TTS_S * 0.66, WHITE)
        d.hot(HOT_SLOWER, x, y, TTS_S + TTS_CARET, TTS_S, 16)   # (HOT_SLOWER opens the voice/speed ▾ card)

    def said_h(self, who, text, w):
        a = self.app
        lh = a.line_h(SANS, LINE_PT)
        if who == "you": return a.text_lines(SANS, LINE_PT, w * 0.8 - 2 * BUB_PX, text) * lh + 2 * BUB_PY + TAIL_H + GAP
        if who == "note": return a.line_h(SANS, 9) + GAP
        return a.text_lines(SANS, LINE_PT, w, text) * lh + GAP

    def state_line(self, pt: bool) -> str:
        if self.state == "starting": return self.state_words.get("starting") or STATE_WORD["starting"]
        if self.holding or self.state == "hearing": return self.state_words.get("hearing") or "Hearing you"
        if self.state == "thinking" or self.sending: return self.state_words.get("thinking") or "Thinking…"
        if pt and self.pieces: return "Writing out…"
        if pt and self.state == "listening": return "Hold below to talk"
        return self.state_words.get(self.state) or CALL_STATE.get(self.state, self.state)

    def draw(self, d):
        a = self.app
        d.clear(WHITE)
        on = self.state != "off"
        w = DW - 2 * MARGIN
        end = "Ending…" if self.state == "ending" else "End"
        if on: d.header_end(end)
        d.header(self.title)
        self.vx = (12 + 86 + a.text_w(BOLD, 11.5, end) + 20 if on else 76) + (a.text_w(SEMI, 15, self.title) + 16 if self.title else 0)
        if self.voice_input: self.speed_pill(d, self.vx, (HEADER_H - TTS_S) / 2 - 1, 150, TTS_S)   # (a Studio voice's: at the foot)
        top = HEADER_H + 14
        if self.panel_h > 0:   # the app's own band (a card, a board), what is said below it
            self.draw_panel(d, MARGIN, top, w, self.panel_h)
            top += self.panel_h + 14
        if self.note:
            n = a.text_lines(SANS, 9, w, self.note)
            d.text_wrap(SANS, 9, MARGIN, top, w, 2, 0, LEFT, DARK, self.note)
            top += min(n, 2) * a.line_h(SANS, 9) + 8
        gh = 7 * 12.0 + 24   # (the glyph: three rows of dots each side, in its frame)
        by = DH - 24 - gh
        self.gbox = None
        if on:
            pt = self.ptt()
            sy = by - 50 if self.voice_input else DH - 24 - 64 - 56
            if self.voice_input:
                held = self.holding or self.state == "hearing"
                if pt:
                    cols = int((w - 150 - 20 - 24) / 12)
                    gw = cols * 12 + 24
                    self.gbox = (MARGIN, by, gw, gh)
                    d.round_frame(MARGIN, by, gw, gh, 22, 7 if held else 2.5, BLACK)
                    d.vglyph(MARGIN + 12, by + 12, 3, cols)
                    can_send = (self.draft is not None or self.pieces > 0) and not self.sending and self.state != "ending"
                    sx = DW - MARGIN - 150
                    if can_send: d.button(HOT_CALL, sx, by, 150, gh, "Send", True)
                    else:
                        d.round_rect(sx, by, 150, gh, 18, WHITE)
                        d.round_frame(sx, by, 150, gh, 18, 2, LIGHT)
                        d.text_box(SEMI, 13, sx + 8, by, 150 - 16, gh, CENTRE, GRAY, "Send")
                else: d.vglyph((DW - 624) / 2, by + 12, 3, 0)
                label = "Push to talk: On" if pt else "Push to talk: Off"
                pw, ph = a.text_w(SANS, 8.5, label) + 36, 44.0
                px = DW - MARGIN - pw
                if pt: d.round_rect(px, sy + 1, pw, ph, ph / 2, BLACK)
                else: d.round_frame(px, sy + 1, pw, ph, ph / 2, 2, BLACK)
                d.text_box(SANS, 8.5, px, sy + 1, pw, ph, CENTRE, WHITE if pt else BLACK, label)
                d.hot_shape(HOT_FASTER, px - 10, sy - 9, pw + 20, ph + 20, px, sy + 1, pw, ph, ph / 2)   # (HOT_FASTER: Push to talk)
                d.text_box(SEMI, 10, MARGIN, sy, px - MARGIN - 12, 44, LEFT, BLACK, self.state_line(pt))
            else:   # (a Studio voice: no glyph; speed_pill's own control at the foot: Talk's Mute)
                d.text_box(SEMI, 10, MARGIN, sy, w, 44, LEFT, BLACK, self.state_line(False))
                self.speed_pill(d, MARGIN, DH - 24 - 64, w, 64)
            bottom = sy - 18
        else:   # Call, where the glyph is in a call
            d.round_rect(MARGIN, by, w, gh, 22, WHITE)
            d.round_frame(MARGIN, by, w, gh, 22, 3, BLACK)
            lw = a.text_w(BOLD, 14, "Call")
            ix = DW / 2 - (lw + 70) / 2
            d.arc(ix + 22, by + gh / 2 + 4, 48 * 0.42, 48 * 0.16, 200, 340, BLACK)   # (a handset)
            d.disc(ix + 22 - 48 * 0.40, by + gh / 2 + 4 - 48 * 0.12, 48 * 0.13, BLACK)
            d.disc(ix + 22 + 48 * 0.40, by + gh / 2 + 4 - 48 * 0.12, 48 * 0.13, BLACK)
            d.text_box(BOLD, 14, ix + 70, by, lw + 10, gh, LEFT, BLACK, "Call")
            d.hot_shape(HOT_CALL, MARGIN, by - 10, w, gh + 20, MARGIN, by, w, gh, 22)
            bottom = by - 20
        btns = list(self.buttons)[:3]
        if btns:   # the buttons, over the foot
            bby = bottom - BTN_H
            bw = (w - 16 * (len(btns) - 1)) / len(btns)
            for i, b in enumerate(btns):
                d.small_button(HOT_BTN0 + i, MARGIN + i * (bw + 16), bby, bw, BTN_H, b[0])
            bottom = bby - 16
        d.hline(MARGIN, DW - MARGIN, top - 7, 1, LIGHT)
        # what was said, the newest at the foot: from it back as many as fit whole; a long one alone: its end
        show_think = self.state == "thinking" or (self.sending and on and self.state != "ending")
        shown = list(self.lines) + ([["think", "Thinking…"]] if show_think else [])
        fit, need = [], 0.0
        for who, text in reversed(shown):
            h = self.said_h(who, text, w)
            if need + h > bottom - top:
                if not fit and who == "agent":   # (one long answer: its last lines)
                    n = int((bottom - top - GAP) / a.line_h(SANS, LINE_PT))
                    fit.append((who, last_lines(a, SANS, LINE_PT, text, w, n), n * a.line_h(SANS, LINE_PT) + GAP))
                break
            fit.append((who, text, h)); need += h
        y = bottom - need if fit and need < bottom - top else top
        for who, text, h in reversed(fit):
            if who == "you":
                tw = w * 0.8 - 2 * BUB_PX
                bw2 = min(a.text_w(SANS, LINE_PT, text), tw) + 2 * BUB_PX
                bx = DW - MARGIN - bw2
                d.bubble(bx, y, bw2, h - GAP - TAIL_H, 20)
                d.text_wrap(SANS, LINE_PT, bx + BUB_PX, y + BUB_PY, bw2 - 2 * BUB_PX + 1, 0, 0, LEFT, BLACK, text)
            elif who == "note": d.text_box(SANS, 9, MARGIN, y, w, a.line_h(SANS, 9), CENTRE, GRAY, text)
            elif who == "think": d.text(SANS, LINE_PT, MARGIN, y, DARK, text)
            else: d.text_wrap(SANS, LINE_PT, MARGIN, y, w, 0, 0, LEFT, BLACK, text)
            y += h
        if self.card: voice_card(d, a, self.vx + TTS_S + TTS_CARET / 2)

    def in_glyph(self, e) -> bool:
        g = self.gbox
        x, y = getattr(e, "x0", e.x), getattr(e, "y0", e.y)
        return bool(g) and g[0] <= x < g[0] + g[2] and g[1] <= y < g[1] + g[3]

    def event(self, e):
        a = self.app
        live = a.calling() and self.state not in ("starting", "ending", "off")
        if e.type == "down":   # push to talk: a finger on the glyph talks
            if live and self.ptt() and not self.card and self.in_glyph(e):
                self.holding = True
                a.call_talk()
                a.logm("%s: held to talk" % a.id)
                a.redraw(RD_FAST)
            return
        if e.type == "up":   # … its lift writes it out (the words join the bubble)
            if self.holding:
                self.holding = False
                if a.calling(): a.call_pause(); self.pieces += 1
                a.redraw(RD_FAST)
            return
        if e.type == "move": return
        typ = e.type
        if typ == "hold":   # (a long press on a button is its tap; on the glyph, the hold above)
            if self.holding or self.in_glyph(e): return
            typ = "tap"
        if typ != "tap": return   # (only ‹ End hangs up or goes back; swipes do nothing)
        if self.card:   # the voice ▾'s card: its taps, a tap beside it closes it
            if voice_card_tap(a, e.hot, self.voice_changed): a.redraw(RD_FAST); return
            self.card = False
            a.redraw(RD_FAST)
            return
        if e.hot == HOT_BACK:   # (‹ End hangs up; out of a call, back)
            if self.state != "off":
                if self.state != "ending": a.call_end()
                a.redraw(RD_FAST)
            else: a.pop()
            return
        if e.hot == HOT_SLOWER: self.card = True; a.redraw(RD_FAST); return
        if e.hot == HOT_FASTER and self.state != "off":   # Push to talk on or off: the call's at once, kept
            on = not self.ptt()
            self.settings(ptt=on)
            a.call_ptt(on)
            a.logm("%s: push to talk %s" % (a.id, "on" if on else "off"))
            a.redraw(RD_FAST); return
        if e.hot == HOT_CALL:
            if self.state == "off": self.start()
            elif live and self.ptt() and (self.draft is not None or self.pieces) and not self.sending:   # Send: all that was said, answered
                self.sending = True
                a.call_send()
                a.logm("%s: send" % a.id)
            a.redraw(RD_FAST); return
        i = e.hot - HOT_BTN0
        if 0 <= i < len(self.buttons):
            if a.calling() and self.state not in ("starting", "ending"): self.say(self.buttons[i][1], self.buttons[i][2])
            else: self.note = "Call first: the buttons speak to the call"
            a.redraw(RD_FAST)
        elif 0 < e.hot < 9000: self.on_tap(e.hot, e)

    def voice_changed(self) -> None:   # (the card's speed: the call's from its next sentence)
        if self.app.calling(): self.app.call_speed(self.voice_now()[1])


HOT_ART_TTS_MORE, HOT_ART_SLOWER, HOT_ART_FASTER, HOT_ART_VOICE, HOT_ART_CARD = 9500, 9501, 9502, 9503, 9504
TTS_S, TTS_CARET = 60.0, 44.0                       # the read-aloud button (the Agent's): its square, the ▾ it grows when on
SP_W, SP_H, SP_PILL_W = 330.0, 236.0, 230.0         # … the card under the ▾: speed, then voice


def voice_card(d: Draw, app, ax: float) -> None:
    """The read-aloud ▾'s card (the Agent's) under AX, the ▾'s middle: the reading speed, − 1.2× +; the voice, › its
    picker. A tap is voice_card_tap's; d.hot_plain behind it: a tap beside it closes it."""
    _, name, r, rates = app.voice()
    x, y, cx = max(MARGIN - 10, min(ax - SP_W / 2, DW - MARGIN + 10 - SP_W)), HEADER_H + 4, ax - 2
    d.hot_plain(HOT_ART_CARD, 0, HEADER_H, DW, DH - HEADER_H)
    d.round_rect(x, y, SP_W, SP_H - 4, 22, WHITE)
    d.round_frame(x, y, SP_W, SP_H - 4, 22, 3, BLACK)
    d.polygon([cx - 14, y + 2, cx + 14, y + 2, cx, y - 10], BLACK)
    d.text_box(SEMI, 9, x + 24, y + 10, SP_W - 48, 40, LEFT, DARK, "Reading speed")
    px, ry, hh, seg = x + (SP_W - SP_PILL_W) / 2, y + 84, 64.0, 56.0
    lo, hi = r > 0, r + 1 < len(rates)
    d.round_frame(px, ry - hh / 2, SP_PILL_W, hh, hh / 2, 2.5, BLACK)
    d.line(px + seg, ry - 18, px + seg, ry + 18, 1.5, LIGHT)
    d.hline(px + 18, px + 40, ry, 4, BLACK if lo else LIGHT)
    fx = px + SP_PILL_W
    d.line(fx - seg, ry - 18, fx - seg, ry + 18, 1.5, LIGHT)
    d.hline(fx - 40, fx - 18, ry, 4, BLACK if hi else LIGHT)
    d.line(fx - 29, ry - 11, fx - 29, ry + 11, 4, BLACK if hi else LIGHT)
    d.text_box(SEMI, 10.5, px + seg, ry - 25, SP_PILL_W - 2 * seg, 50, CENTRE, BLACK, "%g×" % (rates[r] if 0 <= r < len(rates) else 1))
    d.hot(HOT_ART_SLOWER, px - 10, ry - hh / 2 - 10, seg + 20, hh + 20, 0)
    d.hot(HOT_ART_FASTER, fx - seg - 10, ry - hh / 2 - 10, seg + 20, hh + 20, 0)
    vy = y + 150
    d.hline(x + 20, x + SP_W - 20, vy - 8, 1.5, LIGHT)
    d.text_box(SEMI, 9, x + 24, vy, 100, 64, LEFT, DARK, "Voice")
    d.text_box(SEMI, 10.5, x + 110, vy, SP_W - 160, 64, RIGHT, BLACK, name)
    d.text_box(SEMI, 12, x + SP_W - 46, vy, 22, 64, RIGHT, BLACK, "›")
    d.hot(HOT_ART_VOICE, x + 8, vy - 4, SP_W - 16, 72, 16)


def voice_card_tap(app, hot: int, changed: "Callable[[], None] | None" = None) -> bool:
    """A tap on voice_card's −, + or Voice (the card stays: True); anything else: False (close it)."""
    if hot in (HOT_ART_SLOWER, HOT_ART_FASTER):
        _, _, r, rates = app.voice()
        r2 = r + (1 if hot == HOT_ART_FASTER else -1)
        if 0 <= r2 < len(rates):
            app.voice_rate(r2)
            if changed: changed()
        return True
    if hot == HOT_ART_VOICE:
        app.voice_pick(None)
        return True
    return False


def last_lines(a, font, pt, text, w, n):
    """TEXT's end that fits N lines W wide (a long answer: the words being said now)."""
    if a.text_lines(font, pt, w, text) <= n: return text
    words = text.split(" ")
    lo, hi = 0, len(words)
    while lo < hi:   # (the fewest words cut from the front)
        m = (lo + hi) // 2
        if a.text_lines(font, pt, w, "… " + " ".join(words[m:])) <= n: hi = m
        else: lo = m + 1
    return "… " + " ".join(words[lo:])



# ---- unified 3-state voice capture dock (Journal, the session apps) ---------------------------------------------
DOCK_BOT = DH - 14.0                     # dock bottom edge
DOCK_R2_H = 84.0                         # action / living glyph row height (identical across all 3 states)
DOCK_R2_Y = DOCK_BOT - DOCK_R2_H
DOCK_GAP = 8.0
DOCK_R1_H = 42.0                         # slim status & Continuous pill row height
DOCK_R1_Y = DOCK_R2_Y - DOCK_GAP - DOCK_R1_H
DOCK_TOP = DOCK_R1_Y - 8.0               # transcript footer_top (zero layout jump)
DOCK_W = DW - 2 * MARGIN                 # 952.0 on 1024x758
DOCK_BGAP = 24.0
DOCK_A_L = (DOCK_W - DOCK_BGAP) / 2.0    # Left zone aligned directly above Left physical button
DOCK_A_R = DOCK_W - DOCK_BGAP - DOCK_A_L # Right zone aligned directly above Right physical button
DOCK_C_L, DOCK_C_R = DOCK_A_L, DOCK_A_R  # Zero horizontal shift between State A (PTT) and State C (Continuous)
SB_DOCK_H = 86.0                         # in standby, the system's dock over the front buttons (Draw.standby_dock)
HOT_DOCK_CONT = 9580
HOT_DOCK_ACTION = 9581
HOT_DOCK_INTERRUPT = 9582


class VoiceDock:
    """Shared 3-state e-ink voice capture dock (zero layout jump across Paused, PTT Held, and Continuous).

    Row 1 (h=46): Left `[ Continuous: On/Off ]` pill (`hot_shape`), Center approximate elapsed timer `~M:SS`
    (5-second step, partial-refreshed alone via `GL16`), Right status text (`Paused`, `Recording`, …).
    Row 2 (698 × 112):
      - State A (Paused, `Continuous: Off`, finger up): `[ Push to talk (464) ]  [ Action (218) ]`
      - State B (Holding PTT, `Continuous: Off`, finger down anywhere): full-width `698 × 112` thick-framed
        52-column `d.vglyph` (zero buttons; finger drift across the entire screen stays latched until `EV_UP` or Power)
      - State C (Continuous On): `[ 41-col framed d.vglyph (524) ]  [ Done / Send (158) ]`.
      - Replying (`interruptible=True` with `on_interrupt` given): replaces the left Push-to-talk / glyph box in
        both PTT and Continuous modes with an explicit `■ Interrupt` button (`Tap to stop` / `Tap to speak`).

    Wire `screen.moves = True` and `screen.ticks = True`, pass events to `dock.event(e)` first, call
    `dock.tick_timer()` inside `tick()`, and call `dock.sync_capturing(False)` in `leave()`."""

    def __init__(
        self,
        app: "slate.App",
        continuous: bool = False,
        on_hold_start: "Callable[[], None] | None" = None,
        on_hold_end: "Callable[[], None] | None" = None,
        on_continuous_change: "Callable[[bool], None] | None" = None,
        on_action: "Callable[[], None] | None" = None,
        on_done: "Callable[[], None] | None" = None,
        hot_cont: int = HOT_DOCK_CONT,
        hot_action: int = HOT_DOCK_ACTION,
        hot_interrupt: int = HOT_DOCK_INTERRUPT,
        on_interrupt: "Callable[[], None] | None" = None,
    ) -> None:
        self.app = app
        self.continuous = bool(continuous)
        self.holding = False
        self.on_hold_start = on_hold_start
        self.on_hold_end = on_hold_end
        self.on_continuous_change = on_continuous_change
        self.on_action = on_action
        self.on_done = on_done
        self.hot_cont = hot_cont
        self.hot_action = hot_action
        self.hot_interrupt = hot_interrupt
        self.on_interrupt = on_interrupt
        self.hearing = False   # the microphone is open by other means than this dock's (draw's HEARING): the headset's Talk
        self.cap_acc_s = 0.0
        self.cap_start_t: "float | None" = None
        self.shown_bucket = -1
        self.ptt_rect = (0.0, 0.0, 0.0, 0.0)
        self.timer_rect = (DW / 2 - 74.0, DOCK_R1_Y, 148.0, DOCK_R1_H)
        self.dock_rect = (MARGIN - 6.0, DOCK_R1_Y - 4.0, DOCK_W + 12.0, DOCK_BOT - DOCK_R1_Y + 10.0)
        self._last_capturing: "bool | None" = None
        # Release debounce absorbs 25–150 ms capacitive touch micro-dropouts during sustained thumb holds
        self._rel_gen = 0
        self._rel_pending = False
        self._last_x = 0.0
        self._last_y = 0.0

    def timer_start(self) -> None:
        if self.cap_start_t is None:
            self.cap_start_t = time.monotonic()

    def timer_pause(self) -> None:
        if self.cap_start_t is not None:
            dt = time.monotonic() - self.cap_start_t
            if dt > 0:
                self.cap_acc_s += dt
            self.cap_start_t = None

    def timer_reset(self) -> None:
        self.cap_acc_s = 0.0
        self.cap_start_t = None
        self.shown_bucket = -1

    def timer_set(self, secs: float) -> None:
        self.cap_acc_s = max(0.0, float(secs))
        if self.cap_start_t is not None:
            self.cap_start_t = time.monotonic()

    def elapsed(self) -> float:
        s = self.cap_acc_s
        if self.cap_start_t is not None:
            dt = time.monotonic() - self.cap_start_t
            if dt > 0:
                s += dt
        return s

    def bucket(self) -> int:
        return (int(self.elapsed()) // 5) * 5

    def capturing(self, enabled: bool = True) -> bool:
        return bool(enabled and (self.holding or self.continuous))

    def sync_capturing(self, enabled: bool = True) -> None:
        cap = self.capturing(enabled)
        if cap != self._last_capturing:
            self._last_capturing = cap
            self.app.set_capturing(cap)

    def tick_timer(self, active: bool = True) -> bool:
        """Refresh ONLY the ~M:SS timer strip in GL16 when it crosses a 5-second boundary."""
        if not active or not (self.holding or self.continuous):
            return False
        bkt = self.bucket()
        if bkt == self.shown_bucket:
            return False
        self.shown_bucket = bkt
        if self.app.visible:
            self.app.redraw(slate.RD_QUIET)
            self.app.update(*self.timer_rect, "GL16")
        return True

    def _draw_label_button(
        self,
        d: Draw,
        hot_id: int,
        x: float,
        y: float,
        w: float,
        h: float,
        label: str,
        enabled: bool,
        primary: bool,
    ) -> None:
        r = 22.0
        lines = [ln.strip() for ln in label.split("\n") if ln.strip()] or [""]
        if enabled:
            if primary:
                d.round_rect(x, y, w, h, r, BLACK)
                fg = WHITE
            else:
                d.round_rect(x, y, w, h, r, WHITE)
                d.round_frame(x, y, w, h, r, 3.0, BLACK)
                fg = BLACK
            d.hot(hot_id, x, y, w, h, r)
        else:
            d.round_rect(x, y, w, h, r, WHITE)
            d.round_frame(x, y, w, h, r, 2.0, LIGHT)
            fg = GRAY
        if len(lines) == 1:
            pt = 13.0 if len(lines[0]) <= 6 else 11.5
            d.text_box(BOLD if (enabled and not primary) else SEMI, pt, x + 8, y, w - 16, h, CENTRE, fg, lines[0])
        else:
            pt = 10.5
            lh = self.app.line_h(SEMI, pt) + 2.0
            tot = lh * len(lines)
            ty = y + (h - tot) / 2.0
            for ln in lines:
                d.text_box(SEMI, pt, x + 8, ty, w - 16, lh, CENTRE, fg, ln)
                ty += lh

    def _draw_interrupt_button(self, d: Draw, x: float, y: float, w: float, h: float, sub: str) -> None:
        d.round_rect(x, y, w, h, 20, WHITE)
        d.round_frame(x, y, w, h, 20, 3.5, BLACK)
        tw = self.app.text_w(BOLD, 12.5, "Interrupt")
        sq, gap = 14.0, 12.0
        ix = x + (w - (sq + gap + tw)) / 2.0
        d.round_rect(ix, y + 10.0 + (36.0 - sq) / 2.0, sq, sq, 3.0, BLACK)
        d.text_box(BOLD, 12.5, ix + sq + gap, y + 10.0, tw + 8.0, 36.0, LEFT, BLACK, "Interrupt")
        d.text_box(SANS, 8.5, x + 12.0, y + 48.0, w - 24.0, 26.0, CENTRE, GRAY, sub)
        d.hot(self.hot_interrupt, x, y, w, h, 20)

    def draw(
        self,
        d: Draw,
        *,
        enabled: bool = True,
        status: str = "",
        action_label: str = "Send",
        action_enabled: bool = True,
        action_primary: bool = True,
        done_label: str = "",
        ptt_sub: str = "Hold anywhere",
        show_timer: "bool | None" = None,
        interruptible: bool = False,
        hearing: bool = False,
    ) -> None:
        self.hearing = bool(hearing)   # (the session's microphone is open, however it came to be: standby shows it so)
        self.sync_capturing(enabled)
        state_b = enabled and (not self.continuous) and self.holding
        state_c = enabled and self.continuous and (not self.holding)
        interrupting = enabled and interruptible and (self.on_interrupt is not None) and (not self.holding)

        if self.app.standby:
            # In standby the slate's front buttons run it and no finger is answered: nothing here is a button. Whose
            # turn it is, the sound's glyph while the microphone is open, and at the foot the system's dock over the
            # two buttons (what each does now). The microphone shut in the middle of a turn is said so that it can't
            # be missed, in white on a black band: MUTED.
            self.ptt_rect = (0.0, 0.0, 0.0, 0.0)
            self.shown_bucket = -1
            rec = state_c or state_b or (enabled and self.hearing)
            act = action_label.split()[0] if (self.on_action is not None and action_enabled) else ""
            turn = "rec" if rec else "ans" if interrupting else "muted" if act else "idle"
            y, h = DOCK_TOP, DH - SB_DOCK_H - DOCK_TOP
            if rec:
                d.text_box(SEMI, 9.5, MARGIN, y, 200.0, h, LEFT, BLACK, "Recording")
                cols = int((DOCK_W - 200.0) // 12)
                d.vglyph(DW - MARGIN - cols * 12.0, y + (h - 60.0) / 2.0, rows=2, cols=cols)
            elif turn == "muted":
                d.fill_rect(0, y, DW, h, BLACK)
                d.text_box(BOLD, 15, MARGIN, y, DOCK_W, h, CENTRE, WHITE, "MUTED")
            else:
                d.text_box(SEMI, 9.5, MARGIN, y, DOCK_W, h, LEFT, BLACK,
                           "Answering" if interrupting and not status else status if status and status != "Paused" else "Your turn")
            d.standby_dock(turn, act)
            return

        # Row 1: Left [ Continuous: On/Off ] pill · Center ~M:SS (5 s step) · Right status
        pl = "Continuous: On" if self.continuous else "Continuous: Off"
        pw = self.app.text_w(SEMI, 8.5, pl) + 34.0
        ph = 38.0
        px = MARGIN
        py = DOCK_R1_Y + 2.0
        if self.continuous:
            d.round_rect(px, py, pw, ph, ph / 2, BLACK)
        else:
            d.round_rect(px, py, pw, ph, ph / 2, WHITE)
            d.round_frame(px, py, pw, ph, ph / 2, 2.0, BLACK if enabled else LIGHT)
        d.text_box(SEMI, 8.5, px, py, pw, ph, CENTRE, WHITE if self.continuous else (BLACK if enabled else GRAY), pl)
        if enabled and not state_b:
            d.hot_shape(self.hot_cont, px - 8, py - 10, pw + 16, ph + 20, px, py, pw, ph, ph / 2)

        el = self.elapsed()
        want_timer = show_timer if show_timer is not None else ((not interrupting) and (state_b or state_c or el >= 1.0))
        if want_timer:
            bkt = (int(el) // 5) * 5
            self.shown_bucket = bkt
            tb = "~%d:%02d" % (bkt // 60, bkt % 60)
            d.text_box(SEMI, 9.5, DW / 2 - 72.0, DOCK_R1_Y, 144.0, DOCK_R1_H, CENTRE, BLACK if (state_b or state_c) else DARK, tb)
        else:
            self.shown_bucket = -1

        if status:
            muted_st = status in ("Paused", "Currently offline")
            d.text_box(SEMI, 9.5, DW / 2 + 76.0, DOCK_R1_Y, DW - MARGIN - (DW / 2 + 76.0), DOCK_R1_H, RIGHT, GRAY if muted_st else BLACK, status)

        # Row 2: State A (PTT / Interrupt + Action) | State B (full-width glyph) | State C (left glyph / Interrupt + Action)
        by, bh = DOCK_R2_Y, DOCK_R2_H
        if state_b:
            self.ptt_rect = (0.0, 0.0, 0.0, 0.0)
            cols_b = max(24, int((DOCK_W - 40.0) // 12))
            d.round_rect(MARGIN, by, DOCK_W, bh, 20, WHITE)
            d.round_frame(MARGIN, by, DOCK_W, bh, 20, 5.0, BLACK)
            gx = MARGIN + (DOCK_W - cols_b * 12.0) / 2.0
            gy = by + (bh - 60.0) / 2.0
            d.vglyph(gx, gy, rows=2, cols=cols_b)
        elif state_c:
            self.ptt_rect = (0.0, 0.0, 0.0, 0.0)
            if interrupting:
                self._draw_interrupt_button(d, MARGIN, by, DOCK_C_L, bh, "Tap or press Left to speak")
            else:
                cols_c = max(18, int((DOCK_C_L - 40.0) // 12))
                d.round_rect(MARGIN, by, DOCK_C_L, bh, 20, WHITE)
                d.round_frame(MARGIN, by, DOCK_C_L, bh, 20, 3.5, BLACK)
                gx = MARGIN + (DOCK_C_L - cols_c * 12.0) / 2.0
                gy = by + (bh - 60.0) / 2.0
                d.vglyph(gx, gy, rows=2, cols=cols_c)
            sx = MARGIN + DOCK_C_L + DOCK_BGAP
            if done_label:
                self._draw_label_button(d, self.hot_action, sx, by, DOCK_C_R, bh, done_label, True, False)
            else:
                self._draw_label_button(d, self.hot_action, sx, by, DOCK_C_R, bh, action_label, action_enabled, action_primary)
        else:
            if interrupting:
                self.ptt_rect = (0.0, 0.0, 0.0, 0.0)
                self._draw_interrupt_button(d, MARGIN, by, DOCK_A_L, bh, "Tap to stop")
            else:
                self.ptt_rect = (MARGIN, by, DOCK_A_L, bh) if enabled else (0.0, 0.0, 0.0, 0.0)
                d.round_rect(MARGIN, by, DOCK_A_L, bh, 20, WHITE)
                d.round_frame(MARGIN, by, DOCK_A_L, bh, 20, 3.0 if enabled else 2.0, BLACK if enabled else LIGHT)
                fg = BLACK if enabled else GRAY
                if ptt_sub:
                    d.text_box(BOLD, 12.5, MARGIN + 12, by + 10, DOCK_A_L - 24, 38, CENTRE, fg, "Push to talk")
                    d.text_box(SANS, 8.3, MARGIN + 12, by + 48, DOCK_A_L - 24, 26, CENTRE, GRAY, ptt_sub)
                else:
                    d.text_box(BOLD, 12.5, MARGIN + 12, by, DOCK_A_L - 24, bh, CENTRE, fg, "Push to talk")
            sx = MARGIN + DOCK_A_L + DOCK_BGAP
            self._draw_label_button(d, self.hot_action, sx, by, DOCK_A_R, bh, action_label, enabled and action_enabled, action_primary)

    def _finish_hold(self, enabled: bool = True) -> None:
        self._rel_pending = False
        self._rel_gen += 1
        if self.holding:
            self.holding = False
            self.timer_pause()
            self.sync_capturing(enabled)
            if self.on_hold_end:
                self.on_hold_end()

    def _maybe_finish_hold(self, gen: int, enabled: bool) -> None:
        if self._rel_pending and gen == self._rel_gen:
            self._finish_hold(enabled)

    def stop_capture(self, enabled: bool = True) -> bool:
        """Stop active PTT hold or Continuous recording cleanly into State A (Paused)."""
        if self.holding:
            self._finish_hold(enabled)
            return True
        if self.continuous:
            self.continuous = False
            self.timer_pause()
            self.sync_capturing(enabled)
            if self.on_done:
                self.on_done()
            elif self.on_continuous_change:
                self.on_continuous_change(False)
            return True
        return False

    def event(self, e: Ev, enabled: bool = True) -> bool:
        """Handle dock gestures (screen-wide PTT latch, capacitive dropout debounce, Continuous pill, Done/Send, the front buttons)."""
        if not enabled:
            return False

        # State A -> State B: finger DOWN inside Push to talk latches full-screen hold
        if e.type == "down" and not self.continuous and not self.holding:
            px, py, pw, ph = self.ptt_rect
            if pw > 0 and px <= e.x0 < px + pw and py <= e.y0 < py + ph:
                self.holding = True
                self._rel_pending = False
                self._rel_gen += 1
                self._last_x, self._last_y = e.x0, e.y0
                self.timer_start()
                self.sync_capturing(enabled)
                if self.on_hold_start:
                    self.on_hold_start()
                return True

        # State B: finger drift anywhere on screen stays latched; brief capacitive UP->DOWN dropouts (<180 ms) re-latch silently
        if self.holding:
            if e.type == "move":
                self._last_x, self._last_y = e.x, e.y
                return True
            if e.type == "up":
                self._last_x, self._last_y = e.x, e.y
                self._rel_pending = True
                self._rel_gen += 1
                gen = self._rel_gen
                self.app.after(0.18, lambda: self._maybe_finish_hold(gen, enabled))
                return True
            if e.type == "down":
                if self._rel_pending:
                    if abs(e.x0 - self._last_x) + abs(e.y0 - self._last_y) <= 160.0:
                        self._rel_pending = False
                        self._rel_gen += 1
                        self._last_x, self._last_y = e.x0, e.y0
                        return True
                    # Fast intentional tap elsewhere (e.g. Send): commit release now and let the new tap through
                    self._finish_hold(enabled)
                    return False
                return True
            return True

        # The slate in standby (src/shell/standby.c sends these in place of pageup / pagedown). Each button has one
        # job there. sb_left is the microphone: it opens and shuts (mute, unmute). sb_right ends the turn: the
        # microphone shut, and the action done with what was said (Save, Send: the session's, which does nothing
        # where it has nothing to do it with). sb_on and sb_off only bring the change of state (app.standby).
        if e.type == "key" and e.key in ("sb_on", "sb_off"):
            return True
        if e.type == "key" and e.key in ("sb_left", "sb_right"):
            if self.holding:
                self._finish_hold(enabled)
            was = self.continuous or self.hearing   # (open by this dock, or by the headset's Talk)
            want = e.key == "sb_left" and not was
            if want != was:
                self.continuous, self.hearing = want, False
                if want:
                    self.timer_start()
                else:
                    self.timer_pause()
                self.sync_capturing(enabled)
                if self.on_continuous_change:
                    self.on_continuous_change(want)
            if e.key == "sb_right" and self.on_action:
                self.on_action()
            self.app.redraw(RD_FAST)
            return True

        # Stateless physical Left / Right buttons: Left = Continuous toggle, Right = Send / Action
        if e.type == "key" and e.key in ("pageup", "pagedown"):
            if self.holding:
                self._finish_hold(enabled)
            if e.key == "pageup":
                self.continuous = not self.continuous
                if self.continuous:
                    self.timer_start()
                else:
                    self.timer_pause()
                self.sync_capturing(enabled)
                if self.on_continuous_change:
                    self.on_continuous_change(self.continuous)
                return True
            if self.on_action:
                self.on_action()
            elif self.continuous and self.on_done:
                self.continuous = False
                self.timer_pause()
                self.sync_capturing(enabled)
                self.on_done()
            return True

        if e.type != "tap":
            return False

        if e.hot == self.hot_cont:
            self.continuous = not self.continuous
            if self.continuous:
                self.timer_start()
            else:
                self.timer_pause()
            self.sync_capturing(enabled)
            if self.on_continuous_change:
                self.on_continuous_change(self.continuous)
            return True

        if e.hot == self.hot_action:
            if self.continuous and self.on_done:
                self.continuous = False
                self.timer_pause()
                self.sync_capturing(enabled)
                self.on_done()
                return True
            if self.on_action:
                self.on_action()
                return True

        if e.hot == self.hot_interrupt and self.on_interrupt:
            self.on_interrupt()
            return True

        return False


# ---- live streaming transcript text (confirmed BLACK + active provisional GRAY tail) ----------------------------------
def split_live_partial(raw: str) -> "tuple[str, str]":
    """Split a live STT partial payload 'locked\\ttail' into (locked, tail); plain text returns (text, '')."""
    s = str(raw or "")
    if "\t" in s:
        lk, tl = s.split("\t", 1)
        return lk.strip(), tl.strip()
    return s.strip(), ""


def live_text_lines(app: App, font: int, pt: float, w: float, locked: str, tail: str = "") -> "list[list[tuple[str, int, float]]]":
    """Wrap confirmed LOCKED words (BLACK) followed by provisional TAIL words (GRAY) into visual lines.
    Each line is a list of (span_text, color, width) runs so callers can measure height and draw with zero extra IPC."""
    l_words = locked.split() if locked else []
    t_words = tail.split() if tail else []
    if not l_words and not t_words:
        return []
    uniq = list(dict.fromkeys([" ", *l_words, *t_words]))
    widths = app.text_w_many([(font, pt, s) for s in uniq])
    wm = dict(zip(uniq, widths))
    sp_w = float(wm.get(" ", 6.0))
    toks = [(wd, BLACK) for wd in l_words] + [(wd, GRAY) for wd in t_words]
    lines: "list[list[tuple[str, int, float]]]" = []
    cur: "list[tuple[str, int, float]]" = []
    cur_w = 0.0
    for wd, col in toks:
        ww = float(wm.get(wd, 10.0))
        need = (sp_w + ww) if cur else ww
        if cur and cur_w + need > w:
            lines.append(cur)
            cur = [(wd, col, ww)]
            cur_w = ww
        elif cur and cur[-1][1] == col:
            prev_s, _, prev_w = cur[-1]
            cur[-1] = (prev_s + " " + wd, col, prev_w + sp_w + ww)
            cur_w += sp_w + ww
        elif cur:
            cur.append((" " + wd, col, sp_w + ww))
            cur_w += sp_w + ww
        else:
            cur = [(wd, col, ww)]
            cur_w = ww
    if cur:
        lines.append(cur)
    return lines


def draw_live_text(d: Draw, app: App, font: int, pt: float, x: float, y: float, w: float, lh: float, locked: str, tail: str = "") -> int:
    """Draw confirmed LOCKED words in BLACK flowing inline into provisional TAIL words in GRAY. Returns line count."""
    if not tail:
        if locked:
            d.text_wrap(font, pt, x, y, w + 2, 0, 0, LEFT, BLACK, locked)
            return app.text_lines(font, pt, w, locked)
        return 0
    if not locked:
        d.text_wrap(font, pt, x, y, w + 2, 0, 0, LEFT, GRAY, tail)
        return app.text_lines(font, pt, w, tail)
    lines = live_text_lines(app, font, pt, w, locked, tail)
    cy = y
    for line in lines:
        cx = x
        for span, col, sw in line:
            d.text(font, pt, cx, cy, col, span)
            cx += sw
        cy += lh
    return len(lines)
