"""
studio_ui.py — CyberSlate Images Studio screens:
  - CreateScreen: voice-first & template-driven image composer (Speak + Qwen4 model-family
    prompt rewriter + Visual Style picker + 6-step Draft / Turbo / Full 40 / Klein + Count
    1..100 + Seeds/Explore spread + Attached Assets for multi-asset composition)
  - StylePickerScreen: 2x3 visual sample grid of color & monochrome styles
  - ParamsScreen: full hyperparameters (Model, 6-step LoRA, Steps, TeaCache, Guidance CFG,
    Count 1..100, Seed, Edit Strength, Edit Assist, Negative Prompt, Project)
  - BatchScreen: live streaming contact sheet (polls ABVStudio every 2.5s, shows each draft
    as it lands, filters All / Starred / Liked, +More seeds, Stop remaining queued)
  - AssetPickerScreen: fast cross-canvas search by Starred / Liked / Kind / Tags / query
  - TagAssetScreen: star, name, asset kind (Character/Scene/Prop/Style), tag chips, summary
  - PromptEditScreen: full-screen text editor (with keyboard dictation)
"""
import math
import os
import time

import kit
import sketch_ui
import slate
from slate import (BLACK, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, PALE, PG_POP, RD_FAST,
                   RD_FLASH, RD_FULL, RD_QUIET, RIGHT, SANS, SEMI, SERIF, WHITE, Screen, log)

HOT_RIGHT = 900
PAGER_Y = DH - 74

