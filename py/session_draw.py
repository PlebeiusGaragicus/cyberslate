"""
session_draw.py — hot IDs, layout constants, and e-ink rendering for sessionkit's SessionScreen.
"""
from __future__ import annotations

import os
from typing import Any

import kit
import views
from session_store import _fmt_dur
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, KB_TOP, LEFT, LIGHT,
    MARGIN, PALE, RIGHT, SANS, SEMI, WHITE, Draw,
)


# Hot IDs for SessionScreen (kept well below kit.py's 9400+ HOT_ART_* range)
HOT_NEW = 1
HOT_VOICE = 2
HOT_DESK_EXPAND = 3
HOT_DESK_CLOSE = 4
HOT_DESK_PREV = 5
HOT_DESK_NEXT = 6
HOT_DESK_SHOW_ALL = 7
HOT_CALL_RETRY = 12
HOT_SAVED_RETRY = 13
HOT_TYPE_SEND = 14
HOT_TYPE_STOP = 15
HOT_UNSENT_SEND = 16
HOT_MODAL_CLOSE = 17
HOT_MODAL_UNDO = 18
HOT_MODAL_BG = 19
HOT_SWITCH_VOICE = 21
HOT_KEPT = 23
HOT_TTS = 25
HOT_START0 = 980  # an empty chat's starter chips (980..991)
HOT_Q0 = 860      # a question's bubble (860..919): hold it to edit or delete it
HOT_VER0 = 920    # its versions' ‹ › (920..979)
HOT_BANNER = 24
HOT_LINK0 = 800   # an answer's links (800..859)

# Inline visual pills (200..259), offline audio bubbles (300..459), tappable saved cards (500..559), inline proposals (600..759)
HOT_VIS_ROW0 = 200
HOT_AUDIO_PLAY0 = 300
HOT_AUDIO_BODY0 = 400
HOT_SAVED0 = 500
HOT_PROP_YES0 = 600
HOT_PROP_NO0 = 700

# An approved proposal's pill, by what Calendar was handed
PROP_DONE = {
    "todo_add": "Added to-do",
    "todo_edit": "Updated to-do",
    "todo_delete": "Removed to-do",
    "cal_add": "Added event",
    "cal_edit": "Updated event",
    "cal_delete": "Removed event",
}

# Hot IDs for FilesScreen & DocScreen
HOT_ARCHIVE_TOGGLE = 20
HOT_TAB0 = 22
HOT_FILE_ROW0 = 100
HOT_TALK_DOC = 30

LINE_PT = 9.0
BUB_PX = 16.0
BUB_PY = 10.0
TAIL_H = 16.0
GPAD = 12.0
SEND_W = 148.0


