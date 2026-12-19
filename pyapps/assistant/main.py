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
import time
from typing import Any, Callable

import kit
import sessionkit
import sessionlog as sessions
import slate
import views
from sessionkit import *   # (the screen's constants and hot ids, which the screens below share)
from sessionkit import _fmt_time, _is_placeholder, _pop_seed_inbox, goto_seed, goto_session
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, KB_TOP, LEFT, LIGHT,
    MARGIN, PALE, RD_FAST, RD_FLASH, RIGHT, SANS, SEMI, WHITE, Draw, Ev, Screen,
)

from cabinet import Cabinet
import calread
import consolidate
from prompts import ToolDispatcher, system_prompt, tool_specs
from radicale import RadicaleStore


class SessionScreen(sessionkit.SessionScreen):
    """The Assistant's session: the personal voice. Its instructions hold the owner's notes' index and schedule, its
    tools are the cabinet, the calendars and the tickets (prompts.py), and its cards change the owner's calendar and
    list only on a tap."""
    name = "assistant_session"
    title = "Assistant"
    hint_voice = "Speak naturally — ask about your schedule, recipes, training, home upkeep, or plans."
    hint_typed = "No headset connected — type anything to talk with your private local Assistant."

    def make_dispatcher(self) -> ToolDispatcher:
        return ToolDispatcher(
            app=self.a,
            cabinet=self.a.cab,
            rad=self.a.rad,
            on_visual=self._add_visual,
            on_saved=self._add_saved_badge,
            on_proposal=self._add_proposal,
            on_tool_activity=self._add_tool_activity,
            answer_proposals=self._answer_proposals,
        )

    def on_begin(self) -> None:
        self.a.rad.sync()

    def do_proposal(self, prop: dict[str, Any]) -> None:
        calread.execute_proposal(self.a, prop)

    def seed_preview(self) -> bool:
        pv = self.preview_kind or os.environ.get("CYBERSLATE_ASSISTANT_PREVIEW", "")
        if (self.a.preview or self.preview_kind) and pv in ("desk", "proposal", "detail", "saved", "paused", "held", "continuous", "audio_bubble", "offline_text", "offline_voice"):
            self._seed_preview(pv)
            return True
        return False

    def _seed_preview(self, kind: str = "desk") -> None:
        self._session_started = True
        self.preview_kind = kind
        self.mode = "voice" if kind in ("desk", "saved", "paused", "held", "continuous", "offline_voice") else "text"
        self.call_state = "hearing" if kind == "offline_voice" else ("listening" if self.mode == "voice" else "off")
        self._last_online = kind not in ("offline_text", "offline_voice")
        self._last_mic_ready = kind == "offline_voice"
        if kind == "offline_text":
            self.visuals = []
            self.active_vis = None
            self.turns = [{"role": "user", "text": "Remind me to buy olive oil and limes before dinner.", "unsent": True}]
            return
        if kind == "offline_voice":
            self.visuals = []
            self.active_vis = None
            self.dock.continuous = True
            self.dock.holding = False
            self.dock.timer_set(15.0)
            self.turns = [{"role": "user", "audio": "S-20261217-143000-1.wav", "secs": 12, "text": "", "pending": True}]
            return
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
        self.active_vis = 0 if kind == "desk" else None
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
        elif kind == "audio_bubble":
            self.turns.append({"role": "user", "audio": "S-20261216-170500-1.wav", "secs": 18, "text": "", "pending": True})
            self.dock.continuous = False
            self.dock.holding = False
            self.live_partial = "Also let's check what we need from the store for tonight's dinner"
        elif kind == "paused":
            self.dock.continuous = False
            self.dock.holding = False
            self.dock.timer_set(25.0)
            self.draft_open = True
            self.turns.append({"role": "user", "text": "Can you also add coconut milk to my shopping list?"})
        elif kind == "held":
            self.dock.continuous = False
            self.dock.holding = True
            self.dock.timer_set(25.0)
            self.call_state = "hearing"
            self.live_partial = "Can you also check what's on my calendar tomorrow morning"
        elif kind == "continuous":
            self.dock.continuous = True
            self.dock.holding = False
            self.dock.timer_set(40.0)
            self.call_state = "hearing"
            self.live_partial = "Let's plan out the training schedule for the rest of the week"
        if kind in ("proposal", "detail"):
            self.mode = "voice"
            self.call_state = "listening"
            self.visuals = []
            self.active_vis = None
            self.turns = [
                {"role": "user", "text": "Remind me to pick up my hiking boots on Saturday and add a note on my bike pump to-do for a dual-valve gauge."},
                {"role": "assistant", "text": "Let me check your to-do list and prepare both updates.", "seg": 1},
                {"role": "tool", "icon": "cal", "text": "Checked calendar & to-dos", "after_seg": 1},
                {
                    "role": "proposal",
                    "prop_id": "p-prev-1",
                    "state": "pending",
                    "after_seg": 1,
                    "prop": {
                        "card_kind": "todo",
                        "head": "Add to your personal To-do list?",
                        "title": "Pick up hiking boots from repair",
                        "when": "2026-11-14",
                        "details": "Shop closes at 5 PM; bring claim slip.",
                        "yes": "Approve",
                        "no": "Dismiss",
                        "what": "adding to-do \"Pick up hiking boots from repair\"",
                        "done": "Approved and added to your To-do list: \"Pick up hiking boots from repair\".",
                        "open_calendar": False,
                        "inbox": {"kind": "todo_add", "title": "Pick up hiking boots from repair", "due": "2026-11-14"},
                    },
                },
                {
                    "role": "proposal",
                    "prop_id": "p-prev-2",
                    "state": "pending",
                    "after_seg": 1,
                    "prop": {
                        "card_kind": "todo",
                        "head": "Update this personal to-do?",
                        "title": "Order floor bike pump",
                        "when": "",
                        "details": "Note: Presta and Schrader dual valve with pressure gauge.",
                        "yes": "Approve",
                        "no": "Dismiss",
                        "what": "updating to-do \"Order floor bike pump\"",
                        "done": "Approved: updated to-do \"Order floor bike pump\".",
                        "open_calendar": False,
                        "inbox": {"kind": "todo_edit", "uid": "demo-1", "title": "Order floor bike pump"},
                    },
                },
                {"role": "assistant", "text": "Both cards are inline above — approve either one with a tap.", "seg": 2, "after_tool": True},
                {
                    "role": "saved",
                    "text": "Ticket #42 · Keep audio warm on new chat",
                    "meta": {
                        "kind": "ticket",
                        "number": 42,
                        "id": "T-20261112-102000",
                        "title": "Keep audio warm on new chat",
                        "body": "Keep audio warm on new chat\n\nPressing the plus button clears the thread in-session without tearing down Bluetooth headphones or playing disconnect/reconnect beeps.",
                        "created": "2026-11-12 10:20",
                    },
                },
            ]
            if kind == "detail":
                def _open_detail() -> None:
                    self.a.backdrop()
                    self.detail_modal = self.build_detail(len(self.turns) - 1)
                    self.a.redraw(RD_FAST)
                self.a.after_frame(_open_detail)

    def build_detail(self, turn_idx: int) -> dict[str, Any] | None:
        if not (0 <= turn_idx < len(self.turns)):
            return None
        t = self.turns[turn_idx]
        meta = dict(t.get("meta") or {})
        if not meta and t.get("role") == "proposal" and t.get("prop"):
            meta = {"kind": "proposal", "proposal": dict(t["prop"]), "reverted": False}
        if not meta:
            return None
        kind = str(meta.get("kind") or "")
        reverted = bool(meta.get("reverted"))
        head, title, sub, body, undo_label = "Details", str(t.get("text") or ""), "", "", ""
        if kind == "ticket":
            num = int(meta.get("number") or 0)
            head = f"System Ticket #{num}" if num else "System Ticket"
            title = str(meta.get("title") or "")
            sub = str(meta.get("created") or "")
            body = str(meta.get("body") or "")
            if num:
                try:
                    rows = self.a.tickets_read(status="all", limit=0)
                    hit = next((r for r in rows if int(r.get("number", 0)) == num), None)
                    if hit:
                        sub = f"{hit.get('created', '')} · {hit.get('status', 'open')}"
                        body = str(hit.get("body") or body)
                except Exception:
                    pass
            if body.startswith(title):
                body = body[len(title):].strip()
        elif kind == "proposal":
            prop = meta.get("proposal") or {}
            inbox = prop.get("inbox") or {}
            ik = str(inbox.get("kind") or "")
            head = "Personal Calendar Event" if prop.get("card_kind") == "event" else "Personal To-do"
            title = str(prop.get("title") or "")
            sub = str(prop.get("when") or "")
            body = str(prop.get("details") or inbox.get("notes") or prop.get("done") or "")
            if not reverted and ik in ("todo_edit", "todo_delete", "todo_add"):
                undo_label = "Revert" if ik == "todo_edit" else "Restore" if ik == "todo_delete" else "Undo (remove)"
        elif kind == "note":
            head = "Personal Note"
            title = str(meta.get("title") or meta.get("path") or "")
            rel = str(meta.get("path") or "")
            rev = str(meta.get("rev") or "")
            sub = f"{rel} · rev {rev}" if rev else rel
            body = str(meta.get("summary") or "")
            try:
                raw = self.a.cab.read_raw(rel).strip()
                if raw:
                    body = (body + "\n\n" + raw[:700]).strip() if body else raw[:700]
            except OSError:
                pass
            if not reverted and meta.get("prev_rev"):
                undo_label = "Revert note"
        elif kind == "note_archive":
            head = "Archived Note"
            title = str(meta.get("title") or meta.get("path") or "")
            sub = str(meta.get("archive_path") or "")
            body = str(meta.get("reason") or "Archived from active notes.")
            if not reverted and meta.get("archive_path"):
                undo_label = "Restore note"
        elif kind == "rad_todo":
            head = "Assistant To-do"
            title = str(meta.get("title") or "")
            sub = f"Due {meta.get('due')}" if meta.get("due") else ""
            body = str(meta.get("notes") or "")
            if not reverted and meta.get("uid"):
                undo_label = "Mark done"
        elif kind == "rad_event":
            head = "Assistant Calendar"
            title = str(meta.get("title") or "")
            sub = f"{meta.get('date', '')} {meta.get('start', '')}".strip()
            body = str(meta.get("notes") or "")
        else:
            head = "Saved Item"
            title = str(meta.get("title") or t.get("text") or "")
        if reverted:
            sub = (f"{sub} · Reverted" if sub else "Reverted")
        return {
            "turn_idx": turn_idx,
            "kind": kind,
            "head": head,
            "title": title,
            "sub": sub,
            "body": body,
            "undo_label": undo_label,
            "meta": meta,
        }

    def undo_detail(self) -> None:
        m = self.detail_modal
        if not m:
            return
        turn_idx = int(m["turn_idx"])
        meta = m.get("meta") or {}
        kind = str(m.get("kind") or "")
        ok, msg = False, "Cannot undo this item"
        try:
            if kind == "proposal":
                ok, msg = calread.revert_proposal(self.a, meta.get("proposal") or {})
            elif kind == "note" and meta.get("prev_rev") and meta.get("path"):
                rel, _ = self.a.cab.restore(str(meta["prev_rev"]), str(meta["path"]))
                ok, msg = True, f"Reverted {rel}"
            elif kind == "note_archive" and meta.get("archive_path"):
                rel, _ = self.a.cab.restore("archive", str(meta["archive_path"]))
                ok, msg = True, f"Restored {rel}"
            elif kind == "rad_todo" and meta.get("uid"):
                it = self.a.rad.complete_todo(str(meta["uid"]))
                ok = it is not None
                msg = f"Completed \"{meta.get('title', '')}\"" if ok else "Item not found"
        except Exception as exc:
            ok, msg = False, str(exc)
        if ok and 0 <= turn_idx < len(self.turns):
            tm = self.turns[turn_idx].setdefault("meta", dict(meta))
            tm["reverted"] = True
            self._save_held()
        self.detail_modal = None
        self.a.toast(msg)
        self.a.redraw(RD_FAST)

    def build_system(self, voice: bool) -> str:
        sched = calread.read_schedule(self.a, days_back=0, days_ahead=7)
        extra = ""
        if self.seed_doc:
            extra = f"\n\n## Note Opened by User\nThe user just opened `{self.seed_doc}` and tapped Talk; read it if helpful.\n"
        return system_prompt(self.a.cab, self.a.rad, schedule_hint=sched, voice=voice) + extra


