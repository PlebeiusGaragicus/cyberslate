"""
main.py — Scratch: Kobo-grade freehand drawing & notebook app for CyberSlate on Kobo Libra Colour.

Architecture (aligned with Kobo Libra Colour's HWTCON pipeline + extended beyond stock):
  - Full-bleed edge-to-edge paper canvas with minimal floating UI pills that duck away into a single tiny corner pill
    (manually via ‹ or automatically while writing when Auto-hide UI is enabled).
  - Floating UI rects are passed as ui_rects to app.paper(), so BOTH fingers and the stylus tip cleanly tap every
    toolbar button, pill, and popover without ever leaking ink underneath.
  - Native C wet ink (app.paper() -> HWTCON A2 for pure black mono tiles, color-preserving DU whenever a tile touches
    any color/grey/pencil/highlighter, tight tile splitting on diagonals, zero FORCE_A2_OUTPUT working-buffer nukes).
  - Cumulative dry-ink settle (~550 ms after lift) via non-flashing GLR16 (mono) or GLRC16+PARTIAL (color) across the
    exact union of all wet-ink tiles touched during the burst.
  - 6 expressive brushes: Fountain, Ballpoint, iPad-style Textured Pencil (world-space paper tooth + tilt shading for
    graphite & colored pencil), Tilt-aware Calligraphy nib, Expressive Brush, and Translucent Highlighter.
  - Lasso tool (circle strokes -> Move / Nudge / Recolor / Duplicate / Delete), Stroke & Area Erasers, 5 size steps,
    4 pressure curves, Kobo Kaleido 3 color & shade palettes, 8 paper templates, and crisp PNG export to Images.
"""
import math
import os
import time

import kit
import slate
from slate import (
    App, BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, PALE,
    RD_FAST, RD_FULL, RD_QUIET, RIGHT, SANS, SEMI, STATUS_W, WHITE, Screen,
)
from store import TEMPLATES, ScratchStore

# ---- Hotspots ----
HOT_NB_TITLE = 10
HOT_PREV_PG = 11
HOT_NEXT_PG = 12
HOT_ADD_PG = 13
HOT_MENU = 14
HOT_DUCK = 15
HOT_TOOL_BASE = 20     # 20..26: fountain, pen, pencil, callig/brush, highlighter, eraser, lasso
HOT_STYLE = 30         # combined size + color style pill -> opens BrushSheet
HOT_UNDO = 32
HOT_REDO = 33
HOT_TPL_BASE = 40      # 40..47: templates
HOT_SWATCH_BASE = 60   # 60..79: color swatches
HOT_BRUSH_BASE = 80    # 80..85: brushes in BrushSheet
HOT_SIZE_BASE = 90     # 90..94: 5 sizes in BrushSheet
HOT_CURVE_BASE = 95    # 95..98: 4 pressure curves in BrushSheet

# Lasso selection floating action bar
HOT_LS_LEFT = 120
HOT_LS_RIGHT = 121
HOT_LS_UP = 122
HOT_LS_DOWN = 123
HOT_LS_COLOR = 124
HOT_LS_COPY = 125
HOT_LS_DEL = 126
HOT_LS_DONE = 127

# Left floating rail tools (Nib at y=126 & Pen at y=190 keep exact coordinates for scratch-stylus-test.py!)
RAIL_TOOLS = [
    ("fountain", "Nib"),
    ("pen", "Pen"),
    ("pencil", "Pencil"),
    ("calligraphy", "Callig"),
    ("highlighter", "Hi-Lt"),
    ("erase_stroke", "Erase"),
    ("lasso", "Lasso"),
]

ALL_BRUSHES = [
    ("fountain", "Fountain"),
    ("pen", "Ballpoint"),
    ("pencil", "Pencil"),
    ("calligraphy", "Callig"),
    ("brush", "Brush"),
    ("highlighter", "Hi-Lt"),
]

# 5 Kobo-matched size presets per tool (XS / S / M / L / XL)
SIZE_PRESETS = {
    "fountain": (2.0, 3.0, 4.2, 5.8, 8.0),
    "pen": (1.6, 2.4, 3.4, 4.6, 6.2),
    "pencil": (2.8, 4.2, 5.8, 8.0, 11.0),
    "calligraphy": (4.0, 6.0, 8.5, 11.5, 15.0),
    "brush": (4.5, 7.0, 10.0, 14.0, 19.0),
    "marker": (4.5, 7.0, 10.0, 14.0, 19.0),
    "highlighter": (14.0, 20.0, 26.0, 34.0, 44.0),
    "erase_stroke": (12.0, 16.0, 22.0, 28.0, 36.0),
    "erase_area": (14.0, 22.0, 30.0, 42.0, 56.0),
    "lasso": (2.2, 2.2, 2.2, 2.2, 2.2),
}

PRESSURE_CURVES = [
    ("smooth", "Smooth"),
    ("linear", "Linear"),
    ("soft", "Soft"),
    ("firm", "Firm"),
]

# Kobo Libra Colour Kaleido 3 tuned monochrome shades + chromatic ink colors
MONO_SHADES = [
    ("Black", (0, 0, 0)),
    ("Charcoal", (68, 68, 68)),
    ("Graphite", (118, 118, 118)),
    ("Slate", (158, 158, 158)),
    ("Silver", (196, 196, 196)),
]

CHROMA_COLORS = [
    ("Red", (198, 12, 48)),
    ("Orange", (238, 120, 48)),
    ("Blue", (0, 101, 189)),
    ("Green", (36, 122, 58)),
    ("Purple", (141, 76, 246)),
    ("Pink", (217, 70, 143)),
]

INK_COLORS = MONO_SHADES + CHROMA_COLORS

HL_COLORS = [
    ("Yellow", (255, 212, 77)),
    ("Cyan", (130, 221, 255)),
    ("Pink", (255, 149, 200)),
    ("Lime", (134, 255, 124)),
    ("Violet", (200, 168, 255)),
]

TPL_LABELS = [
    ("blank", "Blank"),
    ("dot", "Dot"),
    ("grid", "Grid"),
    ("lined", "Lined"),
    ("cornell", "Cornell"),
    ("iso", "Iso"),
    ("music", "Music"),
    ("daily", "Planner"),
]


def _dist_seg_pt(ax, ay, bx, by, px, py):
    dx, dy = bx - ax, by - ay
    l2 = dx * dx + dy * dy
    if l2 <= 1e-6:
        return math.hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / l2))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def _stroke_hit(stroke: dict, epts: list, erad: float) -> bool:
    """True if eraser polyline epts ([x0,y0,...]) comes within erad + stroke_r of any segment."""
    if len(epts) < 2:
        return False
    b = stroke.get("b")
    ex0 = min(epts[0::2]) - erad
    ey0 = min(epts[1::2]) - erad
    ex1 = max(epts[0::2]) + erad
    ey1 = max(epts[1::2]) + erad
    if b and len(b) == 4:
        if ex1 < b[0] or ex0 > b[2] or ey1 < b[1] or ey0 > b[3]:
            return False
    pts = stroke.get("p") or []
    n = len(pts) // 3
    if n <= 0:
        return False
    en = len(epts) // 2
    samples = []
    if en == 1:
        samples.append((epts[0], epts[1]))
    else:
        step = max(4.0, erad * 0.6)
        for j in range(en - 1):
            x0, y0 = epts[j * 2], epts[j * 2 + 1]
            x1, y1 = epts[(j + 1) * 2], epts[(j + 1) * 2 + 1]
            L = math.hypot(x1 - x0, y1 - y0)
            k = max(1, int(math.ceil(L / step)))
            for m in range(k + 1):
                t = m / k
                samples.append((x0 + (x1 - x0) * t, y0 + (y1 - y0) * t))
    for px, py in samples:
        if n == 1:
            if math.hypot(px - pts[0], py - pts[1]) <= erad + pts[2] * 0.5:
                return True
            continue
        for i in range(n - 1):
            ax, ay, aw = pts[i * 3], pts[i * 3 + 1], pts[i * 3 + 2]
            bx, by, bw = pts[(i + 1) * 3], pts[(i + 1) * 3 + 1], pts[(i + 1) * 3 + 2]
            r = erad + max(aw, bw) * 0.5
            if _dist_seg_pt(ax, ay, bx, by, px, py) <= r:
                return True
    return False


def _pt_in_poly(px: float, py: float, poly: list) -> bool:
    """Ray-casting point-in-polygon for flat [x0,y0,x1,y1,...] lasso loop."""
    n = len(poly) // 2
    if n < 3:
        return False
    inside = False
    j = n - 1
    for i in range(n):
        xi, yi = poly[i * 2], poly[i * 2 + 1]
        xj, yj = poly[j * 2], poly[j * 2 + 1]
        if ((yi > py) != (yj > py)) and (px < (xj - xi) * (py - yi) / ((yj - yi) or 1e-9) + xi):
            inside = not inside
        j = i
    return inside


