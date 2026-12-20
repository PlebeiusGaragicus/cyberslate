"""
scene_geom.py — vectors, cubic Bézier path utilities, e-ink greys, Mob/VGroup base classes, and geometric shapes.
"""
import math
import re
import sys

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
        sc_mod = sys.modules.get("scene")
        fh = sc_mod.Scene.frame_h if sc_mod is not None and hasattr(sc_mod, "Scene") else FRAME_W
        hw, hh = FRAME_W / 2, fh / 2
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

    def get_tex(self, *tex, buff=0.15, **kw):
        from scene_tex import MathTex
        return MathTex(*tex, **kw).next_to(self, self.direction, buff)

    def get_text(self, *text, buff=0.15, **kw):
        from scene_tex import Tex
        return Tex(*text, **kw).next_to(self, self.direction, buff)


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

