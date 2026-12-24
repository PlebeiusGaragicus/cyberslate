"""
main.py — Scratch: first-party freehand notebook for CyberSlate on Kobo Libra Colour.

Design principles (informed by Kobo's firmware & CyberSlate's e-ink toolkit):
  - Stylus input is strictly for writing/drawing on the paper rect; buttons & UI chrome respond to fingers only.
  - Wet ink runs natively in C (app.paper() -> HWTCON A2 ~94 ms, zero Python round-trip during strokes).
  - Dry ink settles ~650 ms after pen lift via a partial non-flashing REAGL refresh (GLR16 mono / GLRC16 color)
    over only the dirty stroke bounding box, keeping crisp anti-aliased pressure taper and Kaleido 3 color.
  - Metapen M1 / MPP barrel buttons work without touching the toolbar:
      BTN_STYLUS  (side button)   -> instant translucent yellow highlighter
      BTN_STYLUS2 (eraser button) -> instant whole-stroke eraser
"""
import math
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
HOT_TOOL_BASE = 20     # 20..24: fountain, pen, marker, highlighter, eraser
HOT_SIZE = 30
HOT_COLOR = 31
HOT_UNDO = 32
HOT_REDO = 33
HOT_TPL_BASE = 40      # 40..43: blank, dot, grid, lined
HOT_SWATCH_BASE = 60   # 60..69: color swatches

TOOLS = [
    ("fountain", "Nib"),
    ("pen", "Pen"),
    ("marker", "Bold"),
    ("highlighter", "Hi-Lt"),
    ("erase_stroke", "Erase"),
]

# Base design-unit widths per tool across S / M / L size steps
SIZE_PRESETS = {
    "fountain": (2.8, 4.2, 6.2),
    "pen": (2.2, 3.4, 5.0),
    "marker": (5.5, 8.5, 13.0),
    "highlighter": (18.0, 26.0, 36.0),
    "erase_stroke": (14.0, 20.0, 28.0),
    "erase_area": (18.0, 28.0, 42.0),
}

# Kaleido 3 tuned opaque ink colors (first 2 are pure mono -> fast GLR16 + CFA_SKIP!)
INK_COLORS = [
    ("Black", (0, 0, 0)),
    ("Slate", (88, 88, 88)),
    ("Blue", (22, 72, 178)),
    ("Red", (184, 34, 38)),
    ("Green", (24, 122, 58)),
    ("Purple", (112, 46, 162)),
]

# Translucent multiply highlighter colors (Kaleido 3)
HL_COLORS = [
    ("Yellow", (255, 232, 76)),
    ("Cyan", (110, 224, 248)),
    ("Pink", (255, 162, 204)),
    ("Lime", (164, 236, 112)),
]


def _dist_seg_pt(ax, ay, bx, by, px, py):
    dx, dy = bx - ax, by - ay
    l2 = dx * dx + dy * dy
    if l2 <= 1e-6:
        return math.hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / l2))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def _stroke_hit(stroke: dict, epts: list, erad: float) -> bool:
    """True if eraser polyline epts ([x0,y0,x1,y1,...]) comes within erad + stroke_r of any segment."""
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
    # Sample eraser segments densely so fast swipes never jump over thin strokes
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


def _draw_tool_glyph(d, tool: str, cx: float, cy: float, fg: int) -> None:
    """Crisp vector glyphs for the left tool rail."""
    if tool == "fountain":
        # Fountain pen nib
        d.polygon([cx, cy - 15, cx + 10, cy + 2, cx + 5, cy + 14, cx - 5, cy + 14, cx - 10, cy + 2], fg)
        d.line(cx, cy - 14, cx, cy + 2, 2.2, WHITE if fg == BLACK else BLACK)
        d.disc(cx, cy + 2, 2.4, WHITE if fg == BLACK else BLACK)
    elif tool == "pen":
        # Fine angled ballpoint tip
        d.line(cx - 10, cy + 12, cx + 10, cy - 12, 4.0, fg)
        d.disc(cx - 11, cy + 13, 2.2, fg)
    elif tool == "marker":
        # Broad marker chisel
        d.line(cx - 9, cy + 10, cx + 9, cy - 10, 9.5, fg)
    elif tool == "highlighter":
        # Highlighter bar + slant
        d.round_rect(cx - 13, cy + 6, 26, 7, 2.5, fg)
        d.line(cx - 6, cy + 5, cx + 8, cy - 12, 6.0, fg)
    else:
        # Eraser block (tilted capsule)
        d.round_frame(cx - 12, cy - 8, 24, 16, 4.0, 2.6, fg)
        d.line(cx, cy - 8, cx, cy + 8, 2.2, fg)
        d.fill_rect(cx - 11, cy - 6, 10, 12, fg)