def _stroke_in_lasso(st: dict, poly: list, lb: list) -> bool:
    b = st.get("b")
    if b and len(b) == 4 and lb and len(lb) == 4:
        if b[2] < lb[0] or b[0] > lb[2] or b[3] < lb[1] or b[1] > lb[3]:
            return False
    pts = st.get("p") or []
    n = len(pts) // 3
    if n <= 0:
        return False
    hits = 0
    step = max(1, n // 16)
    checked = 0
    for i in range(0, n, step):
        checked += 1
        if _pt_in_poly(pts[i * 3], pts[i * 3 + 1], poly):
            hits += 1
    return hits > 0 and hits * 3 >= checked


def _stroke_bbox(st: dict):
    b = st.get("b")
    if b and len(b) == 4:
        return list(b)
    pts = st.get("p") or []
    if len(pts) < 3:
        return None
    xs = pts[0::3]
    ys = pts[1::3]
    mw = max(pts[2::3]) * 0.5 + 2.0
    return [min(xs) - mw, min(ys) - mw, max(xs) + mw, max(ys) + mw]


def _draw_tool_glyph(d, tool: str, cx: float, cy: float, fg: int) -> None:
    """Crisp vector glyphs for the floating tool rail."""
    if tool == "fountain":
        d.polygon([cx, cy - 14, cx + 9, cy + 2, cx + 4.5, cy + 13, cx - 4.5, cy + 13, cx - 9, cy + 2], fg)
        d.line(cx, cy - 13, cx, cy + 2, 2.0, WHITE if fg == BLACK else BLACK)
        d.disc(cx, cy + 2, 2.2, WHITE if fg == BLACK else BLACK)
    elif tool == "pen":
        d.line(cx - 9, cy + 11, cx + 9, cy - 11, 3.6, fg)
        d.disc(cx - 10, cy + 12, 2.0, fg)
    elif tool == "pencil":
        # Sharpened graphite pencil with wooden collar + lead tip
        d.line(cx - 6, cy + 7, cx + 9, cy - 8, 6.2, fg)
        d.polygon([cx - 11, cy + 12, cx - 4, cy + 10, cx - 9, cy + 5], fg)
        d.line(cx + 4, cy - 7, cx + 8, cy - 3, 2.0, WHITE if fg == BLACK else BLACK)
    elif tool in ("calligraphy", "brush", "marker"):
        # Angled calligraphy chisel / expressive brush
        d.line(cx - 9, cy + 9, cx + 9, cy - 9, 8.0, fg)
        d.line(cx - 12, cy + 12, cx - 4, cy + 12, 2.6, fg)
    elif tool == "highlighter":
        d.round_rect(cx - 12, cy + 5, 24, 6.5, 2.2, fg)
        d.line(cx - 5, cy + 4, cx + 7, cy - 11, 5.5, fg)
    elif tool == "lasso":
        # Dashed oval lasso loop
        for k in range(8):
            a0 = k * math.pi / 4.0
            a1 = a0 + 0.42
            d.line(cx + 11 * math.cos(a0), cy + 8 * math.sin(a0),
                   cx + 11 * math.cos(a1), cy + 8 * math.sin(a1), 2.4, fg)
    else:
        # Eraser block
        d.round_frame(cx - 11, cy - 7, 22, 14, 3.5, 2.4, fg)
        d.line(cx, cy - 7, cx, cy + 7, 2.0, fg)
        d.fill_rect(cx - 10, cy - 5, 9, 10, fg)


class BrushSheet(Screen):
    """Kobo-inspired floating popover for Brush type, 5 sizes, Kaleido 3 colors/shades, and Pressure curve."""
    name = "scratch-style"
    stylus = True

    def __init__(self, app, tool: str, size_idx: int, ink_rgb: tuple, hl_rgb: tuple, curve: str, on_apply):
        super().__init__(app)
        self.tool = tool if tool in dict(ALL_BRUSHES) else "fountain"
        self.size_idx = max(0, min(4, int(size_idx)))
        self.ink_rgb = tuple(ink_rgb)
        self.hl_rgb = tuple(hl_rgb)
        self.curve = curve if curve in dict(PRESSURE_CURVES) else "smooth"
        self.on_apply = on_apply

    def _box(self):
        w = min(680.0, slate.DW - 48.0)
        h = 516.0
        return (slate.DW - w) / 2.0, (slate.DH - h) / 2.0, w, h

    def enter(self):
        self.app.paper(None)

    def _emit(self):
        self.on_apply(self.tool, self.size_idx, self.ink_rgb, self.hl_rgb, self.curve)

    def draw(self, d):
        x, y, w, h = self._box()
        d.backdrop()
        d.round_rect(x + 4, y + 6, w, h, 24, DARK)
        d.round_rect(x, y, w, h, 24, WHITE)
        d.round_frame(x, y, w, h, 24, 3.0, BLACK)
        d.text_box(BOLD, 13.0, x + 24, y + 14, w - 150, 40, LEFT, BLACK, "Brush, Color & Feel")
        d.small_button(1, x + w - 128, y + 14, 106, 44, "Done", 1)

        # Row 1: 6 Brushes (Fountain, Ballpoint, Pencil, Callig, Brush, Hi-Lt)
        pad = 22.0
        by = y + 66.0
        gap = 8.0
        bw = (w - 2 * pad - gap * 5) / 6.0
        for i, (tid, lbl) in enumerate(ALL_BRUSHES):
            bx = x + pad + i * (bw + gap)
            on = (self.tool == tid)
            fg = WHITE if on else BLACK
            if on:
                d.round_rect(bx, by, bw, 62.0, 14.0, BLACK)
            else:
                d.round_rect(bx, by, bw, 62.0, 14.0, WHITE)
                d.round_frame(bx, by, bw, 62.0, 14.0, 2.0, LIGHT)
            _draw_tool_glyph(d, tid, bx + bw / 2.0, by + 21.0, fg)
            d.text_box(SEMI if on else SANS, 7.2, bx + 2, by + 39.0, bw - 4, 20.0, CENTRE, fg, lbl)
            d.hot(HOT_BRUSH_BASE + i, bx, by, bw, 62.0, 14.0)

        # Row 2: 5 Size Dots (XS / S / M / L / XL)
        sy = by + 76.0
        d.text_box(SEMI, 8.6, x + pad, sy, 96.0, 48.0, LEFT, DARK, "SIZE")
        sw = (w - 2 * pad - 100.0) / 5.0
        radii = (3.5, 6.0, 8.8, 12.0, 15.5)
        for i in range(5):
            cx = x + pad + 100.0 + sw * (i + 0.5)
            cy = sy + 24.0
            sel = (self.size_idx == i)
            if sel:
                d.ring(cx, cy, 22.0, 3.0, BLACK)
            d.disc(cx, cy, radii[i], BLACK)
            d.hot(HOT_SIZE_BASE + i, cx - 28, sy, 56, 48, 14)

        # Row 3 & 4: Palette (Highlighter pastels OR 5 Mono Shades + 6 Kaleido 3 Colors)
        cy0 = sy + 64.0
        is_hl = (self.tool == "highlighter")
        d.text_box(SEMI, 8.6, x + pad, cy0, w - 2 * pad, 24.0, LEFT, DARK,
                   "HIGHLIGHTER COLOR" if is_hl else "SHADES & KALEIDO 3 COLORS")
        if is_hl:
            n = len(HL_COLORS)
            cw = (w - 2 * pad) / n
            cy = cy0 + 58.0
            for i, (lbl, rgb) in enumerate(HL_COLORS):
                cx = x + pad + cw * (i + 0.5)
                sel = (tuple(rgb) == self.hl_rgb)
                if sel:
                    d.ring(cx, cy, 28.0, 3.2, BLACK)
                with d.tint(rgb[0], rgb[1], rgb[2]):
                    d.disc(cx, cy, 21.0, BLACK)
                d.ring(cx, cy, 21.0, 1.6, DARK)
                d.text_box(SEMI if sel else SANS, 7.8, cx - cw / 2.0, cy + 28.0, cw, 22.0, CENTRE, BLACK, lbl)
                d.hot(HOT_SWATCH_BASE + i, cx - 32, cy - 30, 64, 82, 14)
        else:
            # 5 Mono shades on top row, 6 Chroma colors on bottom row
            rows = [(MONO_SHADES, 0, cy0 + 52.0), (CHROMA_COLORS, len(MONO_SHADES), cy0 + 132.0)]
            for pal, off, cy in rows:
                cw = (w - 2 * pad) / len(pal)
                for k, (lbl, rgb) in enumerate(pal):
                    cx = x + pad + cw * (k + 0.5)
                    sel = (tuple(rgb) == self.ink_rgb)
                    if sel:
                        d.ring(cx, cy, 25.0, 3.2, BLACK)
                    if rgb[0] == rgb[1] == rgb[2]:
                        d.disc(cx, cy, 19.0, rgb[0])
                    else:
                        with d.tint(rgb[0], rgb[1], rgb[2]):
                            d.disc(cx, cy, 19.0, BLACK)
                    d.ring(cx, cy, 19.0, 1.5, DARK)
                    d.text_box(SEMI if sel else SANS, 7.4, cx - cw / 2.0, cy + 24.0, cw, 20.0, CENTRE, BLACK, lbl)
                    d.hot(HOT_SWATCH_BASE + off + k, cx - 28, cy - 26, 56, 70, 14)

        # Bottom row: 4 Pressure Curves
        py = y + h - 72.0
        d.text_box(SEMI, 8.4, x + pad, py, 146.0, 48.0, LEFT, DARK, "PRESSURE")
        cg = 8.0
        cpw = (w - 2 * pad - 150.0 - cg * 3) / 4.0
        for i, (cid, lbl) in enumerate(PRESSURE_CURVES):
            px = x + pad + 150.0 + i * (cpw + cg)
            on = (self.curve == cid)
            if on:
                d.round_rect(px, py, cpw, 48.0, 12.0, BLACK)
                d.text_box(SEMI, 9.0, px, py, cpw, 48.0, CENTRE, WHITE, lbl)
            else:
                d.round_rect(px, py, cpw, 48.0, 12.0, WHITE)
                d.round_frame(px, py, cpw, 48.0, 12.0, 1.8, BLACK)
                d.text_box(SANS, 9.0, px, py, cpw, 48.0, CENTRE, BLACK, lbl)
            d.hot(HOT_CURVE_BASE + i, px, py, cpw, 48.0, 12.0)

    def event(self, e):
        if e.type != "tap":
            return
        x, y, w, h = self._box()
        if e.hot in (HOT_BACK, 1) or not (x <= e.x <= x + w and y <= e.y <= y + h):
            self._emit()
            self.app.pop()
            return
        if HOT_BRUSH_BASE <= e.hot < HOT_BRUSH_BASE + len(ALL_BRUSHES):
            self.tool = ALL_BRUSHES[e.hot - HOT_BRUSH_BASE][0]
            self._emit()
            self.app.redraw(RD_FAST)
        elif HOT_SIZE_BASE <= e.hot < HOT_SIZE_BASE + 5:
            self.size_idx = e.hot - HOT_SIZE_BASE
            self._emit()
            self.app.redraw(RD_FAST)
        elif HOT_CURVE_BASE <= e.hot < HOT_CURVE_BASE + len(PRESSURE_CURVES):
            self.curve = PRESSURE_CURVES[e.hot - HOT_CURVE_BASE][0]
            self._emit()
            self.app.redraw(RD_FAST)
        elif HOT_SWATCH_BASE <= e.hot < HOT_SWATCH_BASE + 20:
            idx = e.hot - HOT_SWATCH_BASE
            if self.tool == "highlighter":
                if idx < len(HL_COLORS):
                    self.hl_rgb = tuple(HL_COLORS[idx][1])
            elif idx < len(INK_COLORS):
                self.ink_rgb = tuple(INK_COLORS[idx][1])
            self._emit()
            self.app.redraw(RD_FAST)


def _draw_tpl_preview(d, tid: str, x: float, y: float, w: float, h: float) -> None:
    """Spacious, crisp miniature vector preview of each paper template inside a MenuSheet card."""
    ix, iy, iw, ih = x + 7.0, y + 7.0, w - 14.0, h - 10.0
    if tid == "dot":
        step = 14
        nx = max(1, int((iw - 8) // step))
        ny = max(1, int((ih - 8) // step))
        ox = ix + (iw - nx * step) / 2.0
        oy = iy + (ih - ny * step) / 2.0
        for j in range(ny + 1):
            for i in range(nx + 1):
                d.disc(ox + i * step, oy + j * step, 1.45, GRAY)
    elif tid == "grid":
        step = 14
        for yy in range(int(iy + 10), int(iy + ih - 3), step):
            d.hline(ix + 2, ix + iw - 2, yy, 1.0, LIGHT)
        for xx in range(int(ix + 10), int(ix + iw - 3), step):
            d.line(xx, iy + 2, xx, iy + ih - 2, 1.0, LIGHT)
    elif tid == "lined":
        d.line(ix + 22, iy + 2, ix + 22, iy + ih - 2, 1.4, GRAY)
        for yy in range(int(iy + 13), int(iy + ih - 4), 13):
            d.hline(ix + 2, ix + iw - 2, yy, 1.1, LIGHT)
    elif tid == "cornell":
        ty = iy + 20.0
        sy = iy + ih - 24.0
        cx = ix + iw * 0.30
        d.hline(ix + 2, ix + iw - 2, ty, 1.6, DARK)
        d.hline(ix + 2, ix + iw - 2, sy, 1.6, DARK)
        d.line(cx, ty, cx, sy, 1.5, DARK)
        for yy in range(int(ty + 12), int(sy - 4), 12):
            d.hline(cx + 5, ix + iw - 3, yy, 1.0, LIGHT)
    elif tid == "iso":
        row = 0
        yy = iy + 10.0
        while yy < iy + ih - 4.0:
            ox = 7.5 if (row & 1) else 0.0
            xx = ix + 9.0 + ox
            while xx < ix + iw - 5.0:
                d.disc(xx, yy, 1.45, GRAY)
                xx += 15.0
            yy += 13.0
            row += 1
    elif tid == "music":
        gap_s = (ih - 16.0) / 3.0
        for s_idx in range(3):
            sy = iy + 10.0 + s_idx * gap_s
            st_h = 4 * 4.8
            if sy + st_h < iy + ih - 2.0:
                d.line(ix + 5, sy, ix + 5, sy + st_h, 1.3, DARK)
                d.line(ix + iw - 5, sy, ix + iw - 5, sy + st_h, 1.3, DARK)
                for k in range(5):
                    d.hline(ix + 5, ix + iw - 5, sy + k * 4.8, 1.1, DARK)
    elif tid == "daily":
        hy = iy + 18.0
        mx = ix + iw * 0.52
        d.hline(ix + 2, ix + iw - 2, hy, 1.6, DARK)
        d.line(mx, hy, mx, iy + ih - 2, 1.5, DARK)
        for yy in range(int(hy + 16), int(iy + ih - 5), 16):
            d.hline(ix + 4, ix + 14, yy - 4, 1.4, GRAY)
            d.hline(ix + 18, mx - 6, yy, 1.0, LIGHT)
            d.round_frame(mx + 6, yy - 8.5, 7.5, 7.5, 1.8, 1.2, DARK)
            d.hline(mx + 18, ix + iw - 4, yy, 1.0, LIGHT)


def _draw_menu_icon(d, kind: str, cx: float, cy: float) -> None:
    """Crisp vector action icons for MenuSheet's icon-first bottom dock & header."""
    if kind == "close":
        d.line(cx - 7.5, cy - 7.5, cx + 7.5, cy + 7.5, 2.6, BLACK)
        d.line(cx - 7.5, cy + 7.5, cx + 7.5, cy - 7.5, 2.6, BLACK)
    elif kind == "autohide":
        # Tiny page frame with left sidebar & inward hide chevron
        d.round_frame(cx - 11.5, cy - 9.5, 23.0, 19.0, 3.5, 1.8, DARK)
        d.line(cx - 4.0, cy - 8.5, cx - 4.0, cy + 8.5, 1.6, DARK)
        d.line(cx + 5.5, cy - 3.8, cx + 1.0, cy, 1.8, DARK)
        d.line(cx + 5.5, cy + 3.8, cx + 1.0, cy, 1.8, DARK)
    elif kind == "refresh":
        # Bold circular refresh arrow (clockwise 290 deg arc + geometric arrowhead)
        r = 12.2
        d.arc(cx, cy, r, 2.9, 44.0, 326.0, BLACK)
        a = math.radians(326.0)
        tx, ty = cx + r * math.cos(a), cy + r * math.sin(a)
        ux, uy = -math.sin(a), math.cos(a)
        nx, ny = math.cos(a), math.sin(a)
        d.polygon([
            tx + ux * 6.0, ty + uy * 6.0,
            tx - ux * 4.2 + nx * 5.6, ty - uy * 4.2 + ny * 5.6,
            tx - ux * 4.2 - nx * 5.6, ty - uy * 4.2 - ny * 5.6,
        ], BLACK)
    elif kind == "export":
        # Crisp download/save-to-tray icon
        d.line(cx - 12.0, cy + 11.0, cx + 12.0, cy + 11.0, 2.8, BLACK)
        d.line(cx - 12.0, cy + 3.0, cx - 12.0, cy + 11.0, 2.8, BLACK)
        d.line(cx + 12.0, cy + 3.0, cx + 12.0, cy + 11.0, 2.8, BLACK)
        d.line(cx, cy - 13.0, cx, cy + 4.0, 2.8, BLACK)
        d.line(cx - 7.5, cy - 2.5, cx, cy + 5.0, 2.8, BLACK)
        d.line(cx + 7.5, cy - 2.5, cx, cy + 5.0, 2.8, BLACK)
    elif kind == "notebooks":
        # Bound spiral notebook with spine & cover title lines
        d.round_frame(cx - 10.5, cy - 14.0, 23.5, 28.0, 3.5, 2.4, BLACK)
        d.line(cx - 4.5, cy - 13.0, cx - 4.5, cy + 13.0, 1.8, BLACK)
        for ry in (cy - 7.5, cy, cy + 7.5):
            d.line(cx - 14.5, ry, cx - 8.0, ry, 2.2, BLACK)
        d.line(cx, cy - 5.0, cx + 8.5, cy - 5.0, 2.0, DARK)
        d.line(cx, cy + 1.0, cx + 6.5, cy + 1.0, 2.0, DARK)
    elif kind == "del_page":
        # Folded-corner page with crisp minus badge (remove page from notebook)
        px0, py0, px1, py1 = cx - 12.0, cy - 14.0, cx + 9.0, cy + 12.0
        fold = 6.5
        d.line(px0, py0, px1 - fold, py0, 2.2, BLACK)
        d.line(px1 - fold, py0, px1, py0 + fold, 2.2, BLACK)
        d.line(px1 - fold, py0, px1 - fold, py0 + fold, 1.8, BLACK)
        d.line(px1 - fold, py0 + fold, px1, py0 + fold, 1.8, BLACK)
        d.line(px0, py0, px0, py1, 2.2, BLACK)
        d.line(px0, py1, cx + 1.0, py1, 2.2, BLACK)
        d.line(px1, py0 + fold, px1, cy + 1.0, 2.2, BLACK)
        bx, by, br = cx + 8.0, cy + 8.5, 7.8
        d.disc(bx, by, br + 1.6, WHITE)
        if d.app.color:
            with d.tint(156, 22, 26):
                d.disc(bx, by, br, BLACK)
        else:
            d.disc(bx, by, br, BLACK)
        d.line(bx - 4.0, by, bx + 4.0, by, 2.2, WHITE)


class MenuSheet(Screen):
    """Floating overlay card with spacious visual template preview cards and a single compact icon-first
    bottom dock (Auto-hide toggle + Refresh, Save PNG, Notebooks, and Trash/Delete Page)."""
    name = "scratch-menu"
    stylus = True

    def __init__(self, app, template: str, page_count: int, auto_duck: bool, callbacks: dict):
        super().__init__(app)
        self.template = template
        self.page_count = page_count
        self.auto_duck = auto_duck
        self.cb = callbacks

    def enter(self):
        self.app.paper(None)

    def _box(self):
        w = min(724.0, slate.DW - 40.0)
        h = 528.0
        return (slate.DW - w) / 2.0, (slate.DH - h) / 2.0, w, h

    def _icon_btn(self, d, hot_id: int, bx: float, by: float, sz: float, kind: str) -> None:
        d.round_rect(bx, by, sz, sz, 15.0, WHITE)
        d.round_frame(bx, by, sz, sz, 15.0, 2.0, BLACK)
        if kind == "trash":
            kit.trash_icon(d, bx + sz / 2.0, by + sz / 2.0 + 1.5, 34.0)
        else:
            _draw_menu_icon(d, kind, bx + sz / 2.0, by + sz / 2.0)
        d.hot(hot_id, bx, by, sz, sz, 15.0)

    def draw(self, d):
        x, y, w, h = self._box()
        d.backdrop()
        d.round_rect(x + 4, y + 6, w, h, 26, DARK)
        d.round_rect(x, y, w, h, 26, WHITE)
        d.round_frame(x, y, w, h, 26, 3.0, BLACK)

        # Compact header: title + crisp circular ✕ icon button
        d.text_box(BOLD, 13.0, x + 24, y + 14, w - 100, 42, LEFT, BLACK, "Page & Notebook")
        cx0, cy0 = x + w - 24.0 - 42.0, y + 14.0
        d.round_rect(cx0, cy0, 42.0, 42.0, 21.0, WHITE)
        d.round_frame(cx0, cy0, 42.0, 42.0, 21.0, 2.0, BLACK)
        _draw_menu_icon(d, "close", cx0 + 21.0, cy0 + 21.0)
        d.hot(5, cx0 - 4.0, cy0 - 4.0, 50.0, 50.0, 25.0)

        # 8 Spacious Visual Template Preview Cards (4 x 2 grid, ~160 x 168 each!)
        gap = 12.0
        cw = (w - 48.0 - gap * 3) / 4.0
        ch = 168.0
        for i, (tid, lbl) in enumerate(TPL_LABELS):
            col, row = i % 4, i // 4
            px = x + 24.0 + col * (cw + gap)
            ty = y + 66.0 + row * (ch + 12.0)
            on = (self.template == tid)
            d.round_rect(px, ty, cw, ch, 14.0, WHITE)
            _draw_tpl_preview(d, tid, px, ty, cw, ch - 26.0)
            d.round_frame(px, ty, cw, ch, 14.0, 3.2 if on else 1.6, BLACK if on else LIGHT)
            if on:
                d.round_rect(px + 2.0, ty + ch - 26.0, cw - 4.0, 24.0, 9.0, BLACK)
                d.text_box(SEMI, 8.2, px + 4.0, ty + ch - 26.0, cw - 8.0, 24.0, CENTRE, WHITE, lbl)
            else:
                d.text_box(SANS, 8.2, px + 4.0, ty + ch - 25.0, cw - 8.0, 23.0, CENTRE, DARK, lbl)
            d.hot(HOT_TPL_BASE + i, px, ty, cw, ch, 14.0)

        # Single sleek bottom control bar: Auto-hide toggle on the left, crisp icon buttons + Trash on the right
        by = y + h - 22.0 - 60.0
        d.hline(x + 24, x + w - 24, by - 14.0, 1.2, LIGHT)

        # Left: Auto-hide icon + full non-ellipsized label + native switch_pill (112 x 60)
        _draw_menu_icon(d, "autohide", x + 35.0, by + 30.0)
        lbl = "Auto-hide"
        lw = self.app.text_w(SEMI, 8.8, lbl) + 6.0
        d.text_box(SEMI, 8.8, x + 52.0, by, lw, 60.0, LEFT, BLACK, lbl)
        sx = x + 52.0 + lw + 6.0
        d.switch_pill(sx, by, self.auto_duck)
        d.hot(6, sx - 6.0, by - 4.0, 124.0, 68.0, 30.0)

        # Right: icon-only 58x58 action buttons (Refresh, Save PNG, Notebooks | Trash [+ Delete Page if >1 page])
        sz = 58.0
        bgap = 9.0
        by_btn = by + 1.0
        rx = x + w - 24.0
        if self.page_count > 1:
            rx -= sz
            self._icon_btn(d, 4, rx, by_btn, sz, "del_page")
            rx -= (bgap + sz)
            self._icon_btn(d, 3, rx, by_btn, sz, "trash")
        else:
            rx -= sz
            self._icon_btn(d, 3, rx, by_btn, sz, "trash")

        # Subtle vertical divider separating page destructive action(s) from safe utility icons
        rx -= 10.0
        d.line(rx, by_btn + 10.0, rx, by_btn + sz - 10.0, 1.4, LIGHT)
        rx -= 10.0

        for hot_id, kind in ((2, "notebooks"), (7, "export"), (1, "refresh")):
            rx -= sz
            self._icon_btn(d, hot_id, rx, by_btn, sz, kind)
            rx -= bgap

    def event(self, e):
        if e.type != "tap":
            return
        x, y, w, h = self._box()
        if e.hot in (HOT_BACK, 5) or not (x <= e.x <= x + w and y <= e.y <= y + h):
            self.app.pop()
            return
        if HOT_TPL_BASE <= e.hot < HOT_TPL_BASE + len(TPL_LABELS):
            tpl = TPL_LABELS[e.hot - HOT_TPL_BASE][0]
            self.app.pop()
            self.cb["template"](tpl)
        elif e.hot == 6:
            self.auto_duck = not self.auto_duck
            self.cb["auto_duck"](self.auto_duck)
            self.app.redraw(RD_FAST)
        elif e.hot == 1:
            self.app.pop()
            self.cb["refresh"]()
        elif e.hot == 7:
            self.app.pop()
            self.cb["export"]()
        elif e.hot == 2:
            self.app.pop()
            self.cb["notebooks"]()
        elif e.hot == 3:
            self.app.pop()
            self.cb["clear"](e)
        elif e.hot == 4:
            self.app.pop()
            self.cb["delete_page"](e)


class RenameScreen(Screen):
    """One-line editor screen to name or rename a notebook."""
    name = "scratch-rename"

    def __init__(self, app, title: str, initial: str, on_save):
        super().__init__(app)
        self.title_hdr = title
        self.initial = initial
        self.on_save = on_save

    def enter(self):
        self.app.paper(None)

    def draw(self, d):
        d.clear(WHITE)
        d.header(self.title_hdr, "Save", 1)
        d.editor("nb-title", self.initial, "Notebook name…", single=True)

    def event(self, e):
        if e.type == "enter":
            val = (e.text or "").strip()
            self.app.pop()
            if val:
                self.on_save(val)
        elif e.type == "tap":
            if e.hot == HOT_BACK:
                self.app.pop()
            elif e.hot == 1:
                val = (self.app.text or self.initial).strip()
                self.app.pop()
                if val:
                    self.on_save(val)


class NotebooksScreen(Screen):
    """List, create, rename, and delete Scratch notebooks."""
    name = "scratch-notebooks"

    def __init__(self, app, store: ScratchStore, on_select):
        super().__init__(app)
        self.store = store
        self.on_select = on_select

    def enter(self):
        self.app.paper(None)

    def draw(self, d):
        d.clear(WHITE)
        d.header("Notebooks", "+", 1)
        nbs = self.store.notebooks()
        cur_id = self.store.current_nb()["id"]
        y = HEADER_H + 18.0
        row_h = 84.0
        for i, nb in enumerate(nbs[:7]):
            is_cur = nb["id"] == cur_id
            rx, rw = MARGIN, slate.DW - 2 * MARGIN
            if is_cur:
                d.round_rect(rx, y, rw, row_h, 16, PALE)
                d.round_frame(rx, y, rw, row_h, 16, 2.5, BLACK)
            else:
                d.round_rect(rx, y, rw, row_h, 16, WHITE)
                d.round_frame(rx, y, rw, row_h, 16, 1.8, LIGHT)
            d.text_box(BOLD if is_cur else SEMI, 12.0, rx + 22, y + 10, rw - 240, 36, LEFT, BLACK, nb.get("title", "Notebook"))
            np = len(nb.get("pages") or [])
            sub = "%d %s · %s" % (np, "page" if np == 1 else "pages", nb.get("template", "dot").title())
            d.text_box(SANS, 9.2, rx + 22, y + 46, rw - 240, 28, LEFT, DARK, sub)
            d.hot(100 + i, rx, y, rw - 200, row_h, 16)
            d.small_button(200 + i, rx + rw - 190, y + 14, 96, 56, "Rename", 0)
            if len(nbs) > 1:
                d.small_button(300 + i, rx + rw - 84, y + 14, 72, 56, "Del", 0)
            y += row_h + 12.0

    def event(self, e):
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.hot == 1:
            def created(name):
                nb = self.store.create_nb(name, "dot")
                self.app.pop()
                self.on_select(nb["id"])
            self.app.push(RenameScreen, "New Notebook", "", created)
            return
        nbs = self.store.notebooks()
        if 100 <= e.hot < 100 + len(nbs):
            nb = nbs[e.hot - 100]
            self.app.pop()
            self.on_select(nb["id"])
        elif 200 <= e.hot < 200 + len(nbs):
            nb = nbs[e.hot - 200]
            def renamed(name):
                self.store.rename_nb(nb["id"], name)
                self.app.redraw(RD_FAST)
            self.app.push(RenameScreen, "Rename Notebook", nb.get("title", ""), renamed)
        elif 300 <= e.hot < 300 + len(nbs):
            nb = nbs[e.hot - 300]
            def do_del():
                self.store.delete_nb(nb["id"])
                self.on_select(self.store.current_nb()["id"])
                self.app.redraw(RD_FAST)
            kit.Confirm.ask(
                self.app, e,
                "Delete \"%s\"?" % nb.get("title", "Notebook"),
                "All %d pages in this notebook will be removed." % len(nb.get("pages") or []),
                do_del,
            )


class ScratchScreen(Screen):
    """Full-bleed e-ink drawing canvas with minimal floating/ducking UI (finger + stylus), Kobo-faithful HWTCON ink,
    textured graphite/colored pencil, tilt calligraphy, expressive brush, and Lasso selection."""
    name = "scratch"
    stylus = True

    def __init__(self, app):
        super().__init__(app)
        self.store = None
        self.nb = None
        self.page_idx = 0
        self.page_id = ""
        self.page = {"template": "dot", "strokes": []}
        self.tool = "fountain"
        self.alt_brush = "calligraphy"     # toggled between calligraphy & brush on rail slot 3
        self.erase_mode = "erase_stroke"   # "erase_stroke" | "erase_area"
        self.size_idx = 2                  # 0..4 (XS/S/M/L/XL)
        self.curve = "smooth"              # smooth / linear / soft / firm
        self.ink_color = (0, 0, 0)
        self.hl_color = (255, 212, 77)
        self.ducked = False                # Zen canvas mode: chrome ducks into a tiny corner pill!
        self.auto_duck = False             # Auto-duck chrome as soon as pen touches paper
        self._exporting = False
        self.undo_stack = []
        self.redo_stack = []
        self.sel_idxs = []                 # Lasso selected stroke indices
        self._erase_snap = None
        self._dirty_box = None
        self._dirty_needs_redraw = False
        self._settle_gen = 0
        self._sb = False
        self._back = None

    def enter(self):
        self.store = ScratchStore(self.app.data)
        pf = self.store.prefs()
        self.auto_duck = bool(pf.get("auto_duck", False))
        if pf.get("curve") in dict(PRESSURE_CURVES):
            self.curve = pf["curve"]
        if isinstance(pf.get("size_idx"), int) and 0 <= pf["size_idx"] < 5:
            self.size_idx = pf["size_idx"]
        self._open_nb(self.store.current_nb()["id"])
        self._sync_paper()

    def quick_note(self):
        """A quick note (right button held, awake or on standby face): fresh page in Quick notes."""
        if self._back is None and self.nb:
            self._back = (self.nb["id"], self.page_idx)
        self.nb = self.store.quick_nb()
        last = len(self.nb["pages"]) - 1
        blank = not self.store.load_page(self.nb["id"], self.nb["pages"][last], self.nb.get("template", "dot"))["strokes"]
        self._load_page(last if blank else self.store.add_page(self.nb))
        self.app.logm("scratch: a quick note: page %d of %d in %s" % (self.page_idx + 1, len(self.nb["pages"]), self.nb.get("title", "")))
        self._sync_paper()
        self.app.redraw(RD_FULL)

    def note_done(self):
        """Quick note put away over a Scratch that was open before it."""
        back, self._back = self._back, None
        if not back or not any(nb.get("id") == back[0] for nb in self.store.notebooks()):
            return
        self.nb = self.store.select_nb(back[0])
        self._load_page(back[1])
        self.app.logm("scratch: the quick note put away: back on page %d of %s" % (self.page_idx + 1, self.nb.get("title", "")))
        self._sync_paper()
        self.app.redraw(RD_FAST)

    def _has_next(self) -> bool:
        return self.page_idx < len(self.nb["pages"]) - 1 or bool(self.page["strokes"])

    def _foot(self) -> float:
        return 86.0 if self.app.standby else 0.0

    def resume(self):
        self._sync_paper()

    def leave(self):
        self._settle_gen += 1
        self.app.paper(None)

    def _open_nb(self, nb_id: str):
        self.nb = self.store.select_nb(nb_id)
        idx = int(self.nb.get("page_idx", 0))
        pages = self.nb.get("pages") or []
        if idx < 0 or idx >= len(pages):
            idx = 0
        self._load_page(idx)

    def _load_page(self, idx: int):
        pages = self.nb["pages"]
        self.page_idx = max(0, min(len(pages) - 1, idx))
        self.nb["page_idx"] = self.page_idx
        self.page_id = pages[self.page_idx]
        self.page = self.store.load_page(self.nb["id"], self.page_id, self.nb.get("template", "dot"))
        self.undo_stack = []
        self.redo_stack = []
        self.sel_idxs = []
        self._dirty_box = None
        self._settle_gen += 1
        self.store.save_index()

    def _save_page(self):
        self.store.save_page(self.nb["id"], self.page_id, self.page)

    def _paper_rect(self):
        """Full-bleed paper canvas! Floating UI pills sit cleanly on top via ui_rects."""
        if self.app.standby:
            return 94.0, HEADER_H + 6.0, slate.DW - 104.0, slate.DH - HEADER_H - 12.0 - self._foot()
        return 0.0, 0.0, float(slate.DW), float(slate.DH)

    def _top_left_rect(self):
        title = self.nb.get("title", "Scratchpad") if self.nb else "Scratchpad"
        max_tw = max(90.0, slate.DW - STATUS_W - 470.0)
        shown = self.app.fit_text(title + " ▾", SEMI, 11.2, max_tw)
        tw = min(max_tw + 10.0, self.app.text_w(SEMI, 11.2, shown) + 18.0)
        return (12.0, 12.0, 96.0 + tw + 10.0, 48.0)

    def _top_right_rect(self):
        n_pages = len(self.nb["pages"]) if self.nb else 1
        pg_lbl = "%d/%d" % (self.page_idx + 1, n_pages)
        lw = max(44.0, self.app.text_w(SEMI, 9.2, pg_lbl) + 14.0)
        pw = 38.0 + lw + 38.0 + 44.0 + 44.0 + 12.0
        sx = slate.DW - STATUS_W - 14.0
        return (sx - 10.0 - pw, 12.0, pw, 48.0)

    def _ui_rects(self) -> list:
        """Exact bounding boxes of minimal floating pills over full-bleed paper (finger & stylus both tap them!)."""
        if self._exporting:
            return []
        if self.app.standby:
            return [(0.0, 0.0, slate.DW, HEADER_H + 4.0), (0.0, HEADER_H, 74.0, slate.DH - HEADER_H)]
        rects = []
        if self.ducked:
            # Tiny icon-only corner pill: [ ● | ↶ ]
            rects.append((10.0, 10.0, 92.0, 50.0))
        else:
            rects.append(self._top_left_rect())
            rects.append(self._top_right_rect())
            # System status slot pill at top-right
            rects.append((slate.DW - STATUS_W - 18.0, 6.0, STATUS_W + 18.0, 60.0))
            # Whisper-thin floating left icon-only tool capsule (x=10..70)
            rects.append((10.0, 92.0, 60.0, slate.DH - 104.0))
        sb = self._sel_bar_rect()
        if sb:
            rects.append(sb)
        return rects

    def _sel_bbox(self):
        if not self.sel_idxs:
            return None
        strokes = self.page["strokes"]
        bx0, by0, bx1, by1 = 1e9, 1e9, -1e9, -1e9
        found = False
        for i in self.sel_idxs:
            if 0 <= i < len(strokes):
                b = _stroke_bbox(strokes[i])
                if b:
                    found = True
                    bx0, by0 = min(bx0, b[0]), min(by0, b[1])
                    bx1, by1 = max(bx1, b[2]), max(by1, b[3])
        return [bx0, by0, bx1, by1] if found else None

    def _sel_bar_rect(self):
        sb = self._sel_bbox()
        if not sb:
            return None
        bw, bh = 568.0, 56.0
        cx = 0.5 * (sb[0] + sb[2])
        min_x = 16.0 if self.ducked else 98.0
        bx = max(min_x, min(slate.DW - bw - 14.0, cx - bw / 2.0))
        top_min = 74.0 if self.ducked else (HEADER_H + 8.0)
        by = sb[1] - bh - 12.0
        if by < top_min:
            by = min(slate.DH - bh - 14.0 - self._foot(), sb[3] + 12.0)
        return (bx, by, bw, bh)

    def _active_tool_key(self) -> str:
        if self.tool == "erase_stroke":
            return self.erase_mode
        return self.tool

    def _active_size(self) -> float:
        k = self._active_tool_key()
        presets = SIZE_PRESETS.get(k, (2.0, 3.0, 4.2, 5.8, 8.0))
        return presets[max(0, min(len(presets) - 1, self.size_idx))]

    def _active_color(self) -> tuple:
        if self.tool == "highlighter":
            return self.hl_color
        return self.ink_color

    def _sync_paper(self):
        self._sb = self.app.standby
        k = self._active_tool_key()
        self.app.paper(
            rect=self._paper_rect(),
            tool=k,
            size=self._active_size(),
            color=self._active_color(),
            min_p=0.28,
            gamma=1.15,
            btn1="highlighter",
            btn2="erase_stroke",
            curve=self.curve,
            ui_rects=self._ui_rects(),
        )

    def _push_undo(self):
        snap = [dict(s) for s in self.page["strokes"]]
        self.undo_stack.append(snap)
        if len(self.undo_stack) > 50:
            self.undo_stack.pop(0)
        self.redo_stack.clear()

    def _schedule_settle(self, bbox, needs_redraw: bool = False):
        if bbox and len(bbox) == 4:
            if self._dirty_box is None:
                self._dirty_box = list(bbox)
            else:
                self._dirty_box[0] = min(self._dirty_box[0], bbox[0])
                self._dirty_box[1] = min(self._dirty_box[1], bbox[1])
                self._dirty_box[2] = max(self._dirty_box[2], bbox[2])
                self._dirty_box[3] = max(self._dirty_box[3], bbox[3])
        if needs_redraw:
            self._dirty_needs_redraw = True
        self._settle_gen += 1
        gen = self._settle_gen

        def do_settle():
            if gen != self._settle_gen or self._dirty_box is None or self.app.top() is not self:
                return
            px, py, pw, ph = self._paper_rect()
            x0 = max(px, self._dirty_box[0] - 10.0)
            y0 = max(py, self._dirty_box[1] - 10.0)
            x1 = min(px + pw, self._dirty_box[2] + 10.0)
            y1 = min(py + ph, self._dirty_box[3] + 10.0)
            do_rd = self._dirty_needs_redraw
            self._dirty_box = None
            self._dirty_needs_redraw = False
            if x1 > x0 + 2 and y1 > y0 + 2:
                if do_rd:
                    self.app.redraw(RD_QUIET)
                self.app.update(x0, y0, x1 - x0, y1 - y0, wf="REAGL", flash=False)

        self.app.after(0.55, do_settle)

    # ---- Drawing ----

    def _draw_floating_top(self, d):
        if self.app.standby:
            d.header("")
            title = self.nb.get("title", "Scratchpad") if self.nb else "Scratchpad"
            n = len(self.nb["pages"]) if self.nb else 1
            d.text_box(SEMI, 13.5, MARGIN, 0.0, slate.DW - 2 * MARGIN - 140.0, HEADER_H, LEFT, BLACK,
                       "%s  ·  page %d of %d" % (self.app.fit_text(title, SEMI, 13.5, 420.0), self.page_idx + 1, n))
            return

        if self.ducked:
            # Ultra-minimal icon-only floating corner pill: [ ● | ↶ ] (no text!)
            px, py, pw, ph = 12.0, 12.0, 88.0, 46.0
            d.round_rect(px + 1.5, py + 2.5, pw, ph, ph / 2.0, LIGHT)
            d.round_rect(px, py, pw, ph, ph / 2.0, WHITE)
            d.round_frame(px, py, pw, ph, ph / 2.0, 1.8, DARK)
            # Active color dot + subtle expand chevron
            col = self._active_color()
            cx = px + 23.0
            cy = py + ph / 2.0
            if col[0] == col[1] == col[2]:
                d.disc(cx, cy, 9.0, col[0])
            else:
                with d.tint(col[0], col[1], col[2]):
                    d.disc(cx, cy, 9.0, BLACK)
            d.ring(cx, cy, 9.0, 1.4, DARK)
            d.hot(HOT_DUCK, px, py, 44.0, ph, ph / 2.0)
            # Divider + Undo icon
            d.line(px + 44.0, py + 10.0, px + 44.0, py + ph - 10.0, 1.2, LIGHT)
            can_u = bool(self.undo_stack)
            d.text_box(BOLD, 12.0, px + 45.0, py, 41.0, ph, CENTRE, BLACK if can_u else LIGHT, "↶")
            if can_u:
                d.hot(HOT_UNDO, px + 44.0, py, 44.0, ph, ph / 2.0)
            return

        # ---- Expanded ultra-minimal floating top pills (NO full-width header bar — full-bleed paper up to y=0!) ----
        # 1. Top-left pill: [ ✕ | « | Title ▾ ]
        lx, ly, lw, lh = self._top_left_rect()
        r = lh / 2.0
        d.round_rect(lx + 1.5, ly + 2.5, lw, lh, r, LIGHT)
        d.round_rect(lx, ly, lw, lh, r, WHITE)
        d.round_frame(lx, ly, lw, lh, r, 1.6, DARK)
        # Close ✕ (crisp vector cross)
        cx0, cy0 = lx + 24.0, ly + lh / 2.0
        d.line(cx0 - 7.5, cy0 - 7.5, cx0 + 7.5, cy0 + 7.5, 2.6, BLACK)
        d.line(cx0 + 7.5, cy0 - 7.5, cx0 - 7.5, cy0 + 7.5, 2.6, BLACK)
        d.hot(HOT_BACK, lx, ly, 46.0, lh, r)
        # Duck «
        d.line(lx + 46.0, ly + 10.0, lx + 46.0, ly + lh - 10.0, 1.2, LIGHT)
        d.text_box(BOLD, 12.0, lx + 48.0, ly, 42.0, lh, CENTRE, BLACK, "«")
        d.hot(HOT_DUCK, lx + 46.0, ly, 44.0, lh, 12.0)
        # Notebook title selector
        d.line(lx + 92.0, ly + 10.0, lx + 92.0, ly + lh - 10.0, 1.2, LIGHT)
        title = self.nb.get("title", "Scratchpad") if self.nb else "Scratchpad"
        max_tw = max(90.0, slate.DW - STATUS_W - 470.0)
        shown = self.app.fit_text(title + " ▾", SEMI, 11.2, max_tw)
        d.text_box(SEMI, 11.2, lx + 102.0, ly, lw - 110.0, lh, LEFT, BLACK, shown)
        d.hot(HOT_NB_TITLE, lx + 92.0, ly, lw - 92.0, lh, r)

        # 2. Top-right pill: [ ‹ 1/1 › | + | ⋯ ]
        rx, ry, rw, rh = self._top_right_rect()
        rr = rh / 2.0
        d.round_rect(rx + 1.5, ry + 2.5, rw, rh, rr, LIGHT)
        d.round_rect(rx, ry, rw, rh, rr, WHITE)
        d.round_frame(rx, ry, rw, rh, rr, 1.6, DARK)
        n_pages = len(self.nb["pages"]) if self.nb else 1
        can_prev = self.page_idx > 0
        can_next = self.page_idx < n_pages - 1
        pg_lbl = "%d/%d" % (self.page_idx + 1, n_pages)
        plw = max(44.0, self.app.text_w(SEMI, 9.2, pg_lbl) + 14.0)

        x_ = rx + 4.0
        d.text_box(BOLD, 12.0, x_, ry, 36.0, rh, CENTRE, BLACK if can_prev else LIGHT, "‹")
        if can_prev:
            d.hot(HOT_PREV_PG, x_, ry, 36.0, rh, rr)
        x_ += 36.0
        d.text_box(SEMI, 9.2, x_, ry, plw, rh, CENTRE, DARK, pg_lbl)
        x_ += plw
        d.text_box(BOLD, 12.0, x_, ry, 36.0, rh, CENTRE, BLACK if can_next else LIGHT, "›")
        if can_next:
            d.hot(HOT_NEXT_PG, x_, ry, 36.0, rh, 12.0)
        x_ += 38.0
        d.line(x_, ry + 10.0, x_, ry + rh - 10.0, 1.2, LIGHT)
        # + New page
        acx, acy = x_ + 22.0, ry + rh / 2.0
        d.line(acx - 7.5, acy, acx + 7.5, acy, 2.6, BLACK)
        d.line(acx, acy - 7.5, acx, acy + 7.5, 2.6, BLACK)
        d.hot(HOT_ADD_PG, x_ + 2.0, ry, 40.0, rh, 12.0)
        x_ += 44.0
        d.line(x_, ry + 10.0, x_, ry + rh - 10.0, 1.2, LIGHT)
        # ⋯ Menu
        mcx, mcy = x_ + 22.0, ry + rh / 2.0
        for k in (-1, 0, 1):
            d.disc(mcx + k * 7.5, mcy, 2.4, BLACK)
        d.hot(HOT_MENU, x_ + 2.0, ry, 42.0, rh, rr)

        # 3. Floating system status slot pill (Wi-Fi / BT / Battery / Control Center)
        sx = slate.DW - STATUS_W - 14.0
        d.round_rect(sx - 2, 10.0, STATUS_W + 4, 52.0, 26.0, WHITE)
        d.status_slot(sx, 4.0, STATUS_W, 64.0)

    def _draw_floating_rail(self, d):
        if self.ducked and not self.app.standby:
            return
        # Whisper-thin 56-du-wide icon-only floating capsule (no text labels, no cluttered inner boxes!)
        rx = 12.0
        rw = 56.0
        top_y = 94.0
        bot_y = slate.DH - 14.0 - self._foot()
        cr = 26.0
        d.round_rect(rx + 1.5, top_y + 2.5, rw, bot_y - top_y, cr, LIGHT)
        d.round_rect(rx, top_y, rw, bot_y - top_y, cr, WHITE)
        d.round_frame(rx, top_y, rw, bot_y - top_y, cr, 1.6, DARK)

        cx = rx + rw / 2.0
        # Exact vertical centers for Nib (126) and Pen (190), then compact 50-du spacing below
        if self.app.standby:
            centers = (126.0, 190.0, 238.0, 286.0, 334.0, 382.0, 430.0)
        else:
            centers = (126.0, 190.0, 244.0, 296.0, 348.0, 400.0, 452.0)

        for i, (tid, _lbl) in enumerate(RAIL_TOOLS):
            cy = centers[i]
            eff_tid = self.alt_brush if tid == "calligraphy" else tid
            on = (self.tool == eff_tid)
            fg = WHITE if on else BLACK
            if on:
                d.round_rect(rx + 6.0, cy - 22.0, rw - 12.0, 44.0, 16.0, BLACK)
            _draw_tool_glyph(d, eff_tid, cx, cy, fg)
            # Tiny mode indicator dot on active Erase (solid=stroke, hollow=area) or Callig/Brush
            if on and eff_tid == "erase_stroke" and self.erase_mode == "erase_area":
                d.disc(cx, cy + 16.0, 2.2, WHITE)
            elif on and eff_tid == "brush":
                d.disc(cx, cy + 16.0, 2.2, WHITE)
            d.hot(HOT_TOOL_BASE + i, rx + 2.0, cy - 25.0, rw - 4.0, 50.0, 16.0)

        # Subtle divider + Live Color/Size Swatch button (opens BrushSheet)
        if not self.app.standby:
            dy = 488.0
            d.hline(rx + 12.0, rx + rw - 12.0, dy, 1.2, LIGHT)
            sy = 528.0
            col = self._active_color()
            dot_r = (6.0, 8.0, 10.5, 13.0, 15.5)[self.size_idx]
            if col[0] == col[1] == col[2]:
                d.disc(cx, sy, dot_r, col[0])
            else:
                with d.tint(col[0], col[1], col[2]):
                    d.disc(cx, sy, dot_r, BLACK)
            d.ring(cx, sy, dot_r, 1.6, DARK)
            d.hot(HOT_STYLE, rx + 2.0, sy - 26.0, rw - 4.0, 52.0, 18.0)

        # Subtle divider + Icon-only Undo (y=650) & Redo (y=710) anchored at bottom
        uy = slate.DH - 108.0 - self._foot() + (10.0 if self._foot() else 0.0)
        ry = uy + 60.0
        d.hline(rx + 12.0, rx + rw - 12.0, uy - 34.0, 1.2, LIGHT)
        can_u = bool(self.undo_stack)
        can_r = bool(self.redo_stack)
        d.text_box(BOLD, 14.0, rx, uy - 24.0, rw, 48.0, CENTRE, BLACK if can_u else LIGHT, "↶")
        if can_u:
            d.hot(HOT_UNDO, rx + 2.0, uy - 24.0, rw - 4.0, 48.0, 16.0)
        d.text_box(BOLD, 14.0, rx, ry - 24.0, rw, 48.0, CENTRE, BLACK if can_r else LIGHT, "↷")
        if can_r:
            d.hot(HOT_REDO, rx + 2.0, ry - 24.0, rw - 4.0, 48.0, 16.0)

    def _draw_lasso_selection(self, d):
        sb = self._sel_bbox()
        bar = self._sel_bar_rect()
        if not sb or not bar:
            return
        x0, y0, x1, y1 = sb[0] - 6.0, sb[1] - 6.0, sb[2] + 6.0, sb[3] + 6.0
        d.dashed_line(x0, y0, x1, y0, 2.2, 8.0, BLACK)
        d.dashed_line(x1, y0, x1, y1, 2.2, 8.0, BLACK)
        d.dashed_line(x1, y1, x0, y1, 2.2, 8.0, BLACK)
        d.dashed_line(x0, y1, x0, y0, 2.2, 8.0, BLACK)

        bx, by, bw, bh = bar
        d.round_rect(bx + 2, by + 3, bw, bh, 18.0, LIGHT)
        d.round_rect(bx, by, bw, bh, 18.0, WHITE)
        d.round_frame(bx, by, bw, bh, 18.0, 2.4, BLACK)
        btns = [
            (HOT_LS_LEFT, "←", 46),
            (HOT_LS_UP, "↑", 46),
            (HOT_LS_DOWN, "↓", 46),
            (HOT_LS_RIGHT, "→", 46),
            (HOT_LS_COLOR, "Color", 98),
            (HOT_LS_COPY, "Copy", 90),
            (HOT_LS_DEL, "Del", 78),
            (HOT_LS_DONE, "✓", 50),
        ]
        cx = bx + 10.0
        for hid, lbl, w_ in btns:
            d.small_button(hid, cx, by + 6.0, w_, bh - 12.0, lbl, 1 if hid == HOT_LS_DONE else 0)
            cx += w_ + 6.0

    def draw(self, d):
        if self._sb != self.app.standby:
            self._sync_paper()
        px, py, pw, ph = self._paper_rect()
        d.clear(WHITE)
        with d.clip(px, py, pw, ph):
            d.paper_grid(self.page.get("template", "dot"), px, py, pw, ph)
            for st in self.page.get("strokes", []):
                pts = st.get("p") or []
                col = st.get("c") or [0, 0, 0]
                mode = int(st.get("m", 0))
                if len(pts) >= 3:
                    d.stroke(pts, int(col[0]), int(col[1]), int(col[2]), mode)
        if not self._exporting:
            self._draw_lasso_selection(d)
            self._draw_floating_top(d)
            self._draw_floating_rail(d)
            if self.app.standby:
                d.standby_dock("note", ("<" if self.page_idx > 0 else "") + (">" if self._has_next() else ""))

    # ---- Selection & Erase helpers ----

    def _move_selected(self, dx: float, dy: float):
        if not self.sel_idxs:
            return
        self._push_undo()
        strokes = self.page["strokes"]
        for i in self.sel_idxs:
            if 0 <= i < len(strokes):
                st = strokes[i]
                pts = list(st.get("p") or [])
                for k in range(0, len(pts) - 2, 3):
                    pts[k] = round(pts[k] + dx, 1)
                    pts[k + 1] = round(pts[k + 1] + dy, 1)
                st["p"] = pts
                b = st.get("b")
                if b and len(b) == 4:
                    st["b"] = [round(b[0] + dx, 1), round(b[1] + dy, 1), round(b[2] + dx, 1), round(b[3] + dy, 1)]
        self._save_page()
        self._sync_paper()
        self.app.redraw(RD_FAST)

    def _copy_selected(self):
        if not self.sel_idxs:
            return
        self._push_undo()
        strokes = self.page["strokes"]
        new_idxs = []
        for i in self.sel_idxs:
            if 0 <= i < len(strokes):
                src = strokes[i]
                pts = list(src.get("p") or [])
                for k in range(0, len(pts) - 2, 3):
                    pts[k] = round(pts[k] + 24.0, 1)
                    pts[k + 1] = round(pts[k + 1] + 24.0, 1)
                b = src.get("b")
                nb = [round(b[0] + 24.0, 1), round(b[1] + 24.0, 1), round(b[2] + 24.0, 1), round(b[3] + 24.0, 1)] if (b and len(b) == 4) else None
                strokes.append({"t": src.get("t", "fountain"), "c": list(src.get("c") or [0, 0, 0]),
                                "m": int(src.get("m", 0)), "p": pts, "b": nb})
                new_idxs.append(len(strokes) - 1)
        self.sel_idxs = new_idxs
        self._save_page()
        self._sync_paper()
        self.app.redraw(RD_FAST)

    def _delete_selected(self):
        if not self.sel_idxs:
            return
        self._push_undo()
        kill = set(self.sel_idxs)
        self.page["strokes"] = [s for i, s in enumerate(self.page["strokes"]) if i not in kill]
        self.sel_idxs = []
        self._save_page()
        self._sync_paper()
        self.app.redraw(RD_FAST)

    def _recolor_selected(self):
        if not self.sel_idxs:
            return
        cur = tuple(self.page["strokes"][self.sel_idxs[0]].get("c") or [0, 0, 0])
        def picked(_tool, _sz, ink_rgb, _hl, _cv):
            self._push_undo()
            for i in self.sel_idxs:
                if 0 <= i < len(self.page["strokes"]):
                    self.page["strokes"][i]["c"] = list(ink_rgb)
            self._save_page()
            self.app.redraw(RD_FAST)
        self.app.backdrop()
        self.app.push(BrushSheet, "fountain", self.size_idx, cur, self.hl_color, self.curve, picked)

    def _erase_by_pts(self, epts: list, erad: float) -> bool:
        strokes = self.page["strokes"]
        keep = []
        del_box = None
        removed = 0
        for st in strokes:
            if _stroke_hit(st, epts, erad):
                removed += 1
                b = st.get("b")
                if b and len(b) == 4:
                    if del_box is None:
                        del_box = list(b)
                    else:
                        del_box[0] = min(del_box[0], b[0])
                        del_box[1] = min(del_box[1], b[1])
                        del_box[2] = max(del_box[2], b[2])
                        del_box[3] = max(del_box[3], b[3])
            else:
                keep.append(st)
        if not removed:
            return False
        if self._erase_snap is None:
            self._erase_snap = [dict(s) for s in strokes]
        self.page["strokes"] = keep
        self.sel_idxs = []
        self._save_page()
        if del_box:
            px, py, pw, ph = self._paper_rect()
            x0 = max(px, del_box[0] - 10.0)
            y0 = max(py, del_box[1] - 10.0)
            x1 = min(px + pw, del_box[2] + 10.0)
            y1 = min(py + ph, del_box[3] + 10.0)
            if x1 > x0 + 2 and y1 > y0 + 2:
                self.app.redraw(RD_QUIET)
                self.app.update(x0, y0, x1 - x0, y1 - y0, wf="REAGL", flash=False)
                return True
        self.app.redraw(RD_FAST)
        return True

    def _export_page_png(self):
        """Render clean edge-to-edge page (no UI pills!), write PNG, and send to Images."""
        self._exporting = True
        self.app.redraw(RD_QUIET)
        nm = "scratch-%s.png" % time.strftime("%Y%m%d-%H%M%S")
        fp = self.app.save_png(nm)
        self._exporting = False
        self.app.redraw(RD_FAST)
        def hand_off():
            if os.path.exists(fp):
                self.app.hand("photos", {"kind": "image", "file": fp, "title": self.nb.get("title", "Scratch")})
            self.app.toast("Saved PNG to Images")
        self.app.after(0.2, hand_off)

    def _open_style_sheet(self):
        def applied(tool, sz, ink_rgb, hl_rgb, curve):
            self.tool = tool
            if tool in ("calligraphy", "brush"):
                self.alt_brush = tool
            self.size_idx = sz
            self.ink_color = tuple(ink_rgb)
            self.hl_color = tuple(hl_rgb)
            self.curve = curve
            self.store.save_prefs(size_idx=self.size_idx, curve=self.curve)
            self._sync_paper()
            self.app.redraw(RD_FAST)
        self.app.backdrop()
        self.app.push(BrushSheet, self.tool, self.size_idx, self.ink_color, self.hl_color, self.curve, applied)

    def _open_menu(self):
        def set_tpl(tpl):
            self.page["template"] = tpl
            self.nb["template"] = tpl
            self._save_page()
            self.app.redraw(RD_FULL)

        def set_auto_duck(on):
            self.auto_duck = bool(on)
            self.store.save_prefs(auto_duck=self.auto_duck)

        def do_clear(ev):
            if not self.page["strokes"]:
                self.app.pop()
                self.app.toast("Page is already blank")
                return
            def confirmed():
                self._push_undo()
                self.page["strokes"] = []
                self.sel_idxs = []
                self._save_page()
                self._sync_paper()
                self.app.redraw(RD_FULL)
            kit.Confirm.ask(self.app, ev, "Clear this page?", "All strokes on this page will be cleared.", confirmed, yes="Clear")

        def do_del_page(ev):
            def confirmed():
                idx = self.store.delete_page(self.nb, self.page_idx)
                self._load_page(idx)
                self._sync_paper()
                self.app.redraw(RD_FULL)
            title = "Delete page %d?" % (self.page_idx + 1) if len(self.nb["pages"]) > 1 else "Reset this page?"
            note = "This page and its ink will be removed."
            kit.Confirm.ask(self.app, ev, title, note, confirmed)

        def open_nbs():
            self.app.push(NotebooksScreen, self.store, self._on_nb_selected)

        self.app.backdrop()
        self.app.push(MenuSheet, self.page.get("template", "dot"), len(self.nb["pages"]), self.auto_duck, {
            "template": set_tpl,
            "auto_duck": set_auto_duck,
            "refresh": lambda: self.app.redraw(RD_FULL),
            "export": self._export_page_png,
            "notebooks": open_nbs,
            "clear": do_clear,
            "delete_page": do_del_page,
        })

    def _on_nb_selected(self, nb_id: str):
        self._open_nb(nb_id)
        self._sync_paper()
        self.app.redraw(RD_FULL)

    # ---- Events ----

    def event(self, e):
        if e.type == "pen_down":
            self._settle_gen += 1
            self._erase_snap = None
            if self.auto_duck and not self.ducked and not self.app.standby and self.tool != "lasso":
                self.ducked = True
                self._sync_paper()
                self.app.redraw(RD_FAST)
            return

        if e.type == "pen_erase":
            epts = e.data.get("pts") or []
            erad = float(e.data.get("size") or 14.0) * 0.5
            self._erase_by_pts(epts, erad)
            return

        if e.type == "pen_lasso":
            poly = e.data.get("pts") or []
            lb = e.data.get("bbox")
            self.sel_idxs = [i for i, st in enumerate(self.page["strokes"]) if _stroke_in_lasso(st, poly, lb)]
            self._sync_paper()
            self.app.redraw(RD_FAST)
            return

        if e.type == "pen_stroke":
            tool = e.data.get("tool") or self._active_tool_key()
            pts = e.data.get("pts") or []
            bbox = e.data.get("bbox")
            wet_box = e.data.get("wet_box") or bbox
            if tool == "erase_stroke":
                flat_xy = []
                for i in range(0, len(pts) - 2, 3):
                    flat_xy.append(pts[i])
                    flat_xy.append(pts[i + 1])
                self._erase_by_pts(flat_xy, float(e.data.get("size") or 14.0) * 0.5)
                if self._erase_snap is not None:
                    self.undo_stack.append(self._erase_snap)
                    if len(self.undo_stack) > 50:
                        self.undo_stack.pop(0)
                    self.redo_stack.clear()
                    self._erase_snap = None
                return
            if len(pts) < 3:
                return
            col = list(e.data.get("color") or [0, 0, 0])
            mode = 1 if tool == "highlighter" else (2 if tool == "pencil" else 0)
            if tool == "erase_area":
                col = [255, 255, 255]
                mode = 0
            first = not self._has_next()
            self._push_undo()
            self.sel_idxs = []
            self.page["strokes"].append({
                "t": tool,
                "c": col,
                "m": mode,
                "p": pts,
                "b": bbox if (isinstance(bbox, list) and len(bbox) == 4) else None,
            })
            self._save_page()
            # Settle the exact cumulative wet-ink union rect so every touched tile resolves in crisp GLR16 / GLRC16!
            self._schedule_settle(wet_box, needs_redraw=(tool == "erase_area"))
            if first and self.app.standby:
                self.app.redraw(RD_QUIET)
                self.app.update(slate.DW / 2.0, slate.DH - 86.0, slate.DW / 2.0, 86.0, wf="GL16", flash=False)
            return

        if e.type == "key":
            if e.key in ("sb_on", "sb_off"):
                if e.key == "sb_off" and self._back:
                    self._back = None
                    self.store.select_nb(self.nb["id"])
                self._sync_paper()
                self.app.redraw(RD_FAST)
            elif e.key == "pageup" and self.page_idx > 0:
                self._load_page(self.page_idx - 1)
                self._sync_paper()
                self.app.redraw(RD_FULL)
            elif e.key == "pagedown":
                if self.page_idx < len(self.nb["pages"]) - 1:
                    self._load_page(self.page_idx + 1)
                    self._sync_paper()
                    self.app.redraw(RD_FULL)
                elif self.page["strokes"]:
                    idx = self.store.add_page(self.nb, self.page_idx)
                    self._load_page(idx)
                    self._sync_paper()
                    self.app.redraw(RD_FULL)
            return

        if e.type != "tap":
            return

        if e.hot == HOT_BACK:
            self.app.pop()
        elif e.hot == HOT_DUCK:
            self.ducked = not self.ducked
            self._sync_paper()
            self.app.redraw(RD_FAST)
        elif e.hot == HOT_NB_TITLE:
            self.app.push(NotebooksScreen, self.store, self._on_nb_selected)
        elif e.hot == HOT_PREV_PG and self.page_idx > 0:
            self._load_page(self.page_idx - 1)
            self._sync_paper()
            self.app.redraw(RD_FULL)
        elif e.hot == HOT_NEXT_PG and self.page_idx < len(self.nb["pages"]) - 1:
            self._load_page(self.page_idx + 1)
            self._sync_paper()
            self.app.redraw(RD_FULL)
        elif e.hot == HOT_ADD_PG:
            idx = self.store.add_page(self.nb, self.page_idx)
            self._load_page(idx)
            self._sync_paper()
            self.app.redraw(RD_FULL)
        elif e.hot == HOT_MENU:
            self._open_menu()
        elif HOT_TOOL_BASE <= e.hot < HOT_TOOL_BASE + len(RAIL_TOOLS):
            tid, _ = RAIL_TOOLS[e.hot - HOT_TOOL_BASE]
            if tid == "calligraphy":
                if self.tool == self.alt_brush:
                    self.alt_brush = "brush" if self.alt_brush == "calligraphy" else "calligraphy"
                self.tool = self.alt_brush
            elif tid == "erase_stroke" and self.tool == "erase_stroke":
                self.erase_mode = "erase_area" if self.erase_mode == "erase_stroke" else "erase_stroke"
            else:
                self.tool = tid
            if self.tool != "lasso" and self.sel_idxs:
                self.sel_idxs = []
            self._sync_paper()
            self.app.redraw(RD_FAST)
        elif e.hot == HOT_STYLE:
            self._open_style_sheet()
        elif e.hot == HOT_UNDO and self.undo_stack:
            self.redo_stack.append([dict(s) for s in self.page["strokes"]])
            self.page["strokes"] = self.undo_stack.pop()
            self.sel_idxs = []
            self._save_page()
            self._sync_paper()
            self.app.redraw(RD_FAST)
        elif e.hot == HOT_REDO and self.redo_stack:
            self.undo_stack.append([dict(s) for s in self.page["strokes"]])
            self.page["strokes"] = self.redo_stack.pop()
            self.sel_idxs = []
            self._save_page()
            self._sync_paper()
            self.app.redraw(RD_FAST)
        elif e.hot == HOT_LS_LEFT:
            self._move_selected(-28.0, 0.0)
        elif e.hot == HOT_LS_RIGHT:
            self._move_selected(28.0, 0.0)
        elif e.hot == HOT_LS_UP:
            self._move_selected(0.0, -28.0)
        elif e.hot == HOT_LS_DOWN:
            self._move_selected(0.0, 28.0)
        elif e.hot == HOT_LS_COLOR:
            self._recolor_selected()
        elif e.hot == HOT_LS_COPY:
            self._copy_selected()
        elif e.hot == HOT_LS_DEL:
            self._delete_selected()
        elif e.hot == HOT_LS_DONE:
            self.sel_idxs = []
            self._sync_paper()
            self.app.redraw(RD_FAST)


app = App("scratch", ScratchScreen, stylus_ui=True)


def goto_note(a):
    while len(a.stack) > 1:
        a.pop()
    s = a.top()
    if isinstance(s, ScratchScreen):
        s.quick_note()


def goto_note_done(a):
    while len(a.stack) > 1:
        a.pop()
    s = a.top()
    if isinstance(s, ScratchScreen):
        s.note_done()


if __name__ == "__main__":
    app.run()
