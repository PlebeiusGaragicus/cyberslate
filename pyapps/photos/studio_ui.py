"""
studio_ui.py — CyberSlate Images Studio v2 screens:
  - CreateScreen: streamlined voice + live vector sketch composer (Idea card w/ Speak/Done +
    Live Sketch card w/ Loose|Medium toggle + Assets strip w/ per-asset scene notes +
    Style & Aspect cards + `[ n varieties ▾ ] × [ m seeds ▾ ] = n·m [ Queue ]` bar).
    Qwen4 ALWAYS rewrites ideas behind the scenes and auto-picks the best model by default.
  - OptionsScreen: hides rare controls (Model: Auto or override, Fast Draft vs Full, Canvas,
    and only the advanced hyperparameters supported by the selected model).
  - BatchScreen: prompt-grouped strips (Group 1, Group 2, Group 3...), per-group `+ Seeds`,
    group header `›` -> GroupGridScreen (full 3-col grid + compiled prompt viewer),
    header `Edit` -> restores every batch variable into CreateScreen, and bottom
    `+ Add Prompt Varieties` -> AddVarietiesScreen (Qwen4 steering note + n×m Queue bar).
  - StylePickerScreen, AspectPickerScreen, AssetPickerScreen, TagAssetScreen, PromptEditScreen.
"""
import math
import os
import time

import kit
import sketch_ui
import slate
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, PALE, PG_POP,
                   RD_FAST, RD_FLASH, RD_FULL, RD_QUIET, RIGHT, SANS, SEMI, SERIF, WHITE, Screen, log)

HOT_RIGHT = 900
PAGER_Y = DH - 74

DEFAULT_TEMPLATES = [
    {"id": "freeform", "label": "Freeform", "short": "Any picture from words", "width": 768, "height": 1024, "count": 6, "asset_kind": "", "needs_refs": False},
    {"id": "character_sheet", "label": "Character Sheet", "short": "Multi-view turnaround", "width": 1344, "height": 768, "count": 6, "asset_kind": "character", "needs_refs": False},
    {"id": "location", "label": "Location / Set", "short": "Empty scene plate", "width": 1024, "height": 768, "count": 6, "asset_kind": "scene", "needs_refs": False},
    {"id": "prop", "label": "Prop / Object", "short": "Isolated hero object", "width": 1024, "height": 1024, "count": 6, "asset_kind": "prop", "needs_refs": False},
    {"id": "scene_compose", "label": "Compose Scene", "short": "Combine tagged assets", "width": 1024, "height": 768, "count": 6, "asset_kind": "", "needs_refs": True},
    {"id": "portrait", "label": "Portrait", "short": "Character study", "width": 768, "height": 1024, "count": 6, "asset_kind": "character", "needs_refs": False},
]

DEFAULT_STYLES = [
    {"id": "none", "label": "No Style", "short": "Follow your words", "color": True, "has_sample": False},
    {"id": "photo_color", "label": "35mm Color", "short": "Natural color film", "color": True, "has_sample": True},
    {"id": "cinematic", "label": "Cinematic", "short": "Atmospheric film still", "color": True, "has_sample": True},
    {"id": "concept", "label": "Concept Art", "short": "Painterly illustration", "color": True, "has_sample": True},
    {"id": "watercolor", "label": "Watercolor", "short": "Ink & color washes", "color": True, "has_sample": True},
    {"id": "oil", "label": "Oil Painting", "short": "Classic rich brushwork", "color": True, "has_sample": True},
    {"id": "anime", "label": "Anime / Cel", "short": "Crisp line & cel color", "color": True, "has_sample": True},
    {"id": "crayon", "label": "Wax Crayon", "short": "Vibrant storybook crayon", "color": True, "has_sample": True},
    {"id": "colored_pencil", "label": "Colored Pencil", "short": "Warm hatched sketch", "color": True, "has_sample": True},
    {"id": "photo_bw", "label": "B&W 35mm", "short": "Grainy monochrome", "color": False, "has_sample": True},
    {"id": "charcoal", "label": "Charcoal", "short": "Loose charcoal sketch", "color": False, "has_sample": True},
    {"id": "inkwash", "label": "Ink Wash", "short": "Bold brush & sumi", "color": False, "has_sample": True},
    {"id": "woodcut", "label": "Woodcut", "short": "Bold carved relief", "color": False, "has_sample": True},
]

ASPECTS = [
    ("9:16", 640, 1152),
    ("2:3", 704, 1056),
    ("3:4", 768, 1024),
    ("1:1", 1024, 1024),
    ("4:3", 1024, 768),
    ("3:2", 1152, 768),
    ("16:9", 1344, 768),
    ("21:9", 1472, 640),
]

ATTEMPT_CHOICES = [1, 2, 3, 4, 6]
VARIETY_CHOICES = [1, 2, 3, 4, 6, 8]
SEED_CHOICES = [1, 2, 3, 4, 6, 8, 12, 16]
MORE_SEED_CHOICES = [1, 2, 4, 8]
ASSET_KINDS = [("", "None"), ("character", "Character"), ("scene", "Scene"), ("prop", "Prop"), ("style", "Style")]

ENGINE_LABELS = {
    "auto": "Auto (Qwen picks)",
    "qwen-image-2.1": "Qwen 2.1",
    "qwen-image-2.1-turbo": "Qwen Turbo",
    "flux3-klein": "FLUX Klein",
    "compare_all": "Compare All 5",
}


def engine_label(eid):
    return ENGINE_LABELS.get(eid or "auto", eid or "Auto")


def aspect_label(w, h):
    if not w or not h:
        return "3:4"
    r = float(w) / float(h)
    for lab, pw, ph in ASPECTS:
        if abs(r - (float(pw) / float(ph))) <= 0.045:
            return lab
    g = math.gcd(int(w), int(h)) or 1
    rw, rh = int(w) // g, int(h) // g
    if rw <= 24 and rh <= 24:
        return "%d:%d" % (rw, rh)
    return "%.2f:1" % r if r >= 1.0 else "1:%.2f" % (1.0 / r)


def _ratio_to_wh(ratio, area=920000.0):
    """Snap a desired aspect ratio to valid 64-px model dimensions near ~0.92 MP."""
    r = max(0.42, min(2.40, float(ratio)))
    w = int(round(math.sqrt(area * r) / 64.0)) * 64
    h = int(round(math.sqrt(area / r) / 64.0)) * 64
    w = max(512, min(1536, w))
    h = max(512, min(1536, h))
    return w, h


def draw_aspect_box(d, cx, cy, max_w, max_h, w, h, filled=False, stroke=2.6, fill_g=PALE):
    """Draw a proportionally accurate rectangle centered at (cx, cy) inside max_w x max_h. Returns (x, y, rw, rh)."""
    r = float(w or 768) / float(h or 1024)
    if (max_w / max_h) > r:
        rh = max_h
        rw = rh * r
    else:
        rw = max_w
        rh = rw / r
    x, y = cx - rw / 2.0, cy - rh / 2.0
    if filled:
        d.round_rect(x, y, rw, rh, 6, BLACK)
    else:
        d.round_rect(x, y, rw, rh, 6, fill_g)
        d.round_frame(x, y, rw, rh, 6, stroke, BLACK)
    return x, y, rw, rh


def draw_mini_sketch(d, cx, cy, max_w, max_h, w, h, strokes, pins):
    """Render a crisp live miniature of vector strokes + pins inside an aspect-locked box."""
    bx, by, rw, rh = draw_aspect_box(d, cx, cy, max_w, max_h, w, h, filled=False, stroke=2.0, fill_g=WHITE)
    for st in (strokes or []):
        pts_raw = st.get("pts") or []
        if not pts_raw:
            continue
        erase = bool(st.get("erase", False))
        col = WHITE if erase else BLACK
        sw = 6.0 if erase else (4.2 if st.get("size") == "thick" else 2.2)
        pts = [(bx + float(p[0]) * rw, by + float(p[1]) * rh) for p in pts_raw if len(p) >= 2]
        if len(pts) == 1:
            d.disc(pts[0][0], pts[0][1], sw / 2.0, col)
        else:
            for i in range(len(pts) - 1):
                d.line(pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1], sw, col)
    for p in (pins or []):
        px = bx + float(p.get("x", 0.5)) * rw
        py = by + float(p.get("y", 0.5)) * rh
        d.disc(px, py, 5.5, WHITE)
        d.disc(px, py, 3.8, BLACK)
    d.round_frame(bx, by, rw, rh, 6, 2.0, BLACK)
    return bx, by, rw, rh


def star_pts(cx, cy, r_out, r_in):
    pts = []
    for i in range(10):
        ang = -math.pi / 2 + i * math.pi / 5
        r = r_out if i % 2 == 0 else r_in
        pts.extend([cx + r * math.cos(ang), cy + r * math.sin(ang)])
    return pts


def draw_star(d, cx, cy, r, filled, g=BLACK, bg=WHITE):
    pts = star_pts(cx, cy, r, r * 0.44)
    if filled:
        d.polygon(pts, g)
    else:
        d.polygon(pts, g)
        d.polygon(star_pts(cx, cy, r * 0.72, r * 0.30), bg)


def star_badge(d, cx, cy, starred):
    if not starred:
        return
    d.disc(cx, cy, 18, WHITE)
    d.disc(cx, cy, 15, BLACK)
    draw_star(d, cx, cy, 9.5, True, WHITE, BLACK)


def pill(d, hot, x, y, w, h, label, on=False, enabled=True, pt=9.5):
    r = h / 2
    if on:
        d.round_rect(x, y, w, h, r, BLACK)
        d.text_box(SEMI, pt, x + 6, y, w - 12, h, CENTRE, WHITE, label)
    else:
        d.round_rect(x, y, w, h, r, WHITE)
        d.round_frame(x, y, w, h, r, 2.0 if enabled else 1.5, BLACK if enabled else LIGHT)
        d.text_box(SEMI if enabled else SANS, pt, x + 6, y, w - 12, h, CENTRE, BLACK if enabled else GRAY, label)
    if enabled and hot:
        d.hot(hot, x, y, w, h, r)


def fmt_eta(sec):
    s = int(round(sec or 0))
    if s <= 0:
        return ""
    if s < 60:
        return "~%ds left" % s
    m, r = divmod(s, 60)
    if m < 60:
        return "~%dm %02ds left" % (m, r) if r else "~%dm left" % m
    h, m = divmod(m, 60)
    return "~%dh %dm left" % (h, m)


class CreateDraft:
    """Mutable working state for CreateScreen / OptionsScreen / StylePicker / AspectPicker / SketchScreen."""
    def __init__(self, template="freeform", style="photo_color", parent_take=None, refs=None, project_name=""):
        tpl = next((t for t in DEFAULT_TEMPLATES if t["id"] == template), DEFAULT_TEMPLATES[0])
        self.template = tpl["id"]
        self.style = style
        self.engine = "auto"        # "auto" | "qwen-image-2.1" | "qwen-image-2.1-turbo" | "flux3-klein" | "compare_all"
        self.fast = True
        self.width = tpl["width"]
        self.height = tpl["height"]
        self.custom_aspect = False
        self.attempts = 3
        self.variations = 1
        self.seeds = 2
        self.intent = ""
        self.negative_prompt = ""
        self.title = ""
        self.refs = [dict(r) for r in (refs or [])]   # [{"take_id", "title", "kind", "note"}]
        for r in self.refs:
            r.setdefault("note", "")
        self.parent_take_id = parent_take["id"] if parent_take else ""
        self.parent_title = (parent_take.get("title") or "") if parent_take else ""
        self.op = "edit" if (self.refs or self.parent_take_id) else "generate"
        self.steps = None
        self.guidance = 1.0
        self.step_cache = 0.0
        self.strength = 0.75 if self.parent_take_id else None
        self.seed = None
        self.enhance_prompt = False
        self.verify = False
        self.project_id = ""
        self.project_name = (project_name or "").strip()
        self.auto_project = not (self.project_id or self.project_name)
        self.sketch_strokes = []
        self.sketch_pins = []
        self.sketch_id = ""
        self.sketch_mode = "guided_edit"   # "guided_edit" (Loose) | "control_turbo_loose" (Med) | "control_turbo_strict" (Strict)
        self.sketch_dirty = False
        self.vary_direction = ""           # optional spoken/typed steering note when variations > 1
        if parent_take and not self.refs:
            self.refs = [{"take_id": parent_take["id"], "title": parent_take.get("title") or "Parent", "kind": "source", "note": ""}]

    @property
    def total_prompts(self):
        if self.has_sketch() and self.engine == "compare_all":
            return 1
        return max(1, int(self.attempts or 1)) * max(1, int(self.variations or 1))

    @property
    def varieties(self):
        return self.total_prompts

    @property
    def total_drafts(self):
        if self.has_sketch() and self.engine == "compare_all":
            return 5 * max(1, min(4, int(self.seeds or 1)))
        return min(100, self.total_prompts * max(1, int(self.seeds or 1)))

    def _clamp_after(self, changed):
        self.attempts = max(1, min(12, int(self.attempts or 1)))
        self.variations = max(1, min(12, int(self.variations or 1)))
        self.seeds = max(1, min(32, int(self.seeds or 1)))
        while self.attempts * self.variations > 24:
            if changed == "attempts" and self.variations > 1:
                self.variations -= 1
            elif changed == "variations" and self.attempts > 1:
                self.attempts -= 1
            elif self.variations > 1:
                self.variations -= 1
            else:
                self.attempts -= 1
        while self.attempts * self.variations * self.seeds > 100 and self.seeds > 1:
            self.seeds -= 1

    def set_attempts(self, n):
        self.attempts = max(1, min(12, int(n)))
        self._clamp_after("attempts")

    def set_variations(self, n):
        self.variations = max(1, min(12, int(n)))
        self._clamp_after("variations")

    def set_seeds(self, n):
        self.seeds = max(1, min(32, int(n)))
        self._clamp_after("seeds")

    def has_sketch(self):
        return bool(self.sketch_strokes or self.sketch_pins or self.sketch_id)

    def sketch_adherence(self):
        sm = self.sketch_mode or ""
        if sm in ("strict", "control_turbo_strict"):
            return "strict"
        if sm.startswith("control_") or sm == "medium":
            return "medium"
        return "loose"

    def set_sketch_adherence(self, level):
        if level == "strict":
            self.sketch_mode = "control_turbo_strict"
        elif level == "medium":
            self.sketch_mode = "control_turbo_loose"
        else:
            self.sketch_mode = "guided_edit"

    def invalidate_compile(self):
        # Kept for compatibility with SketchScreen; Qwen4 always compiles fresh on Queue.
        pass

    @classmethod
    def from_batch(cls, batch):
        """Restore every saved variable from a batch so `Edit` jumps right back into CreateScreen."""
        b = batch or {}
        d = b.get("draft") or {}
        tpl = d.get("template") or b.get("template") or "freeform"
        if tpl not in {t["id"] for t in DEFAULT_TEMPLATES}:
            tpl = "freeform"
        sty = d.get("style") if "style" in d else (b.get("style") or "photo_color")
        dr = cls(tpl, sty)
        # Each new Create batch defaults to its own dedicated auto-named canvas
        # (in-place additions stay on the existing batch via "+ Seeds" / "+ Make Another Prompt Variety").
        dr.project_id = ""
        dr.project_name = ""
        dr.auto_project = True
        dr.intent = d.get("intent") or b.get("intent") or ""
        dr.title = b.get("title") or ""
        if d.get("width") and d.get("height"):
            dr.width = int(d["width"])
            dr.height = int(d["height"])
            dr.custom_aspect = True
        dr.engine = d.get("engine") or b.get("engine_requested") or "auto"
        dr.fast = bool(d.get("fast", b.get("fast", True)))
        if "attempts" in d or "variations" in d:
            dr.attempts = max(1, min(12, int(d.get("attempts") or 1)))
            dr.variations = max(1, min(12, int(d.get("variations") or 1)))
        else:
            pm = (d.get("prompt_mode") or "attempts").strip().lower()
            v_old = max(1, min(12, int(d.get("varieties") or b.get("group_count") or 3)))
            if pm in ("variations", "explore"):
                dr.attempts, dr.variations = 1, v_old
            else:
                dr.attempts, dr.variations = v_old, 1
        dr.seeds = max(1, min(32, int(d.get("seeds") or 2)))
        dr._clamp_after("seeds")
        dr.vary_direction = str(d.get("vary_direction") or "").strip()[:400]
        dr.sketch_id = d.get("sketch_id") or b.get("sketch_id") or ""
        dr.sketch_strokes = [dict(s) for s in (d.get("sketch_strokes") or [])]
        dr.sketch_pins = [dict(p) for p in (d.get("sketch_pins") or [])]
        sm = d.get("sketch_mode") or b.get("sketch_mode") or "guided_edit"
        if sm == "compare_all":
            dr.engine = "compare_all"
            dr.sketch_mode = "guided_edit"
        elif sm in ("strict", "control_turbo_strict"):
            dr.sketch_mode = "control_turbo_strict"
        elif sm in ("medium", "control_turbo_loose", "control_turbo_med", "control_full"):
            dr.sketch_mode = "control_turbo_loose"
        else:
            dr.sketch_mode = "guided_edit"
        dr.sketch_dirty = False
        dr.refs = []
        for r in (d.get("refs") or []):
            if isinstance(r, dict) and r.get("take_id"):
                dr.refs.append({
                    "take_id": r["take_id"],
                    "title": r.get("title") or "Asset",
                    "kind": r.get("kind") or "reference",
                    "note": r.get("note") or "",
                })
        dr.parent_take_id = d.get("parent_take_id") or ""
        dr.steps = d.get("steps")
        dr.guidance = float(d.get("guidance") or 1.0)
        dr.step_cache = float(d.get("step_cache") or 0.0)
        dr.strength = d.get("strength")
        dr.seed = d.get("seed")
        dr.negative_prompt = d.get("negative_prompt") or ""
        dr.op = "edit" if (dr.refs or dr.parent_take_id) else "generate"
        return dr


