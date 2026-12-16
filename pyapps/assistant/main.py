"""
Assistant — private, local-only personal Assistant on CyberSlate.

Runs strictly on the self-hosted Studio ("default" model; enforced by root grant `local=1`).
- Ephemeral sessions over a pure-Python Git-versioned Markdown cabinet (cabinet.py).
- At most ONE held session (`held.json` + 1-line `status.txt` for the Home card). Tapping Back
  silently keeps the session held (no popup); tapping `+` in the header starts a fresh session.
- Header matches Voice Chat & Academy: standard Back, native TTS voice/speed selector (kit.voice_card),
  and `+` for a fresh session.
- Voice-first whenever a Bluetooth headset is connected (with hold-to-talk + quick-tap-to-lock PTT,
  live streaming transcription partials, and zero-loss saved-audio offline glyph); automatic fallback
  to text chat only when no headset is connected.
- Background Markdown edits never pop up a viewer — they show a quiet inline confirmation badge in
  the transcript. Structured charts/tables from `show_visual` pin to the Desk with Show/Hide and
  multi-visual `‹ 1/N ›` switching, notifying the model if dismissed.
- Read-only `Files ›` browser (`goto_files`) for viewing recipes, plans, and notes offline.
"""
from __future__ import annotations

import json
import os
import re
import time
from typing import Any

import agentkit
import kit
import slate
import views
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, KB_TOP, LEFT, LIGHT,
    MARGIN, PALE, RD_FAST, RD_FLASH, RIGHT, SANS, SEMI, WHITE, Draw, Ev, Screen,
)

from cabinet import Cabinet
import calread
from prompts import ToolDispatcher, system_prompt, tool_specs
from radicale import RadicaleStore

# Hot IDs for SessionScreen (kept well below kit.py's 9400+ HOT_ART_* range)
HOT_NEW = 1
HOT_VOICE = 2
HOT_DESK_EXPAND = 3
HOT_DESK_CLOSE = 4
HOT_DESK_PREV = 5
HOT_DESK_NEXT = 6
HOT_DESK_SHOW_ALL = 7
HOT_PROP_YES = 8
HOT_PROP_NO = 9
HOT_PTT = 10
HOT_SEND = 11
HOT_CALL_RETRY = 12
HOT_SAVED_RETRY = 13
HOT_TYPE_SEND = 14
HOT_TYPE_STOP = 15

# Inline visual toggle pills in transcript (200..263)
HOT_VIS_ROW0 = 200

# Hot IDs for FilesScreen & DocScreen
HOT_ARCHIVE_TOGGLE = 20
HOT_FILE_ROW0 = 100
HOT_TALK_DOC = 30

LINE_PT = 9.0
BUB_PX = 16.0
BUB_PY = 10.0
GPAD = 12.0
SEND_W = 148.0


def _short_topic(turns: list[dict[str, Any]], visuals: list[dict[str, Any]]) -> str:
    for t in turns:
        if t.get("role") == "user" and t.get("text"):
            s = " ".join(str(t["text"]).split())
            return s[:32] + ("…" if len(s) > 32 else "")
    if visuals and visuals[-1].get("title"):
        return str(visuals[-1]["title"])[:32]
    return "Active session"


def _fmt_time(ts: float) -> str:
    lt = time.localtime(ts)
    h = lt.tm_hour % 12 or 12
    ap = "AM" if lt.tm_hour < 12 else "PM"
    return f"{h}:{lt.tm_min:02d} {ap}"


def _clean_words(s: str) -> str:
    return " " + re.sub(r"[^a-z]+", " ", (s or "").lower()).strip() + " "


