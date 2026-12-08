"""
scene.py — manim-style scenes on the slate (2026-12-07; from lab/scene's spike, docs/proposal-tutor.md; the Math app).

A model writes a scene as it would for ManimCE (`self.play(Write(eq))`, `Axes`, `MathTex`, `Transform`…). It is read
with `ast` and run over a whitelist: no exec, no import, no attribute outside this library, a step budget. Mobjects are
cubic Bézier paths (manim's own model) in pure Python; MathTex comes from texd (MathJax 4 in QuickJS: TeX → SVG
paths). play() samples each animation at FPS frames a second: a frame is a list of shapes (filled polygons, polylines)
in scene units, drawn by slate's d.polygon / d.line.

    sc = Scene(); sc.run(source)       # sc.frames: [Frame], sc.errors: ["line 4: …"]
    draw_frame(d, sc.frames[i], (x, y, w, h))

Inspired by 3b1b/manim (MIT) and ManimCE (MIT); no code copied.
"""
import ast
import hashlib
import json
import marshal
import math
import os
import re
import subprocess
import sys
import time
import xml.etree.ElementTree as ET
import zlib

FPS = 5                     # frames a second of a play(): A2 frames are ≥0.17 s apart on the Basic
FRAME_W = 8.0               # the scene is 8 units wide (manim: 14.2 across a 16:9 frame; ours stands portrait)
INK, DARK, GREY, LIGHT, PAPER = 0x00, 0x44, 0x88, 0xC4, 0xFF
STEP_BUDGET = 400_000

# ---------------------------------------------------------------- vectors

class Vec(tuple):
    """A point or direction (x, y, z), as manim's numpy arrays: + - * / with numbers and other Vecs."""
    def __new__(cls, x=0.0, y=0.0, z=0.0): return tuple.__new__(cls, (float(x), float(y), float(z)))
    def __add__(s, o): o = vec(o); return Vec(s[0] + o[0], s[1] + o[1], s[2] + o[2])
    __radd__ = __add__
    def __sub__(s, o): o = vec(o); return Vec(s[0] - o[0], s[1] - o[1], s[2] - o[2])
    def __rsub__(s, o): return vec(o) - s
    def __mul__(s, k):
        if isinstance(k, tuple): k = vec(k); return Vec(s[0] * k[0], s[1] * k[1], s[2] * k[2])
        return Vec(s[0] * k, s[1] * k, s[2] * k)
    __rmul__ = __mul__
    def __truediv__(s, k): return Vec(s[0] / k, s[1] / k, s[2] / k)
    def __neg__(s): return Vec(-s[0], -s[1], -s[2])
    def __repr__(s): return "[%g, %g]" % (s[0], s[1])


def vec(p):
    if isinstance(p, Vec): return p
    if isinstance(p, Mob): return p.get_center()
    if isinstance(p, (int, float)): return Vec(p, p, p)
    p = list(p) + [0, 0, 0]
    return Vec(p[0], p[1], p[2])


ORIGIN, UP, DOWN, LEFT, RIGHT = Vec(), Vec(0, 1), Vec(0, -1), Vec(-1, 0), Vec(1, 0)
UL, UR, DL, DR, OUT, IN = UP + LEFT, UP + RIGHT, DOWN + LEFT, DOWN + RIGHT, Vec(0, 0, 1), Vec(0, 0, -1)

# ---------------------------------------------------------------- Bézier paths
# A subpath: a list of cubic segments ((x0, y0), (x1, y1), (x2, y2), (x3, y3)); a Mob's paths: a list of subpaths.

def _lerp(a, b, t): return a + (b - a) * t
def _lp(p, q, t): return (p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t)


def _line_seg(p, q): return (p, _lp(p, q, 1 / 3), _lp(p, q, 2 / 3), q)


def _split(seg, t):
    a, b, c, d = seg
    ab, bc, cd = _lp(a, b, t), _lp(b, c, t), _lp(c, d, t)
    abc, bcd = _lp(ab, bc, t), _lp(bc, cd, t)
    m = _lp(abc, bcd, t)
    return (a, ab, abc, m), (m, bcd, cd, d)


def _bez(seg, t):
    a, b, c, d = seg
    u = 1 - t
    return (u * u * u * a[0] + 3 * u * u * t * b[0] + 3 * u * t * t * c[0] + t * t * t * d[0],
            u * u * u * a[1] + 3 * u * u * t * b[1] + 3 * u * t * t * c[1] + t * t * t * d[1])


def _seg_len(seg):
    a, b, c, d = seg
    return (math.dist(a, b) + math.dist(b, c) + math.dist(c, d) + math.dist(a, d)) / 2


def _flatten(sub, tol):
    """A subpath as a polyline; TOL: how many points a unit of length gets."""
    if not sub: return []
    pts = [sub[0][0]]
    for seg in sub:
        a, b, c, d = seg
        if b == _lp(a, d, 1 / 3) and c == _lp(a, d, 2 / 3): pts.append(d); continue   # (a straight segment)
        n = max(1, min(24, int(round(_seg_len(seg) * tol))))   # (a glyph's short curves: a chord or two)
        pts.extend(_bez(seg, i / n) for i in range(1, n + 1))
    return pts


def _partial(paths, a, b):
    """manim's pointwise_become_partial: the part of PATHS from proportion A to B of their segments."""
    segs = [(i, s) for i, sub in enumerate(paths) for s in sub]
    n = len(segs)
    if n == 0 or b <= a: return []
    out, cur, cur_i = [], [], None
    lo, hi = a * n, b * n
    for k, (i, s) in enumerate(segs):
        if k + 1 <= lo or k >= hi: continue
        t0, t1 = max(0.0, lo - k), min(1.0, hi - k)
        if t1 < 1: s = _split(s, t1)[0]; t0 = t0 / t1 if t1 else 0
        if t0 > 0: s = _split(s, t0)[1]
        if i != cur_i:
            if cur: out.append(cur)
            cur, cur_i = [], i
        cur.append(s)
    if cur: out.append(cur)
    return out


def _map_paths(paths, f):
    return [[tuple(f(p) for p in seg) for seg in sub] for sub in paths]


def _align_sub(a, b):
    """Two subpaths given the same number of segments (the shorter's longest segments split in two)."""
    a, b = list(a), list(b)
    for x, y in ((a, b), (b, a)):
        while len(x) < len(y):
            i = max(range(len(x)), key=lambda k: _seg_len(x[k]))
            p, q = _split(x[i], 0.5)
            x[i:i + 1] = [p, q]
    return a, b


def _null_sub(p, n=1): return [(p, p, p, p)] * n


def _align_paths(pa, pb, ca, cb):
    """Two path lists made point-for-point alike: as many subpaths (a missing one grows from the other's centre) and
    as many segments in each."""
    pa, pb = list(pa), list(pb)
    while len(pa) < len(pb): pa.append(_null_sub(pa[-1][-1][3] if pa else ca))
    while len(pb) < len(pa): pb.append(_null_sub(pb[-1][-1][3] if pb else cb))
    out_a, out_b = [], []
    for x, y in zip(pa, pb):
        x, y = _align_sub(x, y)
        out_a.append(x); out_b.append(y)
    return out_a, out_b


