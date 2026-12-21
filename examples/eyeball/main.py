"""
Eyeball — the eyeballing geometry game (after woodgears.ca/eyeball; docs/guide/eyeball.md). Python since 2026-11-29,
move for move what app_eyeball.c was (git history has it), with no C of its own: the square is the screen's layer
(slate's `with d.layer()`), which rossini redraws by itself as the finger moves, in A2.

Seven puzzles, three rounds each: make a parallelogram, find a midpoint, bisect an angle, find a triangle's centre
(incentre), a circle's centre, make a right angle, find where three lines converge. Drag anywhere to move the square.
It follows the finger's movement (like a trackpad), so the finger never covers it. Done shows the exact answer in grey
and the error: design pixels (the 758x1024 canvas, the same on every Kindle), or for the two angle puzzles degrees x 2,
as in the original. Score = average error.

Speed: each finger move updates the square; once the moves waiting are read, the layer goes to rossini, which repaints
the box the square and its lines covered from the saved scene, draws them at the newest position, refreshes that box
in A2 and waits for the panel. Each new puzzle is one flashing GC16; each lift, a flashing GC16 under the header (the
user, 2026-11-15: "every time we lift a finger it should hard refresh the screen"). The line above the button shows the
last drag's frames, fps, refresh ("ink"), draw and touch→ink times (rossini's, per layer); they go to the log too.
Best score: CYBERSLATE_HOME/eyeball.best.
"""
import math
import os
import time

import slate
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, MONO, MONO_BOLD, PALE, RD_FAST,
                   RD_FLASH, RD_QUIET, SANS, SEMI, WHITE, Screen, log)

LAND = DW > DH
PA_X = 30.0
PA_W = DW - 60.0
BTN_H = 74.0 if LAND else 96.0
BTN_Y = DH - BTN_H - (16.0 if LAND else 22.0)
HUD_Y = BTN_Y - (28.0 if LAND else 36.0)
PA_Y = HEADER_H + (86.0 if LAND else 112.0)
PA_H = HUD_Y - PA_Y - (6.0 if LAND else 10.0)
ROUNDS, NPUZ = 3, 7
PUZ_NAME = ["Parallelogram", "Midpoint", "Bisect angle", "Triangle centre", "Circle centre", "Right angle", "Convergence"]
PUZ_HELP = [
    "Move the square to the fourth corner of the parallelogram.",
    "Slide the square to the middle of the line.",
    "Move the square so its line cuts the angle in half.",
    "Move the square to the centre of the biggest circle that fits inside.",
    "Move the square to the centre of the circle.",
    "Move the square so the two lines make a right angle.",
    "Move the square to where the three lines would meet.",
]
PARA, MID, BISECT, TRI, CIRCLE, RIGHT_, CONV = range(7)
HOT_MAIN = 1
LINE_T, SQ = 3.2, 34.0   # design px; the square


# ---- geometry (points are (x, y) tuples) ----------------------------------------------------------------------------
def add(a, b): return (a[0] + b[0], a[1] + b[1])
def sub(a, b): return (a[0] - b[0], a[1] - b[1])
def mul(a, k): return (a[0] * k, a[1] * k)
def length(a): return math.hypot(a[0], a[1])
def dist(a, b): return length(sub(a, b))
def direction(ang): return (math.cos(ang), math.sin(ang))
def rad(d): return d * math.pi / 180.0


def angle_at(v, a, b):   # angle a-v-b in radians, 0..pi
    p, q = sub(a, v), sub(b, v)
    c = (p[0] * q[0] + p[1] * q[1]) / (length(p) * length(q))
    return math.acos(max(-1.0, min(1.0, c)))


class Rng:   # xorshift32, as the C one
    def __init__(self, seed): self.s = (seed & 0xFFFFFFFF) or 1
    def rnd(self, lo, hi):
        s = self.s
        s ^= (s << 13) & 0xFFFFFFFF
        s ^= s >> 17
        s ^= (s << 5) & 0xFFFFFFFF
        self.s = s
        return lo + (hi - lo) * (s / 4294967296.0)
    def sign(self): return -1 if self.rnd(0, 1) < 0.5 else 1