class SessionScreen(Screen):
    """Voice-first Assistant session with Multi-Visual Desk, Silent Save Badges, Live STT, and Hold/+ lifecycle."""

    name = "assistant_session"
    moves = True

    def __init__(self, app: "AssistantApp", seed_doc: str = "") -> None:
        super().__init__(app)
        self.a: AssistantApp = app
        self.seed_doc = seed_doc
        self.turns: list[dict[str, Any]] = []
        self.visuals: list[dict[str, Any]] = []
        self.active_vis: int | None = None
        self.last_vis = 0
        self.desk_full = False
        self.desk_off = 0.0
        self.desk_max_off = 0.0
        self.desk_rect = (0.0, 0.0, 0.0, 0.0)
        self.vis_hot_map: dict[int, int] = {}
        self.scroll_off = 0.0
        self.scroll_max = 0.0
        self.follow = True
        self.tx_top = 0.0
        self.tx_bot = 0.0

        # Header voice/speed selector card state
        self.voice_card_open = False
        self.vx = 230.0

        # Proposal state (tap OR spoken "approved")
        self.proposal: dict[str, Any] | None = None
        self.prop_state = "none"   # none | pending | approved | dismissed
        self.prop_heard = ""

        # Voice call state
        self.mode = "voice"        # voice | text (automatic fallback when no mic)
        self.call_state = "off"    # off | starting | listening | hearing | thinking | speaking | ending
        self.ptt = True
        self.holding = False
        self.pieces_out = 0
        self.draft_open = False
        self.send_pending = False
        self.live_partial = ""
        self.saved_cnt = 0
        self.saved_secs = 0
        self.gbox = (0.0, 0.0, 0.0, 0.0)
        self.note = ""
        self.tool_status = ""
        self._session_started = False

        # Text fallback state
        self.conv: agentkit.Conversation | None = None
        self.active_turn: Any = None
        self.live_reply = ""
        self.ed_id = f"asst-{int(time.time() * 1000)}"
        self.ed_text = ""
        self.kb_up = False
        self.draft_text = ""

        self.dispatcher = ToolDispatcher(
            app=self.a,
            cabinet=self.a.cab,
            rad=self.a.rad,
            on_visual=self._add_visual,
            on_saved=self._add_saved_badge,
            on_proposal=self._set_proposal,
            get_proposal_state=self._get_proposal_state,
            clear_proposal_state=self._clear_proposal_state,
        )

    def enter(self) -> None:
        self._load_held()
        if self.a.preview and os.environ.get("CYBERSLATE_ASSISTANT_PREVIEW") in ("desk", "proposal", "saved"):
            self._seed_preview(os.environ.get("CYBERSLATE_ASSISTANT_PREVIEW") or "desk")
            return
        # Defer starting audio/sync one beat so `goto_files` / `goto_doc` never grab Bluetooth SCO.
        self.a.after(0.01, self._begin_session)

    def _begin_session(self) -> None:
        if self._session_started or self.a.top() is not self:
            return
        self._session_started = True
        self.a.rad.sync()
        mic = 0 if self.a.preview else self.a.mic()
        has_mic = mic >= 1
        self.mode = "voice" if has_mic else "text"
        if self.mode == "voice":
            self._start_call()
        else:
            self._ensure_conv()
            self.a.redraw(RD_FAST)

    def _seed_preview(self, kind: str = "desk") -> None:
        self._session_started = True
        self.mode = "voice" if kind in ("desk", "saved") else "text"
        self.call_state = "listening" if self.mode == "voice" else "off"
        v1 = (
            'root = Card([header, tbl])\n'
            'header = Text("Firehouse Meal Scaling (1.5x)", "heading")\n'
            'tbl = Table(["Dish", "Home (4)", "Station (5)"], [\n'
            '  ["Chicken Bowls", "2 lb thighs", "3 lb thighs"],\n'
            '  ["Coconut Rice", "2 cups dry", "3 cups dry"],\n'
            '  ["Clam Chowder", "1 batch", "1.5 batch"]\n'
            '])\n'
        )
        v2 = (
            'root = Card([header, chart])\n'
            'header = Text("Weekly Protein Plan (g/day)", "heading")\n'
            'chart = BarChart(["Mon", "Tue", "Wed", "Thu"], [155, 170, 160, 180])\n'
        )
        self.visuals = [
            {"title": "Firehouse Meal Scaling", "view_src": v1},
            {"title": "Weekly Protein Plan", "view_src": v2},
        ]
        self.active_vis = 0 if kind != "saved" else None
        self.last_vis = 0
        self.turns = [
            {"role": "user", "text": "Update firehouse cooking with the 1.5x scale and chicken bowl marinades."},
            {"role": "saved", "text": "Updated · Firehouse Cooking"},
            {"role": "visual", "vis_idx": 0, "title": "Firehouse Meal Scaling"},
            {"role": "assistant", "text": "Updated your firehouse cooking note with the 1.5x batch scale, chicken bowls, coconut rice, and green sauce. I also put a quick scaling table on screen."},
        ]
        if kind == "saved":
            self.saved_cnt = 1
            self.saved_secs = 14
            self.live_partial = "Also let's check what we need from the store for tonight's dinner"
        if kind == "proposal":
            self.proposal = {
                "card_kind": "todo",
                "head": "Add to your personal To-do list?",
                "title": "Buy 3 lb boneless chicken thighs + coconut milk",
                "when": "2026-12-15",
                "yes": "Approve",
                "no": "Dismiss",
                "what": "adding to-do",
                "done": "Added.",
                "open_calendar": False,
                "inbox": {"kind": "todo_add", "title": "Buy 3 lb boneless chicken thighs + coconut milk"},
            }
            self.prop_state = "pending"

    def leave(self) -> None:
        if self.a.calling():
            self.a.call_end()
        if self.active_turn:
            self.active_turn.stop()
            self.active_turn = None
        if self.turns or self.visuals:
            self._save_held()

    # ---- Held session persistence (at most one held thread, held silently on Back) ----
    def _held_path(self) -> str:
        return os.path.join(self.a.data, "held.json")

    def _status_path(self) -> str:
        return os.path.join(self.a.data, "status.txt")

    def _load_held(self) -> None:
        p = self._held_path()
        if not os.path.isfile(p):
            return
        try:
            d = json.loads(open(p, "r", encoding="utf-8").read())
            if isinstance(d, dict):
                self.turns = [t for t in d.get("turns", []) if isinstance(t, dict)]
                vis = d.get("visuals")
                if isinstance(vis, list):
                    self.visuals = [v for v in vis if isinstance(v, dict) and v.get("view_src")]
                elif isinstance(d.get("desk"), dict) and d["desk"].get("kind") == "view":
                    self.visuals = [{"title": d["desk"].get("title", "Visual"), "view_src": d["desk"].get("view_src", "")}]
                av = d.get("active_vis")
                if isinstance(av, int) and 0 <= av < len(self.visuals):
                    self.active_vis = av
                    self.last_vis = av
                else:
                    self.active_vis = None
                    self.last_vis = max(0, len(self.visuals) - 1)
                self.ptt = bool(d.get("ptt", True))
        except (OSError, ValueError):
            pass

    def _save_held(self) -> None:
        if not self.turns and not self.visuals:
            return
        now = time.time()
        topic = _short_topic(self.turns, self.visuals)
        data = {
            "topic": topic,
            "updated": now,
            "ptt": self.ptt,
            "turns": self.turns[-100:],
            "visuals": self.visuals[-24:],
            "active_vis": self.active_vis,
        }
        tmp = self._held_path() + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(data, f)
        os.replace(tmp, self._held_path())
        st = f"Holding: {topic} · {_fmt_time(now)}\n"
        stmp = self._status_path() + ".tmp"
        with open(stmp, "w", encoding="utf-8") as f:
            f.write(st)
        os.replace(stmp, self._status_path())

    def _clear_held(self) -> None:
        for p in (self._held_path(), self._status_path(), os.path.join(self.a.data, "text-conv.jsonl")):
            try:
                os.unlink(p)
            except OSError:
                pass
        self.turns = []
        self.visuals = []
        self.active_vis = None
        self.last_vis = 0
        self.desk_full = False
        self.desk_off = 0.0
        self.proposal = None
        self.prop_state = "none"
        self.live_partial = ""
        self.saved_cnt = 0
        self.saved_secs = 0
        self.conv = None

    def _start_fresh(self) -> None:
        if self.a.calling():
            self.a.call_end()
        if self.active_turn:
            self.active_turn.stop()
            self.active_turn = None
        self._clear_held()
        self.note = ""
        self.tool_status = ""
        if self.mode == "voice":
            # Let call_end complete cleanly before starting the fresh call
            self.a.after(0.15, self._restart_call_if_idle)
        else:
            self._ensure_conv()
        self.a.redraw(RD_FLASH)

    def _restart_call_if_idle(self) -> None:
        if self.a.top() is self and self.mode == "voice":
            if self.a.calling():
                self.a.after(0.15, self._restart_call_if_idle)
            else:
                self._start_call()

    # ---- Tool UI callbacks ----
    def _add_visual(self, vis: dict[str, Any]) -> None:
        idx = len(self.visuals)
        self.visuals.append(vis)
        self.active_vis = idx
        self.last_vis = idx
        self.desk_off = 0.0
        self.desk_full = False
        self.turns.append({"role": "visual", "vis_idx": idx, "title": str(vis.get("title") or "Visual")})
        self.follow = True
        self._save_held()
        self.a.redraw(RD_FAST)

    def _add_saved_badge(self, label: str) -> None:
        self.turns.append({"role": "saved", "text": label})
        self.follow = True
        self._save_held()
        self.a.redraw(RD_FAST)

    def _hide_visual(self) -> None:
        if self.active_vis is None:
            return
        title = str(self.visuals[self.active_vis].get("title") or "visual") if 0 <= self.active_vis < len(self.visuals) else "visual"
        self.active_vis = None
        self.desk_full = False
        self.a.call_context(f'User dismissed the visual "{title}" from screen; do not say it is currently pinned.')
        self._save_held()
        self.a.redraw(RD_FAST)

    def _show_visual_idx(self, idx: int) -> None:
        if not (0 <= idx < len(self.visuals)):
            return
        self.active_vis = idx
        self.last_vis = idx
        self.desk_off = 0.0
        self.desk_full = False
        title = str(self.visuals[idx].get("title") or "visual")
        self.a.call_context(f'User opened the visual "{title}" on screen.')
        self._save_held()
        self.a.redraw(RD_FAST)

    def _set_proposal(self, prop: dict[str, Any]) -> None:
        self.proposal = prop
        self.prop_state = "pending"
        self.prop_heard = ""
        self.a.redraw(RD_FAST)

    def _get_proposal_state(self) -> tuple[str, dict[str, Any] | None, str]:
        return self.prop_state, self.proposal, self.prop_heard

    def _clear_proposal_state(self) -> None:
        self.prop_state = "none"
        self.proposal = None
        self.prop_heard = ""

    def _approve_proposal(self) -> None:
        if self.prop_state != "pending" or not self.proposal:
            return
        prop = self.proposal
        calread.execute_proposal(self.a, prop)
        self.prop_state = "approved"
        self.turns.append({"role": "saved", "text": prop["done"]})
        self._save_held()
        self.a.redraw(RD_FAST)

    def _dismiss_proposal(self) -> None:
        if self.prop_state != "pending":
            return
        self.prop_state = "dismissed"
        self.turns.append({"role": "note", "text": "Dismissed proposal."})
        self._save_held()
        self.a.redraw(RD_FAST)

    def _check_spoken_approval(self, text: str) -> None:
        if self.prop_state != "pending":
            return
        self.prop_heard = text
        w = _clean_words(text)
        if " approved " in w:
            self._approve_proposal()
        elif " cancel " in w or " dismiss " in w:
            self._dismiss_proposal()

    def _voice_changed(self) -> None:
        if self.a.calling():
            _, _, r, rates = self.a.voice()
            if 0 <= r < len(rates):
                self.a.call_speed(rates[r])

    # ---- Voice call management ----
    def _build_system(self, voice: bool) -> str:
        sched = calread.read_schedule(self.a, days_back=0, days_ahead=7)
        extra = ""
        if self.seed_doc:
            extra = f"\n\n## Note Opened by User\nThe user just opened `{self.seed_doc}` and tapped Talk; read it if helpful.\n"
        return system_prompt(self.a.cab, self.a.rad, schedule_hint=sched, voice=voice) + extra

    def _start_call(self) -> None:
        if self.a.calling():
            return
        self.note = ""
        self.call_state = "starting"
        self.holding = False
        self.pieces_out = 0
        self.draft_open = False
        self.send_pending = False
        self.live_partial = ""
        self.saved_cnt = 0
        self.saved_secs = 0
        hist = [
            {"role": t["role"], "content": t["text"]}
            for t in self.turns[-30:]
            if t.get("role") in ("user", "assistant") and t.get("text")
        ]
        self.a.call(
            instructions=self._build_system(voice=True),
            on=self._on_call,
            model="default",
            tools=tool_specs(voice=True),
            wave=True,
            ptt=self.ptt,
            history=hist if hist else None,
            long_replies=True,
        )
        self.a.redraw(RD_FAST)

    def _on_call(self, what: str, v: Any) -> None:
        if what == "state":
            self.call_state = str(v)
            if self.call_state == "thinking":
                self.send_pending = False
                self.draft_open = False
                self.pieces_out = 0
                self.live_partial = ""
                self.follow = True
            elif self.call_state in ("speaking", "hearing"):
                self.send_pending = False
                self.tool_status = ""
            elif self.call_state == "listening" and not self.pieces_out:
                self.tool_status = ""
        elif what == "holding":
            try:
                self.pieces_out = int(v)
            except (ValueError, TypeError):
                pass
        elif what == "partial":
            self.live_partial = str(v).strip()
            self.follow = True
        elif what == "saved":
            parts = str(v).split()
            try:
                self.saved_cnt = int(parts[0]) if len(parts) > 0 else 0
                self.saved_secs = int(parts[1]) if len(parts) > 1 else 0
            except ValueError:
                self.saved_cnt, self.saved_secs = 0, 0
            if self.saved_cnt > 0:
                self.send_pending = False
        elif what == "heard+":
            s = str(v)
            self.live_partial = ""
            if self.draft_open and self.turns and self.turns[-1]["role"] == "user":
                self.turns[-1]["text"] += " " + s
            else:
                self.turns.append({"role": "user", "text": s})
                self.draft_open = True
            self.follow = True
            self._check_spoken_approval(s)
            self._save_held()
        elif what == "heard":
            s = str(v)
            self.live_partial = ""
            if self.draft_open and self.turns and self.turns[-1]["role"] == "user":
                self.turns[-1]["text"] += " " + s
            else:
                self.turns.append({"role": "user", "text": s})
                self.draft_open = True
            self.follow = True
            self._check_spoken_approval(s)
            self._save_held()
        elif what in ("you", "typed"):
            s = str(v)
            self.live_partial = ""
            self.draft_open = False
            self.turns.append({"role": "user", "text": s})
            self.follow = True
            self._check_spoken_approval(s)
            self._save_held()
        elif what == "agent":
            s = str(v)
            self.send_pending = False
            self.tool_status = ""
            if self.turns and self.turns[-1]["role"] == "assistant":
                self.turns[-1]["text"] += " " + s
            else:
                self.turns.append({"role": "assistant", "text": s})
            self.follow = True
            self._save_held()
        elif what == "cut":
            self.tool_status = ""
            if self.turns and self.turns[-1]["role"] == "assistant":
                self.turns[-1]["text"] += "…"
            return
        elif what == "tool":
            self._handle_call_tool(v)
            return
        elif what == "unheard":
            self.live_partial = ""
            if not self.draft_open and self.pieces_out <= 0:
                self.send_pending = False
            self.note = "Nothing heard — hold or tap the dots while speaking"
        elif what == "err":
            self.note = str(v)
            self.send_pending = False
        elif what == "ending":
            self.call_state = "ending"
            return
        elif what == "ended":
            if self.live_partial and self.note:
                if self.draft_open and self.turns and self.turns[-1]["role"] == "user":
                    self.turns[-1]["text"] += " " + self.live_partial
                else:
                    self.turns.append({"role": "user", "text": self.live_partial})
                self._save_held()
            self.call_state = "off"
            self.holding = False
            self.pieces_out = 0
            self.draft_open = False
            self.send_pending = False
            self.live_partial = ""
            self.saved_cnt = 0
            self.saved_secs = 0
            self.tool_status = ""
            if self.note and ("headset" in self.note.lower() or "mic" in self.note.lower()):
                self.mode = "text"
                self._ensure_conv()
            self.a.redraw(RD_FLASH)
            return
        self.a.redraw(RD_FAST)

    def _handle_call_tool(self, v: Any) -> None:
        if isinstance(v, dict):
            tid = str(v.get("id", ""))
            name = str(v.get("name", ""))
            args = v.get("input") if isinstance(v.get("input"), dict) else {}
        else:
            parts = str(v).split(" ", 2)
            if len(parts) < 2:
                return
            tid, name = parts[0], parts[1]
            try:
                args = json.loads(parts[2]) if len(parts) > 2 and parts[2].strip() else {}
            except ValueError:
                args = {}
        if not tid or not name:
            return
        self.tool_status = name.replace("_", " ")
        self.a.redraw(RD_FAST)
        res = self.dispatcher.run(name, args)
        if len(res) > 7000:
            res = res[:6900] + "\n[Truncated]"
        self.a.call_result(tid, res)
        self.tool_status = ""
        self.a.redraw(RD_FAST)

    # ---- Text fallback mode (Studio-only agentkit.run_turn, used ONLY when no mic is connected) ----
    def _ensure_conv(self) -> None:
        if self.conv is not None:
            return
        p = os.path.join(self.a.data, "text-conv.jsonl")
        self.conv = agentkit.Conversation(p)
        if not self.conv.messages and self.turns:
            for t in self.turns:
                if t.get("role") in ("user", "assistant") and t.get("text"):
                    self.conv.messages.append({"role": t["role"], "content": t["text"]})

    def _send_text(self, text: str) -> None:
        msg = (text or "").strip()
        if not msg or self.active_turn:
            return
        self._ensure_conv()
        assert self.conv is not None
        self.note = ""
        self.turns.append({"role": "user", "text": msg})
        self.conv.user(f"{msg}\n\n{agentkit.stamp()}", shown=msg)
        self.ed_id = f"asst-{int(time.time() * 1000)}"
        self.ed_text = ""
        self.draft_text = ""
        self.live_reply = ""
        self.follow = True
        self._save_held()

        tools_map: dict[str, tuple[dict[str, Any], Any]] = {}
        for spec in tool_specs(voice=False):
            nm = spec["name"]
            tools_map[nm] = (
                {"description": spec["description"], "input_schema": spec["input_schema"]},
                lambda inp, _nm=nm: self.dispatcher.run(_nm, inp),
            )

        def on_turn(what: str, val: Any) -> None:
            if what == "delta":
                self.live_reply += str(val)
                self.follow = True
                self.a.redraw(RD_FAST)
            elif what == "tool":
                self.tool_status = str(val.get("name", "")).replace("_", " ") if isinstance(val, dict) else "working"
                self.a.redraw(RD_FAST)
            elif what == "done":
                self.active_turn = None
                self.tool_status = ""
                final = self.live_reply.strip()
                if not final and self.conv and self.conv.messages:
                    final = agentkit.text_of(self.conv.messages[-1]).strip()
                if final:
                    self.turns.append({"role": "assistant", "text": final})
                self.live_reply = ""
                self.follow = True
                self._save_held()
                self.a.redraw(RD_FAST)
            elif what == "err":
                self.active_turn = None
                self.tool_status = ""
                self.note = str(val)
                self.live_reply = ""
                self.a.redraw(RD_FAST)
            elif what == "stopped":
                self.active_turn = None
                self.tool_status = ""
                if self.live_reply.strip():
                    self.turns.append({"role": "assistant", "text": self.live_reply.strip() + " [stopped]"})
                self.live_reply = ""
                self._save_held()
                self.a.redraw(RD_FAST)

        self.active_turn = agentkit.run_turn(
            self.a,
            self.conv,
            model="default",
            system=self._build_system(voice=False),
            tools=tools_map,
            on=on_turn,
        )
        self.a.redraw(RD_FAST)

    # ---- Drawing ----
    def _draw_voice_btn(self, d: Draw) -> None:
        """Native speaking-head + ▾ voice/speed selector right next to the title (matches Agent & Academy)."""
        self.vx = 76.0 + self.a.text_w(SEMI, 15.0, "Assistant") + 18.0
        x = self.vx
        y = (HEADER_H - kit.TTS_S) / 2.0 - 1.0
        w_tot = kit.TTS_S + kit.TTS_CARET
        d.round_rect(x, y, w_tot, kit.TTS_S, 16, BLACK)
        d.line(x + kit.TTS_S, y + 14, x + kit.TTS_S, y + kit.TTS_S - 14, 1.5, GRAY)
        cx = x + kit.TTS_S + kit.TTS_CARET / 2.0 - 2.0
        cy = y + kit.TTS_S / 2.0 + 3.0
        d.polygon([cx - 9, cy - 5, cx + 9, cy - 5, cx, cy + 6], WHITE)
        d.glyph("speaking_head", x + kit.TTS_S / 2.0, y + kit.TTS_S / 2.0, kit.TTS_S * 0.66, WHITE)
        d.hot(HOT_VOICE, x, y, w_tot, kit.TTS_S, 16)

    def draw(self, d: Draw) -> None:
        d.fill_rect(0, 0, DW, DH, WHITE)
        d.header_n("Assistant", [("+", HOT_NEW)])
        self._draw_voice_btn(d)

        w = DW - 2 * MARGIN
        y = HEADER_H + 10.0

        if self.note:
            d.text_wrap(SANS, 8.5, MARGIN, y, w, 2, 0, LEFT, BLACK, self.note)
            y += 38.0

        # Footer geometry (vglyph rows=3 is 7 dot rows * 12 = 84 high; + 2*GPAD = 108)
        if self.mode == "voice":
            bh2 = 108.0
            by = DH - 22.0 - bh2
            sy = by - 48.0
            footer_top = sy - 10.0
        else:
            box_h = 84.0
            bot_y = (KB_TOP - 8.0) if self.kb_up else (DH - 20.0)
            ed_y = bot_y - box_h
            footer_top = ed_y - 10.0

        # Offline saved-audio glyph card (when Wi-Fi drops while recording/transcribing)
        if self.saved_cnt > 0 and footer_top - y > 160:
            sh = 74.0
            scy = footer_top - sh - 6.0
            self._draw_saved_audio_card(d, MARGIN, scy, w, sh)
            footer_top = scy - 6.0

        # Interactive Proposal Card (Approve via tap OR spoken "approved")
        if self.prop_state == "pending" and self.proposal:
            card_h = 176.0
            cy = footer_top - card_h - 8.0
            self._draw_proposal(d, MARGIN, cy, w, card_h, self.proposal)
            footer_top = cy - 8.0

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

    def _draw_saved_audio_card(self, d: Draw, x: float, y: float, w: float, h: float) -> None:
        on_net = self.a.wifi()[0] >= 2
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

    def _draw_proposal(self, d: Draw, x: float, y: float, w: float, h: float, prop: dict[str, Any]) -> None:
        d.round_rect(x + 4, y + 6, w, h, 14, LIGHT)
        d.round_rect(x, y, w, h, 14, PALE if prop.get("card_kind") == "todo" else WHITE)
        d.round_frame(x, y, w, h, 14, 2.5, BLACK)
        d.text_box(SEMI, 9.0, x + 18, y + 10, w - 36, 28, LEFT, DARK, prop.get("head", "Approve change?"))
        d.text_wrap(SEMI, 11.5, x + 18, y + 40, w - 36, 2, 0, LEFT, BLACK, prop.get("title", ""))
        if prop.get("when"):
            d.text_box(SANS, 8.5, x + 18, y + 84, w - 36, 24, LEFT, DARK, prop["when"])
        bw = (w - 52) / 2
        by = y + h - 62
        d.small_button(HOT_PROP_NO, x + 18, by, bw, 50, prop.get("no", "Dismiss"), 0)
        d.small_button(HOT_PROP_YES, x + 34 + bw, by, bw, 50, prop.get("yes", "Approve"), 1)

    def _draw_desk(self, d: Draw, x: float, y: float, w: float, h: float, bar_h: float) -> None:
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

    def _draw_transcript(self, d: Draw, x: float, y: float, w: float, view_h: float) -> None:
        self.vis_hot_map = {}
        if view_h < 30:
            return
        rows = [dict(r) for r in self.turns]
        if self.live_partial:
            if self.draft_open and rows and rows[-1].get("role") == "user":
                rows[-1]["text"] = f"{rows[-1]['text']} {self.live_partial}…"
            else:
                rows.append({"role": "user", "text": f"{self.live_partial}…"})
        if self.live_reply:
            rows.append({"role": "assistant", "text": self.live_reply})
        elif self.active_turn or self.call_state == "thinking" or self.send_pending:
            rows.append({"role": "note", "text": f"{self.tool_status}…" if self.tool_status else "Thinking…"})

        if not rows:
            prompt = (
                "Speak naturally — ask about your schedule, recipes, training, home upkeep, or plans."
                if self.mode == "voice"
                else "No headset connected — type anything to talk with your private local Assistant."
            )
            d.text_wrap(SANS, 9.5, x + 20, y + 24, w - 40, 4, 0, CENTRE, DARK, prompt)
            self.scroll_max = 0.0
            return

        heights: list[float] = []
        for r in rows:
            role, txt = r.get("role", "assistant"), str(r.get("text", ""))
            if role == "user":
                tw = w * 0.78 - 2 * BUB_PX
                h = self.a.text_lines(SANS, LINE_PT, tw, txt) * self.a.line_h(SANS, LINE_PT) + 2 * BUB_PY + 16
            elif role == "saved":
                h = 40.0
            elif role == "visual":
                h = 56.0
            elif role == "note":
                h = self.a.text_lines(SANS, 8.5, w, txt) * self.a.line_h(SANS, 8.5) + 14
            else:
                h = self.a.rich_h(w, txt, pt=LINE_PT) + 18
            heights.append(h)

        total = sum(heights) + 8
        self.scroll_max = max(0.0, total - view_h)
        if self.follow:
            self.scroll_off = self.scroll_max
        else:
            self.scroll_off = max(0.0, min(self.scroll_off, self.scroll_max))

        ly = y + 4 - self.scroll_off
        vis_hot_n = 0
        with d.clip(0, y, DW, view_h):
            for r, h in zip(rows, heights):
                if ly + h > y - 4 and ly < y + view_h:
                    role, txt = r.get("role", "assistant"), str(r.get("text", ""))
                    if role == "user":
                        tw = w * 0.78 - 2 * BUB_PX
                        one = self.a.text_w(SANS, LINE_PT, txt)
                        bw = min(one, tw) + 2 * BUB_PX
                        bx = x + w - bw
                        d.round_rect(bx, ly, bw, h - 14, 18, WHITE)
                        d.round_frame(bx, ly, bw, h - 14, 18, 2, BLACK)
                        d.text_wrap(SANS, LINE_PT, bx + BUB_PX, ly + BUB_PY, bw - 2 * BUB_PX + 2, 0, 0, LEFT, BLACK, txt)
                    elif role == "saved":
                        # Quiet, unobtrusive inline pill showing a background note/list edit really happened
                        lbl = f"✓  {txt}"
                        pw = min(w, self.a.text_w(SEMI, 8.0, lbl) + 28.0)
                        ph = 30.0
                        d.round_rect(x, ly + 2, pw, ph, 15, PALE)
                        d.round_frame(x, ly + 2, pw, ph, 15, 1.0, LIGHT)
                        d.text_box(SEMI, 8.0, x + 14, ly + 2, pw - 28, ph, LEFT, DARK, lbl)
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
                        d.rich(x, ly, w, txt, pt=LINE_PT)
                ly += h

        if self.scroll_max > 4 and view_h > 40:
            sh = max(28.0, view_h * view_h / total)
            sby = y + (view_h - sh) * (self.scroll_off / self.scroll_max)
            d.round_rect(DW - 12, y, 4, view_h, 2, LIGHT)
            d.round_rect(DW - 12, sby, 4, sh, 2, GRAY)

    def _draw_footer(self, d: Draw, w: float) -> None:
        if self.mode == "voice":
            bh2 = 108.0
            by = DH - 22.0 - bh2
            sy = by - 48.0
            in_call = self.call_state != "off"
            if in_call:
                held = self.holding or self.call_state == "hearing"
                if self.ptt:
                    cols = max(8, int((w - SEND_W - 20 - 2 * GPAD) / 12))
                    gw = cols * 12 + 2 * GPAD
                    self.gbox = (MARGIN, by, gw, bh2)
                    d.round_frame(MARGIN, by, gw, bh2, 22, 6 if held else 2.5, BLACK)
                    d.vglyph(MARGIN + GPAD, by + GPAD, rows=3, cols=cols)
                    can_send = (
                        (self.draft_open or self.pieces_out > 0 or self.call_state == "hearing" or bool(self.live_partial))
                        and not self.send_pending
                        and self.call_state != "ending"
                        and self.saved_cnt == 0
                    )
                    sx = DW - MARGIN - SEND_W
                    if can_send:
                        d.button(HOT_SEND, sx, by, SEND_W, bh2, "Send", 1)
                    else:
                        d.round_rect(sx, by, SEND_W, bh2, 18, WHITE)
                        d.round_frame(sx, by, SEND_W, bh2, 18, 2, LIGHT)
                        d.text_box(SEMI, 13, sx + 8, by, SEND_W - 16, bh2, CENTRE, GRAY, "Send")
                else:
                    self.gbox = (0.0, 0.0, 0.0, 0.0)
                    d.vglyph((DW - 52 * 12) / 2, by + GPAD, rows=3, cols=0)
                s1 = (
                    "Connecting…" if self.call_state == "starting"
                    else "Hearing you" if held
                    else "" if self.call_state == "thinking" or self.send_pending
                    else "Writing out…" if self.ptt and self.pieces_out > 0
                    else ("Hold or tap dots to talk" if self.ptt else "Listening") if self.call_state == "listening"
                    else "Speaking" if self.call_state == "speaking"
                    else "Ending…"
                )
                pl = "Push to talk: On" if self.ptt else "Push to talk: Off"
                pw = self.a.text_w(SANS, 8.5, pl) + 34
                ph = 42.0
                px = DW - MARGIN - pw
                if s1:
                    d.text_box(SEMI, 9.5, MARGIN, sy, px - MARGIN - 12, 42, LEFT, BLACK, s1)
                if self.ptt:
                    d.round_rect(px, sy, pw, ph, ph / 2, BLACK)
                else:
                    d.round_frame(px, sy, pw, ph, ph / 2, 2, BLACK)
                d.text_box(SANS, 8.5, px, sy, pw, ph, CENTRE, WHITE if self.ptt else BLACK, pl)
                d.hot_shape(HOT_PTT, px - 8, sy - 8, pw + 16, ph + 16, px, sy, pw, ph, ph / 2)
            else:
                self.gbox = (0.0, 0.0, 0.0, 0.0)
                d.button(HOT_CALL_RETRY, MARGIN, by, w, bh2, "Start voice call", 1)
        else:
            self.gbox = (0.0, 0.0, 0.0, 0.0)
            box_h = 84.0
            bot_y = (KB_TOP - 8.0) if self.kb_up else (DH - 20.0)
            ed_y = bot_y - box_h
            btn_w = 128.0
            ed_w = w - btn_w - 14
            d.round_frame(MARGIN, ed_y, ed_w, box_h, 20, 2, BLACK)
            d.editor(
                self.ed_id, MARGIN + 14, ed_w - 28, 10.5, ed_y + 10,
                DH - 28.0, KB_TOP - 16.0, kb=self.kb_up, text=self.ed_text,
                fx=MARGIN + 8, fw=ed_w - 16, single=1,
            )
            if self.active_turn:
                d.small_button(HOT_TYPE_STOP, MARGIN + ed_w + 14, ed_y + 10, btn_w, 64, "Stop", 1)
            else:
                d.small_button(HOT_TYPE_SEND, MARGIN + ed_w + 14, ed_y + 10, btn_w, 64, "Send", 1)

    # ---- Events ----
    def event(self, e: Ev) -> None:
        if e.text is not None:
            self.draft_text = e.text

        # Voice/speed dropdown card captures taps while open
        if self.voice_card_open and e.type == "tap":
            if kit.voice_card_tap(self.a, e.hot, self._voice_changed):
                self.a.redraw(RD_FAST)
                return
            self.voice_card_open = False
            self.a.redraw(RD_FAST)
            return

        # Hold-to-talk + quick-tap-to-lock PTT on the voice glyph box
        if self.mode == "voice" and not self.voice_card_open and self.call_state not in ("off", "starting", "ending") and self.ptt:
            gx, gy, gw, gh = self.gbox
            if e.type == "down" and gw > 0 and gx <= e.x0 < gx + gw and gy <= e.y0 < gy + gh:
                self.holding = True
                self.follow = True
                self.a.call_talk()
                self.a.redraw(RD_FAST)
                return
            if e.type == "up" and self.holding:
                self.holding = False
                if self.call_state == "hearing":
                    self.a.call_pause()
                    if not self.pieces_out:
                        self.pieces_out = 1
                self.a.redraw(RD_FAST)
                return

        if e.type == "kb":
            self.kb_up = bool(e.v)
            self.a.redraw(RD_FAST)
            return

        if e.type == "enter" and self.mode == "text":
            self._send_text(e.text or self.draft_text)
            return

        if e.type == "swipe" and e.dir in ("u", "d"):
            dx, dy, dw, dh = self.desk_rect
            if dh > 0 and self.desk_max_off > 4 and dy <= e.y0 <= dy + dh:
                step = dh * 0.78
                self.desk_off = max(0.0, min(self.desk_max_off, self.desk_off + (step if e.dir == "u" else -step)))
                self.a.redraw(RD_FAST)
                return
            if self.scroll_max > 4 and self.tx_top <= e.y0 <= self.tx_bot:
                step = (self.tx_bot - self.tx_top) * 0.78
                self.scroll_off = max(0.0, min(self.scroll_max, self.scroll_off + (step if e.dir == "u" else -step)))
                self.follow = self.scroll_off >= self.scroll_max - 4
                self.a.redraw(RD_FAST)
                return

        if e.type != "tap":
            return

        if e.hot == HOT_BACK:
            # Default: silently hold the session and go back (no popup)
            if self.a.calling():
                self.a.call_end()
            if self.active_turn:
                self.active_turn.stop()
                self.active_turn = None
            self._save_held()
            self.a.pop()
            return

        if e.hot == HOT_VOICE:
            self.voice_card_open = not self.voice_card_open
            self.a.redraw(RD_FAST)
            return

        if e.hot == HOT_NEW:
            if not self.turns and not self.visuals:
                return
            kit.Confirm.ask(
                self.a, e,
                "Start a fresh chat?",
                "Your saved notes stay.",
                self._start_fresh,
                yes="Start fresh",
            )
            return

        if e.hot == HOT_DESK_EXPAND and self.active_vis is not None:
            self.desk_full = not self.desk_full
            self.desk_off = 0.0
            self.a.redraw(RD_FAST)
            return

        if e.hot == HOT_DESK_CLOSE and self.active_vis is not None:
            self._hide_visual()
            return

        if e.hot == HOT_DESK_PREV and self.active_vis is not None and self.active_vis > 0:
            self._show_visual_idx(self.active_vis - 1)
            return

        if e.hot == HOT_DESK_NEXT and self.active_vis is not None and self.active_vis + 1 < len(self.visuals):
            self._show_visual_idx(self.active_vis + 1)
            return

        if e.hot == HOT_DESK_SHOW_ALL and self.visuals:
            idx = self.last_vis if 0 <= self.last_vis < len(self.visuals) else len(self.visuals) - 1
            self._show_visual_idx(idx)
            return

        if e.hot in self.vis_hot_map:
            vidx = self.vis_hot_map[e.hot]
            if self.active_vis == vidx:
                self._hide_visual()
            else:
                self._show_visual_idx(vidx)
            return

        if e.hot == HOT_SAVED_RETRY and self.saved_cnt > 0:
            self.a.call_retry()
            self.a.redraw(RD_FAST)
            return

        if e.hot == HOT_PROP_YES:
            self._approve_proposal()
            return

        if e.hot == HOT_PROP_NO:
            self._dismiss_proposal()
            return

        if e.hot == HOT_PTT and self.call_state != "off":
            self.ptt = not self.ptt
            self.a.call_ptt(self.ptt)
            self._save_held()
            self.a.redraw(RD_FAST)
            return

        if e.hot == HOT_SEND and self.call_state not in ("off", "ending"):
            if (self.draft_open or self.pieces_out > 0 or self.call_state == "hearing" or self.live_partial) and not self.send_pending and self.saved_cnt == 0:
                self.send_pending = True
                self.follow = True
                self.a.call_send()
                self.a.redraw(RD_FAST)
            return

        if e.hot == HOT_CALL_RETRY and self.call_state == "off":
            self._start_call()
            return

        if e.hot == HOT_TYPE_SEND and self.mode == "text":
            self._send_text(self.draft_text)
            return

        if e.hot == HOT_TYPE_STOP and self.active_turn:
            self.active_turn.stop()
            return


