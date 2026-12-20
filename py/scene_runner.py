"""
scene_runner.py — AST-whitelisted sandboxed interpreter for Manim-style scene scripts (no exec/import).
"""
import ast
import math

from scene_geom import (
    FPS, FRAME_W, INK, DARK, GREY, LIGHT, PAPER, STEP_BUDGET, Vec, vec, ORIGIN, UP, DOWN, LEFT,
    RIGHT, UL, UR, DL, DR, OUT, IN, COLORS, grey_of, Color, Mob, VMobject, VGroup, Group, Dot,
    Circle, Ellipse, Arc, Line, DashedLine, Arrow, Vector, DoubleArrow, Polygon, Triangle,
    Rectangle, Square, RoundedRectangle, SurroundingRectangle, BackgroundRectangle, Cross, Brace,
    ParametricFunction, _Animate,
)
from scene_tex import (
    texd_path, MathTex, Tex, Text, Paragraph, Title, MarkupText, DecimalNumber, Integer, Matrix,
    NumberLine, Axes, NumberPlane, ValueTracker, always_redraw,
)
from scene_anim import (
    smooth, linear, rush_into, rush_from, double_smooth, there_and_back, ease_in_out_sine, Item,
    Animation, Wait, Create, ShowCreation, Uncreate, Write, DrawBorderThenFill,
    AddTextLetterByLetter, Unwrite, FadeIn, FadeOut, GrowFromCenter, GrowFromPoint, GrowFromEdge,
    GrowArrow, SpinInFromNothing, Transform, ReplacementTransform, TransformFromCopy,
    ClockwiseTransform, CounterclockwiseTransform, MoveToTarget, FadeTransform,
    TransformMatchingTex, TransformMatchingShapes, Indicate, Circumscribe, Flash, FocusOn,
    ApplyWave, Wiggle, ShowPassingFlash, MoveAlongPath, AnimationGroup, LaggedStart, Succession,
    _tracker_anim,
)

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
            or getattr(f, "__module__", None) in (__name__, "scene", "scene_geom", "scene_tex", "scene_anim", "math", None) or f in (abs, min, max, round, sum, len)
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