# ---- Reusable Compact Choice Popup (for Varieties, Seeds, Templates, +Seeds) -----------------------------------------
class ChoicePopup(Screen):
    name, ticks = "images-choice", False

    def __init__(self, app, title, options, current, on_pick, cols=2):
        Screen.__init__(self, app)
        self.title = title
        self.options = list(options)   # [(val, label), ...]
        self.current = current
        self.on_pick = on_pick
        self.cols = max(1, min(4, cols))

    def _box(self):
        rows = (len(self.options) + self.cols - 1) // self.cols
        w = 540.0 if self.cols <= 2 else 640.0
        bh, gap = 60.0, 12.0
        h = 92.0 + rows * bh + max(0, rows - 1) * gap + 56.0
        return (DW - w) / 2.0, (DH - h) / 2.0, w, h

    def draw(self, d):
        x, y, w, h = self._box()
        d.backdrop()
        d.round_rect(x, y, w, h, 24, WHITE)
        d.round_frame(x, y, w, h, 24, 3.0, BLACK)
        d.text_box(BOLD, 13.0, x + 24, y + 20, w - 48, 44, CENTRE, BLACK, self.title)
        pad, gap, bh = 24.0, 12.0, 60.0
        cw = (w - 2 * pad - (self.cols - 1) * gap) / self.cols
        y0 = y + 80.0
        pt = 10.5 if self.cols <= 2 else 9.4
        for idx, (val, lab) in enumerate(self.options):
            r, c = divmod(idx, self.cols)
            bx = x + pad + c * (cw + gap)
            by = y0 + r * (bh + gap)
            pill(d, 100 + idx, bx, by, cw, bh, lab, val == self.current, pt=pt)
        d.text_box(SEMI, 9.5, x + 24, y + h - 44, w - 48, 32, CENTRE, DARK, "Tap outside to cancel")

    def event(self, e):
        if e.type != "tap":
            return
        x, y, w, h = self._box()
        if e.hot == HOT_BACK or not (x <= e.x <= x + w and y <= e.y <= y + h):
            self.app.pop()
            return
        if 100 <= e.hot < 100 + len(self.options):
            val = self.options[e.hot - 100][0]
            self.app.pop()
            self.on_pick(val)


# ---- Reusable Text Editor Screen (typing + keyboard dictation) -------------------------------------------------------
class PromptEditScreen(Screen):
    name, ticks = "images-edit", False

    def __init__(self, app, title, text0, on_save, hint="", single=False):
        Screen.__init__(self, app)
        self.title = title
        self.text0 = text0 or ""
        self.on_save = on_save
        self.hint = hint
        self.single = single
        self.ed = "img-ed-%d" % int(time.monotonic() * 1000)

    def enter(self):
        self.app.text = self.text0

    def draw(self, d):
        d.clear(WHITE)
        d.header(self.title, "Save", HOT_RIGHT)
        y = HEADER_H + 14
        if self.hint:
            y = d.text_wrap(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK, self.hint) + 10
        if self.single:
            d.round_frame(MARGIN - 8, y - 6, DW - 2 * MARGIN + 16, 68, 12, 2, BLACK)
            d.editor(self.ed, MARGIN, DW - 2 * MARGIN, 12.5, y + 6, y + 56, y + 56, kb=True, text=self.text0, page_keys=0, single=1)
        else:
            d.editor(self.ed, MARGIN, DW - 2 * MARGIN, 12, y, DH - 30, slate.KB_TOP - 10, kb=True, text=self.text0, page_keys=0)

    def event(self, e):
        if e.type == "edit" and e.text is not None:
            self.app.text = e.text
            return
        if e.type == "tap" and e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.type == "tap" and e.hot == HOT_RIGHT:
            txt = (self.app.text or "").strip()
            self.app.pop()
            self.on_save(txt)


# ---- Per-Asset Scene Note Sheet (explain what you want from this attached asset) -------------------------------------
class AssetNoteSheet(Screen):
    name, ticks = "images-asset-note", True

    def __init__(self, app, ref, on_save, on_remove):
        Screen.__init__(self, app)
        self.ref = dict(ref)
        self.note = self.ref.get("note") or ""
        self.on_save = on_save
        self.on_remove = on_remove
        self.rec_state = "off"
        self.rec_path = ""
        self.err = ""

    def leave(self):
        if self.app.recording():
            self.app.record_stop()

    def _box(self):
        w, h = 620.0, 500.0
        return (DW - w) / 2.0, (DH - h) / 2.0, w, h

    def _toggle_voice(self):
        a = self.app
        if self.rec_state == "listening":
            a.record_stop()
            return
        if self.rec_state != "off":
            return
        self.err = ""
        self.rec_path = os.path.join(a.data, ".get", "asset-note-%d.wav" % int(time.time()))
        os.makedirs(os.path.dirname(self.rec_path), exist_ok=True)
        self.rec_state = "listening"
        a.redraw(RD_FAST)

        def on_rec(what, val):
            if what == "rec":
                self.rec_state = "listening"
                a.redraw(RD_FAST)
            elif what == "err":
                self.rec_state = "off"
                self.err = str(val or "Could not record")
                a.redraw(RD_FAST)
            elif what == "done":
                self.rec_state = "transcribing"
                a.redraw(RD_FAST)
                def on_tr(ok, txt):
                    self.rec_state = "off"
                    if ok and txt and txt.strip():
                        self.note = (self.note + " " + txt.strip()).strip() if self.note else txt.strip()
                    else:
                        self.err = str(txt or "Transcription failed")
                    if a.top() is self:
                        a.redraw(RD_FAST)
                a.transcribe(self.rec_path, on_tr)
        a.record(self.rec_path, on_rec, max_s=60, clean=False, wave=True)

    def draw(self, d):
        x, y, w, h = self._box()
        d.backdrop()
        d.round_rect(x, y, w, h, 24, WHITE)
        d.round_frame(x, y, w, h, 24, 3.0, BLACK)
        title = "Asset: " + (self.ref.get("title") or "Reference")[:26]
        d.text_box(BOLD, 13.0, x + 24, y + 18, w - 48, 40, LEFT, BLACK, title)
        d.text_box(SANS, 9.0, x + 24, y + 58, w - 48, 28, LEFT, DARK,
                   "Tell Qwen how to use this asset in this scene (pose, outfit, what to keep):")

        # Note preview box
        ny, nh = y + 96, 176
        d.round_rect(x + 24, ny, w - 48, nh, 14, PALE if not self.note else WHITE)
        d.round_frame(x + 24, ny, w - 48, nh, 14, 1.8, BLACK)
        if self.rec_state == "listening":
            d.vglyph(x + 40, ny + 34, rows=2, cols=18)
            d.text_box(SANS, 9.5, x + 36, ny + 126, w - 72, 30, CENTRE, DARK, "Listening… tap Done when finished")
        else:
            ph = "e.g. 'keep her face and red scarf, holding a brass lantern, ignore studio background'"
            d.text_wrap(SERIF if self.note else SANS, 10.5, x + 38, ny + 14, w - 76, 5, 0, LEFT,
                        BLACK if self.note else GRAY, self.note or ph)
            d.hot_plain(2, x + 24, ny, w - 48, nh)

        # Speak & Type row
        by = ny + nh + 16
        bw = (w - 48 - 12) / 2.0
        spk = "■ Done" if self.rec_state == "listening" else ("Transcribing…" if self.rec_state == "transcribing" else "● Speak Note")
        pill(d, 1, x + 24, by, bw, 56, spk, self.rec_state == "listening", enabled=self.rec_state != "transcribing", pt=10.0)
        pill(d, 2, x + 24 + bw + 12, by, bw, 56, "Type Note", False, pt=10.0)

        if self.err:
            d.text_box(SANS, 8.8, x + 24, by + 64, w - 48, 26, CENTRE, BLACK, self.err)

        # Bottom Remove & Done row
        fy = y + h - 80
        pill(d, 4, x + 24, fy, 176, 56, "Remove", False, pt=10.0)
        pill(d, 3, x + 24 + 190, fy, w - 48 - 190, 56, "Save Note", True, pt=11.0)

    def event(self, e):
        if e.type != "tap":
            return
        x, y, w, h = self._box()
        if e.hot == HOT_BACK or not (x <= e.x <= x + w and y <= e.y <= y + h):
            self.app.pop()
            return
        if e.hot == 1:
            self._toggle_voice()
            return
        if e.hot == 2:
            def saved(txt):
                self.note = txt
                self.app.redraw(RD_FAST)
            self.app.push(PromptEditScreen, "Asset Scene Note", self.note, saved,
                          "What should Qwen take or do with %s?" % (self.ref.get("title") or "this asset"), False)
            return
        if e.hot == 3:
            self.app.pop()
            self.on_save(self.note)
            return
        if e.hot == 4:
            self.app.pop()
            self.on_remove()


# ---- Read-only Compiled Prompt Viewer (for GroupGridScreen) ----------------------------------------------------------
class PromptViewSheet(Screen):
    name, ticks = "images-prompt-view", False

    def __init__(self, app, title, prompt, engine_note=""):
        Screen.__init__(self, app)
        self.title = title or "Prompt"
        self.prompt = prompt or "(no prompt recorded)"
        self.engine_note = engine_note or ""

    def _box(self):
        w, h = 660.0, 640.0
        return (DW - w) / 2.0, (DH - h) / 2.0, w, h

    def draw(self, d):
        x, y, w, h = self._box()
        d.backdrop()
        d.round_rect(x, y, w, h, 24, WHITE)
        d.round_frame(x, y, w, h, 24, 3.0, BLACK)
        d.text_box(BOLD, 13.0, x + 26, y + 20, w - 52, 40, LEFT, BLACK, self.app.fit_text(self.title, BOLD, 13.0, w - 52))
        ty = y + 64
        if self.engine_note:
            d.text_box(SANS, 9.0, x + 26, ty, w - 52, 26, LEFT, DARK, self.engine_note)
            ty += 32
        d.hline(x + 26, x + w - 26, ty, 1.2, LIGHT)
        ty += 12
        d.text_wrap(SERIF, 10.5, x + 26, ty, w - 52, 14, 0, LEFT, BLACK, self.prompt)
        pill(d, 1, x + 26, y + h - 76, w - 52, 54, "Close", True, pt=11.0)

    def event(self, e):
        if e.type != "tap":
            return
        x, y, w, h = self._box()
        if e.hot in (HOT_BACK, 1) or not (x <= e.x <= x + w and y <= e.y <= y + h):
            self.app.pop()