class DocScreen(Screen):
    """Read-only Markdown viewer for Assistant files (no on-device editing)."""

    name = "assistant_doc"
    moves = True

    def __init__(self, app: "AssistantApp", rel_path: str) -> None:
        super().__init__(app)
        self.a: AssistantApp = app
        self.rel_path = rel_path
        self.title = os.path.basename(rel_path)
        self.content = ""
        self.off = 0.0
        self.max_off = 0.0

    def enter(self) -> None:
        try:
            self.content = self.a.cab.read_raw(self.rel_path)
            self.title = self.a.cab._first_title(self.a.cab.abs_path(self.rel_path))
        except OSError:
            self.content = "_Could not open note._"
        self.off = 0.0

    def draw(self, d: Draw) -> None:
        d.fill_rect(0, 0, DW, DH, WHITE)
        d.header(self.title[:22], "Talk", HOT_TALK_DOC)
        w = DW - 2 * MARGIN
        y = HEADER_H + 12.0
        d.text_box(SANS, 8.5, MARGIN, y, w, 26, LEFT, GRAY, f"{self.rel_path} · Read-only")
        y += 30.0
        d.hline(MARGIN, DW - MARGIN, y, 1, LIGHT)
        y += 12.0
        vh = DH - y - 24.0
        tot = self.a.rich_h(w, self.content, pt=10.5)
        self.max_off = max(0.0, tot - vh)
        self.off = max(0.0, min(self.off, self.max_off))
        with d.clip(0, y, DW, vh):
            d.rich(MARGIN, y - self.off, w, self.content, pt=10.5, y0=self.off - 40, y1=self.off + vh + 40)
        if self.max_off > 4 and vh > 40:
            sh = max(32.0, vh * vh / (vh + self.max_off))
            sby = y + (vh - sh) * (self.off / self.max_off)
            d.round_rect(DW - 12, y, 4, vh, 2, LIGHT)
            d.round_rect(DW - 12, sby, 4, sh, 2, GRAY)

    def event(self, e: Ev) -> None:
        if e.type == "swipe" and e.dir in ("u", "d") and self.max_off > 4:
            step = (DH - HEADER_H - 80) * 0.8
            self.off = max(0.0, min(self.max_off, self.off + (step if e.dir == "u" else -step)))
            self.a.redraw(RD_FAST)
            return
        if e.type == "key" and e.key in ("pageup", "pagedown") and self.max_off > 4:
            step = (DH - HEADER_H - 80) * 0.85
            self.off = max(0.0, min(self.max_off, self.off + (-step if e.key == "pageup" else step)))
            self.a.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.a.pop()
        elif e.hot == HOT_TALK_DOC:
            self.a.push(SessionScreen, self.rel_path)