class _SessionDrawMixin:
    """E-ink screen rendering for SessionScreen (header voice pill, Desk, transcript, proposals, modals, footer)."""

    def _draw_voice_btn(self: Any, d: Draw) -> None:
        """Native speaking-head + ▾ voice/speed selector right next to the title (matches Agent & Academy)."""
        self.vx = 76.0 + self.a.text_w(SEMI, 15.0, self.title) + 12.0
        x = self.vx
        y = (HEADER_H - kit.TTS_S) / 2.0 - 1.0
        w_tot = kit.TTS_S + kit.TTS_CARET
        on = self.mode == "voice" or self.read_aloud()   # (typed: the head is read aloud's switch, black when on)
        fg = WHITE if on else BLACK
        d.round_rect(x, y, w_tot, kit.TTS_S, 16, BLACK if on else WHITE)
        if not on: d.round_frame(x, y, w_tot, kit.TTS_S, 16, 2.5, BLACK)
        d.line(x + kit.TTS_S, y + 14, x + kit.TTS_S, y + kit.TTS_S - 14, 1.5, GRAY)
        cx = x + kit.TTS_S + kit.TTS_CARET / 2.0 - 2.0
        cy = y + kit.TTS_S / 2.0 + 3.0
        d.polygon([cx - 9, cy - 5, cx + 9, cy - 5, cx, cy + 6], fg)
        d.glyph("speaking_head", x + kit.TTS_S / 2.0, y + kit.TTS_S / 2.0, kit.TTS_S * 0.66, fg)
        if self.mode == "voice": d.hot(HOT_VOICE, x, y, w_tot, kit.TTS_S, 16)
        else:
            d.hot(HOT_TTS, x, y, kit.TTS_S, kit.TTS_S, 16)
            d.hot(HOT_VOICE, x + kit.TTS_S, y, kit.TTS_CARET, kit.TTS_S, 16)

    def draw(self: Any, d: Draw) -> None:
        if self.detail_modal:
            self._draw_detail_modal(d, self.detail_modal)
            return
        d.fill_rect(0, 0, DW, DH, WHITE)
        d.header_n(self.title, ([("+", HOT_NEW)] if self.new_button else []) + ([("…", HOT_KEPT)] if self.kept_list else []) + self.header_extra())
        if not self.a.standby: self._draw_voice_btn(d)   # (in standby nothing that looks touchable is drawn)

        w = DW - 2 * MARGIN
        y = HEADER_H + 10.0
        on_net = self._is_online()
        if not on_net:
            d.fill_rect(0, HEADER_H, DW, 40.0, PALE)
            d.hline(0, DW, HEADER_H + 40.0, 1.0, LIGHT)
            banner = "No Wi-Fi · Audio saves until connected" if self.mode == "voice" else "No Wi-Fi · Messages queue until connected"
            d.text_box(SEMI, 8.5, MARGIN, HEADER_H, w, 40.0, CENTRE, DARK, banner)
            y = HEADER_H + 40.0 + 10.0
        about = self.banner()
        if about:   # what the session is about, and the way to it
            by, word = y - 10.0, about[1]
            bw = (self.a.text_w(SEMI, 8.5, word) + 36.0) if word else 0.0
            d.text_box(SEMI, 9.0, MARGIN, by, w - bw - (14.0 if word else 0.0), 52.0, LEFT, BLACK, about[0])
            if word:
                d.round_frame(DW - MARGIN - bw, by + 6.0, bw, 40.0, 14, 1.5, BLACK)
                d.text_box(SEMI, 8.5, DW - MARGIN - bw, by + 6.0, bw, 40.0, CENTRE, BLACK, word)
                d.hot_shape(HOT_BANNER, DW - MARGIN - bw - 8, by, bw + 16, 52.0, DW - MARGIN - bw, by + 6.0, bw, 40.0, 14)
            d.hline(0, DW, by + 52.0, 1.0, LIGHT)
            y = by + 52.0 + 10.0

        if self.note:
            d.text_wrap(SANS, 8.5, MARGIN, y, w, 2, 0, LEFT, BLACK, self.note)
            y += 38.0

        # Footer geometry (unified kit.VoiceDock in voice mode: zero layout jump across all 3 states)
        if self.mode == "voice":
            footer_top = kit.DOCK_TOP
        else:
            box_h = 84.0
            bot_y = (KB_TOP - 8.0) if self.kb_up else (DH - 20.0)
            ed_y = bot_y - box_h
            footer_top = ed_y - 10.0

        # The saved-audio banner only when online (e.g. Studio temporarily unreachable) and no inline audio bubble is shown
        if self.saved_cnt > 0 and on_net and not self._has_pending_audio() and footer_top - y > 160:
            sh = 74.0
            scy = footer_top - sh - 6.0
            self._draw_saved_audio_card(d, MARGIN, scy, w, sh)
            footer_top = scy - 6.0

        # Multi-Visual Desk Pane (OpenUI charts/tables ONLY — never raw Markdown notes)
        self.desk_rect = (0.0, 0.0, 0.0, 0.0)
        self.desk_max_off = 0.0
        if self.active_vis is not None and 0 <= self.active_vis < len(self.visuals) and footer_top - y > 180:
            avail = footer_top - y
            bar_h = 46.0
            if self.desk_full:
                desk_h = avail
            else:
                max_split = avail * 0.56
                if avail - max_split < 150 and avail > 280:
                    max_split = avail - 150
                desk_h = max(160.0, max_split)
            self._draw_desk(d, MARGIN, y, w, desk_h, bar_h)
            y += desk_h + 10.0
            if self.desk_full:
                self.tx_top = self.tx_bot = self.scroll_max = 0.0
                self._draw_footer(d, w)
                if self.voice_card_open:
                    kit.voice_card(d, self.a, self.vx + kit.TTS_S + kit.TTS_CARET / 2.0)
                return
        elif self.visuals and footer_top - y > 100:
            # Visuals hidden: compact 1-tap bar to bring back all visuals
            n_vis = len(self.visuals)
            lbl = "1 visual hidden · Show" if n_vis == 1 else f"{n_vis} visuals hidden · Show"
            bh = 44.0
            pw = min(w, self.a.text_w(SEMI, 8.5, lbl) + 36.0)
            d.round_rect(MARGIN, y, pw, bh, 14, WHITE)
            d.round_frame(MARGIN, y, pw, bh, 14, 1.5, BLACK)
            d.text_box(SEMI, 8.5, MARGIN + 16, y, pw - 32, bh, LEFT, BLACK, lbl)
            d.hot_shape(HOT_DESK_SHOW_ALL, MARGIN - 6, y - 6, pw + 12, bh + 12, MARGIN, y, pw, bh, 14)
            y += bh + 10.0

        # Live transcript band
        self.tx_top, self.tx_bot = y, footer_top
        self._draw_transcript(d, MARGIN, y, w, footer_top - y)
        self._draw_footer(d, w)
        if self.voice_card_open:
            kit.voice_card(d, self.a, self.vx + kit.TTS_S + kit.TTS_CARET / 2.0)

    def _draw_tool_icon(self: Any, d: Draw, icon: str, cx: float, cy: float) -> None:
        """Crisp 14x14 vector mini-icon for inline tool-activity pills."""
        if icon == "search":
            d.ring(cx - 1.5, cy - 1.5, 4.5, 1.6, DARK)
            d.line(cx + 1.8, cy + 1.8, cx + 6.0, cy + 6.0, 1.8, DARK)
        elif icon == "cal":
            d.round_frame(cx - 6.0, cy - 5.5, 12.0, 11.5, 2.0, 1.5, DARK)
            d.fill_rect(cx - 6.0, cy - 5.5, 12.0, 3.5, DARK)
            d.disc(cx - 2.2, cy + 2.0, 1.3, DARK)
            d.disc(cx + 2.2, cy + 2.0, 1.3, DARK)
        elif icon == "ticket":
            d.round_frame(cx - 6.5, cy - 4.5, 13.0, 9.0, 2.0, 1.5, DARK)
            d.hline(cx - 3.0, cx + 3.5, cy - 1.2, 1.3, DARK)
            d.hline(cx - 3.0, cx + 1.5, cy + 1.8, 1.3, DARK)
        else:   # doc / note
            d.round_frame(cx - 5.0, cy - 6.0, 10.0, 12.0, 1.8, 1.5, DARK)
            d.hline(cx - 2.5, cx + 2.5, cy - 1.8, 1.3, DARK)
            d.hline(cx - 2.5, cx + 2.5, cy + 1.8, 1.3, DARK)

    def _proposal_card_h(self: Any, w: float, prop: dict[str, Any]) -> float:
        title = str(prop.get("title") or "")
        when = str(prop.get("when") or "")
        details = str(prop.get("details") or "").strip()
        iw = w - 36.0
        n_title = min(2, max(1, self.a.text_lines(SEMI, 10.5, iw, title)))
        h = 12.0 + 26.0 + n_title * self.a.line_h(SEMI, 10.5)
        if when:
            h += 26.0
        if details:
            n_det = min(4, max(1, self.a.text_lines(SANS, 8.5, iw, details)))
            h += 6.0 + n_det * self.a.line_h(SANS, 8.5)
        return h + 14.0 + 48.0 + 14.0

    def _draw_inline_proposal(
        self: Any, d: Draw, x: float, y: float, w: float, card_h: float,
        prop: dict[str, Any], yes_hot: int, no_hot: int,
        clip_top: float, clip_bot: float,
    ) -> None:
        d.round_rect(x + 3, y + 4, w, card_h, 14, LIGHT)
        d.round_rect(x, y, w, card_h, 14, PALE if prop.get("card_kind") == "todo" else WHITE)
        d.round_frame(x, y, w, card_h, 14, 2.2, BLACK)
        iw = w - 36.0
        cy = y + 12.0
        d.text_box(SEMI, 8.5, x + 18, cy, iw, 24, LEFT, DARK, str(prop.get("head") or "Approve change?"))
        cy += 26.0
        title = str(prop.get("title") or "")
        n_title = min(2, max(1, self.a.text_lines(SEMI, 10.5, iw, title)))
        d.text_wrap(SEMI, 10.5, x + 18, cy, iw, 2, 0, LEFT, BLACK, title)
        cy += n_title * self.a.line_h(SEMI, 10.5)
        when = str(prop.get("when") or "")
        if when:
            d.text_box(SEMI, 8.5, x + 18, cy, iw, 24, LEFT, DARK, when)
            cy += 26.0
        details = str(prop.get("details") or "").strip()
        if details:
            cy += 6.0
            d.text_wrap(SANS, 8.5, x + 18, cy, iw, 4, 0, LEFT, DARK, details)
        bw = (w - 50.0) / 2.0
        by = y + card_h - 62.0
        no_lbl = str(prop.get("no") or "Dismiss")
        yes_lbl = str(prop.get("yes") or "Approve")
        if yes_hot and by >= clip_top - 4.0 and by + 48.0 <= clip_bot + 4.0:
            d.small_button(no_hot, x + 18.0, by, bw, 48.0, no_lbl, 0)
            d.small_button(yes_hot, x + 32.0 + bw, by, bw, 48.0, yes_lbl, 1)
        else:
            d.round_rect(x + 18.0, by, bw, 48.0, 12, WHITE)
            d.round_frame(x + 18.0, by, bw, 48.0, 12, 2.0, BLACK)
            d.text_box(SEMI, 9.0, x + 18.0, by, bw, 48.0, CENTRE, BLACK, no_lbl)
            d.round_rect(x + 32.0 + bw, by, bw, 48.0, 12, BLACK)
            d.text_box(SEMI, 9.0, x + 32.0 + bw, by, bw, 48.0, CENTRE, WHITE, yes_lbl)

    def _draw_detail_modal(self: Any, d: Draw, m: dict[str, Any]) -> None:
        """Popup detail card for tapping a ticket, to-do, calendar event, or note pill, over the screen blurred."""
        d.backdrop()
        d.hot_plain(HOT_MODAL_BG, 0, 0, DW, DH)
        cw = DW - 2 * MARGIN - 24.0
        cx = (DW - cw) / 2.0
        iw = cw - 44.0
        title = str(m.get("title") or "")
        sub = str(m.get("sub") or "")
        body = str(m.get("body") or "").strip()
        n_t = min(3, max(1, self.a.text_lines(SEMI, 11.5, iw, title))) if title else 0
        lh_t = self.a.line_h(SEMI, 11.5)
        n_b = min(11, max(1, self.a.text_lines(SANS, 9.0, iw, body))) if body else 0
        lh_b = self.a.line_h(SANS, 9.0)
        ch = 24.0 + 28.0 + n_t * lh_t + (28.0 if sub else 0.0) + (14.0 + n_b * lh_b if body else 0.0) + 24.0 + 54.0 + 22.0
        ch = min(DH - 160.0, max(230.0, ch))
        cy = (DH - ch) / 2.0
        d.round_rect(cx, cy, cw, ch, 24, WHITE)
        d.round_frame(cx, cy, cw, ch, 24, 3.0, BLACK)
        ty = cy + 20.0
        d.text_box(SEMI, 8.5, cx + 22, ty, iw, 26, LEFT, DARK, str(m.get("head") or "Details"))
        ty += 28.0
        if title:
            d.text_wrap(SEMI, 11.5, cx + 22, ty, iw, 3, 0, LEFT, BLACK, title)
            ty += n_t * lh_t + 4.0
        if sub:
            d.text_box(SANS, 8.5, cx + 22, ty, iw, 24, LEFT, GRAY, sub)
            ty += 28.0
        if body:
            d.hline(cx + 22, cx + cw - 22, ty + 2, 1.0, LIGHT)
            ty += 12.0
            max_lines = max(2, int((cy + ch - 82.0 - ty) / max(12.0, lh_b)))
            d.text_wrap(SANS, 9.0, cx + 22, ty, iw, min(11, max_lines), 0, LEFT, BLACK, body)
        by = cy + ch - 74.0
        undo_lbl = str(m.get("undo_label") or "")
        if undo_lbl:
            bw = (cw - 58.0) / 2.0
            d.small_button(HOT_MODAL_CLOSE, cx + 22.0, by, bw, 52.0, "Close", 0)
            d.small_button(HOT_MODAL_UNDO, cx + 36.0 + bw, by, bw, 52.0, undo_lbl, 1)
        else:
            d.small_button(HOT_MODAL_CLOSE, cx + 22.0, by, cw - 44.0, 52.0, "Close", 1)

    def _draw_saved_audio_card(self: Any, d: Draw, x: float, y: float, w: float, h: float) -> None:
        on_net = self.a.wifi()[1] or self.a.piggyback()
        d.round_rect(x, y, w, h, 16, PALE)
        d.round_frame(x, y, w, h, 16, 2.0, BLACK)
        gx = x + 24.0
        gmid = y + h / 2.0
        for b, bh in enumerate((10.0, 22.0, 32.0, 18.0, 12.0)):
            d.round_rect(gx + b * 9.0, gmid - bh / 2.0, 5.0, bh, 2.5, BLACK)
        secs = max(1, self.saved_secs)
        msg = (
            f"Audio saved ({secs} s) · Tap to transcribe now"
            if on_net else
            f"Wi-Fi lost · Audio saved ({secs} s), will resume when back"
        )
        d.text_wrap(SEMI, 8.5, x + 82.0, y + 15.0, w - 98.0, 2, 0, LEFT, BLACK, msg)
        d.hot(HOT_SAVED_RETRY, x, y, w, h, 16)

    def _draw_desk(self: Any, d: Draw, x: float, y: float, w: float, h: float, bar_h: float) -> None:
        assert self.active_vis is not None
        vis = self.visuals[self.active_vis]
        n_vis = len(self.visuals)
        d.round_rect(x, y, w, h, 16, WHITE)
        d.round_frame(x, y, w, h, 16, 2.5, BLACK)

        ch = 34.0
        cy = y + (bar_h - ch) / 2.0
        cw = 74.0
        cx = x + w - cw - 10.0
        d.round_rect(cx, cy, cw, ch, 10, WHITE)
        d.round_frame(cx, cy, cw, ch, 10, 1.5, BLACK)
        d.text_box(SEMI, 8.0, cx, cy, cw, ch, CENTRE, BLACK, "Hide")
        d.hot_shape(HOT_DESK_CLOSE, cx - 6, cy - 6, cw + 12, ch + 12, cx, cy, cw, ch, 10)

        ew = 92.0
        ex = cx - ew - 8.0
        d.round_rect(ex, cy, ew, ch, 10, WHITE)
        d.round_frame(ex, cy, ew, ch, 10, 1.5, BLACK)
        d.text_box(SEMI, 8.0, ex, cy, ew, ch, CENTRE, BLACK, "Split" if self.desk_full else "Expand")
        d.hot_shape(HOT_DESK_EXPAND, ex - 6, cy - 6, ew + 12, ch + 12, ex, cy, ew, ch, 10)

        title_right = ex - 10.0
        if n_vis > 1:
            nw = 36.0
            nx = ex - nw - 8.0
            px = nx - nw - 6.0
            has_prev = self.active_vis > 0
            has_next = self.active_vis + 1 < n_vis
            d.round_rect(px, cy, nw, ch, 10, WHITE)
            d.round_frame(px, cy, nw, ch, 10, 1.5, BLACK if has_prev else LIGHT)
            d.text_box(SEMI, 10.0, px, cy, nw, ch, CENTRE, BLACK if has_prev else GRAY, "‹")
            if has_prev:
                d.hot_shape(HOT_DESK_PREV, px - 6, cy - 6, nw + 12, ch + 12, px, cy, nw, ch, 10)
            d.round_rect(nx, cy, nw, ch, 10, WHITE)
            d.round_frame(nx, cy, nw, ch, 10, 1.5, BLACK if has_next else LIGHT)
            d.text_box(SEMI, 10.0, nx, cy, nw, ch, CENTRE, BLACK if has_next else GRAY, "›")
            if has_next:
                d.hot_shape(HOT_DESK_NEXT, nx - 6, cy - 6, nw + 12, ch + 12, nx, cy, nw, ch, 10)
            title_right = px - 8.0

        title = str(vis.get("title") or "Visual")
        if n_vis > 1:
            title = f"{title} ({self.active_vis + 1}/{n_vis})"
        d.text_box(SEMI, 9.0, x + 16, y, max(60.0, title_right - (x + 16)), bar_h, LEFT, BLACK, title)
        d.hline(x + 10, x + w - 10, y + bar_h, 1, LIGHT)

        vy = y + bar_h + 6.0
        vh = h - bar_h - 14.0
        vw = w - 28.0
        self.desk_rect = (x, vy, w, vh)

        page = views.parse(str(vis.get("view_src", "")))
        if page.root is not None:
            ch_tot = page.height(self.a, vw)
            self.desk_max_off = max(0.0, ch_tot - vh)
            self.desk_off = max(0.0, min(self.desk_off, self.desk_max_off))
            with d.clip(x + 6, vy, w - 12, vh):
                page.draw(d, x + 14, vy - self.desk_off, vw, 1000)

        if self.desk_max_off > 4 and vh > 40:
            sh = max(28.0, vh * vh / (vh + self.desk_max_off))
            sby = vy + (vh - sh) * (self.desk_off / self.desk_max_off)
            d.round_rect(x + w - 9, vy, 4, vh, 2, LIGHT)
            d.round_rect(x + w - 9, sby, 4, sh, 2, GRAY)

    def _draw_transcript(self: Any, d: Draw, x: float, y: float, w: float, view_h: float) -> None:
        self.q_hot_map = {}
        self.ver_hot_map = {}
        self.vis_hot_map = {}
        self.audio_play_map = {}
        self.audio_body_map = {}
        self.saved_hot_map = {}
        self.prop_yes_map = {}
        self.prop_no_map = {}
        if view_h < 30:
            return
        rows = [(idx, dict(r)) for idx, r in enumerate(self.turns)]
        if self.live_partial:
            p_lk, p_tl = kit.split_live_partial(self.live_partial)
            tail_disp = f"{p_tl}…" if p_tl else ""
            if self.draft_open and rows and rows[-1][1].get("role") == "user" and not rows[-1][1].get("pending"):
                if p_lk:
                    rows[-1][1]["text"] = f"{rows[-1][1]['text']} {p_lk}".strip()
                if tail_disp:
                    rows[-1][1]["tail"] = tail_disp
            else:
                rows.append((-1, {"role": "user", "text": p_lk, "tail": tail_disp}))
        if self.live_reply:
            rows.append((-1, {"role": "assistant", "text": self.live_reply}))
        elif self.active_turn or self.call_state == "thinking" or self.send_pending:
            rows.append((-1, {"role": "note", "text": f"{self.tool_status}…" if self.tool_status else "Thinking…"}))
        elif self.mode == "text" and self._unsent_texts():
            rows.append((-1, {"role": "unsent_action", "text": ""}))

        on_net = self._is_online()
        if not rows:
            self.starter_map = {}
            self.scroll_max = 0.0
            if self.draw_empty(d, x, y, w, view_h):
                return
            if self.mode == "voice":
                prompt = (
                    self.hint_voice
                    if on_net
                    else "Speak naturally — your voice saves here until Wi-Fi returns."
                )
            else:
                prompt = (
                    self.hint_typed
                    if on_net
                    else "No headset connected — type anything to queue it until Wi-Fi returns."
                )
            py = d.text_wrap(SANS, 9.5, x + 20, y + 24, w - 40, 4, 0, CENTRE, DARK, prompt) + 24
            cx = x
            for k, (lbl, ask) in enumerate(self.starters()[:12]):   # (chips: a tap puts its question in the box, or says it in a call)
                cw = self.a.text_w(SEMI, 9.0, lbl) + 40
                if cx + cw > x + w: cx, py = x, py + 66
                if py + 56 > y + view_h: break
                d.round_frame(cx, py, cw, 54, 27, 2, BLACK)
                d.text_box(SEMI, 9.0, cx, py, cw, 54, CENTRE, BLACK, lbl)
                d.hot(HOT_START0 + k, cx, py, cw, 54, 27)
                self.starter_map[HOT_START0 + k] = ask
                cx += cw + 12
            return

        heights: list[float] = []
        for _, r in rows:
            role, txt = r.get("role", "assistant"), str(r.get("text", ""))
            if role == "user" and r.get("pending") and r.get("audio"):
                h = 84.0 + TAIL_H + 16.0
            elif role == "user":
                tw = w * 0.92 - 2 * BUB_PX
                btail = str(r.get("tail", ""))
                if btail and txt:
                    n_ln = max(1, len(kit.live_text_lines(self.a, SANS, LINE_PT, tw, txt, btail)))
                elif btail:
                    n_ln = self.a.text_lines(SANS, LINE_PT, tw, btail)
                else:
                    n_ln = self.a.text_lines(SANS, LINE_PT, tw, txt)
                h = n_ln * self.a.line_h(SANS, LINE_PT) + 2 * BUB_PY + TAIL_H + 16
            elif role == "unsent_action":
                h = 58.0
            elif role == "tool":
                h = 38.0
            elif role == "saved":
                h = 46.0
            elif role == "proposal":
                pst = r.get("state", "pending")
                if pst == "pending":
                    h = self._proposal_card_h(w, r.get("prop") or {}) + 16.0
                elif pst == "approved":
                    h = 46.0
                else:
                    h = 34.0
            elif role == "visual":
                h = 56.0
            elif role == "note":
                h = self.a.text_lines(SANS, 8.5, w, txt) * self.a.line_h(SANS, 8.5) + 14
            else:
                indent = 18.0 if r.get("after_tool") else 0.0
                top_pad = 6.0 if r.get("after_tool") else 0.0
                h = self.a.rich_h(w - indent, self.link_text(txt), pt=LINE_PT) + 18.0 + top_pad
            heights.append(h)

        total = sum(heights) + 8
        self.scroll_max = max(0.0, total - view_h)
        if self.follow:
            self.scroll_off = self.scroll_max
        else:
            self.scroll_off = max(0.0, min(self.scroll_off, self.scroll_max))

        ly = y + 4 - self.scroll_off
        vis_hot_n = 0
        aud_hot_n = 0
        saved_hot_n = 0
        prop_hot_n = 0
        self.link_map = {}
        with d.clip(0, y, DW, view_h):
            for (tidx, r), h in zip(rows, heights):
                if ly + h > y - 4 and ly < y + view_h:
                    role, txt = r.get("role", "assistant"), str(r.get("text", ""))
                    if role == "user" and r.get("pending") and r.get("audio"):
                        fname = os.path.basename(str(r.get("audio") or ""))
                        secs = max(1, int(r.get("secs") or 1))
                        bh = 84.0
                        bw = min(w * 0.92, 468.0)
                        bx = x + w - bw
                        d.bubble(bx, ly, bw, bh, 20)
                        pcx, pcy, pr = bx + 42.0, ly + bh / 2.0, 23.0
                        is_play = self.playing_audio == fname
                        d.disc(pcx, pcy, pr, BLACK if is_play else WHITE)
                        d.ring(pcx, pcy, pr, 2.5, BLACK)
                        if is_play:
                            d.fill_rect(pcx - 7.5, pcy - 9.0, 5.0, 18.0, WHITE)
                            d.fill_rect(pcx + 2.5, pcy - 9.0, 5.0, 18.0, WHITE)
                        else:
                            d.polygon([pcx - 5.5, pcy - 9.5, pcx + 10.5, pcy, pcx - 5.5, pcy + 9.5], BLACK)
                        gx, gmid = bx + 80.0, ly + 29.0
                        for bi, bar_h in enumerate((10.0, 19.0, 27.0, 15.0, 24.0, 17.0, 11.0)):
                            d.round_rect(gx + bi * 8.0, gmid - bar_h / 2.0, 4.5, bar_h, 2.2, BLACK)
                        d.text_box(SEMI, 10.0, gx + 68.0, ly + 12.0, bw - 166.0, 34.0, LEFT, BLACK, _fmt_dur(secs))
                        sub = (
                            "Playing…" if is_play
                            else "Transcribing…" if fname in self.a._transcribing
                            else "Audio saved · tap to transcribe" if on_net
                            else "Audio saved · syncs on Wi-Fi"
                        )
                        d.text_box(SANS, 8.0, bx + 80.0, ly + 47.0, bw - 98.0, 28.0, LEFT, DARK, sub)
                        if aud_hot_n < 60 and ly >= y - 10 and ly + bh <= y + view_h + 10:
                            pid = HOT_AUDIO_PLAY0 + aud_hot_n
                            bid = HOT_AUDIO_BODY0 + aud_hot_n
                            self.audio_play_map[pid] = fname
                            self.audio_body_map[bid] = fname
                            d.hot_shape(pid, bx + 10.0, ly + 10.0, 64.0, bh - 20.0, pcx - pr, pcy - pr, pr * 2, pr * 2, pr)
                            d.hot_shape(bid, bx + 76.0, ly + 6.0, bw - 82.0, bh - 12.0, bx, ly, bw, bh, 20)
                            aud_hot_n += 1
                    elif role == "user":
                        tw = w * 0.92 - 2 * BUB_PX
                        btail = str(r.get("tail", ""))
                        full_u = " ".join(p for p in (txt, btail) if p)
                        one = self.a.text_w(SANS, LINE_PT, full_u)
                        bw = max(68.0, min(one, tw) + 2 * BUB_PX)
                        bx = x + w - bw
                        d.bubble(bx, ly, bw, h - 16 - TAIL_H, 20)
                        lh_u = self.a.line_h(SANS, LINE_PT)
                        if r.get("placeholder"):
                            d.text_wrap(SANS, LINE_PT, bx + BUB_PX, ly + BUB_PY, bw - 2 * BUB_PX + 2, 0, 0, LEFT, GRAY, txt)
                        else:
                            kit.draw_live_text(d, self.a, SANS, LINE_PT, bx + BUB_PX, ly + BUB_PY, bw - 2 * BUB_PX, lh_u, txt, btail)
                        bh_u = h - 16 - TAIL_H
                        if tidx >= 0 and not r.get("placeholder") and not r.get("pending") and len(self.q_hot_map) < 60 and ly >= y - 4 and ly + bh_u <= y + view_h + 4:
                            qid = HOT_Q0 + len(self.q_hot_map)   # (held: Edit or Delete)
                            self.q_hot_map[qid] = tidx
                            d.hot(qid, bx, ly, bw, bh_u, 20)
                        vs = self.versions.get(str(tidx)) if tidx >= 0 else None
                        if vs and len(vs.get("list") or []) > 1 and bx - x > 150 and len(self.ver_hot_map) < 58:   # ‹ 1/2 ›: its versions
                            vy, lbl = ly + bh_u / 2.0 - 22, "%d/%d" % (vs["cur"] + 1, len(vs["list"]))
                            vx0 = bx - 150
                            d.text_box(SEMI, 9.0, vx0, vy, 140, 44, CENTRE, DARK, lbl)
                            for k, (sx, step, ch) in enumerate(((vx0, -1, "‹"), (vx0 + 100, 1, "›"))):
                                vid = HOT_VER0 + len(self.ver_hot_map)
                                self.ver_hot_map[vid] = (tidx, step)
                                d.text_box(BOLD, 13.0, sx, vy - 2, 40, 44, CENTRE, BLACK if 0 <= vs["cur"] + step < len(vs["list"]) else LIGHT, ch)
                                d.hot(vid, sx - 6, vy - 8, 52, 60, 12)
                    elif role == "unsent_action":
                        sh = 46.0
                        if on_net:
                            sw = 188.0
                            sx = x + w - sw
                            d.small_button(HOT_UNSENT_SEND, sx, ly + 2, sw, sh, "Send now ›", 1)
                        else:
                            d.text_box(SANS, 8.5, x, ly + 2, w, sh, RIGHT, GRAY, "Queued · waiting for Wi-Fi")
                    elif role == "tool":
                        ph = 30.0
                        pw = min(w, self.a.text_w(SANS, 8.0, txt) + 46.0)
                        d.round_rect(x, ly + 2, pw, ph, 15, WHITE)
                        d.round_frame(x, ly + 2, pw, ph, 15, 1.2, LIGHT)
                        self._draw_tool_icon(d, str(r.get("icon") or "doc"), x + 18.0, ly + 2 + ph / 2.0)
                        d.text_box(SANS, 8.0, x + 32.0, ly + 2, pw - 44.0, ph, LEFT, DARK, txt)
                    elif role == "saved" or (role == "proposal" and r.get("state") == "approved"):
                        meta = r.get("meta") or {}
                        reverted = bool(meta.get("reverted"))
                        if role == "proposal":
                            pr = r.get("prop") or {}
                            _pk = PROP_DONE.get(str((pr.get("inbox") or {}).get("kind") or pr.get("kind") or ""), "Approved")
                            _pt = str(pr.get("title") or "").strip()
                            base_txt = f"{_pk} · {_pt}" if _pt else str(pr.get("done") or _pk)
                            if not meta:
                                meta = {"kind": "proposal", "proposal": pr}
                        else:
                            base_txt = txt
                        tappable = bool(meta) and tidx >= 0
                        prefix = "↩  Reverted · " if reverted else "✓  "
                        suffix = "  ›" if tappable else ""
                        # Trim long pill labels cleanly so the trailing › chevron is never clipped off
                        max_tw = w - 30.0
                        lbl = f"{prefix}{base_txt}{suffix}"
                        if tappable and self.a.text_w(SEMI, 8.0, lbl) > max_tw:
                            trimmed = base_txt
                            while len(trimmed) > 8 and self.a.text_w(SEMI, 8.0, f"{prefix}{trimmed}…{suffix}") > max_tw:
                                trimmed = trimmed[:-2].rstrip()
                            lbl = f"{prefix}{trimmed}…{suffix}"
                        ph = 36.0
                        pw = min(w, self.a.text_w(SEMI, 8.0, lbl) + 30.0)
                        d.round_rect(x, ly + 2, pw, ph, 16, WHITE if reverted else PALE)
                        d.round_frame(x, ly + 2, pw, ph, 16, 1.5 if tappable else 1.0, DARK if (tappable and not reverted) else LIGHT)
                        d.text_box(SEMI, 8.0, x + 15, ly + 2, pw - 30, ph, LEFT, GRAY if reverted else BLACK if tappable else DARK, lbl)
                        if tappable and saved_hot_n < 60 and ly + 2 >= y - 4 and ly + 2 + ph <= y + view_h + 4:
                            hid = HOT_SAVED0 + saved_hot_n
                            self.saved_hot_map[hid] = tidx
                            d.hot(hid, x, ly + 2, pw, ph, 16)
                            saved_hot_n += 1
                    elif role == "proposal":
                        pst = r.get("state", "pending")
                        pr = r.get("prop") or {}
                        if pst == "pending":
                            ch = h - 16.0
                            pid = str(r.get("prop_id") or "")
                            if prop_hot_n < 60 and pid:
                                yh = HOT_PROP_YES0 + prop_hot_n
                                nh = HOT_PROP_NO0 + prop_hot_n
                                self.prop_yes_map[yh] = pid
                                self.prop_no_map[nh] = pid
                                prop_hot_n += 1
                            else:   # (no way to say which card a tap is for: its buttons drawn, not live)
                                yh = nh = 0
                            self._draw_inline_proposal(d, x, ly + 4.0, w, ch, pr, yh, nh, y, y + view_h)
                        else:
                            d.text_box(SANS, 8.0, x + 6, ly + 2, w - 12, 26, LEFT, GRAY, f"Dismissed · {pr.get('title', 'proposal')}")
                    elif role == "visual":
                        vidx = int(r.get("vis_idx", -1))
                        active = self.active_vis == vidx
                        vtitle = str(r.get("title") or "Visual")[:34]
                        lbl = f"{vtitle} · Showing · Hide" if active else f"{vtitle} · Show"
                        ph = 44.0
                        pw = min(w, self.a.text_w(SEMI, 8.5, lbl) + 36.0)
                        d.round_rect(x, ly + 2, pw, ph, 14, PALE if active else WHITE)
                        d.round_frame(x, ly + 2, pw, ph, 14, 1.5, GRAY if active else BLACK)
                        d.text_box(SEMI, 8.5, x + 16, ly + 2, pw - 32, ph, LEFT, DARK if active else BLACK, lbl)
                        if vis_hot_n < 60 and 0 <= vidx < len(self.visuals) and ly + 2 >= y and ly + 2 + ph <= y + view_h:
                            hid = HOT_VIS_ROW0 + vis_hot_n
                            self.vis_hot_map[hid] = vidx
                            d.hot(hid, x, ly + 2, pw, ph, 14)
                            vis_hot_n += 1
                    elif role == "note":
                        d.text_wrap(SANS, 8.5, x, ly, w, 0, 0, LEFT, GRAY, txt)
                    else:
                        shown = self.link_text(txt)
                        rx, ry, rw = (x + 18.0, ly + 6.0, w - 18.0) if r.get("after_tool") else (x, ly, w)
                        if r.get("after_tool"):
                            lh_a = self.a.line_h(SANS, LINE_PT)
                            d.disc(x + 6.0, ly + 6.0 + lh_a * 0.48, 3.5, DARK)
                        d.rich(rx, ry, rw, shown, pt=LINE_PT)
                        if shown is not txt and tidx >= 0:   # (its links: a tap on one is on_link(address))
                            for lx, lyy, lw, lh, addr in self.a.rich_links(rw, shown, LINE_PT):
                                if len(self.link_map) < 60 and ry + lyy >= y and ry + lyy + lh <= y + view_h:
                                    hid = HOT_LINK0 + len(self.link_map)
                                    self.link_map[hid] = addr
                                    d.hot(hid, rx + lx - 4, ry + lyy - 4, lw + 8, lh + 8, 6)
                ly += h

        if self.scroll_max > 4 and view_h > 40:
            sh = max(28.0, view_h * view_h / total)
            sby = y + (view_h - sh) * (self.scroll_off / self.scroll_max)
            d.round_rect(DW - 12, y, 4, view_h, 2, LIGHT)
            d.round_rect(DW - 12, sby, 4, sh, 2, GRAY)

    def _draw_footer(self: Any, d: Draw, w: float) -> None:
        on_net = self._is_online()
        if self.mode == "voice":
            in_call = self.call_state != "off"
            if in_call:
                dock_en = self.call_state not in ("starting", "ending")
                status = (
                    "Connecting…" if self.call_state == "starting"
                    else "Recording" if (self.dock.holding or (self.dock.continuous and self.call_state == "hearing"))
                    else "Thinking…" if (self.call_state == "thinking" or self.send_pending)
                    else "Writing out…" if self.pieces_out > 0
                    else "Speaking" if self.call_state == "speaking"
                    else "Ending…" if self.call_state == "ending"
                    else "Recording" if self.dock.continuous
                    else "Paused"
                )
                offline_cont = (not on_net) and self.dock.continuous
                self.dock.draw(
                    d,
                    enabled=dock_en,
                    status=status,
                    action_label="Done" if offline_cont else "Send",
                    action_enabled=dock_en if offline_cont else self._can_send_voice(),
                    action_primary=not offline_cont,
                    done_label="",
                    ptt_sub="" if (self.draft_open or self.live_partial) else "Hold anywhere",
                    interruptible=(self.call_state in ("speaking", "thinking")),
                    hearing=(self.call_state == "hearing" and not self.send_pending),
                )
            elif self.a.standby:   # (nothing is a button to touch: the dock's Speak begins the call again, the same chat)
                self.dock.sync_capturing(False)
                d.text_box(SEMI, 9.5, MARGIN, kit.DOCK_TOP, w, DH - kit.SB_DOCK_H - kit.DOCK_TOP, LEFT, BLACK, "The call has ended")
                d.standby_dock("idle", "")
            else:
                self.dock.sync_capturing(False)
                d.button(HOT_CALL_RETRY, MARGIN, kit.DOCK_R2_Y, w, kit.DOCK_R2_H, "Start voice call", 1)
        else:
            self.dock.sync_capturing(False)
            box_h = 84.0
            bot_y = (KB_TOP - 8.0) if self.kb_up else (DH - 20.0)
            ed_y = bot_y - box_h
            talk_s = 64.0
            gap = 12.0
            btn_w = 112.0
            ed_w = w - btn_w - gap - talk_s - gap
            d.round_frame(MARGIN, ed_y, ed_w, box_h, 20, 2, BLACK)
            d.editor(
                self.ed_id, MARGIN + 14, ed_w - 28, 10.5, ed_y + 10,
                DH - 28.0, KB_TOP - 16.0, kb=self.kb_up, text=self.ed_text,
                fx=MARGIN + 8, fw=ed_w - 16, single=1,
            )
            sx = MARGIN + ed_w + gap
            if self.ctx_max > 0 and not self.kb_up:   # (the last answer's prompt against the model's window)
                k = lambda n: "%dk" % round(n / 1000) if n >= 1000 else str(n)
                d.text_box(SANS, 7.5, MARGIN, ed_y - 30, DW - 2 * MARGIN, 26, RIGHT, GRAY, "%s / %s" % (k(self.ctx_used), k(self.ctx_max)))
            if self.editing is not None:
                d.text_box(SEMI, 8.0, MARGIN + 6, ed_y - 30, 300, 26, LEFT, DARK, "Editing a question")
            if self.active_turn:
                d.small_button(HOT_TYPE_STOP, sx, ed_y + 10, btn_w, 64, "Stop", 1)
            else:
                d.small_button(HOT_TYPE_SEND, sx, ed_y + 10, btn_w, 64, "Send", 1)
            tcx = sx + btn_w + gap + talk_s / 2.0
            tcy = ed_y + box_h / 2.0
            voice_on = (not self.active_turn) and self._last_mic_ready
            vc = BLACK if voice_on else LIGHT
            d.ring(tcx, tcy, talk_s / 2.0 - 1.5, 3.0, vc)
            bs = 34.0
            for bi, bh in enumerate((0.30, 0.62, 0.92, 0.62, 0.30)):
                d.round_rect(tcx + 2.0 - bs * 0.5 + bi * bs * 0.22, tcy - bh * bs / 2.0, bs * 0.13, bh * bs, bs * 0.065, vc)
            if voice_on:
                d.hot(HOT_SWITCH_VOICE, tcx - talk_s / 2.0, tcy - talk_s / 2.0, talk_s, talk_s, talk_s / 2.0)