def _paths_centre(paths):
    xs = [p[0] for sub in paths for seg in sub for p in seg]
    ys = [p[1] for sub in paths for seg in sub for p in seg]
    return ((min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2) if xs else (0.0, 0.0)


def _lerp_paths(pa, pb, t):
    return [[tuple(_lp(p, q, t) for p, q in zip(sa, sb)) for sa, sb in zip(xa, xb)] for xa, xb in zip(pa, pb)]


def _arc_paths(r, a0, da, cx=0.0, cy=0.0, closed=False):
    n = max(1, int(math.ceil(abs(da) / (math.pi / 2))))
    step = da / n
    k = 4 / 3 * math.tan(step / 4)
    sub = []
    for i in range(n):
        t0, t1 = a0 + i * step, a0 + (i + 1) * step
        p0 = (cx + r * math.cos(t0), cy + r * math.sin(t0))
        p3 = (cx + r * math.cos(t1), cy + r * math.sin(t1))
        p1 = (p0[0] - k * r * math.sin(t0), p0[1] + k * r * math.cos(t0))
        p2 = (p3[0] + k * r * math.sin(t1), p3[1] - k * r * math.cos(t1))
        sub.append((p0, p1, p2, p3))
    return [sub]


def _poly_paths(pts, closed=True):
    pts = [(p[0], p[1]) for p in pts]
    if closed and pts[0] != pts[-1]: pts = pts + [pts[0]]
    return [[_line_seg(pts[i], pts[i + 1]) for i in range(len(pts) - 1)]]


def _smooth_paths(pts):
    """A smooth curve through PTS (Catmull-Rom as cubic Béziers): a plot."""
    pts = [(p[0], p[1]) for p in pts]
    if len(pts) < 2: return []
    sub = []
    for i in range(len(pts) - 1):
        p0, p1, p2, p3 = pts[max(0, i - 1)], pts[i], pts[i + 1], pts[min(len(pts) - 1, i + 2)]
        c1 = (p1[0] + (p2[0] - p0[0]) / 6, p1[1] + (p2[1] - p0[1]) / 6)
        c2 = (p2[0] - (p3[0] - p1[0]) / 6, p2[1] - (p3[1] - p1[1]) / 6)
        sub.append((p1, c1, c2, p2))
    return [sub]

# ---------------------------------------------------------------- colours → greys

COLORS = {"WHITE": INK, "BLACK": INK, "BLUE": INK, "BLUE_E": INK, "BLUE_D": INK, "BLUE_C": INK, "TEAL": INK,
          "YELLOW": DARK, "GOLD": DARK, "RED": DARK, "RED_C": DARK, "MAROON": DARK, "ORANGE": DARK, "PINK": DARK,
          "PURPLE": DARK, "GREEN": DARK, "GREEN_C": DARK,
          "GREY": GREY, "GRAY": GREY, "GREY_B": GREY, "GRAY_B": GREY, "LIGHT_GREY": LIGHT, "LIGHT_GRAY": LIGHT,
          "GREY_A": LIGHT, "GRAY_A": LIGHT, "DARK_GREY": DARK, "DARK_GRAY": DARK, "DARK_BLUE": INK, "LIGHT_PINK": LIGHT,
          "PURE_RED": DARK, "PURE_GREEN": DARK, "PURE_BLUE": INK,
          "PAPER": PAPER, "BACKGROUND": PAPER}   # (manim's WHITE is ink: its paper is black; the slate's paper is PAPER)


def grey_of(c, default=INK):
    if c is None: return default
    if isinstance(c, (int, float)): return max(0, min(255, int(c)))
    if isinstance(c, str):
        k = c.upper().lstrip("#")
        if k in COLORS: return COLORS[k]
        if re.fullmatch(r"[0-9A-F]{6}", k):
            r, g, b = int(k[:2], 16), int(k[2:4], 16), int(k[4:], 16)
            return min(DARK, int(0.299 * r + 0.587 * g + 0.114 * b) // 3)   # (any colour: dark ink, never invisible)
    return default


class Color(str):
    pass

# ---------------------------------------------------------------- mobjects

class Mob:
    """A mobject: its own paths, its children (subs), a style. Points are scene units, y up, origin at the centre."""

    def __init__(self, color=None, stroke_width=None, fill_color=None, fill_opacity=None, stroke_color=None,
                 stroke_opacity=None, **_ignored):
        self.paths = []
        self.subs = []
        self.stroke_g = grey_of(stroke_color if stroke_color is not None else color)
        self.stroke_w = 3.0 if stroke_width is None else float(stroke_width)
        self.stroke_o = 1.0 if stroke_opacity is None else float(stroke_opacity)
        self.fill_g = grey_of(fill_color if fill_color is not None else color)
        self.fill_o = 0.0 if fill_opacity is None else float(fill_opacity)
        self.name = ""

    # -- family
    def family(self):
        out = [self]
        for s in self.subs: out.extend(s.family())
        return out

    def leaves(self): return [m for m in self.family() if m.paths]

    def add(self, *ms):
        for m in ms:
            if isinstance(m, Mob) and m not in self.subs: self.subs.append(m)
        return self

    def remove(self, *ms):
        self.subs = [s for s in self.subs if s not in ms]
        return self

    def __getitem__(self, i):
        if isinstance(i, slice): return VGroup(*self.subs[i])
        return self.subs[i]

    def __len__(self): return len(self.subs)
    def __iter__(self): return iter(self.subs)

    def copy(self):
        m = object.__new__(type(self))
        m.__dict__.update(self.__dict__)
        m.paths = [list(sub) for sub in self.paths]
        m.subs = [s.copy() for s in self.subs]
        return m

    # -- geometry
    def _points(self):
        for m in self.family():
            for sub in m.paths:
                for seg in sub:
                    yield from seg

    def bbox(self):
        xs, ys = [], []
        for p in self._points(): xs.append(p[0]); ys.append(p[1])
        if not xs: return (0.0, 0.0, 0.0, 0.0)
        return (min(xs), min(ys), max(xs), max(ys))

    def get_center(self):
        x0, y0, x1, y1 = self.bbox()
        return Vec((x0 + x1) / 2, (y0 + y1) / 2)

    def get_critical_point(self, d):
        x0, y0, x1, y1 = self.bbox()
        d = vec(d)
        return Vec(_lerp(x0, x1, (d[0] + 1) / 2), _lerp(y0, y1, (d[1] + 1) / 2))

    def get_top(self): return self.get_critical_point(UP)
    def get_bottom(self): return self.get_critical_point(DOWN)
    def get_left(self): return self.get_critical_point(LEFT)
    def get_right(self): return self.get_critical_point(RIGHT)
    def get_corner(self, d): return self.get_critical_point(d)
    def get_start(self): return Vec(*self.leaves()[0].paths[0][0][0]) if self.leaves() else self.get_center()
    def get_end(self): return Vec(*self.leaves()[-1].paths[-1][-1][3]) if self.leaves() else self.get_center()

    @property
    def width(self): x0, _, x1, _ = self.bbox(); return x1 - x0
    @property
    def height(self): _, y0, _, y1 = self.bbox(); return y1 - y0
    def get_width(self): return self.width
    def get_height(self): return self.height
    def get_x(self): return self.get_center()[0]
    def get_y(self): return self.get_center()[1]

    def apply(self, f):
        for m in self.family():
            m.paths = _map_paths(m.paths, f)
            m._moved(f)
        return self

    def _moved(self, f): pass   # (a mobject that keeps coordinates of its own follows here: Axes)

    def shift(self, *vs):
        v = Vec()
        for x in vs: v = v + vec(x)
        return self.apply(lambda p: (p[0] + v[0], p[1] + v[1]))

    def move_to(self, target, aligned_edge=ORIGIN, **_):
        t = vec(target) if not isinstance(target, Mob) else target.get_critical_point(aligned_edge)
        return self.shift(t - self.get_critical_point(aligned_edge))

    def set_x(self, x): return self.shift(Vec(x - self.get_x(), 0))
    def set_y(self, y): return self.shift(Vec(0, y - self.get_y()))

    def scale(self, k, about_point=None, about_edge=None, **_):
        c = vec(about_point) if about_point is not None else (
            self.get_critical_point(about_edge) if about_edge is not None else self.get_center())
        k = float(k)
        return self.apply(lambda p: (c[0] + (p[0] - c[0]) * k, c[1] + (p[1] - c[1]) * k))

    def stretch(self, k, dim):
        c = self.get_center()
        return self.apply(lambda p: (c[0] + (p[0] - c[0]) * k, p[1]) if dim == 0 else (p[0], c[1] + (p[1] - c[1]) * k))

    def scale_to_fit_width(self, w): return self.scale(w / self.width) if self.width else self
    def scale_to_fit_height(self, h): return self.scale(h / self.height) if self.height else self
    def set_width(self, w, **_): return self.scale_to_fit_width(w)
    def set_height(self, h, **_): return self.scale_to_fit_height(h)

    def rotate(self, angle, about_point=None, **_):
        c = vec(about_point) if about_point is not None else self.get_center()
        ca, sa = math.cos(angle), math.sin(angle)
        return self.apply(lambda p: (c[0] + (p[0] - c[0]) * ca - (p[1] - c[1]) * sa,
                                     c[1] + (p[0] - c[0]) * sa + (p[1] - c[1]) * ca))

    def flip(self, axis=UP, **_):
        c = self.get_center()
        return self.apply(lambda p: (2 * c[0] - p[0], p[1]) if vec(axis)[1] else (p[0], 2 * c[1] - p[1]))

    def next_to(self, other, direction=RIGHT, buff=0.25, aligned_edge=ORIGIN, **_):
        d = vec(direction)
        target = other.get_critical_point(d + vec(aligned_edge)) if isinstance(other, Mob) else vec(other)
        mine = self.get_critical_point(-d + vec(aligned_edge))
        return self.shift(target - mine + d * buff)

    def to_edge(self, edge=LEFT, buff=0.4, **_):
        e = vec(edge)
        hw, hh = FRAME_W / 2, Scene.frame_h / 2
        x0, y0, x1, y1 = self.bbox()
        dx = (-hw + buff - x0) if e[0] < 0 else (hw - buff - x1) if e[0] > 0 else 0
        dy = (-hh + buff - y0) if e[1] < 0 else (hh - buff - y1) if e[1] > 0 else 0
        return self.shift(Vec(dx, dy))

    def to_corner(self, corner=DL, buff=0.4, **_): return self.to_edge(corner, buff)

    def align_to(self, other, direction, **_):
        d = vec(direction)
        t = other.get_critical_point(d) if isinstance(other, Mob) else vec(other)
        m = self.get_critical_point(d)
        return self.shift(Vec(t[0] - m[0] if d[0] else 0, t[1] - m[1] if d[1] else 0))

    def arrange(self, direction=RIGHT, buff=0.25, center=True, aligned_edge=ORIGIN, **_):
        for a, b in zip(self.subs, self.subs[1:]): b.next_to(a, direction, buff, aligned_edge=aligned_edge)
        if center: self.move_to(ORIGIN)
        return self

    def arrange_in_grid(self, rows=None, cols=None, buff=0.25, **_):
        n = len(self.subs)
        cols = cols or (int(math.ceil(n / rows)) if rows else int(math.ceil(math.sqrt(n))))
        w = max((s.width for s in self.subs), default=0) + buff
        h = max((s.height for s in self.subs), default=0) + buff
        for i, s in enumerate(self.subs): s.move_to(Vec((i % cols) * w, -(i // cols) * h))
        return self.move_to(ORIGIN)

    # -- style
    def set_color(self, color=None, family=True, **_):
        g = grey_of(color)
        for m in (self.family() if family else [self]): m.stroke_g = g; m.fill_g = g
        return self

    def set_fill(self, color=None, opacity=None, family=True, **_):
        for m in (self.family() if family else [self]):
            if color is not None: m.fill_g = grey_of(color)
            if opacity is not None: m.fill_o = float(opacity)
        return self

    def set_stroke(self, color=None, width=None, opacity=None, family=True, **_):
        for m in (self.family() if family else [self]):
            if color is not None: m.stroke_g = grey_of(color)
            if width is not None: m.stroke_w = float(width)
            if opacity is not None: m.stroke_o = float(opacity)
        return self

    def set_opacity(self, o, **_):
        for m in self.family():
            m.stroke_o = float(o)
            if m.fill_o: m.fill_o = float(o)
        return self

    def set_z_index(self, *_a, **_k): return self
    def add_background_rectangle(self, *_a, **_k): return self

    # -- the builder of `.animate`
    @property
    def animate(self): return _Animate(self)

    def add_updater(self, f, call_updater=True):
        self.__dict__.setdefault("updaters", []).append(f)
        if call_updater: f(self)
        return self

    def clear_updaters(self): self.__dict__["updaters"] = []; return self

    def become(self, other):
        o = other.copy()
        self.paths, self.subs = o.paths, o.subs
        for k in ("stroke_g", "stroke_w", "stroke_o", "fill_g", "fill_o"): setattr(self, k, getattr(o, k))
        return self

    def __repr__(self): return "%s%s" % (type(self).__name__, " " + self.name if self.name else "")


class VMobject(Mob):
    pass


class VGroup(Mob):
    def __init__(self, *ms, **kw):
        super().__init__(**kw)
        for m in ms:
            if isinstance(m, (list, tuple)): self.add(*m)
            else: self.add(m)


Group = VGroup


class _Animate:
    """`m.animate.shift(UP).scale(2)`: the calls are kept; play() makes a Transform to a copy that has them done."""
    def __init__(self, m): self._m, self._calls = m, []

    def __getattr__(self, name):
        if name.startswith("_"): raise AttributeError(name)
        def call(*a, **k): self._calls.append((name, a, k)); return self
        return call

    def target(self):
        t = self._m.copy()
        for name, a, k in self._calls: getattr(t, name)(*a, **k)
        return t


class Dot(Mob):
    def __init__(self, point=ORIGIN, radius=0.08, color=None, **kw):
        super().__init__(color=color, fill_opacity=1, stroke_width=0, **kw)
        p = vec(point)
        self.paths = _arc_paths(radius, 0, 2 * math.pi, p[0], p[1])


class Circle(Mob):
    def __init__(self, radius=1.0, color=None, arc_center=ORIGIN, **kw):
        super().__init__(color=color, **kw)
        c = vec(arc_center)
        self.paths = _arc_paths(radius, 0, 2 * math.pi, c[0], c[1])

    def surround(self, m, buffer_factor=1.2, **_):
        r = math.hypot(m.width, m.height) / 2 * buffer_factor
        self.paths = _arc_paths(r, 0, 2 * math.pi, *m.get_center()[:2])
        return self

    def point_at_angle(self, a):
        x0, y0, x1, y1 = self.bbox()
        return Vec((x0 + x1) / 2 + (x1 - x0) / 2 * math.cos(a), (y0 + y1) / 2 + (y1 - y0) / 2 * math.sin(a))


class Ellipse(Mob):
    def __init__(self, width=2.0, height=1.0, **kw):
        super().__init__(**kw)
        self.paths = _arc_paths(1, 0, 2 * math.pi)
        self.apply(lambda p: (p[0] * width / 2, p[1] * height / 2))


class Arc(Mob):
    def __init__(self, radius=1.0, start_angle=0.0, angle=math.pi / 2, arc_center=ORIGIN, **kw):
        super().__init__(**kw)
        c = vec(arc_center)
        self.paths = _arc_paths(radius, start_angle, angle, c[0], c[1])


class Line(Mob):
    def __init__(self, start=LEFT, end=RIGHT, buff=0.0, **kw):
        super().__init__(**kw)
        a, b = vec(start), vec(end)
        if isinstance(start, Mob) or isinstance(end, Mob):
            a, b = vec(start), vec(end)
        L = math.dist(a[:2], b[:2])
        if buff and L > 2 * buff:
            u = (b - a) / L
            a, b = a + u * buff, b - u * buff
        self.paths = [[_line_seg(a[:2], b[:2])]]

    def get_length(self): return math.dist(self.get_start()[:2], self.get_end()[:2])

    def get_angle(self):
        a, b = self.get_start(), self.get_end()
        return math.atan2(b[1] - a[1], b[0] - a[0])


class DashedLine(Line):
    def __init__(self, start=LEFT, end=RIGHT, dash_length=0.12, **kw):
        super().__init__(start, end, **kw)
        a, b = self.paths[0][0][0], self.paths[0][0][3]
        L = math.dist(a, b)
        n = max(1, int(L / (2 * dash_length)))
        self.paths = [[_line_seg(_lp(a, b, i / n), _lp(a, b, (i + 0.5) / n))] for i in range(n)]


class Arrow(Line):
    def __init__(self, start=LEFT, end=RIGHT, buff=0.25, tip_length=0.22, **kw):
        super().__init__(start, end, buff=buff, **kw)
        a, b = self.paths[0][0][0], self.paths[0][0][3]
        ang = math.atan2(b[1] - a[1], b[0] - a[0])
        tl = min(tip_length, math.dist(a, b) * 0.5)
        base = (b[0] - tl * math.cos(ang), b[1] - tl * math.sin(ang))
        self.paths = [[_line_seg(a, base)]]
        tip = Mob(fill_opacity=1, stroke_width=0, color=kw.get("color"))
        w = tl * 0.55
        tip.paths = _poly_paths([b, (base[0] - w * math.sin(ang), base[1] + w * math.cos(ang)),
                                 (base[0] + w * math.sin(ang), base[1] - w * math.cos(ang))])
        self.add(tip)


class Vector(Arrow):
    def __init__(self, direction=RIGHT, **kw):
        kw.setdefault("buff", 0)
        super().__init__(ORIGIN, vec(direction), **kw)


class DoubleArrow(Arrow):
    def __init__(self, start=LEFT, end=RIGHT, **kw):
        super().__init__(start, end, **kw)
        back = Arrow(end, start, **kw)
        self.add(back.subs[0])


class Polygon(Mob):
    def __init__(self, *vertices, **kw):
        super().__init__(**kw)
        self.paths = _poly_paths([vec(v)[:2] for v in vertices])

    def get_vertices(self): return [Vec(*seg[0]) for seg in self.paths[0]]


class Triangle(Polygon):
    def __init__(self, **kw):
        super().__init__(*[Vec(math.cos(a), math.sin(a)) for a in (math.pi / 2, math.pi / 2 + 2.0944, math.pi / 2 + 4.1888)], **kw)


class Rectangle(Polygon):
    def __init__(self, width=4.0, height=2.0, **kw):
        w, h = width / 2, height / 2
        super().__init__(Vec(-w, -h), Vec(w, -h), Vec(w, h), Vec(-w, h), **kw)


class Square(Rectangle):
    def __init__(self, side_length=2.0, **kw): super().__init__(side_length, side_length, **kw)


class RoundedRectangle(Rectangle):
    pass


class SurroundingRectangle(Rectangle):
    def __init__(self, m, buff=0.12, **kw):
        x0, y0, x1, y1 = m.bbox()
        super().__init__(x1 - x0 + 2 * buff, y1 - y0 + 2 * buff, **kw)
        self.move_to(m.get_center())


class BackgroundRectangle(SurroundingRectangle):
    def __init__(self, m, buff=0.0, **kw):
        kw.setdefault("fill_opacity", 1); kw.setdefault("stroke_width", 0); kw.setdefault("color", PAPER)
        super().__init__(m, buff, **kw)


class Cross(VGroup):
    def __init__(self, m=None, **kw):
        super().__init__(**kw)
        x0, y0, x1, y1 = m.bbox() if m is not None else (-0.5, -0.5, 0.5, 0.5)
        self.add(Line(Vec(x0, y0), Vec(x1, y1), **kw), Line(Vec(x0, y1), Vec(x1, y0), **kw))


class Brace(Mob):
    """A curly brace along a side of M (DOWN, UP, LEFT, RIGHT)."""
    def __init__(self, m, direction=DOWN, buff=0.12, **kw):
        kw.setdefault("fill_opacity", 1); kw.setdefault("stroke_width", 0)
        super().__init__(**kw)
        d = vec(direction)
        horiz = abs(d[1]) >= abs(d[0])
        x0, y0, x1, y1 = m.bbox()
        L = (x1 - x0) if horiz else (y1 - y0)
        h, t = 0.18, 0.035   # depth, thickness
        # half a brace from the left end to the middle point (below the axis: y negative), then mirrored
        def half(s):
            return [((0, 0), (0, -h * 0.5), (s * 0.1, -h * 0.5), (s * 0.5 - 0.0, -h * 0.5)),
                    ((s * 0.5, -h * 0.5), (s * 0.9 - 0.0, -h * 0.5), (s, -h * 0.5), (s, -h))]
        top = half(L / 2) + [tuple((L - p[0], p[1]) for p in reversed(seg)) for seg in reversed(half(L / 2))]
        bot = [tuple((p[0], p[1] + t) for p in seg) for seg in top]
        outline = top + [_line_seg(top[-1][3], bot[-1][3])] + [tuple(reversed(seg)) for seg in reversed(bot)] + \
            [_line_seg(bot[0][0], top[0][0])]
        self.paths = [outline]
        if horiz:
            if d[1] > 0: self.apply(lambda p: (p[0], -p[1]))
            self.shift(Vec(x0, (y0 - buff) if d[1] < 0 else (y1 + buff)))
        else:
            self.apply(lambda p: (-p[1], p[0]) if d[0] > 0 else (p[1], p[0]))
            self.shift(Vec((x1 + buff) if d[0] > 0 else (x0 - buff), y0))
        self.direction = d

    def get_tex(self, *tex, buff=0.15, **kw): return MathTex(*tex, **kw).next_to(self, self.direction, buff)
    def get_text(self, *text, buff=0.15, **kw): return Tex(*text, **kw).next_to(self, self.direction, buff)


class ParametricFunction(Mob):
    def __init__(self, function, t_range=(0, 1), samples=64, **kw):
        super().__init__(**kw)
        t0, t1 = float(t_range[0]), float(t_range[1])
        pts = []
        for i in range(samples + 1):
            try:
                p = vec(function(t0 + (t1 - t0) * i / samples))
                if all(math.isfinite(c) for c in p): pts.append(p[:2])
            except (ArithmeticError, ValueError):
                pass
        self.paths = _smooth_paths(pts)

# ---------------------------------------------------------------- TeX (texd: MathJax 4 in QuickJS)

def texd_path():
    """Where rossini-texd is: SCENE_TEXD; `texd` in the app's own folder (the cwd: on the Kindle a core app's copy, put
    there by the deploy, as the app's jail sees no other bin/); beside this file; the Mac's host build
    (.build/rossini/rossini-texd beside the repo, tools/build-texd.sh). "" when none runs here."""
    here = os.path.dirname(os.path.realpath(__file__))
    for p in (os.environ.get("SCENE_TEXD", ""), os.path.join(os.getcwd(), "texd"), os.path.join(here, "texd"),
              os.path.join(here, "..", "..", ".build", "rossini", "rossini-texd"), os.path.join(here, "..", "..", ".build", "scene", "texd-mac")):
        if p and os.path.isfile(p) and os.access(p, os.X_OK): return p
    return ""


class _Texd:
    """TeX → SVG: from texcache.json beside this file (made on the Mac: what an app ships), else texd (SCENE_TEXD)."""
    proc = None
    cache = {}
    baked = None
    calls = 0
    ms = 0.0

    @classmethod
    def svg(cls, tex, display=True):
        key = ("D " if display else "I ") + tex.replace("\n", " ")
        if key in cls.cache: return cls.cache[key]
        if cls.baked is None:
            p = os.environ.get("SCENE_TEXCACHE") or os.path.join(os.path.dirname(os.path.abspath(__file__)), "texcache.json")
            try:
                with open(p) as f: cls.baked = json.load(f)
            except (OSError, ValueError): cls.baked = {}
        if key in cls.baked:
            cls.cache[key] = cls.baked[key]
            return cls.baked[key]
        if cls.proc is None:
            exe = texd_path()
            if not exe: raise ValueError("TeX: no texd here (rossini-texd: tools/build-texd.sh)")
            cls.proc = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                        text=True, bufsize=1)
        t0 = time.monotonic()
        cls.proc.stdin.write(key + "\n"); cls.proc.stdin.flush()
        head = cls.proc.stdout.readline().rstrip("\n")
        cls.calls += 1
        if head.startswith("OK "):
            out = cls.proc.stdout.readline().rstrip("\n")
            cls.ms += (time.monotonic() - t0) * 1000
            cls.cache[key] = out
            return out
        raise ValueError("TeX: " + head[4:].replace("Error: ", ""))


_NUM = re.compile(r"[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?")


def _svg_path(d):
    """An SVG path's d → subpaths of cubic segments (absolute coordinates, SVG's y down)."""
    toks = re.findall(r"[MmLlHhVvCcSsQqTtZz]|" + _NUM.pattern, d)
    subs, sub, i, cmd = [], [], 0, None
    cur = start = (0.0, 0.0)
    last_c = None

    def num():
        nonlocal i
        v = float(toks[i]); i += 1
        return v
    while i < len(toks):
        if toks[i].isalpha(): cmd = toks[i]; i += 1
        if cmd is None: break
        rel = cmd.islower()
        C = cmd.upper()
        ox, oy = cur if rel else (0.0, 0.0)
        if C == "Z":
            if cur != start: sub.append(_line_seg(cur, start))
            if sub: subs.append(sub)
            sub, cur = [], start
            cmd = None
            continue
        if C == "M":
            if sub: subs.append(sub); sub = []
            cur = start = (ox + num(), oy + num())
            cmd = "l" if rel else "L"
            continue
        if C == "L": p = (ox + num(), oy + num()); sub.append(_line_seg(cur, p)); cur = p; last_c = None
        elif C == "H": p = ((ox if rel else 0) + num(), cur[1]); sub.append(_line_seg(cur, p)); cur = p; last_c = None
        elif C == "V": p = (cur[0], (oy if rel else 0) + num()); sub.append(_line_seg(cur, p)); cur = p; last_c = None
        elif C == "C":
            c1 = (ox + num(), oy + num()); c2 = (ox + num(), oy + num()); p = (ox + num(), oy + num())
            sub.append((cur, c1, c2, p)); cur = p; last_c = c2
        elif C == "S":
            c1 = (2 * cur[0] - last_c[0], 2 * cur[1] - last_c[1]) if last_c else cur
            c2 = (ox + num(), oy + num()); p = (ox + num(), oy + num())
            sub.append((cur, c1, c2, p)); cur = p; last_c = c2
        elif C in "QT":
            q = (ox + num(), oy + num()) if C == "Q" else ((2 * cur[0] - last_c[0], 2 * cur[1] - last_c[1]) if last_c else cur)
            p = (ox + num(), oy + num())
            sub.append((cur, _lp(cur, q, 2 / 3), _lp(p, q, 2 / 3), p)); cur = p; last_c = q
        else:
            break
    if sub: subs.append(sub)
    return subs


def _matrix(tr):
    m = (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
    for name, args in re.findall(r"(\w+)\s*\(([^)]*)\)", tr or ""):
        v = [float(x) for x in _NUM.findall(args)]
        if name == "translate": n = (1, 0, 0, 1, v[0], v[1] if len(v) > 1 else 0)
        elif name == "scale": n = (v[0], 0, 0, v[1] if len(v) > 1 else v[0], 0, 0)
        elif name == "matrix" and len(v) == 6: n = tuple(v)
        elif name == "rotate":
            a = math.radians(v[0]); n = (math.cos(a), math.sin(a), -math.sin(a), math.cos(a), 0, 0)
        else: continue
        m = _mul(m, n)
    return m


def _mul(m, n):
    a, b, c, d, e, f = m
    A, B, C, D, E, F = n
    return (a * A + c * B, b * A + d * B, a * C + c * D, b * C + d * D, a * E + c * F + e, b * E + d * F + f)


def _tex_glyphs(svg, em):
    """MathJax's SVG → [(part, mob)]: one mob a glyph or rule, PART the \\class{pN} it is in (-1: none)."""
    svg = re.sub(r'\sdata-(?:latex|latex-item|mjx-[a-z-]+)="[^"]*"', "", svg)   # (MathJax leaves < and & in these unescaped: not XML)
    root = ET.fromstring(svg)
    k = em / 1000.0
    out = []

    def walk(el, m, part):
        tag = el.tag.split("}")[-1]
        m = _mul(m, _matrix(el.get("transform")))
        cls = el.get("class") or ""
        mm = re.search(r"\bp(\d+)\b", cls)
        if mm: part = int(mm.group(1))
        if tag == "svg" and el is not root:
            m = _mul(m, (1, 0, 0, 1, float(el.get("x", 0) or 0), float(el.get("y", 0) or 0)))
        f = lambda p: ((m[0] * p[0] + m[2] * p[1] + m[4]) * k, -(m[1] * p[0] + m[3] * p[1] + m[5]) * k)
        if tag == "path" and el.get("d"):
            g = Mob(fill_opacity=1, stroke_width=0)
            g.paths = _map_paths(_svg_path(el.get("d")), f)
            g.name = el.get("data-c", "")
            out.append((part, g))
        elif tag == "rect":
            x, y = float(el.get("x", 0)), float(el.get("y", 0))
            w, h = float(el.get("width", 0)), float(el.get("height", 0))
            g = Mob(fill_opacity=1, stroke_width=0)
            g.paths = _map_paths(_poly_paths([(x, y), (x + w, y), (x + w, y + h), (x, y + h)]), f)
            g.name = "rule"
            out.append((part, g))
        elif tag == "line":
            g = Mob(stroke_width=float(el.get("stroke-width", 60)) * k * 40)
            g.paths = _map_paths([[_line_seg((float(el.get("x1", 0)), float(el.get("y1", 0))),
                                             (float(el.get("x2", 0)), float(el.get("y2", 0))))]], f)
            g.name = "line"
            out.append((part, g))
        for ch in el: walk(ch, m, part)
    walk(root, (1, 0, 0, 1, 0, 0), -1)
    return out


class MathTex(VGroup):
    """TeX math (MathJax 4: AMS, mathtools, cancel, color, mhchem, cases, braket…). Several strings are parts:
    eq[i] is the i-th, matched by TransformMatchingTex."""
    tex_display = True
    em = 0.6

    def __init__(self, *tex, font_size=48, color=None, tex_to_color_map=None, substrings_to_isolate=None, **kw):
        super().__init__(color=color, **kw)
        self.tex_strings = [str(t) for t in tex]
        em = self.em * float(font_size) / 48
        src = self._source(self.tex_strings)
        try:
            glyphs = _tex_glyphs(_Texd.svg(src, self.tex_display), em)
        except ValueError:
            if len(self.tex_strings) == 1: raise
            glyphs = [(-1, g) for _p, g in _tex_glyphs(_Texd.svg(self._source(["".join(self.tex_strings)]), self.tex_display), em)]
        n = len(self.tex_strings)
        parts = [VGroup() for _ in range(n)]
        for p, g in glyphs: parts[p if 0 <= p < n else 0].add(g)
        for i, p in enumerate(parts): p.tex = self.tex_strings[i]
        self.add(*parts)
        g = grey_of(color)
        self.set_color(g)
        self.move_to(ORIGIN)
        for t, c in (tex_to_color_map or {}).items():
            for p in self.subs:
                if p.tex == t: p.set_color(c)

    def _source(self, ts):
        if len(ts) == 1: return ts[0]
        return " ".join("\\class{p%d}{%s}" % (i, t) for i, t in enumerate(ts))

    def get_part_by_tex(self, t):
        for p in self.subs:
            if t in p.tex: return p
        return VGroup()

    def set_color_by_tex(self, t, color):
        for p in self.subs:
            if t in p.tex: p.set_color(color)
        return self


class Tex(MathTex):
    """TeX text (math between $…$), as manim's Tex."""
    def _source(self, ts):
        if len(ts) == 1: return "\\text{%s}" % ts[0]
        return " ".join("\\class{p%d}{\\text{%s}}" % (i, t) for i, t in enumerate(ts))


class Text(Tex):
    def __init__(self, text, font_size=48, **kw):
        text = str(text).replace("\\", "\\backslash ").replace("{", "\\{").replace("}", "\\}").replace("$", "\\$")
        super().__init__(text, font_size=font_size, **kw)


class Paragraph(VGroup):
    """Words set as TeX text (the math's own serif), wrapped to WIDTH scene units: a sentence beside a step.
    Paragraph("Take 2x away from both sides.", width=3.4). Several strings: each its own line (ManimCE's Paragraph);
    with a width, they are one text, wrapped. p[i] is its i-th line; Write(p) writes it letter by letter.
    alignment: "left" (as a page), "center", "right"."""
    def __init__(self, *text, width=None, font_size=30, line_spacing=1.3, alignment="left", color=None, **kw):
        super().__init__(color=color, **kw)
        em = MathTex.em * float(font_size) / 48
        texts = [" ".join(str(t) for t in text)] if width else [str(t) for t in text]
        lines = []
        for t in texts:
            words = [w for w in t.split() if w]
            if not words: continue
            esc = " ".join(words).replace("\\", "\\backslash ").replace("{", "\\{").replace("}", "\\}").replace("$", "\\$")
            esc = esc.replace("%", "\\%").replace("&", "\\&").replace("#", "\\#").replace("_", "\\_")
            glyphs = [g for _p, g in _tex_glyphs(_Texd.svg("\\text{%s}" % esc, False), em)]
            n = sum(len(w) for w in words)
            if len(glyphs) != n:   # (a letter that isn't one glyph: the text as it came, one line)
                lines.append([VGroup(*glyphs)])
                continue
            k, wg = 0, []
            for w in words: wg.append(VGroup(*glyphs[k:k + len(w)])); k += len(w)
            space = em * 0.33
            cur, x = [], 0.0
            for g in wg:   # (greedy: a word goes on the line if it fits)
                gw = g.width
                if cur and width and x + space + gw > width:
                    lines.append(cur); cur, x = [], 0.0
                cur.append(g); x += (space if len(cur) > 1 else 0) + gw
            if cur: lines.append(cur)
        lh = em * line_spacing
        for i, ws in enumerate(lines):
            line = VGroup()
            x = 0.0
            for j, g in enumerate(ws):
                if j: x += em * 0.33
                g.shift(Vec(x - g.get_left()[0], -i * lh))
                x += g.width
                line.add(*g.subs)
            self.add(line)
        w_all = max((l.width for l in self.subs), default=0)
        for l in self.subs:   # (each line placed in the block's width)
            if alignment == "center": l.shift(Vec((w_all - l.width) / 2, 0))
            elif alignment == "right": l.shift(Vec(w_all - l.width, 0))
        self.set_color(grey_of(color))
        self.move_to(ORIGIN)


class Title(Tex):
    """A title at the top of the scene, underlined (manim's Title)."""
    def __init__(self, *text, underline=True, **kw):
        super().__init__(*text, **kw)
        self.to_edge(UP, buff=0.3)
        if underline:
            u = Line(LEFT * (FRAME_W / 2 - 0.4), RIGHT * (FRAME_W / 2 - 0.4), stroke_width=2).next_to(self, DOWN, buff=0.12)
            self.add(u)
            self.underline = u


MarkupText = Text


class DecimalNumber(MathTex):
    def __init__(self, number=0, num_decimal_places=2, include_sign=False, **kw):
        self.number, self.places = float(number), int(num_decimal_places)
        super().__init__(self._fmt(self.number), **kw)

    def _fmt(self, v): return "%.*f" % (self.places, v)

    def get_value(self): return self.number


class Integer(DecimalNumber):
    def __init__(self, number=0, **kw): super().__init__(number, num_decimal_places=0, **kw)


class Matrix(MathTex):
    def __init__(self, rows, **kw):
        body = " \\\\ ".join(" & ".join(str(x) for x in r) for r in rows)
        super().__init__("\\begin{bmatrix} %s \\end{bmatrix}" % body, **kw)

# ---------------------------------------------------------------- coordinate systems

class NumberLine(VGroup):
    def __init__(self, x_range=(-5, 5, 1), length=None, include_numbers=False, include_tip=False, font_size=28,
                 numbers_to_include=None, tick_size=0.08, rotation=0, **kw):
        super().__init__(**kw)
        xr = list(x_range) + [1] * (3 - len(x_range))
        self.x0, self.x1, self.step = float(xr[0]), float(xr[1]), float(xr[2]) or 1.0
        self.length = float(length) if length else min(FRAME_W - 1, self.x1 - self.x0)
        self.axis = Line(Vec(-self.length / 2, 0), Vec(self.length / 2, 0), **kw)
        if include_tip: self.axis = Arrow(Vec(-self.length / 2, 0), Vec(self.length / 2 + 0.2, 0), buff=0, **kw)
        self.add(self.axis)
        self.ticks = VGroup()
        v = self.x0
        while v <= self.x1 + 1e-9:
            p = self.n2p(v)
            self.ticks.add(Line(p + UP * tick_size, p + DOWN * tick_size, stroke_width=2))
            v += self.step
        self.add(self.ticks)
        self.numbers = VGroup()
        if include_numbers or numbers_to_include:
            vals = numbers_to_include or [self.x0 + i * self.step for i in range(int(round((self.x1 - self.x0) / self.step)) + 1)]
            for v in vals:
                if abs(v) < 1e-9 and getattr(self, "_skip_zero", False): continue
                self.numbers.add(MathTex(_numtex(v), font_size=font_size).next_to(self.n2p(v), DOWN, 0.15))
            self.add(self.numbers)
        self._origin = Vec()
        if rotation: self.rotate(rotation, about_point=ORIGIN)

    def n2p(self, v):
        t = (float(v) - self.x0) / (self.x1 - self.x0)
        a, b = self._ends()
        return Vec(_lerp(a[0], b[0], t), _lerp(a[1], b[1], t))

    def _ends(self):
        seg = self.axis.paths[0][0] if self.axis.paths else self.axis.subs[0].paths[0][0]
        a, b = seg[0], seg[3]
        if isinstance(self.axis, Arrow):   # (the tip is beyond x1)
            L = math.dist(a, b)
            b = _lp(a, b, self.length / L) if L else b
        return a, b

    number_to_point = n2p

    def p2n(self, p):
        a, b = self._ends()
        p = vec(p)
        L2 = (b[0] - a[0]) ** 2 + (b[1] - a[1]) ** 2
        t = ((p[0] - a[0]) * (b[0] - a[0]) + (p[1] - a[1]) * (b[1] - a[1])) / L2 if L2 else 0
        return self.x0 + t * (self.x1 - self.x0)

    point_to_number = p2n

    def add_numbers(self, *_a, **_k): return self


def _numtex(v):
    v = float(v)
    return str(int(round(v))) if abs(v - round(v)) < 1e-9 else ("%g" % v)


class Axes(VGroup):
    def __init__(self, x_range=(-5, 5, 1), y_range=(-4, 4, 1), x_length=6.5, y_length=5.0, tips=True,
                 axis_config=None, x_axis_config=None, y_axis_config=None, **kw):
        super().__init__(**kw)
        ac = dict(axis_config or {})
        xr, yr = list(x_range) + [1] * (3 - len(x_range)), list(y_range) + [1] * (3 - len(y_range))
        self.xr, self.yr = [float(v) for v in xr], [float(v) for v in yr]
        self.xl, self.yl = float(x_length), float(y_length)
        xo = 0.0 if self.xr[0] <= 0 <= self.xr[1] else self.xr[0]
        yo = 0.0 if self.yr[0] <= 0 <= self.yr[1] else self.yr[0]
        self.origin_xy = (xo, yo)
        xc = dict(ac, **(x_axis_config or {}))
        yc = dict(ac, **(y_axis_config or {}))
        self.x_axis = self._axis(self.xr, True, tips, xc)
        self.y_axis = self._axis(self.yr, False, tips, yc)
        self.add(self.x_axis, self.y_axis)

    def _axis(self, r, horiz, tips, conf):
        g = VGroup()
        a = self.c2p(r[0], self.origin_xy[1]) if horiz else self.c2p(self.origin_xy[0], r[0])
        b = self.c2p(r[1], self.origin_xy[1]) if horiz else self.c2p(self.origin_xy[0], r[1])
        g.add(Arrow(a, b + (RIGHT if horiz else UP) * 0.25, buff=0, tip_length=0.18) if tips else Line(a, b))
        v = math.ceil(r[0] / r[2]) * r[2] if r[2] else r[0]
        ticks, nums = VGroup(), VGroup()
        want = conf.get("include_numbers", False)
        while v <= r[1] + 1e-9:
            if abs(v - (self.origin_xy[0] if horiz else self.origin_xy[1])) > 1e-9:
                p = self.c2p(v, self.origin_xy[1]) if horiz else self.c2p(self.origin_xy[0], v)
                d = UP * 0.07 if horiz else RIGHT * 0.07
                ticks.add(Line(p - d, p + d, stroke_width=2))
                if want: nums.add(MathTex(_numtex(v), font_size=conf.get("font_size", 26)).next_to(p, DOWN if horiz else LEFT, 0.12))
            v += r[2] or 1
        g.add(ticks)
        if want: g.add(nums)
        g.numbers = nums
        return g

    def c2p(self, x, y=None, *_):
        if y is None: x, y = vec(x)[0], vec(x)[1]
        tx = (float(x) - self.xr[0]) / (self.xr[1] - self.xr[0])
        ty = (float(y) - self.yr[0]) / (self.yr[1] - self.yr[0])
        return Vec(-self.xl / 2 + tx * self.xl, -self.yl / 2 + ty * self.yl) + getattr(self, "_off", Vec())

    coords_to_point = c2p

    def p2c(self, p):
        p = vec(p) - getattr(self, "_off", Vec())
        return Vec(self.xr[0] + (p[0] + self.xl / 2) / self.xl * (self.xr[1] - self.xr[0]),
                   self.yr[0] + (p[1] + self.yl / 2) / self.yl * (self.yr[1] - self.yr[0]))

    point_to_coords = p2c

    def _moved(self, f):   # (c2p stays true when the axes move or scale: the origin and the scale followed)
        o0 = getattr(self, "_off", Vec())
        o = f((o0[0], o0[1]))
        k = math.dist(o, f((o0[0] + 1, o0[1])))
        self._off = Vec(o[0], o[1])
        self.xl *= k; self.yl *= k

    def plot(self, function, x_range=None, color=None, **kw):
        xr = list(x_range or self.xr)
        g = ParametricFunction(lambda t: self.c2p(t, function(t)), t_range=(xr[0], xr[1]), color=color, **kw)
        lo, hi = self.c2p(self.xr[0], self.yr[0]), self.c2p(self.xr[1], self.yr[1])
        g.paths = [[seg for seg in sub if all(lo[1] - 0.5 <= p[1] <= hi[1] + 0.5 for p in seg)] for sub in g.paths]
        g.paths = [s for s in g.paths if s]
        g.function = function
        return g

    get_graph = plot

    def plot_line_graph(self, x_values, y_values, add_vertex_dots=True, **kw):
        g = VGroup()
        pts = [self.c2p(x, y) for x, y in zip(x_values, y_values)]
        line = Mob(**kw); line.paths = _poly_paths(pts, closed=False)
        g.add(line)
        if add_vertex_dots: g.add(*[Dot(p) for p in pts])
        return g

    def input_to_graph_point(self, x, graph): return self.c2p(x, graph.function(x))
    i2gp = input_to_graph_point

    def get_area(self, graph, x_range=None, color=None, opacity=0.3, **_):
        a, b = (x_range or self.xr[:2])[:2]
        n = 48
        pts = [self.c2p(a, 0)] + [self.c2p(a + (b - a) * i / n, graph.function(a + (b - a) * i / n)) for i in range(n + 1)] + [self.c2p(b, 0)]
        m = Polygon(*pts, fill_opacity=opacity, stroke_width=0, color=color if color is not None else GREY)
        return m

    def get_riemann_rectangles(self, graph, x_range=None, dx=0.5, input_sample_type="left", fill_opacity=0.5,
                               color=None, stroke_width=1.5, **_):
        a, b = (x_range or self.xr[:2])[:2]
        g = VGroup()
        x = a
        while x < b - 1e-9:
            s = x if input_sample_type == "left" else x + dx if input_sample_type == "right" else x + dx / 2
            y = graph.function(s)
            r = Polygon(self.c2p(x, 0), self.c2p(x + dx, 0), self.c2p(x + dx, y), self.c2p(x, y),
                        fill_opacity=fill_opacity, stroke_width=stroke_width, fill_color=color if color is not None else LIGHT)
            r.stroke_g = INK
            g.add(r)
            x += dx
        return g

    def get_vertical_line(self, point, line_func=None, **kw):
        p = vec(point)
        return DashedLine(Vec(p[0], self.c2p(self.origin_xy[0], self.origin_xy[1])[1]), p, **kw)

    def get_horizontal_line(self, point, **kw):
        p = vec(point)
        return DashedLine(Vec(self.c2p(self.origin_xy[0], self.origin_xy[1])[0], p[1]), p, **kw)

    def get_graph_label(self, graph, label="f(x)", x_val=None, direction=UR, buff=0.15, **kw):
        x = self.xr[1] if x_val is None else x_val
        m = label if isinstance(label, Mob) else MathTex(label, font_size=36, **kw)
        return m.next_to(self.c2p(x, graph.function(x)), direction, buff)

    def get_axis_labels(self, x_label="x", y_label="y"):
        xl = x_label if isinstance(x_label, Mob) else MathTex(x_label, font_size=36)
        yl = y_label if isinstance(y_label, Mob) else MathTex(y_label, font_size=36)
        xl.next_to(self.x_axis.subs[0].get_end(), DOWN, 0.15)
        yl.next_to(self.y_axis.subs[0].get_end(), LEFT, 0.15)
        return VGroup(xl, yl)

    def get_x_axis(self): return self.x_axis
    def get_y_axis(self): return self.y_axis

    def add_coordinates(self, *_a, **_k):
        for ax, horiz in ((self.x_axis, True), (self.y_axis, False)):
            if len(ax.numbers): continue
            r = self.xr if horiz else self.yr
            v = math.ceil(r[0] / r[2]) * r[2]
            while v <= r[1] + 1e-9:
                if abs(v - (self.origin_xy[0] if horiz else self.origin_xy[1])) > 1e-9:
                    p = self.c2p(v, self.origin_xy[1]) if horiz else self.c2p(self.origin_xy[0], v)
                    ax.numbers.add(MathTex(_numtex(v), font_size=26).next_to(p, DOWN if horiz else LEFT, 0.12))
                v += r[2]
            ax.add(ax.numbers)
        return self


class NumberPlane(Axes):
    def __init__(self, x_range=(-4, 4, 1), y_range=(-5, 5, 1), x_length=None, y_length=None, **kw):
        xl = x_length or (x_range[1] - x_range[0]); yl = y_length or (y_range[1] - y_range[0])
        super().__init__(x_range, y_range, xl, yl, tips=False, **kw)
        grid = VGroup()
        for i in range(int(x_range[0]), int(x_range[1]) + 1):
            grid.add(Line(self.c2p(i, y_range[0]), self.c2p(i, y_range[1]), stroke_width=1, color=LIGHT))
        for j in range(int(y_range[0]), int(y_range[1]) + 1):
            grid.add(Line(self.c2p(x_range[0], j), self.c2p(x_range[1], j), stroke_width=1, color=LIGHT))
        self.subs.insert(0, grid)


class ValueTracker(Mob):
    def __init__(self, value=0.0): super().__init__(); self.value = float(value)
    def get_value(self): return self.value
    def set_value(self, v): self.value = float(v); return self
    def increment_value(self, d): self.value += float(d); return self


def always_redraw(f):
    m = f()
    m.__dict__["redraw"] = f
    return m

# ---------------------------------------------------------------- animations

def smooth(t):
    s = 1 - t
    return t * t * t * (10 * s * s + 5 * s * t + t * t)   # (manim's smooth, inflection 10)


def linear(t): return t
def rush_into(t): return 2 * smooth(t / 2)
def rush_from(t): return 2 * smooth(t / 2 + 0.5) - 1
def double_smooth(t): return 0.5 * smooth(2 * t) if t < 0.5 else 0.5 * (1 + smooth(2 * t - 1))
def there_and_back(t): return smooth(2 * t if t < 0.5 else 2 - 2 * t)
def ease_in_out_sine(t): return -(math.cos(math.pi * t) - 1) / 2


class Item:
    """One thing a frame draws: paths and a style (what a leaf mobject is at that moment)."""
    __slots__ = ("paths", "sg", "sw", "so", "fg", "fo")

    def __init__(self, paths, sg, sw, so, fg, fo): self.paths, self.sg, self.sw, self.so, self.fg, self.fo = paths, sg, sw, so, fg, fo


def _items(m, paths=None):
    return [Item(x.paths, x.stroke_g, x.stroke_w, x.stroke_o, x.fill_g, x.fill_o) for x in m.leaves()]


class Animation:
    run_time = 1.0
    lag_ratio = 0.0

    def __init__(self, mobject=None, run_time=None, rate_func=None, lag_ratio=None, **_):
        self.mobject = mobject
        if run_time is not None: self.run_time = float(run_time)
        self.rate_func = rate_func or smooth
        if lag_ratio is not None: self.lag_ratio = float(lag_ratio)

    def begin(self, scene): pass                   # (the scene as it is when play() starts)
    def covers(self): return [self.mobject] if self.mobject is not None else []
    def items(self, a): return _items(self.mobject)
    def finish(self, scene):                       # what is on the scene after
        if self.mobject is not None: scene.add(self.mobject)

    def _sub_alpha(self, a, i, n):
        """manim's lag_ratio: member I of N starts at I * lag and runs for a window of the same length."""
        if n <= 1 or self.lag_ratio <= 0: return a
        w = 1.0 / (1 + (n - 1) * self.lag_ratio)
        s = i * self.lag_ratio * w
        return min(1.0, max(0.0, (a - s) / w))


class Wait(Animation):
    def __init__(self, run_time=1.0, **kw): super().__init__(None, run_time=run_time, **kw)
    def items(self, a): return []


class Create(Animation):
    lag_ratio = 0.0

    def items(self, a):
        out = []
        ls = self.mobject.leaves()
        for i, x in enumerate(ls):
            s = self._sub_alpha(a, i, len(ls))
            if s <= 0: continue
            out.append(Item(_partial(x.paths, 0, s), x.stroke_g, x.stroke_w, x.stroke_o, x.fill_g, x.fill_o * (s >= 1 or x.stroke_w <= 0)))
        return out


ShowCreation = Create


class Uncreate(Create):
    def items(self, a): return Create.items(self, 1 - a)
    def finish(self, scene): scene.remove(self.mobject)


class Write(Animation):
    """manim's DrawBorderThenFill, glyph after glyph: the outline drawn, then filled."""
    lag_ratio = 0.2

    def __init__(self, mobject=None, **kw):
        n = len(mobject.leaves()) if mobject is not None else 1
        kw.setdefault("run_time", 1.0 if n < 15 else 2.0)
        super().__init__(mobject, **kw)
        self.lag_ratio = min(self.lag_ratio, 4.0 / max(1, n))

    def items(self, a):
        out = []
        ls = self.mobject.leaves()
        for i, x in enumerate(ls):
            s = self._sub_alpha(a, i, len(ls))
            if s <= 0: continue
            if x.fill_o > 0:
                if s < 0.5: out.append(Item(_partial(x.paths, 0, s * 2), x.fill_g, 1.5, 1.0, x.fill_g, 0))
                else: out.append(Item(x.paths, x.fill_g, 1.5 * (1 - s) * 2, 1.0, x.fill_g, x.fill_o * (s - 0.5) * 2))
            else:
                out.append(Item(_partial(x.paths, 0, s), x.stroke_g, x.stroke_w, x.stroke_o, x.fill_g, 0))
        return out


DrawBorderThenFill = Write
AddTextLetterByLetter = Write


class Unwrite(Write):
    def items(self, a): return Write.items(self, 1 - a)
    def finish(self, scene): scene.remove(self.mobject)


class FadeIn(Animation):
    """FadeIn(m) or FadeIn(a, b, c) (ManimCE: several at once, as one group)."""
    def __init__(self, *mobjects, shift=None, scale=1.0, **kw):
        ms = [m for m in _flat(mobjects) if isinstance(m, Mob)]
        self.parts = ms
        super().__init__(ms[0] if len(ms) == 1 else VGroup(*ms) if ms else None, **kw)
        self.shift_v = vec(shift) if shift is not None else Vec(); self.k = float(scale)

    def finish(self, scene):
        if self.mobject is not None: scene.add(*self.parts)

    def _at(self, o):   # o: 0 gone … 1 there
        m = self.mobject.copy()
        if self.k != 1: m.scale(_lerp(self.k, 1, o))
        m.shift(self.shift_v * (o - 1))
        return [Item(x.paths, x.sg, x.sw, x.so * o, x.fg, x.fo * o) for x in _items(m)]

    def items(self, a): return self._at(a)


class FadeOut(FadeIn):
    def items(self, a):
        m = self.mobject.copy()
        m.shift(self.shift_v * a)
        if self.k != 1: m.scale(_lerp(1, self.k, a))
        return [Item(x.paths, x.sg, x.sw, x.so * (1 - a), x.fg, x.fo * (1 - a)) for x in _items(m)]

    def finish(self, scene): scene.remove(*self.parts)


class GrowFromCenter(Animation):
    def items(self, a):
        m = self.mobject.copy().scale(max(a, 1e-3))
        return _items(m)


class GrowFromPoint(GrowFromCenter):
    def __init__(self, mobject=None, point=ORIGIN, **kw): super().__init__(mobject, **kw); self.point = vec(point)
    def items(self, a): return _items(self.mobject.copy().scale(max(a, 1e-3), about_point=self.point))


class GrowFromEdge(GrowFromCenter):
    def __init__(self, mobject=None, edge=DOWN, **kw): super().__init__(mobject, **kw); self.edge = vec(edge)
    def items(self, a): return _items(self.mobject.copy().scale(max(a, 1e-3), about_edge=self.edge))


class GrowArrow(GrowFromCenter):
    def items(self, a): return _items(self.mobject.copy().scale(max(a, 1e-3), about_point=self.mobject.get_start()))


SpinInFromNothing = GrowFromCenter


def _pair_leaves(a, b):
    """Leaf to leaf, in order; where one side has fewer, its leaves are shared (manim: several glyphs grow from one)."""
    la, lb = a.leaves(), b.leaves()
    if not la or not lb: return []
    if len(la) < len(lb): la = [la[i * len(la) // len(lb)] for i in range(len(lb))]
    elif len(lb) < len(la): lb = [lb[i * len(lb) // len(la)] for i in range(len(la))]
    out = []
    for x, y in zip(la, lb):
        pa, pb = _align_paths(x.paths, y.paths, x.get_center()[:2], y.get_center()[:2])
        out.append((pa, pb, x, y))
    return out


def _shrunk(m):
    c = m.get_center()
    n = m.copy()
    n.paths = _map_paths(n.paths, lambda p: (c[0], c[1]))
    return n


class Transform(Animation):
    def __init__(self, mobject=None, target_mobject=None, path_arc=0.0, replace_mobject_with_target_in_scene=False, **kw):
        super().__init__(mobject, **kw)
        self.target = target_mobject
        self.replace = replace_mobject_with_target_in_scene

    def begin(self, scene):
        self.pairs = _pair_leaves(self.mobject, self.target)

    def items(self, a):
        out = []
        for pa, pb, x, y in self.pairs:
            out.append(Item(_lerp_paths(pa, pb, a), int(_lerp(x.stroke_g, y.stroke_g, a)), _lerp(x.stroke_w, y.stroke_w, a),
                            _lerp(x.stroke_o, y.stroke_o, a), int(_lerp(x.fill_g, y.fill_g, a)), _lerp(x.fill_o, y.fill_o, a)))
        return out

    def finish(self, scene):
        if self.replace:
            scene.replace(self.mobject, self.target)
        else:
            self.mobject.become(self.target)
            scene.add(self.mobject)


class ReplacementTransform(Transform):
    def __init__(self, mobject=None, target_mobject=None, **kw):
        super().__init__(mobject, target_mobject, replace_mobject_with_target_in_scene=True, **kw)


class TransformFromCopy(Transform):
    def __init__(self, mobject=None, target_mobject=None, **kw):
        super().__init__(mobject.copy(), target_mobject, replace_mobject_with_target_in_scene=True, **kw)
        self.src = mobject

    def covers(self): return []
    def finish(self, scene): scene.add(self.target)


ClockwiseTransform = CounterclockwiseTransform = Transform
MoveToTarget = Transform


class FadeTransform(Transform):
    def items(self, a):
        return [Item(x.paths, x.sg, x.sw, x.so * (1 - a), x.fg, x.fo * (1 - a)) for x in _items(self.mobject)] + \
               [Item(x.paths, x.sg, x.sw, x.so * a, x.fg, x.fo * a) for x in _items(self.target)]

    def finish(self, scene): scene.replace(self.mobject, self.target)


class TransformMatchingTex(Animation):
    """Parts with the same TeX move to their place in the new equation; the others go out and come in, travelling
    with the rest (when the new line is somewhere else, nothing is left behind fading where the old one was).
    MathTex("a", "=", "b") → MathTex("a", "=", "c"): a and = move, b becomes c.
    fade_transform_mismatches=True: an unmatched part turns into the unmatched part of the new line in its order
    (morphs: better on e-ink, where a fade is a jump), not out and in. key_map: {"old tex": "new tex"} pairs too.
    morph_delay=0.35: each glyph first travels as it is (leaving fast, landing slowly), and changes shape only after
    that share of the time, smoothly: a copy leaves the line it came from before it changes, so what changed is seen
    below it, not tangled over it. (Its own easing: the play's rate_func is linear unless one is given.)
    The usual step of a derivation, the old line kept: TransformMatchingTex(eq.copy(), eq2.next_to(eq, DOWN))."""
    def __init__(self, mobject=None, target_mobject=None, fade_transform_mismatches=False, transform_mismatches=False,
                 key_map=None, morph_delay=0.0, **kw):
        super().__init__(mobject, **kw)
        self.target = target_mobject
        self.delay = min(0.9, max(0.0, float(morph_delay)))
        if self.delay and kw.get("rate_func") is None: self.rate_func = linear
        self.morph = bool(fade_transform_mismatches or transform_mismatches)
        self.key_map = dict(key_map or {})

    def _parts(self, m):
        return [(getattr(p, "tex", None), p) for p in m.subs] if isinstance(m, MathTex) else [(None, p) for p in m.subs]

    def begin(self, scene):
        src, dst = self._parts(self.mobject), self._parts(self.target)
        used = set()
        self.moves, outs = [], []
        for t, p in src:
            want = (t, self.key_map.get(t))
            j = next((k for k, (u, q) in enumerate(dst) if k not in used and t is not None and u in want), None)
            if j is None: outs.append(p)
            else: used.add(j); self.moves.append(_pair_leaves(p, dst[j][1]))
        ins = [q for k, (u, q) in enumerate(dst) if k not in used]
        if self.morph:   # (the leftovers, in order, one into the other; any more go out or come in)
            n = min(len(outs), len(ins))
            self.moves += [_pair_leaves(outs[k], ins[k]) for k in range(n)]
            outs, ins = outs[n:], ins[n:]
        self.outs, self.ins = outs, ins
        d = self.target.get_center() - self.mobject.get_center()   # (how far the line travels: what goes out goes along)
        self.shift = (d[0], d[1])

    def items(self, a):
        out = []
        m = min(1.0, max(0.0, (a - self.delay) / (1 - self.delay)))   # (the shape's share)
        if self.delay: m, a = smooth(m), 1 - (1 - a) ** 3              # (… eased; the place: out fast, in slowly)
        for pairs in self.moves:
            for pa, pb, x, y in pairs:
                if self.delay:
                    ca, cb = _paths_centre(pa), _paths_centre(pb)
                    c = (_lerp(ca[0], cb[0], a), _lerp(ca[1], cb[1], a))
                    sa = _map_paths(pa, lambda p: (p[0] - ca[0], p[1] - ca[1]))
                    sb = _map_paths(pb, lambda p: (p[0] - cb[0], p[1] - cb[1]))
                    paths = _map_paths(_lerp_paths(sa, sb, m), lambda p: (p[0] + c[0], p[1] + c[1]))
                else: paths = _lerp_paths(pa, pb, a)
                out.append(Item(paths, int(_lerp(x.stroke_g, y.stroke_g, m)), x.stroke_w, x.stroke_o, int(_lerp(x.fill_g, y.fill_g, m)), x.fill_o))
        dx, dy = self.shift
        for p in self.outs:
            q = p.copy().shift(Vec(dx * a, dy * a))
            out.extend(Item(x.paths, x.sg, x.sw, x.so * (1 - m), x.fg, x.fo * (1 - m)) for x in _items(q))
        for p in self.ins:
            q = p.copy().shift(Vec(-dx * (1 - a), -dy * (1 - a)))
            out.extend(Item(x.paths, x.sg, x.sw, x.so * m, x.fg, x.fo * m) for x in _items(q))
        return out

    def finish(self, scene): scene.replace(self.mobject, self.target)


TransformMatchingShapes = TransformMatchingTex


class Indicate(Animation):
    def __init__(self, mobject=None, scale_factor=1.2, color=None, **kw):
        kw.setdefault("rate_func", there_and_back)
        super().__init__(mobject, **kw); self.k = float(scale_factor)

    def items(self, a):
        m = self.mobject.copy().scale(_lerp(1, self.k, a))
        return [Item(x.paths, x.sg, x.sw * (1 + a), x.so, x.fg, x.fo) for x in _items(m)] + \
            ([Item(SurroundingRectangle(m, buff=0.1).paths, INK, 3 * a, 1.0, INK, 0)] if a > 0.3 else [])


class Circumscribe(Animation):
    def __init__(self, mobject=None, shape=None, fade_out=False, buff=0.12, **kw):
        kw.setdefault("rate_func", linear)
        super().__init__(mobject, **kw)
        self.box = (Circle().surround(mobject) if shape is Circle else SurroundingRectangle(mobject, buff=buff))

    def covers(self): return []
    def items(self, a):
        p = _partial(self.box.paths, max(0, 2 * a - 1), min(1, 2 * a))
        return [Item(p, INK, 4, 1.0, INK, 0)]

    def finish(self, scene): pass


class Flash(Circumscribe):
    def __init__(self, point, **kw):
        m = Dot(vec(point) if not isinstance(point, Mob) else point.get_center(), radius=0.25)
        super().__init__(m, shape=Circle, **kw)


FocusOn = Flash
ApplyWave = Wiggle = Indicate
ShowPassingFlash = Create


class MoveAlongPath(Animation):
    def __init__(self, mobject=None, path=None, **kw): super().__init__(mobject, **kw); self.path = path

    def items(self, a):
        segs = [s for sub in self.path.paths for s in sub]
        k = min(len(segs) - 1, int(a * len(segs)))
        p = _bez(segs[k], a * len(segs) - k)
        return _items(self.mobject.copy().move_to(Vec(*p)))

    def finish(self, scene):
        segs = [s for sub in self.path.paths for s in sub]
        self.mobject.move_to(Vec(*segs[-1][3]))
        scene.add(self.mobject)


class AnimationGroup(Animation):
    def __init__(self, *anims, lag_ratio=0.0, run_time=None, **kw):
        self.anims = [a for a in _flat(anims) if isinstance(a, Animation)]
        super().__init__(None, run_time=run_time or max([a.run_time for a in self.anims] or [1]), lag_ratio=lag_ratio, **kw)
        self.rate_func = kw.get("rate_func") or linear

    def begin(self, scene):
        for a in self.anims: a.begin(scene)

    def covers(self): return [m for a in self.anims for m in a.covers()]

    def items(self, a):
        out = []
        n = len(self.anims)
        for i, x in enumerate(self.anims):
            out.extend(x.items(x.rate_func(self._sub_alpha(a, i, n))))
        return out

    def finish(self, scene):
        for a in self.anims: a.finish(scene)


class LaggedStart(AnimationGroup):
    def __init__(self, *anims, lag_ratio=0.25, **kw): super().__init__(*anims, lag_ratio=lag_ratio, **kw)


class Succession(AnimationGroup):
    def __init__(self, *anims, **kw): super().__init__(*anims, lag_ratio=1.0, **kw)


def _flat(xs):
    for x in xs:
        if isinstance(x, (list, tuple)): yield from _flat(x)
        else: yield x

# ---------------------------------------------------------------- the scene

class Frame:
    """What one frame shows: polygons and polylines in scene units, the box that changed since the last frame, and
    the caption under the scene (a sentence: the player draws it in the slate's own font)."""
    __slots__ = ("fills", "strokes", "dirty", "hold", "play", "ms", "caption", "pause", "flash")

    def __init__(self):
        self.fills, self.strokes, self.dirty, self.hold, self.play, self.ms, self.caption = [], [], None, 0.0, 0, 0.0, ""
        self.pause = False   # (after this frame the player waits for a tap: next_slide())
        self.flash = False   # (this frame is a new page: the whole screen drawn through black, its ghosts gone)


_FLAT = {}   # id(paths) → (paths, [polyline a subpath]): a mobject that hasn't changed isn't flattened again


def _flat_paths(paths, tol):
    k = id(paths)
    hit = _FLAT.get(k)
    if hit is not None and hit[0] is paths: return hit[1]
    out = [_flatten(sub, tol) for sub in paths]
    if len(_FLAT) > 20000: _FLAT.clear()
    _FLAT[k] = (paths, out)
    return out


def _bb(pts):
    xs = [p[0] for p in pts]; ys = [p[1] for p in pts]
    return (min(xs), min(ys), max(xs), max(ys))


def _render(items, tol=18):
    """Items → a Frame: each fill (polygon, grey, its box) and stroke (polyline, width, grey, its box)."""
    f = Frame()
    for it in items:
        if not it.paths: continue
        flat = _flat_paths(it.paths, tol)
        if it.fo > 0.05:
            g = int(round(_lerp(PAPER, it.fg, min(1.0, it.fo))))
            poly = []
            for pts in flat:
                if len(pts) >= 2:
                    poly.extend(pts)
                    if poly[0] != pts[0]: poly.append(poly[0])   # (back to the first point: even-odd keeps holes holes)
            if len(poly) >= 3: f.fills.append((poly, g, _bb(poly)))
        if it.sw > 0.05 and it.so > 0.05:
            g = int(round(_lerp(PAPER, it.sg, min(1.0, it.so))))
            for pts in flat:
                if len(pts) >= 2: f.strokes.append((pts, it.sw, g, _bb(pts)))
    return f


def _bounds(f):
    xs, ys = [], []
    for _p, _g, bb in f.fills: xs += (bb[0], bb[2]); ys += (bb[1], bb[3])
    for _p, _w, _g, bb in f.strokes: xs += (bb[0], bb[2]); ys += (bb[1], bb[3])
    return (min(xs), min(ys), max(xs), max(ys)) if xs else None


def _union(a, b):
    if a is None: return b
    if b is None: return a
    return (min(a[0], b[0]), min(a[1], b[1]), max(a[2], b[2]), max(a[3], b[3]))


def _shapes(f):
    """F's shapes as a count by what they look like (kind, grey, width, point count, box, a middle point): the same
    glyph in the same place is the same key from one frame to the next."""
    k = {}
    for p, g, bb in f.fills:
        key = (0, g, 0, len(p), bb, p[len(p) // 2]); k[key] = k.get(key, 0) + 1
    for p, w, g, bb in f.strokes:
        key = (1, g, w, len(p), bb, p[len(p) // 2]); k[key] = k.get(key, 0) + 1
    return k


def _changed(a, b):
    """The box of what differs between frames A and B (gone from A, new in B): what a refresh must cover going from A
    to B, and nothing more (2026-12-07: a new sentence, an add() or an always_redraw play marked the whole board, so
    every one was an A2 over all of it and a GC16 after). None: nothing changed."""
    if a is None: return _bounds(b)
    ka, kb = _shapes(a), _shapes(b)
    box = None
    for x, y in ((ka, kb), (kb, ka)):
        for key, n in x.items():
            if y.get(key, 0) < n: box = _union(box, key[4])
    return box


class Scene:
    frame_h = 10.0   # (set by Scene(box_aspect))

    def __init__(self, aspect=10.0 / 8.0, fps=FPS):
        Scene.frame_h = FRAME_W * aspect
        self.mobs = []
        self.frames = []
        self.errors = []
        self.fps = fps
        self.n_play = 0
        self.compute_ms = 0.0
        self.caption = ""
        self.warnings = []   # (layout: what overlapped or went off the board, after which play: problems())

    # -- what the scene holds
    def add(self, *ms):
        for m in _flat(ms):
            if isinstance(m, Mob) and m not in self.mobs: self.mobs.append(m)
        return self

    def remove(self, *ms):
        drop = set(id(m) for m in _flat(ms))
        self.mobs = [m for m in self.mobs if id(m) not in drop]
        for m in self.mobs:
            for f in m.family(): f.subs = [s for s in f.subs if id(s) not in drop]
        return self

    def replace(self, old, new):
        for i, m in enumerate(self.mobs):
            if m is old: self.mobs[i] = new; return
        self.remove(old); self.add(new)

    def clear(self): self.mobs = []; return self

    def bring_to_front(self, *ms): self.remove(*ms); self.add(*ms); return self
    def bring_to_back(self, *ms):
        self.remove(*ms); self.mobs = [m for m in _flat(ms) if isinstance(m, Mob)] + self.mobs; return self

    # -- time
    def _static_items(self, hidden):
        hid = set()
        for m in hidden:
            for f in m.family(): hid.add(id(f))
        out = []
        for m in self.mobs:
            for x in m.family():
                if x.paths and id(x) not in hid: out.append(Item(x.paths, x.stroke_g, x.stroke_w, x.stroke_o, x.fill_g, x.fill_o))
        return out

    def _update(self):
        for m in list(self.mobs):
            for x in m.family():
                f = x.__dict__.get("redraw")
                if f: x.become(f())
                for u in x.__dict__.get("updaters", []):
                    try: u(x)
                    except TypeError: u(x, 1.0 / self.fps)

    def play(self, *anims, run_time=None, rate_func=None, lag_ratio=None, subcaption=None, **_):
        """… SUBCAPTION (ManimCE's): the sentence under the scene from this play on, until another replaces it."""
        t0 = time.monotonic()
        if subcaption is not None: self.caption = str(subcaption)
        anims = [_animate_to_transform(a) for a in _flat(anims)]
        anims = [a for a in anims if isinstance(a, Animation)]
        if not anims: raise ValueError("play() needs an animation (Create(m), Write(m), m.animate.shift(UP)…)")
        for a in anims:
            if run_time is not None: a.run_time = float(run_time)
            if rate_func is not None: a.rate_func = rate_func
            if lag_ratio is not None: a.lag_ratio = float(lag_ratio)
            a.begin(self)
        rt = max(a.run_time for a in anims)
        n = max(2, int(round(rt * self.fps)))
        hidden = [m for a in anims for m in a.covers()]
        trackers = [(a.mobject, a) for a in anims if isinstance(a.mobject, ValueTracker)]
        self.n_play += 1
        prev_anim = None
        last = self.frames[-1] if self.frames else None   # (what is on the board before this play)
        for k in range(1, n + 1):
            for m, a in trackers:
                m.value = _lerp(a._v0, a._v1, a.rate_func(min(1.0, k / n * rt / a.run_time)))
            if trackers: self._update()
            items = []
            for a in anims:
                if isinstance(a.mobject, ValueTracker): continue
                local = min(1.0, k / n * rt / a.run_time) if a.run_time else 1.0
                items.extend(a.items(a.rate_func(local)))
            fr = _render(self._static_items(hidden))
            mv = _render(items)
            fr.fills.extend(mv.fills); fr.strokes.extend(mv.strokes)
            if trackers:   # (an always_redraw follows a value: what changed since the last frame, not all of it)
                fr.dirty = _changed(last, fr)
            else:
                moving = _bounds(mv)
                fr.dirty = _union(prev_anim, moving)
                prev_anim = moving
            last = fr
            fr.play, fr.caption = self.n_play, self.caption
            self.frames.append(fr)
        for a in anims: a.finish(self)
        self._update()
        over, off = self.problems()   # (kept for whoever wrote the scene: after which play, what overlaps)
        for w in over + ["%s is partly off the board" % o for o in off]:
            if not any(w in x for x in self.warnings): self.warnings.append("after play %d: %s" % (self.n_play, w))
        self.frames[-1] = self._snapshot(self.frames[-1].dirty)   # (the end as it now stands: the clean frame)
        self.compute_ms += (time.monotonic() - t0) * 1000

    def _snapshot(self, dirty=None):
        fr = _render(self._static_items([]))
        fr.dirty, fr.play, fr.caption = dirty, self.n_play, self.caption
        return fr

    def add_subcaption(self, content="", duration=None, offset=0, **_):
        """The sentence under the scene, now (ManimCE's add_subcaption; here it stays until another replaces it, and
        "" takes it away): what the next step is, in words, before it is done."""
        if str(content) == self.caption: return
        self.caption = str(content)
        self.add_and_show()

    def wait(self, duration=1.0, **_):
        if self.frames: self.frames[-1].hold += float(duration)
        else:
            fr = self._snapshot(); fr.hold = float(duration); self.frames.append(fr)

    def add_and_show(self, flash=False):   # (an add() between plays shows at the next frame: give it one)
        fr = self._snapshot()
        fr.dirty = _changed(self.frames[-1] if self.frames else None, fr)   # (what was added or taken away: None for a
        # new sentence alone, which changes only the caption strip)
        fr.play = -fr.play - 1   # (a step of its own: the play before it ends (its GC16) without taking this in)
        fr.flash = flash
        self.frames.append(fr)

    def next_slide(self, *_a, **_k):
        """Wait here for the reader (manim-slides' next_slide): the player stops after what is on screen now and goes
        on at a tap (Start, Next)."""
        if not self.frames: self.add_and_show()
        self.frames[-1].pause = True

    # -- reading a model's script
    def run(self, source):
        if not hasattr(self, "runner"): self.runner = Runner(self)
        self.runner.run(source)   # (the same runner each time: names assigned before are still there, manim's embed())
        if not self.frames: self.wait(1.0)
        return self

    def describe(self):
        """What is on the scene, in words for a model: each named thing, its kind, where it is (centre) and its size."""
        if not self.mobs: return "The board is empty."
        out = []
        for m in self.mobs:
            c = m.get_center()
            out.append("%s: %s at (%.1f, %.1f), %.1f wide, %.1f high" % (m.name or "(unnamed)", type(m).__name__ if not isinstance(m, MathTex)
                       else "%s %s" % (type(m).__name__, json.dumps("".join(m.tex_strings))), c[0], c[1], m.width, m.height))
        over, off = self.problems()
        s = "On the board (8 wide, %.1f high, (0, 0) its centre, y up): " % Scene.frame_h + "; ".join(out) + "."
        if over: s += " Overlapping: " + ", ".join(over[:6]) + "."
        if off: s += " Partly off the board: " + ", ".join(off[:6]) + "."
        return s

    def problems(self):
        """What is laid out badly now: (["a and b overlap", …], ["c", …] partly off the board). Text over text is a
        mistake; text over a shape or shapes over shapes aren't judged (a label on a plot, a plot on its axes)."""
        def texty(m): return isinstance(m, (MathTex, Paragraph))
        def nm(m): return m.name or type(m).__name__
        over = []
        for i, m in enumerate(self.mobs):
            if not m.leaves(): continue
            a0, b0, a1, b1 = m.bbox()
            for n in self.mobs[i + 1:]:
                if not n.leaves() or not (texty(m) and texty(n)): continue   # (text over a line or a shape: a box can't tell)
                c0, d0, c1, d1 = n.bbox()
                w, h = min(a1, c1) - max(a0, c0), min(b1, d1) - max(b0, d0)
                small = min((a1 - a0) * (b1 - b0), (c1 - c0) * (d1 - d0))
                if w > 0 and h > 0 and small > 1e-6 and w * h > 0.3 * small and ((texty(m) and texty(n)) or not _inside(m, n)):
                    over.append("%s and %s overlap" % (nm(m), nm(n)))
        hw, hh = FRAME_W / 2, Scene.frame_h / 2
        off = [nm(m) for m in self.mobs if m.leaves() and (lambda b: b[0] < -hw - 0.05 or b[2] > hw + 0.05 or b[1] < -hh - 0.05 or b[3] > hh + 0.05)(m.bbox())]
        return over, off


def _inside(m, n):
    """One wholly inside the other with room around it (a label in its box, a dot on an axis): meant, not a mistake."""
    a, b = m.bbox(), n.bbox()
    def within(p, q): return p[0] >= q[0] and p[1] >= q[1] and p[2] <= q[2] and p[3] <= q[3]
    small, big = (a, b) if (a[2] - a[0]) * (a[3] - a[1]) < (b[2] - b[0]) * (b[3] - b[1]) else (b, a)
    return within(small, big) and (big[2] - big[0]) * (big[3] - big[1]) > 2.5 * max(1e-6, (small[2] - small[0]) * (small[3] - small[1]))


def _animate_to_transform(a):
    if isinstance(a, _Animate): return Transform(a._m, a.target())
    return a


class _SetValue(Animation):
    pass


def _tracker_anim(tr, v1, **kw):
    a = Animation(tr, **kw)
    a._v0, a._v1 = tr.value, float(v1)
    a.items = lambda al: []
    a.covers = lambda: []
    a.finish = lambda scene: tr.set_value(v1)
    return a

# ---------------------------------------------------------------- the interpreter (ast, a whitelist; no exec)

class ScriptError(Exception):
    pass


class _NP:
    """What scripts use of numpy: functions and constants of math, array(), linspace(), arange()."""
    pi, e, inf = math.pi, math.e, math.inf
    sin, cos, tan, exp, log, sqrt, arctan2, arcsin, arccos, arctan = math.sin, math.cos, math.tan, math.exp, math.log, \
        math.sqrt, math.atan2, math.asin, math.acos, math.atan
    abs, floor, ceil, log10, log2, sinh, cosh, tanh = abs, math.floor, math.ceil, math.log10, math.log2, math.sinh, math.cosh, math.tanh

    @staticmethod
    def array(x): return Vec(*x) if len(x) <= 3 and all(isinstance(v, (int, float)) for v in x) else list(x)

    @staticmethod
    def linspace(a, b, n=50): n = int(n); return [a + (b - a) * i / (n - 1) for i in range(n)] if n > 1 else [a]

    @staticmethod
    def arange(a, b=None, s=1.0):
        if b is None: a, b = 0, a
        out, v = [], float(a)
        while v < b - 1e-12 and len(out) < 10000: out.append(v); v += s
        return out


class _Self:
    """`self` in construct(): the scene's calls."""
    def __init__(self, sc, runner): self._sc, self._r = sc, runner

    def play(self, *a, **k):
        a = [self._r.tracker(x) if isinstance(x, _Animate) and isinstance(x._m, ValueTracker) else x for x in a]
        self._sc.play(*a, **k)

    def wait(self, *a, **k): self._sc.wait(*a, **k)
    def add_subcaption(self, *a, **k): self._sc.add_subcaption(*a, **k)
    def add(self, *ms): self._sc.add(*ms); self._sc.add_and_show(); return None
    def remove(self, *ms): self._sc.remove(*ms); self._sc.add_and_show(); return None
    def clear(self): self._sc.clear(); self._sc.add_and_show(flash=True)   # (a new page: flashed clean)
    def next_slide(self, *a, **k): self._sc.next_slide(*a, **k)
    next_section = next_slide
    def bring_to_front(self, *ms): self._sc.bring_to_front(*ms)
    def bring_to_back(self, *ms): self._sc.bring_to_back(*ms)

    @property
    def mobjects(self): return list(self._sc.mobs)

    @property
    def camera(self): return self


LIBRARY = {n: v for n, v in globals().items() if isinstance(v, type) and issubclass(v, (Mob, Animation))}
LIBRARY.update(dict(
    Vec=Vec, ORIGIN=ORIGIN, UP=UP, DOWN=DOWN, LEFT=LEFT, RIGHT=RIGHT, UL=UL, UR=UR, DL=DL, DR=DR, OUT=OUT, IN=IN,
    PI=math.pi, TAU=2 * math.pi, DEGREES=math.pi / 180, np=_NP, math=_NP, always_redraw=always_redraw,
    smooth=smooth, linear=linear, rush_into=rush_into, rush_from=rush_from, double_smooth=double_smooth,
    there_and_back=there_and_back, ease_in_out_sine=ease_in_out_sine, rate_functions=None,
    SMALL_BUFF=0.1, MED_SMALL_BUFF=0.25, MED_LARGE_BUFF=0.5, LARGE_BUFF=1.0, DEFAULT_STROKE_WIDTH=3,
    range=range, len=len, abs=abs, min=min, max=max, round=round, sum=sum, list=list, tuple=tuple, enumerate=enumerate,
    zip=zip, int=int, float=float, str=str, reversed=reversed, sorted=sorted, dict=dict, bool=bool,
))
for _c in COLORS: LIBRARY[_c] = _c
LIBRARY["rate_functions"] = type("rate_functions", (), dict(smooth=staticmethod(smooth), linear=staticmethod(linear),
                                                           there_and_back=staticmethod(there_and_back),
                                                           rush_into=staticmethod(rush_into), rush_from=staticmethod(rush_from),
                                                           double_smooth=staticmethod(double_smooth),
                                                           ease_in_out_sine=staticmethod(ease_in_out_sine)))
_OURS = (Mob, Animation, Vec, _NP, _Self, _Animate, type(LIBRARY["rate_functions"]))
_SAFE_METHODS = {list: {"append", "extend", "index", "count", "pop", "insert", "reverse"},
                 str: {"format", "join", "upper", "lower", "strip", "replace", "split", "startswith", "endswith"},
                 dict: {"get", "items", "keys", "values"}, tuple: {"index", "count"}}
_BIN = {ast.Add: lambda a, b: a + b, ast.Sub: lambda a, b: a - b, ast.Mult: lambda a, b: a * b,
        ast.Div: lambda a, b: a / b, ast.FloorDiv: lambda a, b: a // b, ast.Mod: lambda a, b: a % b,
        ast.Pow: lambda a, b: _pow(a, b)}
_CMP = {ast.Lt: lambda a, b: a < b, ast.LtE: lambda a, b: a <= b, ast.Gt: lambda a, b: a > b, ast.GtE: lambda a, b: a >= b,
        ast.Eq: lambda a, b: a == b, ast.NotEq: lambda a, b: a != b, ast.In: lambda a, b: a in b,
        ast.NotIn: lambda a, b: a not in b, ast.Is: lambda a, b: a is b, ast.IsNot: lambda a, b: a is not b}


def _pow(a, b):
    if isinstance(b, (int, float)) and abs(b) > 64 and isinstance(a, (int, float)) and abs(a) > 1:
        raise ScriptError("a power that large")
    return a ** b


class _Return(Exception):
    def __init__(self, v): self.v = v


class _Lambda:
    def __init__(self, r, node, env): self.r, self.node, self.env = r, node, env

    def __call__(self, *args):
        env = dict(self.env)
        for a, v in zip(self.node.args.args, args): env[a.arg] = v
        if isinstance(self.node, ast.Lambda): return self.r.expr(self.node.body, env)
        try:
            for st in self.node.body: self.r.stmt(st, env)
        except _Return as ret:
            return ret.v
        return None


class Runner:
    def __init__(self, scene):
        self.sc = scene
        self.steps = 0
        self.self_ = _Self(scene, self)
        self.env = dict(LIBRARY)
        self.env["self"] = self.self_

    def tracker(self, an):
        calls = an._calls
        tr = an._m
        if len(calls) == 1 and calls[0][0] in ("set_value", "increment_value"):
            v = calls[0][1][0]
            return _tracker_anim(tr, v if calls[0][0] == "set_value" else tr.value + v, **calls[0][2])
        raise ScriptError("a ValueTracker animates by .animate.set_value(v)")

    def run(self, source):
        self.steps = 0
        try: tree = ast.parse(source)
        except SyntaxError as e:
            self.sc.errors.append("line %s: %s" % (e.lineno, e.msg)); return
        body = tree.body
        for st in tree.body:   # (a whole ManimCE file: its Scene's construct)
            if isinstance(st, ast.ClassDef):
                for f in st.body:
                    if isinstance(f, ast.FunctionDef) and f.name == "construct": body = f.body
        env = self.env
        for st in body:
            if isinstance(st, (ast.Import, ast.ImportFrom, ast.ClassDef)): continue
            try:
                self.stmt(st, env)
            except _Return:
                break
            except ScriptError as e:
                self.sc.errors.append("line %d: %s" % (getattr(st, "lineno", 0), e))
                if str(e).startswith("the script ran too long"): break
            except Exception as e:   # (any mistake in a line: left out, said, the rest goes on)
                self.sc.errors.append("line %d: %s: %s" % (getattr(st, "lineno", 0), type(e).__name__, e))

    def tick(self):
        self.steps += 1
        if self.steps > STEP_BUDGET: raise ScriptError("the script ran too long (a step budget of %d)" % STEP_BUDGET)

    def stmt(self, st, env):
        self.tick()
        t = type(st)
        if t is ast.Expr: self.expr(st.value, env)
        elif t is ast.Assign:
            v = self.expr(st.value, env)
            for tg in st.targets: self.assign(tg, v, env)
        elif t is ast.AnnAssign:
            if st.value is not None: self.assign(st.target, self.expr(st.value, env), env)
        elif t is ast.AugAssign:
            cur = self.expr(st.target, env) if not isinstance(st.target, ast.Name) else env.get(st.target.id)
            self.assign(st.target, _BIN[type(st.op)](cur, self.expr(st.value, env)), env)
        elif t is ast.For:
            it = self.expr(st.iter, env)
            for i, v in enumerate(it):
                if i > 2000: raise ScriptError("a loop of more than 2000 turns")
                self.assign(st.target, v, env)
                for s in st.body: self.stmt(s, env)
        elif t is ast.If:
            for s in (st.body if self.expr(st.test, env) else st.orelse): self.stmt(s, env)
        elif t is ast.FunctionDef:
            env[st.name] = _Lambda(self, st, env)
        elif t is ast.Return:
            raise _Return(self.expr(st.value, env) if st.value is not None else None)
        elif t is ast.Pass: pass
        elif t in (ast.Import, ast.ImportFrom): pass
        else: raise ScriptError("%s is not part of a scene's language" % t.__name__)

    def assign(self, tg, v, env):
        if isinstance(tg, ast.Name): env[tg.id] = v; _name(v, tg.id)
        elif isinstance(tg, (ast.Tuple, ast.List)):
            vs = list(v)
            if len(vs) != len(tg.elts): raise ScriptError("%d names for %d values" % (len(tg.elts), len(vs)))
            for t, x in zip(tg.elts, vs): self.assign(t, x, env)
        elif isinstance(tg, ast.Attribute):
            obj = self.expr(tg.value, env)
            if not isinstance(obj, Mob) or tg.attr.startswith("_"): raise ScriptError("can't set %s" % tg.attr)
            obj.__dict__["user_" + tg.attr] = v
        elif isinstance(tg, ast.Subscript):
            obj = self.expr(tg.value, env)
            if not isinstance(obj, (list, dict)): raise ScriptError("can't set an item of that")
            obj[self.expr(tg.slice, env)] = v
        else: raise ScriptError("can't assign to that")

    def expr(self, e, env):
        self.tick()
        t = type(e)
        if t is ast.Constant: return e.value
        if t is ast.Name:
            if e.id in env: return env[e.id]
            raise ScriptError("%s is not known%s" % (e.id, _suggest(e.id, env)))
        if t is ast.Attribute:
            obj = self.expr(e.value, env)
            return self.attr(obj, e.attr)
        if t is ast.Call: return self.call(e, env)
        if t is ast.BinOp:
            a, b = self.expr(e.left, env), self.expr(e.right, env)
            if isinstance(a, list) and isinstance(b, (int, float)) and t is ast.BinOp and type(e.op) is ast.Mult and b > 10000:
                raise ScriptError("a list that long")
            return _BIN[type(e.op)](a, b)
        if t is ast.UnaryOp:
            v = self.expr(e.operand, env)
            return -v if isinstance(e.op, ast.USub) else (+v if isinstance(e.op, ast.UAdd) else (not v))
        if t is ast.BoolOp:
            if isinstance(e.op, ast.And):
                v = True
                for x in e.values:
                    v = self.expr(x, env)
                    if not v: return v
                return v
            v = False
            for x in e.values:
                v = self.expr(x, env)
                if v: return v
            return v
        if t is ast.Compare:
            a = self.expr(e.left, env)
            for op, c in zip(e.ops, e.comparators):
                b = self.expr(c, env)
                if not _CMP[type(op)](a, b): return False
                a = b
            return True
        if t is ast.IfExp: return self.expr(e.body, env) if self.expr(e.test, env) else self.expr(e.orelse, env)
        if t in (ast.List, ast.Tuple):
            out = []
            for x in e.elts:
                if isinstance(x, ast.Starred): out.extend(self.expr(x.value, env))
                else: out.append(self.expr(x, env))
            return out if t is ast.List else tuple(out)
        if t is ast.Dict: return {self.expr(k, env): self.expr(v, env) for k, v in zip(e.keys, e.values)}
        if t is ast.Subscript:
            obj = self.expr(e.value, env)
            if isinstance(e.slice, ast.Slice):
                s = slice(*(self.expr(x, env) if x is not None else None for x in (e.slice.lower, e.slice.upper, e.slice.step)))
                return obj[s]
            return obj[self.expr(e.slice, env)]
        if t is ast.Lambda: return _Lambda(self, e, env)
        if t in (ast.ListComp, ast.GeneratorExp): return self.comp(e, env)
        if t is ast.JoinedStr:
            return "".join(str(self.expr(v.value, env)) if isinstance(v, ast.FormattedValue) else str(v.value) for v in e.values)
        if t is ast.FormattedValue: return str(self.expr(e.value, env))
        raise ScriptError("%s is not part of a scene's language" % t.__name__)

    def comp(self, e, env):
        out = []

        def go(i, env2):
            if i == len(e.generators):
                if len(out) > 5000: raise ScriptError("a list of more than 5000")
                out.append(self.expr(e.elt, env2)); return
            g = e.generators[i]
            for v in self.expr(g.iter, env2):
                env3 = dict(env2)
                self.assign(g.target, v, env3)
                if all(self.expr(c, env3) for c in g.ifs): go(i + 1, env3)
        go(0, env)
        return out

    def attr(self, obj, name):
        if name.startswith("_"): raise ScriptError("%s is not open to scripts" % name)
        if isinstance(obj, _OURS) or (isinstance(obj, type) and obj in (_NP,)):
            if isinstance(obj, Mob) and "user_" + name in obj.__dict__: return obj.__dict__["user_" + name]
            if not hasattr(obj, name): raise ScriptError("%s has no %s%s" % (type(obj).__name__, name, _suggest(name, dir(obj))))
            return getattr(obj, name)
        for typ, ok in _SAFE_METHODS.items():
            if isinstance(obj, typ) and name in ok: return getattr(obj, name)
        if isinstance(obj, Vec) and name in ("x", "y"): return obj[0 if name == "x" else 1]
        raise ScriptError("%s of a %s is not open to scripts" % (name, type(obj).__name__))

    def call(self, e, env):
        f = self.expr(e.func, env)
        args = []
        for a in e.args:
            if isinstance(a, ast.Starred): args.extend(self.expr(a.value, env))
            else: args.append(self.expr(a, env))
        kw = {}
        for k in e.keywords:
            if k.arg is None: kw.update(self.expr(k.value, env))
            else: kw[k.arg] = self.expr(k.value, env)
        if not callable(f): raise ScriptError("%r is not something to call" % (f,))
        allowed = isinstance(f, (_Lambda, type)) or getattr(f, "__self__", None) is not None or f in LIBRARY.values() \
            or getattr(f, "__module__", None) in (__name__, "math", None) or f in (abs, min, max, round, sum, len)
        if not allowed: raise ScriptError("that call is not open to scripts")
        if isinstance(f, type) and not (f in LIBRARY.values()):
            raise ScriptError("%s is not open to scripts" % f.__name__)
        try:
            return f(*args, **kw)
        except TypeError as ex:
            raise ScriptError(str(ex).replace("__init__() ", ""))


def _name(v, n):
    if isinstance(v, Mob) and not v.name: v.name = n


def _suggest(n, names):
    import difflib
    m = difflib.get_close_matches(n, [x for x in names if isinstance(x, str) and not x.startswith("_")], 1, 0.75)
    return "; did you mean %s?" % m[0] if m else ""

# ---------------------------------------------------------------- drawing a frame with slate's Draw

def draw_frame(d, fr, box, debug=False, only=None):
    """FR in the design-unit box (x, y, w, h): the scene's 8 units across its width, its centre in the middle.
    ONLY (scene units x0, y0, x1, y1): just the shapes that touch it (a frame refreshed in that box alone)."""
    x, y, w, h = box
    u = w / FRAME_W
    cx, cy = x + w / 2, y + h / 2
    if only: o0, o1, o2, o3 = only[0] - 0.15, only[1] - 0.15, only[2] + 0.15, only[3] + 0.15
    for poly, g, bb in fr.fills:
        if only and (bb[2] < o0 or bb[0] > o2 or bb[3] < o1 or bb[1] > o3): continue
        xy = []
        for p in poly: xy.append(round(cx + p[0] * u, 2)); xy.append(round(cy - p[1] * u, 2))
        d.polygon(xy, g)
    for pts, sw, g, bb in fr.strokes:
        if only and (bb[2] < o0 or bb[0] > o2 or bb[3] < o1 or bb[1] > o3): continue
        t = max(1.0, sw * 0.8)
        for a, b in zip(pts, pts[1:]):
            d.line(round(cx + a[0] * u, 2), round(cy - a[1] * u, 2), round(cx + b[0] * u, 2), round(cy - b[1] * u, 2), t, g)
    if debug and fr.dirty:
        x0, y0, x1, y1 = fr.dirty
        d.dashed_line(cx + x0 * u, cy - y0 * u, cx + x1 * u, cy - y0 * u, 1, 6, 0x88)
        d.dashed_line(cx + x0 * u, cy - y1 * u, cx + x1 * u, cy - y1 * u, 1, 6, 0x88)
        d.dashed_line(cx + x0 * u, cy - y0 * u, cx + x0 * u, cy - y1 * u, 1, 6, 0x88)
        d.dashed_line(cx + x1 * u, cy - y0 * u, cx + x1 * u, cy - y1 * u, 1, 6, 0x88)


def still(*mobs):
    """MOBS as they stand, as one frame (a picture: a choice's math, a lesson's card)."""
    items = []
    for m in mobs:
        items += [Item(x.paths, x.stroke_g, x.stroke_w, x.stroke_o, x.fill_g, x.fill_o) for x in m.leaves()]
    return _render(items)


def draw_fit(d, fr, box, max_u=None, align=0):
    """FR drawn to fit BOX (x, y, w, h) with its own bounds, centred (ALIGN -1: at the left), never larger than MAX_U
    design units a scene unit (the board's own is DW / 8 ≈ 95)."""
    b = _bounds(fr)
    if not b: return
    x, y, w, h = box
    bw, bh = max(1e-6, b[2] - b[0]), max(1e-6, b[3] - b[1])
    u = min(w / bw, h / bh, max_u or 1e9)
    ox = x + (w - bw * u) / 2 if align == 0 else x
    ox -= b[0] * u
    oy = y + (h - bh * u) / 2 + b[3] * u
    _draw_at(d, fr, u, ox, oy)


def _draw_at(d, fr, u, ox, oy, only=None):
    if only: o0, o1, o2, o3 = only[0] - 0.15, only[1] - 0.15, only[2] + 0.15, only[3] + 0.15
    for poly, g, bb in fr.fills:
        if only and (bb[2] < o0 or bb[0] > o2 or bb[3] < o1 or bb[1] > o3): continue
        xy = []
        for p in poly: xy.append(round(ox + p[0] * u, 2)); xy.append(round(oy - p[1] * u, 2))
        d.polygon(xy, g)
    for pts, sw, g, bb in fr.strokes:
        if only and (bb[2] < o0 or bb[0] > o2 or bb[3] < o1 or bb[1] > o3): continue
        t = max(1.0, sw * 0.8 * min(1.0, u / 90))
        for a, b in zip(pts, pts[1:]):
            d.line(round(ox + a[0] * u, 2), round(oy - a[1] * u, 2), round(ox + b[0] * u, 2), round(oy - b[1] * u, 2), t, g)


# ---------------------------------------------------------------- frames kept (a scene made once)

_ENGINE = None


def frames_key(code, aspect):
    """The name a scene's frames are kept under: its code, the board's shape, this engine (scene.py itself), texd's
    build and Python's version (marshal's format is Python's own). Any of them changed: made again."""
    global _ENGINE
    if _ENGINE is None:
        with open(os.path.abspath(__file__), "rb") as f: _ENGINE = hashlib.sha1(f.read()).hexdigest()[:12]
    t = texd_path()
    try: tx = os.path.getsize(t) if t else 0
    except OSError: tx = 0
    k = "%s\n%.6f\n%d\n%s\n%s" % (_ENGINE, aspect, tx, sys.version_info[:2], code)
    return hashlib.sha1(k.encode()).hexdigest()[:20]


def save_frames(frames, path):
    """FRAMES into PATH (marshal, zlib: a lesson's ~90 frames are ~30 KB), written whole or not at all."""
    rows = [(f.fills, f.strokes, f.dirty, f.hold, f.play, f.caption, f.pause, f.flash) for f in frames]
    tmp = path + ".tmp"
    with open(tmp, "wb") as f: f.write(zlib.compress(marshal.dumps((1, rows)), 1))
    os.replace(tmp, path)


def load_frames(path):
    """The frames save_frames kept in PATH; None when there are none (or they can't be read)."""
    try:
        with open(path, "rb") as f: v, rows = marshal.loads(zlib.decompress(f.read()))
    except (OSError, ValueError, EOFError, TypeError, zlib.error): return None
    if v != 1: return None
    out = []
    for fills, strokes, dirty, hold, play, caption, pause, flash in rows:
        fr = Frame()
        fr.fills, fr.strokes, fr.dirty, fr.hold, fr.play, fr.caption, fr.pause, fr.flash = \
            fills, strokes, dirty, hold, play, caption, pause, flash
        out.append(fr)
    return out or None


def frame_json(fr, digits=3):
    """A frame as JSON-ready lists (a lesson's card picture, kept in a file)."""
    r = lambda pts: [round(c, digits) for p in pts for c in p]
    return {"fills": [[r(p), g] for p, g, _b in fr.fills], "strokes": [[r(p), w, g] for p, w, g, _b in fr.strokes]}


def frame_from_json(j):
    fr = Frame()
    for flat, g in j.get("fills", []):
        pts = list(zip(flat[0::2], flat[1::2]))
        if len(pts) >= 3: fr.fills.append((pts, g, _bb(pts)))
    for flat, w, g in j.get("strokes", []):
        pts = list(zip(flat[0::2], flat[1::2]))
        if len(pts) >= 2: fr.strokes.append((pts, w, g, _bb(pts)))
    return fr


def frame_ops(fr):
    """How many ops and points a frame sends (the cost of drawing it)."""
    pts = sum(len(p) for p, _g, _b in fr.fills) + sum(len(p) for p, _w, _g, _b in fr.strokes)
    ops = len(fr.fills) + sum(len(p) - 1 for p, _w, _g, _b in fr.strokes)
    return ops, pts