class FilesScreen(Screen):
    """Read-only browser of the Assistant's notes organized by area of life."""

    name = "assistant_files"

    def __init__(self, app: "AssistantApp") -> None:
        super().__init__(app)
        self.a: AssistantApp = app
        self.rows: list[dict[str, Any]] = []
        self.page = 0
        self.show_archive = False

    def enter(self) -> None:
        self._refresh()

    def resume(self) -> None:
        self._refresh()

    def _refresh(self) -> None:
        self.rows = self.a.cab.list_files(include_archive=self.show_archive)
        per = self._per()
        pages = max(1, (len(self.rows) + per - 1) // per)
        if self.page >= pages:
            self.page = pages - 1

    def _per(self) -> int:
        return 7

    def draw(self, d: Draw) -> None:
        d.fill_rect(0, 0, DW, DH, WHITE)
        d.header("Assistant Files", "Archive" if not self.show_archive else "Active", HOT_ARCHIVE_TOGGLE)
        w = DW - 2 * MARGIN
        y = HEADER_H + 14.0
        d.text_box(SANS, 9.0, MARGIN, y, w, 30, LEFT, GRAY, "Read-only notes · Tap to view or talk about one")
        y += 36.0
        d.hline(MARGIN, DW - MARGIN, y, 2, BLACK)
        y += 8.0

        if not self.rows:
            d.text_wrap(SANS, 10.5, MARGIN + 30, y + 80, w - 60, 0, 0, CENTRE, DARK, "No notes here yet.")
            return

        per = self._per()
        first = self.page * per
        row_h = 104.0
        for k, r in enumerate(self.rows[first:first + per]):
            ry = y + k * row_h
            folder = r["folder"] or "Core"
            when = time.strftime("%b %d, %Y", time.localtime(r["mtime"]))
            sub = f"{folder} · {r['path']} · {when}"
            d.text_box(SEMI, 11.5, MARGIN, ry + 10, w, 42, LEFT, BLACK, r["title"])
            d.text_box(SANS, 9.0, MARGIN, ry + 54, w, 34, LEFT, DARK, sub)
            d.hline(MARGIN, DW - MARGIN, ry + row_h - 2, 1.5, LIGHT)
            d.hot(HOT_FILE_ROW0 + k, MARGIN - 12, ry + 2, w + 24, row_h - 6, 14)

        pages = max(1, (len(self.rows) + per - 1) // per)
        if pages > 1:
            d.pager(DH - 74, self.page, pages)

    def event(self, e: Ev) -> None:
        per = self._per()
        pages = max(1, (len(self.rows) + per - 1) // per)
        np = slate.pager_event(e, self.page, pages)
        if np is not None:
            self.page = np
            self.a.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.a.close()
            return
        if e.hot == HOT_ARCHIVE_TOGGLE:
            self.show_archive = not self.show_archive
            self.page = 0
            self._refresh()
            self.a.redraw(RD_FAST)
            return
        k = e.hot - HOT_FILE_ROW0
        idx = self.page * per + k
        if 0 <= k < per and idx < len(self.rows):
            self.a.push(DocScreen, self.rows[idx]["path"])


class AssistantApp(kit.App):
    id = "assistant"
    home = SessionScreen

    def setup(self) -> None:
        self.cab = Cabinet(os.path.join(self.data, "cabinet"))
        self.rad = RadicaleStore(self)


def goto_session(a: AssistantApp) -> None:
    if a.stack and isinstance(a.stack[-1], SessionScreen):
        return
    if a.stack:
        a.replace_top(SessionScreen)
    else:
        a.push(SessionScreen)


def goto_files(a: AssistantApp) -> None:
    if a.stack:
        a.replace_top(FilesScreen)
    else:
        a.push(FilesScreen)


def goto_doc(a: AssistantApp, path: str) -> None:
    goto_files(a)
    a.push(DocScreen, path)


app = AssistantApp()
