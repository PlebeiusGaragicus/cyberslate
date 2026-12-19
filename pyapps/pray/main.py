"""
Pray — Contemplative companion, Meditation Hall, and Timeline of Traditions for CyberSlate.

Home mirrors Debate's crisp 2x3 visual picture-card gallery with three top tabs:
  Pray      2x3 monochrome pen-and-ink cards for 6 contemplative guides (+ user-created guides via '+ New')
  Timeline  Historical timeline (Before 3000 BCE -> 2000 Onward); tap any tradition to open Learning Mode
  Log       Saved sittings by date (tap to resume; delete via kit.trash_button + kit.Confirm.ask popup)

Every guide (built-in, Timeline, or custom) inherits personas.BASE_LAYER at prompt assembly time.
"""
import datetime
import os
from typing import Callable

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT,
    MARGIN, PALE, RD_FAST, RIGHT, SANS, SEMI, WHITE, Draw, Ev,
)

import personas
import store

W = DW - 2 * MARGIN

TABS = (
    ("pray", "Pray"),
    ("timeline", "Timeline"),
    ("log", "Log"),
)

STYLES = (
    ("open", "Open", "Direct 1-on-1 prayer, reflection, or check-in."),
    ("hall", "Meditation Hall", "Three parts: short talk, timed silence with bell, then 1-on-1."),
    ("learn", "Learning", "First-time visitor guide: terms, practices, history, and branches."),
)

# Home hotspots
HOT_NEW = 4
HOT_PREV = 5
HOT_NEXT = 6
HOT_TAB0 = 10          # 10..12
HOT_CARD0 = 20         # 20..25 (6 cards per page)
HOT_TL0 = 40           # 40..59 (timeline tradition rows on current page)
HOT_LOG0 = 70          # 70..89 (log rows on current page)
HOT_LOG_DEL0 = 100     # 100..119 (log trash buttons on current page)

# Detail hotspots
HOT_STYLE0 = 10        # 10..12
HOT_SPOKEN = 20
HOT_QUIET = 21
HOT_EDIT_GUIDE = 22
HOT_DEL_GUIDE = 23
HOT_RECENT0 = 30       # 30..34

# New/Edit Guide hotspots
HOT_G_SAVE = 10
HOT_G_NAME = 11
HOT_G_TRAD = 12
HOT_G_VOICE = 13
HOT_G_PROMPT = 14
HOT_G_NOTES = 15
HOT_F_DONE = 20

_FEDS = [0]


def _fmt_date(ts: float) -> str:
    try:
        dt = datetime.datetime.fromtimestamp(ts)
        return dt.strftime("%b %d · %H:%M")
    except Exception:
        return ""


def _style_label(style: str) -> str:
    return {"open": "Open", "hall": "Hall", "learn": "Learn"}.get(style, "Open")


# ---- Home (Pray 2x3 Gallery | Timeline | Log) ------------------------------------------------------------------------

