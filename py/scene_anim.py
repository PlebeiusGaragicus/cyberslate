"""
scene_anim.py — easing functions and Manim-style Animation classes (Create, Write, Fade, Grow, Transform, Indicate, groups).
"""
import math

from scene_geom import (
    FPS, FRAME_W, INK, DARK, GREY, LIGHT, PAPER, STEP_BUDGET, Vec, vec, ORIGIN, UP, DOWN, LEFT,
    RIGHT, UL, UR, DL, DR, OUT, IN, _lerp, _lp, _line_seg, _split, _bez, _seg_len, _flatten,
    _partial, _map_paths, _align_sub, _null_sub, _align_paths, _paths_centre, _lerp_paths,
    _arc_paths, _poly_paths, _smooth_paths, COLORS, grey_of, Color, Mob, VMobject, VGroup, Group,
    _Animate, Dot, Circle, Ellipse, Arc, Line, DashedLine, Arrow, Vector, DoubleArrow, Polygon,
    Triangle, Rectangle, Square, RoundedRectangle, SurroundingRectangle, BackgroundRectangle,
    Cross, Brace, ParametricFunction,
)
from scene_tex import MathTex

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


class _SetValue(Animation):
    pass


def _tracker_anim(tr, v1, **kw):
    a = Animation(tr, **kw)
    a._v0, a._v1 = tr.value, float(v1)
    a.items = lambda al: []
    a.covers = lambda: []
    a.finish = lambda scene: tr.set_value(v1)
    return a

