"""
sketch_ui.py — CyberSlate A2 Finger-Drawing Sketch Pad, Live Voice Narration & Spatial Pin Composer.

Lets the user roughly sketch composition lines with their finger at fast A2 refresh rate
(via slate's `moves = True` + `app.ink()`) and either:
  - Tap the top-bar microphone (`Talk`) to narrate continuously while drawing outlines,
    tapping to point at areas, or circling regions (Point tool) — correlating word-timestamped
    speech with timestamped finger gestures via `sketch_narrate.py` + `app.llm_turn` into
    crisp spatial Pins and a cohesive composition prompt; or
  - Switch to `Pin` to manually drop Label / Starred Asset pins anywhere on the frame.

Every stroke, erase, pin, undo, clear, and narration auto-saves directly into `CreateDraft`,
so tapping `‹` Back returns immediately to `CreateScreen` with everything preserved.
"""
import math
import os
import time

import kit
import sketch_narrate as narrate
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, PALE, RD_FAST,
                   RD_FLASH, RD_QUIET, SANS, SEMI, WHITE, Screen, wav_info)

HOT_MIC = 901
HOT_HINT = 16
TB_H = 54
TB_Y = DH - 98
HINT_Y = DH - 38

# Header right-hand Talk / Stop pill (placed in the old Done slot, right beside the status slot)
MIC_X = 442.0
MIC_Y = 16.0
MIC_W = 124.0
MIC_H = 56.0
# Compact live voice dot-waveform glyph in header while recording (15 cols x 2 rows = 180 x 60 du)
VG_X = 244.0
VG_Y = 14.0
VG_ROWS = 2
VG_COLS = 15

SKETCH_MODES_UI = [
    ("guided_edit", "Guided"),
    ("control_turbo_loose", "Ctrl 0.5"),
    ("control_turbo_med", "Ctrl 0.7"),
    ("control_turbo_strict", "Ctrl 0.9"),
    ("klein_edit", "Klein"),
    ("compare_all", "All 5"),
]


def _pill(d, hot, x, y, w, h, label, on=False, enabled=True, pt=9.0):
    r = h / 2.0
    if on:
        d.round_rect(x, y, w, h, r, BLACK)
        d.text_box(SEMI, pt, x + 4, y, w - 8, h, CENTRE, WHITE, label)
    else:
        d.round_rect(x, y, w, h, r, WHITE)
        d.round_frame(x, y, w, h, r, 2.0 if enabled else 1.5, BLACK if enabled else LIGHT)
        d.text_box(SEMI if enabled else SANS, pt, x + 4, y, w - 8, h, CENTRE, BLACK if enabled else GRAY, label)
    if enabled and hot:
        d.hot(hot, x, y, w, h, r)


def _mic_glyph(d, cx, cy, s, g):
    """Crisp vector microphone glyph matching Journal's visual language."""
    d.round_rect(cx - s * 0.14, cy - s * 0.38, s * 0.28, s * 0.50, s * 0.14, g)
    d.arc(cx, cy - s * 0.02, s * 0.24, s * 0.075, 0, 180, g)
    d.line(cx, cy + s * 0.22, cx, cy + s * 0.36, s * 0.075, g)
    d.line(cx - s * 0.14, cy + s * 0.38, cx + s * 0.14, cy + s * 0.38, s * 0.075, g)


def _ring_poly(cx, cy, r, segs=12):
    """Closed polyline approximating a circle for fast A2 `app.ink()` feedback."""
    return [(cx + r * math.cos(2.0 * math.pi * i / segs), cy + r * math.sin(2.0 * math.pi * i / segs)) for i in range(segs + 1)]


def _path_len(pts):
    total = 0.0
    for i in range(len(pts) - 1):
        total += math.hypot(pts[i + 1][0] - pts[i][0], pts[i + 1][1] - pts[i][1])
    return total