class Home(kit.KitScreen):
    """Pray Home: segmented (Pray | Timeline | Log) tabs over a 2x3 visual gallery, timeline, or history log."""
    name = "pray"
    app: "PrayApp"

    def __init__(self, app: "PrayApp", initial_tab: int = 0) -> None:
        super().__init__(app)
        self.tab: int = max(0, min(len(TABS) - 1, int(initial_tab)))
        self.page: int = 0
        self._cards: "list[personas.Persona]" = []
        self._tl_rows: "list[tuple[timeline.Era, timeline.Tradition]]" = []
        self._log_rows: "list[store.Sitting]" = []
        self._tl_pages: "list[list[dict]]" = []

    def resume(self) -> None:
        self.app.redraw()

    def _build_timeline_pages(self, band_h: float) -> "list[list[dict]]":
        import timeline
        pages: "list[list[dict]]" = []
        cur: "list[dict]" = []
        used = 0.0
        era_h = 38.0
        row_h = 84.0
        for era in timeline.ERAS:
            first_tr = era["traditions"][0] if era["traditions"] else None
            # Keep an era heading together with at least its first tradition
            if cur and used + era_h + (row_h if first_tr else 0.0) > band_h:
                pages.append(cur)
                cur = []
                used = 0.0
            cur.append({"kind": "era", "era": era})
            used += era_h
            for tr in era["traditions"]:
                if cur and used + row_h > band_h:
                    pages.append(cur)
                    cur = [{"kind": "era", "era": era, "cont": True}]
                    used = era_h
                cur.append({"kind": "trad", "era": era, "trad": tr})
                used += row_h
        if cur:
            pages.append(cur)
        return pages or [[]]

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Pray", "+ New", HOT_NEW)

        # ---- Top Segmented Tabs: ( Pray | Timeline | Log ) ----
        ty, th = HEADER_H + 12.0, 50.0
        tw = W / float(len(TABS))
        d.round_rect(MARGIN, ty, W, th, 16, WHITE)
        d.round_frame(MARGIN, ty, W, th, 16, 2, BLACK)
        for idx, (_key, label) in enumerate(TABS):
            tx = MARGIN + idx * tw
            if idx == self.tab:
                d.round_rect(tx + 2, ty + 2, tw - 4, th - 4, 14, BLACK)
                d.text_box(BOLD, 10.4, tx, ty, tw, th, CENTRE, WHITE, label)
            else:
                if idx > 0 and idx - 1 != self.tab:
                    d.round_rect(tx - 0.75, ty + 10, 1.5, th - 20, 0, LIGHT)
                d.text_box(SEMI, 10.2, tx, ty, tw, th, CENTRE, BLACK, label)
            d.hot_shape(HOT_TAB0 + idx, tx, ty, tw, th, tx + 2, ty + 2, tw - 4, th - 4, 14)

        top = ty + th + 16.0
        foot_y = DH - 78.0
        band_h = foot_y - top - 8.0

        tab_key = TABS[self.tab][0]
        if tab_key == "pray":
            self._draw_pray_grid(d, top, foot_y)
        elif tab_key == "timeline":
            self._draw_timeline(d, top, band_h, foot_y)
        else:
            self._draw_log(d, top, band_h, foot_y)

    def _draw_pray_grid(self, d: Draw, grid_top: float, foot_y: float) -> None:
        a = self.app
        all_p = a.store.all_personas()
        counts = a.store.count_by_persona()
        per_page = 6
        pages = max(1, (len(all_p) + per_page - 1) // per_page)
        self.page = max(0, min(self.page, pages - 1))
        self._cards = all_p[self.page * per_page:(self.page + 1) * per_page]

        gap_x, gap_y = 18.0, 16.0
        cw = (W - gap_x) / 2.0      # 342 px
        ch = 246.0                  # 3 rows * 246 + 2 * 16 = 770 px
        img_h = 180.0               # 332 x 180 (~16:9 match for 640x360 portraits)
        lh = a.line_h(BOLD, 9.4)
        titles = [p["short"] for p in self._cards]
        line_counts = a.text_lines_many([(BOLD, 9.4, cw - 24, t) for t in titles]) if titles else []

        for idx, p in enumerate(self._cards):
            col, row = idx % 2, idx // 2
            cx = MARGIN + col * (cw + gap_x)
            cy = grid_top + row * (ch + gap_y)
            d.round_rect(cx, cy, cw, ch, 18, WHITE)
            d.round_frame(cx, cy, cw, ch, 18, 2.5, BLACK)

            ix, iy, iw = cx + 5.0, cy + 5.0, cw - 10.0
            img = personas.persona_image(p)
            if img and os.path.isfile(img):
                d.image(img, ix, iy, iw, img_h)
            else:
                d.round_rect(ix, iy, iw, img_h, 12, PALE)
                d.text_wrap(SEMI, 9.2, ix + 18, iy + img_h / 2.0 - 18, iw - 36, 2, 0, CENTRE, DARK, p["tradition"])

            cnt = counts.get(p["id"], 0)
            if p.get("custom"):
                bw = 108.0
                d.round_rect(cx + cw - bw - 10, cy + 10, bw, 26, 10, BLACK)
                d.text_box(BOLD, 7.6, cx + cw - bw - 10, cy + 10, bw, 26, CENTRE, WHITE, "CUSTOM")
            elif cnt > 0:
                lbl = "%d sit%s" % (cnt, "" if cnt == 1 else "s")
                bw = 74.0
                d.round_rect(cx + cw - bw - 10, cy + 10, bw, 26, 10, WHITE)
                d.round_frame(cx + cw - bw - 10, cy + 10, bw, 26, 10, 1.5, BLACK)
                d.text_box(BOLD, 7.8, cx + cw - bw - 10, cy + 10, bw, 26, CENTRE, BLACK, lbl)

            bar_y = cy + img_h + 7.0
            bar_h = ch - (img_h + 10.0)
            d.hline(cx + 4, cx + cw - 4, bar_y, 1.2, LIGHT)
            title = titles[idx]
            n_lines = min(2, max(1, line_counts[idx]))
            ty_txt = bar_y + max(3.0, (bar_h - n_lines * lh) / 2.0)
            d.text_wrap(BOLD, 9.4, cx + 12, ty_txt, cw - 24, 2, 0, CENTRE, BLACK, title)
            d.hot_shape(HOT_CARD0 + idx, cx, cy, cw, ch, cx, cy, cw, ch, 18)

        self._draw_footer(d, foot_y, "Tap a guide to begin" if pages > 1 else "Tap a guide to sit, reflect, or enter the Hall", pages)

    def _draw_timeline(self, d: Draw, top: float, band_h: float, foot_y: float) -> None:
        a = self.app
        self._tl_pages = self._build_timeline_pages(band_h)
        pages = len(self._tl_pages)
        self.page = max(0, min(self.page, pages - 1))
        entries = self._tl_pages[self.page]
        self._tl_rows = []

        y = top
        for ent in entries:
            if ent["kind"] == "era":
                era = ent["era"]
                lbl = era["span"] + (" (cont.)" if ent.get("cont") else "")
                d.round_rect(MARGIN, y + 4, W, 30, 8, PALE)
                d.text_box(BOLD, 8.8, MARGIN + 12, y + 4, W - 24, 30, LEFT, DARK, lbl.upper())
                y += 38.0
            else:
                era, tr = ent["era"], ent["trad"]
                idx = len(self._tl_rows)
                self._tl_rows.append((era, tr))
                d.text_box(BOLD, 10.6, MARGIN + 6, y + 8, W - 92, 32, LEFT, BLACK,
                           a.fit_text(tr["name"], BOLD, 10.6, W - 92))
                d.text_box(SANS, 8.8, MARGIN + 6, y + 42, W - 92, 32, LEFT, DARK,
                           a.fit_text(tr["summary"], SANS, 8.8, W - 92))
                # Right pill: Learn ->
                px = DW - MARGIN - 76
                d.round_frame(px, y + 22, 74, 34, 12, 1.5, BLACK)
                d.text_box(SEMI, 8.2, px, y + 22, 74, 34, CENTRE, BLACK, "Learn")
                d.hline(MARGIN, DW - MARGIN, y + 82, 1.0, LIGHT)
                d.hot_plain(HOT_TL0 + idx, 0, y + 2, DW, 80)
                y += 84.0

        self._draw_footer(d, foot_y, "Tap a tradition · Learning Mode", pages)

    def _draw_log(self, d: Draw, top: float, band_h: float, foot_y: float) -> None:
        a = self.app
        all_sits = a.store.list_sittings()
        if not all_sits:
            ey = top + 110.0
            d.round_rect(MARGIN, ey, W, 176, 20, PALE)
            d.round_frame(MARGIN, ey, W, 176, 20, 2, BLACK)
            d.text_box(BOLD, 11.5, MARGIN + 24, ey + 28, W - 48, 34, CENTRE, BLACK, "No sittings saved yet")
            d.text_wrap(
                SANS, 9.6, MARGIN + 36, ey + 72, W - 72, 3, 0, CENTRE, DARK,
                "Choose a guide on the Pray tab or explore a tradition on the Timeline. Every conversation stays privately on this CyberSlate.",
            )
            self._log_rows = []
            self._draw_footer(d, foot_y, "Private · stored only on this device", 1)
            return

        row_h = 112.0
        per_page = max(1, int(band_h // row_h))
        pages = max(1, (len(all_sits) + per_page - 1) // per_page)
        self.page = max(0, min(self.page, pages - 1))
        self._log_rows = all_sits[self.page * per_page:(self.page + 1) * per_page]

        y = top
        for idx, sit in enumerate(self._log_rows):
            rw = W - kit.TRASH_W - 14.0
            d.text_box(BOLD, 10.8, MARGIN + 2, y + 8, rw - 270, 32, LEFT, BLACK,
                       a.fit_text(sit.get("persona_name") or "Guide", BOLD, 10.8, rw - 270))
            meta = "%s · %s" % (_style_label(sit.get("style") or "open"), _fmt_date(float(sit.get("updated") or 0)))
            d.text_box(SANS, 8.2, MARGIN + rw - 264, y + 10, 264, 28, RIGHT, GRAY, meta)

            msgs = sit.get("messages") or []
            snippet = ""
            for m in reversed(msgs):
                if m.get("text"):
                    snippet = str(m["text"])
                    break
            d.text_wrap(SANS, 9.2, MARGIN + 2, y + 44, rw - 6, 2, 0, LEFT, DARK,
                        " ".join(snippet.split())[:130] or "(empty sitting)")
            d.hot_plain(HOT_LOG0 + idx, 0, y + 2, MARGIN + rw + 4, row_h - 4)

            kit.trash_button(d, HOT_LOG_DEL0 + idx, DW - MARGIN - kit.TRASH_W, y + (row_h - kit.TRASH_H) / 2.0)
            d.hline(MARGIN, DW - MARGIN, y + row_h - 1, 1.0, LIGHT)
            y += row_h

        self._draw_footer(d, foot_y, "%d saved sitting%s · private on device" % (len(all_sits), "" if len(all_sits) == 1 else "s"), pages)

    def _draw_footer(self, d: Draw, foot_y: float, hint: str, pages: int) -> None:
        d.hline(MARGIN, DW - MARGIN, foot_y - 6, 1.0, LIGHT)
        if pages > 1:
            d.text_box(SANS, 8.8, MARGIN, foot_y + 10, W - 260, 42, LEFT, GRAY,
                       self.app.fit_text(hint, SANS, 8.8, W - 260))
            pg = "%d / %d" % (self.page + 1, pages)
            d.text_box(SEMI, 8.8, DW - MARGIN - 252, foot_y + 10, 66, 42, CENTRE, DARK, pg)
            if self.page > 0:
                d.small_button(HOT_PREV, DW - MARGIN - 180, foot_y + 6, 84, 48, "Prev")
            if self.page + 1 < pages:
                d.small_button(HOT_NEXT, DW - MARGIN - 88, foot_y + 6, 88, 48, "Next")
        else:
            d.text_box(SANS, 8.8, MARGIN, foot_y + 10, W, 42, CENTRE, GRAY, hint)

    def _open_sitting(self, sit: store.Sitting) -> None:
        pid = str(sit.get("persona_id") or "")
        p = self.app.store.get_persona(pid)
        trad_note = ""
        if p is None and pid.startswith("tl:"):
            import timeline
            found = timeline.find_tradition(pid[3:])
            if found:
                p = timeline.persona_for_tradition(found[0], found[1])
                trad_note = found[1]["summary"]
        if p is None:
            p = personas.BUILTINS[0]
        import sitting
        cls = sitting.SpokenSitting if sit.get("mode") == "spoken" else sitting.QuietSitting
        self.app.push(cls, p, sit, trad_note)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_NEW:
            self.app.push(NewGuideScreen)
            return
        if HOT_TAB0 <= hot < HOT_TAB0 + len(TABS):
            new_tab = hot - HOT_TAB0
            if new_tab != self.tab:
                self.tab = new_tab
                self.page = 0
                self.app.redraw(RD_FAST)
            return
        if hot == HOT_PREV and self.page > 0:
            self.page -= 1
            self.app.redraw(RD_FAST)
            return
        if hot == HOT_NEXT:
            self.page += 1
            self.app.redraw(RD_FAST)
            return
        if HOT_CARD0 <= hot < HOT_CARD0 + len(self._cards):
            p = self._cards[hot - HOT_CARD0]
            self.app.push(FigureDetail, p, "open", "")
            return
        if HOT_TL0 <= hot < HOT_TL0 + len(self._tl_rows):
            import timeline
            era, tr = self._tl_rows[hot - HOT_TL0]
            p = timeline.persona_for_tradition(era, tr)
            self.app.push(FigureDetail, p, "learn", tr["summary"])
            return
        if HOT_LOG0 <= hot < HOT_LOG0 + len(self._log_rows):
            self._open_sitting(self._log_rows[hot - HOT_LOG0])
            return
        if HOT_LOG_DEL0 <= hot < HOT_LOG_DEL0 + len(self._log_rows):
            sit = self._log_rows[hot - HOT_LOG_DEL0]
            def do_del() -> None:
                self.app.store.delete_sitting(sit["id"])
                self.app.logm("pray: sitting deleted (%s)" % sit["id"])
                self.app.redraw()
            kit.Confirm.ask(
                self.app, e,
                "Delete this sitting?",
                "The conversation with %s will be removed from this CyberSlate." % (sit.get("persona_name") or "this guide"),
                do_del,
            )
            return

    def other(self, e: Ev) -> None:
        if e.type == "swipe":
            if e.dir == "left":
                self.page += 1
                self.app.redraw(RD_FAST)
            elif e.dir == "right" and self.page > 0:
                self.page -= 1
                self.app.redraw(RD_FAST)
        elif e.type == "key":
            if e.key == "pagedown":
                self.page += 1
                self.app.redraw(RD_FAST)
            elif e.key == "pageup" and self.page > 0:
                self.page -= 1
                self.app.redraw(RD_FAST)


# ---- Figure / Tradition Detail Screen --------------------------------------------------------------------------------

class FigureDetail(kit.KitScreen):
    """Detail card for a contemplative guide or Timeline tradition: portrait, style selector, Spoken/Quiet launch, recent sittings."""
    name = "pray_figure"
    app: "PrayApp"

    def __init__(
        self,
        app: "PrayApp",
        persona: personas.Persona,
        initial_style: str = "open",
        tradition_note: str = "",
    ) -> None:
        super().__init__(app)
        self.persona = persona
        self.style: str = initial_style if initial_style in ("open", "hall", "learn") else "open"
        self.tradition_note = tradition_note
        self._recent: "list[store.Sitting]" = []

    def resume(self) -> None:
        # Refresh custom persona if it was edited
        if self.persona.get("custom"):
            updated = self.app.store.get_persona(self.persona["id"])
            if updated is None:
                self.app.pop()
                return
            self.persona = updated
        self.app.redraw()

    def draw(self, d: Draw) -> None:
        a = self.app
        p = self.persona
        d.clear(WHITE)
        if p.get("custom"):
            d.header(p["short"], "Edit", HOT_EDIT_GUIDE)
        else:
            d.header(p["short"])

        # Side-by-side editorial hero card (exact 16:9 portrait left + lineage/voice right)
        by = HEADER_H + 12.0
        bh = 216.0
        d.round_rect(MARGIN, by, W, bh, 18, WHITE)
        d.round_frame(MARGIN, by, W, bh, 18, 2.5, BLACK)
        ix, iy, iw, ih = MARGIN + 6.0, by + 6.0, 362.0, 204.0
        img = personas.persona_image(p)
        if img and os.path.isfile(img):
            d.image(img, ix, iy, iw, ih)
        else:
            d.round_rect(ix, iy, iw, ih, 12, PALE)
            d.text_box(SEMI, 10, ix + 12, iy + 80, iw - 24, 44, CENTRE, DARK, p["tradition"])
        d.line(ix + iw + 6.0, by + 12.0, ix + iw + 6.0, by + bh - 12.0, 1.2, LIGHT)

        rx = ix + iw + 18.0
        rw = (MARGIN + W - 14.0) - rx
        d.text_box(BOLD, 8.2, rx, by + 14.0, rw, 24, LEFT, GRAY, a.fit_text(p["tradition"].upper(), BOLD, 8.2, rw))
        d.text_wrap(SANS, 9.2, rx, by + 44.0, rw, 3, 0, LEFT, DARK, p["subtitle"])
        v_short = personas.VOICE_LABELS.get(p["voice"], p["voice"]).split("·")[0].strip()
        d.text_box(SEMI, 8.6, rx, by + bh - 36.0, rw, 26, LEFT, GRAY, a.fit_text("Voice: %s" % v_short, SEMI, 8.6, rw))

        y = by + bh + 18.0

        # Session Style segmented pill: ( Open | Meditation Hall | Learning )
        d.text_box(SEMI, 8.6, MARGIN, y, W, 24, LEFT, GRAY, "SESSION STYLE")
        sy = y + 28.0
        sh = 48.0
        sw = W / 3.0
        d.round_rect(MARGIN, sy, W, sh, 14, WHITE)
        d.round_frame(MARGIN, sy, W, sh, 14, 2, BLACK)
        active_desc = ""
        for idx, (key, label, desc) in enumerate(STYLES):
            sx = MARGIN + idx * sw
            if key == self.style:
                active_desc = desc
                d.round_rect(sx + 2, sy + 2, sw - 4, sh - 4, 12, BLACK)
                d.text_box(BOLD, 9.6, sx, sy, sw, sh, CENTRE, WHITE, label)
            else:
                if idx > 0 and STYLES[idx - 1][0] != self.style:
                    d.round_rect(sx - 0.75, sy + 10, 1.5, sh - 20, 0, LIGHT)
                d.text_box(SEMI, 9.4, sx, sy, sw, sh, CENTRE, BLACK, label)
            d.hot_shape(HOT_STYLE0 + idx, sx, sy, sw, sh, sx + 2, sy + 2, sw - 4, sh - 4, 12)

        dy = d.text_wrap(SANS, 9.2, MARGIN, sy + sh + 10.0, W, 2, 0, LEFT, DARK, active_desc) + 18.0

        # Primary action buttons: Sit · Spoken  |  Sit · Quiet
        bw = (W - 16.0) / 2.0
        d.button(HOT_SPOKEN, MARGIN, dy, bw, 86, "Sit · Spoken", 1)
        d.button(HOT_QUIET, MARGIN + bw + 16.0, dy, bw, 86, "Sit · Quiet", 0)
        ry = dy + 108.0

        # Recent sittings with this figure
        self._recent = a.store.list_sittings(p["id"])[:3]
        d.hline(MARGIN, DW - MARGIN, ry - 8, 1.0, LIGHT)
        d.text_box(SEMI, 8.8, MARGIN, ry, W, 26, LEFT, GRAY, "RECENT SITTINGS")
        ry += 32.0
        if not self._recent:
            d.text_wrap(
                SANS, 9.4, MARGIN, ry + 6, W - (kit.TRASH_W + 20 if p.get("custom") else 0), 2, 0, LEFT, GRAY,
                "No sittings yet. Spoken uses your headset with quiet fallback; Quiet is pure silent reading & writing.",
            )
        else:
            row_h = 68.0
            for idx, sit in enumerate(self._recent):
                if ry + row_h > DH - 86:
                    break
                msgs = sit.get("messages") or []
                snip = ""
                for m in reversed(msgs):
                    if m.get("text"):
                        snip = str(m["text"])
                        break
                lbl = "%s · %s" % (_style_label(sit.get("style") or "open"), _fmt_date(float(sit.get("updated") or 0)))
                d.text_box(SEMI, 9.0, MARGIN, ry + 4, W, 24, LEFT, BLACK, lbl)
                d.text_box(SANS, 8.8, MARGIN, ry + 30, W, 28, LEFT, DARK, a.fit_text(" ".join(snip.split()), SANS, 8.8, W))
                d.hline(MARGIN, DW - MARGIN, ry + row_h - 1, 1.0, LIGHT)
                d.hot_plain(HOT_RECENT0 + idx, 0, ry, DW, row_h)
                ry += row_h

        if p.get("custom"):
            kit.trash_button(d, HOT_DEL_GUIDE, DW - MARGIN - kit.TRASH_W, DH - 24 - kit.TRASH_H)

    def _launch(self, spoken: bool) -> None:
        import sitting
        if self.style == "hall":
            self.app.push(sitting.HallScreen, self.persona, spoken, self.tradition_note)
            return
        sit = self.app.store.new_sitting(
            self.persona,
            style=self.style,
            mode="spoken" if spoken else "quiet",
        )
        self.app.store.save_sitting(sit)
        cls = sitting.SpokenSitting if spoken else sitting.QuietSitting
        self.app.push(cls, self.persona, sit, self.tradition_note)

    def tap(self, hot: int, e: Ev) -> None:
        if HOT_STYLE0 <= hot < HOT_STYLE0 + len(STYLES):
            self.style = STYLES[hot - HOT_STYLE0][0]
            self.app.redraw(RD_FAST)
        elif hot == HOT_SPOKEN:
            self._launch(True)
        elif hot == HOT_QUIET:
            self._launch(False)
        elif hot == HOT_EDIT_GUIDE and self.persona.get("custom"):
            self.app.push(NewGuideScreen, self.persona)
        elif hot == HOT_DEL_GUIDE and self.persona.get("custom"):
            def do_del() -> None:
                self.app.store.delete_custom_persona(self.persona["id"])
                self.app.pop()
            kit.Confirm.ask(
                self.app, e,
                "Delete %s?" % self.persona["short"],
                "Past sittings remain in Log, but this custom guide will be removed.",
                do_del,
            )
        elif HOT_RECENT0 <= hot < HOT_RECENT0 + len(self._recent):
            import sitting
            sit = self._recent[hot - HOT_RECENT0]
            cls = sitting.SpokenSitting if sit.get("mode") == "spoken" else sitting.QuietSitting
            self.app.push(cls, self.persona, sit, self.tradition_note)


# ---- Custom Guide Creator / Editor (+ New) ---------------------------------------------------------------------------

class FieldEditScreen(kit.KitScreen):
    """Single-field text editor screen for custom guide properties."""
    name = "pray_field"

    def __init__(self, app, title: str, hint: str, value: str, single: bool, on_done: Callable[[str], None]) -> None:
        super().__init__(app)
        self.title = title
        self.hint = hint
        self.val0 = value or ""
        self.single = single
        self.on_done = on_done
        _FEDS[0] += 1
        self.ed = "prayf-%d" % _FEDS[0]
        self.app.text = self.val0

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(self.title, "Done", HOT_F_DONE)
        y = d.text_wrap(SANS, 9.8, MARGIN, HEADER_H + 18, W, 0, 0, LEFT, DARK, self.hint) + 18
        if self.single:
            h = 2.6 * self.app.line_h(SANS, 11.5)
            d.hline(MARGIN, DW - MARGIN, y - 8, 1.5, BLACK)
            d.hline(MARGIN, DW - MARGIN, y + h + 8, 1.5, BLACK)
            d.editor(self.ed, MARGIN, W, 11.5, y, y + h, y + h, kb=True, text=self.val0, page_keys=0, single=1)
        else:
            d.hline(MARGIN, DW - MARGIN, y - 8, 1.5, BLACK)
            d.editor(self.ed, MARGIN, W, 11.0, y, DH - 36, slate.KB_TOP - 18, kb=True, text=self.val0)

    def _finish(self, txt: str) -> None:
        self.on_done(txt.strip())
        self.app.pop()

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_F_DONE:
            self._finish(self.app.text or "")

    def other(self, e: Ev) -> None:
        if e.type == "enter" and self.single:
            self._finish(e.text or self.app.text or "")


class NewGuideScreen(kit.KitScreen):
    """Create or edit a custom contemplative guide (always layered on personas.BASE_LAYER)."""
    name = "pray_new"
    app: "PrayApp"

    def __init__(self, app: "PrayApp", existing: "personas.Persona | None" = None) -> None:
        super().__init__(app)
        self.pid: str = existing["id"] if existing else ""
        self.g_name: str = existing["name"] if existing else ""
        self.g_trad: str = existing["tradition"] if existing else ""
        self.g_voice_idx: int = 0
        if existing:
            for i, (vid, _lbl) in enumerate(personas.VOICES):
                if vid == existing["voice"]:
                    self.g_voice_idx = i
                    break
        self.g_prompt: str = existing["prompt"] if existing else ""
        self.g_notes: str = existing["notes"] if existing else ""

    def _row(self, d: Draw, y: float, hot: int, label: str, val: str, placeholder: str, lines: int = 1) -> float:
        h = 92.0 if lines == 1 else 132.0
        d.text_box(SEMI, 8.8, MARGIN, y + 10, W, 24, LEFT, GRAY, label.upper())
        if val:
            d.text_wrap(SANS, 10.6, MARGIN, y + 38, W - 36, lines, 0, LEFT, BLACK, val)
        else:
            d.text_wrap(SANS, 10.2, MARGIN, y + 38, W - 36, lines, 0, LEFT, GRAY, placeholder)
        d.text_box(BOLD, 12.0, DW - MARGIN - 28, y + h / 2.0 - 16, 28, 32, RIGHT, GRAY, "›")
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1.0, LIGHT)
        d.hot_plain(hot, 0, y, DW, h)
        return y + h

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Edit Guide" if self.pid else "New Guide", "Save", HOT_G_SAVE)
        y = HEADER_H + 10.0
        y = self._row(d, y, HOT_G_NAME, "Name", self.g_name, "e.g. Stoic Mentor, Quiet Confidant…", 1)
        y = self._row(d, y, HOT_G_TRAD, "Tradition or Flavor", self.g_trad, "e.g. Stoicism, Quaker silence, Daily gratitude…", 1)
        _vid, v_lbl = personas.VOICES[self.g_voice_idx]
        y = self._row(d, y, HOT_G_VOICE, "Spoken Voice (tap to cycle)", v_lbl, "", 1)
        y = self._row(d, y, HOT_G_PROMPT, "Guide Persona Prompt", self.g_prompt,
                      "Describe tone, rhythm, and questions this guide asks…", 2)
        y = self._row(d, y, HOT_G_NOTES, "Source Notes or Passages (optional)", self.g_notes,
                      "Short passages, translations, or reminders to keep in mind…", 2)

        # Ground-rule guarantee card at foot
        gy = y + 20.0
        gh = 152.0
        d.round_rect(MARGIN, gy, W, gh, 16, PALE)
        d.round_frame(MARGIN, gy, W, gh, 16, 1.5, BLACK)
        d.text_box(BOLD, 9.2, MARGIN + 18, gy + 14, W - 36, 26, LEFT, BLACK, "Shared Ground Rules Always Apply")
        d.text_wrap(
            SANS, 8.6, MARGIN + 18, gy + 44, W - 36, 4, 0, LEFT, DARK,
            "Every guide inherits Pray's immutable base layer: honest companion (never claiming deity), non-coercive, points toward real people, and steps out cleanly in crisis.",
        )

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_G_NAME:
            self.app.push(FieldEditScreen, "Guide Name", "Short name shown under the portrait card.", self.g_name, True,
                          lambda v: setattr(self, "g_name", v))
        elif hot == HOT_G_TRAD:
            self.app.push(FieldEditScreen, "Tradition", "Lineage, philosophy, or contemplative focus.", self.g_trad, True,
                          lambda v: setattr(self, "g_trad", v))
        elif hot == HOT_G_VOICE:
            self.g_voice_idx = (self.g_voice_idx + 1) % len(personas.VOICES)
            self.app.redraw(RD_FAST)
        elif hot == HOT_G_PROMPT:
            self.app.push(FieldEditScreen, "Persona Prompt", "How should this guide speak, listen, and question?",
                          self.g_prompt, False, lambda v: setattr(self, "g_prompt", v))
        elif hot == HOT_G_NOTES:
            self.app.push(FieldEditScreen, "Source Notes", "Optional passages or personal reminders for this guide.",
                          self.g_notes, False, lambda v: setattr(self, "g_notes", v))
        elif hot == HOT_G_SAVE:
            if not self.g_name.strip():
                self.app.toast("Give your guide a name first")
                return
            vid = personas.VOICES[self.g_voice_idx][0]
            self.app.store.save_custom_persona(
                self.g_name, self.g_trad, self.g_prompt, voice=vid, notes=self.g_notes, pid=self.pid
            )
            self.app.logm("pray: custom guide saved (%s)" % self.g_name)
            self.app.toast("Guide saved")
            self.app.pop()


# ---- App Class & Deep Links ------------------------------------------------------------------------------------------

class PrayApp(kit.App):
    id = "pray"
    home = Home
    store: store.PrayStore

    def setup(self) -> None:
        self.store = store.PrayStore(self.data, preview=self.preview)

    def goto(self, name: str) -> None:
        if name == "timeline":
            self.replace_top(Home, 1)
        elif name == "log":
            self.replace_top(Home, 2)
        elif name == "new":
            self.push(NewGuideScreen)
        elif name.startswith("figure:"):
            pid = name.split(":", 1)[1]
            p = self.store.get_persona(pid) or personas.BUILTINS[0]
            self.push(FigureDetail, p, "open", "")
        elif name.startswith("hall:"):
            import sitting
            pid = name.split(":", 1)[1]
            p = self.store.get_persona(pid) or personas.BUILTINS[1]
            self.push(sitting.HallScreen, p, False, "", "talk")
        elif name.startswith("practice:"):
            import sitting
            pid = name.split(":", 1)[1]
            p = self.store.get_persona(pid) or personas.BUILTINS[1]
            self.push(sitting.HallScreen, p, False, "", "practice")
        elif name.startswith("quiet:"):
            import sitting
            pid = name.split(":", 1)[1]
            p = self.store.get_persona(pid) or personas.BUILTINS[0]
            sits = self.store.list_sittings(p["id"])
            sit = sits[0] if sits else self.store.new_sitting(p, "open", "quiet")
            self.push(sitting.QuietSitting, p, sit, "")
        elif name.startswith("spoken:"):
            import sitting
            pid = name.split(":", 1)[1]
            p = self.store.get_persona(pid) or personas.BUILTINS[0]
            sits = self.store.list_sittings(p["id"])
            sit = sits[0] if sits else self.store.new_sitting(p, "open", "spoken")
            self.push(sitting.SpokenSitting, p, sit, "")


app = PrayApp()
