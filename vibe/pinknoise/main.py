"""
vibe/pinknoise — Pink Noise: procedural ambient sound mixer (16 synthesized sounds via cyberslate-noise),
presets, saved mixes, sleep timer with 30 s fade-out, landscape-fitted controls, and StandbyFace.
Replaces src/apps/audio/app_pinknoise.c.
"""
from __future__ import annotations

import math
import os
import time
from typing import Any

import kit
from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, LEFT, CENTRE, RIGHT,
    BLACK, DARK, GRAY, LIGHT, PALE, WHITE,
    DW, DH, MARGIN, HEADER_H, STANDBY_FACE_H, HOT_BACK,
    RD_FAST, RD_FULL,
)

MAX_ON = 5
MAX_SAVED = 4

SOUNDS: list[tuple[str, str]] = [
    ("white", "White"), ("pink", "Pink"), ("brown", "Brown"), ("green", "Green"),
    ("rain", "Rain"), ("thunder", "Thunder"), ("ocean", "Ocean"), ("stream", "Stream"),
    ("fire", "Fireplace"), ("wind", "Wind"), ("fan", "Fan"), ("train", "Train"),
    ("crickets", "Crickets"), ("birds", "Birds"), ("cafe", "Caf\u00e9"), ("purr", "Purr"),
]
SOUND_IDX = {sid: i for i, (sid, _) in enumerate(SOUNDS)}

PRESETS: list[tuple[str, str]] = [
    ("Cozy cabin", "fire:70,rain:45,wind:20"),
    ("Campfire night", "fire:65,crickets:50"),
    ("Thunderstorm", "rain:80,thunder:70,wind:30"),
    ("Beach", "ocean:85,wind:25"),
    ("Forest morning", "birds:60,stream:45,wind:15"),
    ("Rainy caf\u00e9", "cafe:60,rain:45"),
    ("Night train", "train:70,rain:35"),
    ("Deep sleep", "brown:70,fan:35"),
]

TIMER_MINS = (0, 15, 30, 45, 60, 120, 240, 480)
TIMER_LABELS = ("Off", "15 min", "30 min", "45 min", "1 hour", "2 hours", "4 hours", "8 hours")
TIMER_SHORT = ("Off", "15m", "30m", "45m", "1h", "2h", "4h", "8h")