DEFAULT_TEMPLATES = [
    {"id": "freeform", "label": "Freeform", "short": "Any picture from words", "width": 768, "height": 1024, "count": 4, "asset_kind": "", "needs_refs": False},
    {"id": "character_sheet", "label": "Character Sheet", "short": "Multi-view turnaround", "width": 1344, "height": 768, "count": 6, "asset_kind": "character", "needs_refs": False},
    {"id": "location", "label": "Location / Set", "short": "Empty scene plate", "width": 1024, "height": 768, "count": 6, "asset_kind": "scene", "needs_refs": False},
    {"id": "prop", "label": "Prop / Object", "short": "Isolated hero object", "width": 1024, "height": 1024, "count": 4, "asset_kind": "prop", "needs_refs": False},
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
    {"id": "crayon", "label": "Wax Crayon", "short": "Expressive oil pastel", "color": True, "has_sample": True},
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

MODES = [
    ("draft", "6-step Draft", "qwen-image-2.1", True),
    ("turbo", "Turbo 8", "qwen-image-2.1-turbo", False),
    ("full", "Full 40", "qwen-image-2.1", False),
    ("klein", "Klein 16", "flux3-klein", False),
]

QUICK_COUNTS = [1, 4, 6, 8, 20, 50]
ASSET_KINDS = [("", "None"), ("character", "Character"), ("scene", "Scene"), ("prop", "Prop"), ("style", "Style")]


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
    if not starred: return
    d.disc(cx, cy, 20, WHITE)
    d.disc(cx, cy, 17, BLACK)
    draw_star(d, cx, cy, 11, True, WHITE, BLACK)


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
    if s <= 0: return ""
    if s < 60: return "~%ds left" % s
    m, r = divmod(s, 60)
    if m < 60: return "~%dm %02ds left" % (m, r) if r else "~%dm left" % m
    h, m = divmod(m, 60)
    return "~%dh %dm left" % (h, m)


class CreateDraft:
    """Mutable working state for CreateScreen / ParamsScreen / StylePicker / AssetPicker."""
    def __init__(self, template="freeform", style="photo_color", parent_take=None, refs=None, project_name="CyberSlate Studio"):
        tpl = next((t for t in DEFAULT_TEMPLATES if t["id"] == template), DEFAULT_TEMPLATES[0])
        self.template = tpl["id"]
        self.style = style
        self.mode = "draft"
        self.engine = "qwen-image-2.1"
        self.fast = True
        self.width = tpl["width"]
        self.height = tpl["height"]
        self.count = tpl["count"]
        self.spread = "seeds"   # "seeds" | "explore"
        self.auto_rewrite = True
        self.intent = ""
        self.compiled_prompt = ""
        self.negative_prompt = ""
        self.title = ""
        self.suggested_tags = []
        self.variants = []
        self.compiled_for = ""
        self.refs = list(refs or [])   # list of {"take_id", "title", "kind"}
        self.parent_take_id = parent_take["id"] if parent_take else ""
        self.parent_title = (parent_take.get("title") or "") if parent_take else ""
        self.op = "edit" if (self.refs or self.parent_take_id) else "generate"
        self.steps = None
        self.guidance = 1.0
        self.step_cache = 0.0   # 0.0, 0.3, 0.4
        self.strength = 0.75 if self.parent_take_id else None
        self.seed = None
        self.enhance_prompt = False
        self.verify = False
        self.project_id = ""
        self.project_name = project_name or "CyberSlate Studio"
        self.sketch_strokes = []
        self.sketch_pins = []
        self.sketch_id = ""
        self.sketch_mode = "guided_edit"
        self.sketch_dirty = False
        if parent_take and not self.refs:
            self.refs = [{"take_id": parent_take["id"], "title": parent_take.get("title") or "Parent", "kind": "source"}]

    def has_sketch(self):
        return bool(self.sketch_strokes or self.sketch_pins or self.sketch_id)

    def apply_mode(self, mode_id):
        for mid, _, eng, fast in MODES:
            if mid == mode_id:
                self.mode, self.engine, self.fast = mid, eng, fast
                if fast:
                    self.steps = None
                    self.guidance = 1.0
                    self.step_cache = 0.0
                return

    def aspect_index(self):
        for i, (_, w, h) in enumerate(ASPECTS):
            if abs(self.width - w) <= 64 and abs(self.height - h) <= 64:
                return i
        return -1

    def invalidate_compile(self):
        self.compiled_for = ""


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
        if not self.app.wifi()[1]: return
        st = self.styles()
        for s in st[self.page * self.PER : (self.page + 1) * self.PER]:
            sid = s["id"]
            if sid in self.fetching: continue
            p = os.path.join(L.pdir("styles"), sid + ".jpg")
            if os.path.exists(p): continue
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
        ih = min(ch - 30, cw * 0.76)   # 4:3 showcase height tightly matching 768x576 samples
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
            # Clean frameless 1-line title underneath (no card boxes or corner badges)
            lbl = ("✓ " + s["label"]) if sel else s["label"]
            d.text_box(SEMI if sel else SANS, 9.5, x + 2, y + ih + 3, cw - 4, 26, CENTRE, BLACK, lbl)
            d.hot(100 + idx, x, y, cw, ih + 28, 6)
        if npages > 1:
            d.pager(PAGER_Y, self.page, npages)

    def event(self, e):
        st = self.styles()
        npages = max(1, (len(st) + self.PER - 1) // self.PER)
        if e.type == "tap" and e.hot == HOT_BACK:
            self.app.pop(); return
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
        # Centered proportion & pixel readout inside the live rectangle
        lbl = aspect_label(self.w, self.h)
        d.text_box(SEMI, 15.0, x + 8, y + rh / 2.0 - 34, rw - 16, 32, CENTRE, BLACK, lbl)
        d.text_box(SANS, 9.5, x + 8, y + rh / 2.0 + 6, rw - 16, 26, CENTRE, DARK, "%d×%d" % (self.w, self.h))
        # Grab knob on bottom-right corner
        kx, ky = x + rw, y + rh
        d.disc(kx, ky, 22.0, WHITE)
        d.disc(kx, ky, 19.0, BLACK)
        # Crisp white resize arrows inside knob
        d.line(kx - 7, ky - 7, kx + 7, ky + 7, 2.5, WHITE)
        d.line(kx + 1, ky + 7, kx + 7, ky + 7, 2.5, WHITE)
        d.line(kx + 7, ky + 1, kx + 7, ky + 7, 2.5, WHITE)
        d.line(kx - 7, ky - 1, kx - 7, ky - 7, 2.5, WHITE)
        d.line(kx - 1, ky - 7, kx - 7, ky - 7, 2.5, WHITE)

    def draw(self, d):
        d.clear(WHITE)
        d.header("Aspect Ratio", "Done", HOT_RIGHT)

        # Soft stage backdrop
        d.round_rect(MARGIN, HEADER_H + 14, DW - 2 * MARGIN, 412, 16, PALE)
        with d.layer():
            self._draw_stage_layer(d)

        # Helper line + Swap Portrait/Landscape pill
        sy = HEADER_H + 438
        d.text_box(SANS, 9.0, MARGIN, sy, DW - 2 * MARGIN - 156, 40, LEFT, DARK,
                   "Drag the corner knob for any custom shape")
        pill(d, 5, DW - MARGIN - 146, sy, 146, 40, "Swap ⇄", False, pt=9.5)

        # Visual proportional presets (2 rows x 4 cols)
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


# ---- Full Hyperparameters & Project Settings Screen ------------------------------------------------------------------
class ParamsScreen(Screen):
    name, ticks = "images-params", False

    def __init__(self, app, draft):
        Screen.__init__(self, app)
        self.dr = draft

    def draw(self, d):
        dr = self.dr
        w = DW - 2 * MARGIN
        d.clear(WHITE)
        d.header("Parameters", "Done", HOT_RIGHT)
        y = HEADER_H + 14

        # 1. Model
        d.text(SANS, 8.5, MARGIN, y, GRAY, "MODEL FAMILY")
        y += 28
        engs = [("qwen-image-2.1", "Qwen 2.1"), ("qwen-image-2.1-turbo", "Qwen Turbo"), ("flux3-klein", "FLUX 3 Klein")]
        bw = (w - 16) / 3
        for i, (eid, lab) in enumerate(engs):
            pill(d, 10 + i, MARGIN + i * (bw + 8), y, bw, 46, lab, dr.engine == eid, pt=9.5)
        y += 62

        # 2. 6-step LoRA & Steps
        d.text(SANS, 8.5, MARGIN, y, GRAY, "SAMPLING & SPEED")
        y += 28
        is_q21 = dr.engine == "qwen-image-2.1"
        pill(d, 20, MARGIN, y, 260, 46, "6-step Preview", dr.fast and is_q21, enabled=is_q21, pt=9.5)
        # Steps stepper
        def_steps = 6 if (dr.fast and is_q21) else (8 if "turbo" in dr.engine else 16 if "klein" in dr.engine else 40)
        cur_steps = dr.steps or def_steps
        sx = MARGIN + 276
        pill(d, 21, sx, y, 56, 46, "−", False, enabled=not (dr.fast and is_q21), pt=13)
        d.text_box(SEMI, 10.5, sx + 60, y, 130, 46, CENTRE, BLACK, "%d steps" % cur_steps)
        pill(d, 22, sx + 194, y, 56, 46, "+", False, enabled=not (dr.fast and is_q21), pt=13)
        y += 62

        # 3. TeaCache & Guidance (Qwen 2.1 non-fast)
        d.text(SANS, 8.5, MARGIN, y, GRAY, "TEACACHE SPEEDUP (QWEN 2.1 FULL)")
        y += 28
        tc_en = is_q21 and not dr.fast
        tcs = [(0.0, "Off"), (0.3, "Balanced 1.4×"), (0.4, "Fast 1.6×")]
        for i, (v, lab) in enumerate(tcs):
            pill(d, 30 + i, MARGIN + i * (bw + 8), y, bw, 44, lab, abs(dr.step_cache - v) < 0.05 and tc_en, enabled=tc_en, pt=9.0)
        y += 58

        d.text(SANS, 8.5, MARGIN, y, GRAY, "GUIDANCE (CFG)")
        y += 28
        cfgs = [1.0, 1.5, 2.0, 2.5, 3.0]
        cw = (w - 32) / 5
        for i, v in enumerate(cfgs):
            pill(d, 40 + i, MARGIN + i * (cw + 8), y, cw, 44, "%.1f" % v, abs(dr.guidance - v) < 0.05 and tc_en, enabled=tc_en, pt=9.5)
        y += 60

        # 4. Batch Count (1..100)
        d.text(SANS, 8.5, MARGIN, y, GRAY, "BATCH SIZE (1–100 ATTEMPTS)")
        y += 28
        pill(d, 50, MARGIN, y, 64, 46, "−", False, pt=13)
        d.text_box(SEMI, 12, MARGIN + 70, y, 100, 46, CENTRE, BLACK, str(dr.count))
        pill(d, 51, MARGIN + 176, y, 64, 46, "+", False, pt=13)
        presets = [6, 12, 25, 50, 100]
        px = MARGIN + 256
        pw = (w - 256 - 24) / 5
        for i, c in enumerate(presets):
            pill(d, 52 + i, px + i * (pw + 6), y, pw, 46, str(c), dr.count == c, pt=9.0)
        y += 62

        # 5. Seed & Edit Strength / Assist
        d.text(SANS, 8.5, MARGIN, y, GRAY, "SEED & EDIT OPTIONS")
        y += 28
        seed_lab = ("Seed: %d" % dr.seed) if dr.seed is not None else "Seed: Random"
        pill(d, 60, MARGIN, y, 220, 44, seed_lab, dr.seed is not None, pt=9.5)
        if dr.seed is not None:
            pill(d, 61, MARGIN + 230, y, 110, 44, "Random", False, pt=9.0)
        if dr.refs or dr.parent_take_id:
            pill(d, 62, MARGIN + 356, y, 160, 44, "VLM Enhance", dr.enhance_prompt, enabled=is_q21 or "turbo" in dr.engine, pt=9.0)
            pill(d, 63, MARGIN + 524, y, 150, 44, "Self-Verify", dr.verify, enabled=is_q21 or "turbo" in dr.engine, pt=9.0)
        y += 58

        if dr.refs or dr.parent_take_id:
            d.text(SANS, 8.5, MARGIN, y, GRAY, "EDIT / IMG2IMG STRENGTH")
            y += 28
            strs = [(None, "Auto"), (0.45, "Subtle"), (0.65, "Medium"), (0.85, "Strong"), (1.0, "Full")]
            sw = (w - 32) / 5
            for i, (sv, lab) in enumerate(strs):
                on = (dr.strength is None and sv is None) or (dr.strength is not None and sv is not None and abs(dr.strength - sv) < 0.05)
                pill(d, 70 + i, MARGIN + i * (sw + 8), y, sw, 42, lab, on, pt=9.0)
            y += 56

        # 6. Negative Prompt & Project Canvas
        d.text(SANS, 8.5, MARGIN, y, GRAY, "NEGATIVE PROMPT & CANVAS")
        y += 28
        neg_lab = ("Neg: " + dr.negative_prompt[:24] + ("…" if len(dr.negative_prompt) > 24 else "")) if dr.negative_prompt else "Negative prompt: (none)"
        pill(d, 80, MARGIN, y, w, 46, neg_lab, bool(dr.negative_prompt), enabled=dr.engine != "flux3-klein", pt=9.5)
        y += 56
        pill(d, 81, MARGIN, y, w, 46, "Canvas / Album: " + (dr.project_name or "CyberSlate Studio"), False, pt=9.5)

    def event(self, e):
        dr = self.dr
        if e.type != "tap": return
        if e.hot in (HOT_BACK, HOT_RIGHT):
            self.app.pop(); return
        if 10 <= e.hot < 13:
            eng = ["qwen-image-2.1", "qwen-image-2.1-turbo", "flux3-klein"][e.hot - 10]
            dr.engine = eng
            if eng != "qwen-image-2.1":
                dr.fast, dr.step_cache, dr.guidance = False, 0.0, 1.0
                dr.mode = "turbo" if "turbo" in eng else "klein"
            else:
                dr.mode = "draft" if dr.fast else "full"
            dr.steps = None
            dr.invalidate_compile()
            self.app.redraw(RD_FAST); return
        if e.hot == 20 and dr.engine == "qwen-image-2.1":
            dr.fast = not dr.fast
            dr.mode = "draft" if dr.fast else "full"
            if dr.fast: dr.steps, dr.guidance, dr.step_cache = None, 1.0, 0.0
            self.app.redraw(RD_FAST); return
        if e.hot in (21, 22):
            base = dr.steps or (8 if "turbo" in dr.engine else 16 if "klein" in dr.engine else 40)
            step = 4 if base >= 12 else 2
            dr.steps = max(4, min(60, base + (step if e.hot == 22 else -step)))
            self.app.redraw(RD_FAST); return
        if 30 <= e.hot < 33:
            dr.step_cache = [0.0, 0.3, 0.4][e.hot - 30]
            self.app.redraw(RD_FAST); return
        if 40 <= e.hot < 45:
            dr.guidance = [1.0, 1.5, 2.0, 2.5, 3.0][e.hot - 40]
            self.app.redraw(RD_FAST); return
        if e.hot == 50:
            dr.count = max(1, dr.count - (10 if dr.count > 20 else 2 if dr.count > 4 else 1))
            self.app.redraw(RD_FAST); return
        if e.hot == 51:
            dr.count = min(100, dr.count + (10 if dr.count >= 20 else 2 if dr.count >= 4 else 1))
            self.app.redraw(RD_FAST); return
        if 52 <= e.hot < 57:
            dr.count = [6, 12, 25, 50, 100][e.hot - 52]
            self.app.redraw(RD_FAST); return
        if e.hot == 60:
            def save_seed(txt):
                dr.seed = int(txt) if txt.isdigit() else None
                self.app.redraw(RD_FAST)
            self.app.push(PromptEditScreen, "Lock Seed", str(dr.seed) if dr.seed is not None else "", save_seed, "Enter an integer seed (blank for random).", True)
            return
        if e.hot == 61:
            dr.seed = None; self.app.redraw(RD_FAST); return
        if e.hot == 62:
            dr.enhance_prompt = not dr.enhance_prompt; self.app.redraw(RD_FAST); return
        if e.hot == 63:
            dr.verify = not dr.verify; self.app.redraw(RD_FAST); return
        if 70 <= e.hot < 75:
            dr.strength = [None, 0.45, 0.65, 0.85, 1.0][e.hot - 70]
            self.app.redraw(RD_FAST); return
        if e.hot == 80:
            def save_neg(txt):
                dr.negative_prompt = txt
                self.app.redraw(RD_FAST)
            self.app.push(PromptEditScreen, "Negative Prompt", dr.negative_prompt, save_neg, "Used when Guidance > 1.0 on Qwen 2.1.", False)
            return
        if e.hot == 81:
            def save_proj(txt):
                dr.project_name = txt or "CyberSlate Studio"
                dr.project_id = ""
                self.app.redraw(RD_FAST)
            self.app.push(PromptEditScreen, "Canvas / Album Name", dr.project_name, save_proj, "Images land on this ABVStudio canvas.", True)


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
            if t not in out: out.append(t)
        return out[:14]

    def draw(self, d):
        w = DW - 2 * MARGIN
        d.clear(WHITE)
        d.header("Tag & Save Asset", "Saving…" if self.saving else "Save", 0 if self.saving else HOT_RIGHT)
        y = HEADER_H + 16

        # Star toggle card
        d.round_rect(MARGIN, y, w, 62, 14, BLACK if self.starred else WHITE)
        d.round_frame(MARGIN, y, w, 62, 14, 2.2, BLACK)
        draw_star(d, MARGIN + 34, y + 31, 14, True, WHITE if self.starred else BLACK, BLACK if self.starred else WHITE)
        d.text_box(SEMI, 11.5, MARGIN + 62, y, w - 80, 62, LEFT, WHITE if self.starred else BLACK,
                   "Starred (Favorite)" if self.starred else "Tap to Star as Favorite")
        d.hot(1, MARGIN, y, w, 62, 14)
        y += 78

        # Asset Name
        d.text(SANS, 8.5, MARGIN, y, GRAY, "ASSET NAME")
        y += 24
        d.round_rect(MARGIN, y, w, 54, 12, WHITE)
        d.round_frame(MARGIN, y, w, 54, 12, 1.8, BLACK)
        d.text_box(SEMI if self.asset_name else SANS, 11, MARGIN + 16, y, w - 32, 54, LEFT,
                   BLACK if self.asset_name else GRAY, self.asset_name or "Tap to name (e.g. Mara, Ramen Alley)…")
        d.hot(2, MARGIN, y, w, 54, 12)
        y += 70

        # Asset Kind
        d.text(SANS, 8.5, MARGIN, y, GRAY, "ASSET KIND (FOR COMPOSITIONS)")
        y += 24
        kw = (w - 32) / 5
        for i, (kv, kl) in enumerate(ASSET_KINDS):
            pill(d, 10 + i, MARGIN + i * (kw + 8), y, kw, 44, kl, self.asset_kind == kv, pt=9.0)
        y += 62

        # Tags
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

        # Visual summary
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
        if self.saving: return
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
            if self.on_saved: self.on_saved(data)
        self.app.L.ensure_net().studio_patch_meta(self.tid, payload, done)

    def event(self, e):
        if e.type != "tap": return
        if e.hot == HOT_BACK: self.app.pop(); return
        if e.hot == HOT_RIGHT: self._save(); return
        if e.hot == 1: self.starred = not self.starred; self.app.redraw(RD_FAST); return
        if e.hot == 2:
            self.app.push(PromptEditScreen, "Asset Name", self.asset_name, lambda t: self._set("asset_name", t), "", True); return
        if e.hot == 3:
            self.app.push(PromptEditScreen, "Visual Summary", self.summary, lambda t: self._set("summary", t), "Short description of appearance/colors for reuse.", False); return
        if 10 <= e.hot < 15:
            self.asset_kind = ASSET_KINDS[e.hot - 10][0]
            self.app.redraw(RD_FAST); return
        if e.hot == 25:
            def add_t(txt):
                for part in txt.replace("#", " ").split(","):
                    t = " ".join(part.lower().split())[:40]
                    if t and t not in self.tags: self.tags.append(t)
                self.app.redraw(RD_FAST)
            self.app.push(PromptEditScreen, "Add Tag(s)", "", add_t, "Comma-separated tags (e.g. cyberpunk, detective).", True); return
        if 30 <= e.hot < 50:
            ch = self.all_choices()
            idx = e.hot - 30
            if idx < len(ch):
                tg = ch[idx]
                if tg in self.tags: self.tags.remove(tg)
                else: self.tags.append(tg)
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
        self.scope = "starred"   # "starred" | "liked" | "all"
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

        # Row 1: Scope + Search
        scopes = [("starred", "★ Starred"), ("liked", "Liked"), ("all", "All")]
        sw = 148
        for i, (sv, sl) in enumerate(scopes):
            pill(d, 10 + i, MARGIN + i * (sw + 8), y, sw, 40, sl, self.scope == sv, pt=9.0)
        q_lab = ("Search: " + self.query[:10]) if self.query else "Search"
        pill(d, 15, DW - MARGIN - 170, y, 170, 40, q_lab, bool(self.query), pt=9.0)
        y += 50

        # Row 2: Kind + Top Tags
        chips = [("k:", "All"), ("k:character", "Char"), ("k:scene", "Scene"), ("k:prop", "Prop")]
        for t in self.tags[:4]:
            chips.append(("t:" + t["tag"], "#" + t["tag"]))
        x = MARGIN
        for i, (ck, cl) in enumerate(chips):
            cw = max(72, min(140, self.app.text_w(SEMI, 8.5, cl) + 22))
            if x + cw > DW - MARGIN: break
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
        if e.type == "tap" and e.hot == HOT_BACK: self.app.pop(); return
        if e.type == "tap" and e.hot == HOT_RIGHT:
            self.app.pop()
            self.on_done(list(self.selected.values()))
            return
        p = slate.pager_event(e, self.page, npages, PG_POP)
        if p is not None:
            if p >= 0 and p != self.page:
                self.page = p; self._fetch_thumbs(); self.app.redraw(RD_FAST)
            return
        if e.type != "tap": return
        if 10 <= e.hot < 13:
            self.scope = ["starred", "liked", "all"][e.hot - 10]
            self._load(); return
        if e.hot == 15:
            def set_q(txt):
                self.query = txt
                self._load()
            self.app.push(PromptEditScreen, "Search Assets", self.query, set_q, "Search by tag, asset name, or prompt words.", True)
            return
        if 20 <= e.hot < 30:
            chips = [("k:", "All"), ("k:character", "Char"), ("k:scene", "Scene"), ("k:prop", "Prop")]
            for t in self.tags[:4]: chips.append(("t:" + t["tag"], "#" + t["tag"]))
            idx = e.hot - 20
            if idx < len(chips):
                ck = chips[idx][0]
                if ck.startswith("k:"): self.kind, self.tag = ck[2:], ""
                else: self.tag, self.kind = ("" if self.tag == ck[2:] else ck[2:]), ""
                self._load()
            return
        if 100 <= e.hot < 106:
            idx = self.page * 6 + (e.hot - 100)
            if idx < len(self.items):
                it = self.items[idx]
                tid = it["id"]
                if tid in self.selected: del self.selected[tid]
                elif len(self.selected) < 6:
                    self.selected[tid] = {
                        "take_id": tid,
                        "title": it.get("asset_name") or it.get("title") or tid[:8],
                        "kind": it.get("asset_kind") or "reference",
                    }
                self.app.redraw(RD_FAST)


# ---- Create / Compose Screen (Voice-first + Qwen4 Prompt Rewriter + Styles + Fast Controls) --------------------------
class CreateScreen(Screen):
    name, ticks = "images-create", True

    def __init__(self, app, draft=None):
        Screen.__init__(self, app)
        self.dr = draft or CreateDraft()
        self.rec_state = "off"   # "off" | "listening" | "transcribing"
        self.rec_path = ""
        self.busy_msg = ""
        self.err = ""
        self.wave_vals = None
        self.show_compiled = False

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
        self.rec_path = os.path.join(self.app.data, ".get", "voice-%d.wav" % int(time.time()))
        os.makedirs(os.path.dirname(self.rec_path), exist_ok=True)
        self.rec_state = "listening"
        self.app.redraw(RD_FAST)

        def on_rec(what, val):
            if what == "rec":
                self.rec_state = "listening"
                self.app.redraw(RD_FAST)
            elif what == "wave":
                self.wave_vals = val
            elif what == "err":
                self.rec_state = "off"
                self.err = str(val or "Could not record")
                self.app.redraw(RD_FAST)
            elif what == "done":
                self.rec_state = "transcribing"
                self.app.redraw(RD_FAST)
                def on_tr(ok, txt):
                    self.rec_state = "off"
                    if ok and txt and txt.strip():
                        self.dr.intent = (self.dr.intent + " " + txt.strip()).strip() if self.dr.intent else txt.strip()
                        self.dr.invalidate_compile()
                        self.show_compiled = False
                    else:
                        self.err = str(txt or "Transcription failed")
                    if self.app.top() is self:
                        self.app.redraw(RD_FAST)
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
        }
        def done(ok, data, err):
            if not ok or not isinstance(data, dict) or not data.get("sketch_id"):
                self.busy_msg = ""
                self.err = err or "Could not upload sketch"
                if self.app.top() is self: self.app.redraw(RD_FAST)
                return
            dr.sketch_id = data["sketch_id"]
            if data.get("project_id") and not dr.project_id:
                dr.project_id = data["project_id"]
            dr.sketch_dirty = False
            then_fn()
        self.app.L.ensure_net().studio_create_sketch(payload, done)

    def _compile(self, then_generate=False):
        dr = self.dr
        if not dr.intent.strip() and not dr.compiled_prompt.strip():
            self.err = "Speak or type a description first."
            self.app.redraw(RD_FAST)
            return
        if not self.app.wifi()[1]:
            self.err = "Wi-Fi is off: connect to reach ABVStudio."
            self.app.redraw(RD_FAST)
            return

        def run_compile():
            self.busy_msg = "Qwen4 is rewriting…"
            self.err = ""
            self.app.redraw(RD_FAST)
            payload = {
                "intent": dr.intent or dr.compiled_prompt,
                "engine": dr.engine,
                "template": dr.template,
                "style": dr.style,
                "refs": [{"take_id": r["take_id"], "role": "reference"} for r in dr.refs],
                "parent_take_id": dr.parent_take_id,
                "feedback": dr.intent if dr.parent_take_id else "",
                "spread": dr.spread,
                "count": dr.count,
                "sketch_id": dr.sketch_id if dr.has_sketch() else "",
                "sketch_mode": dr.sketch_mode if dr.has_sketch() else "",
                "sketch_pins": dr.sketch_pins if dr.has_sketch() else [],
            }
            def done(ok, data, err):
                self.busy_msg = ""
                if not ok or not isinstance(data, dict):
                    self.err = err or "Rewrite failed"
                    if self.app.top() is self: self.app.redraw(RD_FAST)
                    return
                dr.compiled_prompt = data.get("prompt") or dr.intent
                if data.get("negative_prompt"): dr.negative_prompt = data["negative_prompt"]
                if data.get("title"): dr.title = data["title"]
                dr.suggested_tags = data.get("tags") or []
                dr.variants = data.get("variants") or []
                dr.compiled_for = self._compile_key()
                self.show_compiled = True
                if then_generate:
                    self._submit_batch()
                elif self.app.top() is self:
                    self.app.redraw(RD_FAST)
            self.app.L.ensure_net().studio_compile(payload, done)

        self._ensure_sketch_uploaded(run_compile)

    def _compile_key(self):
        dr = self.dr
        sk = (dr.sketch_mode + ":" + str(len(dr.sketch_pins))) if dr.has_sketch() else ""
        return "%s|%s|%s|%s|%s" % (dr.engine, dr.template, dr.style, dr.spread, sk)

    def _submit_batch(self):
        dr = self.dr
        prompt = (dr.compiled_prompt if dr.compiled_prompt else dr.intent).strip()
        if not prompt:
            self.err = "Speak or type a description first."
            self.app.redraw(RD_FAST)
            return
        if not self.app.wifi()[1]:
            self.err = "Wi-Fi is off: connect to reach ABVStudio."
            self.app.redraw(RD_FAST)
            return

        def run_submit():
            is_cmp = dr.has_sketch() and dr.sketch_mode == "compare_all"
            self.busy_msg = "Queueing 5 strategies…" if is_cmp else ("Queueing %d %s…" % (dr.count, "draft" if dr.count == 1 else "drafts"))
            self.err = ""
            self.app.redraw(RD_FAST)
            payload = {
                "title": dr.title or (dr.intent[:48] if dr.intent else prompt[:48]),
                "intent": dr.intent,
                "prompt": prompt,
                "negative_prompt": dr.negative_prompt,
                "variants": dr.variants if (dr.spread == "explore" and not is_cmp) else [],
                "template": dr.template,
                "style": dr.style,
                "engine": dr.engine,
                "fast": dr.fast,
                "width": dr.width,
                "height": dr.height,
                "count": 5 if is_cmp else dr.count,
                "steps": dr.steps,
                "guidance": dr.guidance if dr.guidance > 1.0 else None,
                "step_cache": dr.step_cache if dr.step_cache > 0 else None,
                "strength": dr.strength,
                "seed": dr.seed,
                "enhance_prompt": dr.enhance_prompt,
                "verify": dr.verify,
                "refs": [{"take_id": r["take_id"], "role": "source" if r.get("kind") == "source" else "reference"} for r in dr.refs],
                "parent_take_id": dr.parent_take_id,
                "sketch_id": dr.sketch_id if dr.has_sketch() else "",
                "sketch_mode": dr.sketch_mode if dr.has_sketch() else "",
                "project_id": dr.project_id,
                "project_name": dr.project_name,
            }
            def done(ok, data, err):
                self.busy_msg = ""
                if not ok or not isinstance(data, dict):
                    self.err = err or "Could not start batch"
                    if self.app.top() is self: self.app.redraw(RD_FAST)
                    return
                self.app.L.remember_batch(data)
                self.app.replace_top(BatchScreen, data["id"], data)
            self.app.L.ensure_net().studio_create_batch(payload, done)

        self._ensure_sketch_uploaded(run_submit)

    def _go(self):
        dr = self.dr
        if dr.auto_rewrite and dr.compiled_for != self._compile_key() and (dr.intent.strip() or dr.compiled_prompt.strip()):
            self._compile(then_generate=True)
        else:
            self._submit_batch()

    def draw(self, d):
        dr = self.dr
        L = self.app.L
        w = DW - 2 * MARGIN
        tpl = self._template_obj()
        sty = self._style_obj()
        d.clear(WHITE)
        hdr = ("Refine: " + dr.parent_title[:18]) if dr.parent_take_id else tpl["label"]
        d.header(hdr, "Params", HOT_RIGHT)
        y = HEADER_H + 12

        # 1. Attached Assets & Finger Sketch strip
        sk_on = dr.has_sketch()
        sk_lab = ("Sketch (%d)" % len(dr.sketch_pins)) if (sk_on and dr.sketch_pins) else ("Sketch ✓" if sk_on else "+ Sketch")
        if dr.refs or dr.template == "scene_compose" or sk_on:
            d.text(SANS, 8.0, MARGIN, y, GRAY, "SKETCH & ATTACHED ASSETS")
            y += 26
            x = MARGIN
            sk_w = 136 if sk_on else 122
            pill(d, 11, x, y, sk_w, 36, sk_lab, sk_on, pt=8.5)
            x += sk_w + 6
            if sk_on:
                pill(d, 12, x, y, 36, 36, "✕", False, pt=8.5)
                x += 44
            for i, r in enumerate(dr.refs[:4]):
                lbl = self.app.fit_text(r.get("title") or "Asset", SEMI, 8.5, 118) + " ✕"
                cw = max(84, min(160, self.app.text_w(SEMI, 8.5, lbl) + 20))
                if x + cw > DW - MARGIN - 116: break
                pill(d, 200 + i, x, y, cw, 36, lbl, True, pt=8.5)
                x += cw + 6
            pill(d, 10, x, y, 112, 36, "+ Asset", False, pt=8.5)
            y += 46
        else:
            # Compact template blurb + Sketch & Asset buttons
            d.text_box(SANS, 9.0, MARGIN, y, w - 266, 34, LEFT, DARK, tpl.get("short") or "")
            pill(d, 11, DW - MARGIN - 258, y, 128, 34, "+ Sketch", False, pt=8.5)
            pill(d, 10, DW - MARGIN - 122, y, 122, 34, "+ Asset", False, pt=8.5)
            y += 42

        # 2. Voice & Prompt Card (roomier now that Style & Aspect share one row!)
        box_h = 216
        d.round_rect(MARGIN, y, w, box_h, 16, WHITE)
        d.round_frame(MARGIN, y, w, box_h, 16, 2.0, BLACK)
        # Top action row inside card: Speak | Type | Qwen4 Rewrite | Prompt/Intent
        ay = y + 12
        spk_lab = "■ Stop" if self.rec_state == "listening" else ("Listening…" if self.rec_state == "transcribing" else "Speak")
        pill(d, 1, MARGIN + 12, ay, 128, 42, spk_lab, self.rec_state == "listening", enabled=self.rec_state != "transcribing" and not self.busy_msg, pt=10.0)
        pill(d, 2, MARGIN + 148, ay, 100, 42, "Type", False, enabled=not self.busy_msg, pt=10.0)
        rw_lab = "Rewriting…" if self.busy_msg.startswith("Qwen4") else ("✓ Rewritten" if dr.compiled_for else "Qwen4 Rewrite")
        pill(d, 3, MARGIN + 256, ay, 244, 42, rw_lab, bool(dr.compiled_for), enabled=not self.busy_msg, pt=9.5)
        if dr.compiled_prompt:
            pill(d, 4, DW - MARGIN - 134, ay, 122, 42, "Intent" if self.show_compiled else "Prompt", False, pt=9.0)

        ty = ay + 52
        if self.rec_state == "listening":
            d.vglyph(MARGIN + 20, ty + 18, rows=3, cols=22)
            d.text_box(SANS, 9.5, MARGIN + 16, ty + 96, w - 32, 32, CENTRE, DARK, "Listening through headset… tap Stop when done.")
        else:
            shown = dr.compiled_prompt if (self.show_compiled and dr.compiled_prompt) else dr.intent
            placeholder = (
                "Tap Speak to describe your refinement (e.g. 'older, warmer rain light, lower camera')…"
                if dr.parent_take_id else
                "Tap Speak to describe the scene with your attached assets…"
                if dr.template == "scene_compose" else
                "Tap Speak or Type to describe your image (color, light, mood, details)…"
            )
            d.text_wrap(SERIF if shown else SANS, 10.5, MARGIN + 16, ty, w - 32, 5, 0, LEFT,
                        BLACK if shown else GRAY, shown or placeholder)
            if dr.compiled_for and dr.variants and dr.spread == "explore":
                d.text_box(SANS, 8.5, MARGIN + 16, y + box_h - 30, w - 32, 24, LEFT, DARK,
                           "Explore: %d Qwen4 variations ready · tap text to edit" % len(dr.variants))
            d.hot_plain(5, MARGIN + 10, ty, w - 20, box_h - 68)
        y += box_h + 14

        # 3. Side-by-side Style Card (with top-left ✕ to clear) + Visual Aspect Ratio Card
        card_h = 178
        card_gap = 14
        card_w = (w - card_gap) / 2.0

        # Left card: Visual Style
        sx = MARGIN
        has_sty = sty["id"] != "none"
        d.round_rect(sx, y, card_w, card_h, 14, WHITE)
        d.round_frame(sx, y, card_w, card_h, 14, 1.8, BLACK)
        sp = os.path.join(L.pdir("styles"), sty["id"] + ".jpg")
        img_w, img_h = 172.0, 124.0
        ix, iy = sx + (card_w - img_w) / 2.0, y + 10.0
        if has_sty and os.path.exists(sp) and os.path.getsize(sp) > 0:
            d.image(sp, ix, iy, img_w, img_h, 0, None)
        else:
            d.round_rect(ix, iy, img_w, img_h, 8, PALE)
            d.text_box(SEMI, 10.0, ix + 8, iy, img_w - 16, img_h, CENTRE, DARK, sty["label"] if has_sty else "No Style")
        s_lbl = (sty["label"] + " ›") if has_sty else "Choose Style ›"
        d.text_box(SEMI, 10.0, sx + 10, y + card_h - 38, card_w - 20, 30, CENTRE, BLACK, s_lbl)
        d.hot(6, sx, y, card_w, card_h, 14)
        if has_sty:
            # Top-left ✕ pill removes the selected style in one tap (registered last so it wins over card hot=6)
            pill(d, 7, sx + 10, y + 10, 38, 38, "✕", False, pt=10.0)

        # Right card: Visual Aspect Ratio
        ax = MARGIN + card_w + card_gap
        d.round_rect(ax, y, card_w, card_h, 14, WHITE)
        d.round_frame(ax, y, card_w, card_h, 14, 1.8, BLACK)
        bx, by_, brw, brh = draw_aspect_box(d, ax + card_w / 2.0, y + 72.0, 186.0, 104.0, dr.width, dr.height, filled=False, stroke=2.6, fill_g=PALE)
        ar_lbl = aspect_label(dr.width, dr.height)
        if brw >= 54 and brh >= 34:
            d.text_box(SEMI, 10.0, bx + 2, by_, brw - 4, brh, CENTRE, BLACK, ar_lbl)
        # Subtle corner resize knob hint on bottom-right of the preview box
        d.disc(bx + brw, by_ + brh, 6.0, BLACK)
        d.text_box(SEMI, 9.8, ax + 10, y + card_h - 38, card_w - 20, 30, CENTRE, BLACK,
                   "%s · %d×%d ›" % (ar_lbl, dr.width, dr.height))
        d.hot(8, ax, y, card_w, card_h, 14)
        y += card_h + 18

        # 4. Sketch Strategy (when sketch attached) OR Engine & Speed pills
        if dr.has_sketch():
            d.text(SANS, 8.0, MARGIN, y, GRAY, "SKETCH STRATEGY (TAP TO COMPARE METHODS)")
            y += 28
            smodes = sketch_ui.SKETCH_MODES_UI
            sw = (w - 5 * 6) / 6
            for i, (smid, smlab) in enumerate(smodes):
                pill(d, 80 + i, MARGIN + i * (sw + 6), y, sw, 44, smlab, dr.sketch_mode == smid, pt=8.0)
            y += 60
        else:
            d.text(SANS, 8.0, MARGIN, y, GRAY, "ENGINE & SPEED")
            y += 28
            mw = (w - 24) / 4
            for i, (mid, mlab, _, _) in enumerate(MODES):
                pill(d, 20 + i, MARGIN + i * (mw + 8), y, mw, 44, mlab, dr.mode == mid, pt=9.0)
            y += 60

        # 5. Draft Count pills
        d.text(SANS, 8.0, MARGIN, y, GRAY, "DRAFTS (UP TO 100 IN PARAMS)")
        y += 28
        cw = (w - 40) / 6
        for i, c in enumerate(QUICK_COUNTS):
            pill(d, 30 + i, MARGIN + i * (cw + 8), y, cw, 44, str(c), dr.count == c, pt=9.5)
        y += 60

        # 6. Variation spread + Auto-rewrite row
        d.text(SANS, 8.0, MARGIN, y, GRAY, "VARIATIONS & QWEN4 REWRITER")
        y += 28
        pill(d, 40, MARGIN, y, 116, 44, "Seeds", dr.spread == "seeds", pt=9.0)
        pill(d, 41, MARGIN + 124, y, 132, 44, "Explore", dr.spread == "explore", pt=9.0)
        pill(d, 60, MARGIN + 272, y, w - 272, 44, "Auto-rewrite with Qwen4", dr.auto_rewrite, pt=9.0)
        y += 56
        meta = "Canvas: %s" % (dr.project_name[:38])
        d.text_box(SANS, 8.5, MARGIN, y, w, 26, LEFT, DARK, meta)
        y += 28

        if self.err:
            d.text_box(SANS, 9.5, MARGIN, y, w, 30, CENTRE, BLACK, self.err)
        elif self.busy_msg:
            d.text_box(SEMI, 10, MARGIN, y, w, 30, CENTRE, BLACK, self.busy_msg)

        # Bottom primary button
        by = DH - 92
        if self.busy_msg:
            btn_lab = self.busy_msg
        elif dr.has_sketch() and dr.sketch_mode == "compare_all":
            btn_lab = "Compare All 5 Strategies"
        elif dr.fast:
            btn_lab = "Generate %d %s" % (dr.count, "Draft" if dr.count == 1 else "Drafts")
        else:
            btn_lab = "Generate %d %s" % (dr.count, "Image" if dr.count == 1 else "Images")
        pill(d, 70, MARGIN, by, w, 64, btn_lab, True, enabled=not self.busy_msg and self.rec_state == "off", pt=12.0)

    def event(self, e):
        dr = self.dr
        if e.type != "tap": return
        if e.hot == HOT_BACK: self.app.pop(); return
        if e.hot == HOT_RIGHT: self.app.push(ParamsScreen, dr); return
        if e.hot == 1: self._toggle_voice(); return
        if e.hot in (2, 5):
            editing_compiled = (e.hot == 5 and self.show_compiled and bool(dr.compiled_prompt))
            def save_txt(txt):
                if editing_compiled:
                    dr.compiled_prompt = txt
                else:
                    dr.intent = txt
                    dr.invalidate_compile()
                    self.show_compiled = False
                self.app.redraw(RD_FAST)
            self.app.push(PromptEditScreen, "Compiled Prompt" if editing_compiled else "Describe Image",
                          dr.compiled_prompt if editing_compiled else dr.intent, save_txt,
                          "Speak via the keyboard mic or type.", False)
            return
        if e.hot == 3: self._compile(then_generate=False); return
        if e.hot == 4: self.show_compiled = not self.show_compiled; self.app.redraw(RD_FAST); return
        if e.hot == 6:
            def picked_style(sid):
                dr.style = sid
                dr.invalidate_compile()
                self.app.redraw(RD_FAST)
            self.app.push(StylePickerScreen, dr.style, picked_style)
            return
        if e.hot == 7:
            dr.style = "none"
            dr.invalidate_compile()
            self.app.redraw(RD_FAST)
            return
        if e.hot == 8:
            def picked_aspect(nw, nh):
                dr.width, dr.height = nw, nh
                if dr.has_sketch():
                    dr.sketch_id = ""
                    dr.sketch_dirty = True
                self.app.redraw(RD_FAST)
            self.app.push(AspectPickerScreen, dr.width, dr.height, picked_aspect)
            return
        if e.hot == 11:
            def sketch_done():
                self.app.redraw(RD_FLASH)
            self.app.push(sketch_ui.SketchScreen, dr, sketch_done)
            return
        if e.hot == 12:
            def drop_sketch():
                dr.sketch_strokes, dr.sketch_pins, dr.sketch_id, dr.sketch_dirty = [], [], "", False
                dr.invalidate_compile()
                self.app.redraw(RD_FAST)
            kit.Confirm.ask(self.app, e, "Remove sketch?", "Clear the attached sketch from this draft.", drop_sketch, yes="Remove")
            return
        if 80 <= e.hot < 80 + len(sketch_ui.SKETCH_MODES_UI):
            dr.sketch_mode = sketch_ui.SKETCH_MODES_UI[e.hot - 80][0]
            dr.invalidate_compile()
            self.app.redraw(RD_FAST); return
        if e.hot == 10:
            def picked_refs(refs):
                dr.refs = refs
                dr.op = "edit" if (dr.refs or dr.parent_take_id) else "generate"
                dr.invalidate_compile()
                self.app.redraw(RD_FAST)
            self.app.push(AssetPickerScreen, dr.refs, picked_refs)
            return
        if 200 <= e.hot < 210:
            idx = e.hot - 200
            if idx < len(dr.refs):
                dr.refs.pop(idx)
                dr.op = "edit" if (dr.refs or dr.parent_take_id) else "generate"
                dr.invalidate_compile()
                self.app.redraw(RD_FAST)
            return
        if 20 <= e.hot < 24:
            dr.apply_mode(MODES[e.hot - 20][0])
            dr.invalidate_compile()
            self.app.redraw(RD_FAST); return
        if 30 <= e.hot < 36:
            dr.count = QUICK_COUNTS[e.hot - 30]
            self.app.redraw(RD_FAST); return
        if e.hot in (40, 41):
            dr.spread = "seeds" if e.hot == 40 else "explore"
            dr.invalidate_compile()
            self.app.redraw(RD_FAST); return
        if 50 <= e.hot < 55:
            _, dr.width, dr.height = ASPECTS[e.hot - 50]
            if dr.has_sketch():
                dr.sketch_id = ""
                dr.sketch_dirty = True
            self.app.redraw(RD_FAST); return
        if e.hot == 60:
            dr.auto_rewrite = not dr.auto_rewrite; self.app.redraw(RD_FAST); return
        if e.hot == 70:
            self._go()


# ---- Live Streaming Batch Contact Sheet Screen -----------------------------------------------------------------------
class BatchScreen(Screen):
    name, ticks = "images-batch", True

    def __init__(self, app, batch_id, initial=None):
        Screen.__init__(self, app)
        self.bid = batch_id
        self.batch = initial or {"id": batch_id, "title": "Batch", "slots": [], "total": 0, "done": 0, "active": 1}
        self.flt = "all"   # "all" | "starred" | "liked"
        self.page = 0
        self.last_poll = 0.0
        self.polling = False
        self.more_on = False
        self.err = ""

    def enter(self):
        self._poll(force=True)

    def resume(self):
        self.app.redraw(RD_FLASH)
        self._poll(force=True)

    def _poll(self, force=False):
        if self.polling or not self.app.wifi()[1]: return
        now_t = time.monotonic()
        if not force and now_t - self.last_poll < 2.5: return
        self.polling = True
        self.last_poll = now_t
        def got(ok, data, err):
            self.polling = False
            if ok and isinstance(data, dict):
                self.batch = data
                self.app.L.remember_batch(data)
                self._fetch_done_thumbs()
                self.err = ""
            elif err:
                self.err = err
            if self.app.top() is self:
                self.app.redraw(RD_FAST)
        self.app.L.ensure_net().studio_batch(self.bid, got)

    def _batch_aspect(self):
        for s in self.batch.get("slots") or []:
            if s.get("width") and s.get("height"):
                return float(s["width"]) / float(s["height"])
        tpl = self.batch.get("template") or ""
        if tpl == "character_sheet": return 1344.0 / 768.0
        if tpl in ("location", "scene_compose"): return 1024.0 / 768.0
        if tpl == "prop": return 1.0
        return 768.0 / 1024.0

    def _grid_spec(self, n):
        """Aspect-aware tight packing: maximize photo size & count with zero letterbox waste."""
        ar = min(2.2, max(0.5, self._batch_aspect()))
        if ar < 0.92:            # portrait (3:4, Tall) -> 3 columns side by side!
            cols, rows = (2, 2) if n <= 4 else (3, 2) if n <= 6 else (3, 3)
        elif ar <= 1.15:         # square (1:1) -> 3x3
            cols, rows = (2, 2) if n <= 4 else (3, 3)
        elif ar <= 1.50:         # landscape (4:3) -> 2x3 or 3x4
            cols, rows = (2, 3) if n <= 6 else (3, 4)
        else:                    # wide (16:9 character sheets) -> 2x4
            cols, rows = (2, 3) if n <= 6 else (2, 4)
        return cols, rows, cols * rows, ar

    def _fetch_done_thumbs(self):
        L = self.app.L
        vis = self._visible_slots()
        _, _, per, _ = self._grid_spec(len(vis))
        page_slots = vis[self.page * per : (self.page + 2) * per]
        ids = [s["take_id"] for s in page_slots if s.get("take_id") and not L.have("grid", s["take_id"])]
        if ids:
            L.want_thumbs = " ".join(ids[:12])
            L.kick()
            return
        # Once grid thumbs are cached, quietly prefetch full-res for visible drafts so tapping them is instant!
        if not L.busy and not L.want_ahead:
            for s in vis[self.page * per : (self.page + 1) * per]:
                tid = s.get("take_id")
                if tid and not L.have("full", tid):
                    L.want_ahead = tid
                    L.kick()
                    break

    def _visible_slots(self):
        slots = self.batch.get("slots") or []
        if self.flt == "starred":
            return [s for s in slots if s.get("starred")]
        if self.flt == "liked":
            return [s for s in slots if (s.get("vote") or 0) > 0]
        return slots

    def _stop_batch(self):
        def do_stop():
            self.app.L.ensure_net().studio_cancel_batch(self.bid, False, lambda ok, d, e: self._after_action(ok, d, e))
        q = int(self.batch.get("queued") or 0)
        if q > 1:
            kit.Confirm.ask(self.app, None, "Stop remaining %d drafts?" % q,
                            "Finished images are kept. The current image finishes, and queued drafts are cancelled.", do_stop)
        else:
            do_stop()

    def _add_more(self, n):
        self.more_on = False
        self.app.toast("Queueing +%d drafts…" % n)
        self.app.L.ensure_net().studio_more_batch(self.bid, n, lambda ok, d, e: self._after_action(ok, d, e))

    def _after_action(self, ok, data, err):
        if ok and isinstance(data, dict):
            self.batch = data
            self.app.L.remember_batch(data)
        elif err:
            self.err = err
        if self.app.top() is self:
            self.app.redraw(RD_FAST)

    def draw(self, d):
        L = self.app.L
        b = self.batch
        edge, gap = 8.0, 6.0
        d.clear(WHITE)
        active = int(b.get("active") or 0)
        d.header(self.app.fit_text(b.get("title") or "Batch", SEMI, 14, DW - 2 * MARGIN - 140),
                 "Stop" if active else "+ More", HOT_RIGHT)

        # Compact filter pills directly under header (zero wasted status/bottom bars!)
        slots_all = b.get("slots") or []
        n_star = sum(1 for s in slots_all if s.get("starred"))
        n_like = sum(1 for s in slots_all if (s.get("vote") or 0) > 0)
        flts = [("all", "All (%d)" % len(slots_all)), ("starred", "★ Starred (%d)" % n_star), ("liked", "Liked (%d)" % n_like)]
        fy = HEADER_H + 6
        fw = (DW - 2 * edge - 12) / 3
        for i, (fk, fl) in enumerate(flts):
            pill(d, 10 + i, edge + i * (fw + 6), fy, fw, 34, fl, self.flt == fk, pt=8.8)

        y0 = fy + 40
        vis = self._visible_slots()
        if not vis:
            d.text_wrap(SANS, 11, MARGIN, y0 + 80, DW - 2 * MARGIN, 4, 0, CENTRE, DARK,
                        "No starred drafts in this batch yet.\n\nTap any draft and tap ★ to mark your favorites."
                        if self.flt == "starred" else "No drafts here yet.")
        else:
            cols, rows, per, ar = self._grid_spec(len(vis))
            npages = max(1, (len(vis) + per - 1) // per)
            self.page = min(self.page, npages - 1)
            foot_y = (PAGER_Y - 6) if npages > 1 else (DH - 8)
            avail_w = DW - 2 * edge
            avail_h = foot_y - y0
            # Fit exact aspect ratio tightly into the full available rectangle.
            max_cw = (avail_w - (cols - 1) * gap) / cols
            max_ch = (avail_h - (rows - 1) * gap) / rows
            if max_cw / ar <= max_ch:
                cw, ch = max_cw, max_cw / ar
            else:
                ch, cw = max_ch, max_ch * ar
            grid_w = cols * cw + (cols - 1) * gap
            x0 = (DW - grid_w) / 2.0

            page_slots = vis[self.page * per : (self.page + 1) * per]
            for idx, s in enumerate(page_slots):
                r, c = divmod(idx, cols)
                cx, cy = x0 + c * (cw + gap), y0 + r * (ch + gap)
                tid = s.get("take_id")
                if tid:
                    p = L.pic_path("grid", tid) if L.have_real("grid", tid) else ""
                    d.image(p, cx, cy, cw, ch, 0, "…")
                    if s.get("starred"): star_badge(d, cx + 18, cy + 18, True)
                    if s.get("vote"):
                        d.disc(cx + cw - 18, cy + 18, 15, WHITE)
                        d.disc(cx + cw - 18, cy + 18, 12.5, BLACK)
                        d.text_box(SEMI, 8.5, cx + cw - 30, cy + 6, 24, 24, CENTRE, WHITE, "+" if s["vote"] > 0 else "−")
                    if s.get("label"):
                        d.round_rect(cx + 4, cy + ch - 26, cw - 8, 22, 6, WHITE)
                        d.text_box(SEMI, 7.8, cx + 8, cy + ch - 26, cw - 16, 22, CENTRE, BLACK,
                                   self.app.fit_text(s["label"], SEMI, 7.8, cw - 16))
                    d.hot_plain(100 + idx, cx, cy, cw, ch)
                else:
                    d.round_rect(cx, cy, cw, ch, 8, PALE)
                    d.round_frame(cx, cy, cw, ch, 8, 1.2, GRAY)
                    st_lbl = "#%d" % (s.get("index", idx) + 1)
                    if s.get("status") == "running":
                        st_lbl += "\n%d/%d" % (s.get("step") or 0, s.get("total_steps") or 0) if s.get("total_steps") else "\n…"
                    elif s.get("status") == "queued": st_lbl += "\nQueued"
                    elif s.get("status") == "cancelled": st_lbl += "\nStopped"
                    elif s.get("status") == "failed": st_lbl += "\nFailed"
                    if s.get("label"): st_lbl += "\n" + s["label"]
                    d.text_wrap(SANS, 8.8, cx + 6, cy + ch / 2 - 28, cw - 12, 4, 0, CENTRE, DARK, st_lbl)
            if npages > 1:
                d.pager(PAGER_Y, self.page, npages)

        if self.more_on:
            mx, mw, mh = DW - MARGIN - 240, 240, 246
            my = HEADER_H + 10
            d.round_rect(mx, my, mw, mh, 16, WHITE)
            d.round_frame(mx, my, mw, mh, 16, 2.5, BLACK)
            d.text_box(SEMI, 10.5, mx + 16, my + 12, mw - 32, 28, LEFT, BLACK, "Queue More Drafts")
            pill(d, 20, mx + 16, my + 48, mw - 32, 46, "+ 4 More", False, pt=10.0)
            pill(d, 21, mx + 16, my + 102, mw - 32, 46, "+ 8 More", False, pt=10.0)
            pill(d, 22, mx + 16, my + 156, mw - 32, 46, "+ 20 More", False, pt=10.0)
            d.text_box(SANS, 8.5, mx + 16, my + 210, mw - 32, 24, CENTRE, DARK, "Tap outside to close")

    def tick(self):
        L = self.app.L
        L.kick()
        if int(self.batch.get("active") or 0) > 0:
            self._poll(force=False)
        self._fetch_done_thumbs()

    def event(self, e):
        vis = self._visible_slots()
        _, _, per, _ = self._grid_spec(len(vis))
        npages = max(1, (len(vis) + per - 1) // per)
        if e.type == "tap" and self.more_on:
            if e.hot in (20, 21, 22): self._add_more([4, 8, 20][e.hot - 20]); return
            self.more_on = False; self.app.redraw(RD_FAST); return
        if e.type == "tap" and e.hot == HOT_BACK: self.app.pop(); return
        p = slate.pager_event(e, self.page, npages, PG_POP)
        if p is not None:
            if p >= 0 and p != self.page:
                self.page = p; self._fetch_done_thumbs(); self.app.redraw(RD_FAST)
            return
        if e.type != "tap": return
        if e.hot == HOT_RIGHT:
            if int(self.batch.get("active") or 0) > 0: self._stop_batch()
            else: self.more_on = not self.more_on; self.app.redraw(RD_FAST)
            return
        if 10 <= e.hot < 13:
            self.flt = ["all", "starred", "liked"][e.hot - 10]
            self.page = 0
            self.app.redraw(RD_FAST); return
        if 100 <= e.hot < 100 + per:
            idx = self.page * per + (e.hot - 100)
            if idx < len(vis) and vis[idx].get("take_id"):
                done_items = [s for s in vis if s.get("take_id")]
                chosen = vis[idx]["take_id"]
                self.app.open_take_list(done_items, chosen, title=self.batch.get("title") or "Batch")
