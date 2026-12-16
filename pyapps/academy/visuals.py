"""visuals.py — STEM worked examples, faded completion, and ManimCE (`scene.py`) diagram bridge for the Academy.

Implements Sweller's worked-example effect (worked example -> faded completion -> independent practice) and bridges
CyberSlate's AST-whitelisted `py/scene.py` (+ `cyberslate-texd` MathJax 4) into Academy's paginated lesson player and
compiler validation pipeline.
"""
import os
import sys
from typing import Any

HERE = os.path.dirname(os.path.abspath(__file__))
PY_DIR = os.path.abspath(os.path.join(HERE, "..", "..", "py"))
if PY_DIR not in sys.path and os.path.isdir(PY_DIR):
    sys.path.insert(0, PY_DIR)

_scene_mod: Any = None
_scene_loaded = False


def _get_scene() -> Any:
    """Lazy-load `scene.py` only when a diagram is actually rendered or drawn."""
    global _scene_mod, _scene_loaded
    if not _scene_loaded:
        _scene_loaded = True
        try:
            import scene as _s
            _scene_mod = _s
        except Exception:
            _scene_mod = None
    return _scene_mod


def _ensure_texd_env() -> None:
    """Ensure scene.py finds cyberslate-texd in the Academy's folder, cyberslate/py, or the Mac host build."""
    sc_mod = _get_scene()
    if sc_mod is None or sc_mod.texd_path():
        return
    for cand in (
        os.path.join(HERE, "texd"),
        os.path.abspath(os.path.join(HERE, "..", "..", "..", ".build", "cyberslate", "cyberslate-texd")),
        os.path.abspath(os.path.join(HERE, "..", "..", ".build", "cyberslate", "cyberslate-texd")),
    ):
        if os.path.isfile(cand) and os.access(cand, os.X_OK):
            os.environ["SCENE_TEXD"] = cand
            return


def load_cached_scene(code: str, aspect: float = 0.44, cache_dir: str = "") -> Any:
    """Return cached final Frame for CODE if already on disk, else None (never runs scene.py)."""
    if not code or not cache_dir:
        return None
    sc_mod = _get_scene()
    if sc_mod is None:
        return None
    try:
        path = os.path.join(cache_dir, sc_mod.frames_key(code.strip(), aspect) + ".frames")
        frames = sc_mod.load_frames(path)
        return frames[-1] if frames else None
    except Exception:
        return None


def render_scene(
    code: str,
    aspect: float = 0.44,
    cache_dir: str = "",
    prebaked: "dict | None" = None,
) -> "tuple[Any, list[str]]":
    """Render a ManimCE-style `scene.py` snippet to its final static Frame (cached on disk when cache_dir is set)."""
    sc_mod = _get_scene()
    if sc_mod is None:
        return None, ["scene engine unavailable"]
    if prebaked and isinstance(prebaked, dict) and (prebaked.get("fills") or prebaked.get("strokes")):
        try:
            return sc_mod.frame_from_json(prebaked), []
        except Exception:
            pass
    src = (code or "").strip()
    if not src:
        return None, ["empty scene"]
    _ensure_texd_env()
    path = ""
    if cache_dir:
        try:
            os.makedirs(cache_dir, exist_ok=True)
            path = os.path.join(cache_dir, sc_mod.frames_key(src, aspect) + ".frames")
            frames = sc_mod.load_frames(path)
            if frames:
                return frames[-1], []
        except Exception:
            path = ""
    try:
        sc = sc_mod.Scene(aspect=aspect)
        sc.run(src)
        if sc.errors:
            return None, list(sc.errors)
        if not sc.frames:
            return None, ["scene produced no frames"]
        fr = sc.frames[-1]
        if not fr.fills and not fr.strokes:
            return None, ["scene drew nothing"]
        if path:
            try:
                sc_mod.save_frames([fr], path)
            except OSError:
                pass
        return fr, []
    except Exception as e:
        return None, [str(e)]


def validate_scene(code: str, aspect: float = 0.44) -> "tuple[bool, list[str], Any]":
    """Run CODE in-memory via `scene.py` to verify syntax, AST whitelist, geometry, and layout."""
    sc_mod = _get_scene()
    if sc_mod is None:
        return False, ["scene engine unavailable"], None
    src = (code or "").strip()
    if not src:
        return False, ["scene code is empty"], None
    _ensure_texd_env()
    try:
        sc = sc_mod.Scene(aspect=aspect)
        sc.run(src)
        if sc.errors:
            return False, list(sc.errors[:4]), None
        if not sc.frames:
            return False, ["scene produced no frames"], None
        fr = sc.frames[-1]
        if not fr.fills and not fr.strokes:
            return False, ["scene drew zero shapes (add mobjects with self.add(...))"], None
        over, _off = sc.problems()
        errs: "list[str]" = []
        if over:
            errs.append("overlapping labels: " + ", ".join(over[:3]))
        return (len(errs) == 0), errs, fr
    except Exception as e:
        return False, [str(e)], None


def draw_scene_frame(d: Any, fr: Any, box: "tuple[float, float, float, float]", max_u: "float | None" = None) -> None:
    """Draw a rendered scene Frame into BOX (x, y, w, h) using `scene.draw_fit`."""
    if fr is not None:
        sc_mod = _get_scene()
        if sc_mod is not None:
            sc_mod.draw_fit(d, fr, box, max_u=max_u)


def frame_to_json(fr: Any) -> "dict | None":
    if fr is not None:
        sc_mod = _get_scene()
        if sc_mod is not None:
            return sc_mod.frame_json(fr)
    return None