# ---- Vector icons on a 0..100 grid (exact match to app_pinknoise.c) ----
def _draw_sound_icon(d: Draw, k: int, cx: float, cy: float, s: float, g: int) -> None:
    ink = BLACK if g == WHITE else WHITE
    gs = s / 100.0
    ox, oy = cx - s / 2.0, cy - s / 2.0
    X = lambda v: ox + v * gs
    Y = lambda v: oy + v * gs
    S = lambda v: max(1.0, v * gs)
    L = lambda x0, y0, x1, y1, t, col=g: d.line(X(x0), Y(y0), X(x1), Y(y1), S(t), col)
    D = lambda x, y, r, col=g: d.disc(X(x), Y(y), S(r), col)
    RR = lambda x, y, w, h, r, col=g: d.round_rect(X(x), Y(y), S(w), S(h), S(r), col)
    P = lambda pts, col=g: d.polygon([X(v) if i % 2 == 0 else Y(v) for i, v in enumerate(pts)], col)

    def wave(x0, x1, y, amp, cycles, ph, t):
        px = py = 0.0
        for i in range(25):
            x = x0 + (x1 - x0) * i / 24.0
            yy = y + amp * math.sin(2.0 * math.pi * (cycles * i / 24.0 + ph))
            if i:
                L(px, py, x, yy, t)
            px, py = x, yy

    def zig(ys, amp, t):
        n = len(ys)
        for i in range(1, n):
            L(12 + 76.0 * (i - 1) / (n - 1), 50 + amp * ys[i - 1],
              12 + 76.0 * i / (n - 1), 50 + amp * ys[i], t)

    def cloud(dy):
        D(36, 40 + dy, 13); D(54, 33 + dy, 17); D(70, 43 + dy, 11)
        RR(22, 38 + dy, 58, 17, 8.5)

    if k == 0:  # white
        zig((0.2, -0.9, 0.7, -0.4, 1.0, -0.8, 0.3, -1.0, 0.8, -0.3, 0.9, -0.6,
             0.5, -0.9, 0.6, -0.2, 1.0, -0.7, 0.4, -0.95, 0.75, -0.5, 0.85, -0.1), 26, 3.2)
    elif k == 1:  # pink
        zig((0, 0.7, -0.5, 0.95, -0.3, 0.4, -0.9, 0.6, -0.6, 1.0, -0.4, 0.2, -0.8, 0.1), 28, 4.5)
    elif k == 2:  # brown
        wave(12, 88, 50, 22, 1.25, 0, 6)
    elif k == 3:  # green
        for i in range(24):
            x0, x1 = 12 + 76.0 * i / 24.0, 12 + 76.0 * (i + 1) / 24.0
            e0 = math.exp(-((x0 - 50) / 20.0) ** 2)
            e1 = math.exp(-((x1 - 50) / 20.0) ** 2)
            L(x0, 50 + 30 * e0 * math.sin(i * 0.9), x1, 50 + 30 * e1 * math.sin((i + 1) * 0.9), 4.5)
    elif k == 4:  # rain
        cloud(-4)
        for i in range(3): L(34 + 16 * i, 66, 29 + 16 * i, 80, 5)
        L(42, 84, 39, 92, 5); L(58, 84, 55, 92, 5)
    elif k == 5:  # thunder
        cloud(-10)
        P((52, 46, 38, 70, 50, 70, 42, 94, 66, 62, 54, 62, 62, 46))
    elif k == 6:  # ocean
        d.arc(X(46), Y(58), S(24), S(9), 170, 400, g)
        d.arc(X(52), Y(54), S(10), S(5), 200, 390, g)
        wave(8, 92, 84, 4, 2, 0.25, 5)
    elif k == 7:  # stream
        for i in range(3): wave(12 + i * 4, 88 - (2 - i) * 4, 34 + i * 16, 5, 1.6, i * 0.3, 4.5)
        D(30, 80, 6); D(46, 82, 4.5); D(70, 80, 7)
    elif k == 8:  # fire
        P((50, 10, 63, 30, 72, 48, 71, 63, 63, 74, 50, 79, 37, 74, 29, 63, 28, 49, 35, 36, 42, 44, 43, 27))
        P((50, 46, 58, 58, 58, 68, 50, 74, 42, 68, 42, 58), ink)
        L(24, 92, 76, 82, 7); L(24, 82, 76, 92, 7)
    elif k == 9:  # wind
        L(12, 40, 64, 40, 5); d.arc(X(64), Y(31), S(9), S(5), 180, 450, g)
        L(22, 58, 80, 58, 5); d.arc(X(80), Y(49), S(9), S(5), 180, 450, g)
        L(12, 76, 58, 76, 5); d.arc(X(58), Y(85), S(9), S(5), -90, 180, g)
    elif k == 10:  # fan
        d.ring(X(50), Y(42), S(34), S(3.5), g)
        for i in range(3):
            a = (i * 120 - 90) * math.pi / 180.0
            L(50 + 9 * math.cos(a), 42 + 9 * math.sin(a),
              50 + 22 * math.cos(a + 0.35), 42 + 22 * math.sin(a + 0.35), 15)
        D(50, 42, 6, ink); D(50, 42, 3.5, g)
        L(50, 76, 50, 88, 5); RR(32, 87, 36, 7, 3.5)
    elif k == 11:  # train
        RR(26, 10, 48, 62, 10); RR(32, 18, 36, 22, 4, ink)
        D(37, 56, 4.5, ink); D(63, 56, 4.5, ink); RR(36, 46, 28, 3, 1.5, ink)
        L(36, 74, 24, 94, 4.5); L(64, 74, 76, 94, 4.5)
        L(31, 82, 69, 82, 3.5); L(27, 89, 73, 89, 3.5)
    elif k == 12:  # crickets
        P((16, 60, 26, 50, 58, 45, 74, 50, 70, 60, 34, 64)); D(78, 50, 7.5)
        L(82, 45, 94, 18, 2.5); L(79, 44, 70, 14, 2.5)
        L(46, 50, 34, 28, 4.5); L(34, 28, 24, 74, 4)
        L(66, 58, 74, 72, 3.5); L(58, 60, 58, 74, 3.5)
    elif k == 13:  # birds
        D(46, 54, 17); D(63, 39, 11)
        P((72, 35, 85, 39, 72, 43)); P((32, 56, 10, 44, 16, 64)); D(65, 37, 2.4, ink)
        L(46, 70, 44, 78, 3); L(53, 69, 53, 77, 3); L(16, 79, 86, 75, 4)
    elif k == 14:  # cafe
        RR(22, 42, 44, 36, 9); d.ring(X(69), Y(57), S(9), S(5), g); RR(14, 80, 66, 7, 3.5)
        for i in range(3):
            x = 32 + 12 * i
            for j in range(6):
                L(x + 3 * math.sin(j * 1.1 + i), 14 + j * 4, x + 3 * math.sin((j + 1) * 1.1 + i), 18 + j * 4, 3.5)
    elif k == 15:  # purr
        P((24, 44, 28, 12, 47, 32)); P((76, 44, 72, 12, 53, 32)); D(50, 56, 27)
        d.arc(X(39), Y(56), S(6), S(3), 180, 360, ink); d.arc(X(61), Y(56), S(6), S(3), 180, 360, ink)
        P((45, 64, 55, 64, 50, 70), ink)
        L(23, 62, 4, 57, 2.5); L(24, 69, 5, 72, 2.5); L(77, 62, 96, 57, 2.5); L(76, 69, 95, 72, 2.5)


