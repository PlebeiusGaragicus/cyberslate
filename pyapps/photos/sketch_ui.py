"""
sketch_ui.py — CyberSlate A2 Finger-Drawing Sketch Pad & Spatial Pin Composer.

Lets the user roughly sketch composition lines with their finger at fast A2 refresh
rate (via slate's `moves = True` + `d.layer()`) and drop spatial Label / Starred Asset
pins anywhere on the frame.

Sketches are kept as compact normalized vector JSON (`strokes` + `pins`) and uploaded
to ABVStudio (`POST /studio/sketches`), which renders BOTH:
  - A clean annotated black-on-white diagram with legible label pills (for Qwen 2.1 Edit
    6-step Guided Sketch and FLUX 3 Klein Edit)
  - A crisp or softened white-on-black edge map with all text labels stripped (for
    Qwen 2.1 Turbo / Full ControlNet-Union)
"""
import math

import kit
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, PALE, RD_FAST,
                   RD_FLASH, RD_QUIET, SANS, SEMI, WHITE, Screen)

HOT_RIGHT = 900
TB_H = 54
TB_Y = DH - 98
HINT_Y = DH - 38

SKETCH_MODES_UI = [
    ("guided_edit", "Guided"),
    ("control_turbo_loose", "Ctrl 0.5"),
    ("control_turbo_med", "Ctrl 0.7"),
    ("control_turbo_strict", "Ctrl 0.9"),
    ("klein_edit", "Klein"),
    ("compare_all", "All 5"),
]


def _pill(d, hot, x, y, w, h, label, on=False, enabled=True, pt=9.0):
    r = h / 2
    if on:
        d.round_rect(x, y, w, h, r, BLACK)
        d.text_box(SEMI, pt, x + 4, y, w - 8, h, CENTRE, WHITE, label)
    else:
        d.round_rect(x, y, w, h, r, WHITE)
        d.round_frame(x, y, w, h, r, 2.0 if enabled else 1.5, BLACK if enabled else LIGHT)
        d.text_box(SEMI if enabled else SANS, pt, x + 4, y, w - 8, h, CENTRE, BLACK if enabled else GRAY, label)
    if enabled and hot:
        d.hot(hot, x, y, w, h, r)


class PinActionSheet(Screen):
    """Modal sheet over the sketch canvas to label a spatial pin or link a starred asset."""
    name, ticks = "images-pin-sheet", False

    def __init__(self, app, existing_pin, on_label, on_asset, on_remove=None):
        Screen.__init__(self, app)
        self.existing = existing_pin
        self.on_label = on_label
        self.on_asset = on_asset
        self.on_remove = on_remove

    def _box(self):
        w = 560.0
        h = 376.0 if self.existing else 296.0
        return (DW - w) / 2, (DH - h) / 2, w, h

    def draw(self, d):
        x, y, w, h = self._box()
        d.backdrop()
        d.round_rect(x, y, w, h, 28, WHITE)
        d.round_frame(x, y, w, h, 28, 3.0, BLACK)
        title = ("Pin: " + (self.existing.get("label") or "Region")[:22]) if self.existing else "Drop Spatial Pin"
        d.text_box(BOLD, 13.5, x + 28, y + 22, w - 56, 46, CENTRE, BLACK, title)
        by = y + 84
        d.button(1, x + 28, by, w - 56, 68, "Edit Label (Speak / Type)" if self.existing else "Type / Speak Label", 1)
        by += 82
        d.button(2, x + 28, by, w - 56, 68, "Link Starred Asset…", 0)
        by += 82
        if self.existing and self.on_remove:
            d.button(3, x + 28, by, w - 56, 64, "Remove Pin", 0)
            by += 78
        d.text_box(SEMI, 10, x + 28, y + h - 46, w - 56, 36, CENTRE, DARK, "Tap outside to cancel")

    def event(self, e):
        if e.type != "tap":
            return
        x, y, w, h = self._box()
        if e.hot == HOT_BACK or not (x <= e.x <= x + w and y <= e.y <= y + h):
            self.app.pop()
            return
        if e.hot == 1:
            self.app.pop()
            self.on_label()
        elif e.hot == 2:
            self.app.pop()
            self.on_asset()
        elif e.hot == 3 and self.on_remove:
            self.app.pop()
            self.on_remove()