class NarrateProgressCard(Screen):
    """Blurred status card shown over SketchScreen while transcribing & matching narration."""
    name, ticks = "images-narrate-busy", False

    def __init__(self, app, step, on_cancel):
        Screen.__init__(self, app)
        self.step = step
        self.detail = "Your sketch strokes are already saved."
        self.on_cancel = on_cancel

    def set_step(self, step, detail=None):
        self.step = step
        if detail is not None:
            self.detail = detail
        if self.app.top() is self:
            self.app.redraw(RD_FAST)

    def _box(self):
        w, h = 580.0, 316.0
        return (DW - w) / 2.0, (DH - h) / 2.0, w, h

    def draw(self, d):
        x, y, w, h = self._box()
        d.backdrop()
        d.round_rect(x, y, w, h, 28, WHITE)
        d.round_frame(x, y, w, h, 28, 3.0, BLACK)
        d.text_box(BOLD, 14.0, x + 28, y + 32, w - 56, 48, CENTRE, BLACK, self.step)
        d.text_wrap(SANS, 10.5, x + 34, y + 100, w - 68, 3, 0, CENTRE, DARK, self.detail)
        _pill(d, 1, x + w / 2.0 - 110.0, y + h - 92.0, 220.0, 58.0, "Cancel", on=False, enabled=True, pt=11.0)

    def event(self, e):
        if e.type != "tap":
            return
        if e.hot in (1, HOT_BACK):
            if self.on_cancel:
                self.on_cancel()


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
        return (DW - w) / 2.0, (DH - h) / 2.0, w, h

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
    """Fast A2 finger-drawing sketch pad with auto-save, live voice narration, and spatial pins."""
    name, moves = "images-sketch", True

    def __init__(self, app, draft, on_done):
        Screen.__init__(self, app)
        self.dr = draft
        self.on_done = on_done
        self._sid_seq = 0
        self.strokes = []
        for s in (draft.sketch_strokes or []):
            self._sid_seq += 1
            self.strokes.append({
                "sid": "s%d" % self._sid_seq,
                "size": s.get("size", "thin"),
                "erase": bool(s.get("erase", False)),
                "pts": [list(p) for p in (s.get("pts") or [])],
            })
        self.pins = [dict(p) for p in (draft.sketch_pins or [])]
        self.history = ["stroke"] * len(self.strokes) + ["pin"] * len(self.pins)
        self.tool = "thin"           # "thin" | "thick" | "erase" | "pin"
        self.erase_mode = "stroke"   # "stroke" (whole-stroke delete) | "pixel" (white brush rub)
        self.drawing = False
        self.pointing = False
        self.erasing_strokes = False
        self.erase_last = None
        self.active_pts = []         # screen coords during live drag
        self._stroke_t0 = 0.0

        # Live voice narration state
        self.rec_state = "off"       # "off" | "connecting" | "recording" | "transcribing" | "deciphering"
        self._rec_path = ""
        self._rec_t0 = 0.0
        self._rec_t_stop = 0.0
        self._gestures = []          # timestamped gestures captured during active recording
        self._temp_markers = []      # visual-only point rings & region outlines while recording
        self._gid_seq = 0
        self._pre_rec_strokes = []   # strokes that already existed when Talk was tapped
        self._pre_rec_pins = []
        self._nar_gen = 0            # incremented on cancel/new run to ignore stale callbacks
        self._job = 0                # in-flight transcribe or llm_turn job id
        self._progress_card = None
        self._pop_after_narrate = False
        self.err = ""

    def _is_recording(self):
        return self.rec_state in ("connecting", "recording")

    def _is_busy(self):
        return self.rec_state in ("transcribing", "deciphering")

    def leave(self):
        self._nar_gen += 1
        if self._job:
            self.app.cancel(self._job)
            self._job = 0
        if self.app.recording():
            self.app.record_stop()
        self.rec_state = "off"
        self._temp_markers = []
        self._progress_card = None

    def _sync_draft(self, intent=None, title=None):
        """Auto-save current sketch strokes, pins, and optional narrated prompt into CreateDraft."""
        self.dr.sketch_strokes = [
            {
                "size": s.get("size", "thin"),
                "erase": bool(s.get("erase", False)),
                "pts": [list(p) for p in (s.get("pts") or [])],
            }
            for s in self.strokes
        ]
        self.dr.sketch_pins = [dict(p) for p in self.pins]
        self.dr.sketch_id = ""
        self.dr.sketch_dirty = bool(self.strokes or self.pins)
        if intent is not None:
            self.dr.intent = intent
        if title is not None and not (self.dr.title or "").strip():
            self.dr.title = title
        self.dr.invalidate_compile()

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

    def _draw_temp_markers(self, d):
        """Draw lightweight temporary point rings & highlight regions during active narration."""
        for m in self._temp_markers:
            if m.get("kind") == "point":
                px, py = self._to_screen(m["x"], m["y"])
                d.ring(px, py, 11.0, 2.0, BLACK)
                d.disc(px, py, 3.0, BLACK)
            elif m.get("kind") == "region":
                pts = [self._to_screen(p[0], p[1]) for p in (m.get("pts") or []) if len(p) >= 2]
                for i in range(len(pts) - 1):
                    d.dashed_line(pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1], 2.0, 8.0, DARK)

    def _draw_pins(self, d, cx, cy, cw, ch):
        pts_screen = [self._to_screen(p.get("x", 0.5), p.get("y", 0.5)) for p in self.pins]
        # Reserve every pin's dot area so pills don't cover neighboring dots either.
        placed = [(px - 10.0, py - 10.0, px + 10.0, py + 10.0) for px, py in pts_screen]

        def _hits(a, b, pad=4.0):
            return not (a[2] + pad <= b[0] or b[2] + pad <= a[0] or a[3] + pad <= b[1] or b[3] + pad <= a[1])

        def _deoverlap(bx, by, tw, th):
            cand = (bx, by, bx + tw, by + th)
            if not any(_hits(cand, r) for r in placed):
                return by
            step = th + 5.0
            for k in range(1, 10):
                for sign in (-1.0, 1.0):
                    ny = max(cy + 6.0, min(cy + ch - th - 6.0, by + sign * k * step))
                    nc = (bx, ny, bx + tw, ny + th)
                    if not any(_hits(nc, r) for r in placed):
                        return ny
            return by

        for (px, py), p in zip(pts_screen, self.pins):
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
            ideal_by = max(cy + 6.0, min(cy + ch - th - 6.0, py - th / 2.0))
            by = _deoverlap(bx, ideal_by, tw, th)
            if abs((by + th / 2.0) - py) > th * 0.55:
                lx = bx if bx > px else (bx + tw)
                d.line(px, py, lx, by + th / 2.0, 1.5, DARK)
            d.round_rect(bx, by, tw, th, th / 2.0, WHITE)
            d.round_frame(bx, by, tw, th, th / 2.0, 2.0, BLACK)
            d.text_box(SEMI, 8.8, bx + 8.0, by, tw - 16.0, th, CENTRE, BLACK, shown)
            placed.append((bx, by, bx + tw, by + th))

    def _draw_header(self, d):
        aspect_lbl = "%d:%d" % (self.dr.width, self.dr.height)
        for lbl, aw, ah in (("3:4", 768, 1024), ("1:1", 1024, 1024), ("4:3", 1024, 768), ("16:9", 1344, 768), ("Tall", 768, 1056)):
            if abs(self.dr.width - aw) <= 64 and abs(self.dr.height - ah) <= 64:
                aspect_lbl = lbl
                break
        # Standard ‹ Back + system status slot on right, clean white middle for title + vglyph + Talk/Stop
        d.header("")
        cy = MIC_Y + MIC_H / 2.0
        r = MIC_H / 2.0
        if self.rec_state == "recording":
            d.text_box(SEMI, 15, 76, 0, 162, HEADER_H, LEFT, BLACK, "Sketch")
            d.vglyph(VG_X, VG_Y, rows=VG_ROWS, cols=VG_COLS)
            d.round_rect(MIC_X, MIC_Y, MIC_W, MIC_H, r, BLACK)
            d.fill_rect(MIC_X + 24.0, cy - 7.0, 14.0, 14.0, WHITE)
            d.text_box(SEMI, 10.0, MIC_X + 42.0, MIC_Y, MIC_W - 50.0, MIC_H, CENTRE, WHITE, "Stop")
            d.hot(HOT_MIC, MIC_X, MIC_Y, MIC_W, MIC_H, r)
        elif self.rec_state == "connecting":
            d.text_box(SEMI, 15, 76, 0, 356, HEADER_H, LEFT, BLACK, "Sketch · " + aspect_lbl)
            d.round_rect(MIC_X, MIC_Y, MIC_W, MIC_H, r, WHITE)
            d.round_frame(MIC_X, MIC_Y, MIC_W, MIC_H, r, 2.0, DARK)
            d.text_box(SEMI, 9.8, MIC_X + 8.0, MIC_Y, MIC_W - 16.0, MIC_H, CENTRE, DARK, "Wait…")
            d.hot(HOT_MIC, MIC_X, MIC_Y, MIC_W, MIC_H, r)
        elif self._is_busy():
            d.text_box(SEMI, 15, 76, 0, 356, HEADER_H, LEFT, BLACK, "Sketch · " + aspect_lbl)
            d.round_rect(MIC_X, MIC_Y, MIC_W, MIC_H, r, WHITE)
            d.round_frame(MIC_X, MIC_Y, MIC_W, MIC_H, r, 2.0, LIGHT)
            d.text_box(SANS, 9.8, MIC_X + 8.0, MIC_Y, MIC_W - 16.0, MIC_H, CENTRE, GRAY, "Busy…")
        else:
            d.text_box(SEMI, 15, 76, 0, 356, HEADER_H, LEFT, BLACK, "Sketch · " + aspect_lbl)
            d.round_rect(MIC_X, MIC_Y, MIC_W, MIC_H, r, WHITE)
            d.round_frame(MIC_X, MIC_Y, MIC_W, MIC_H, r, 2.5, BLACK)
            _mic_glyph(d, MIC_X + 32.0, cy, 30.0, BLACK)
            d.text_box(SEMI, 10.0, MIC_X + 48.0, MIC_Y, MIC_W - 58.0, MIC_H, CENTRE, BLACK, "Talk")
            d.hot(HOT_MIC, MIC_X, MIC_Y, MIC_W, MIC_H, r)

    def draw(self, d):
        cx, cy, cw, ch = self._canvas_rect()
        d.clear(PALE)
        self._draw_header(d)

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

        # Temporary point / region highlight markers while recording
        if self._temp_markers:
            self._draw_temp_markers(d)

        # Crisp border around canvas
        d.round_frame(cx, cy, cw, ch, 2.0, 2.5, BLACK)

        # Spatial pins on top
        self._draw_pins(d, cx, cy, cw, ch)

        # Bottom toolbar: Thin | Thick | Eraser | Pin/Point | Undo | Clear
        d.fill_rect(0, TB_Y - 10, DW, DH - (TB_Y - 10), WHITE)
        d.hline(0, DW, TB_Y - 10, 1.5, LIGHT)
        er_lab = ("Erase Line" if self.erase_mode == "stroke" else "Erase Rub") if self.tool == "erase" else "Eraser"
        pin_lab = "Point" if self._is_recording() else ("Pin (%d)" % len(self.pins) if self.pins else "Pin")
        has_any = bool(self.strokes or self.pins or self._temp_markers)
        tools = [
            (10, "Thin", self.tool == "thin", True),
            (11, "Thick", self.tool == "thick", True),
            (12, er_lab, self.tool == "erase", True),
            (13, pin_lab, self.tool == "pin", True),
            (14, "Undo", False, bool(self.strokes or self.pins or self._temp_markers or self.history)),
            (15, "Clear", False, has_any),
        ]
        pad = 14.0
        gap = 8.0
        bw = (DW - 2 * pad - gap * (len(tools) - 1)) / len(tools)
        for i, (hid, lab, on, en) in enumerate(tools):
            _pill(d, hid, pad + i * (bw + gap), TB_Y, bw, TB_H, lab, on=on, enabled=en, pt=8.5)

        hint_hot = False
        if self.err:
            hint = self.err
        elif self.rec_state == "connecting":
            hint = "Connecting headset mic · wait for beep, then draw & talk"
        elif self.rec_state == "recording":
            if self.tool == "pin":
                hint = "Tap to point or circle areas · mention lighting & camera · tap Stop"
            else:
                hint = "Describe subjects, framing & lighting · tap to point · Point circles"
        elif (self.dr.intent or "").strip() and self.tool not in ("pin", "erase"):
            snippet = self.app.fit_text("Prompt: " + self.dr.intent.strip().replace("\n", " "), SANS, 8.3, DW - 120)
            hint = snippet + " · edit"
            hint_hot = True
        elif self.tool == "pin":
            hint = "Tap canvas to drop a label or asset pin · tap pin to edit"
        elif self.tool == "erase":
            hint = (
                "Tap or drag across strokes to delete whole lines · tap Erase Line for rub"
                if self.erase_mode == "stroke"
                else "Drag to rub out ink · tap Erase Rub for whole-stroke delete"
            )
        else:
            hint = "Draw shapes or tap Talk to narrate · ‹ saves automatically"
        d.text_box(SANS, 8.3, 14, HINT_Y, DW - 28, 30, CENTRE, BLACK if self.err else DARK, hint)
        if hint_hot:
            d.hot_plain(HOT_HINT, 14, HINT_Y - 4, DW - 28, 38)

    # ---- Voice Narration Recording & Deciphering ------------------------------------------------

    def _log_gesture(self, kind, norm_pts, t0_mono, t1_mono, stroke_id="", size=""):
        self._gid_seq += 1
        gid = "g%d" % self._gid_seq
        geo = narrate.classify_geometry(kind, norm_pts)
        rec = {
            "id": gid,
            "kind": kind,
            "stroke_id": stroke_id,
            "size": size,
            "pts": [list(p) for p in norm_pts],
            "t0_mono": float(t0_mono),
            "t1_mono": float(t1_mono),
            "active": True,
        }
        rec.update(geo)
        self._gestures.append(rec)
        return gid

    def _mark_stroke_undone(self, sid):
        if not sid:
            return
        now = time.monotonic()
        for g in reversed(self._gestures):
            if g.get("stroke_id") == sid and g.get("active", True):
                g["active"] = False
                g["undone_mono"] = now
                break

    def _mark_gesture_undone(self, gid):
        if not gid:
            return
        now = time.monotonic()
        for g in reversed(self._gestures):
            if g.get("id") == gid and g.get("active", True):
                g["active"] = False
                g["undone_mono"] = now
                break

    def _toggle_narration(self):
        if self._is_busy():
            return
        if self.rec_state == "recording":
            self._pop_after_narrate = False
            self.app.record_stop()
            return
        if self.rec_state == "connecting":
            self._nar_gen += 1
            self.rec_state = "off"
            self._temp_markers = []
            self._gestures = []
            if self.app.recording():
                self.app.record_stop()
            self.app.redraw(RD_FAST)
            return
        self._start_narration()

    def _start_narration(self):
        a = self.app
        self.err = ""
        self._pop_after_narrate = False
        self._nar_gen += 1
        gen = self._nar_gen
        self._gestures = []
        self._temp_markers = []
        self._pre_rec_strokes = [dict(s) for s in self.strokes]
        self._pre_rec_pins = [dict(p) for p in self.pins]
        self._rec_t0 = time.monotonic()
        self._rec_t_stop = 0.0
        self._rec_path = os.path.join(a.data, ".get", "sketch-narrate-%d.wav" % int(time.time()))
        os.makedirs(os.path.dirname(self._rec_path), exist_ok=True)
        self.rec_state = "connecting"
        a.redraw(RD_FAST)

        def on_rec(what, val):
            if gen != self._nar_gen:
                return
            if what == "rec":
                self._rec_t0 = time.monotonic()
                self.rec_state = "recording"
                if a.top() is self:
                    a.redraw(RD_FAST)
            elif what == "err":
                self.rec_state = "off"
                self._temp_markers = []
                self._gestures = []
                self.err = str(val or "Could not record — check Bluetooth headset")
                if a.top() is self:
                    a.redraw(RD_FAST)
            elif what == "done":
                self._rec_t_stop = time.monotonic()
                self._process_recording(gen, val)

        a.record(self._rec_path, on_rec, max_s=180, clean=False, wave=True)

    def _cancel_processing(self):
        self._nar_gen += 1
        if self._job:
            self.app.cancel(self._job)
            self._job = 0
        self.rec_state = "off"
        self._temp_markers = []
        self._gestures = []
        self._pop_after_narrate = False
        self._close_progress()
        self._unlink_rec()
        if self.app.top() is self:
            self.app.redraw(RD_FLASH)

    def _close_progress(self):
        card = self._progress_card
        self._progress_card = None
        if card is not None and self.app.top() is card:
            self.app.pop()

    def _unlink_rec(self):
        p = self._rec_path
        self._rec_path = ""
        if p:
            try:
                os.unlink(p)
            except OSError:
                pass

    def _process_recording(self, gen, dur_val):
        a = self.app
        info = wav_info(self._rec_path)
        if info and info[0] > 0 and info[2] > 0:
            audio_ms = int(round(info[2] * 1000.0 / float(info[0])))
        else:
            try:
                audio_ms = max(0, int(round(float(dur_val or 0.0) * 1000.0)))
            except (TypeError, ValueError):
                audio_ms = 0

        cal_gestures = narrate.calibrate_gestures(self._gestures, self._rec_t0, self._rec_t_stop, audio_ms)
        self.rec_state = "transcribing"
        a.backdrop()
        card = a.push(NarrateProgressCard, "Transcribing narration…", self._cancel_processing)
        self._progress_card = card

        def on_tr(ok, text, sents):
            if gen != self._nar_gen:
                return
            self._job = 0
            self._unlink_rec()
            full_text = (text or "").strip() if ok else ""
            if not ok or not full_text:
                self.rec_state = "off"
                self._temp_markers = []
                self._gestures = []
                self.err = str(text or "No speech heard") if not ok else "No speech heard — sketch kept"
                want_pop = self._pop_after_narrate
                self._pop_after_narrate = False
                self._close_progress()
                if want_pop:
                    self._exit_back()
                elif a.top() is self:
                    a.redraw(RD_FLASH)
                return

            phrases = narrate.segment_phrases(sents, full_text=full_text, audio_ms=audio_ms)
            acts, undone = narrate.cluster_gestures(
                cal_gestures,
                phrases=phrases,
                existing_strokes=self._pre_rec_strokes,
                existing_pins=self._pre_rec_pins,
            )
            self.rec_state = "deciphering"
            if self._progress_card is not None:
                n_act = len(acts)
                det = (
                    "Correlating speech with %d sketch %s…" % (n_act, "gesture" if n_act == 1 else "gestures")
                    if n_act
                    else "Building scene prompt from your narration…"
                )
                self._progress_card.set_step("Understanding sketch…", det)

            sys_p, usr_p = narrate.build_llm_messages(
                acts,
                undone,
                phrases,
                full_text=full_text,
                width=self.dr.width,
                height=self.dr.height,
                refs=self.dr.refs,
                existing_pins=self.pins,
                existing_intent=self.dr.intent,
            )

            buf = []

            def on_llm(kind, val):
                if gen != self._nar_gen:
                    return
                if kind == "text":
                    buf.append(str(val or ""))
                elif kind in ("done", "err", "stopped"):
                    self._job = 0
                    llm_raw = "".join(buf) if kind == "done" else ""
                    res = narrate.resolve_narration(
                        llm_raw,
                        acts,
                        phrases,
                        refs=self.dr.refs,
                        existing_pins=self.pins,
                        existing_intent=self.dr.intent,
                        full_text=full_text,
                    )
                    self._apply_narration_result(res)

            self._job = a.llm_turn(
                {
                    "model": "",
                    "system": sys_p,
                    "effort": "none",
                    "max_tokens": 1100,
                    "messages": [{"role": "user", "content": usr_p}],
                },
                on_llm,
            )

        self._job = a.transcribe(self._rec_path, on_tr, times=True) or 0

    def _apply_narration_result(self, res):
        prev_pins = [dict(p) for p in self.pins]
        prev_intent = self.dr.intent
        prev_title = self.dr.title

        self.pins = [dict(p) for p in (res.get("pins") or [])]
        self.history.append(("narration", prev_pins, prev_intent, prev_title))
        self._temp_markers = []
        self._gestures = []
        self.rec_state = "off"
        self.err = ""
        self._sync_draft(intent=res.get("intent") or "", title=res.get("title") or "")

        want_pop = self._pop_after_narrate
        self._pop_after_narrate = False
        self._close_progress()

        n_new = int(res.get("matched_count") or 0)
        offline_tag = " (offline)" if res.get("source") == "heuristic" else ""
        if n_new > 0:
            msg = "Placed %d %s & prompt%s" % (n_new, "pin" if n_new == 1 else "pins", offline_tag)
        else:
            msg = "Updated prompt%s" % offline_tag

        if want_pop:
            self.app.toast(msg)
            self._exit_back()
        else:
            if self.app.top() is self:
                self.app.redraw(RD_FLASH)
            self.app.toast(msg)

    # ---- Manual pins, undo, erase, clear & auto-save exit ---------------------------------------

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
            self._sync_draft()
            self.app.redraw(RD_FLASH)

        self.app.push(PromptEditScreen, "Pin Label", cur, saved,
                      "Short label for this region (e.g. lighthouse, traveler, moon).", True)

    def _edit_narrated_prompt(self):
        from studio_ui import PromptEditScreen

        def saved(txt):
            self._sync_draft(intent=(txt or "").strip())
            self.app.redraw(RD_FAST)

        self.app.push(PromptEditScreen, "Scene Prompt", self.dr.intent, saved,
                      "Composition prompt built from your sketch narration.", False)

    def _pick_asset_for_pin(self, nx, ny, edit_idx=-1):
        from studio_ui import AssetPickerScreen
        existing_ids = {r["take_id"] for r in self.dr.refs}

        def picked(refs):
            if not refs:
                return
            chosen = next((r for r in refs if r["take_id"] not in existing_ids), refs[-1])
            self.dr.refs = list(refs)
            lbl = (chosen.get("title") or "Asset")[:48]
            if edit_idx >= 0:
                self.pins[edit_idx]["label"] = lbl
                self.pins[edit_idx]["take_id"] = chosen["take_id"]
            else:
                self.pins.append({"x": nx, "y": ny, "label": lbl, "take_id": chosen["take_id"]})
                self.history.append("pin")
            self._sync_draft()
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
                    self._sync_draft()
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
            if isinstance(item, tuple) and item[0] == "narration":
                _, prev_pins, prev_intent, prev_title = item
                self.pins = [dict(p) for p in prev_pins]
                self.dr.title = prev_title
                self._sync_draft(intent=prev_intent)
                self.app.redraw(RD_FLASH)
                self.app.toast("Undid narration")
                return
            if isinstance(item, tuple) and item[0] == "temp_marker":
                gid = item[1]
                self._temp_markers = [m for m in self._temp_markers if m.get("gid") != gid]
                self._mark_gesture_undone(gid)
                self.app.redraw(RD_FLASH)
                return
            if isinstance(item, tuple) and item[0] == "erase_stroke":
                _, idx, st = item
                self.strokes.insert(min(idx, len(self.strokes)), st)
                self._sync_draft()
                self.app.redraw(RD_FLASH)
                return
            if item == "stroke" and self.strokes:
                removed = self.strokes.pop()
                self._mark_stroke_undone(removed.get("sid", ""))
                self._sync_draft()
                self.app.redraw(RD_FLASH)
                return
            if item == "pin" and self.pins:
                self.pins.pop()
                self._sync_draft()
                self.app.redraw(RD_FLASH)
                return
        if self.strokes:
            removed = self.strokes.pop()
            self._mark_stroke_undone(removed.get("sid", ""))
            self._sync_draft()
            self.app.redraw(RD_FLASH)
        elif self.pins:
            self.pins.pop()
            self._sync_draft()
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
            self._mark_stroke_undone(removed.get("sid", ""))
            self.history.append(("erase_stroke", idx, removed))
            for qx, qy in pts:
                all_xs.append(qx)
                all_ys.append(qy)
        self._sync_draft()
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
        now = time.monotonic()
        for g in self._gestures:
            if g.get("active", True):
                g["active"] = False
                g["undone_mono"] = now
        self.strokes = []
        self.pins = []
        self._temp_markers = []
        self.history = []
        self._sync_draft()
        self.app.redraw(RD_FLASH)

    def _exit_back(self):
        self._sync_draft()
        self.app.pop()
        if self.on_done:
            self.on_done()

    def _commit_point_marker(self, screen_pt, t0_mono, t1_mono):
        nx, ny = self._to_norm(screen_pt[0], screen_pt[1])
        gid = self._log_gesture("point", [[nx, ny]], t0_mono, t1_mono)
        was_empty = not (self.strokes or self.pins or self._temp_markers)
        self._temp_markers.append({"kind": "point", "x": nx, "y": ny, "gid": gid})
        self.history.append(("temp_marker", gid))
        self.app.ink(_ring_poly(screen_pt[0], screen_pt[1], 11.0), 2.0, BLACK, self._canvas_rect())
        self.app.redraw(RD_QUIET)
        if was_empty:
            self.app.update(0, TB_Y - 8, DW, TB_H + 16, "DU", False)

    def event(self, e):
        if e.type == "layer":
            return
        if e.type == "down":
            if self._is_busy():
                return
            if self.tool == "erase" and self.erase_mode == "stroke" and self._in_canvas(e.x, e.y):
                pt = self._clamp_canvas(e.x, e.y)
                self.erasing_strokes = True
                self.erase_last = pt
                self._erase_strokes_along(pt, pt)
                return
            if self.tool == "pin" and self._is_recording() and self._in_canvas(e.x, e.y):
                pt = self._clamp_canvas(e.x, e.y)
                self.pointing = True
                self._stroke_t0 = time.monotonic()
                self.active_pts = [pt]
                self.app.ink([pt], 3.0, BLACK, self._canvas_rect())
                return
            if self.tool in ("thin", "thick", "erase") and self._in_canvas(e.x, e.y):
                pt = self._clamp_canvas(e.x, e.y)
                self.drawing = True
                self._stroke_t0 = time.monotonic()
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
            if self.pointing:
                pt = self._clamp_canvas(e.x, e.y)
                last = self.active_pts[-1]
                if math.hypot(pt[0] - last[0], pt[1] - last[1]) >= 6.0:
                    self.active_pts.append(pt)
                    # Dashed visual preview so region highlights look distinct from permanent ink.
                    if len(self.active_pts) % 2 == 0:
                        self.app.ink([last, pt], 2.2, BLACK, self._canvas_rect())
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
            t_up = time.monotonic()
            if self.erasing_strokes:
                self.erasing_strokes = False
                self.erase_last = None
                return
            if self.pointing:
                self.pointing = False
                pts = self.active_pts
                self.active_pts = []
                if pts:
                    if _path_len(pts) < 18.0:
                        self._commit_point_marker(pts[0], self._stroke_t0, t_up)
                    else:
                        norm_pts = [list(self._to_norm(p[0], p[1])) for p in pts]
                        gid = self._log_gesture("region", norm_pts, self._stroke_t0, t_up)
                        self._temp_markers.append({"kind": "region", "pts": norm_pts, "gid": gid})
                        self.history.append(("temp_marker", gid))
                        self.app.redraw(RD_QUIET)
                return
            if not self.drawing:
                return
            self.drawing = False
            pts = self.active_pts
            self.active_pts = []
            if pts:
                was_erase = self.tool == "erase"
                # Quick finger tap while recording in Thin/Thick acts as a Point marker (no stray ControlNet dot).
                if self._is_recording() and not was_erase and _path_len(pts) < 18.0:
                    self._commit_point_marker(pts[0], self._stroke_t0, t_up)
                    return
                norm_pts = [list(self._to_norm(p[0], p[1])) for p in pts]
                self._sid_seq += 1
                sid = "s%d" % self._sid_seq
                sz = "thick" if self.tool == "thick" else "thin"
                self.strokes.append({
                    "sid": sid,
                    "size": sz,
                    "erase": was_erase,
                    "pts": norm_pts,
                })
                self.history.append("stroke")
                if self._is_recording() and not was_erase:
                    self._log_gesture("stroke", norm_pts, self._stroke_t0, t_up, stroke_id=sid, size=sz)
                self._sync_draft()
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
                if self.rec_state == "recording":
                    # Stop recording, decipher narration, auto-save, and return to CreateScreen.
                    self._pop_after_narrate = True
                    self.app.record_stop()
                    return
                if self.rec_state == "connecting":
                    self._nar_gen += 1
                    self.rec_state = "off"
                    if self.app.recording():
                        self.app.record_stop()
                self._exit_back()
                return
            if e.hot == HOT_MIC:
                self._toggle_narration()
                return
            if e.hot == HOT_HINT and not self._is_recording() and not self._is_busy():
                self._edit_narrated_prompt()
                return
            if e.hot == 10:
                self.tool = "thin"; self.err = ""; self.app.redraw(RD_FAST); return
            if e.hot == 11:
                self.tool = "thick"; self.err = ""; self.app.redraw(RD_FAST); return
            if e.hot == 12:
                if self.tool == "erase":
                    self.erase_mode = "pixel" if self.erase_mode == "stroke" else "stroke"
                else:
                    self.tool = "erase"
                self.err = ""
                self.app.redraw(RD_FAST); return
            if e.hot == 13:
                self.tool = "pin"; self.err = ""; self.app.redraw(RD_FAST); return
            if e.hot == 14:
                self._undo(); return
            if e.hot == 15 and (self.strokes or self.pins or self._temp_markers):
                kit.Confirm.ask(self.app, e, "Clear sketch?", "All strokes and pins will be removed.", self._clear_all, yes="Clear")
                return
            if self.tool == "pin" and not self._is_recording() and not self._is_busy() and self._in_canvas(e.x, e.y):
                self._open_pin_sheet(e.x, e.y)