# ---- Visual Style Picker (frameless 3x4 showcase grid: no "No Style" tile, B&W first on monochrome) ------------------
class StylePickerScreen(Screen):
    name, ticks = "images-styles", True
    COLS, ROWS = 3, 4
    PER = 12

    def __init__(self, app, current_id, on_pick):
        Screen.__init__(self, app)
        self.current_id = current_id
        self.on_pick = on_pick
        self.page = 0
        self.fetching = set()

    def styles(self):
        raw = self.app.L.studio_styles()
        bw_s = [s for s in raw if s["id"] != "none" and not s.get("color", True)]
        col_s = [s for s in raw if s["id"] != "none" and s.get("color", True)]
        if self.app.hello.get("color"):
            return col_s + bw_s
        return bw_s + col_s

    def enter(self):
        st = self.styles()
        for i, s in enumerate(st):
            if s["id"] == self.current_id:
                self.page = i // self.PER
                break
        self._fetch_page()

    def _fetch_page(self):
        L = self.app.L
        if not self.app.wifi()[1]:
            return
        st = self.styles()
        for s in st[self.page * self.PER : (self.page + 1) * self.PER]:
            sid = s["id"]
            if sid in self.fetching:
                continue
            p = os.path.join(L.pdir("styles"), sid + ".jpg")
            if os.path.exists(p):
                continue
            self.fetching.add(sid)
            L.ensure_net().studio_style_thumb(sid, lambda ok, sid=sid: self._got_thumb(sid, ok))

    def _got_thumb(self, sid, ok):
        self.fetching.discard(sid)
        if ok and self.app.top() is self:
            self.app.redraw(RD_FAST)

    def draw(self, d):
        L = self.app.L
        st = self.styles()
        npages = max(1, (len(st) + self.PER - 1) // self.PER)
        self.page = min(self.page, npages - 1)
        d.clear(WHITE)
        has_sel = bool(self.current_id and self.current_id != "none")
        d.header("Choose a Style", "✕ Clear" if has_sel else None, HOT_RIGHT if has_sel else 0)
        edge, gx, gy = 10, 8, 10
        y0 = HEADER_H + 10
        bottom = (PAGER_Y - 8) if npages > 1 else (DH - 14)
        cw = (DW - 2 * edge - (self.COLS - 1) * gx) / self.COLS
        ch = (bottom - y0 - (self.ROWS - 1) * gy) / self.ROWS
        ih = min(ch - 30, cw * 0.76)
        items = st[self.page * self.PER : (self.page + 1) * self.PER]
        for idx, s in enumerate(items):
            r, c = divmod(idx, self.COLS)
            x, y = edge + c * (cw + gx), y0 + r * (ch + gy)
            sel = s["id"] == self.current_id
            p = os.path.join(L.pdir("styles"), s["id"] + ".jpg")
            if os.path.exists(p) and os.path.getsize(p) > 0:
                d.image(p, x, y, cw, ih, 0, None)
            else:
                d.round_rect(x, y, cw, ih, 6, PALE)
                d.text_box(SANS, 9.5, x + 8, y, cw - 16, ih, CENTRE, GRAY, s["label"])
            if sel:
                d.round_frame(x - 2, y - 2, cw + 4, ih + 4, 4, 3.2, BLACK)
            lbl = ("✓ " + s["label"]) if sel else s["label"]
            d.text_box(SEMI if sel else SANS, 9.5, x + 2, y + ih + 3, cw - 4, 26, CENTRE, BLACK, lbl)
            d.hot(100 + idx, x, y, cw, ih + 28, 6)
        if npages > 1:
            d.pager(PAGER_Y, self.page, npages)

    def event(self, e):
        st = self.styles()
        npages = max(1, (len(st) + self.PER - 1) // self.PER)
        if e.type == "tap" and e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.type == "tap" and e.hot == HOT_RIGHT and self.current_id != "none":
            self.app.pop()
            self.on_pick("none")
            return
        p = slate.pager_event(e, self.page, npages, PG_POP)
        if p is not None:
            if p >= 0 and p != self.page:
                self.page = p
                self._fetch_page()
                self.app.redraw(RD_FAST)
            return
        if e.type == "tap" and 100 <= e.hot < 100 + self.PER:
            idx = self.page * self.PER + (e.hot - 100)
            if idx < len(st):
                self.app.pop()
                self.on_pick(st[idx]["id"])


# ---- Visual Aspect Ratio Picker (proportional shapes + draggable A2 corner knob) -------------------------------------
class AspectPickerScreen(Screen):
    name, moves = "images-aspect", True
    STAGE_CX, STAGE_CY = DW / 2.0, 308.0
    STAGE_MW, STAGE_MH = 520.0, 360.0

    def __init__(self, app, w, h, on_pick):
        Screen.__init__(self, app)
        self.w = int(w or 768)
        self.h = int(h or 1024)
        self.on_pick = on_pick
        self.dragging = False

    def _stage_rect(self):
        r = float(self.w) / float(self.h)
        if (self.STAGE_MW / self.STAGE_MH) > r:
            rh = self.STAGE_MH
            rw = rh * r
        else:
            rw = self.STAGE_MW
            rh = rw / r
        return self.STAGE_CX - rw / 2.0, self.STAGE_CY - rh / 2.0, rw, rh

    def _draw_stage_layer(self, d):
        x, y, rw, rh = self._stage_rect()
        d.round_rect(x, y, rw, rh, 8, WHITE)
        d.round_frame(x, y, rw, rh, 8, 3.2, BLACK)
        lbl = aspect_label(self.w, self.h)
        d.text_box(SEMI, 15.0, x + 8, y + rh / 2.0 - 34, rw - 16, 32, CENTRE, BLACK, lbl)
        d.text_box(SANS, 9.5, x + 8, y + rh / 2.0 + 6, rw - 16, 26, CENTRE, DARK, "%d×%d" % (self.w, self.h))
        kx, ky = x + rw, y + rh
        d.disc(kx, ky, 22.0, WHITE)
        d.disc(kx, ky, 19.0, BLACK)
        d.line(kx - 7, ky - 7, kx + 7, ky + 7, 2.5, WHITE)
        d.line(kx + 1, ky + 7, kx + 7, ky + 7, 2.5, WHITE)
        d.line(kx + 7, ky + 1, kx + 7, ky + 7, 2.5, WHITE)
        d.line(kx - 7, ky - 1, kx - 7, ky - 7, 2.5, WHITE)
        d.line(kx - 1, ky - 7, kx - 7, ky - 7, 2.5, WHITE)

    def draw(self, d):
        d.clear(WHITE)
        d.header("Aspect Ratio", "Done", HOT_RIGHT)
        d.round_rect(MARGIN, HEADER_H + 14, DW - 2 * MARGIN, 412, 16, PALE)
        with d.layer():
            self._draw_stage_layer(d)
        sy = HEADER_H + 438
        d.text_box(SANS, 9.0, MARGIN, sy, DW - 2 * MARGIN - 156, 40, LEFT, DARK,
                   "Drag the corner knob for any custom shape")
        pill(d, 5, DW - MARGIN - 146, sy, 146, 40, "Swap ⇄", False, pt=9.5)
        y0 = sy + 56
        cols, rows = 4, 2
        gap = 12
        cw = (DW - 2 * MARGIN - (cols - 1) * gap) / cols
        ch = (DH - 22 - y0 - (rows - 1) * gap) / rows
        cur_r = float(self.w) / float(self.h)
        for idx, (lab, pw, ph) in enumerate(ASPECTS):
            rr, cc = divmod(idx, cols)
            x, y = MARGIN + cc * (cw + gap), y0 + rr * (ch + gap)
            sel = abs(cur_r - (float(pw) / float(ph))) <= 0.045
            box_cy = y + (ch - 58) / 2.0
            draw_aspect_box(d, x + cw / 2.0, box_cy, cw - 24, ch - 72, pw, ph, filled=sel, stroke=2.4, fill_g=WHITE)
            d.text_box(SEMI if sel else SANS, 10.5, x + 2, y + ch - 48, cw - 4, 24, CENTRE, BLACK, ("✓ " + lab) if sel else lab)
            d.text_box(SANS, 7.8, x + 2, y + ch - 24, cw - 4, 20, CENTRE, GRAY, "%d×%d" % (pw, ph))
            d.hot(100 + idx, x, y, cw, ch, 10)

    def event(self, e):
        if e.type == "layer":
            return
        if e.type == "down":
            x, y, rw, rh = self._stage_rect()
            kx, ky = x + rw, y + rh
            if math.hypot(e.x - kx, e.y - ky) <= 78.0:
                self.dragging = True
            return
        if e.type == "move":
            if not self.dragging:
                return
            hw = max(56.0, min(self.STAGE_MW / 2.0, abs(e.x - self.STAGE_CX)))
            hh = max(56.0, min(self.STAGE_MH / 2.0, abs(e.y - self.STAGE_CY)))
            nw, nh = _ratio_to_wh(hw / hh)
            if (nw, nh) != (self.w, self.h):
                self.w, self.h = nw, nh
                self.app.layer(self._draw_stage_layer, e.cs)
            return
        if e.type == "up":
            if self.dragging:
                self.dragging = False
                self.app.redraw(RD_FLASH)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.hot == HOT_RIGHT:
            self.app.pop()
            self.on_pick(self.w, self.h)
            return
        if e.hot == 5:
            self.w, self.h = self.h, self.w
            self.app.redraw(RD_FAST)
            return
        if 100 <= e.hot < 100 + len(ASPECTS):
            _, self.w, self.h = ASPECTS[e.hot - 100]
            self.app.redraw(RD_FAST)


# ---- Options Screen (hides model routing, quality, canvas & model-specific hyperparameters) ----------------------------
class OptionsScreen(Screen):
    name, ticks = "images-params", False

    def __init__(self, app, draft):
        Screen.__init__(self, app)
        self.dr = draft

    def _model_choices(self):
        choices = [("auto", "Auto (Qwen)")]
        caps_e = (self.app.L.caps.get("engines") or [])
        seen = {"auto"}
        for e in caps_e:
            eid = e.get("id") or ""
            if not eid or eid in seen or eid.startswith("fake") or "generate" not in (e.get("ops") or []):
                continue
            if not e.get("available", True):
                continue
            seen.add(eid)
            choices.append((eid, engine_label(eid)))
        if len(choices) == 1:
            choices.extend([("qwen-image-2.1", "Qwen 2.1"), ("qwen-image-2.1-turbo", "Qwen Turbo"), ("flux3-klein", "FLUX Klein")])
        if self.dr.has_sketch():
            choices.append(("compare_all", "Compare All 5"))
        return choices[:6]

    def draw(self, d):
        dr = self.dr
        w = DW - 2 * MARGIN
        d.clear(WHITE)
        d.header("Options", "Done", HOT_RIGHT)
        y = HEADER_H + 16

        # 1. Model Selection (Auto by default)
        d.text(SANS, 8.5, MARGIN, y, GRAY, "IMAGE MODEL (AUTO LETS QWEN4 CHOOSE)")
        y += 28
        choices = self._model_choices()
        cols = 3 if len(choices) >= 3 else len(choices)
        bw = (w - (cols - 1) * 8) / cols
        for i, (eid, lab) in enumerate(choices):
            r, c = divmod(i, cols)
            pill(d, 10 + i, MARGIN + c * (bw + 8), y + r * 54, bw, 46, lab, dr.engine == eid, pt=9.2)
        rows_m = (len(choices) + cols - 1) // cols
        y += rows_m * 54 + 14

        # 2. Quality (Fast Draft vs Full Quality)
        d.text(SANS, 8.5, MARGIN, y, GRAY, "QUALITY")
        y += 28
        qw = (w - 10) / 2.0
        pill(d, 20, MARGIN, y, qw, 48, "Fast Draft (6-step)", dr.fast, pt=9.5)
        pill(d, 21, MARGIN + qw + 10, y, qw, 48, "Full Quality", not dr.fast, pt=9.5)
        y += 66

        # 3. Canvas / Album destination
        d.text(SANS, 8.5, MARGIN, y, GRAY, "ABVSTUDIO CANVAS / ALBUM")
        y += 28
        has_custom_canvas = bool(dr.project_name or (dr.project_id and not dr.auto_project))
        if has_custom_canvas:
            cw_canv = w - 130.0
            c_lbl = "Canvas: " + self.app.fit_text(dr.project_name or "Existing canvas", SEMI, 9.8, cw_canv - 96)
            pill(d, 81, MARGIN, y, cw_canv, 48, c_lbl, True, pt=9.8)
            pill(d, 82, MARGIN + cw_canv + 10.0, y, 120.0, 48, "Auto", False, pt=9.5)
        else:
            pill(d, 81, MARGIN, y, w, 48, "Canvas: New canvas (auto)", False, pt=9.8)
        y += 68

        # 4. Seed lock (always available)
        d.text(SANS, 8.5, MARGIN, y, GRAY, "SEED & ADVANCED (FOR SELECTED MODEL)")
        y += 28
        seed_lab = ("Seed: %d" % dr.seed) if dr.seed is not None else "Seed: Random"
        pill(d, 60, MARGIN, y, 240, 46, seed_lab, dr.seed is not None, pt=9.5)
        if dr.seed is not None:
            pill(d, 61, MARGIN + 250, y, 130, 46, "Random", False, pt=9.2)
        y += 62

        # Model-specific knobs: ONLY drawn when relevant to the chosen engine!
        is_q21 = dr.engine == "qwen-image-2.1"
        is_qwen = is_q21 or dr.engine == "qwen-image-2.1-turbo"
        if dr.engine not in ("auto", "compare_all") and not (dr.fast and is_q21):
            def_steps = 8 if "turbo" in dr.engine else 16 if "klein" in dr.engine else 40
            cur_steps = dr.steps or def_steps
            d.text(SANS, 8.5, MARGIN, y, GRAY, "DENOISING STEPS")
            y += 28
            pill(d, 22, MARGIN, y, 64, 44, "−", False, pt=13)
            d.text_box(SEMI, 10.5, MARGIN + 70, y, 140, 44, CENTRE, BLACK, "%d steps" % cur_steps)
            pill(d, 23, MARGIN + 216, y, 64, 44, "+", False, pt=13)
            y += 60

        if is_q21 and not dr.fast:
            d.text(SANS, 8.5, MARGIN, y, GRAY, "TEACACHE SPEEDUP (QWEN 2.1 FULL)")
            y += 28
            tcs = [(0.0, "Off"), (0.3, "Balanced 1.4×"), (0.4, "Fast 1.6×")]
            tw = (w - 16) / 3.0
            for i, (v, lab) in enumerate(tcs):
                pill(d, 30 + i, MARGIN + i * (tw + 8), y, tw, 44, lab, abs(dr.step_cache - v) < 0.05, pt=9.0)
            y += 58

            d.text(SANS, 8.5, MARGIN, y, GRAY, "GUIDANCE (CFG) & NEGATIVE PROMPT")
            y += 28
            cfgs = [1.0, 1.5, 2.0, 2.5, 3.0]
            cw = (w - 32) / 5.0
            for i, v in enumerate(cfgs):
                pill(d, 40 + i, MARGIN + i * (cw + 8), y, cw, 44, "%.1f" % v, abs(dr.guidance - v) < 0.05, pt=9.5)
            y += 54
            neg_lab = ("Negative: " + dr.negative_prompt[:28] + ("…" if len(dr.negative_prompt) > 28 else "")) if dr.negative_prompt else "Negative prompt: (none)"
            pill(d, 80, MARGIN, y, w, 44, neg_lab, bool(dr.negative_prompt), pt=9.2)
            y += 58

        if (dr.refs or dr.parent_take_id) and (dr.engine == "auto" or is_qwen):
            d.text(SANS, 8.5, MARGIN, y, GRAY, "EDIT STRENGTH & ASSIST")
            y += 28
            strs = [(None, "Auto"), (0.45, "Subtle"), (0.65, "Medium"), (0.85, "Strong"), (1.0, "Full")]
            sw = (w - 32) / 5.0
            for i, (sv, lab) in enumerate(strs):
                on = (dr.strength is None and sv is None) or (dr.strength is not None and sv is not None and abs(dr.strength - sv) < 0.05)
                pill(d, 70 + i, MARGIN + i * (sw + 8), y, sw, 42, lab, on, pt=9.0)
            y += 52
            pill(d, 62, MARGIN, y, 220, 42, "VLM Enhance", dr.enhance_prompt, pt=9.0)
            pill(d, 63, MARGIN + 230, y, 220, 42, "Self-Verify", dr.verify, pt=9.0)

    def event(self, e):
        dr = self.dr
        if e.type != "tap":
            return
        if e.hot in (HOT_BACK, HOT_RIGHT):
            self.app.pop()
            return
        choices = self._model_choices()
        if 10 <= e.hot < 10 + len(choices):
            eid = choices[e.hot - 10][0]
            dr.engine = eid
            dr.steps = None
            if eid != "qwen-image-2.1":
                dr.step_cache, dr.guidance = 0.0, 1.0
            self.app.redraw(RD_FAST)
            return
        if e.hot == 20:
            dr.fast = True
            dr.steps, dr.guidance, dr.step_cache = None, 1.0, 0.0
            self.app.redraw(RD_FAST)
            return
        if e.hot == 21:
            dr.fast = False
            self.app.redraw(RD_FAST)
            return
        if e.hot in (22, 23):
            base = dr.steps or (8 if "turbo" in dr.engine else 16 if "klein" in dr.engine else 40)
            step = 4 if base >= 12 else 2
            dr.steps = max(4, min(60, base + (step if e.hot == 23 else -step)))
            self.app.redraw(RD_FAST)
            return
        if 30 <= e.hot < 33:
            dr.step_cache = [0.0, 0.3, 0.4][e.hot - 30]
            self.app.redraw(RD_FAST)
            return
        if 40 <= e.hot < 45:
            dr.guidance = [1.0, 1.5, 2.0, 2.5, 3.0][e.hot - 40]
            self.app.redraw(RD_FAST)
            return
        if e.hot == 60:
            def save_seed(txt):
                dr.seed = int(txt) if txt.isdigit() else None
                self.app.redraw(RD_FAST)
            self.app.push(PromptEditScreen, "Lock Seed", str(dr.seed) if dr.seed is not None else "", save_seed, "Integer seed (blank for random).", True)
            return
        if e.hot == 61:
            dr.seed = None
            self.app.redraw(RD_FAST)
            return
        if e.hot == 62:
            dr.enhance_prompt = not dr.enhance_prompt
            self.app.redraw(RD_FAST)
            return
        if e.hot == 63:
            dr.verify = not dr.verify
            self.app.redraw(RD_FAST)
            return
        if 70 <= e.hot < 75:
            dr.strength = [None, 0.45, 0.65, 0.85, 1.0][e.hot - 70]
            self.app.redraw(RD_FAST)
            return
        if e.hot == 80:
            def save_neg(txt):
                dr.negative_prompt = txt
                self.app.redraw(RD_FAST)
            self.app.push(PromptEditScreen, "Negative Prompt", dr.negative_prompt, save_neg, "Used when Guidance > 1.0 on Qwen 2.1 Full.", False)
            return
        if e.hot == 81:
            def save_proj(txt):
                clean = (txt or "").strip()
                dr.project_name = clean
                dr.project_id = ""
                dr.auto_project = not bool(clean)
                self.app.redraw(RD_FAST)
            self.app.push(
                PromptEditScreen,
                "Canvas Name",
                dr.project_name,
                save_proj,
                "Leave blank for a new canvas per batch (AI title + ID), or type a canvas name.",
                True,
            )
            return
        if e.hot == 82:
            dr.project_name = ""
            dr.project_id = ""
            dr.auto_project = True
            self.app.redraw(RD_FAST)


ParamsScreen = OptionsScreen


# ---- Tag & Save Asset Screen -----------------------------------------------------------------------------------------
class TagAssetScreen(Screen):
    name, ticks = "images-tag", False

    def __init__(self, app, take_info, on_saved):
        Screen.__init__(self, app)
        self.tid = take_info["id"]
        self.starred = bool(take_info.get("starred"))
        self.asset_name = take_info.get("asset_name") or take_info.get("title") or ""
        self.asset_kind = take_info.get("asset_kind") or ""
        self.tags = list(take_info.get("tags") or [])
        self.summary = take_info.get("visual_summary") or ""
        self.on_saved = on_saved
        self.saving = False
        self.err = ""

    def all_choices(self):
        top = [t["tag"] for t in self.app.L.studio_tags()][:12]
        out = list(self.tags)
        for t in top:
            if t not in out:
                out.append(t)
        return out[:14]

    def draw(self, d):
        w = DW - 2 * MARGIN
        d.clear(WHITE)
        d.header("Tag & Save Asset", "Saving…" if self.saving else "Save", 0 if self.saving else HOT_RIGHT)
        y = HEADER_H + 16
        d.round_rect(MARGIN, y, w, 62, 14, BLACK if self.starred else WHITE)
        d.round_frame(MARGIN, y, w, 62, 14, 2.2, BLACK)
        draw_star(d, MARGIN + 34, y + 31, 14, True, WHITE if self.starred else BLACK, BLACK if self.starred else WHITE)
        d.text_box(SEMI, 11.5, MARGIN + 62, y, w - 80, 62, LEFT, WHITE if self.starred else BLACK,
                   "Starred (Favorite)" if self.starred else "Tap to Star as Favorite")
        d.hot(1, MARGIN, y, w, 62, 14)
        y += 78

        d.text(SANS, 8.5, MARGIN, y, GRAY, "ASSET NAME")
        y += 24
        d.round_rect(MARGIN, y, w, 54, 12, WHITE)
        d.round_frame(MARGIN, y, w, 54, 12, 1.8, BLACK)
        d.text_box(SEMI if self.asset_name else SANS, 11, MARGIN + 16, y, w - 32, 54, LEFT,
                   BLACK if self.asset_name else GRAY, self.asset_name or "Tap to name (e.g. Mara, Ramen Alley)…")
        d.hot(2, MARGIN, y, w, 54, 12)
        y += 70

        d.text(SANS, 8.5, MARGIN, y, GRAY, "ASSET KIND (FOR COMPOSITIONS)")
        y += 24
        kw = (w - 32) / 5
        for i, (kv, kl) in enumerate(ASSET_KINDS):
            pill(d, 10 + i, MARGIN + i * (kw + 8), y, kw, 44, kl, self.asset_kind == kv, pt=9.0)
        y += 62

        d.text(SANS, 8.5, MARGIN, y, GRAY, "TAGS (TAP TO TOGGLE)")
        y += 26
        choices = self.all_choices()
        x = MARGIN
        for i, tg in enumerate(choices):
            tw = max(84, min(220, self.app.text_w(SEMI, 9.5, "#" + tg) + 30))
            if x + tw > DW - MARGIN:
                x = MARGIN
                y += 50
            pill(d, 30 + i, x, y, tw, 40, "#" + tg, tg in self.tags, pt=9.0)
            x += tw + 8
        tw = 132
        if x + tw > DW - MARGIN:
            x = MARGIN
            y += 50
        pill(d, 25, x, y, tw, 40, "+ New tag", False, pt=9.5)
        y += 62

        d.text(SANS, 8.5, MARGIN, y, GRAY, "VISUAL SUMMARY (REUSED IN COMPOSITIONS)")
        y += 24
        sh = min(170, DH - y - 54)
        if sh > 60:
            d.round_rect(MARGIN, y, w, sh, 12, WHITE)
            d.round_frame(MARGIN, y, w, sh, 12, 1.6, GRAY)
            d.text_wrap(SANS, 10, MARGIN + 14, y + 12, w - 28, max(2, int((sh - 24) / 26)), 0, LEFT,
                        BLACK if self.summary else GRAY, self.summary or "Tap to add a short visual description for consistent reuse…")
            d.hot(3, MARGIN, y, w, sh, 12)
        if self.err:
            d.footer_note(self.err)

    def _save(self):
        if self.saving:
            return
        self.saving, self.err = True, ""
        self.app.redraw(RD_FAST)
        payload = {
            "starred": self.starred,
            "asset_name": self.asset_name,
            "asset_kind": self.asset_kind,
            "tags": self.tags,
            "visual_summary": self.summary,
        }
        def done(ok, data, err):
            self.saving = False
            if not ok:
                self.err = err or "Save failed"
                self.app.redraw(RD_FAST)
                return
            self.app.L.apply_local_meta(self.tid, data)
            self.app.pop()
            if self.on_saved:
                self.on_saved(data)
        self.app.L.ensure_net().studio_patch_meta(self.tid, payload, done)

    def event(self, e):
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.hot == HOT_RIGHT:
            self._save()
            return
        if e.hot == 1:
            self.starred = not self.starred
            self.app.redraw(RD_FAST)
            return
        if e.hot == 2:
            self.app.push(PromptEditScreen, "Asset Name", self.asset_name, lambda t: self._set("asset_name", t), "", True)
            return
        if e.hot == 3:
            self.app.push(PromptEditScreen, "Visual Summary", self.summary, lambda t: self._set("summary", t), "Short description of appearance/colors for reuse.", False)
            return
        if 10 <= e.hot < 15:
            self.asset_kind = ASSET_KINDS[e.hot - 10][0]
            self.app.redraw(RD_FAST)
            return
        if e.hot == 25:
            def add_t(txt):
                for part in txt.replace("#", " ").split(","):
                    t = " ".join(part.lower().split())[:40]
                    if t and t not in self.tags:
                        self.tags.append(t)
                self.app.redraw(RD_FAST)
            self.app.push(PromptEditScreen, "Add Tag(s)", "", add_t, "Comma-separated tags (e.g. cyberpunk, detective).", True)
            return
        if 30 <= e.hot < 50:
            ch = self.all_choices()
            idx = e.hot - 30
            if idx < len(ch):
                tg = ch[idx]
                if tg in self.tags:
                    self.tags.remove(tg)
                else:
                    self.tags.append(tg)
                self.app.redraw(RD_FAST)

    def _set(self, k, v):
        setattr(self, k, v)
        self.app.redraw(RD_FAST)


# ---- Cross-Canvas Asset Picker (for Scene Compositions) --------------------------------------------------------------
class AssetPickerScreen(Screen):
    name, ticks = "images-pick-assets", True

    def __init__(self, app, selected_refs, on_done):
        Screen.__init__(self, app)
        self.selected = {r["take_id"]: dict(r) for r in (selected_refs or [])}
        self.on_done = on_done
        self.scope = "starred"
        self.kind = ""
        self.tag = ""
        self.query = ""
        self.items = []
        self.tags = []
        self.loading = False
        self.err = ""
        self.page = 0

    def enter(self):
        self._load()

    def _load(self):
        L = self.app.L
        self.loading, self.err, self.page = True, "", 0
        self.app.redraw(RD_FAST)
        params = {
            "starred": 1 if self.scope == "starred" else 0,
            "liked": 1 if self.scope == "liked" else 0,
            "kind": self.kind,
            "tag": self.tag,
            "q": self.query,
            "limit": 120,
        }
        def got(ok, data, err):
            self.loading = False
            if ok and isinstance(data, dict):
                self.items = data.get("items") or []
                self.tags = data.get("tags") or []
                self._fetch_thumbs()
            else:
                self.err = err or "Offline"
            if self.app.top() is self:
                self.app.redraw(RD_FAST)
        L.ensure_net().studio_assets(params, got)

    def _fetch_thumbs(self):
        L = self.app.L
        ids = [it["id"] for it in self.items[self.page * 6 : (self.page + 2) * 6] if not L.have("grid", it["id"])]
        if ids:
            L.want_thumbs = " ".join(ids[:12])
            L.kick()

    def draw(self, d):
        L = self.app.L
        w = DW - 2 * MARGIN
        d.clear(WHITE)
        d.header("Attach Assets", "Done (%d)" % len(self.selected), HOT_RIGHT)
        y = HEADER_H + 8
        scopes = [("starred", "★ Starred"), ("liked", "Liked"), ("all", "All")]
        sw = 148
        for i, (sv, sl) in enumerate(scopes):
            pill(d, 10 + i, MARGIN + i * (sw + 8), y, sw, 40, sl, self.scope == sv, pt=9.0)
        q_lab = ("Search: " + self.query[:10]) if self.query else "Search"
        pill(d, 15, DW - MARGIN - 170, y, 170, 40, q_lab, bool(self.query), pt=9.0)
        y += 50

        chips = [("k:", "All"), ("k:character", "Char"), ("k:scene", "Scene"), ("k:prop", "Prop")]
        for t in self.tags[:4]:
            chips.append(("t:" + t["tag"], "#" + t["tag"]))
        x = MARGIN
        for i, (ck, cl) in enumerate(chips):
            cw = max(72, min(140, self.app.text_w(SEMI, 8.5, cl) + 22))
            if x + cw > DW - MARGIN:
                break
            is_on = (ck.startswith("k:") and self.kind == ck[2:] and not self.tag) or (ck.startswith("t:") and self.tag == ck[2:])
            pill(d, 20 + i, x, y, cw, 34, cl, is_on, pt=8.5)
            x += cw + 6
        y += 46

        if self.loading and not self.items:
            d.text_box(SANS, 11, MARGIN, y + 80, w, 40, CENTRE, DARK, "Loading assets…")
            return
        if not self.items:
            msg = self.err or ("No matching assets yet.\n\nStar or tag any generated image so you can quickly combine it here." if self.scope == "starred" else "No images match this filter.")
            d.text_wrap(SANS, 11, MARGIN, y + 60, w, 5, 0, CENTRE, DARK, msg)
            return

        npages = max(1, (len(self.items) + 5) // 6)
        self.page = min(self.page, npages - 1)
        gap = 12
        cols, rows = 2, 3
        cw = (w - gap) / cols
        ch = (PAGER_Y - 12 - y - (rows - 1) * gap) / rows
        page_items = self.items[self.page * 6 : (self.page + 1) * 6]
        for idx, it in enumerate(page_items):
            r, c = divmod(idx, cols)
            cx, cy = MARGIN + c * (cw + gap), y + r * (ch + gap)
            sel = it["id"] in self.selected
            d.round_rect(cx, cy, cw, ch, 12, WHITE)
            d.round_frame(cx, cy, cw, ch, 12, 4.0 if sel else 1.5, BLACK if sel else GRAY)
            p = L.pic_path("grid", it["id"]) if L.have_real("grid", it["id"]) else ""
            d.image(p, cx + 6, cy + 6, cw - 12, ch - 46, 0, "…")
            if sel:
                d.disc(cx + cw - 24, cy + 24, 18, WHITE)
                d.disc(cx + cw - 24, cy + 24, 15, BLACK)
                d.text_box(SEMI, 10, cx + cw - 40, cy + 10, 32, 28, CENTRE, WHITE, "✓")
            elif it.get("starred"):
                star_badge(d, cx + cw - 24, cy + 24, True)
            lbl = it.get("asset_name") or it.get("title") or it["id"][:8]
            ak = it.get("asset_kind") or ""
            sub = ("%s · %s" % (ak, lbl)) if ak else lbl
            d.text_box(SEMI, 9.0, cx + 10, cy + ch - 36, cw - 20, 30, LEFT, BLACK, self.app.fit_text(sub, SEMI, 9.0, cw - 20))
            d.hot(100 + idx, cx, cy, cw, ch, 12)
        if npages > 1:
            d.pager(PAGER_Y, self.page, npages)

    def tick(self):
        self.app.L.kick()

    def event(self, e):
        npages = max(1, (len(self.items) + 5) // 6)
        if e.type == "tap" and e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.type == "tap" and e.hot == HOT_RIGHT:
            self.app.pop()
            self.on_done(list(self.selected.values()))
            return
        p = slate.pager_event(e, self.page, npages, PG_POP)
        if p is not None:
            if p >= 0 and p != self.page:
                self.page = p
                self._fetch_thumbs()
                self.app.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if 10 <= e.hot < 13:
            self.scope = ["starred", "liked", "all"][e.hot - 10]
            self._load()
            return
        if e.hot == 15:
            def set_q(txt):
                self.query = txt
                self._load()
            self.app.push(PromptEditScreen, "Search Assets", self.query, set_q, "Search by tag, asset name, or prompt words.", True)
            return
        if 20 <= e.hot < 30:
            chips = [("k:", "All"), ("k:character", "Char"), ("k:scene", "Scene"), ("k:prop", "Prop")]
            for t in self.tags[:4]:
                chips.append(("t:" + t["tag"], "#" + t["tag"]))
            idx = e.hot - 20
            if idx < len(chips):
                ck = chips[idx][0]
                if ck.startswith("k:"):
                    self.kind, self.tag = ck[2:], ""
                else:
                    self.tag, self.kind = ("" if self.tag == ck[2:] else ck[2:]), ""
                self._load()
            return
        if 100 <= e.hot < 106:
            idx = self.page * 6 + (e.hot - 100)
            if idx < len(self.items):
                it = self.items[idx]
                tid = it["id"]
                if tid in self.selected:
                    del self.selected[tid]
                elif len(self.selected) < 6:
                    self.selected[tid] = {
                        "take_id": tid,
                        "title": it.get("asset_name") or it.get("title") or tid[:8],
                        "kind": it.get("asset_kind") or "reference",
                        "note": "",
                    }
                self.app.redraw(RD_FAST)


def _factor_pill(d, hot_id, x, y, w, h, count, unit_label, enabled=True):
    """Compact 2-line multiplier pill: bold `<n> ▾` over full spelled-out label."""
    r = 16.0
    bg = WHITE if enabled else PALE
    fg = BLACK if enabled else GRAY
    sub_fg = DARK if enabled else GRAY
    d.round_rect(x, y, w, h, r, bg)
    d.round_frame(x, y, w, h, r, 2.2 if enabled else 1.5, BLACK if enabled else GRAY)
    d.text_box(BOLD, 12.5, x + 4, y + 6, w - 8, 34, CENTRE, fg, "%d ▾" % count)
    d.text_box(SANS, 8.4, x + 4, y + 40, w - 8, 24, CENTRE, sub_fg, unit_label)
    if enabled and hot_id:
        d.hot(hot_id, x, y, w, h, r)


def draw_batch_bar(d, y, attempts, variations, seeds, total, busy_msg="", enabled=True, compare_all=False,
                   hot_att=30, hot_var=32, hot_seed=31, hot_go=70, go_label="Queue"):
    """Bottom batch builder: `[ n attempts ▾ ] × [ m variations ▾ ] × [ s seeds ▾ ] = b   [ Queue ]`."""
    w = DW - 2 * MARGIN
    h = 72.0
    if compare_all:
        d.text_box(SEMI, 10.0, MARGIN, y, 360, h, LEFT, DARK, "Compare all 5 strategies (%d)" % total)
        pill(d, hot_go, MARGIN + 370, y + 4, w - 370, 64.0, busy_msg or go_label, True, enabled=enabled and not busy_msg, pt=12.0)
        return
    aw, xw, vw, sw, eqw = 122.0, 22.0, 134.0, 108.0, 82.0
    en = enabled and not busy_msg
    x = float(MARGIN)
    _factor_pill(d, hot_att, x, y, aw, h, attempts, "attempt" if attempts == 1 else "attempts", enabled=en)
    x += aw
    d.text_box(SEMI, 12.0, x, y, xw, h, CENTRE, DARK, "×")
    x += xw
    _factor_pill(d, hot_var, x, y, vw, h, variations, "variation" if variations == 1 else "variations", enabled=en)
    x += vw
    d.text_box(SEMI, 12.0, x, y, xw, h, CENTRE, DARK, "×")
    x += xw
    _factor_pill(d, hot_seed, x, y, sw, h, seeds, "seed" if seeds == 1 else "seeds", enabled=en)
    x += sw
    d.text_box(BOLD, 11.5, x, y, eqw, h, CENTRE, BLACK, "= %d" % total)
    x += eqw + 4.0
    gw = DW - MARGIN - x
    pill(d, hot_go, x, y, gw, h, busy_msg or go_label, True, enabled=en, pt=12.5)


# ---- Reusable Bottom Queue Bar: `[ n varieties ▾ ] × [ m seeds ▾ ] = n·m   [ Queue ]` (AddVarietiesScreen) ----------
def draw_queue_bar(d, y, varieties, seeds, total, busy_msg="", enabled=True, compare_all=False,
                   hot_var=30, hot_seed=31, hot_go=70, go_label="Queue", unit=("variety", "varieties")):
    w = DW - 2 * MARGIN
    h = 64.0
    if compare_all:
        d.text_box(SEMI, 10.0, MARGIN, y, 360, h, LEFT, DARK, "Compare all 5 strategies (%d)" % total)
        pill(d, hot_go, MARGIN + 370, y, w - 370, h, busy_msg or go_label, True, enabled=enabled and not busy_msg, pt=12.0)
        return
    vw, xw, sw, eqw = 186.0, 24.0, 152.0, 74.0
    x = float(MARGIN)
    sing, plur = unit
    vlab = "%d %s ▾" % (varieties, sing if varieties == 1 else plur)
    slab = "%d %s ▾" % (seeds, "seed" if seeds == 1 else "seeds")
    pill(d, hot_var, x, y, vw, h, vlab, False, enabled=enabled and not busy_msg, pt=9.5)
    x += vw + 2.0
    d.text_box(SEMI, 12.0, x, y, xw, h, CENTRE, DARK, "×")
    x += xw + 2.0
    pill(d, hot_seed, x, y, sw, h, slab, False, enabled=enabled and not busy_msg, pt=9.5)
    x += sw + 2.0
    d.text_box(SEMI, 11.0, x, y, eqw, h, CENTRE, BLACK, "= %d" % total)
    x += eqw + 6.0
    gw = DW - MARGIN - x
    pill(d, hot_go, x, y, gw, h, busy_msg or go_label, True, enabled=enabled and not busy_msg, pt=12.0)


VARY_PRESETS = [
    ("Camera angles", "Vary the camera vantage point around this scene for each variation while keeping the scene coherent."),
    ("Lighting & mood", "Vary lighting mood and time of day across variations while keeping the composition consistent."),
    ("Framing", "Vary framing distance from wide establishing views to medium shots while keeping the subject consistent."),
    ("Creative spin", "Explore distinct artistic interpretations and atmospheric twists on the core concept."),
]


class VaryDirectionSheet(Screen):
    """Modal sheet to speak, pick, or type a steering directive for Qwen4's Variations pipeline."""
    name, ticks = "images-vary-dir", True

    def __init__(self, app, direction, on_save):
        Screen.__init__(self, app)
        self.direction = (direction or "").strip()
        self.on_save = on_save
        self.rec_state = "off"
        self.rec_path = ""
        self.err = ""

    def leave(self):
        if self.app.recording():
            self.app.record_stop()

    def _toggle_voice(self):
        a = self.app
        if self.rec_state == "listening":
            a.record_stop()
            return
        if self.rec_state != "off":
            return
        self.err = ""
        self.rec_path = os.path.join(a.data, ".get", "vary-dir-%d.wav" % int(time.time()))
        os.makedirs(os.path.dirname(self.rec_path), exist_ok=True)
        self.rec_state = "listening"
        a.redraw(RD_FAST)

        def on_rec(what, val):
            if what == "rec":
                self.rec_state = "listening"
                if a.top() is self:
                    a.redraw(RD_FAST)
            elif what == "err":
                self.rec_state = "off"
                self.err = str(val or "Could not record")
                if a.top() is self:
                    a.redraw(RD_FAST)
            elif what == "done":
                self.rec_state = "transcribing"
                if a.top() is self:
                    a.redraw(RD_FAST)

                def on_tr(ok, txt):
                    self.rec_state = "off"
                    try:
                        os.unlink(self.rec_path)
                    except OSError:
                        pass
                    if ok and txt and txt.strip():
                        self.direction = txt.strip()[:400]
                    else:
                        self.err = str(txt or "Transcription failed")
                    if a.top() is self:
                        a.redraw(RD_FAST)

                a.transcribe(self.rec_path, on_tr)

        a.record(self.rec_path, on_rec, max_s=60, clean=False, wave=True)

    def _box(self):
        w, h = 640.0, 670.0
        return (DW - w) / 2.0, (DH - h) / 2.0, w, h

    def draw(self, d):
        x, y, w, h = self._box()
        d.backdrop()
        d.round_rect(x, y, w, h, 28, WHITE)
        d.round_frame(x, y, w, h, 28, 3.0, BLACK)
        ix, iw = x + 28.0, w - 56.0
        d.text_box(BOLD, 14.0, ix, y + 22, iw, 44, CENTRE, BLACK, "How should prompts vary?")
        d.text_box(SANS, 9.2, ix, y + 66, iw, 28, CENTRE, DARK, "Speak, type, or pick what Qwen4 should vary")

        # 2x2 quick preset chips
        cy = y + 106.0
        cw = (iw - 12.0) / 2.0
        for i, (lbl, txt) in enumerate(VARY_PRESETS):
            px = ix + (i % 2) * (cw + 12.0)
            py = cy + (i // 2) * 58.0
            pill(d, 20 + i, px, py, cw, 48.0, lbl, on=(self.direction == txt), pt=9.5)

        # Direction text box / live voice glyph
        by = cy + 128.0
        bh = 210.0
        d.round_rect(ix, by, iw, bh, 16, WHITE)
        d.round_frame(ix, by, iw, bh, 16, 2.0, BLACK)
        if self.rec_state == "listening":
            d.vglyph(ix + (iw - 36 * 12) / 2.0, by + 48, rows=3, cols=36)
            d.text_box(SANS, 9.5, ix + 16, by + 158, iw - 32, 34, CENTRE, DARK, "Listening… tap Done speaking")
        else:
            ph = "Tap to type, or tap Speak below (e.g. 'use this reference scene and move the camera to different vantage points')."
            d.text_wrap(SERIF if self.direction else SANS, 10.5, ix + 16, by + 14, iw - 32, 6, 0, LEFT,
                        BLACK if self.direction else GRAY, self.direction or ph)
            d.hot_plain(2, ix + 6, by + 6, iw - 12, bh - 12)

        # Speak & Type row
        sy = by + bh + 18.0
        spk = "■ Done speaking" if self.rec_state == "listening" else ("Transcribing…" if self.rec_state == "transcribing" else "● Speak direction")
        pill(d, 1, ix, sy, iw * 0.60, 56.0, spk, self.rec_state == "listening", enabled=self.rec_state != "transcribing", pt=10.5)
        pill(d, 2, ix + iw * 0.60 + 12.0, sy, iw * 0.40 - 12.0, 56.0, "Type", False, enabled=self.rec_state == "off", pt=10.5)

        if self.err:
            d.text_box(SANS, 9.0, ix, sy + 64, iw, 26, CENTRE, BLACK, self.err)

        # Bottom Save / Clear row
        fy = y + h - 84.0
        if self.direction:
            pill(d, 4, ix, fy, 150.0, 58.0, "Clear", False, enabled=self.rec_state == "off", pt=10.5)
            pill(d, 3, ix + 166.0, fy, iw - 166.0, 58.0, "Save", True, enabled=self.rec_state == "off", pt=11.5)
        else:
            pill(d, 3, ix, fy, iw, 58.0, "Done", True, enabled=self.rec_state == "off", pt=11.5)

    def event(self, e):
        if e.type != "tap":
            return
        x, y, w, h = self._box()
        if e.hot == HOT_BACK or not (x <= e.x <= x + w and y <= e.y <= y + h):
            if self.rec_state == "off":
                self.app.pop()
            return
        if e.hot == 1:
            self._toggle_voice()
            return
        if e.hot == 2 and self.rec_state == "off":
            def typed(txt):
                self.direction = (txt or "").strip()[:400]
                self.app.redraw(RD_FAST)
            self.app.push(PromptEditScreen, "Vary By", self.direction, typed,
                          "Tell Qwen4 what to vary across the prompt variations.", False)
            return
        if 20 <= e.hot < 20 + len(VARY_PRESETS) and self.rec_state == "off":
            self.direction = VARY_PRESETS[e.hot - 20][1]
            self.app.redraw(RD_FAST)
            return
        if e.hot == 4 and self.rec_state == "off":
            self.direction = ""
            self.app.redraw(RD_FAST)
            return
        if e.hot == 3 and self.rec_state == "off":
            self.app.pop()
            if self.on_save:
                self.on_save(self.direction.strip())


# ---- Streamlined Create Screen (Voice + Live Sketch + Assets w/ Notes + Style/Aspect + n×m Queue) --------------------
def batch_from_compile(batch, cdata):
    """The batch, with what Qwen4 wrote (ABVStudio's submit_batch_body does the same; this for a server without
    /studio/submit)."""
    b = dict(batch)
    intent = (b.get("intent") or "").strip()
    if b.get("engine") != "compare_all":
        req = b.get("engine_requested") or "auto"
        b["engine"] = cdata.get("engine") or (req if req != "auto" else "qwen-image-2.1")
        b["variants"] = cdata.get("variants") or []
    b["engine_reason"] = cdata.get("engine_reason") or ""
    b["prompt"] = (cdata.get("prompt") or intent).strip()
    b["negative_prompt"] = cdata.get("negative_prompt") or b.get("negative_prompt") or ""
    b["title"] = cdata.get("title") or b.get("title") or intent[:48]
    return b


class SendingPopup(Screen):
    """Queue's card (2026-12-08, ticket #190, the user: "When is it safe to close the app? I want to send and close and
    wait for the batch... Need a popup to wait processing ... when it closes it's safe to close app and come back
    later"). Over Create, blurred: the sketch uploaded, the idea handed to ABVStudio (POST /studio/submit: Qwen4 and
    the batch then happen there), and it says so: "Keep Images open" while sending, "Safe to close" once ABVStudio has
    it, with Close Images | See progress. A server without /studio/submit: Qwen4 and the batch asked from here, the
    card waiting for both (~25 s). A failure: why, and OK back to Create with the draft as it was."""
    name, ticks = "images-sending", False

    @classmethod
    def over(cls, app, create):
        app.backdrop()
        app.push(cls, create)

    def __init__(self, app, create):
        Screen.__init__(self, app)
        self.create = create
        self.state = "sending"   # sending | sent | failed
        self.step = ""
        self.err = ""
        self.sent = None         # the sending (or the batch) as ABVStudio answered

    def enter(self):
        self._sketch()

    def _say(self, step):
        self.step = step
        if self.app.top() is self: self.app.redraw(RD_FAST)

    def _fail(self, err):
        self.state, self.err = "failed", err
        if self.app.top() is self: self.app.redraw(RD_FAST)

    def _sketch(self):
        dr = self.create.dr
        if not dr.has_sketch() or (dr.sketch_id and not dr.sketch_dirty):
            self._send()
            return
        self._say("Uploading your sketch…")
        payload = {"title": dr.title or (dr.intent[:40] if dr.intent else "Composition"), "width": dr.width,
                   "height": dr.height, "strokes": dr.sketch_strokes, "pins": dr.sketch_pins,
                   "project_id": dr.project_id, "project_name": dr.project_name,
                   "new_project": bool(dr.auto_project and not dr.project_id and not dr.project_name)}

        def done(ok, data, err):
            if not ok or not isinstance(data, dict) or not data.get("sketch_id"):
                self._fail(err or "The sketch couldn't be uploaded")
                return
            dr.sketch_id = data["sketch_id"]
            if data.get("project_id") and not dr.project_id:
                dr.project_id = data["project_id"]
                if data.get("auto_project"):
                    dr.auto_project = True
            dr.sketch_dirty = False
            self._send()
        self.app.L.ensure_net().studio_create_sketch(payload, done)

    def _send(self):
        self._say("Sending your idea to the Studio…")
        comp, batch = self.create.send_payloads()

        def done(ok, data, err, code):
            if ok and isinstance(data, dict) and data.get("id"):
                self._sent(data)
            elif code == 404 and "refused" not in (err or ""):
                self._here(comp, batch)   # (a server from before /studio/submit)
            else:
                self._fail(err or "ABVStudio didn't take it")
        self.app.L.ensure_net().studio_submit({"compile": comp, "batch": batch}, done)

    def _here(self, comp, batch):
        net = self.app.L.ensure_net()
        self._say("Qwen4 is writing the prompts…")

        def got_compile(ok, cdata, err):
            if not ok or not isinstance(cdata, dict):
                self._fail(err or "Qwen4 couldn't write the prompts")
                return
            self._say("Queueing %d pictures…" % int(batch.get("count") or 0))

            def got_batch(ok2, bdata, err2):
                if not ok2 or not isinstance(bdata, dict):
                    self._fail(err2 or "The batch couldn't be started")
                    return
                self._sent(bdata)
            net.studio_create_batch(batch_from_compile(batch, cdata), got_batch)
        net.studio_compile(comp, got_compile)

    def _sent(self, data):
        self.sent = data
        self.state = "sent"
        self.app.L.remember_batch(data)
        if self.app.top() is self: self.app.redraw(RD_FAST)

    def _box(self):
        w, h = 600.0, 430.0
        return (DW - w) / 2.0, (DH - h) / 2.0, w, h

    def draw(self, d):
        x, y, w, h = self._box()
        d.backdrop()
        d.round_rect(x, y, w, h, 28, WHITE)
        d.round_frame(x, y, w, h, 28, 3.0, BLACK)
        ix, iw = x + 34, w - 68
        dr = self.create.dr
        n = dr.total_drafts
        if self.state == "sending":
            d.text_box(BOLD, 14.0, ix, y + 30, iw, 48, CENTRE, BLACK, "Sending to the Studio…")
            d.text_box(SEMI, 10.5, ix, y + 100, iw, 40, CENTRE, DARK, self.step)
            d.round_rect(ix, y + 170, iw, 130, 18, PALE)
            d.text_wrap(SEMI, 11.0, ix + 20, y + 190, iw - 40, 3, 0, CENTRE, BLACK,
                        "Keep Images open a moment.\nThis card says when it's safe to close.")
            return
        if self.state == "failed":
            d.text_box(BOLD, 14.0, ix, y + 30, iw, 48, CENTRE, BLACK, "Not sent")
            d.text_wrap(SANS, 10.5, ix, y + 100, iw, 5, 0, CENTRE, DARK,
                        (self.err or "Something went wrong.") + "\n\nYour idea and sketch are still here: try again.")
            pill(d, 30, ix + iw / 2 - 110, y + h - 96, 220, 62, "OK", True, pt=12.0)
            return
        d.text_box(BOLD, 14.0, ix, y + 30, iw, 48, CENTRE, BLACK, "Sent: safe to close Images")
        np = dr.total_prompts
        what = ("Qwen4 is writing %d %s, then %d pictures are made" % (np, "prompt" if np == 1 else "prompts", n)
                if (self.sent or {}).get("pending") else "%d pictures are being made" % n)
        d.text_wrap(SANS, 10.5, ix, y + 96, iw, 5, 0, CENTRE, DARK,
                    "%s on ABVStudio, with Images closed or not.\nThey'll be in Images, under Recent batches." % what)
        bw = (iw - 20) / 2.0
        pill(d, 31, ix, y + h - 96, bw, 62, "Close Images", True, pt=11.5)
        pill(d, 32, ix + bw + 20, y + h - 96, bw, 62, "See progress", False, pt=11.5)

    def event(self, e):
        if e.type != "tap": return
        if self.state == "sending": return   # (nothing closes it before ABVStudio has it)
        if self.state == "failed":
            if e.hot in (30, HOT_BACK): self.app.pop()
            return
        if e.hot == 31:
            self.app.close()
        elif e.hot == 32 or e.hot == HOT_BACK:
            b = self.sent or {}
            self.app.pop()   # (the card)
            self.app.replace_top(BatchScreen, b.get("id"), b)


class CreateScreen(Screen):
    name, ticks = "images-create", True

    def __init__(self, app, draft=None):
        Screen.__init__(self, app)
        self.dr = draft or CreateDraft()
        self.rec_state = "off"   # "off" | "listening" | "transcribing"
        self.rec_path = ""
        self.busy_msg = ""
        self.err = ""

    def leave(self):
        if self.app.recording():
            self.app.record_stop()

    def _template_obj(self):
        return next((t for t in self.app.L.studio_templates() if t["id"] == self.dr.template), DEFAULT_TEMPLATES[0])

    def _style_obj(self):
        return next((s for s in self.app.L.studio_styles() if s["id"] == self.dr.style), DEFAULT_STYLES[0])

    def _toggle_voice(self):
        a = self.app
        if self.rec_state == "listening":
            a.record_stop()
            return
        if self.rec_state != "off":
            return
        self.err = ""
        self.rec_path = os.path.join(a.data, ".get", "voice-%d.wav" % int(time.time()))
        os.makedirs(os.path.dirname(self.rec_path), exist_ok=True)
        self.rec_state = "listening"
        a.redraw(RD_FAST)

        def on_rec(what, val):
            if what == "rec":
                self.rec_state = "listening"
                a.redraw(RD_FAST)
            elif what == "err":
                self.rec_state = "off"
                self.err = str(val or "Could not record")
                a.redraw(RD_FAST)
            elif what == "done":
                self.rec_state = "transcribing"
                a.redraw(RD_FAST)
                def on_tr(ok, txt):
                    self.rec_state = "off"
                    if ok and txt and txt.strip():
                        self.dr.intent = (self.dr.intent + " " + txt.strip()).strip() if self.dr.intent else txt.strip()
                    else:
                        self.err = str(txt or "Transcription failed")
                    if a.top() is self:
                        a.redraw(RD_FAST)
                a.transcribe(self.rec_path, on_tr)
        a.record(self.rec_path, on_rec, max_s=120, clean=False, wave=True)

    def _ensure_sketch_uploaded(self, then_fn):
        dr = self.dr
        if not dr.has_sketch() or (dr.sketch_id and not dr.sketch_dirty):
            then_fn()
            return
        if not self.app.wifi()[1]:
            self.err = "Wi-Fi is off: connect to reach ABVStudio."
            self.app.redraw(RD_FAST)
            return
        self.busy_msg = "Uploading sketch…"
        self.err = ""
        self.app.redraw(RD_FAST)
        payload = {
            "title": dr.title or (dr.intent[:40] if dr.intent else "Composition"),
            "width": dr.width,
            "height": dr.height,
            "strokes": dr.sketch_strokes,
            "pins": dr.sketch_pins,
            "project_id": dr.project_id,
            "project_name": dr.project_name,
            "new_project": bool(dr.auto_project and not dr.project_id and not dr.project_name),
        }
        def done(ok, data, err):
            if not ok or not isinstance(data, dict) or not data.get("sketch_id"):
                self.busy_msg = ""
                self.err = err or "Could not upload sketch"
                if self.app.top() is self:
                    self.app.redraw(RD_FAST)
                return
            dr.sketch_id = data["sketch_id"]
            if data.get("project_id") and not dr.project_id:
                dr.project_id = data["project_id"]
                if data.get("auto_project"):
                    dr.auto_project = True
            dr.sketch_dirty = False
            then_fn()
        self.app.L.ensure_net().studio_create_sketch(payload, done)

    def _queue(self):
        dr = self.dr
        if not dr.intent.strip():
            self.err = "Speak or type an idea first."
            self.app.redraw(RD_FAST)
            return
        if not self.app.wifi()[1]:
            self.err = "Wi-Fi is off: connect to reach ABVStudio."
            self.app.redraw(RD_FAST)
            return
        self.err = ""
        SendingPopup.over(self.app, self)

    def send_payloads(self):
        """What goes to ABVStudio for this draft: (what Qwen4 is asked, the batch it's for, less what Qwen4 writes)."""
        dr = self.dr
        is_cmp = dr.has_sketch() and dr.engine == "compare_all"
        eff_sketch_mode = "compare_all" if is_cmp else (dr.sketch_mode if dr.has_sketch() else "")
        refs = [{"take_id": r["take_id"], "role": "source" if r.get("kind") == "source" else "reference",
                 "note": r.get("note") or ""} for r in dr.refs]
        spread = "seeds" if is_cmp else ("explore" if dr.variations > 1 else "attempts")
        vdir = dr.vary_direction.strip() if (not is_cmp and dr.variations > 1) else ""
        comp = {
            "intent": dr.intent.strip(),
            "engine": "auto" if is_cmp else dr.engine,
            "template": dr.template,
            "style": dr.style,
            "refs": refs,
            "parent_take_id": dr.parent_take_id,
            "feedback": dr.intent.strip() if dr.parent_take_id else "",
            "attempts": 1 if is_cmp else dr.attempts,
            "variations": 1 if is_cmp else dr.variations,
            "varieties": 1 if is_cmp else dr.total_prompts,
            "spread": spread,
            "direction": vdir,
            "sketch_id": dr.sketch_id if dr.has_sketch() else "",
            "sketch_mode": eff_sketch_mode,
            "sketch_pins": dr.sketch_pins if dr.has_sketch() else [],
        }
        batch = {
            "title": dr.title or dr.intent.strip()[:48],
            "intent": dr.intent.strip(),
            "negative_prompt": dr.negative_prompt,
            "attempts": 1 if is_cmp else dr.attempts,
            "variations": 1 if is_cmp else dr.variations,
            "varieties": 1 if is_cmp else dr.total_prompts,
            "seeds": dr.seeds,
            "count": dr.total_drafts,
            "prompt_mode": "variations" if dr.variations > 1 else "attempts",
            "vary_direction": vdir,
            "template": dr.template,
            "style": dr.style,
            "engine": "compare_all" if is_cmp else dr.engine,
            "engine_requested": dr.engine,
            "fast": dr.fast,
            "width": dr.width,
            "height": dr.height,
            "steps": dr.steps,
            "guidance": dr.guidance if dr.guidance > 1.0 else None,
            "step_cache": dr.step_cache if dr.step_cache > 0 else None,
            "strength": dr.strength,
            "seed": dr.seed,
            "enhance_prompt": dr.enhance_prompt,
            "verify": dr.verify,
            "refs": [dict(r2, title=r.get("title") or "Asset", kind=r.get("kind") or "reference") for r, r2 in zip(dr.refs, refs)],
            "parent_take_id": dr.parent_take_id,
            "sketch_id": dr.sketch_id if dr.has_sketch() else "",
            "sketch_mode": eff_sketch_mode,
            "project_id": dr.project_id,
            "project_name": dr.project_name,
            "new_project": bool(dr.auto_project and not dr.project_id and not dr.project_name),
            "auto_name_project": bool(dr.auto_project and dr.project_id),
        }
        return comp, batch

    def draw(self, d):
        dr = self.dr
        L = self.app.L
        w = DW - 2 * MARGIN
        tpl = self._template_obj()
        sty = self._style_obj()
        d.clear(WHITE)
        hdr = ("Refine: " + dr.parent_title[:14]) if dr.parent_take_id else "Create"
        d.header(hdr, "Options", HOT_RIGHT)

        # ---- Row 1: Side-by-side Idea Card (left) + Live Vector Sketch Card (right) ----
        y = HEADER_H + 16
        row1_h = 360.0
        gap = 12.0
        idea_w = 398.0
        sk_w = w - idea_w - gap
        sk_x = MARGIN + idea_w + gap

        # Left: Idea card
        d.round_rect(MARGIN, y, idea_w, row1_h, 16, WHITE)
        d.round_frame(MARGIN, y, idea_w, row1_h, 16, 2.0, BLACK)
        if self.rec_state == "listening":
            d.vglyph(MARGIN + 22, y + 60, rows=3, cols=13)
            d.text_box(SANS, 9.5, MARGIN + 14, y + 216, idea_w - 28, 34, CENTRE, DARK, "Listening… tap Done")
        else:
            ph = (
                "Speak or tap to describe how to refine this image…"
                if dr.parent_take_id else
                "Speak or tap your idea — subjects, lighting, camera & mood."
            )
            d.text_wrap(SERIF if dr.intent else SANS, 10.8, MARGIN + 16, y + 16, idea_w - 32, 9, 0, LEFT,
                        BLACK if dr.intent else GRAY, dr.intent or ph)
            d.hot_plain(2, MARGIN + 6, y + 6, idea_w - 12, row1_h - 76)
        spk_lab = "■ Done" if self.rec_state == "listening" else ("Transcribing…" if self.rec_state == "transcribing" else "● Speak")
        pill(d, 1, MARGIN + 14, y + row1_h - 68, idea_w - 28, 54, spk_lab,
             self.rec_state == "listening", enabled=self.rec_state != "transcribing" and not self.busy_msg, pt=10.5)

        # Right: Live Vector Sketch Card
        sk_on = dr.has_sketch()
        d.round_rect(sk_x, y, sk_w, row1_h, 16, WHITE if sk_on else PALE)
        d.round_frame(sk_x, y, sk_w, row1_h, 16, 2.0, BLACK)
        if sk_on:
            draw_mini_sketch(d, sk_x + sk_w / 2.0, y + 148.0, sk_w - 26.0, 256.0,
                             dr.width, dr.height, dr.sketch_strokes, dr.sketch_pins)
            d.hot_plain(11, sk_x + 4, y + 4, sk_w - 8, row1_h - 72)
            # Top-left ✕ clear button (matching Style card below)
            pill(d, 12, sk_x + 10, y + 10, 38, 38, "✕", False, pt=10.0)
            # Bottom Loose | Med | Strict bar
            adh = dr.sketch_adherence()
            by = y + row1_h - 62
            pill(d, 80, sk_x + 10, by, 84, 48, "Loose", adh == "loose", pt=8.8)
            pill(d, 81, sk_x + 100, by, 84, 48, "Med", adh == "medium", pt=8.8)
            pill(d, 82, sk_x + 190, by, 88, 48, "Strict", adh == "strict", pt=8.8)
        else:
            bx, by_, brw, brh = draw_aspect_box(d, sk_x + sk_w / 2.0, y + 142.0, sk_w - 58.0, 210.0,
                                                dr.width, dr.height, filled=False, stroke=1.8, fill_g=WHITE)
            d.text_box(SEMI, 11.5, bx + 4, by_ + brh / 2.0 - 16, brw - 8, 32, CENTRE, BLACK, "+ Sketch")
            d.text_box(SANS, 8.8, sk_x + 12, y + row1_h - 62, sk_w - 24, 36, CENTRE, DARK, "Sketch or narrate")
            d.hot(11, sk_x, y, sk_w, row1_h, 16)
        y += row1_h + 16

        # ---- Row 2: Assets Strip + Template pill on right ----
        tpl_w = 186.0 if not dr.parent_take_id else 0.0
        max_ax = DW - MARGIN - (tpl_w + 8.0 if tpl_w else 0.0)
        ax = float(MARGIN)
        pill(d, 10, ax, y, 116, 44, "+ Asset", False, enabled=not self.busy_msg, pt=9.2)
        ax += 124.0
        if not dr.refs:
            d.text_box(SANS, 8.8, ax + 4, y, max_ax - ax - 6, 44, LEFT, GRAY,
                       self.app.fit_text("Attach characters, sets, props", SANS, 8.8, max_ax - ax - 6))
        else:
            for i, r in enumerate(dr.refs[:4]):
                nm = r.get("title") or "Asset"
                nt = (r.get("note") or "").strip()
                raw_lbl = ("★ %s · %s" % (nm, nt)) if nt else ("★ " + nm)
                lbl = self.app.fit_text(raw_lbl, SEMI, 8.8, 168)
                cw = max(84.0, min(186.0, self.app.text_w(SEMI, 8.8, lbl) + 22.0))
                if ax + cw > max_ax:
                    break
                pill(d, 200 + i, ax, y, cw, 44, lbl, True, pt=8.8)
                ax += cw + 8.0
        if tpl_w:
            tpl_lbl = self.app.fit_text(tpl["label"], SEMI, 9.0, tpl_w - 30) + " ▾"
            pill(d, 9, DW - MARGIN - tpl_w, y, tpl_w, 44, tpl_lbl, dr.template != "freeform", enabled=not self.busy_msg, pt=9.0)
        y += 60

        # ---- Row 3: Side-by-side Style Card + Visual Aspect Ratio Card ----
        card_h = 212.0
        card_gap = 14.0
        card_w = (w - card_gap) / 2.0

        sx = float(MARGIN)
        has_sty = sty["id"] != "none"
        d.round_rect(sx, y, card_w, card_h, 14, WHITE)
        d.round_frame(sx, y, card_w, card_h, 14, 1.8, BLACK)
        sp = os.path.join(L.pdir("styles"), sty["id"] + ".jpg")
        img_w, img_h = 196.0, 142.0
        ix, iy = sx + (card_w - img_w) / 2.0, y + 12.0
        if has_sty and os.path.exists(sp) and os.path.getsize(sp) > 0:
            d.image(sp, ix, iy, img_w, img_h, 0, None)
        else:
            d.round_rect(ix, iy, img_w, img_h, 8, PALE)
            d.text_box(SEMI, 10.5, ix + 8, iy, img_w - 16, img_h, CENTRE, DARK, sty["label"] if has_sty else "No Style")
        s_lbl = (sty["label"] + " ›") if has_sty else "Choose Style ›"
        d.text_box(SEMI, 10.5, sx + 10, y + card_h - 42, card_w - 20, 32, CENTRE, BLACK, s_lbl)
        d.hot(6, sx, y, card_w, card_h, 14)
        if has_sty:
            pill(d, 7, sx + 10, y + 10, 38, 38, "✕", False, pt=10.0)

        ax2 = MARGIN + card_w + card_gap
        d.round_rect(ax2, y, card_w, card_h, 14, WHITE)
        d.round_frame(ax2, y, card_w, card_h, 14, 1.8, BLACK)
        bx, by_, brw, brh = draw_aspect_box(d, ax2 + card_w / 2.0, y + 84.0, 200.0, 118.0,
                                            dr.width, dr.height, filled=False, stroke=2.6, fill_g=PALE)
        ar_lbl = aspect_label(dr.width, dr.height)
        if brw >= 54 and brh >= 34:
            d.text_box(SEMI, 10.5, bx + 2, by_, brw - 4, brh, CENTRE, BLACK, ar_lbl)
        d.disc(bx + brw, by_ + brh, 6.0, BLACK)
        d.text_box(SEMI, 10.0, ax2 + 10, y + card_h - 42, card_w - 20, 32, CENTRE, BLACK,
                   "%s · %d×%d ›" % (ar_lbl, dr.width, dr.height))
        d.hot(8, ax2, y, card_w, card_h, 14)
        y += card_h + 18

        # ---- Subtle Options summary strip (tappable -> Options) ----
        q_lbl = "Fast Drafts" if dr.fast else "Full Quality"
        canv_lbl = dr.project_name[:22] if dr.project_name else "New canvas"
        meta = "Model: %s · %s · %s" % (engine_label(dr.engine), q_lbl, canv_lbl)
        d.text_box(SANS, 8.8, MARGIN, y, w, 32, CENTRE, DARK, self.app.fit_text(meta, SANS, 8.8, w))
        d.hot_plain(HOT_RIGHT, MARGIN, y, w, 34)
        y += 42

        # ---- Row 4: Speakable Vary by… steering / exact-scene summary ----
        is_cmp = dr.has_sketch() and dr.engine == "compare_all"
        if not is_cmp:
            vd = (dr.vary_direction or "").strip()
            if dr.variations > 1:
                if vd:
                    preset_lbl = next((lbl for lbl, txt in VARY_PRESETS if txt == vd), "")
                    shown_vd = preset_lbl or (vd[5:].strip() if vd.lower().startswith("vary ") else vd)
                    vlab = "Vary by: " + self.app.fit_text(shown_vd, SEMI, 9.2, w - 150)
                    pill(d, 92, MARGIN, y, w - 54, 50.0, vlab, True, enabled=not self.busy_msg, pt=9.2)
                    pill(d, 93, MARGIN + w - 46, y + 3, 46.0, 44.0, "✕", False, enabled=not self.busy_msg, pt=9.5)
                else:
                    pill(d, 92, MARGIN, y, w, 50.0, "● Vary by… (camera angles, lighting, or speak)", False, enabled=not self.busy_msg, pt=9.2)
            else:
                note = (
                    "%d phrasings of your exact scene" % dr.attempts
                    if dr.attempts > 1 else
                    "1 direct prompt of your exact scene"
                )
                vw_btn = 196.0
                d.text_box(SANS, 8.8, MARGIN + 2, y, w - vw_btn - 12, 50.0, LEFT, DARK,
                           self.app.fit_text(note, SANS, 8.8, w - vw_btn - 12))
                pill(d, 92, DW - MARGIN - vw_btn, y, vw_btn, 50.0, "● Vary by…", False, enabled=not self.busy_msg, pt=9.2)
            y += 60

        if self.err:
            d.text_box(SANS, 9.5, MARGIN, y, w, 30, CENTRE, BLACK, self.err)
        elif self.busy_msg:
            d.text_box(SEMI, 10.0, MARGIN, y, w, 30, CENTRE, BLACK, self.busy_msg)

        # ---- Bottom Bar: [ n attempts ▾ ] × [ m variations ▾ ] × [ s seeds ▾ ] = b   [ Queue ] ----
        draw_batch_bar(
            d, DH - 92, dr.attempts, dr.variations, dr.seeds, dr.total_drafts,
            busy_msg=self.busy_msg,
            enabled=self.rec_state == "off",
            compare_all=is_cmp,
        )

    def event(self, e):
        dr = self.dr
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.hot == HOT_RIGHT:
            self.app.push(OptionsScreen, dr)
            return
        if e.hot == 9:
            tpls = [(t["id"], t["label"]) for t in self.app.L.studio_templates()[:6]]
            def picked_tpl(tid):
                dr.template = tid
                if not dr.custom_aspect:
                    t = next((x for x in self.app.L.studio_templates() if x["id"] == tid), None)
                    if t:
                        dr.width, dr.height = t.get("width", 768), t.get("height", 1024)
                self.app.redraw(RD_FAST)
            self.app.backdrop()
            self.app.push(ChoicePopup, "Template", tpls, dr.template, picked_tpl, 2)
            return
        if e.hot == 1:
            self._toggle_voice()
            return
        if e.hot == 2:
            def save_txt(txt):
                dr.intent = txt
                self.app.redraw(RD_FAST)
            self.app.push(PromptEditScreen, "Describe Your Idea", dr.intent, save_txt,
                          "Speak via the keyboard mic or type. Qwen4 will expand this into prompts.", False)
            return
        if e.hot == 6:
            def picked_style(sid):
                dr.style = sid
                self.app.redraw(RD_FAST)
            self.app.push(StylePickerScreen, dr.style, picked_style)
            return
        if e.hot == 7:
            dr.style = "none"
            self.app.redraw(RD_FAST)
            return
        if e.hot == 8:
            def picked_aspect(nw, nh):
                dr.width, dr.height = nw, nh
                dr.custom_aspect = True
                if dr.has_sketch():
                    dr.sketch_id = ""
                    dr.sketch_dirty = True
                self.app.redraw(RD_FAST)
            self.app.push(AspectPickerScreen, dr.width, dr.height, picked_aspect)
            return
        if e.hot == 11:
            self.app.push(sketch_ui.SketchScreen, dr, lambda: self.app.redraw(RD_FLASH))
            return
        if e.hot == 12:
            def drop_sketch():
                dr.sketch_strokes, dr.sketch_pins, dr.sketch_id, dr.sketch_dirty = [], [], "", False
                if dr.engine == "compare_all":
                    dr.engine = "auto"
                self.app.redraw(RD_FAST)
            kit.Confirm.ask(self.app, e, "Remove sketch?", "Clear the attached sketch from this draft.", drop_sketch, yes="Remove")
            return
        if e.hot in (80, 81, 82):
            dr.set_sketch_adherence("loose" if e.hot == 80 else ("medium" if e.hot == 81 else "strict"))
            self.app.redraw(RD_FAST)
            return
        if e.hot == 92:
            def save_vdir(txt):
                dr.vary_direction = txt
                if txt and dr.variations <= 1:
                    dr.set_variations(3)
                self.app.redraw(RD_FAST)
            self.app.backdrop()
            self.app.push(VaryDirectionSheet, dr.vary_direction, save_vdir)
            return
        if e.hot == 93:
            dr.vary_direction = ""
            self.app.redraw(RD_FAST)
            return
        if e.hot == 10:
            def picked_refs(refs):
                old_notes = {r["take_id"]: r.get("note", "") for r in dr.refs}
                for r in refs:
                    r["note"] = r.get("note") or old_notes.get(r["take_id"], "")
                dr.refs = refs
                dr.op = "edit" if (dr.refs or dr.parent_take_id) else "generate"
                self.app.redraw(RD_FAST)
            self.app.push(AssetPickerScreen, dr.refs, picked_refs)
            return
        if 200 <= e.hot < 210:
            idx = e.hot - 200
            if idx < len(dr.refs):
                ref = dr.refs[idx]
                def save_note(txt):
                    if idx < len(dr.refs):
                        dr.refs[idx]["note"] = txt
                    self.app.redraw(RD_FAST)
                def remove_ref():
                    if idx < len(dr.refs):
                        dr.refs.pop(idx)
                        dr.op = "edit" if (dr.refs or dr.parent_take_id) else "generate"
                    self.app.redraw(RD_FAST)
                self.app.backdrop()
                self.app.push(AssetNoteSheet, ref, save_note, remove_ref)
            return
        if e.hot == 30:
            opts = [(n, "%d %s" % (n, "attempt" if n == 1 else "attempts")) for n in ATTEMPT_CHOICES]
            def set_a(n):
                dr.set_attempts(n)
                self.app.redraw(RD_FAST)
            self.app.backdrop()
            self.app.push(ChoicePopup, "Attempts per Variation", opts, dr.attempts, set_a, 3)
            return
        if e.hot == 32:
            opts = [(n, "%d %s" % (n, "variation" if n == 1 else "variations")) for n in VARIETY_CHOICES]
            def set_v(n):
                dr.set_variations(n)
                self.app.redraw(RD_FAST)
            self.app.backdrop()
            self.app.push(ChoicePopup, "Prompt Variations", opts, dr.variations, set_v, 3)
            return
        if e.hot == 31:
            opts = [(n, "%d %s" % (n, "seed" if n == 1 else "seeds")) for n in SEED_CHOICES]
            def set_s(n):
                dr.set_seeds(n)
                self.app.redraw(RD_FAST)
            self.app.backdrop()
            self.app.push(ChoicePopup, "Seeds per Prompt", opts, dr.seeds, set_s, 4)
            return
        if e.hot == 70:
            self._queue()


# ---- Add More Prompt Varieties Screen (steering note for Qwen4 + n×m Queue bar) --------------------------------------
class AddVarietiesScreen(Screen):
    name, ticks = "images-add-varieties", True

    def __init__(self, app, batch, on_done):
        Screen.__init__(self, app)
        self.batch = batch
        self.on_done = on_done
        self.direction = ""
        self.varieties = 2
        self.seeds = max(1, min(8, int((batch.get("draft") or {}).get("seeds") or 2)))
        self.rec_state = "off"
        self.rec_path = ""
        self.busy_msg = ""
        self.err = ""

    def leave(self):
        if self.app.recording():
            self.app.record_stop()

    def _toggle_voice(self):
        a = self.app
        if self.rec_state == "listening":
            a.record_stop()
            return
        if self.rec_state != "off":
            return
        self.err = ""
        self.rec_path = os.path.join(a.data, ".get", "var-dir-%d.wav" % int(time.time()))
        os.makedirs(os.path.dirname(self.rec_path), exist_ok=True)
        self.rec_state = "listening"
        a.redraw(RD_FAST)

        def on_rec(what, val):
            if what == "rec":
                self.rec_state = "listening"
                a.redraw(RD_FAST)
            elif what == "err":
                self.rec_state = "off"
                self.err = str(val or "Could not record")
                a.redraw(RD_FAST)
            elif what == "done":
                self.rec_state = "transcribing"
                a.redraw(RD_FAST)
                def on_tr(ok, txt):
                    self.rec_state = "off"
                    if ok and txt and txt.strip():
                        self.direction = (self.direction + " " + txt.strip()).strip() if self.direction else txt.strip()
                    else:
                        self.err = str(txt or "Transcription failed")
                    if a.top() is self:
                        a.redraw(RD_FAST)
                a.transcribe(self.rec_path, on_tr)
        a.record(self.rec_path, on_rec, max_s=60, clean=False, wave=True)

    def _submit(self):
        if not self.app.wifi()[1]:
            self.err = "Wi-Fi is off."
            self.app.redraw(RD_FAST)
            return
        self.busy_msg = "Qwen4 writing…"
        self.err = ""
        self.app.redraw(RD_FAST)
        payload = {"varieties": self.varieties, "seeds": self.seeds, "direction": self.direction.strip()}
        def done(ok, data, err):
            self.busy_msg = ""
            if not ok or not isinstance(data, dict):
                self.err = err or "Could not add prompt varieties"
                if self.app.top() is self:
                    self.app.redraw(RD_FAST)
                return
            self.app.L.remember_batch(data)
            self.app.pop()
            if self.on_done:
                self.on_done(data)
        self.app.L.ensure_net().studio_add_varieties(self.batch["id"], payload, done)

    def draw(self, d):
        w = DW - 2 * MARGIN
        d.clear(WHITE)
        d.header("Add Prompt Varieties")
        y = HEADER_H + 16

        # Context: original idea + existing group labels
        idea = (self.batch.get("intent") or self.batch.get("title") or "").strip()
        if idea:
            d.text(SANS, 8.5, MARGIN, y, GRAY, "ORIGINAL IDEA")
            y += 24
            y = d.text_wrap(SANS, 9.8, MARGIN, y, w, 2, 0, LEFT, DARK, idea) + 12

        groups = self.batch.get("groups") or []
        if groups:
            tried = " · ".join((g.get("label") or ("Variety %d" % (i + 1))) for i, g in enumerate(groups[:6]))
            d.text(SANS, 8.5, MARGIN, y, GRAY, "ALREADY TRIED (%d)" % len(groups))
            y += 24
            y = d.text_wrap(SANS, 9.0, MARGIN, y, w, 2, 0, LEFT, GRAY, tried) + 16

        # Steering box for Qwen4
        d.text(SANS, 8.5, MARGIN, y, GRAY, "HOW SHOULD QWEN VARY THE PROMPT? (OPTIONAL)")
        y += 26
        bh = 330.0
        d.round_rect(MARGIN, y, w, bh, 16, WHITE)
        d.round_frame(MARGIN, y, w, bh, 16, 2.0, BLACK)
        if self.rec_state == "listening":
            d.vglyph(MARGIN + 24, y + 60, rows=3, cols=22)
            d.text_box(SANS, 9.5, MARGIN + 16, y + 196, w - 32, 34, CENTRE, DARK, "Listening… tap Done")
        else:
            ph = "Optional steering (e.g. 'darker stormy mood, closer camera, silhouette backlight').\n\nLeave blank and Qwen4 will automatically pick fresh angles distinct from earlier groups."
            d.text_wrap(SERIF if self.direction else SANS, 10.8, MARGIN + 18, y + 18, w - 36, 7, 0, LEFT,
                        BLACK if self.direction else GRAY, self.direction or ph)
            d.hot_plain(2, MARGIN + 8, y + 8, w - 16, bh - 80)
        spk_lab = "■ Done" if self.rec_state == "listening" else ("Transcribing…" if self.rec_state == "transcribing" else "● Speak Direction")
        pill(d, 1, MARGIN + 16, y + bh - 68, w - 32, 54, spk_lab,
             self.rec_state == "listening", enabled=self.rec_state != "transcribing" and not self.busy_msg, pt=10.5)
        y += bh + 20

        if self.err:
            d.text_box(SANS, 9.5, MARGIN, y, w, 32, CENTRE, BLACK, self.err)
        elif self.busy_msg:
            d.text_box(SEMI, 10.0, MARGIN, y, w, 32, CENTRE, BLACK, self.busy_msg)

        draw_queue_bar(
            d, DH - 92, self.varieties, self.seeds, self.varieties * self.seeds,
            busy_msg=self.busy_msg, enabled=self.rec_state == "off",
        )

    def event(self, e):
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.hot == 1:
            self._toggle_voice()
            return
        if e.hot == 2:
            def save_dir(txt):
                self.direction = txt
                self.app.redraw(RD_FAST)
            self.app.push(PromptEditScreen, "How to Vary Prompt", self.direction, save_dir,
                          "Optional guidance for Qwen4 on these new prompt varieties.", False)
            return
        if e.hot == 30:
            opts = [(n, "%d %s" % (n, "variety" if n == 1 else "varieties")) for n in VARIETY_CHOICES]
            def set_v(n):
                self.varieties = n
                self.app.redraw(RD_FAST)
            self.app.backdrop()
            self.app.push(ChoicePopup, "New Varieties", opts, self.varieties, set_v, 3)
            return
        if e.hot == 31:
            opts = [(n, "%d %s" % (n, "seed" if n == 1 else "seeds")) for n in SEED_CHOICES]
            def set_s(n):
                self.seeds = n
                self.app.redraw(RD_FAST)
            self.app.backdrop()
            self.app.push(ChoicePopup, "Seeds per Variety", opts, self.seeds, set_s, 4)
            return
        if e.hot == 70:
            self._submit()


# ---- Single Prompt Group Grid Screen (all seeds of one prompt + full prompt viewer) ----------------------------------
class GroupGridScreen(Screen):
    name, ticks = "images-group", True

    def __init__(self, app, batch_id, node_id, batch):
        Screen.__init__(self, app)
        self.bid = batch_id
        self.nid = node_id
        self.batch = batch or {}
        self.page = 0
        self.polling = False
        self.last_poll = 0.0

    def _group(self):
        for g in (self.batch.get("groups") or []):
            if g.get("node_id") == self.nid:
                return g
        return {"node_id": self.nid, "label": "Group", "prompt": "", "slots": []}

    def resume(self):
        self.app.redraw(RD_FLASH)
        self._poll(force=True)

    def _poll(self, force=False):
        if self.polling or not self.app.wifi()[1]:
            return
        now_t = time.monotonic()
        if not force and now_t - self.last_poll < 2.5:
            return
        self.polling, self.last_poll = True, now_t
        def got(ok, data, err):
            self.polling = False
            if ok and isinstance(data, dict):
                self.batch = data
                self.app.L.remember_batch(data)
                self._fetch_thumbs()
            if self.app.top() is self:
                self.app.redraw(RD_FAST)
        self.app.L.ensure_net().studio_batch(self.bid, got)

    def _fetch_thumbs(self):
        L = self.app.L
        slots = self._group().get("slots") or []
        ids = [s["take_id"] for s in slots[self.page * 9 : (self.page + 2) * 9] if s.get("take_id") and not L.have("grid", s["take_id"])]
        if ids:
            L.want_thumbs = " ".join(ids[:12])
            L.kick()

    def _add_seeds(self, n):
        self.app.toast("Queueing +%d seeds…" % n)
        def done(ok, data, err):
            if ok and isinstance(data, dict):
                self.batch = data
                self.app.L.remember_batch(data)
            if self.app.top() is self:
                self.app.redraw(RD_FAST)
        self.app.L.ensure_net().studio_group_more(self.bid, self.nid, n, done)

    def draw(self, d):
        L = self.app.L
        g = self._group()
        d.clear(WHITE)
        d.header_n(g.get("label") or "Group", [("+ Seeds", HOT_RIGHT), ("Prompt", 5)])

        slots = g.get("slots") or []
        per = 9
        npages = max(1, (len(slots) + per - 1) // per)
        self.page = min(self.page, npages - 1)
        edge, gap = 8.0, 6.0
        y0 = HEADER_H + 10.0
        foot_y = (PAGER_Y - 6.0) if npages > 1 else (DH - 10.0)
        cols, rows = 3, 3
        cw = (DW - 2 * edge - (cols - 1) * gap) / cols
        ch = (foot_y - y0 - (rows - 1) * gap) / rows

        page_slots = slots[self.page * per : (self.page + 1) * per]
        for idx, s in enumerate(page_slots):
            r, c = divmod(idx, cols)
            x, y = edge + c * (cw + gap), y0 + r * (ch + gap)
            tid = s.get("take_id")
            st = s.get("status") or "queued"
            if tid and L.have_real("grid", tid):
                d.image(L.pic_path("grid", tid), x, y, cw, ch, 0, None)
                if L.is_starred(tid, s.get("starred", False)):
                    star_badge(d, x + 22, y + 22, True)
                d.hot_plain(100 + idx, x, y, cw, ch)
            else:
                d.round_rect(x, y, cw, ch, 8, PALE if st == "queued" else WHITE)
                d.round_frame(x, y, cw, ch, 8, 1.5, GRAY if st == "queued" else BLACK)
                txt = ("%d/%d" % (s.get("step") or 0, s.get("total_steps") or 0)) if st == "running" else ("Loading…" if tid else "Queued")
                d.text_box(SEMI if st == "running" else SANS, 9.5, x + 6, y, cw - 12, ch, CENTRE, DARK, txt)
                if tid:
                    d.hot_plain(100 + idx, x, y, cw, ch)
        if npages > 1:
            d.pager(PAGER_Y, self.page, npages)

    def tick(self):
        self.app.L.kick()
        if int(self.batch.get("active") or 0) > 0:
            self._poll(False)

    def event(self, e):
        g = self._group()
        slots = g.get("slots") or []
        per = 9
        npages = max(1, (len(slots) + per - 1) // per)
        if e.type == "tap" and e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.type == "tap" and e.hot == 5:
            self.app.backdrop()
            eng_note = "Engine: %s" % engine_label(g.get("engine") or self.batch.get("engine"))
            self.app.push(PromptViewSheet, g.get("label") or "Prompt", g.get("prompt") or "", eng_note)
            return
        if e.type == "tap" and e.hot == HOT_RIGHT:
            opts = [(n, "+%d %s" % (n, "seed" if n == 1 else "seeds")) for n in MORE_SEED_CHOICES]
            self.app.backdrop()
            self.app.push(ChoicePopup, "More Seeds for Group", opts, 2, self._add_seeds, 2)
            return
        p = slate.pager_event(e, self.page, npages, PG_POP)
        if p is not None:
            if p >= 0 and p != self.page:
                self.page = p
                self._fetch_thumbs()
                self.app.redraw(RD_FAST)
            return
        if e.type == "tap" and 100 <= e.hot < 100 + per:
            idx = self.page * per + (e.hot - 100)
            if idx < len(slots) and slots[idx].get("take_id"):
                done_items = [s for s in slots if s.get("take_id")]
                self.app.open_take_list(done_items, slots[idx]["take_id"], title=g.get("label") or "")


# ---- Live Prompt-Grouped Batch Screen (Grouped by Prompt, Listed by Seed + Edit + Add Varieties) ---------------------
class BatchScreen(Screen):
    name, ticks = "images-batch", True
    GROUPS_PER_PAGE = 3

    def __init__(self, app, batch_id, initial=None):
        Screen.__init__(self, app)
        self.bid = batch_id
        self.batch = initial or {"id": batch_id, "title": "Batch", "slots": [], "groups": [], "total": 0, "done": 0, "active": 1}
        self.flt = "all"   # "all" | "starred" | "liked"
        self.page = 0
        self.last_poll = 0.0
        self.polling = False
        self.err = ""

    def enter(self):
        self._poll(force=True)

    def resume(self):
        self.app.redraw(RD_FLASH)
        self._poll(force=True)

    def _poll(self, force=False):
        if self.polling or not self.app.wifi()[1]:
            return
        now_t = time.monotonic()
        if not force and now_t - self.last_poll < 2.5:
            return
        self.polling = True
        self.last_poll = now_t
        def got(ok, data, err):
            self.polling = False
            if ok and isinstance(data, dict):
                if data.get("id") and not data.get("pending"): self.bid = data["id"]   # (a sending's batch, once made)
                self.batch = data
                self.app.L.remember_batch(data)
                self._fetch_done_thumbs()
                self.err = ""
            elif err:
                self.err = err
            if self.app.top() is self:
                self.app.redraw(RD_FAST)
        self.app.L.ensure_net().studio_batch(self.bid, got)

    def _groups(self):
        raw = self.batch.get("groups") or []
        if not raw and (self.batch.get("slots") or []):
            # Fallback grouping for older batch summaries without explicit `groups`.
            by_nid = {}
            order = []
            for s in self.batch.get("slots") or []:
                nid = s.get("node_id") or "g0"
                if nid not in by_nid:
                    order.append(nid)
                    by_nid[nid] = {
                        "node_id": nid,
                        "label": s.get("label") or ("Variety %d" % len(order)),
                        "prompt": s.get("prompt") or "",
                        "slots": [],
                    }
                by_nid[nid]["slots"].append(s)
            raw = [by_nid[nid] for nid in order]
        if self.flt == "all":
            return raw
        out = []
        for g in raw:
            sl = [
                s for s in (g.get("slots") or [])
                if (self.flt == "starred" and self.app.L.is_starred(s.get("take_id") or "", bool(s.get("starred"))))
                or (self.flt == "liked" and (s.get("vote") or 0) > 0)
            ]
            if sl:
                out.append({**g, "slots": sl})
        return out

    def _fetch_done_thumbs(self):
        L = self.app.L
        groups = self._groups()
        vis_g = groups[self.page * self.GROUPS_PER_PAGE : (self.page + 2) * self.GROUPS_PER_PAGE]
        ids = []
        for g in vis_g:
            for s in (g.get("slots") or [])[:4]:
                tid = s.get("take_id")
                if tid and not L.have("grid", tid):
                    ids.append(tid)
        if ids:
            L.want_thumbs = " ".join(list(dict.fromkeys(ids))[:12])
            L.kick()
            return
        if not L.busy and not L.want_ahead:
            for g in groups[self.page * self.GROUPS_PER_PAGE : (self.page + 1) * self.GROUPS_PER_PAGE]:
                for s in (g.get("slots") or [])[:3]:
                    tid = s.get("take_id")
                    if tid and not L.have("full", tid):
                        L.want_ahead = tid
                        L.kick()
                        return

    def _stop_batch(self):
        def do_stop():
            self.app.L.ensure_net().studio_cancel_batch(self.bid, False, lambda ok, d, e: self._after_action(ok, d, e))
        q = int(self.batch.get("queued") or 0)
        if q > 1:
            kit.Confirm.ask(self.app, None, "Stop remaining %d drafts?" % q,
                            "Finished images are kept. The current image finishes, and queued drafts are cancelled.", do_stop)
        else:
            do_stop()

    def _add_group_seeds(self, node_id, n):
        self.app.L.ensure_net().studio_group_more(self.bid, node_id, n, lambda ok, d, e: self._after_action(ok, d, e))

    def _after_action(self, ok, data, err):
        if ok and isinstance(data, dict):
            self.batch = data
            self.app.L.remember_batch(data)
            self._fetch_done_thumbs()
        elif err:
            self.err = err
        if self.app.top() is self:
            self.app.redraw(RD_FAST)

    def _subtitle(self):
        b = self.batch
        if b.get("pending"): return b.get("status_text") or "Qwen4 writing the prompts…"
        eng = engine_label(b.get("engine"))
        if (b.get("engine_requested") or "") == "auto" and b.get("engine"):
            parts = ["Auto → " + eng]
        else:
            parts = [eng]
        if b.get("sketch_mode"):
            sm = b["sketch_mode"]
            parts.append("Strict sketch" if sm == "control_turbo_strict" else ("Medium sketch" if sm.startswith("control_") else ("All 5 sketch" if sm == "compare_all" else "Loose sketch")))
        done, tot = int(b.get("done") or 0), int(b.get("total") or 0)
        active = int(b.get("active") or 0)
        if active:
            eta = fmt_eta(b.get("est_remaining_s"))
            parts.append("%d/%d%s" % (done, tot, (" · " + eta) if eta else " running"))
        else:
            parts.append("%d/%d done" % (done, tot))
        return " · ".join(p for p in parts if p)

    def draw(self, d):
        L = self.app.L
        b = self.batch
        edge = 10.0
        d.clear(WHITE)
        active = int(b.get("active") or 0)
        if b.get("pending"):   # (a sending: Qwen4 still writing, or it failed; nothing to stop or edit yet)
            d.header(b.get("title") or "Batch")
        elif active:
            d.header_n(b.get("title") or "Batch", [("Stop", HOT_RIGHT), ("Edit", 4)])
        else:
            d.header(b.get("title") or "Batch", "Edit", HOT_RIGHT)

        # Compact model / progress subtitle
        d.text_box(SANS, 8.5, edge + 4, HEADER_H + 2, DW - 2 * edge - 8, 26, LEFT, DARK,
                   self.app.fit_text(self._subtitle(), SANS, 8.5, DW - 2 * edge - 8))

        # Filter pills
        slots_all = b.get("slots") or []
        n_star = sum(1 for s in slots_all if L.is_starred(s.get("take_id") or "", bool(s.get("starred"))))
        n_like = sum(1 for s in slots_all if (s.get("vote") or 0) > 0)
        flts = [("all", "All (%d)" % len(slots_all)), ("starred", "★ Starred (%d)" % n_star), ("liked", "Liked (%d)" % n_like)]
        fy = HEADER_H + 30
        fw = (DW - 2 * edge - 12) / 3.0
        for i, (fk, fl) in enumerate(flts):
            pill(d, 10 + i, edge + i * (fw + 6), fy, fw, 34, fl, self.flt == fk, pt=8.8)

        groups = self._groups()
        npages = max(1, (len(groups) + self.GROUPS_PER_PAGE - 1) // self.GROUPS_PER_PAGE)
        self.page = min(self.page, npages - 1)
        y0 = fy + 42
        add_h = 50.0
        add_y = (PAGER_Y - add_h - 10.0) if npages > 1 else (DH - add_h - 16.0)

        if not groups:
            d.text_wrap(SANS, 11, MARGIN, y0 + 80, DW - 2 * MARGIN, 4, 0, CENTRE, DARK,
                        "No starred images in this batch yet.\n\nTap any image and tap ★ to favorite it."
                        if self.flt == "starred" else
                        ("Didn't start: %s\n\nOpen Create to send it again." % (b.get("error") or "ABVStudio failed")
                         if b.get("pending") == "failed" else
                         "Qwen4 is writing the prompts.\n\nThe pictures follow on ABVStudio: Images may be closed."
                         if b.get("pending") else "No drafts here yet."))
        else:
            page_groups = groups[self.page * self.GROUPS_PER_PAGE : (self.page + 1) * self.GROUPS_PER_PAGE]
            slot_h = (add_y - 10.0 - y0) / self.GROUPS_PER_PAGE
            strip_gap = 6.0
            cols = 4
            cw = (DW - 2 * edge - (cols - 1) * strip_gap) / cols

            for gi, g in enumerate(page_groups):
                abs_gi = self.page * self.GROUPS_PER_PAGE + gi
                gy = y0 + gi * slot_h
                # Group header row: "1. Golden hour low angle"   "2 pics ›"
                glabel = "%d. %s" % (abs_gi + 1, g.get("label") or ("Variety %d" % (abs_gi + 1)))
                gslots = g.get("slots") or []
                cnt_txt = "%d %s ›" % (len(gslots), "pic" if len(gslots) == 1 else "pics")
                d.text_box(SEMI, 9.8, edge + 2, gy, DW - 2 * edge - 110, 30, LEFT, BLACK,
                           self.app.fit_text(glabel, SEMI, 9.8, DW - 2 * edge - 110))
                d.text_box(SEMI, 8.8, DW - edge - 104, gy, 102, 30, RIGHT, DARK, cnt_txt)
                d.hot_plain(50 + gi, edge, gy - 2, DW - 2 * edge, 34)

                # Strip of up to 3 seed thumbnails + "+ Seeds" tile
                sy = gy + 32.0
                ch = slot_h - 42.0
                shown_slots = gslots[:3]
                for si, s in enumerate(shown_slots):
                    sx = edge + si * (cw + strip_gap)
                    tid = s.get("take_id")
                    st = s.get("status") or "queued"
                    hot_id = 100 + gi * 4 + si
                    if tid and L.have_real("grid", tid):
                        d.image(L.pic_path("grid", tid), sx, sy, cw, ch, 0, None)
                        if L.is_starred(tid, s.get("starred", False)):
                            star_badge(d, sx + 20, sy + 20, True)
                        d.hot_plain(hot_id, sx, sy, cw, ch)
                    else:
                        d.round_rect(sx, sy, cw, ch, 8, PALE if st == "queued" else WHITE)
                        d.round_frame(sx, sy, cw, ch, 8, 1.5, GRAY if st == "queued" else BLACK)
                        if st == "running":
                            step, tot_s = int(s.get("step") or 0), int(s.get("total_steps") or 0)
                            d.text_box(SEMI, 9.5, sx + 4, sy + ch / 2 - 20, cw - 8, 24, CENTRE, BLACK,
                                       ("%d/%d" % (step, tot_s)) if tot_s else "Running")
                            if tot_s > 0:
                                d.progress_bar(sx + 14, sy + ch / 2 + 12, cw - 28, 6, step / float(tot_s))
                        elif st == "failed":
                            d.text_box(SANS, 9.0, sx + 4, sy, cw - 8, ch, CENTRE, DARK, "Failed")
                        elif st == "cancelled":
                            d.text_box(SANS, 9.0, sx + 4, sy, cw - 8, ch, CENTRE, GRAY, "Stopped")
                        elif tid:
                            d.text_box(SANS, 9.0, sx + 4, sy, cw - 8, ch, CENTRE, DARK, "Loading…")
                            d.hot_plain(hot_id, sx, sy, cw, ch)
                        else:
                            d.text_box(SANS, 9.0, sx + 4, sy, cw - 8, ch, CENTRE, GRAY, "Queued")

                # "+ Seeds" tile right after the last shown thumbnail (column len(shown_slots), max col 3)
                if self.flt == "all":
                    plus_col = min(3, len(shown_slots))
                    px = edge + plus_col * (cw + strip_gap)
                    if len(gslots) > 3:
                        # Top half: "+N more ›" (opens GroupGrid), Bottom half: "+ Seeds"
                        hh = (ch - 6.0) / 2.0
                        d.round_rect(px, sy, cw, hh, 10, PALE)
                        d.round_frame(px, sy, cw, hh, 10, 1.8, BLACK)
                        d.text_box(SEMI, 9.5, px + 6, sy, cw - 12, hh, CENTRE, BLACK, "+%d more ›" % (len(gslots) - 3))
                        d.hot(50 + gi, px, sy, cw, hh, 10)
                        d.round_rect(px, sy + hh + 6.0, cw, hh, 10, WHITE)
                        d.round_frame(px, sy + hh + 6.0, cw, hh, 10, 1.8, BLACK)
                        d.text_box(SEMI, 9.5, px + 6, sy + hh + 6.0, cw - 12, hh, CENTRE, BLACK, "+ Seeds")
                        d.hot(60 + gi, px, sy + hh + 6.0, cw, hh, 10)
                    else:
                        d.round_rect(px, sy, cw, ch, 10, WHITE)
                        d.round_frame(px, sy, cw, ch, 10, 1.8, BLACK)
                        d.text_box(BOLD, 16.0, px, sy + ch / 2 - 28, cw, 30, CENTRE, BLACK, "+")
                        d.text_box(SEMI, 9.0, px + 4, sy + ch / 2 + 4, cw - 8, 26, CENTRE, DARK, "More seeds")
                        d.hot(60 + gi, px, sy, cw, ch, 10)

        # Bottom "+ Add Prompt Varieties" button
        pill(d, 70, MARGIN, add_y, DW - 2 * MARGIN, add_h, "+ Make Another Prompt Variety", False, pt=10.5)
        if npages > 1:
            d.pager(PAGER_Y, self.page, npages)

    def tick(self):
        self.app.L.kick()
        if int(self.batch.get("active") or 0) > 0:
            self._poll(False)

    def event(self, e):
        groups = self._groups()
        npages = max(1, (len(groups) + self.GROUPS_PER_PAGE - 1) // self.GROUPS_PER_PAGE)
        if e.type == "tap" and e.hot == HOT_BACK:
            self.app.pop()
            return
        p = slate.pager_event(e, self.page, npages, PG_POP)
        if p is not None:
            if p >= 0 and p != self.page:
                self.page = p
                self._fetch_done_thumbs()
                self.app.redraw(RD_FAST)
            return
        if e.type != "tap":
            return

        active = int(self.batch.get("active") or 0)
        if self.batch.get("pending") and e.hot in (HOT_RIGHT, 4): return
        if (e.hot == HOT_RIGHT and not active) or e.hot == 4:
            # Re-open CreateScreen with EVERY saved variable of this batch!
            self.app.push(CreateScreen, CreateDraft.from_batch(self.batch))
            return
        if e.hot == HOT_RIGHT and active:
            self._stop_batch()
            return
        if 10 <= e.hot < 13:
            self.flt = ["all", "starred", "liked"][e.hot - 10]
            self.page = 0
            self.app.redraw(RD_FAST)
            return

        page_groups = groups[self.page * self.GROUPS_PER_PAGE : (self.page + 1) * self.GROUPS_PER_PAGE]
        # Tap group header (or "+N more ›") -> GroupGridScreen
        if 50 <= e.hot < 50 + len(page_groups):
            g = page_groups[e.hot - 50]
            self.app.push(GroupGridScreen, self.bid, g["node_id"], self.batch)
            return
        # Tap "+ Seeds" on a group -> ChoicePopup [1, 2, 4, 8]
        if 60 <= e.hot < 60 + len(page_groups):
            g = page_groups[e.hot - 60]
            nid = g["node_id"]
            opts = [(n, "+%d %s" % (n, "seed" if n == 1 else "seeds")) for n in MORE_SEED_CHOICES]
            self.app.backdrop()
            self.app.push(ChoicePopup, "More Seeds · " + (g.get("label") or "Group")[:18], opts, 2,
                          lambda n, nid=nid: self._add_group_seeds(nid, n), 2)
            return
        # Tap "+ Make Another Prompt Variety" -> AddVarietiesScreen
        if e.hot == 70:
            def after_added(new_batch):
                self.batch = new_batch
                self.flt = "all"
                new_groups = self._groups()
                self.page = max(0, (len(new_groups) - 1) // self.GROUPS_PER_PAGE)
                self._fetch_done_thumbs()
                self.app.redraw(RD_FAST)
            self.app.push(AddVarietiesScreen, self.batch, after_added)
            return
        # Tap a thumbnail inside a group strip -> View
        if 100 <= e.hot < 100 + self.GROUPS_PER_PAGE * 4:
            gi = (e.hot - 100) // 4
            si = (e.hot - 100) % 4
            if gi < len(page_groups):
                gslots = page_groups[gi].get("slots") or []
                if si < len(gslots) and gslots[si].get("take_id"):
                    chosen_tid = gslots[si]["take_id"]
                    done_items = []
                    for g in groups:
                        for s in (g.get("slots") or []):
                            if s.get("take_id"):
                                done_items.append(s)
                    self.app.open_take_list(done_items, chosen_tid, title=self.batch.get("title") or "")