def inside(p, m): return PA_X + m <= p[0] <= PA_X + PA_W - m and PA_Y + m <= p[1] <= PA_Y + PA_H - m
def clamp_pa(p, m): return (min(max(p[0], PA_X + m), PA_X + PA_W - m), min(max(p[1], PA_Y + m), PA_Y + PA_H - m))


class Puzzle:
    def __init__(self, type):
        self.type = type
        self.a = self.b = self.c = self.v = self.ans = self.m = (0.0, 0.0)
        self.l = []   # convergence: the three segments, [i][0] nearest the point
        self.r = 0.0
        self.t = 0.0


def gen(rng, type):
    def rnd_in(m): return (rng.rnd(PA_X + m, PA_X + PA_W - m), rng.rnd(PA_Y + m, PA_Y + PA_H - m))
    p = Puzzle(type)
    for _ in range(5000):
        p = Puzzle(type)
        if type == PARA:
            p.b = rnd_in(60)
            a1 = rng.rnd(0, 2 * math.pi)
            a2 = a1 + rng.sign() * rad(rng.rnd(50, 130))
            p.a = add(p.b, mul(direction(a1), rng.rnd(180, 320)))
            p.c = add(p.b, mul(direction(a2), rng.rnd(180, 320)))
            p.ans = sub(add(p.a, p.c), p.b)
            p.m = add(p.ans, mul(direction(rng.rnd(0, 2 * math.pi)), rng.rnd(70, 130)))
            if not (inside(p.a, 40) and inside(p.c, 40) and inside(p.ans, 40) and inside(p.m, 30)): continue
        elif type == MID:
            p.a = rnd_in(40)
            p.b = add(p.a, mul(direction(rng.rnd(0, 2 * math.pi)), rng.rnd(320, 620)))
            if not inside(p.b, 40): continue
            p.ans = mul(add(p.a, p.b), 0.5)
            p.t = rng.rnd(0.2, 0.38) if rng.rnd(0, 1) < 0.5 else rng.rnd(0.62, 0.8)
            p.m = add(p.a, mul(sub(p.b, p.a), p.t))
        elif type == BISECT:
            p.v = rnd_in(60)
            a1, spread, s = rng.rnd(0, 2 * math.pi), rad(rng.rnd(40, 150)), rng.sign()
            p.a = add(p.v, mul(direction(a1), rng.rnd(250, 380)))
            p.b = add(p.v, mul(direction(a1 + s * spread), rng.rnd(250, 380)))
            bis = a1 + s * spread / 2
            p.ans = add(p.v, mul(direction(bis), 300))
            p.m = add(p.v, mul(direction(bis + rng.sign() * rad(rng.rnd(8, 20))), rng.rnd(230, 320)))
            if not (inside(p.a, 40) and inside(p.b, 40) and inside(p.ans, 40) and inside(p.m, 40)): continue
        elif type == TRI:
            p.a, p.b, p.c = rnd_in(40), rnd_in(40), rnd_in(40)
            if dist(p.a, p.b) < 240 or dist(p.b, p.c) < 240 or dist(p.c, p.a) < 240: continue
            if min(math.degrees(angle_at(p.a, p.b, p.c)), math.degrees(angle_at(p.b, p.c, p.a)),
                   math.degrees(angle_at(p.c, p.a, p.b))) < 28: continue
            la, lb, lc = dist(p.b, p.c), dist(p.c, p.a), dist(p.a, p.b)
            per = la + lb + lc
            p.ans = mul(add(add(mul(p.a, la), mul(p.b, lb)), mul(p.c, lc)), 1 / per)
            area = abs((p.b[0] - p.a[0]) * (p.c[1] - p.a[1]) - (p.c[0] - p.a[0]) * (p.b[1] - p.a[1])) / 2
            p.r = 2 * area / per
            p.m = add(p.ans, mul(direction(rng.rnd(0, 2 * math.pi)), rng.rnd(50, 100)))
            if not inside(p.m, 30): continue
        elif type == CIRCLE:
            rmax = min(300.0, min(PA_W, PA_H) / 2.0 - 36.0)
            p.r = rng.rnd(min(110.0, rmax - 20.0), rmax)
            p.ans = rnd_in(p.r + 30)
            p.m = add(p.ans, mul(direction(rng.rnd(0, 2 * math.pi)), p.r * rng.rnd(0.3, 0.6)))
        elif type == RIGHT_:
            p.v = rnd_in(60)
            a1 = rng.rnd(0, 2 * math.pi)
            perp = a1 + rng.sign() * math.pi / 2
            p.a = add(p.v, mul(direction(a1), rng.rnd(240, 360)))
            p.ans = add(p.v, mul(direction(perp), 300))
            p.m = add(p.v, mul(direction(perp + rng.sign() * rad(rng.rnd(10, 25))), rng.rnd(240, 320)))
            if not (inside(p.a, 40) and inside(p.ans, 40) and inside(p.m, 40)): continue
        else:   # CONV
            p.ans = rnd_in(80)
            base = rng.rnd(0, 2 * math.pi)
            angs = [base, base + rad(rng.rnd(100, 140)), base + rad(rng.rnd(220, 260))]
            ok = True
            for ang in angs:
                d1 = rng.rnd(110, 200)
                d2 = d1 + rng.rnd(150, 260)
                seg = (add(p.ans, mul(direction(ang), d1)), add(p.ans, mul(direction(ang), d2)))
                p.l.append(seg)
                if not (inside(seg[0], 30) and inside(seg[1], 30)): ok = False; break
            if not ok: continue
            p.m = add(p.ans, mul(direction(rng.rnd(0, 2 * math.pi)), rng.rnd(60, 110)))
            if not inside(p.m, 30): continue
        break
    return p