class ColorSheet(Screen):
    """Compact popover card to choose ink or highlighter color."""
    name = "scratch-colors"

    def __init__(self, app, is_hl: bool, current_rgb: tuple, on_pick):
        super().__init__(app)
        self.is_hl = is_hl
        self.current = tuple(current_rgb)
        self.on_pick = on_pick

    def _box(self):
        w = 460.0 if self.is_hl else 560.0
        h = 224.0
        return (slate.DW - w) / 2.0, (slate.DH - h) / 2.0, w, h

    def draw(self, d):
        x, y, w, h = self._box()
        d.backdrop()
        d.round_rect(x, y, w, h, 24, WHITE)
        d.round_frame(x, y, w, h, 24, 3.0, BLACK)
        title = "Highlighter Color" if self.is_hl else "Ink Color"
        d.text_box(BOLD, 12.5, x + 20, y + 18, w - 40, 42, CENTRE, BLACK, title)

        palette = HL_COLORS if self.is_hl else INK_COLORS
        n = len(palette)
        pad = 24.0
        slot_w = (w - 2 * pad) / n
        cy = y + 118.0
        for i, (label, rgb) in enumerate(palette):
            cx = x + pad + slot_w * (i + 0.5)
            sel = tuple(rgb) == self.current
            if sel:
                d.ring(cx, cy, 31.0, 3.5, BLACK)
            with d.tint(rgb[0], rgb[1], rgb[2]):
                d.disc(cx, cy, 24.0, BLACK)
            d.ring(cx, cy, 24.0, 1.8, DARK if not sel else BLACK)
            d.text_box(SEMI if sel else SANS, 8.2, cx - slot_w / 2.0, cy + 34.0, slot_w, 28, CENTRE, BLACK, label)
            d.hot(HOT_SWATCH_BASE + i, cx - 34, cy - 34, 68, 92, 16)

    def event(self, e):
        if e.type != "tap":
            return
        x, y, w, h = self._box()
        if e.hot == HOT_BACK or not (x <= e.x <= x + w and y <= e.y <= y + h):
            self.app.pop()
            return
        palette = HL_COLORS if self.is_hl else INK_COLORS
        if HOT_SWATCH_BASE <= e.hot < HOT_SWATCH_BASE + len(palette):
            _, rgb = palette[e.hot - HOT_SWATCH_BASE]
            self.app.pop()
            self.on_pick(rgb)


