"""
Debate — where we debate Socrates, out loud through the headset (named Agora 2026-12-08 to 2026-12-09; its id stays
"debate", so its sessions stay where they were). The user, 2026-12-08, naming it the Agora: "Agora is where we debate
Socrates.. and the Academy is where Plato teaches us! … Two apps that work off each other!"; 2026-12-09: "adjust the
name of 'Agora' to 'Debate'" (../docs/proposal-agora.md in kindle-hacking).

The cycle: a conviction → Debate (defend it, examine it) → aporia (now you know what you don't know) → the
question goes to the Academy (Plato, app id "academy") → a lesson → back to Debate to defend it. Both ways go by
slate's app.hand, on the user's tap: "To the Academy" files a gap in Plato's saved questions; a lesson's "Defend it
in an oral exam" opens the Oral exam here, about that lesson (goto_teach).

Home since 2026-12-09: three spoken modes, each a screen built on stage.py (one person's words at a time, the
sentence being said underlined, voices fetched ahead, the speed at the foot, push to talk with the glyph, the mic
opened ahead for the user's turn):
  Street Epistemology  square.py + spectrum.py: Boghossian's Spectrum game, a facilitator and one everyday person
  Oral exam            exam.py: a thesis defended before a panel of three (the Novice, the Rival, the Expert), a verdict
  Job interview        interview.py: a panel of three, one multipart question each, five minutes an answer, cut off
The old call modes (Teach Socrates, the arena, the call interview: modes.MODES, kit.CallScreen) are off Home, reached
only at `debate:calls` (tools/call-test.py). The Studio's default model (never a paid one unless asked).

Data (app.data): sessions/spectrum-*.json, exam-*.json, interview-*.json (each game whole, written as it goes);
sessions/YYYY-MM-DD-HHMMSS.jsonl (the old calls: kit.CallScreen's log); stage.json {"rate"}; vo/ (the voices' audio).
"""
import os

import kit
from slate import BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, PALE, RIGHT, SANS, SEMI, WHITE, Draw, Ev, Screen

import modes
from modes import Mode
import skills

HOT_MODE0: int = 10                         # legacy Calls screen touch area
HOT_ACADEMY: int = 1                        # the aporia band's To the Academy
HOT_SKILLS: int = 2                         # Home bottom bar's Skills / Focus pill
HOT_SYNC: int = 3                           # Home bottom bar's Sync offline takes button
HOT_NEW_SCEN: int = 4                       # Home header's '+ New' Ask Socrates button
HOT_PREV: int = 5                           # Home grid previous page
HOT_NEXT: int = 6                           # Home grid next page
HOT_TAB0: int = 10                          # Home top category tabs: Debate | Interview | Scenario
HOT_CARD0: int = 20                         # Home 2x3 visual picture cards (20..25)
HOT_REMATCH0: int = 30                      # SkillsScreen rematch buttons
HOT_APORIA0: int = 50                       # SkillsScreen 1-tap Build lesson buttons
CARD_H: float = 118.0                       # legacy Calls card height
CARD_GAP: float = 14.0
BAND_H: float = 196.0                       # the aporia band's height
ACADEMY = "academy"                           # the Academy's app id

ASSETS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "assets")
TABS = (
    ("debate", "Debate"),
    ("interview", "Interview"),
    ("scenario", "Scenario"),
)


def _asset(name: str) -> str:
    p = os.path.join(ASSETS_DIR, name)
    return p if os.path.isfile(p) else ""