def is_angle(type): return type in (BISECT, RIGHT_)


def puzzle_error(pz):   # design px, or for the angle puzzles degrees x 2
    if is_angle(pz.type): return 2 * math.degrees(angle_at(pz.v, pz.m, pz.ans))
    return dist(pz.m, pz.ans)


# ---- drawing ----------------------------------------------------------------------------------------------------------
def dline(d, a, b, g): d.line(a[0], a[1], b[0], b[1], LINE_T, g)
def ddash(d, a, b, g): d.dashed_line(a[0], a[1], b[0], b[1], LINE_T, 9, g)


def draw_static(d, pz):
    if pz.type == PARA: dline(d, pz.b, pz.a, BLACK); dline(d, pz.b, pz.c, BLACK)
    elif pz.type == MID:
        dline(d, pz.a, pz.b, BLACK)
        n = mul((-(pz.b[1] - pz.a[1]), pz.b[0] - pz.a[0]), 14 / dist(pz.a, pz.b))
        dline(d, add(pz.a, n), sub(pz.a, n), BLACK)
        dline(d, add(pz.b, n), sub(pz.b, n), BLACK)
    elif pz.type == BISECT: dline(d, pz.v, pz.a, BLACK); dline(d, pz.v, pz.b, BLACK)
    elif pz.type == TRI: dline(d, pz.a, pz.b, BLACK); dline(d, pz.b, pz.c, BLACK); dline(d, pz.c, pz.a, BLACK)
    elif pz.type == CIRCLE: d.ring(pz.ans[0], pz.ans[1], pz.r, LINE_T, BLACK)
    elif pz.type == RIGHT_: dline(d, pz.v, pz.a, BLACK)
    else:
        for a, b in pz.l: dline(d, a, b, BLACK)


def draw_dynamic(d, pz):   # the moving parts: lines that end at the square, and the square
    m = pz.m
    if pz.type == PARA: dline(d, pz.a, m, BLACK); dline(d, pz.c, m, BLACK)
    if is_angle(pz.type): dline(d, pz.v, m, BLACK)
    s, t = SQ / 2, 3
    d.fill_rect(m[0] - s, m[1] - s, SQ, t, BLACK)
    d.fill_rect(m[0] - s, m[1] + s - t, SQ, t, BLACK)
    d.fill_rect(m[0] - s, m[1] - s, t, SQ, BLACK)
    d.fill_rect(m[0] + s - t, m[1] - s, t, SQ, BLACK)
    d.disc(m[0], m[1], 3.2, BLACK)