def check_worked_example(we: Any, where: str = "worked_example") -> "list[str]":
    """Deterministic validation of a typed `worked_example` step dict."""
    if not isinstance(we, dict):
        return ["%s must be a JSON object" % where]
    faults: "list[str]" = []
    if not isinstance(we.get("problem"), str) or not we["problem"].strip():
        faults.append("%s lacks a non-empty 'problem'" % where)
    steps = we.get("steps")
    if not isinstance(steps, list) or len(steps) < 2 or len(steps) > 6:
        faults.append("%s 'steps' must have 2 to 6 items" % where)
    else:
        for idx, st in enumerate(steps, 1):
            if not isinstance(st, dict):
                faults.append("%s step %d must be an object" % (where, idx)); continue
            if not isinstance(st.get("math"), str) or not st["math"].strip():
                faults.append("%s step %d lacks 'math' (the action/equation)" % (where, idx))
            if not isinstance(st.get("why"), str) or not st["why"].strip():
                faults.append("%s step %d lacks 'why' (the plain-English justification)" % (where, idx))
    ff = we.get("faded_from")
    if ff is not None:
        if not isinstance(ff, int) or isinstance(ff, bool) or not isinstance(steps, list) or ff < 2 or ff > len(steps):
            faults.append("%s 'faded_from' (%r) must be an integer between 2 and len(steps)" % (where, ff))
    return faults


def effective_fade_at(we: dict, mode: str, revealed: bool = False, answered: bool = False) -> "int | None":
    """Return 1-based step index where faded completion begins, or None if all steps should be visible."""
    if not isinstance(we, dict):
        return None
    if mode == "explore" or revealed or answered:
        return None
    ff = we.get("faded_from")
    steps = we.get("steps") or []
    if isinstance(ff, int) and 2 <= ff <= len(steps):
        return ff
    return None


def worked_example_speech(we: dict, fade_at: "int | None" = None) -> str:
    """Build natural spoken narration for a worked example, stopping cleanly before any faded step."""
    if not isinstance(we, dict):
        return ""
    parts: "list[str]" = []
    prob = " ".join(str(we.get("problem") or "").split())
    if prob:
        parts.append("Let's work through this problem: " + prob)
    steps = we.get("steps") or []
    for idx, st in enumerate(steps, 1):
        if fade_at is not None and idx >= fade_at:
            parts.append("Now it's your turn to complete step %d." % idx)
            break
        lbl = str(st.get("label") or ("Step %d" % idx)).strip().rstrip(":.")
        math_s = " ".join(str(st.get("math") or "").split()).rstrip(".")
        why_s = " ".join(str(st.get("why") or "").split())
        if math_s and why_s:
            parts.append("%s: %s. %s" % (lbl, math_s, why_s))
        elif math_s:
            parts.append("%s: %s." % (lbl, math_s))
        elif why_s:
            parts.append("%s: %s" % (lbl, why_s))
    return " ".join(parts)


def worked_example_summary(we: dict, fade_at: "int | None" = None) -> str:
    """Compact text representation for Talk's system prompt so the tutor knows exact step numbers & justifications."""
    if not isinstance(we, dict):
        return ""
    lines = ["Problem: %s" % (we.get("problem") or "")]
    for idx, st in enumerate(we.get("steps") or [], 1):
        lbl = st.get("label") or ("Step %d" % idx)
        if fade_at is not None and idx >= fade_at:
            lines.append("  %s [STUDENT MUST COMPLETE — target: %s | reason: %s]" % (
                lbl, st.get("math", ""), st.get("why", "")))
        else:
            lines.append("  %s (given): %s — %s" % (lbl, st.get("math", ""), st.get("why", "")))
    return "\n".join(lines)


def make_zoom_screen(kit_mod: Any, slate_mod: Any):
    """Build the SceneZoomScreen class bound to kit & slate (avoids importing slate during offline bookmaker runs)."""
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, SANS, WHITE = (
        slate_mod.BLACK, slate_mod.BOLD, slate_mod.CENTRE, slate_mod.DARK, slate_mod.DH, slate_mod.DW,
        slate_mod.GRAY, slate_mod.HEADER_H, slate_mod.LEFT, slate_mod.LIGHT, slate_mod.MARGIN,
        slate_mod.SANS, slate_mod.WHITE,
    )
    W = DW - 2 * MARGIN

    class SceneZoomScreen(kit_mod.KitScreen):
        name = "academy_scene_zoom"

        def __init__(self, app: Any, title: str, frame: Any, caption: str = "") -> None:
            super().__init__(app)
            self.title = title or "Diagram"
            self.frame = frame
            self.caption = caption

        def draw(self, d: Any) -> None:
            d.clear(WHITE)
            d.header(self.title)
            cap_h = 110.0 if self.caption else 30.0
            by = HEADER_H + 22.0
            bh = DH - by - cap_h - 24.0
            d.round_rect(MARGIN, by, W, bh, 18, WHITE)
            d.round_frame(MARGIN, by, W, bh, 18, 2, LIGHT)
            if self.frame is not None:
                draw_scene_frame(d, self.frame, (MARGIN + 18, by + 18, W - 36, bh - 36))
            else:
                d.text_box(BOLD, 11, MARGIN, by, W, bh, CENTRE, GRAY, "Diagram unavailable")
            if self.caption:
                d.text_wrap(SANS, 9.5, MARGIN + 6, by + bh + 16, W - 12, 3, 0, LEFT, DARK, self.caption)

        def tap(self, hot: int, e: Any) -> None:
            return

    return SceneZoomScreen
