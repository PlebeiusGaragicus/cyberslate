"""
scene.py — manim-style scenes on the slate.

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
from scene_tex import (
    texd_path, _Texd, _NUM, _svg_path, _matrix, _mul, _tex_glyphs, MathTex, Tex, Text, Paragraph,
    Title, MarkupText, DecimalNumber, Integer, Matrix, NumberLine, _numtex, Axes, NumberPlane,
    ValueTracker, always_redraw,
)
from scene_anim import (
    smooth, linear, rush_into, rush_from, double_smooth, there_and_back, ease_in_out_sine, Item,
    _items, Animation, Wait, Create, ShowCreation, Uncreate, Write, DrawBorderThenFill,
    AddTextLetterByLetter, Unwrite, FadeIn, FadeOut, GrowFromCenter, GrowFromPoint, GrowFromEdge,
    GrowArrow, SpinInFromNothing, _pair_leaves, _shrunk, Transform, ReplacementTransform,
    TransformFromCopy, ClockwiseTransform, CounterclockwiseTransform, MoveToTarget, FadeTransform,
    TransformMatchingTex, TransformMatchingShapes, Indicate, Circumscribe, Flash, FocusOn,
    ApplyWave, Wiggle, ShowPassingFlash, MoveAlongPath, AnimationGroup, LaggedStart, Succession,
    _flat, _SetValue, _tracker_anim,
)
from scene_runner import (
    ScriptError, _NP, _Self, LIBRARY, _OURS, _SAFE_METHODS, _BIN, _CMP, _pow, _Return, _Lambda,
    Runner, _name, _suggest,
)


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
    to B, and nothing more, so caption changes, add(), and always_redraw plays refresh only what changed rather than
    the whole board. None: nothing changed."""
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


# ---------------------------------------------------------------- drawing a frame with slate's Draw

def draw_frame(d, fr, box, debug=False, only=None):
    """FR in the design-unit box (x, y, w, h): fitted uniformly inside BOX, its centre in the middle.
    ONLY (scene units x0, y0, x1, y1): just the shapes that touch it (a frame refreshed in that box alone)."""
    x, y, w, h = box
    u = min(w / FRAME_W, h / max(1e-6, Scene.frame_h))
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
    import hashlib
    global _ENGINE
    if _ENGINE is None:
        h = hashlib.sha1()
        d = os.path.dirname(os.path.abspath(__file__))
        for fn in ("scene.py", "scene_geom.py", "scene_tex.py", "scene_anim.py", "scene_runner.py"):
            with open(os.path.join(d, fn), "rb") as f: h.update(f.read())
        _ENGINE = h.hexdigest()[:12]
    t = texd_path()
    try: tx = os.path.getsize(t) if t else 0
    except OSError: tx = 0
    k = "%s\n%.6f\n%d\n%s\n%s" % (_ENGINE, aspect, tx, sys.version_info[:2], code)
    return hashlib.sha1(k.encode()).hexdigest()[:20]


def save_frames(frames, path):
    """FRAMES into PATH (marshal, zlib: a lesson's ~90 frames are ~30 KB), written whole or not at all."""
    import marshal, zlib
    rows = [(f.fills, f.strokes, f.dirty, f.hold, f.play, f.caption, f.pause, f.flash) for f in frames]
    tmp = path + ".tmp"
    with open(tmp, "wb") as f: f.write(zlib.compress(marshal.dumps((1, rows)), 1))
    os.replace(tmp, path)


def load_frames(path):
    """The frames save_frames kept in PATH; None when there are none (or they can't be read)."""
    import marshal, zlib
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