class MenuSheet(Screen):
    """Blurred overlay card for page template, refresh, clear, delete page, and notebook actions."""
    name = "scratch-menu"

    def __init__(self, app, template: str, page_count: int, callbacks: dict):
        super().__init__(app)
        self.template = template
        self.page_count = page_count
        self.cb = callbacks

    def _box(self):
        w, h = 540.0, 468.0
        return (slate.DW - w) / 2.0, (slate.DH - h) / 2.0, w, h

    def draw(self, d):
        x, y, w, h = self._box()
        d.backdrop()
        d.round_rect(x, y, w, h, 26, WHITE)
        d.round_frame(x, y, w, h, 26, 3.0, BLACK)
        d.text_box(BOLD, 13.0, x + 24, y + 18, w - 48, 42, CENTRE, BLACK, "Page & Notebook")

        # Template segmented pills
        d.text_box(SEMI, 9.0, x + 28, y + 66, w - 56, 26, LEFT, DARK, "PAPER TEMPLATE")
        labels = [("blank", "Blank"), ("dot", "Dot"), ("grid", "Grid"), ("lined", "Lined")]
        gap = 10.0
        pw = (w - 56.0 - gap * 3) / 4.0
        ty = y + 96.0
        for i, (tid, lbl) in enumerate(labels):
            px = x + 28.0 + i * (pw + gap)
            on = (self.template == tid)
            if on:
                d.round_rect(px, ty, pw, 52.0, 14.0, BLACK)
                d.text_box(SEMI, 9.8, px, ty, pw, 52.0, CENTRE, WHITE, lbl)
            else:
                d.round_rect(px, ty, pw, 52.0, 14.0, WHITE)
                d.round_frame(px, ty, pw, 52.0, 14.0, 2.0, BLACK)
                d.text_box(SANS, 9.8, px, ty, pw, 52.0, CENTRE, BLACK, lbl)
            d.hot(HOT_TPL_BASE + i, px, ty, pw, 52.0, 14.0)

        by = y + 168.0
        d.small_button(1, x + 28, by, w - 56, 58, "Clean Refresh (De-ghost)", 0)
        by += 70.0
        d.small_button(2, x + 28, by, w - 56, 58, "Notebooks…", 0)
        by += 70.0
        d.small_button(3, x + 28, by, (w - 68) / 2.0, 58, "Clear Page", 0)
        del_lbl = "Delete Page" if self.page_count > 1 else "Reset Page"
        d.small_button(4, x + 28 + (w - 68) / 2.0 + 12.0, by, (w - 68) / 2.0, 58, del_lbl, 0)
        by += 70.0
        d.small_button(5, x + 28, by, w - 56, 54, "Done", 1)

    def event(self, e):
        if e.type != "tap":
            return
        x, y, w, h = self._box()
        if e.hot in (HOT_BACK, 5) or not (x <= e.x <= x + w and y <= e.y <= y + h):
            self.app.pop()
            return
        if HOT_TPL_BASE <= e.hot < HOT_TPL_BASE + len(TEMPLATES):
            tpl = TEMPLATES[e.hot - HOT_TPL_BASE]
            self.app.pop()
            self.cb["template"](tpl)
        elif e.hot == 1:
            self.app.pop()
            self.cb["refresh"]()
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
    """Main freehand paper screen: stylus draws directly in C (A2), settles in REAGL, finger controls chrome."""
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
        self.erase_mode = "erase_stroke"   # "erase_stroke" | "erase_area"
        self.size_idx = 1                  # 0=S, 1=M, 2=L
        self.ink_color = (0, 0, 0)
        self.hl_color = (255, 232, 76)
        self.undo_stack = []
        self.redo_stack = []
        self._erase_snap = None
        self._dirty_box = None
        self._dirty_needs_redraw = False
        self._settle_gen = 0
        self._sb = False                   # the paper was last laid out for standby (its foot is the dock's)
        self._back = None                  # a quick note is open over this page: (notebook id, page) to go back to

    def enter(self):
        self.store = ScratchStore(self.app.data)
        self._open_nb(self.store.current_nb()["id"])
        self._sync_paper()

    def quick_note(self):
        """A quick note (the right button held, awake or on a standby face): a fresh page at the end of the notebook they are kept in.
        Its last page is the one, if nothing was drawn on it. The page that was open is remembered, to go back to
        when the note is put away (note_done)."""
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
        """The quick note was put away over a Scratch that was open before it: the page it was on again."""
        back, self._back = self._back, None
        if not back or not any(nb.get("id") == back[0] for nb in self.store.notebooks()):
            return
        self.nb = self.store.select_nb(back[0])
        self._load_page(back[1])
        self.app.logm("scratch: the quick note put away: back on page %d of %s" % (self.page_idx + 1, self.nb.get("title", "")))
        self._sync_paper()
        self.app.redraw(RD_FAST)

    def _has_next(self) -> bool:   # a page after this one: the next, or a new one once something is drawn here
        return self.page_idx < len(self.nb["pages"]) - 1 or bool(self.page["strokes"])

    def _foot(self) -> float:   # in standby (a quick note): the system's dock over the front buttons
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
        self._dirty_box = None
        self._settle_gen += 1
        self.store.save_index()

    def _save_page(self):
        self.store.save_page(self.nb["id"], self.page_id, self.page)

    def _paper_rect(self):
        if slate.DW >= slate.DH:
            # Landscape (Kobo Libra Colour 1024x758): slim 86-du left tool rail + full paper right
            return 94.0, HEADER_H + 8.0, slate.DW - 106.0, slate.DH - HEADER_H - 18.0 - self._foot()
        # Portrait fallback (758x1024): bottom tool rail
        return 12.0, HEADER_H + 8.0, slate.DW - 24.0, slate.DH - HEADER_H - 96.0 - self._foot()

    def _active_tool_key(self) -> str:
        return self.erase_mode if self.tool == "erase_stroke" else self.tool

    def _active_size(self) -> float:
        k = self._active_tool_key()
        presets = SIZE_PRESETS.get(k, (2.8, 4.2, 6.2))
        return presets[self.size_idx]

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
            x0 = max(px, self._dirty_box[0] - 8.0)
            y0 = max(py, self._dirty_box[1] - 8.0)
            x1 = min(px + pw, self._dirty_box[2] + 8.0)
            y1 = min(py + ph, self._dirty_box[3] + 8.0)
            do_rd = self._dirty_needs_redraw
            self._dirty_box = None
            self._dirty_needs_redraw = False
            if x1 > x0 + 2 and y1 > y0 + 2:
                # C's wet-ink path already wrote exact antialiased RGB pixels into fb/fb_rgb, so normal strokes
                # settle with zero full-frame redraw (only erase_area redraws to restore template dots underneath).
                if do_rd:
                    self.app.redraw(RD_QUIET)
                self.app.update(x0, y0, x1 - x0, y1 - y0, wf="REAGL", flash=False)

        self.app.after(0.55, do_settle)

    # ---- Drawing ----

    def _draw_template(self, d, px: float, py: float, pw: float, ph: float, tpl: str):
        d.paper_grid(tpl, px, py, pw, ph)

    def _draw_header(self, d):
        d.header("")
        # Notebook title selector pill (left of header, past ✕)
        title = self.nb.get("title", "Scratchpad") if self.nb else "Scratchpad"
        max_tw = max(120.0, slate.DW - STATUS_W - 490.0)
        shown = self.app.fit_text(title + " ▾", SEMI, 13.5, max_tw)
        tw = min(max_tw + 16.0, self.app.text_w(SEMI, 13.5, shown) + 18.0)
        if self.app.standby:   # a quick note: the page and its tools are the pen's; the buttons turn its pages
            n = len(self.nb["pages"]) if self.nb else 1
            d.text_box(SEMI, 13.5, MARGIN, 0.0, slate.DW - 2 * MARGIN - 140.0, HEADER_H, LEFT, BLACK,
                       "%s  ·  page %d of %d" % (self.app.fit_text(title, SEMI, 13.5, max_tw), self.page_idx + 1, n))
            return
        d.text_box(SEMI, 13.5, 76.0, 0.0, tw, HEADER_H, LEFT, BLACK, shown)
        d.hot(HOT_NB_TITLE, 72.0, 12.0, tw + 8.0, HEADER_H - 24.0, 14.0)

        # Page navigation + New Page + Menu pills (anchored left of system status slot)
        right = slate.DW - MARGIN - STATUS_W - 14.0
        bh = 52.0
        by = (HEADER_H - bh) / 2.0

        # Menu ⋯
        mw = 54.0
        mx = right - mw
        d.round_rect(mx, by, mw, bh, bh / 2.0, WHITE)
        d.round_frame(mx, by, mw, bh, bh / 2.0, 2.5, BLACK)
        for i in (-1, 0, 1):
            d.disc(mx + mw / 2.0 + i * 10.0, by + bh / 2.0, 3.0, BLACK)
        d.hot(HOT_MENU, mx, by, mw, bh, bh / 2.0)

        # + New page
        aw = 54.0
        ax = mx - 10.0 - aw
        d.round_rect(ax, by, aw, bh, bh / 2.0, WHITE)
        d.round_frame(ax, by, aw, bh, bh / 2.0, 2.5, BLACK)
        acx, acy = ax + aw / 2.0, by + bh / 2.0
        d.line(acx - 10.0, acy, acx + 10.0, acy, 3.5, BLACK)
        d.line(acx, acy - 10.0, acx, acy + 10.0, 3.5, BLACK)
        d.hot(HOT_ADD_PG, ax, by, aw, bh, bh / 2.0)

        # <  1 / 3  >
        n_pages = len(self.nb["pages"]) if self.nb else 1
        can_prev = self.page_idx > 0
        can_next = self.page_idx < n_pages - 1

        nw = 48.0
        nx = ax - 12.0 - nw
        d.round_rect(nx, by, nw, bh, bh / 2.0, WHITE)
        d.round_frame(nx, by, nw, bh, bh / 2.0, 2.0, BLACK if can_next else LIGHT)
        d.text_box(BOLD, 13.0, nx, by, nw, bh, CENTRE, BLACK if can_next else LIGHT, "›")
        if can_next:
            d.hot(HOT_NEXT_PG, nx, by, nw, bh, bh / 2.0)

        pg_lbl = "%d / %d" % (self.page_idx + 1, n_pages)
        lw = max(66.0, self.app.text_w(SEMI, 10.0, pg_lbl) + 18.0)
        lx = nx - lw
        d.text_box(SEMI, 10.0, lx, by, lw, bh, CENTRE, DARK, pg_lbl)

        pw_ = 48.0
        px_ = lx - pw_
        d.round_rect(px_, by, pw_, bh, bh / 2.0, WHITE)
        d.round_frame(px_, by, pw_, bh, bh / 2.0, 2.0, BLACK if can_prev else LIGHT)
        d.text_box(BOLD, 13.0, px_, by, pw_, bh, CENTRE, BLACK if can_prev else LIGHT, "‹")
        if can_prev:
            d.hot(HOT_PREV_PG, px_, by, pw_, bh, bh / 2.0)

    def _draw_rail(self, d):
        # Vertical left tool rail in landscape
        rx = 10.0
        rw = 74.0
        y = HEADER_H + 10.0
        bh = 56.0
        gap = 8.0

        for i, (tid, lbl) in enumerate(TOOLS):
            on = (self.tool == tid)
            fg = WHITE if on else BLACK
            if on:
                d.round_rect(rx, y, rw, bh, 16.0, BLACK)
            else:
                d.round_rect(rx, y, rw, bh, 16.0, WHITE)
                d.round_frame(rx, y, rw, bh, 16.0, 2.0, LIGHT)
            _draw_tool_glyph(d, tid, rx + rw / 2.0, y + 18.0, fg)
            tag = ("Area" if self.erase_mode == "erase_area" else "Stroke") if (tid == "erase_stroke" and on) else lbl
            d.text_box(SEMI if on else SANS, 6.8, rx + 4, y + 34.0, rw - 8, 18.0, CENTRE, fg, tag)
            d.hot(HOT_TOOL_BASE + i, rx, y, rw, bh, 16.0)
            y += bh + gap

        d.hline(rx + 8, rx + rw - 8, y + 2.0, 1.5, LIGHT)
        y += 12.0

        # Size button (S / M / L)
        d.round_rect(rx, y, rw, 54.0, 16.0, WHITE)
        d.round_frame(rx, y, rw, 54.0, 16.0, 2.0, BLACK)
        dot_r = (4.0, 7.0, 10.5)[self.size_idx]
        d.disc(rx + rw / 2.0, y + 18.0, dot_r, BLACK)
        d.text_box(SEMI, 6.8, rx + 4, y + 33.0, rw - 8, 18.0, CENTRE, DARK, ("Small", "Med", "Large")[self.size_idx])
        d.hot(HOT_SIZE, rx, y, rw, 54.0, 16.0)
        y += 54.0 + gap

        # Color swatch button
        col = self._active_color()
        d.round_rect(rx, y, rw, 54.0, 16.0, WHITE)
        d.round_frame(rx, y, rw, 54.0, 16.0, 2.0, BLACK)
        with d.tint(col[0], col[1], col[2]):
            d.disc(rx + rw / 2.0, y + 18.0, 10.5, BLACK)
        d.ring(rx + rw / 2.0, y + 18.0, 10.5, 1.5, DARK)
        d.text_box(SEMI, 6.8, rx + 4, y + 33.0, rw - 8, 18.0, CENTRE, DARK, "Color")
        d.hot(HOT_COLOR, rx, y, rw, 54.0, 16.0)

        # Undo & Redo anchored at bottom of rail
        uy = slate.DH - 18.0 - 116.0 - self._foot() + (10.0 if self._foot() else 0.0)
        can_u = bool(self.undo_stack)
        can_r = bool(self.redo_stack)
        d.round_rect(rx, uy, rw, 52.0, 14.0, WHITE)
        d.round_frame(rx, uy, rw, 52.0, 14.0, 2.0, BLACK if can_u else LIGHT)
        d.text_box(SEMI, 7.8, rx + 4, uy, rw - 8, 52.0, CENTRE, BLACK if can_u else LIGHT, "Undo")
        if can_u:
            d.hot(HOT_UNDO, rx, uy, rw, 52.0, 14.0)

        ry = uy + 60.0
        d.round_rect(rx, ry, rw, 52.0, 14.0, WHITE)
        d.round_frame(rx, ry, rw, 52.0, 14.0, 2.0, BLACK if can_r else LIGHT)
        d.text_box(SEMI, 7.8, rx + 4, ry, rw - 8, 52.0, CENTRE, BLACK if can_r else LIGHT, "Redo")
        if can_r:
            d.hot(HOT_REDO, rx, ry, rw, 52.0, 14.0)

    def draw(self, d):
        if self._sb != self.app.standby:   # into standby or out of it: the paper ends above the dock, or at the foot
            self._sync_paper()
        d.clear(PALE)
        self._draw_header(d)
        self._draw_rail(d)

        px, py, pw, ph = self._paper_rect()
        d.fill_rect(px, py, pw, ph, WHITE)
        with d.clip(px, py, pw, ph):
            self._draw_template(d, px, py, pw, ph, self.page.get("template", "dot"))
            for st in self.page.get("strokes", []):
                pts = st.get("p") or []
                col = st.get("c") or [0, 0, 0]
                mode = int(st.get("m", 0))
                if len(pts) >= 3:
                    d.stroke(pts, int(col[0]), int(col[1]), int(col[2]), mode)
        d.round_frame(px, py, pw, ph, 4.0, 2.0, BLACK)
        if self.app.standby:   # (the dock: which of the buttons' presses has a page to turn to)
            d.standby_dock("note", ("<" if self.page_idx > 0 else "") + (">" if self._has_next() else ""))

    # ---- Events ----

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
        self._save_page()
        if del_box:
            px, py, pw, ph = self._paper_rect()
            x0 = max(px, del_box[0] - 8.0)
            y0 = max(py, del_box[1] - 8.0)
            x1 = min(px + pw, del_box[2] + 8.0)
            y1 = min(py + ph, del_box[3] + 8.0)
            if x1 > x0 + 2 and y1 > y0 + 2:
                self.app.redraw(RD_QUIET)
                self.app.update(x0, y0, x1 - x0, y1 - y0, wf="GL16", flash=False)
                return True
        self.app.redraw(RD_FAST)
        return True

    def _open_menu(self):
        def set_tpl(tpl):
            self.page["template"] = tpl
            self.nb["template"] = tpl
            self._save_page()
            self.app.redraw(RD_FULL)

        def do_clear(ev):
            if not self.page["strokes"]:
                return
            def confirmed():
                self._push_undo()
                self.page["strokes"] = []
                self._save_page()
                self.app.redraw(RD_FULL)
            kit.Confirm.ask(self.app, ev, "Clear this page?", "All strokes on this page will be cleared.", confirmed, yes="Clear")

        def do_del_page(ev):
            def confirmed():
                idx = self.store.delete_page(self.nb, self.page_idx)
                self._load_page(idx)
                self.app.redraw(RD_FULL)
            title = "Delete page %d?" % (self.page_idx + 1) if len(self.nb["pages"]) > 1 else "Reset this page?"
            note = "This page and its ink will be removed."
            kit.Confirm.ask(self.app, ev, title, note, confirmed)

        def open_nbs():
            self.app.push(NotebooksScreen, self.store, self._on_nb_selected)

        self.app.backdrop()
        self.app.push(MenuSheet, self.page.get("template", "dot"), len(self.nb["pages"]), {
            "template": set_tpl,
            "refresh": lambda: self.app.redraw(RD_FULL),
            "notebooks": open_nbs,
            "clear": do_clear,
            "delete_page": do_del_page,
        })

    def _on_nb_selected(self, nb_id: str):
        self._open_nb(nb_id)
        self._sync_paper()
        self.app.redraw(RD_FULL)

    def event(self, e):
        if e.type == "pen_down":
            self._settle_gen += 1
            self._erase_snap = None
            return

        if e.type == "pen_erase":
            epts = e.data.get("pts") or []
            erad = float(e.data.get("size") or 14.0) * 0.5
            self._erase_by_pts(epts, erad)
            return

        if e.type == "pen_stroke":
            tool = e.data.get("tool") or self._active_tool_key()
            pts = e.data.get("pts") or []
            bbox = e.data.get("bbox")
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
            mode = 1 if tool == "highlighter" else 0
            if tool == "erase_area":
                col = [255, 255, 255]
                mode = 0
            first = not self._has_next()
            self._push_undo()
            self.page["strokes"].append({
                "t": tool,
                "c": col,
                "m": mode,
                "p": pts,
                "b": bbox if (isinstance(bbox, list) and len(bbox) == 4) else None,
            })
            self._save_page()
            self._schedule_settle(bbox, needs_redraw=(tool == "erase_area"))
            if first and self.app.standby:   # (the dock's next page is there now: its place drawn again, alone)
                self.app.redraw(RD_QUIET)
                self.app.update(slate.DW / 2.0, slate.DH - 86.0, slate.DW / 2.0, 86.0, wf="GL16", flash=False)
            return

        if e.type == "key":
            if e.key in ("sb_on", "sb_off"):   # (into standby or out of it, or its dock to be drawn again)
                if e.key == "sb_off" and self._back:   # (awake on the quick note: it is the notebook being worked in)
                    self._back = None
                    self.store.select_nb(self.nb["id"])
                self._sync_paper()
                self.app.redraw(RD_FAST)
            elif e.key == "pageup" and self.page_idx > 0:
                self._load_page(self.page_idx - 1)
                self.app.redraw(RD_FULL)
            elif e.key == "pagedown":
                if self.page_idx < len(self.nb["pages"]) - 1:
                    self._load_page(self.page_idx + 1)
                    self.app.redraw(RD_FULL)
                elif self.page["strokes"]:
                    idx = self.store.add_page(self.nb, self.page_idx)
                    self._load_page(idx)
                    self.app.redraw(RD_FULL)
            return

        if e.type != "tap":
            return

        if e.hot == HOT_BACK:
            self.app.pop()
        elif e.hot == HOT_NB_TITLE:
            self.app.push(NotebooksScreen, self.store, self._on_nb_selected)
        elif e.hot == HOT_PREV_PG and self.page_idx > 0:
            self._load_page(self.page_idx - 1)
            self.app.redraw(RD_FULL)
        elif e.hot == HOT_NEXT_PG and self.page_idx < len(self.nb["pages"]) - 1:
            self._load_page(self.page_idx + 1)
            self.app.redraw(RD_FULL)
        elif e.hot == HOT_ADD_PG:
            idx = self.store.add_page(self.nb, self.page_idx)
            self._load_page(idx)
            self.app.redraw(RD_FULL)
        elif e.hot == HOT_MENU:
            self._open_menu()
        elif HOT_TOOL_BASE <= e.hot < HOT_TOOL_BASE + len(TOOLS):
            tid, _ = TOOLS[e.hot - HOT_TOOL_BASE]
            if tid == "erase_stroke" and self.tool == "erase_stroke":
                self.erase_mode = "erase_area" if self.erase_mode == "erase_stroke" else "erase_stroke"
            else:
                self.tool = tid
            self._sync_paper()
            self.app.redraw(RD_FAST)
        elif e.hot == HOT_SIZE:
            self.size_idx = (self.size_idx + 1) % 3
            self._sync_paper()
            self.app.redraw(RD_FAST)
        elif e.hot == HOT_COLOR:
            is_hl = (self.tool == "highlighter")
            def picked(rgb):
                if is_hl:
                    self.hl_color = tuple(rgb)
                else:
                    self.ink_color = tuple(rgb)
                    if self.tool == "erase_stroke":
                        self.tool = "fountain"
                self._sync_paper()
                self.app.redraw(RD_FAST)
            self.app.backdrop()
            self.app.push(ColorSheet, is_hl, self._active_color(), picked)
        elif e.hot == HOT_UNDO and self.undo_stack:
            self.redo_stack.append([dict(s) for s in self.page["strokes"]])
            self.page["strokes"] = self.undo_stack.pop()
            self._save_page()
            self.app.redraw(RD_FAST)
        elif e.hot == HOT_REDO and self.redo_stack:
            self.undo_stack.append([dict(s) for s in self.page["strokes"]])
            self.page["strokes"] = self.redo_stack.pop()
            self._save_page()
            self.app.redraw(RD_FAST)


app = App("scratch", ScratchScreen, stylus_ui=True)


def goto_note(a):   # a quick note (the right button held: docs/device-contract.md, "Quick entry")
    while len(a.stack) > 1:   # (a sheet or a list of notebooks open over the page)
        a.pop()
    s = a.top()
    if isinstance(s, ScratchScreen):
        s.quick_note()


def goto_note_done(a):   # … put away, over a Scratch that was open before it: back on its page
    while len(a.stack) > 1:
        a.pop()
    s = a.top()
    if isinstance(s, ScratchScreen):
        s.note_done()

if __name__ == "__main__":
    app.run()