def draw_answer(d, pz):
    a = pz.ans
    if pz.type == PARA: ddash(d, pz.a, a, GRAY); ddash(d, pz.c, a, GRAY)
    elif pz.type == MID:
        n = mul((-(pz.b[1] - pz.a[1]), pz.b[0] - pz.a[0]), 30 / dist(pz.a, pz.b))
        dline(d, add(a, n), sub(a, n), GRAY)
    elif is_angle(pz.type): ddash(d, pz.v, add(pz.v, mul(sub(a, pz.v), dist(pz.v, pz.m) / 300 + 0.15)), GRAY)
    elif pz.type == TRI: d.ring(a[0], a[1], pz.r, 2, GRAY)
    elif pz.type == CIRCLE:
        dline(d, (a[0] - 24, a[1]), (a[0] + 24, a[1]), GRAY)
        dline(d, (a[0], a[1] - 24), (a[0], a[1] + 24), GRAY)
    else:
        for seg in pz.l: ddash(d, seg[0], a, GRAY)
    if not is_angle(pz.type): d.disc(a[0], a[1], 8, GRAY)


# ---- the game ---------------------------------------------------------------------------------------------------------
S_INTRO, S_PLAY, S_SHOWN, S_RESULTS = range(4)


class Stats:   # drags: frames and rossini's times per layer (ms)
    def __init__(self): self.frames, self.ink, self.draw, self.lag, self.first, self.last = 0, 0.0, 0.0, 0.0, 0.0, 0.0

    def add(self, ink, draw, lag, t):
        if not self.frames: self.first = t
        self.frames += 1
        self.ink += ink; self.draw += draw; self.lag += lag; self.last = t

    def fps(self): return (self.frames - 1) / (self.last - self.first) if self.frames > 1 and self.last > self.first else 0


# Steering (the user, 2026-11-15: "a lift of the finger doesn't cause the player to move … the slower we move the
# finger the slower we should move, faster means faster"). The square moves by each step of the finger times a gain
# from the finger's speed over the last SPEED_CS: a slow finger moves it a fraction of the way, a fast one further.
# On lift, whatever moved in the last LIFT_CS is undone: a finger rolls or slides as it comes off the glass.
LIFT_CS, SPEED_CS, HIST = 15, 6, 64
GAIN_SP, GAIN_G = [0, 40, 150, 400, 900], [0.15, 0.3, 0.6, 1.0, 1.8]


def gain(v):   # design units per second → how far the square goes per unit the finger goes
    if v >= GAIN_SP[4]: return GAIN_G[4]
    i = 0
    while v > GAIN_SP[i + 1]: i += 1
    return GAIN_G[i] + (GAIN_G[i + 1] - GAIN_G[i]) * (v - GAIN_SP[i]) / (GAIN_SP[i + 1] - GAIN_SP[i])