class Home(Screen):
    """Flattened Debate home: (Debate | Interview | Scenario) tabs filtering a 2x3 visual picture-card gallery."""
    name = "debate"
    app: "Debate"

    def __init__(self, app: "Debate", initial_tab: int = 0) -> None:
        super().__init__(app)
        self.tab: int = max(0, min(len(TABS) - 1, int(initial_tab)))
        self.page: int = 0
        self._cards: "list[dict]" = []
        self._poll_pending: bool = False

    def enter(self) -> None:
        if not self.app.preview:
            try:
                sync = self.app.scenario_sync()
                if self._on_sync_update not in sync._listeners:
                    sync._listeners.append(self._on_sync_update)
                sync.sync(lambda _ok: self._schedule_poll())
            except Exception:
                pass

    def resume(self) -> None:
        self._schedule_poll()
        self.app.redraw()

    def _on_sync_update(self) -> None:
        if self.app.top() is self:
            self.app.redraw()

    def _schedule_poll(self) -> None:
        if self._poll_pending or self.app.preview:
            return
        try:
            sync = self.app.scenario_sync()
            items = sync.store.list_scenarios()
            active = any(
                x.get("status") in ("queued", "researching", "writing", "imaging", "voicing")
                or any(t.get("status") in ("uploading", "queued", "transcribing", "grading", "voicing")
                       for t in (x.get("takes") or []))
                for x in items
            )
            if active and sync.base():
                self._poll_pending = True
                self.app.after(6.0, self._poll_tick)
        except Exception:
            pass

    def _poll_tick(self) -> None:
        self._poll_pending = False
        if self.app.top() is self:
            try:
                self.app.scenario_sync().sync(lambda _ok: self._schedule_poll(), force=True)
            except Exception:
                pass

    def _cleanup_listeners(self) -> None:
        self._poll_pending = False
        try:
            sync = self.app.scenario_sync()
            if self._on_sync_update in sync._listeners:
                sync._listeners.remove(self._on_sync_update)
        except Exception:
            pass

    def _cards_for_tab(self, tab_key: str) -> "list[dict]":
        sync = self.app.scenario_sync()
        scens = sync.store.list_scenarios()
        out: "list[dict]" = []
        if tab_key == "debate":
            for sc in scens:
                if (sc.get("archetype") or "") == "socratic_prompt":
                    out.append({
                        "kind": "scenario", "sid": sc["id"], "title": sc.get("title") or "Socratic Prompt",
                        "img": sync.store.scene_path(sc["id"]), "status": sc.get("status") or "ready",
                        "note": sc.get("note") or "", "take_count": int(sc.get("take_count") or 0),
                    })
            out.append({
                "kind": "stage", "mode": "spectrum", "title": "Street Epistemology",
                "img": _asset("street_epistemology.jpg"), "status": "ready", "note": "", "take_count": 0,
            })
            out.append({
                "kind": "stage", "mode": "exam", "title": "Oral Exam",
                "img": _asset("oral_exam.jpg"), "status": "ready", "note": "", "take_count": 0,
            })
        elif tab_key == "interview":
            for sc in scens:
                if (sc.get("archetype") or "oral_board") == "oral_board":
                    out.append({
                        "kind": "scenario", "sid": sc["id"], "title": sc.get("title") or "Panel Interview",
                        "img": sync.store.scene_path(sc["id"]), "status": sc.get("status") or "ready",
                        "note": sc.get("note") or "", "take_count": int(sc.get("take_count") or 0),
                    })
            out.append({
                "kind": "stage", "mode": "interview", "title": "Custom Interview",
                "img": _asset("open_interview.jpg"), "status": "ready", "note": "", "take_count": 0,
            })
        else:  # "scenario"
            for sc in scens:
                if (sc.get("archetype") or "") == "protocol_drill":
                    out.append({
                        "kind": "scenario", "sid": sc["id"], "title": sc.get("title") or "Oral Scenario",
                        "img": sync.store.scene_path(sc["id"]), "status": sc.get("status") or "ready",
                        "note": sc.get("note") or "", "take_count": int(sc.get("take_count") or 0),
                    })
        return out

    def draw(self, d: Draw) -> None:
        a = self.app
        w = DW - 2 * MARGIN
        d.clear(WHITE)
        d.header("Debate", "+ New", HOT_NEW_SCEN)

        # ---- Top Segmented Category Tabs: ( Debate | Interview | Scenario ) ----
        ty, th = HEADER_H + 12.0, 50.0
        tw = w / float(len(TABS))
        d.round_rect(MARGIN, ty, w, th, 16, WHITE)
        d.round_frame(MARGIN, ty, w, th, 16, 2, BLACK)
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

        # ---- 2-Column x 3-Row Visual Picture-Card Gallery ----
        tab_key = TABS[self.tab][0]
        all_cards = self._cards_for_tab(tab_key)
        per_page = 6
        pages = max(1, (len(all_cards) + per_page - 1) // per_page)
        self.page = max(0, min(self.page, pages - 1))
        self._cards = all_cards[self.page * per_page:(self.page + 1) * per_page]

        grid_top = ty + th + 16.0
        gap_x, gap_y = 18.0, 12.0
        cw = (w - gap_x) / 2.0      # 342 px
        ch = 252.0                  # 3 rows * 252 + 2 * 12 = 780 px -> 166..946 (room for 2-line titles)
        img_h = 160.0               # 332 x 160 landscape scene frame -> leaves 82 px title band

        if not self._cards:
            ey = grid_top + 90.0
            d.round_rect(MARGIN, ey, w, 170, 20, PALE)
            d.round_frame(MARGIN, ey, w, 170, 20, 2, BLACK)
            d.text_box(BOLD, 11.5, MARGIN + 24, ey + 28, w - 48, 34, CENTRE, BLACK, "No scenarios here yet")
            d.text_wrap(SANS, 9.6, MARGIN + 36, ey + 72, w - 72, 2, 0, CENTRE, DARK,
                        "Tap + New to build a medical oral board, crisis case study, or field drill with Socrates.")
        else:
            lh = a.line_h(BOLD, 9.0)
            for idx, card in enumerate(self._cards):
                col, row = idx % 2, idx // 2
                cx = MARGIN + col * (cw + gap_x)
                cy = grid_top + row * (ch + gap_y)
                d.round_rect(cx, cy, cw, ch, 18, WHITE)
                d.round_frame(cx, cy, cw, ch, 18, 2.5, BLACK)

                # Picture area
                ix, iy, iw = cx + 5.0, cy + 5.0, cw - 10.0
                img = card.get("img") or ""
                if img and os.path.isfile(img):
                    d.image(img, ix, iy, iw, img_h)
                else:
                    d.round_rect(ix, iy, iw, img_h, 12, PALE)
                    msg = card.get("note") or ("Building scene…" if card.get("status") != "ready" else TABS[self.tab][1])
                    d.text_wrap(SEMI, 9.0, ix + 18, iy + img_h / 2.0 - 20, iw - 36, 2, 0, CENTRE, DARK, msg)

                # Crisp small top-right badge only when building or when takes exist
                if card.get("status") not in ("ready", "error"):
                    bw = 94.0
                    d.round_rect(cx + cw - bw - 10, cy + 10, bw, 26, 10, BLACK)
                    d.text_box(BOLD, 7.6, cx + cw - bw - 10, cy + 10, bw, 26, CENTRE, WHITE, "BUILDING")
                elif card.get("take_count", 0) > 0:
                    tc = card["take_count"]
                    lbl = "%d take%s" % (tc, "" if tc == 1 else "s")
                    bw = 82.0
                    d.round_rect(cx + cw - bw - 10, cy + 10, bw, 26, 10, WHITE)
                    d.round_frame(cx + cw - bw - 10, cy + 10, bw, 26, 10, 1.5, BLACK)
                    d.text_box(BOLD, 7.8, cx + cw - bw - 10, cy + 10, bw, 26, CENTRE, BLACK, lbl)

                # Title band below picture
                bar_y = cy + img_h + 7.0
                bar_h = ch - (img_h + 10.0)
                d.hline(cx + 4, cx + cw - 4, bar_y, 1.2, LIGHT)
                title = str(card.get("title") or "")
                n_lines = min(2, max(1, a.text_lines(BOLD, 9.0, cw - 24, title)))
                ty_txt = bar_y + max(4.0, (bar_h - n_lines * lh) / 2.0)
                d.text_wrap(BOLD, 9.0, cx + 12, ty_txt, cw - 24, 2, 0, CENTRE, BLACK, title)

                d.hot_shape(HOT_CARD0 + idx, cx, cy, cw, ch, cx, cy, cw, ch, 18)

        # ---- Compact Bottom Utility Strip: Skills + Sync / Pagination / Headset hint ----
        fy, fh = DH - 64.0, 48.0
        st = skills.SkillStore(a.data)
        tot = st.total_sessions()
        fe = st.focus_edge() if tot > 0 else None
        if fe:
            _, lbl, ewma, _tip = fe
            sk_txt = "Skills · %s (%.1f)" % (lbl[:18], ewma)
            sk_w = 340.0
        elif tot > 0:
            sk_txt = "Skills · %d sessions" % tot
            sk_w = 240.0
        else:
            sk_txt = "Skills"
            sk_w = 120.0
        d.small_button(HOT_SKILLS, MARGIN, fy, sk_w, fh, sk_txt, 0)

        pend = a.scenario_sync().store.pending_takes()
        if pend:
            sw = 176.0
            d.small_button(HOT_SYNC, DW - MARGIN - sw, fy, sw, fh, "Sync (%d)" % len(pend), 1)
        elif pages > 1:
            pw = 66.0
            if self.page + 1 < pages:
                d.small_button(HOT_NEXT, DW - MARGIN - pw, fy, pw, fh, "›")
            d.text_box(SEMI, 9.2, DW - MARGIN - pw - 80, fy, 74, fh, CENTRE, GRAY, "%d/%d" % (self.page + 1, pages))
            if self.page > 0:
                d.small_button(HOT_PREV, DW - MARGIN - pw - 80 - pw - 6, fy, pw, fh, "‹")
        else:
            why = "" if a.preview else "Connect headphones" if a.mic() <= 0 else "No Wi-Fi" if not a.wifi()[1] else ""
            if why:
                d.text_box(SANS, 9.0, MARGIN + sk_w + 14, fy, w - sk_w - 14, fh, RIGHT, GRAY, why)

    def event(self, e: Ev) -> None:
        a = self.app
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self._cleanup_listeners()
            a.close()
            return
        if e.hot == HOT_SKILLS:
            a.push(SkillsScreen)
            return
        if e.hot == HOT_NEW_SCEN:
            from socrates_ask import SocratesAskScreen
            a.push(SocratesAskScreen, a.scenario_sync())
            return
        if e.hot == HOT_SYNC:
            sync = a.scenario_sync()
            sync.sync(force=True)
            sync.process_pending_takes()
            a.toast("Syncing & grading takes…")
            a.redraw()
            return
        if e.hot == HOT_PREV and self.page > 0:
            self.page -= 1
            a.redraw()
            return
        if e.hot == HOT_NEXT:
            self.page += 1
            a.redraw()
            return
        if HOT_TAB0 <= e.hot < HOT_TAB0 + len(TABS):
            new_tab = e.hot - HOT_TAB0
            if new_tab != self.tab:
                self.tab = new_tab
                self.page = 0
                a.redraw()
            return
        idx = e.hot - HOT_CARD0
        if 0 <= idx < len(self._cards):
            card = self._cards[idx]
            if card["kind"] == "stage":
                open_stage(a, card["mode"])
            else:
                from scenarios import ScenarioDetailScreen
                a.push(ScenarioDetailScreen, card["sid"], a.scenario_sync())


class SkillsScreen(kit.KitScreen):
    """Cross-session oral-reasoning profile: 8 skill meters, epistemic stance, Rematches, and 1-tap Aporia lessons."""
    name = "debate_skills"
    app: "Debate"

    def draw(self, d: Draw) -> None:
        st = skills.SkillStore(self.app.data)
        w = DW - 2 * MARGIN
        d.clear(WHITE)
        d.header("Skills & practice")
        y = HEADER_H + 18.0
        s = st.data.get("sessions") or {}
        summary = "Oral exam: %d · Street Epistemology: %d · Interview: %d" % (
            s.get("exam", 0), s.get("spectrum", 0), s.get("interview", 0)
        )
        d.text_box(SANS, 9.0, MARGIN, y, w, 26, LEFT, GRAY, summary)
        y += 30.0
        stances = st.data.get("stances") or []
        if stances:
            d.text_box(SEMI, 9.0, MARGIN, y, w, 26, LEFT, DARK,
                       "Recent epistemic stance: %s" % stances[-1].title())
            y += 28.0

        d.hline(MARGIN, DW - MARGIN, y + 2, 1.5, LIGHT)
        y += 14.0

        # 8 Observable oral-reasoning skill meters (2-column compact grid)
        cw = (w - 16.0) / 2.0
        rh = 66.0
        for idx, (k, lbl, _tip) in enumerate(skills.SKILL_META):
            col, row = idx % 2, idx // 2
            x = MARGIN + col * (cw + 16.0)
            ry = y + row * (rh + 10.0)
            rec = st.data["skills"][k]
            n = int(rec.get("n") or 0)
            ewma = float(rec.get("ewma") or 0.0)
            tr = {"up": "↑", "down": "↓"}.get(rec.get("trend", ""), "")
            d.round_rect(x, ry, cw, rh, 14, WHITE)
            d.round_frame(x, ry, cw, rh, 14, 1.5, BLACK if n else LIGHT)
            d.text_box(SEMI, 8.4, x + 14, ry + 8, cw - 122, 26, LEFT, BLACK if n else GRAY, lbl)
            val_txt = ("%.1f/4%s" % (ewma, tr)) if n else "—"
            d.text_box(BOLD, 8.4, x + cw - 108, ry + 8, 94, 26, RIGHT, BLACK if n else GRAY, val_txt)
            bx, bw = x + 14, cw - 28
            d.round_rect(bx, ry + 44, bw, 10, 5, LIGHT)
            if n and ewma > 0:
                d.round_rect(bx, ry + 44, max(12.0, bw * min(1.0, ewma / 4.0)), 10, 5, BLACK)
        y += 4 * (rh + 10.0) + 12.0

        # Rematch theses (failed / revisions oral exams)
        rems = st.data.get("rematches") or []
        if rems and y + 110 < DH - 24:
            d.text_box(SEMI, 9.2, MARGIN, y, w, 26, LEFT, GRAY, "Ready for rematch")
            y += 28.0
            for idx, r in enumerate(rems[:2]):
                if y + 86 > DH - 24: break
                th = str(r.get("thesis") or "")
                bh = 82.0
                bw = 152.0
                d.round_rect(MARGIN, y, w, bh, 16, WHITE)
                d.round_frame(MARGIN, y, w, bh, 16, 2, BLACK)
                d.text_wrap(SANS, 8.8, MARGIN + 16, y + 12, w - bw - 34, 2, 0, LEFT, BLACK, "“%s”" % th)
                d.small_button(HOT_REMATCH0 + idx, DW - MARGIN - bw - 12, y + 17, bw, 48, "Rematch", 1)
                y += bh + 10.0

        # Open aporias with 1-tap Build lesson
        aps = [a for a in (st.data.get("open_aporias") or []) if not a.get("built")]
        if aps and y + 110 < DH - 24:
            d.text_box(SEMI, 9.2, MARGIN, y + 4, w, 26, LEFT, GRAY, "Knowledge gaps (aporias)")
            y += 32.0
            for idx, ap in enumerate(aps[:2]):
                if y + 86 > DH - 24: break
                q = str(ap.get("q") or "")
                bh = 82.0
                bw = 186.0
                d.round_rect(MARGIN, y, w, bh, 16, WHITE)
                d.round_frame(MARGIN, y, w, bh, 16, 2, BLACK)
                d.text_wrap(SANS, 8.6, MARGIN + 16, y + 12, w - bw - 34, 2, 0, LEFT, DARK, q)
                d.small_button(HOT_APORIA0 + idx, DW - MARGIN - bw - 12, y + 17, bw, 48, "Teach me")
                y += bh + 10.0

    def tap(self, hot: int, e: Ev) -> None:
        st = skills.SkillStore(self.app.data)
        rems = st.data.get("rematches") or []
        if HOT_REMATCH0 <= hot < HOT_REMATCH0 + len(rems):
            th = str(rems[hot - HOT_REMATCH0].get("thesis") or "")
            if th:
                from exam import Exam
                self.app.push(Exam, None, th)
            return
        aps = [a for a in (st.data.get("open_aporias") or []) if not a.get("built")]
        if HOT_APORIA0 <= hot < HOT_APORIA0 + len(aps):
            ap = aps[hot - HOT_APORIA0]
            q = str(ap.get("q") or "")
            if q:
                st.mark_aporia_built(q)
                skills.send_aporia_to_academy(self.app, q, str(ap.get("mode") or "debate"), str(ap.get("context") or ""))
                self.app.redraw()


class Talk(kit.CallScreen):
    """A mode's conversation: kit's call screen with the mode's words; in a Socratic mode, the aporia band."""
    name = "debate_talk"
    model = None   # (the Studio's default model: never a paid one unless asked, 2026-12-05)
    preview = [["agent", "Greetings, friend. They tell me you know something I don't. What will you teach me today?"],
               ["you", "Opportunity cost: the price of anything is what you give up to get it."],
               ["agent", "So when I spend an afternoon talking with you, the price is what I'd have done instead. But who decides which of the things I gave up is the one that counts?"],
               ["note", "You don't know"],
               ["agent", "Wonderful: now we both know exactly what we don't know. I've put it as a question you could take to the Academy."]]
    preview_gap = "When we give something up, which of the alternatives counts as its cost, and who decides?"

    def __init__(self, app: "Debate", mode: Mode) -> None:
        kit.CallScreen.__init__(self, app)
        self.title, self.instructions, self.opening = mode["title"], mode["instructions"], mode["opening"]
        self.buttons, self.meta = mode["taps"], {"mode": mode["id"]}
        self.tools = [modes.APORIA_TOOL] if mode.get("aporia") else None
        self.gap, self.sent = "", False   # the newest aporia, and whether it went to the Academy
        if app.preview and mode.get("aporia"): self.gap = self.preview_gap
        self.panel_h = BAND_H if self.gap else 0

    def on_tool(self, name: str, inp: dict) -> str:
        q = " ".join(str(inp.get("question", "")).split())[:300]
        if name != "aporia" or not q: return "That can't be done here."
        self.gap, self.sent, self.panel_h = q, False, BAND_H
        self.app.logm("debate: aporia (%d words)" % len(q.split()))
        return "It's on their screen; they can send it to the Academy, where Plato teaches."

    def draw_panel(self, d: Draw, x: float, y: float, w: float, h: float) -> None:
        """The aporia: what they found they don't know, as Claude put it, and To the Academy (on their tap)."""
        d.round_frame(x, y, w, h, 22, 2, BLACK)
        bw, bh = 270.0, 60.0
        d.text_box(BOLD, 11, x + 24, y + 12, w - 48 - bw, bh, LEFT, BLACK, "Aporia")
        if self.sent: d.text_box(SANS, 9.5, x + w - 18 - bw, y + 12, bw, bh, CENTRE, GRAY, "In the Academy")
        else: d.small_button(HOT_ACADEMY, x + w - 18 - bw, y + 12, bw, bh, "To the Academy")
        d.text_wrap(SANS, 9.5, x + 24, y + bh + 22, w - 48, 3, 0, LEFT, DARK, self.gap)

    def on_tap(self, hot: int, e: Ev) -> None:
        a = self.app
        if hot != HOT_ACADEMY or not self.gap or self.sent: return
        a.hand(ACADEMY, {"kind": "question", "q": self.gap, "from": "debate", "mode": (self.meta or {}).get("mode", "")})
        self.sent = True
        a.logm("debate: an aporia to the Academy")
        a.toast("In the Academy: Plato has your question")


class Calls(Screen):
    """The call modes (modes.MODES), off Home since 2026-12-09: `debate:calls` (tools/call-test.py)."""
    name = "debate_calls"
    app: "Debate"

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Calls")
        y = HEADER_H + 26 + 92
        for i, m in enumerate(modes.MODES):
            d.round_frame(MARGIN, y, DW - 2 * MARGIN, CARD_H, 26, 3, BLACK)
            d.text_box(BOLD, 14, MARGIN + 30, y + 18, DW - 2 * MARGIN - 60, 52, LEFT, BLACK, m["title"])
            d.text_box(SANS, 10, MARGIN + 30, y + 72, DW - 2 * MARGIN - 60, 42, LEFT, DARK, m["line"])
            d.hot(HOT_MODE0 + i, MARGIN, y, DW - 2 * MARGIN, CARD_H, 26)
            y += CARD_H + CARD_GAP

    def event(self, e: Ev) -> None:
        if e.type != "tap": return
        if e.hot == HOT_BACK: self.app.pop(); return
        i = e.hot - HOT_MODE0
        if 0 <= i < len(modes.MODES): self.app.push(Talk, modes.MODES[i])


class Debate(kit.App):
    id = "debate"
    home = Home
    _sync = None

    def scenario_sync(self):
        if self._sync is None:
            from scenarios import ScenarioSync
            self._sync = ScenarioSync(self)
        return self._sync


app = Debate()


def open_stage(a: Debate, mode: str, lesson: "dict | None" = None) -> None:
    """One of the spoken modes (stage.py's screens), its module loaded when first opened."""
    if mode == "exam":
        from exam import Exam
        a.push(Exam, lesson)
    elif mode == "interview":
        from interview import Interview
        a.push(Interview)
    else:
        from square import Square
        a.push(Square)


def goto_spectrum(a: Debate) -> None: open_stage(a, "spectrum")     # (`debate:spectrum`: tests, shots)
def goto_exam(a: Debate) -> None: open_stage(a, "exam")             # (`debate:exam`)
def goto_calls(a: Debate) -> None: a.push(Calls)                    # (`debate:calls`: tools/call-test.py)
def goto_interview(a: Debate) -> None: open_stage(a, "interview")   # (`debate:interview`)
def goto_skills(a: Debate) -> None: a.push(SkillsScreen)            # (`debate:skills`)
def goto_scenarios(a: Debate) -> None:                              # (`debate:scenarios` -> Home on Scenario tab)
    a.push(Home, 2)
def goto_interviews(a: Debate) -> None:                             # (`debate:interviews` -> Home on Interview tab)
    a.push(Home, 1)
def goto_ask(a: Debate) -> None:                                    # (`debate:ask`)
    from socrates_ask import SocratesAskScreen
    a.push(SocratesAskScreen, a.scenario_sync())


def goto_talk(a: Debate, n: str = "0") -> None:
    """A call mode (modes.MODES: Teach Socrates, the arena, the old job interview), off Home since 2026-12-09 (the
    Oral exam took Teach Socrates' and the arena's place): kept for tools/call-test.py, the slate's test of a
    Python app's call with a tool (`debate:talk`), and as the example of one."""
    a.push(Talk, modes.MODES[min(int(n) if n.isdigit() else 0, len(modes.MODES) - 1)])


def goto_teach(a: Debate) -> None:
    """The Oral exam about a lesson the Academy handed over (Plato's "Teach it to Socrates", slate's app.hand; it was
    Teach Socrates until 2026-12-09): the newest one in the inbox; older ones go. Nothing handed: the Oral exam."""
    lesson = None
    for path, it in a.inbox_items():
        if it.get("kind") == "teach": lesson = it
        try: os.unlink(path)
        except OSError: pass
    a.logm("debate: teach %s" % ("a lesson from the Academy" if lesson else "(nothing handed)"))
    open_stage(a, "exam", lesson)