class SketchScreen(Screen):
    """Fast A2 finger-drawing sketch pad with aspect-locked frame and tap-to-place pins."""
    name, moves = "images-sketch", True

    def __init__(self, app, draft, on_done):
        Screen.__init__(self, app)
        self.dr = draft
        self.on_done = on_done
        self.strokes = [
            {"size": s.get("size", "thin"), "erase": bool(s.get("erase", False)), "pts": [list(p) for p in (s.get("pts") or [])]}
            for s in (draft.sketch_strokes or [])
        ]
        self.pins = [dict(p) for p in (draft.sketch_pins or [])]
        self.history = ["stroke"] * len(self.strokes) + ["pin"] * len(self.pins)
        self.tool = "thin"   # "thin" | "thick" | "erase" | "pin"
        self.erase_mode = "stroke"   # "stroke" (whole-stroke delete) | "pixel" (white brush rub)
        self.drawing = False
        self.erasing_strokes = False
        self.erase_last = None
        self.active_pts = []   # screen coords during live drag

    def _canvas_rect(self):
        avail_x, avail_y = 18.0, HEADER_H + 14.0
        avail_w = DW - 2 * avail_x
        avail_h = TB_Y - 16.0 - avail_y
        aspect = float(self.dr.width or 768) / float(self.dr.height or 1024)
        if avail_w / avail_h > aspect:
            ch = avail_h
            cw = ch * aspect
        else:
            cw = avail_w
            ch = cw / aspect
        cx = (DW - cw) / 2.0
        cy = avail_y + (avail_h - ch) / 2.0
        return cx, cy, cw, ch

    def _in_canvas(self, x, y, pad=0.0):
        cx, cy, cw, ch = self._canvas_rect()
        return (cx - pad) <= x <= (cx + cw + pad) and (cy - pad) <= y <= (cy + ch + pad)

    def _clamp_canvas(self, x, y):
        cx, cy, cw, ch = self._canvas_rect()
        return max(cx + 2.0, min(cx + cw - 2.0, x)), max(cy + 2.0, min(cy + ch - 2.0, y))

    def _to_norm(self, x, y):
        cx, cy, cw, ch = self._canvas_rect()
        return round(max(0.0, min(1.0, (x - cx) / max(1.0, cw))), 4), round(max(0.0, min(1.0, (y - cy) / max(1.0, ch))), 4)

    def _to_screen(self, nx, ny):
        cx, cy, cw, ch = self._canvas_rect()
        return cx + nx * cw, cy + ny * ch

    def _stroke_width_px(self, size, erase):
        if erase:
            return 22.0
        return 13.0 if size == "thick" else 5.0

    def _draw_stroke(self, d, pts, size, erase):
        if not pts:
            return
        col = WHITE if erase else BLACK
        sw = self._stroke_width_px(size, erase)
        if len(pts) == 1:
            d.disc(pts[0][0], pts[0][1], sw / 2.0, col)
            return
        for i in range(len(pts) - 1):
            d.line(pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1], sw, col)

    def _draw_active(self, d):
        if not self.active_pts:
            # Always emit one tiny layer op so pyapp.c marks the frame layered and snapshots `scene`,
            # enabling live A2 finger strokes during drag before the finger lifts.
            cx, cy, _, _ = self._canvas_rect()
            d.disc(cx + 3.0, cy + 3.0, 0.5, WHITE)
            return
        self._draw_stroke(d, self.active_pts, "thick" if self.tool == "thick" else "thin", self.tool == "erase")

    def _draw_pins(self, d, cx, cy, cw, ch):
        for p in self.pins:
            px, py = self._to_screen(p.get("x", 0.5), p.get("y", 0.5))
            d.disc(px, py, 9.0, WHITE)
            d.disc(px, py, 6.5, BLACK)
            lab = (p.get("label") or "").strip()
            if not lab:
                continue
            prefix = "★ " if p.get("take_id") else ""
            shown = self.app.fit_text(prefix + lab, SEMI, 8.8, 220)
            tw = self.app.text_w(SEMI, 8.8, shown) + 20.0
            th = 32.0
            bx = px + 12.0
            if bx + tw > cx + cw - 6.0:
                bx = max(cx + 6.0, px - 12.0 - tw)
            by = max(cy + 6.0, min(cy + ch - th - 6.0, py - th / 2.0))
            d.round_rect(bx, by, tw, th, th / 2.0, WHITE)
            d.round_frame(bx, by, tw, th, th / 2.0, 2.0, BLACK)
            d.text_box(SEMI, 8.8, bx + 8.0, by, tw - 16.0, th, CENTRE, BLACK, shown)

    def draw(self, d):
        cx, cy, cw, ch = self._canvas_rect()
        d.clear(PALE)
        aspect_lbl = "%d:%d" % (self.dr.width, self.dr.height)
        for lbl, aw, ah in (("3:4", 768, 1024), ("1:1", 1024, 1024), ("4:3", 1024, 768), ("16:9", 1344, 768), ("Tall", 768, 1056)):
            if abs(self.dr.width - aw) <= 64 and abs(self.dr.height - ah) <= 64:
                aspect_lbl = lbl
                break
        d.header("Sketch · " + aspect_lbl, "Done", HOT_RIGHT)

        # Aspect-locked white drawing sheet
        d.fill_rect(cx, cy, cw, ch, WHITE)
        # Subtle rule-of-thirds composition guides
        for k in (1, 2):
            gx = cx + cw * k / 3.0
            gy = cy + ch * k / 3.0
            d.dashed_line(gx, cy + 4, gx, cy + ch - 4, 1.0, 8.0, LIGHT)
            d.dashed_line(cx + 4, gy, cx + cw - 4, gy, 1.0, 8.0, LIGHT)

        # Committed strokes
        for st in self.strokes:
            pts = [self._to_screen(p[0], p[1]) for p in (st.get("pts") or []) if len(p) >= 2]
            self._draw_stroke(d, pts, st.get("size", "thin"), bool(st.get("erase", False)))

        # Crisp border around canvas
        d.round_frame(cx, cy, cw, ch, 2.0, 2.5, BLACK)

        # Spatial pins on top
        self._draw_pins(d, cx, cy, cw, ch)

        # Bottom toolbar: Thin | Thick | Eraser | Pin | Undo | Clear
        d.fill_rect(0, TB_Y - 10, DW, DH - (TB_Y - 10), WHITE)
        d.hline(0, DW, TB_Y - 10, 1.5, LIGHT)
        er_lab = ("Erase Line" if self.erase_mode == "stroke" else "Erase Rub") if self.tool == "erase" else "Eraser"
        tools = [
            (10, "Thin", self.tool == "thin", True),
            (11, "Thick", self.tool == "thick", True),
            (12, er_lab, self.tool == "erase", True),
            (13, "Pin (%d)" % len(self.pins) if self.pins else "Pin", self.tool == "pin", True),
            (14, "Undo", False, bool(self.strokes or self.pins or self.history)),
            (15, "Clear", False, bool(self.strokes or self.pins)),
        ]
        pad = 14.0
        gap = 8.0
        bw = (DW - 2 * pad - gap * (len(tools) - 1)) / len(tools)
        for i, (hid, lab, on, en) in enumerate(tools):
            _pill(d, hid, pad + i * (bw + gap), TB_Y, bw, TB_H, lab, on=on, enabled=en, pt=8.5)

        if self.tool == "pin":
            hint = "Tap canvas to drop a label or asset pin · tap pin to edit"
        elif self.tool == "erase":
            hint = (
                "Tap or drag across strokes to delete whole lines · tap Erase Line for rub"
                if self.erase_mode == "stroke"
                else "Drag to rub out ink · tap Erase Rub for whole-stroke delete"
            )
        else:
            hint = "Draw rough shapes · switch to Pin to label regions"
        d.text_box(SANS, 8.3, 14, HINT_Y, DW - 28, 30, CENTRE, DARK, hint)

    def _find_pin_near(self, x, y):
        best_i, best_d = -1, 40.0
        for i, p in enumerate(self.pins):
            px, py = self._to_screen(p.get("x", 0.5), p.get("y", 0.5))
            dist = math.hypot(px - x, py - y)
            if dist < best_d:
                best_i, best_d = i, dist
        return best_i

    def _prompt_label_for_pin(self, nx, ny, edit_idx=-1):
        from studio_ui import PromptEditScreen
        cur = self.pins[edit_idx]["label"] if edit_idx >= 0 else ""

        def saved(txt):
            txt = (txt or "").strip()[:48]
            if not txt:
                return
            if edit_idx >= 0:
                self.pins[edit_idx]["label"] = txt
            else:
                self.pins.append({"x": nx, "y": ny, "label": txt, "take_id": ""})
                self.history.append("pin")
            self.app.redraw(RD_FLASH)

        self.app.push(PromptEditScreen, "Pin Label", cur, saved,
                      "Short label for this region (e.g. lighthouse, traveler, moon).", True)

    def _pick_asset_for_pin(self, nx, ny, edit_idx=-1):
        from studio_ui import AssetPickerScreen
        existing_ids = {r["take_id"] for r in self.dr.refs}

        def picked(refs):
            if not refs:
                return
            # Prefer a newly added asset, otherwise the last selected one.
            chosen = next((r for r in refs if r["take_id"] not in existing_ids), refs[-1])
            # Keep draft.refs synced so the chosen asset is automatically attached to the scene.
            self.dr.refs = list(refs)
            lbl = (chosen.get("title") or "Asset")[:48]
            if edit_idx >= 0:
                self.pins[edit_idx]["label"] = lbl
                self.pins[edit_idx]["take_id"] = chosen["take_id"]
            else:
                self.pins.append({"x": nx, "y": ny, "label": lbl, "take_id": chosen["take_id"]})
                self.history.append("pin")
            self.app.redraw(RD_FLASH)

        self.app.push(AssetPickerScreen, self.dr.refs, picked)

    def _open_pin_sheet(self, x, y):
        idx = self._find_pin_near(x, y)
        nx, ny = self._to_norm(x, y)
        self.app.backdrop()
        if idx >= 0:
            pin = self.pins[idx]

            def rm():
                if 0 <= idx < len(self.pins):
                    self.pins.pop(idx)
                self.app.redraw(RD_FLASH)

            self.app.push(
                PinActionSheet,
                pin,
                lambda: self._prompt_label_for_pin(pin["x"], pin["y"], idx),
                lambda: self._pick_asset_for_pin(pin["x"], pin["y"], idx),
                rm,
            )
        else:
            self.app.push(
                PinActionSheet,
                None,
                lambda: self._prompt_label_for_pin(nx, ny, -1),
                lambda: self._pick_asset_for_pin(nx, ny, -1),
                None,
            )

    def _undo(self):
        while self.history:
            item = self.history.pop()
            if isinstance(item, tuple) and item[0] == "erase_stroke":
                _, idx, st = item
                self.strokes.insert(min(idx, len(self.strokes)), st)
                self.app.redraw(RD_FLASH)
                return
            if item == "stroke" and self.strokes:
                self.strokes.pop()
                self.app.redraw(RD_FLASH)
                return
            if item == "pin" and self.pins:
                self.pins.pop()
                self.app.redraw(RD_FLASH)
                return
        if self.strokes:
            self.strokes.pop()
            self.app.redraw(RD_FLASH)
        elif self.pins:
            self.pins.pop()
            self.app.redraw(RD_FLASH)

    @staticmethod
    def _pt_seg_dist(px, py, ax, ay, bx, by):
        dx, dy = bx - ax, by - ay
        l2 = dx * dx + dy * dy
        if l2 <= 1e-6:
            return math.hypot(px - ax, py - ay)
        t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / l2))
        return math.hypot(px - (ax + t * dx), py - (ay + t * dy))

    @staticmethod
    def _segs_intersect(a, b, c, d):
        def ccw(p, q, r):
            return (r[1] - p[1]) * (q[0] - p[0]) > (q[1] - p[1]) * (r[0] - p[0])
        return ccw(a, c, d) != ccw(b, c, d) and ccw(a, b, c) != ccw(a, b, d)

    def _erase_strokes_along(self, p0, p1):
        """Delete any non-erase strokes touched or crossed by segment p0->p1, refreshing cleanly."""
        hit_indices = []
        for idx, st in enumerate(self.strokes):
            if st.get("erase"):
                continue
            pts = [self._to_screen(p[0], p[1]) for p in (st.get("pts") or []) if len(p) >= 2]
            if not pts:
                continue
            r_hit = max(20.0, self._stroke_width_px(st.get("size", "thin"), False) / 2.0 + 16.0)
            hit = False
            if len(pts) == 1:
                hit = self._pt_seg_dist(pts[0][0], pts[0][1], p0[0], p0[1], p1[0], p1[1]) <= r_hit
            else:
                for i in range(len(pts) - 1):
                    a, b = pts[i], pts[i + 1]
                    if (
                        self._segs_intersect(p0, p1, a, b)
                        or self._pt_seg_dist(p1[0], p1[1], a[0], a[1], b[0], b[1]) <= r_hit
                        or self._pt_seg_dist(p0[0], p0[1], a[0], a[1], b[0], b[1]) <= r_hit
                        or self._pt_seg_dist(a[0], a[1], p0[0], p0[1], p1[0], p1[1]) <= r_hit
                    ):
                        hit = True
                        break
            if hit:
                hit_indices.append((idx, pts))
        if not hit_indices:
            return False
        cx, cy, cw, ch = self._canvas_rect()
        all_xs, all_ys = [], []
        for idx, pts in reversed(hit_indices):
            removed = self.strokes.pop(idx)
            self.history.append(("erase_stroke", idx, removed))
            for qx, qy in pts:
                all_xs.append(qx)
                all_ys.append(qy)
        pad = 20.0
        ux0 = max(cx - 2.0, min(all_xs) - pad)
        uy0 = max(cy - 2.0, min(all_ys) - pad)
        ux1 = min(cx + cw + 2.0, max(all_xs) + pad)
        uy1 = min(cy + ch + 2.0, max(all_ys) + pad)
        self.app.redraw(RD_QUIET)
        self.app.update(ux0, uy0, max(8.0, ux1 - ux0), max(8.0, uy1 - uy0), "GC16", False)
        if not self.strokes and not self.pins:
            self.app.update(0, TB_Y - 8, DW, TB_H + 16, "DU", False)
        return True

    def _clear_all(self):
        self.strokes = []
        self.pins = []
        self.history = []
        self.app.redraw(RD_FLASH)

    def _commit_done(self):
        self.dr.sketch_strokes = self.strokes
        self.dr.sketch_pins = self.pins
        self.dr.sketch_id = ""
        self.dr.sketch_dirty = bool(self.strokes or self.pins)
        self.dr.invalidate_compile()
        self.app.pop()
        if self.on_done:
            self.on_done()

    def event(self, e):
        if e.type == "layer":
            return
        if e.type == "down":
            if self.tool == "erase" and self.erase_mode == "stroke" and self._in_canvas(e.x, e.y):
                pt = self._clamp_canvas(e.x, e.y)
                self.erasing_strokes = True
                self.erase_last = pt
                self._erase_strokes_along(pt, pt)
                return
            if self.tool in ("thin", "thick", "erase") and self._in_canvas(e.x, e.y):
                pt = self._clamp_canvas(e.x, e.y)
                self.drawing = True
                self.active_pts = [pt]
                sw = self._stroke_width_px("thick" if self.tool == "thick" else "thin", self.tool == "erase")
                col = WHITE if self.tool == "erase" else BLACK
                self.app.ink([pt], sw, col, self._canvas_rect())
            return
        if e.type == "move":
            if self.erasing_strokes:
                pt = self._clamp_canvas(e.x, e.y)
                prev = self.erase_last or pt
                if math.hypot(pt[0] - prev[0], pt[1] - prev[1]) >= 4.0:
                    self._erase_strokes_along(prev, pt)
                    self.erase_last = pt
                return
            if not self.drawing:
                return
            pt = self._clamp_canvas(e.x, e.y)
            last = self.active_pts[-1]
            if math.hypot(pt[0] - last[0], pt[1] - last[1]) >= 3.5:
                self.active_pts.append(pt)
                sw = self._stroke_width_px("thick" if self.tool == "thick" else "thin", self.tool == "erase")
                col = WHITE if self.tool == "erase" else BLACK
                self.app.ink([last, pt], sw, col, self._canvas_rect())
            return
        if e.type == "up":
            if self.erasing_strokes:
                self.erasing_strokes = False
                self.erase_last = None
                return
            if not self.drawing:
                return
            self.drawing = False
            pts = self.active_pts
            self.active_pts = []
            if pts:
                norm_pts = [list(self._to_norm(p[0], p[1])) for p in pts]
                was_erase = self.tool == "erase"
                self.strokes.append({
                    "size": "thick" if self.tool == "thick" else "thin",
                    "erase": was_erase,
                    "pts": norm_pts,
                })
                self.history.append("stroke")
                self.app.redraw(RD_QUIET)
                if was_erase:
                    cx, cy, cw, ch = self._canvas_rect()
                    xs = [p[0] for p in pts]
                    ys = [p[1] for p in pts]
                    pad = 24.0
                    ux0 = max(cx - 2.0, min(xs) - pad)
                    uy0 = max(cy - 2.0, min(ys) - pad)
                    ux1 = min(cx + cw + 2.0, max(xs) + pad)
                    uy1 = min(cy + ch + 2.0, max(ys) + pad)
                    self.app.update(ux0, uy0, max(8.0, ux1 - ux0), max(8.0, uy1 - uy0), "GC16", False)
                if len(self.strokes) == 1 and not self.pins:
                    self.app.update(0, TB_Y - 8, DW, TB_H + 16, "DU", False)
            return
        if e.type == "tap":
            if e.hot == HOT_BACK:
                self.app.pop()
                return
            if e.hot == HOT_RIGHT:
                self._commit_done()
                return
            if e.hot == 10:
                self.tool = "thin"; self.app.redraw(RD_FAST); return
            if e.hot == 11:
                self.tool = "thick"; self.app.redraw(RD_FAST); return
            if e.hot == 12:
                if self.tool == "erase":
                    self.erase_mode = "pixel" if self.erase_mode == "stroke" else "stroke"
                else:
                    self.tool = "erase"
                self.app.redraw(RD_FAST); return
            if e.hot == 13:
                self.tool = "pin"; self.app.redraw(RD_FAST); return
            if e.hot == 14:
                self._undo(); return
            if e.hot == 15 and (self.strokes or self.pins):
                kit.Confirm.ask(self.app, e, "Clear sketch?", "All strokes and pins will be removed.", self._clear_all, yes="Clear")
                return
            if self.tool == "pin" and self._in_canvas(e.x, e.y):
                self._open_pin_sheet(e.x, e.y)