class DocScreen(Screen):
    """Read-only Markdown viewer for Assistant cabinet notes and archived sessions."""

    name = "assistant_doc"
    moves = True

    def __init__(self, app: "AssistantApp", rel_path: str = "", session_id: str = "") -> None:
        super().__init__(app)
        self.a: AssistantApp = app
        self.rel_path = rel_path
        self.session_id = session_id
        self.title = os.path.basename(rel_path) if rel_path else session_id
        self.content = ""
        self.off = 0.0
        self.max_off = 0.0

    def enter(self) -> None:
        if self.session_id:
            self.title, self.content = sessions.read_session_md(self.a.data, self.session_id)
        else:
            try:
                self.content = self.a.cab.read_raw(self.rel_path)
                self.title = self.a.cab._first_title(self.a.cab.abs_path(self.rel_path))
            except OSError:
                self.content = "_Could not open note._"
        self.off = 0.0

    def draw(self, d: Draw) -> None:
        d.fill_rect(0, 0, DW, DH, WHITE)
        if self.session_id:
            d.header(self.title[:26])
            sub = f"Archived session · {self.session_id} · Read-only"
        else:
            d.header(self.title[:22], "Talk", HOT_TALK_DOC)
            sub = f"{self.rel_path} · Read-only"
        w = DW - 2 * MARGIN
        y = HEADER_H + 12.0
        d.text_box(SANS, 8.5, MARGIN, y, w, 26, LEFT, GRAY, sub)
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
        elif e.hot == HOT_TALK_DOC and not self.session_id:
            self.a.push(SessionScreen, self.rel_path)


