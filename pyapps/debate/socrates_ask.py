"""
socrates_ask.py — 'Ask Socrates' (+ New Scenario) voice-first alignment & Scenario builder (2026-12-09).

Mirrors Academy's AskScreen: hold the voice glyph and tell Socrates what room, oral board, protocol
station, or classical question you want to practice ("Olive Garden hostess at a quiet booth",
"Surgical department chief oral board", "NREMT paramedic trauma sheet", "What is justice?").
Socrates aligns in 1-2 brisk turns, produces a structured Scenario Brief, and dispatches it to
ABVStudio /debate/scenarios (with seamless local on-device LLM fallback when no Studio is present).
"""
import json
import re
import secrets
import time
from typing import Any

import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT,
    MARGIN, PALE, SANS, SEMI, WHITE, Draw, Ev,
)

import scenarios as scen
import skills
import stage
from stage import W

HOT_BUILD = 10
HOT_QUICK0 = 20

QUICK_IDEAS = [
    ("Olive Garden hostess", "Interview me to be a hostess at an Olive Garden sitting across a quiet booth before the dinner rush."),
    ("Chief of Surgery board", "Build a medical oral board where I am applying to be Chief of Surgery before three hospital leaders."),
    ("NREMT medical station", "Build an NREMT paramedic medical assessment oral station for a patient with chest pain and shortness of breath."),
]

SOCRATES_ASK_SYSTEM = (
    "You are Socrates helping a learner design a custom spoken-practice Scenario Pack for CyberSlate Debate "
    "(an oral board / job interview, a strict ordered protocol station like NREMT/OSCE, or a classical Socratic "
    "philosophical inquiry). Speak warmly, concisely, and plainly (under 55 words, whole sentences, no Markdown, "
    "no lists).\n\n"
    "Your job in 1 to 2 short turns:\n"
    "1. If the user's request is vague (e.g. just 'software engineer'), ask ONE brief question about the exact "
    "setting, seniority, or vibe they want (for example: tough panel across a long table vs quiet café chat).\n"
    "2. As soon as you have enough to build an authentic scenario (even on turn 1 if they already gave rich detail), "
    "confirm in 1-2 short warm sentences what you are about to build AND emit a hidden JSON line at the very end:\n"
    "BRIEF: {\"title\": \"short title <=45 chars\", \"archetype\": \"oral_board|protocol_drill|socratic_prompt\", "
    "\"setting\": \"1 sentence room & people description\", \"prompt\": \"rich full prompt with role, setting, "
    "demeanor, and specific multipart questions or checklist focus\"}\n"
    "Never put anything after the BRIEF: line."
)

BRIEF_RE = re.compile(r"BRIEF\s*:\s*(\{.*\})", re.S | re.I)