class Game(Screen):
    name, moves = "eyeball", True

    def enter(self):
        self.rng = Rng(int(time.time()) ^ (int(time.monotonic() * 1000) << 8))
        self.state, self.turn = S_INTRO, 0
        self.errs = [[0.0] * ROUNDS for _ in range(NPUZ)]
        self.t_start = self.game_secs = 0.0
        self.new_best = False
        self.pz = None
        self.drag, self.sess = Stats(), Stats()
        self.touching = self.dragging = False
        self.hist = []   # (cs, finger, square, t)
        log("start")

    # files
    def best_path(self): return os.path.join(self.app.data, "best")

    def best(self):
        try:
            with open(self.best_path()) as f: return float(f.read().split()[0])
        except (OSError, ValueError, IndexError):
            return -1

    def save_best(self, score):
        b = self.best()
        if b >= 0 and score >= b: return False
        try:
            with open(self.best_path() + ".tmp", "w") as f: f.write("%.2f %.0f %d\n" % (score, self.game_secs, int(time.time())))
            os.replace(self.best_path() + ".tmp", self.best_path())
        except OSError as e:
            log("can't save the best:", e)
        return True

    def avg_all(self): return sum(sum(r) for r in self.errs) / (NPUZ * ROUNDS)

    # drawing
    def main_label(self):
        if self.state == S_INTRO: return "Start"
        if self.state == S_PLAY: return "Done"
        if self.state == S_SHOWN: return "Results" if self.turn == NPUZ * ROUNDS - 1 else "Next"
        return "Play again"

    def hud_text(self):
        g = self.drag
        if not g.frames: return "Drag anywhere on the screen to move the square."
        return "%d frames · %.1f fps · ink %.0f ms · draw %.0f ms · lag %.0f ms" % (
            g.frames, g.fps(), g.ink / g.frames, g.draw / g.frames, g.lag / g.frames)

    def draw_instructions(self, d, line2=None):
        d.fill_rect(0, HEADER_H, DW, PA_Y - HEADER_H, WHITE)
        d.text(SEMI, 12, PA_X, HEADER_H + 12, BLACK, "%s · round %d of %d" % (PUZ_NAME[self.turn % NPUZ], self.turn // NPUZ + 1, ROUNDS))
        if line2: d.text_wrap(SEMI, 12, PA_X, HEADER_H + 54, PA_W, 1, 0, LEFT, BLACK, line2)
        else: d.text_wrap(SANS, 9, PA_X, HEADER_H + 56, PA_W, 2, 30, LEFT, DARK, PUZ_HELP[self.turn % NPUZ])

    def draw_intro(self, d):
        y = HEADER_H + (20 if LAND else 40)
        y = d.text_wrap(BOLD, 18 if LAND else 20, 40, y, DW - 80, 0, 0, LEFT, BLACK, "How good is your eye?") + (10 if LAND else 18)
        y = d.text_wrap(SANS, 10 if LAND else 10.5, 40, y, DW - 80, 0, 0, LEFT, BLACK,
                        "Seven geometry puzzles, three rounds each. Drag anywhere on the screen to move the square: it "
                        "follows your finger's movement, so your finger never covers it. Tap Done when it looks right. "
                        "The exact answer appears in grey.") + (8 if LAND else 14)
        y = d.text_wrap(SANS, 10 if LAND else 10.5, 40, y, DW - 80, 0, 0, LEFT, BLACK,
                        "Score: the average error, in pixels (angles: degrees x 2). Lower is better.") + (14 if LAND else 22)
        if LAND:
            col_w = (DW - 80) / 2
            for i in range(NPUZ):
                cx = 40 + (i % 2) * col_w
                ry = y + (i // 2) * 40
                d.disc(cx + 18, ry + 18, 14, BLACK)
                d.text_box(SEMI, 8, cx + 3, ry + 3, 30, 30, CENTRE, WHITE, str(i + 1))
                d.text_box(SEMI, 10, cx + 44, ry, col_w - 52, 36, LEFT, BLACK, PUZ_NAME[i])
            y += ((NPUZ + 1) // 2) * 40
        else:
            for i in range(NPUZ):
                d.disc(58, y + 20, 15, BLACK)
                d.text_box(SEMI, 8, 43, y + 5, 30, 30, CENTRE, WHITE, str(i + 1))
                d.text_box(SEMI, 10.5, 88, y, DW - 130, 40, LEFT, BLACK, PUZ_NAME[i])
                y += 44
        b = self.best()
        if b >= 0: d.text_box(SEMI, 10 if LAND else 10.5, 40, y + (4 if LAND else 8), DW - 80, 34 if LAND else 40, LEFT, BLACK, "Best on this slate: %.1f" % b)
        if not LAND:
            d.footer_note("Python: it redraws only what moved, in A2, the fastest e-ink waveform. After woodgears.ca/eyeball.")
        d.button(HOT_MAIN, PA_X, BTN_Y if LAND else BTN_Y - 30, PA_W, BTN_H if LAND else BTN_H - 10, self.main_label(), 1)

    def draw_results(self, d):
        y = HEADER_H + (14 if LAND else 26)
        y = d.text_wrap(SEMI, 11.5 if LAND else 12, PA_X, y, PA_W, 0, 0, LEFT, BLACK, "Your error by puzzle") + (4 if LAND else 8)
        cx = [PA_X + PA_W - 420, PA_X + PA_W - 300, PA_X + PA_W - 180, PA_X + PA_W - 56] if LAND else [330, 430, 530, 640]
        rh = 32 if LAND else 40
        for k, h in enumerate(["1", "2", "3", "avg"]): d.text_box(SEMI, 9, cx[k] - 50, y, 100, rh - 4, CENTRE, DARK, h)
        y += rh
        for i in range(NPUZ):
            a = sum(self.errs[i]) / 3
            if i % 2 == 0: d.round_rect(PA_X - 8, y - 2, PA_W + 16, rh, 8, PALE)
            d.text_box(SANS, 9.5, PA_X, y, 280, rh - 4, LEFT, BLACK, PUZ_NAME[i])
            for r in range(3): d.text_box(MONO, 9, cx[r] - 50, y, 100, rh - 4, CENTRE, BLACK, "%.1f" % self.errs[i][r])
            d.text_box(MONO_BOLD, 9, cx[3] - 60, y, 120, rh - 4, CENTRE, BLACK, "%.1f%s" % (a, "°" if is_angle(i) else ""))
            y += rh
        y += 12 if LAND else 30
        y = d.text_wrap(BOLD, 16 if LAND else 18, PA_X, y, PA_W, 0, 0, LEFT, BLACK, "Average error %.1f" % self.avg_all()) + (2 if LAND else 4)
        gs = int(self.game_secs)
        y = d.text_wrap(SANS, 10 if LAND else 10.5, PA_X, y, PA_W, 0, 0, LEFT, BLACK, "Lower is better. Time %d:%02d.%s" % (
            gs // 60, gs % 60, " New best!" if self.new_best else "")) + 2
        b = self.best()
        if not self.new_best and b >= 0:
            y = d.text_wrap(SANS, 10 if LAND else 10.5, PA_X, y, PA_W, 0, 0, LEFT, BLACK, "Best: %.1f" % b) + 2
        g = self.sess
        if g.frames:
            d.text_wrap(SANS, 8, PA_X, y + (6 if LAND else 20), PA_W, 0, 0, LEFT, DARK, "Dragging: %d frames · ink %.0f ms · draw %.0f ms · lag %.0f ms" % (
                g.frames, g.ink / g.frames, g.draw / g.frames, g.lag / g.frames))
        d.button(HOT_MAIN, PA_X, BTN_Y, PA_W, BTN_H, self.main_label(), 1)

    def draw(self, d):
        d.clear(WHITE)
        if self.state in (S_PLAY, S_SHOWN): t = "Eyeball  %d / %d" % (self.turn + 1, NPUZ * ROUNDS)
        else: t = "Eyeball · results" if self.state == S_RESULTS else "Eyeball"
        d.header(t)
        if self.state == S_INTRO: return self.draw_intro(d)
        if self.state == S_RESULTS: return self.draw_results(d)
        self.draw_instructions(d)
        draw_static(d, self.pz)
        d.fill_rect(PA_X, HUD_Y - 4, PA_W, BTN_Y - HUD_Y, WHITE)
        d.text_box(SANS, 7.5, PA_X, HUD_Y - 4, PA_W, BTN_Y - HUD_Y, CENTRE, DARK, self.hud_text())
        d.button(HOT_MAIN, PA_X, BTN_Y, PA_W, BTN_H, self.main_label(), 1)
        if self.state == S_SHOWN:   # (no drag now: the square is no layer)
            draw_answer(d, self.pz)
            draw_dynamic(d, self.pz)
            e = self.errs[self.turn % NPUZ][self.turn // NPUZ]
            self.draw_instructions(d, "Off by %.1f° (x 2 = %.1f)" % (e / 2, e) if is_angle(self.pz.type) else "Off by %.1f px" % e)
            d.button(HOT_MAIN, PA_X, BTN_Y, PA_W, BTN_H, self.main_label(), 1)
        else:
            with d.layer(): draw_dynamic(d, self.pz)

    # actions
    def start_turn(self):
        self.pz = gen(self.rng, self.turn % NPUZ)
        self.drag = Stats()
        self.state = S_PLAY
        self.app.redraw(RD_FLASH)
        log("turn %d: %s" % (self.turn + 1, PUZ_NAME[self.turn % NPUZ]))

    def reveal(self):
        e = puzzle_error(self.pz)
        self.errs[self.turn % NPUZ][self.turn // NPUZ] = e
        self.state = S_SHOWN
        self.app.redraw(RD_QUIET)   # (drawn, then refreshed under the header only, as the C one did)
        self.app.update(0, HEADER_H, DW, DH - HEADER_H, "GC16", False)
        log("turn %d: %s error %.2f%s" % (self.turn + 1, PUZ_NAME[self.pz.type], e, " (deg x2)" if is_angle(self.pz.type) else " px"))
        if self.turn == NPUZ * ROUNDS - 1: self.game_secs = time.monotonic() - self.t_start

    def main_button(self):
        if self.state in (S_INTRO, S_RESULTS):
            self.turn = 0
            self.errs = [[0.0] * ROUNDS for _ in range(NPUZ)]
            self.sess = Stats()
            self.t_start = time.monotonic()
            self.start_turn()
        elif self.state == S_PLAY: self.reveal()
        elif self.turn < NPUZ * ROUNDS - 1:
            self.turn += 1
            self.start_turn()
        else:
            self.state = S_RESULTS
            self.new_best = self.save_best(self.avg_all())
            log("game over: average %.2f, %.0f s%s" % (self.avg_all(), self.game_secs, " (new best)" if self.new_best else ""))
            self.app.redraw(RD_FLASH)

    def finger_speed(self, cs, f):
        for i in range(len(self.hist) - 1, -1, -1):
            dt = cs - self.hist[i][0]
            if dt >= SPEED_CS or i == 0: return length(sub(f, self.hist[i][1])) * 100.0 / dt if dt > 0 else -1
        return -1

    def hist_add(self, cs, f):
        if len(self.hist) == HIST: self.hist.pop(0)
        self.hist.append((cs, f, self.pz.m, self.pz.t))

    def show_square(self, cs):
        self.app.layer(lambda d: draw_dynamic(d, self.pz), cs)

    def event(self, e):
        pz = self.pz
        if e.type == "layer":   # (rossini drew a drag frame: its times)
            v = e.data
            for g in (self.drag, self.sess): g.add(v.get("ink", 0), v.get("draw", 0), v.get("lag", 0), time.monotonic())
            return
        if e.type == "key": self.main_button(); return
        if e.type == "down":
            self.touching = True
            self.dragging = self.state == S_PLAY and HEADER_H < e.y < BTN_Y - 10
            if self.dragging:
                self.flast, self.hist, self.g_last = (e.x, e.y), [], gain(0)
                self.hist_add(e.cs, self.flast)
                self.drag, self.moved = Stats(), False
            return
        if e.type == "move":
            if not (self.touching and self.dragging): return
            f = (e.x, e.y)
            v = self.finger_speed(e.cs, f)
            if v >= 0: self.g_last = gain(v)   # (no time passed since the press: the last gain, slow at first)
            dv = mul(sub(f, self.flast), self.g_last)
            self.flast = f
            if pz.type == MID:
                ab = sub(pz.b, pz.a)
                l2 = ab[0] * ab[0] + ab[1] * ab[1]
                pz.t = min(1.0, max(0.0, pz.t + (dv[0] * ab[0] + dv[1] * ab[1]) / l2))
                pz.m = add(pz.a, mul(ab, pz.t))
            else:
                pz.m = clamp_pa(add(pz.m, dv), SQ / 2 + 2)
            self.hist_add(e.cs, f)
            self.moved = True
            self.show_square(e.cs)
            return
        if e.type == "up":
            if not self.touching: return
            self.touching = False
            if self.dragging:
                for i in range(len(self.hist) - 1, -1, -1):   # back to where the square was LIFT_CS before the lift
                    if e.cs - self.hist[i][0] >= LIFT_CS or i == 0:
                        if self.hist[i][2] != pz.m: pz.m, pz.t = self.hist[i][2], self.hist[i][3]
                        break
                self.dragging = False
                if not self.moved: return
                log("drag:", self.hud_text())
                # every lift after a drag: the HUD's numbers, then one flashing GC16 under the header, to clear the A2
                # frames' ghosts (the user, 2026-11-15: "every time we lift a finger it should hard refresh the screen")
                self.app.redraw(RD_QUIET)
                self.app.update(0, HEADER_H, DW, DH - HEADER_H, "GC16", True)
            return
        if e.type == "tap":
            if e.hot == HOT_BACK: self.app.pop()
            elif e.hot == HOT_MAIN: self.main_button()

    def leave(self): log("exit")


app = slate.App("eyeball", Game)
