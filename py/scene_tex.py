"""
scene_tex.py — MathJax/texd TeX rendering (MathTex, Tex, Text, Matrix) and coordinate systems (NumberLine, Axes, NumberPlane, ValueTracker).
"""
import json
import math
import os
import re
import sys
import time

from scene_geom import (
    FPS, FRAME_W, INK, DARK, GREY, LIGHT, PAPER, STEP_BUDGET, Vec, vec, ORIGIN, UP, DOWN, LEFT,
    RIGHT, UL, UR, DL, DR, OUT, IN, _lerp, _lp, _line_seg, _split, _bez, _seg_len, _flatten,
    _partial, _map_paths, _align_sub, _null_sub, _align_paths, _paths_centre, _lerp_paths,
    _arc_paths, _poly_paths, _smooth_paths, COLORS, grey_of, Color, Mob, VMobject, VGroup, Group,
    _Animate, Dot, Circle, Ellipse, Arc, Line, DashedLine, Arrow, Vector, DoubleArrow, Polygon,
    Triangle, Rectangle, Square, RoundedRectangle, SurroundingRectangle, BackgroundRectangle,
    Cross, Brace, ParametricFunction,
)

# ---------------------------------------------------------------- TeX (texd: MathJax 4 in QuickJS)

def texd_path():
    """Where cyberslate-texd is: SCENE_TEXD; `texd` in the app's own folder (the cwd: on the Kindle a core app's copy, put
    there by the deploy, as the app's jail sees no other bin/); beside this file; the Mac's host build
    (.build/cyberslate/cyberslate-texd beside the repo, tools/build-texd.sh). "" when none runs here."""
    here = os.path.dirname(os.path.realpath(__file__))
    for p in (os.environ.get("SCENE_TEXD", ""), os.path.join(os.getcwd(), "texd"), os.path.join(here, "texd"),
              os.path.join(here, "..", "..", ".build", "cyberslate", "cyberslate-texd"), os.path.join(here, "..", "..", ".build", "scene", "texd-mac")):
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
            import subprocess
            exe = texd_path()
            if not exe: raise ValueError("TeX: no texd here (cyberslate-texd: tools/build-texd.sh)")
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
    import xml.etree.ElementTree as ET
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