def _draw_moon(d: Draw, cx: float, cy: float, r: float, g: int, bg: int) -> None:
    d.disc(cx, cy, r, g)
    d.disc(cx + r * 0.45, cy - r * 0.3, r * 0.84, bg)


def _parse_mix(s: str) -> list[list[int]]:
    out: list[list[int]] = []
    seen: set[int] = set()
    for part in (s or "").replace(" ", ",").split(","):
        if not part:
            continue
        sid, _, lv_s = part.partition(":")
        k = SOUND_IDX.get(sid.strip())
        if k is None or k in seen:
            continue
        try: lv = int(lv_s) if lv_s else 60
        except ValueError: lv = 60
        lv = max(10, min(100, lv))
        out.append([k, lv])
        seen.add(k)
        if len(out) >= MAX_ON:
            break
    return out


def _mix_str(mx: list[list[int]], sep: str = ",") -> str:
    return sep.join("%s:%d" % (SOUNDS[k][0], lv) for k, lv in mx)


def _mix_title(mx: list[list[int]], name: str) -> str:
    if name:
        return name
    if not mx:
        return "Nothing in the mix"
    return " + ".join(SOUNDS[k][1] for k, _ in mx)


class PinkNoiseState:
    def __init__(self, app: App):
        self.app = app
        self.mx: list[list[int]] = []
        self.mix_name = ""
        self.vol = 70
        self.playing = False
        self.saved: list[tuple[str, str]] = []
        self.timer_mins = 0
        self.timer_end = 0.0
        self.timer_fading = False
        self.note = ""
        self.note_until = 0.0
        self._tick_gen = 0

    def _p(self, name: str) -> str:
        return os.path.join(self.app.data, name)

    def load(self) -> None:
        self.mx, self.mix_name, self.vol = [], "", 70
        try:
            with open(self._p("state.conf"), encoding="utf-8") as f:
                for line in f:
                    k, eq, v = line.strip().partition("=")
                    if not eq: continue
                    if k == "mix": self.mx = _parse_mix(v)
                    elif k == "name": self.mix_name = v
                    elif k == "vol":
                        try: self.vol = max(0, min(100, int(v)))
                        except ValueError: pass
        except OSError:
            pass
        self.saved = []
        try:
            with open(self._p("mixes.txt"), encoding="utf-8") as f:
                for line in f:
                    if "\t" in line:
                        nm, ms = line.rstrip("\n").split("\t", 1)
                        if nm and ms and len(self.saved) < MAX_SAVED:
                            self.saved.append((nm, ms))
        except OSError:
            pass
        # Preview overrides (tools/shots.sh)
        pv_mix = os.environ.get("CYBERSLATE_PN_MIX", "")
        if pv_mix:
            self.mx = _parse_mix(pv_mix)
            self.mix_name = ""
            self.playing = os.environ.get("CYBERSLATE_PN_PLAYING") == "1"
            tm = int(os.environ.get("CYBERSLATE_PN_TIMER") or "0")
            if tm > 0:
                self.timer_mins = tm
                self.timer_end = time.monotonic() + tm * 60.0

    def save(self) -> None:
        if os.environ.get("CYBERSLATE_PN_MIX"):
            return
        with open(self._p("state.conf"), "w", encoding="utf-8") as f:
            f.write("mix=%s\nname=%s\nvol=%d\n" % (_mix_str(self.mx), self.mix_name, self.vol))

    def save_mixes(self) -> None:
        with open(self._p("mixes.txt"), "w", encoding="utf-8") as f:
            for nm, ms in self.saved:
                f.write("%s\t%s\n" % (nm, ms))

    def gain(self) -> float:
        base = (self.vol * self.vol) / 10000.0
        if self.timer_end > 0 and self.playing:
            rem = self.timer_end - time.monotonic()
            if 0 < rem < 30.0:
                self.timer_fading = True
                return base * max(0.0, rem / 30.0)
        self.timer_fading = False
        return base

    def send_mix(self) -> None:
        self.app.noise("mix " + (_mix_str(self.mx, " ") or "none:0"))
        self.app.noise("gain %.4f" % self.gain())

    def set_playing(self, on: bool) -> None:
        if on and not self.mx:
            return
        self.playing = on
        if on:
            self.send_mix()
            self.app.noise("play")
            self.app.logm("pinknoise: playing %d sound%s" % (len(self.mx), "" if len(self.mx) == 1 else "s"))
        else:
            self.app.noise("pause")
            self.app.logm("pinknoise: paused")
        self.push_standby_face()

    def set_timer(self, mins: int) -> None:
        self.timer_mins = mins
        self.timer_end = (time.monotonic() + mins * 60.0) if mins > 0 else 0.0
        self.timer_fading = False
        if mins > 0 and not self.playing and self.mx:
            self.set_playing(True)
        elif self.playing:
            self.app.noise("gain %.4f" % self.gain())

    def timer_label(self, short: bool = False) -> str:
        if self.timer_end <= 0:
            return "Off"
        rem = max(0, int(math.ceil(self.timer_end - time.monotonic())))
        if rem >= 3600:
            h, m = rem // 3600, (rem % 3600) // 60
            return ("%dh%dm" % (h, m) if m else "%dh" % h) if short else ("%d h %d min" % (h, m) if m else "%d hour%s" % (h, "" if h == 1 else "s"))
        m = max(1, (rem + 59) // 60)
        return ("%dm" % m) if short else ("%d min" % m)

    def push_standby_face(self) -> None:
        if not self.mx:
            self.app.standby_face(None)
            return
        mx = [list(item) for item in self.mx]
        title = _mix_title(mx, self.mix_name) + ("" if self.playing else "  \u00b7  Paused")
        look = (1 if self.playing else 0)
        for k, lv in mx:
            look = look * 37 + k * 11 + lv

        def draw_sb(d: Draw) -> None:
            top0, lines_h = 24.0, 96.0
            side = STANDBY_FACE_H - top0 - lines_h
            n = len(mx)
            rows = 1 if n <= 3 else 2
            per = [n if n <= 3 else (n + 1) // 2, 0 if n <= 3 else n // 2]
            sz = side * (0.48 if n == 1 else 0.36 if n == 2 else 0.27)
            rh = side / rows
            idx = 0
            for r in range(rows):
                for c in range(per[r]):
                    k = mx[idx][0]
                    idx += 1
                    span = (DW - 2 * MARGIN) / max(1, per[r]) * (0.7 if per[r] == 2 else 1.0)
                    cx = DW / 2.0 + (c - (per[r] - 1) / 2.0) * span
                    cy = top0 + rh * r + rh / 2.0 - 18.0
                    _draw_sound_icon(d, k, cx, cy, sz, BLACK)
                    d.text_box(SEMI, 11, cx - 150, cy + sz / 2.0 + 6, 300, 36, CENTRE, DARK, SOUNDS[k][1])
            d.text_wrap(BOLD, 11.5, MARGIN, top0 + side + 14, DW - 2 * MARGIN, 2, 0, CENTRE, BLACK, title)

        self.app.standby_face(draw_sb, look=look)

    def on_noise_event(self, what: str, v: Any) -> None:
        if what == "playing":
            self.playing = (str(v) == "1")
            self.push_standby_face()
            if self.app.visible:
                self.app.redraw(RD_FAST)
        elif what == "out" and str(v) == "0":
            self.playing = False
            self.push_standby_face()
            if self.app.visible:
                self.app.redraw(RD_FAST)
        elif what == "err" and v:
            self.note = str(v)
            self.note_until = time.monotonic() + 3.0
            if self.app.visible:
                self.app.redraw(RD_FAST)

    def arm_tick(self) -> None:
        self._tick_gen += 1
        gen = self._tick_gen
        def tick():
            if gen != self._tick_gen or not self.app.visible:
                return
            changed = False
            if self.note and time.monotonic() >= self.note_until:
                self.note = ""
                changed = True
            if self.timer_end > 0 and self.playing:
                rem = self.timer_end - time.monotonic()
                if rem <= 0:
                    self.timer_end = 0.0
                    self.timer_mins = 0
                    self.set_playing(False)
                    changed = True
                elif rem < 30.0:
                    self.app.noise("gain %.4f" % self.gain())
                    changed = True
            if changed:
                self.app.redraw(RD_FAST)
            self.arm_tick()
        self.app.after(1.0, tick)


# ---- Main Landscape Mixer Screen (4×4 grid left, active mix + bottom controls right — 100% inside 1024×758) ----
class PinkNoiseScreen(Screen):
    name = "pinknoise"
    HOT_PLAY = 1
    HOT_VMINUS = 2
    HOT_VPLUS = 3
    HOT_TIMER = 4
    HOT_MIXES = 5
    HOT_GRID0 = 100
    HOT_RM0 = 200
    HOT_STEP0 = 300   # + row*10 + step(0..9)

    def enter(self) -> None:
        st: PinkNoiseState = self.app.pn
        st.load()
        self.app.noise_events(st.on_noise_event)
        st.push_standby_face()
        st.arm_tick()

    def leave(self) -> None:
        st: PinkNoiseState = self.app.pn
        st._tick_gen += 1
        self.app.noise_stop()
        st.playing = False
        self.app.standby_face(None)

    def draw(self, d: Draw) -> None:
        st: PinkNoiseState = self.app.pn
        d.clear(WHITE)
        d.header("Pink Noise")

        # Left column: 4 × 4 sound grid
        gx0, gy0 = MARGIN, HEADER_H + 14.0
        gw = 516.0
        gh = DH - gy0 - 16.0
        gap = 10.0
        cw = (gw - 3 * gap) / 4.0
        ch = (gh - 3 * gap) / 4.0
        active_ids = {k for k, _ in st.mx}
        full = len(st.mx) >= MAX_ON

        for i, (_, name) in enumerate(SOUNDS):
            x = gx0 + (i % 4) * (cw + gap)
            y = gy0 + (i // 4) * (ch + gap)
            on = i in active_ids
            dim = (not on) and full
            if on:
                d.round_rect(x, y, cw, ch, 14, BLACK)
            else:
                d.round_rect(x, y, cw, ch, 14, WHITE)
                d.round_frame(x, y, cw, ch, 14, 1.8 if dim else 2.2, LIGHT if dim else BLACK)
            fg = WHITE if on else (GRAY if dim else BLACK)
            _draw_sound_icon(d, i, x + cw / 2.0, y + ch * 0.42, min(cw * 0.56, ch * 0.50), fg)
            d.text_box(SEMI if on else SANS, 8.2, x + 4, y + ch - 38, cw - 8, 30, CENTRE, fg, name)
            d.hot(self.HOT_GRID0 + i, x, y, cw, ch, 14)

        # Vertical divider
        div_x = gx0 + gw + 18.0
        d.fill_rect(div_x, HEADER_H + 14, 1.5, DH - HEADER_H - 30, LIGHT)

        # Right column: mix header, up to 5 level rows, and bottom controls (vol, play/pause, sleep timer)
        rx = div_x + 18.0
        rw = DW - MARGIN - rx
        ry = HEADER_H + 14.0

        mix_btn_w = 114.0
        d.text_box(BOLD, 11.2, rx, ry, rw - mix_btn_w - 8, 44, LEFT, BLACK,
                   self.app.fit_text(_mix_title(st.mx, st.mix_name), BOLD, 11.2, rw - mix_btn_w - 10))
        d.round_frame(rx + rw - mix_btn_w, ry + 2, mix_btn_w, 40, 20, 2.0, BLACK)
        d.text_box(SEMI, 9.2, rx + rw - mix_btn_w, ry + 2, mix_btn_w, 40, CENTRE, BLACK, "Mixes \u203a")
        d.hot_shape(self.HOT_MIXES, rx + rw - mix_btn_w - 6, ry - 4, mix_btn_w + 12, 52,
                    rx + rw - mix_btn_w, ry + 2, mix_btn_w, 40, 20)
        ry += 50.0
        d.hline(rx, rx + rw, ry, 1.5, LIGHT)
        ry += 10.0

        if not st.mx:
            d.text_wrap(SANS, 10, rx + 8, ry + 60, rw - 16, 4, 0, CENTRE, DARK,
                        "Tap sounds on the left to build a mix, or open Mixes \u203a for presets.")
        else:
            row_h = 88.0
            for idx, (k, lv) in enumerate(st.mx):
                y = ry + idx * row_h
                d.text_box(SEMI, 9.8, rx, y + 4, rw - 126, 32, LEFT, BLACK, SOUNDS[k][1])
                d.text_box(SANS, 8.5, rx + rw - 122, y + 6, 74, 28, RIGHT, DARK, "%d%%" % lv)
                # Remove button (exact ring shape)
                rcx, rcy, rr = rx + rw - 20, y + 20, 17.0
                d.ring(rcx, rcy, rr, 2.0, DARK)
                d.line(rcx - 6, rcy - 6, rcx + 6, rcy + 6, 2.2, DARK)
                d.line(rcx + 6, rcy - 6, rcx - 6, rcy + 6, 2.2, DARK)
                d.hot_shape(self.HOT_RM0 + idx, rcx - 24, rcy - 24, 48, 48,
                            rcx - rr, rcy - rr, rr * 2, rr * 2, rr)
                # 10-step level bar (each step 10..100)
                sgap = 5.0
                sw = (rw - 9 * sgap) / 10.0
                sy = y + 42.0
                sh = 28.0
                filled = max(1, min(10, (lv + 5) // 10))
                for step in range(10):
                    sx = rx + step * (sw + sgap)
                    if step < filled:
                        d.round_rect(sx, sy, sw, sh, 4, BLACK)
                    else:
                        d.round_frame(sx, sy, sw, sh, 4, 1.5, GRAY)
                    d.hot_shape(self.HOT_STEP0 + idx * 10 + step, sx - 2, sy - 6, sw + 4, sh + 12,
                                sx, sy, sw, sh, 4)
                d.hline(rx, rx + rw, y + row_h - 4, 1.0, LIGHT)

        if st.note:
            d.text_box(SANS, 8.8, rx, DH - 134, rw, 28, CENTRE, DARK, st.note)

        # Bottom control bar (100% on-screen at y = DH - 98 .. DH - 18)
        ctrl_cy = DH - 58.0
        d.hline(rx, rx + rw, ctrl_cy - 48, 1.5, LIGHT)

        # Volume pill (-  70%  +)
        vx, vw, vh = rx, 146.0, 56.0
        vy = ctrl_cy - vh / 2.0
        d.round_frame(vx, vy, vw, vh, vh / 2.0, 2.2, BLACK)
        d.text_box(BOLD, 13, vx, vy, 44, vh, CENTRE, BLACK, "\u2212")
        d.text_box(SEMI, 9.5, vx + 40, vy, 66, vh, CENTRE, BLACK, "%d%%" % st.vol)
        d.text_box(BOLD, 13, vx + vw - 44, vy, 44, vh, CENTRE, BLACK, "+")
        d.hot_shape(self.HOT_VMINUS, vx - 4, vy - 6, 54, vh + 12, vx, vy, 50, vh, vh / 2.0)
        d.hot_shape(self.HOT_VPLUS, vx + vw - 50, vy - 6, 54, vh + 12, vx + vw - 50, vy, 50, vh, vh / 2.0)

        # Play / Pause disc (center)
        pcx, pr = rx + rw / 2.0, 38.0
        has = bool(st.mx)
        if has:
            d.disc(pcx, ctrl_cy, pr, BLACK)
            if st.playing:
                d.round_rect(pcx - 13, ctrl_cy - 15, 9, 30, 2, WHITE)
                d.round_rect(pcx + 4, ctrl_cy - 15, 9, 30, 2, WHITE)
            else:
                d.polygon([pcx - 10, ctrl_cy - 16, pcx + 17, ctrl_cy, pcx - 10, ctrl_cy + 16], WHITE)
        else:
            d.ring(pcx, ctrl_cy, pr, 2.5, GRAY)
            d.polygon([pcx - 10, ctrl_cy - 16, pcx + 17, ctrl_cy, pcx - 10, ctrl_cy + 16], GRAY)
        d.hot_shape(self.HOT_PLAY, pcx - pr - 6, ctrl_cy - pr - 6, (pr + 6) * 2, (pr + 6) * 2,
                    pcx - pr, ctrl_cy - pr, pr * 2, pr * 2, pr)

        # Sleep timer pill (right)
        tw, th = 128.0, 56.0
        tx, ty = rx + rw - tw, ctrl_cy - th / 2.0
        t_on = st.timer_end > 0
        if t_on:
            d.round_rect(tx, ty, tw, th, th / 2.0, BLACK)
        else:
            d.round_frame(tx, ty, tw, th, th / 2.0, 2.2, BLACK)
        _draw_moon(d, tx + 26, ctrl_cy, 11.0, WHITE if t_on else BLACK, BLACK if t_on else WHITE)
        d.text_box(SEMI, 9.5, tx + 40, ty, tw - 46, th, CENTRE, WHITE if t_on else BLACK, st.timer_label(short=True))
        d.hot_shape(self.HOT_TIMER, tx - 4, ty - 6, tw + 8, th + 12, tx, ty, tw, th, th / 2.0)

    def event(self, e: Ev) -> None:
        st: PinkNoiseState = self.app.pn
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        if self.HOT_GRID0 <= e.hot < self.HOT_GRID0 + len(SOUNDS):
            k = e.hot - self.HOT_GRID0
            found = next((i for i, (sk, _) in enumerate(st.mx) if sk == k), -1)
            if found >= 0:
                st.mx.pop(found)
                st.mix_name = ""
                if not st.mx and st.playing:
                    st.set_playing(False)
                elif st.playing:
                    st.send_mix()
                    st.push_standby_face()
            elif len(st.mx) < MAX_ON:
                st.mx.append([k, 60])
                st.mix_name = ""
                st.set_playing(True)
            else:
                st.note = "5 sounds at most"
                st.note_until = time.monotonic() + 2.5
            st.save()
            self.app.redraw(RD_FAST)
            return
        if self.HOT_RM0 <= e.hot < self.HOT_RM0 + len(st.mx):
            st.mx.pop(e.hot - self.HOT_RM0)
            st.mix_name = ""
            if not st.mx and st.playing:
                st.set_playing(False)
            elif st.playing:
                st.send_mix()
                st.push_standby_face()
            st.save()
            self.app.redraw(RD_FAST)
            return
        if self.HOT_STEP0 <= e.hot < self.HOT_STEP0 + MAX_ON * 10:
            off = e.hot - self.HOT_STEP0
            idx, step = off // 10, off % 10
            if idx < len(st.mx):
                st.mx[idx][1] = (step + 1) * 10
                st.mix_name = ""
                if st.playing:
                    st.send_mix()
                st.save()
                self.app.redraw(RD_FAST)
            return
        if e.hot == self.HOT_PLAY and st.mx:
            st.set_playing(not st.playing)
            self.app.redraw(RD_FAST)
        elif e.hot == self.HOT_VMINUS:
            st.vol = max(0, st.vol - 10)
            if st.playing:
                self.app.noise("gain %.4f" % st.gain())
            st.save()
            self.app.redraw(RD_FAST)
        elif e.hot == self.HOT_VPLUS:
            st.vol = min(100, st.vol + 10)
            if st.playing:
                self.app.noise("gain %.4f" % st.gain())
            st.save()
            self.app.redraw(RD_FAST)
        elif e.hot == self.HOT_MIXES:
            self.app.push(MixesScreen)
        elif e.hot == self.HOT_TIMER:
            self.app.backdrop()
            self.app.push(TimerScreen)


# ---- Mixes & Presets Screen ----
class MixesScreen(Screen):
    name = "pn_mixes"
    HOT_SAVE = 1
    HOT_PRESET0 = 50
    HOT_SAVED0 = 100
    HOT_DEL0 = 150

    def draw(self, d: Draw) -> None:
        st: PinkNoiseState = self.app.pn
        d.clear(WHITE)
        d.header("Mixes", "Save mix" if (st.mx and len(st.saved) < MAX_SAVED) else None, self.HOT_SAVE)
        y = HEADER_H + 16.0
        col_w = (DW - 2 * MARGIN - 24.0) / 2.0

        # Built-in presets in 2 columns (8 items = 4 rows)
        d.text_box(SEMI, 8.8, MARGIN, y, DW - 2 * MARGIN, 30, LEFT, DARK, "PRESETS")
        y += 34.0
        for i, (nm, ms) in enumerate(PRESETS):
            px = MARGIN + (i % 2) * (col_w + 24.0)
            py = y + (i // 2) * 84.0
            on = (st.mix_name == nm)
            if on:
                d.round_rect(px, py, col_w, 72, 14, BLACK)
            else:
                d.round_frame(px, py, col_w, 72, 14, 2.0, BLACK)
            d.text_box(SEMI, 10.8, px + 18, py + 8, col_w - 36, 32, LEFT, WHITE if on else BLACK, nm)
            desc = " + ".join(SOUNDS[k][1] for k, _ in _parse_mix(ms))
            d.text_box(SANS, 8.4, px + 18, py + 40, col_w - 36, 24, LEFT, LIGHT if on else DARK, desc)
            d.hot(self.HOT_PRESET0 + i, px, py, col_w, 72, 14)

        y += 4 * 84.0 + 18.0
        if st.saved:
            d.text_box(SEMI, 8.8, MARGIN, y, DW - 2 * MARGIN, 30, LEFT, DARK, "SAVED MIXES")
            y += 34.0
            for i, (nm, ms) in enumerate(st.saved):
                px = MARGIN + (i % 2) * (col_w + 24.0)
                py = y + (i // 2) * 82.0
                d.round_frame(px, py, col_w - 54, 70, 14, 2.0, BLACK)
                d.text_box(SEMI, 10.5, px + 16, py + 8, col_w - 86, 30, LEFT, BLACK, nm)
                desc = " + ".join(SOUNDS[k][1] for k, _ in _parse_mix(ms))
                d.text_box(SANS, 8.2, px + 16, py + 38, col_w - 86, 24, LEFT, DARK, desc)
                d.hot(self.HOT_SAVED0 + i, px, py, col_w - 54, 70, 14)
                d.round_frame(px + col_w - 46, py + 11, 46, 48, 12, 1.8, DARK)
                d.text_box(BOLD, 11, px + col_w - 46, py + 11, 46, 48, CENTRE, DARK, "\u2715")
                d.hot(self.HOT_DEL0 + i, px + col_w - 46, py + 11, 46, 48, 12)

    def _del_saved(self, idx: int) -> None:
        st: PinkNoiseState = self.app.pn
        if 0 <= idx < len(st.saved):
            st.saved.pop(idx)
            st.save_mixes()
            self.app.redraw(RD_FAST)

    def event(self, e: Ev) -> None:
        st: PinkNoiseState = self.app.pn
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.hot == self.HOT_SAVE and st.mx and len(st.saved) < MAX_SAVED:
            nm = "Mix %d" % (len(st.saved) + 1)
            st.saved.append((nm, _mix_str(st.mx)))
            st.mix_name = nm
            st.save_mixes()
            st.save()
            self.app.redraw(RD_FAST)
            return
        if self.HOT_PRESET0 <= e.hot < self.HOT_PRESET0 + len(PRESETS):
            nm, ms = PRESETS[e.hot - self.HOT_PRESET0]
            st.mx = _parse_mix(ms)
            st.mix_name = nm
            st.save()
            st.set_playing(True)
            self.app.pop()
            return
        if self.HOT_SAVED0 <= e.hot < self.HOT_SAVED0 + len(st.saved):
            nm, ms = st.saved[e.hot - self.HOT_SAVED0]
            st.mx = _parse_mix(ms)
            st.mix_name = nm
            st.save()
            st.set_playing(True)
            self.app.pop()
            return
        if self.HOT_DEL0 <= e.hot < self.HOT_DEL0 + len(st.saved):
            idx = e.hot - self.HOT_DEL0
            kit.Confirm.ask(self.app, e, "Delete saved mix?", st.saved[idx][0],
                            lambda: self._del_saved(idx), yes="Delete")


# ---- Sleep Timer Overlay ----
class TimerScreen(Screen):
    name = "pn_timer"
    HOT_OPT0 = 50

    def draw(self, d: Draw) -> None:
        st: PinkNoiseState = self.app.pn
        d.backdrop()
        w, h = 640.0, 440.0
        x, y = (DW - w) / 2.0, (DH - h) / 2.0
        d.round_rect(x, y, w, h, 26, WHITE)
        d.round_frame(x, y, w, h, 26, 3.0, BLACK)
        _draw_moon(d, x + 52, y + 48, 16, BLACK, WHITE)
        d.text_box(BOLD, 14, x + 82, y + 26, w - 110, 44, LEFT, BLACK, "Sleep timer")
        sub = ((st.timer_label() + " left. ") if st.timer_end > 0 else "") + "The last 30 s fade out, then sound stops."
        d.text_wrap(SANS, 9.5, x + 36, y + 82, w - 72, 2, 0, LEFT, DARK, sub)
        gw = (w - 72 - 36) / 4.0
        for i, mins in enumerate(TIMER_MINS):
            gx = x + 36 + (i % 4) * (gw + 12.0)
            gy = y + 168 + (i // 4) * 96.0
            on = (st.timer_mins == mins and (mins == 0 or st.timer_end > 0))
            if on:
                d.round_rect(gx, gy, gw, 76, 16, BLACK)
            else:
                d.round_frame(gx, gy, gw, 76, 16, 2.2, BLACK)
            d.text_box(SEMI, 10.5, gx, gy, gw, 76, CENTRE, WHITE if on else BLACK, TIMER_LABELS[i])
            d.hot(self.HOT_OPT0 + i, gx, gy, gw, 76, 16)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if self.HOT_OPT0 <= e.hot < self.HOT_OPT0 + len(TIMER_MINS):
            i = e.hot - self.HOT_OPT0
            self.app.pn.set_timer(TIMER_MINS[i])
            self.app.logm("pinknoise: sleep timer %s" % TIMER_LABELS[i])
            self.app.pop()
            return
        x, y, w, h = (DW - 640.0) / 2.0, (DH - 440.0) / 2.0, 640.0, 440.0
        if not (x <= e.x <= x + w and y <= e.y <= y + h):
            self.app.pop()


# ---- No-headphones card (for shots / offline preview) ----
class HeadphonesScreen(Screen):
    name = "pn_headphones"
    HOT_CLOSE = 1

    def draw(self, d: Draw) -> None:
        d.backdrop()
        w, h = 620.0, 300.0
        x, y = (DW - w) / 2.0, (DH - h) / 2.0
        d.round_rect(x, y, w, h, 26, WHITE)
        d.round_frame(x, y, w, h, 26, 3.0, BLACK)
        d.text_box(BOLD, 14, x + 36, y + 32, w - 72, 44, CENTRE, BLACK, "No headphones connected")
        d.text_wrap(SANS, 10, x + 44, y + 92, w - 88, 3, 0, CENTRE, DARK,
                    "This slate plays only through Bluetooth headphones. The mix plays when they connect.")
        d.button(self.HOT_CLOSE, x + 160, y + h - 98, w - 320, 70, "Not now", 0)

    def event(self, e: Ev) -> None:
        if e.type == "tap":
            self.app.pop()


class PinkNoiseApp(App):
    def __init__(self):
        super().__init__("pinknoise", PinkNoiseScreen)
        self.pn = PinkNoiseState(self)


app = PinkNoiseApp()


def goto_pn_mixes(a: PinkNoiseApp) -> None:
    a.push(MixesScreen)


def goto_pn_timer(a: PinkNoiseApp) -> None:
    a.backdrop()
    a.push(TimerScreen)


def goto_pn_headphones(a: PinkNoiseApp) -> None:
    a.backdrop()
    a.push(HeadphonesScreen)