class SocratesAskScreen(stage.Stage):
    """Voice-first alignment with Socrates to create any custom Debate Scenario Pack."""
    name = "debate_ask_socrates"

    def __init__(self, app, sync: "scen.ScenarioSync | None" = None) -> None:
        super().__init__(app)
        self.title = "New Scenario"
        self.sync = sync or scen.ScenarioSync(app)
        self.voices = {"Socrates": "bm_george"}
        self.history: "list[dict[str, str]]" = []
        self.brief: "dict[str, Any] | None" = None
        self.building = False
        self.opening = (
            "Tell me what room you want to step into — a firefighter panel, a booth at Olive Garden, a paramedic "
            "oral sheet, or a classical question like what justice is — and I will build the scenario for you."
        )

    def enter(self) -> None:
        if not self.history and not self.view:
            self.say("Socrates", self.opening, self.your_turn)
            self.app.redraw()

    def name_of(self, who: str) -> str:
        return "You" if who == "you" else "Socrates"

    def foot(self) -> str:
        if self.building:
            return ""
        return "end" if self.brief else "ptt"

    def sent(self, text: str) -> None:
        if self.building:
            return
        self.hush()
        self.yours = False
        self.history.append({"role": "user", "content": text})
        self.show("you", text)
        self.busy = "Socrates is thinking…"
        self.app.redraw()

        # Build compact transcript for single user prompt (compatible with stage.request)
        lines = []
        for m in self.history:
            lines.append("%s: %s" % ("Learner" if m["role"] == "user" else "Socrates", m["content"]))
        usr = "\n".join(lines) + "\n\n(Respond warmly in <=55 words; emit BRIEF: {...} once ready to build.)"

        def got(ok: bool, raw: str) -> None:
            self.busy = ""
            if not ok:
                self.note = "Could not reach model (%s)" % raw[:60]
                self.your_turn()
                self.app.redraw()
                return
            bm = BRIEF_RE.search(raw)
            spoken = raw[:bm.start()].strip() if bm else raw.strip()
            spoken = re.sub(r"[*_#`]+", "", spoken).strip()
            if bm:
                try:
                    b = json.loads(bm.group(1))
                    if isinstance(b, dict) and b.get("prompt"):
                        self.brief = b
                except ValueError:
                    pass
            self.history.append({"role": "assistant", "content": spoken or "Ready to build your scenario."})
            if self.brief:
                self.say("Socrates", spoken or "I have your scenario ready to build.", lambda: None)
                self.app.logm("debate: ask brief ready (%s)" % self.brief.get("title", ""))
            else:
                self.say("Socrates", spoken, self.your_turn)
            self.app.redraw()

        self.request("Socrates", SOCRATES_ASK_SYSTEM, usr, got, 500, voiced=False)

    def _submit_brief(self) -> None:
        if not self.brief or self.building:
            return
        self.building = True
        self.hush()
        self.busy = "Sending scenario to ABVStudio…"
        self.app.redraw()
        b = dict(self.brief)
        base = self.sync.base()
        if base:
            payload = {
                "prompt": str(b.get("prompt") or b.get("title") or ""),
                "archetype": str(b.get("archetype") or "auto"),
                "brief": b,
                "make_scene": True,
                "make_audio": True,
            }
            def posted(r):
                if r.ok:
                    try:
                        item = r.json()
                        if isinstance(item, dict) and item.get("id"):
                            self.sync._mirror_remote(base, item)
                    except Exception:
                        pass
                    self.app.logm("debate: scenario queued on Studio (%s)" % b.get("title", ""))
                    self.app.toast("Building on Studio · scene & voices cooking")
                    self.leave()
                    self.app.pop()
                    return
                # Transparent local fallback if Studio doesn't support /debate yet
                self._build_locally(b)

            self.app.https("%s/scenarios" % base, posted, method="POST", body=payload, auth="keys", timeout=20)
        else:
            self._build_locally(b)

    def _build_locally(self, b: dict) -> None:
        self.busy = "Compiling scenario locally…"
        self.app.redraw()
        sys_p = (
            "Compile ONE Debate Scenario Pack JSON matching: "
            "{\"title\":\"...\",\"subtitle\":\"...\",\"archetype\":\"oral_board|protocol_drill|socratic_prompt\","
            "\"setting\":\"...\",\"chair_name\":\"...\",\"chair_voice\":\"woman|man\",\"intro\":\"...\","
            "\"time_limit_s\":300,\"questions\":[{\"speaker\":\"...\",\"role\":\"...\",\"voice\":\"woman|man\","
            "\"type\":\"behavioral_pbdi|role_craft|situational|protocol|socratic\",\"competency\":\"...\","
            "\"intro\":\"...\",\"question\":\"...\",\"parts\":[\"p1\",\"p2\"],\"bars\":{\"1\":\"...\",\"3\":\"...\",\"5\":\"...\"}}],"
            "\"checklist\":[],\"socratic_hooks\":{}}. Respond with JSON ONLY."
        )
        usr = "Request: %s\nArchetype: %s\nSetting: %s" % (b.get("prompt", ""), b.get("archetype", "auto"), b.get("setting", ""))

        def got(ok: bool, raw: str) -> None:
            self.building = False
            self.busy = ""
            if not ok:
                self.note = "Could not build scenario (%s)" % raw[:60]
                self.app.redraw()
                return
            try:
                m = re.search(r"\{.*\}", raw, re.S)
                sc = json.loads(m.group(0)) if m else {}
                if not sc.get("questions"):
                    raise ValueError("missing questions")
                sid = "loc-" + secrets.token_hex(6)
                meta = {
                    "id": sid, "remote_id": "", "starter": False,
                    "title": str(sc.get("title") or b.get("title") or "Custom Scenario")[:60],
                    "subtitle": str(sc.get("subtitle") or "")[:95],
                    "archetype": str(sc.get("archetype") or b.get("archetype") or "oral_board"),
                    "setting": str(sc.get("setting") or b.get("setting") or "")[:300],
                    "status": "ready", "note": "Ready offline", "error": "",
                    "has_scene": False, "audio_files": [], "created": time.time(), "updated": time.time(),
                }
                self.sync.store.save_scenario(sid, meta, sc)
                self.app.logm("debate: scenario built locally (%s)" % meta["title"])
                self.app.toast("Scenario ready: %s" % meta["title"])
                self.leave()
                self.app.pop()
            except Exception as e:
                self.note = "Parse failed: %s" % str(e)[:60]
                self.app.redraw()

        self.request("", sys_p, usr, got, 1800, voiced=False)

    def draw_body(self, d: Draw, top: float, bottom: float) -> bool:
        if self.brief:
            b = self.brief
            y = top + 6.0
            d.round_rect(MARGIN, y, W, 248, 20, PALE)
            d.round_frame(MARGIN, y, W, 248, 20, 2.5, BLACK)
            arch = scen.ARCH_LABEL.get(str(b.get("archetype", "")), "SCENARIO")
            d.text_box(SEMI, 8.5, MARGIN + 22, y + 16, W - 44, 24, LEFT, GRAY, "READY TO BUILD · " + arch)
            d.text_wrap(BOLD, 12.5, MARGIN + 22, y + 44, W - 44, 2, 0, LEFT, BLACK, str(b.get("title") or "Custom Scenario"))
            d.text_wrap(SANS, 9.6, MARGIN + 22, y + 114, W - 44, 4, 0, LEFT, DARK,
                        str(b.get("setting") or b.get("prompt") or "")[:240])
            y += 268.0
            if self.busy:
                d.text_box(SEMI, 10.0, MARGIN, y + 12, W, 36, CENTRE, DARK, self.busy)
            else:
                d.text_wrap(SANS, 9.5, MARGIN, y, W, 3, 0, LEFT, GRAY,
                            "ABVStudio will research the role, craft the hidden rubric, paint an e-ink room scene, and record offline voice audio.")
            return True

        if not self.history:
            # Opening turn with 3 quick-tap idea pills below Socrates' greeting
            y = d.text_box(SEMI, 10, MARGIN, top, W, 34, LEFT, GRAY, "Socrates")
            y = d.text_wrap(SANS, 10.8, MARGIN, top + 40, W, 6, 0, LEFT, DARK, self.opening) + 26.0
            d.text_box(SEMI, 8.8, MARGIN, y, W, 26, LEFT, GRAY, "Or tap a quick idea:")
            y += 32.0
            for i, (label, _p) in enumerate(QUICK_IDEAS):
                bh = 62.0
                d.round_frame(MARGIN, y, W, bh, 18, 2, BLACK)
                d.text_box(BOLD, 10.8, MARGIN + 24, y, W - 48, bh, LEFT, BLACK, label)
                d.hot_shape(HOT_QUICK0 + i, MARGIN, y, W, bh, MARGIN, y, W, bh, 18)
                y += bh + 14.0
            if self.draft:
                d.text_wrap(SANS, 10.5, MARGIN, y + 6, W, 3, 0, LEFT, DARK, "Your idea: " + " ".join(self.draft))
            return True
        return False

    def draw_end(self, d: Draw, y: float) -> None:
        if self.brief:
            d.button(HOT_BUILD, MARGIN, y + 4, W, 84, "Build Scenario", 1)

    def tap_own(self, hot: int, e: Ev) -> None:
        if hot == HOT_BUILD and self.brief:
            self._submit_brief()
            return
        idx = hot - HOT_QUICK0
        if 0 <= idx < len(QUICK_IDEAS) and not self.history:
            self.sent(QUICK_IDEAS[idx][1])

    def back(self) -> None:
        self.leave()
        self.app.pop()