class FilesScreen(Screen):
    """Read-only browser of the Assistant's cabinet notes and archived sessions."""

    name = "assistant_files"

    def __init__(self, app: "AssistantApp", tab: int = 0) -> None:
        super().__init__(app)
        self.a: AssistantApp = app
        self.tab = 1 if tab == 1 else 0
        self.rows: list[dict[str, Any]] = []
        self.sessions: list[dict[str, Any]] = []
        self.page = 0
        self.show_archive = False

    def enter(self) -> None:
        self._refresh()

    def resume(self) -> None:
        self._refresh()

    def _active_list(self) -> list[dict[str, Any]]:
        return self.sessions if self.tab == 1 else self.rows

    def _refresh(self) -> None:
        self.rows = self.a.cab.list_files(include_archive=self.show_archive)
        self.sessions = sessions.list_sessions(self.a.data)
        per = self._per()
        cur = self._active_list()
        pages = max(1, (len(cur) + per - 1) // per)
        if self.page >= pages:
            self.page = pages - 1

    def _per(self) -> int:
        return 7

    def draw(self, d: Draw) -> None:
        d.fill_rect(0, 0, DW, DH, WHITE)
        if self.tab == 0:
            d.header("Assistant Files", "Archive" if not self.show_archive else "Active", HOT_ARCHIVE_TOGGLE)
        else:
            d.header("Assistant Files")
        w = DW - 2 * MARGIN
        d.text_tabs(HOT_TAB0, ["Notes", "Sessions"], self.tab)
        y = HEADER_H + 56.0
        d.hline(MARGIN, DW - MARGIN, y, 2, BLACK)
        y += 8.0

        cur = self._active_list()
        if not cur:
            empty = "No archived sessions yet." if self.tab == 1 else "No notes here yet."
            d.text_wrap(SANS, 10.5, MARGIN + 30, y + 80, w - 60, 0, 0, CENTRE, DARK, empty)
            return

        per = self._per()
        first = self.page * per
        row_h = 104.0
        for k, r in enumerate(cur[first:first + per]):
            ry = y + k * row_h
            if self.tab == 1:
                when = time.strftime("%b %d, %Y", time.localtime(r["started"])) + " · " + _fmt_time(r["started"])
                nt = int(r.get("turns") or 0)
                parts = [when, f"{nt} turn{'s' if nt != 1 else ''}"]
                src = r.get("source")
                if isinstance(src, dict) and src.get("app") == "journal":
                    en = src.get("entry")
                    parts.append(f"Journal #{en}" if en else "Journal")
                sub = " · ".join(parts)
            else:
                folder = r["folder"] or "Core"
                when = time.strftime("%b %d, %Y", time.localtime(r["mtime"]))
                sub = f"{folder} · {r['path']} · {when}"
            d.text_box(SEMI, 11.5, MARGIN, ry + 10, w, 42, LEFT, BLACK, r["title"])
            d.text_box(SANS, 9.0, MARGIN, ry + 54, w, 34, LEFT, DARK, sub)
            d.hline(MARGIN, DW - MARGIN, ry + row_h - 2, 1.5, LIGHT)
            d.hot(HOT_FILE_ROW0 + k, MARGIN - 12, ry + 2, w + 24, row_h - 6, 14)

        pages = max(1, (len(cur) + per - 1) // per)
        if pages > 1:
            d.pager(DH - 74, self.page, pages)

    def event(self, e: Ev) -> None:
        per = self._per()
        cur = self._active_list()
        pages = max(1, (len(cur) + per - 1) // per)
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
        if e.hot in (HOT_TAB0, HOT_TAB0 + 1):
            nt = e.hot - HOT_TAB0
            if nt != self.tab:
                self.tab = nt
                self.page = 0
                self._refresh()
                self.a.redraw(RD_FAST)
            return
        if e.hot == HOT_ARCHIVE_TOGGLE and self.tab == 0:
            self.show_archive = not self.show_archive
            self.page = 0
            self._refresh()
            self.a.redraw(RD_FAST)
            return
        k = e.hot - HOT_FILE_ROW0
        idx = self.page * per + k
        if 0 <= k < per and idx < len(cur):
            if self.tab == 1:
                self.a.push(DocScreen, "", cur[idx]["id"])
            else:
                self.a.push(DocScreen, cur[idx]["path"])


class AssistantApp(sessionkit.SessionApp):
    id = "assistant"
    home = SessionScreen

    def setup(self) -> None:
        super().setup()
        self.cab = Cabinet(os.path.join(self.data, "cabinet"))
        self.rad = RadicaleStore(self)

    def sync(self, done: Callable[[Any], None]) -> None:
        def _after_audio(ok: Any) -> None:
            cab = getattr(self, "cab", None)
            if cab is None:
                done(ok)
                return
            consolidate.maybe_consolidate(self, cab, lambda _cok: done(ok))
        super().sync(_after_audio)


def goto_files(a: AssistantApp) -> None:
    if a.stack:
        a.replace_top(FilesScreen, 0)
    else:
        a.push(FilesScreen, 0)


def goto_sessions(a: AssistantApp) -> None:
    if a.stack:
        a.replace_top(FilesScreen, 1)
    else:
        a.push(FilesScreen, 1)


def goto_doc(a: AssistantApp, path: str) -> None:
    goto_files(a)
    a.push(DocScreen, path)


def goto_preview(a: AssistantApp, kind: str = "proposal") -> None:
    if a.stack:
        a.replace_top(SessionScreen, "", None, kind)
    else:
        a.push(SessionScreen, "", None, kind)


app = AssistantApp()
