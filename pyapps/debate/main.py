"""
Debate — where we debate Socrates, out loud through the headset (named Agora 2026-12-08 to 2026-12-09; its id stays
"debate", so its sessions stay where they were). The user, 2026-12-08, naming it the Agora: "Agora is where we debate
Socrates.. and the Academy is where Plato teaches us! … Two apps that work off each other!"; 2026-12-09: "adjust the
name of 'Agora' to 'Debate'" (../docs/proposal-agora.md in kindle-hacking).

The cycle: a conviction → Debate (defend it, examine it) → aporia (now you know what you don't know) → the
question goes to the Academy (Plato, app id "plato") → a lesson → back to Debate to defend it. Both ways go by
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

HOT_MODE0: int = 10                         # a mode's card is touch area HOT_MODE0 + its number
HOT_ACADEMY: int = 1                        # the aporia band's To the Academy
HOT_SKILLS: int = 2                         # Home's deliberate-practice Focus / Skills card
HOT_SCENARIOS: int = 3                      # Home's Scenarios & Takes library card
HOT_NEW_SCEN: int = 4                       # Home header's '+ New' Ask Socrates button
HOT_REMATCH0: int = 30                      # SkillsScreen rematch buttons
HOT_APORIA0: int = 50                       # SkillsScreen 1-tap Build lesson buttons
CARD_H: float = 118.0                       # a card's height, in design units (the screen is 758 x 1024)
CARD_GAP: float = 14.0
BAND_H: float = 196.0                       # the aporia band's height
ACADEMY = "plato"                           # the Academy's app id


class Home(Screen):
    name = "debate"
    app: "Debate"

    def enter(self) -> None:
        if not self.app.preview:
            try:
                self.app.scenario_sync().sync()
            except Exception:
                pass

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Debate", "+ New", HOT_NEW_SCEN)
        y = HEADER_H + 18
        d.text_wrap(SANS, 10.2, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
                    "Step into the marketplace and talk it out. Where you get stuck, the Academy can teach you.")
        y += 84
        for i, m in enumerate(modes.STAGES):
            d.round_frame(MARGIN, y, DW - 2 * MARGIN, CARD_H, 24, 3, BLACK)
            d.text_box(BOLD, 13.5, MARGIN + 28, y + 14, DW - 2 * MARGIN - 56, 48, LEFT, BLACK, m["title"])
            d.text_box(SANS, 9.8, MARGIN + 28, y + 64, DW - 2 * MARGIN - 56, 38, LEFT, DARK, m["line"])
            d.hot(HOT_MODE0 + i, MARGIN, y, DW - 2 * MARGIN, CARD_H, 24)
            y += CARD_H + CARD_GAP

        # Scenarios & Takes shelf (offline walk boards, NREMT drills, Socratic prompts, saved threads)
        sync = a.scenario_sync()
        scens = sync.store.list_scenarios()
        pend = sync.store.pending_takes()
        d.round_frame(MARGIN, y, DW - 2 * MARGIN, CARD_H, 24, 3, BLACK)
        d.text_box(BOLD, 13.5, MARGIN + 28, y + 14, DW - 2 * MARGIN - 80, 48, LEFT, BLACK, "Scenarios & Takes")
        if pend:
            s_line = "%d offline take%s ready to grade · %d saved scenarios" % (
                len(pend), "" if len(pend) == 1 else "s", len(scens)
            )
        else:
            s_line = "%d scenarios ready offline · boards & drills" % len(scens)
        d.text_box(SANS, 9.5, MARGIN + 28, y + 64, DW - 2 * MARGIN - 80, 38, LEFT, DARK, s_line)
        d.text_box(BOLD, 14, DW - MARGIN - 52, y, 34, CARD_H, RIGHT, BLACK, "›")
        d.hot(HOT_SCENARIOS, MARGIN, y, DW - 2 * MARGIN, CARD_H, 24)
        y += CARD_H + CARD_GAP

        # Deliberate-practice Focus card (shown once the user has completed >=1 session)
        st = skills.SkillStore(a.data)
        tot = st.total_sessions()
        if tot > 0:
            fe = st.focus_edge()
            fh = 142.0
            d.round_rect(MARGIN, y + 2, DW - 2 * MARGIN, fh, 22, PALE)
            d.round_frame(MARGIN, y + 2, DW - 2 * MARGIN, fh, 22, 2, BLACK)
            if fe:
                _, lbl, ewma, tip = fe
                d.text_box(SEMI, 8.6, MARGIN + 24, y + 14, DW - 2 * MARGIN - 72, 24, LEFT, GRAY,
                           "PRACTICE FOCUS · %d SESSION%s" % (tot, "" if tot == 1 else "S"))
                d.text_box(BOLD, 11.2, MARGIN + 24, y + 40, DW - 2 * MARGIN - 72, 32, LEFT, BLACK,
                           "%s (%.1f/4)" % (lbl, ewma))
                d.text_wrap(SANS, 8.8, MARGIN + 24, y + 76, DW - 2 * MARGIN - 76, 2, 0, LEFT, DARK, tip)
            else:
                d.text_box(BOLD, 11.2, MARGIN + 24, y + 36, DW - 2 * MARGIN - 72, 34, LEFT, BLACK,
                           "Practice skills & aporias")
                d.text_box(SANS, 9.2, MARGIN + 24, y + 74, DW - 2 * MARGIN - 72, 28, LEFT, DARK,
                           "%d session%s completed" % (tot, "" if tot == 1 else "s"))
            d.text_box(BOLD, 14, DW - MARGIN - 54, y + 2, 36, fh, RIGHT, BLACK, "›")
            d.hot_shape(HOT_SKILLS, MARGIN, y + 2, DW - 2 * MARGIN, fh, MARGIN, y + 2, DW - 2 * MARGIN, fh, 22)
            y += fh + 16

        why = "" if a.preview else "Talking needs a headset connected for calls" if a.mic() <= 0 else "It needs Wi-Fi" if not a.wifi()[1] else ""
        if why and y + 36 < DH: d.text_wrap(SANS, 9.2, MARGIN, y + 2, DW - 2 * MARGIN, 2, 0, CENTRE, GRAY, why)

    def event(self, e: Ev) -> None:
        a = self.app
        if e.type != "tap": return
        if e.hot == HOT_BACK: a.close(); return
        if e.hot == HOT_SKILLS: a.push(SkillsScreen); return
        if e.hot == HOT_SCENARIOS:
            from scenarios import ScenariosScreen
            a.push(ScenariosScreen, a.scenario_sync())
            return
        if e.hot == HOT_NEW_SCEN:
            from socrates_ask import SocratesAskScreen
            a.push(SocratesAskScreen, a.scenario_sync())
            return
        i = e.hot - HOT_MODE0
        if 0 <= i < len(modes.STAGES): open_stage(a, modes.STAGES[i]["id"])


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
        self.app.logm("agora: aporia (%d words)" % len(q.split()))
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
        a.hand(ACADEMY, {"kind": "question", "q": self.gap, "from": "agora", "mode": (self.meta or {}).get("mode", "")})
        self.sent = True
        a.logm("agora: an aporia to the Academy")
        a.toast("In the Academy: Plato has your question")


class Calls(Home):
    """The call modes (modes.MODES), off Home since 2026-12-09: `debate:calls` (tools/call-test.py)."""
    name = "debate_calls"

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
def goto_scenarios(a: Debate) -> None:                              # (`debate:scenarios`)
    from scenarios import ScenariosScreen
    a.push(ScenariosScreen, a.scenario_sync())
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
    a.logm("agora: teach %s" % ("a lesson from the Academy" if lesson else "(nothing handed)"))
    open_stage(a, "exam", lesson)
