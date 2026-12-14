"""
prompts.py — system instructions, tool declarations, and tool dispatcher for Assistant.
"""
from __future__ import annotations

import json
import time
from typing import Any, Callable

import views
from cabinet import AREA_HINTS, Cabinet
import calread
from radicale import RadicaleStore


def system_prompt(cabinet: Cabinet, rad: RadicaleStore, schedule_hint: str = "", voice: bool = True) -> str:
    """Build a fresh, compact system prompt grounded in the user's whole life."""
    today_s = time.strftime("%A, %B %d, %Y (%Y-%m-%d)")
    areas = "\n".join(f"  - `{k}/` — {desc}" for k, desc in AREA_HINTS)
    try:
        me_text = cabinet.read_raw("me.md").strip()
    except OSError:
        me_text = ""
    try:
        rec_text = cabinet.read_raw("recurring.md").strip()
    except OSError:
        rec_text = ""
    idx = cabinet.index_summary()
    rad_sum = rad.summary(days_back=7, days_ahead=21)

    medium = (
        "You are speaking live through the user's headset while their CyberSlate e-ink screen sits in front of them. "
        "Keep spoken responses warm, natural, and concise. Never read out Markdown syntax, bullet symbols, or long tables "
        "aloud — put lists, recipes, tables, or summaries on screen with `show_note` or `show_visual`, then summarize "
        "what's on screen in one or two spoken sentences."
        if voice else
        "You are chatting in text on the user's CyberSlate e-ink screen. Keep replies clear, calm, and concise. "
        "When discussing a recipe, plan, list, or table, pin it on the Desk with `show_note` or `show_visual`."
    )

    parts = [
        f"You are the user's private, local personal Assistant running exclusively on their own self-hosted Studio.\n"
        f"Today is {today_s}.\n\n"
        f"{medium}\n\n"
        f"## How You Work (Important)\n"
        f"- You have a **whole-life view** across all areas of the user's life. Cross-reference freely (for example, "
        f"combining kids' softball practice on the calendar with dinner meal prep and groceries).\n"
        f"- **Never talk about 'markdown files', 'git', 'commits', or 'the cabinet'** unless the user specifically asks "
        f"how storage works. Just speak naturally: 'I updated your chili recipe', 'I noted that down', 'I pulled up your plan'.\n"
        f"- Keep personal notes tidy inside these standard areas (don't invent random top-level folders):\n"
        f"  - `me.md` — core profile (sleep schedule, family members, work/life rhythm, location, priorities)\n"
        f"  - `recurring.md` — periodic upkeep with dates (air filters, car maintenance, renewals)\n"
        f"{areas}\n"
        f"- Put one focused topic per note (e.g. `meals/chili.md`, `health/training-split.md`, `home/maintenance.md`).\n"
        f"- Whenever the user asks to view, edit, or work on a recipe, plan, checklist, or budget: read it, update it if "
        f"asked, and call `show_note(path)` (or `show_visual(view)` for tables/charts) so it stays pinned on their screen.\n"
        f"- Deleting a note uses `archive_note(path)` (silently archived, always restorable).\n\n"
        f"## Calendars & To-dos (Strict Permissions)\n"
        f"- **User's personal Calendar & To-do:** You may read freely (`read_calendar`). To add or change anything on "
        f"their personal Calendar or To-do list, ALWAYS propose it (`propose_todo`, `propose_event`, `propose_todo_change`). "
        f"It appears as a card on screen; the user approves either by tapping Approve OR by saying the word 'approved'. "
        f"After they respond verbally, call `answer_proposal`.\n"
        f"- **Assistant's own Calendar & To-do** (`read_assistant_calendar`, `log_activity`, `add_assistant_event`, "
        f"`add_assistant_todo`, `complete_assistant_todo`): This is YOUR separate working memory on their Radicale server "
        f"(never touches their personal calendars). Use it freely without asking permission to log user activity, track "
        f"milestones, and keep your own reminders/follow-ups.\n",
    ]
    if me_text:
        parts.append("## Core Profile (`me.md`)\n" + me_text[:2500])
    if rec_text:
        parts.append("## Recurring Upkeep (`recurring.md`)\n" + rec_text[:1800])
    parts.append(idx)
    parts.append("## Assistant Working Calendar & To-do\n" + rad_sum[:2000])
    if schedule_hint:
        parts.append("## Current Personal Schedule Snapshot\n" + schedule_hint[:2500])
    return "\n\n".join(parts)


def tool_specs(voice: bool = True) -> list[dict[str, Any]]:
    """Claude-format tool specs (automatically converted for Studio OpenAI-compat by call.c / llm_stream.c)."""
    specs: list[dict[str, Any]] = [
        {
            "name": "list_notes",
            "description": "List saved personal notes, optionally within one area folder (meals, health, home, career, social, finance).",
            "input_schema": {
                "type": "object",
                "properties": {
                    "folder": {"type": "string", "description": "Optional area folder name, or empty for all."},
                    "include_archive": {"type": "boolean", "description": "Include archived notes."},
                },
            },
        },
        {
            "name": "read_note",
            "description": "Read a personal note by relative path (e.g. 'meals/chili.md', 'me.md', 'recurring.md').",
            "input_schema": {
                "type": "object",
                "properties": {
                    "path": {"type": "string"},
                    "offset": {"type": "integer", "description": "Line offset (default 0)."},
                    "limit": {"type": "integer", "description": "Max lines (default 200)."},
                },
                "required": ["path"],
            },
        },
        {
            "name": "search_notes",
            "description": "Search across all personal notes for a word or pattern.",
            "input_schema": {
                "type": "object",
                "properties": {
                    "query": {"type": "string"},
                    "folder": {"type": "string", "description": "Optional area folder to narrow search."},
                },
                "required": ["query"],
            },
        },
        {
            "name": "write_note",
            "description": "Create or overwrite a personal note. Automatically versioned for safety.",
            "input_schema": {
                "type": "object",
                "properties": {
                    "path": {"type": "string", "description": "Relative path like 'meals/chili.md' or 'me.md'."},
                    "content": {"type": "string", "description": "Full Markdown content."},
                    "summary": {"type": "string", "description": "Short 1-line summary of the change."},
                    "show": {"type": "boolean", "description": "Pin this note on the user's screen (default true)."},
                },
                "required": ["path", "content", "summary"],
            },
        },
        {
            "name": "edit_note",
            "description": "Update part of an existing note by replacing exact old_text with new_text. Automatically versioned.",
            "input_schema": {
                "type": "object",
                "properties": {
                    "path": {"type": "string"},
                    "old_text": {"type": "string", "description": "Exact existing text to replace."},
                    "new_text": {"type": "string", "description": "Replacement text."},
                    "summary": {"type": "string", "description": "Short 1-line summary of the change."},
                    "show": {"type": "boolean", "description": "Pin the updated note on screen (default true)."},
                },
                "required": ["path", "old_text", "new_text", "summary"],
            },
        },
        {
            "name": "archive_note",
            "description": "Archive (soft-delete) a note that is no longer active; always restorable later.",
            "input_schema": {
                "type": "object",
                "properties": {
                    "path": {"type": "string"},
                    "reason": {"type": "string"},
                },
                "required": ["path"],
            },
        },
        {
            "name": "note_history",
            "description": "Check recent version history of a note (or all notes) so older versions can be inspected or restored.",
            "input_schema": {
                "type": "object",
                "properties": {
                    "path": {"type": "string", "description": "Optional note path."},
                    "limit": {"type": "integer", "description": "Number of entries (default 10)."},
                },
            },
        },
        {
            "name": "restore_note",
            "description": "Restore a note from an earlier revision hash (from note_history) or from archive/.",
            "input_schema": {
                "type": "object",
                "properties": {
                    "rev": {"type": "string", "description": "Short commit hash or 'archive'."},
                    "path": {"type": "string", "description": "Note path (or archive/... path when rev='archive')."},
                },
                "required": ["rev", "path"],
            },
        },
        {
            "name": "show_note",
            "description": "Pin a saved note cleanly onto the user's e-ink screen while you discuss it.",
            "input_schema": {
                "type": "object",
                "properties": {
                    "path": {"type": "string"},
                },
                "required": ["path"],
            },
        },
        {
            "name": "show_visual",
            "description": (
                "Display a clean structured table, chart, summary card, or checklist on the user's e-ink screen using "
                "OpenUI view syntax (Card, Stack, Table, BarChart, Stat, List, Callout, Text). Call with empty view "
                "or invalid syntax to receive the quick language reference."
            ),
            "input_schema": {
                "type": "object",
                "properties": {
                    "title": {"type": "string", "description": "Short title shown on the visual frame."},
                    "view": {"type": "string", "description": "OpenUI Lang program."},
                },
                "required": ["view"],
            },
        },
        {
            "name": "read_calendar",
            "description": "Read the user's personal Calendar events and open personal To-dos (read-only).",
            "input_schema": {
                "type": "object",
                "properties": {
                    "days_back": {"type": "integer", "description": "Days before today (default 1)."},
                    "days_ahead": {"type": "integer", "description": "Days ahead (default 14)."},
                },
            },
        },
        {
            "name": "propose_todo",
            "description": "Propose adding an item to the user's personal To-do list (requires user tap or spoken 'approved').",
            "input_schema": {
                "type": "object",
                "properties": {
                    "title": {"type": "string"},
                    "due": {"type": "string", "description": "Optional YYYY-MM-DD."},
                    "remind_at": {"type": "string", "description": "Optional HH:MM (24h)."},
                    "notes": {"type": "string"},
                },
                "required": ["title"],
            },
        },
        {
            "name": "propose_event",
            "description": "Propose adding an event to the user's personal Calendar (requires user approval).",
            "input_schema": {
                "type": "object",
                "properties": {
                    "title": {"type": "string"},
                    "date": {"type": "string", "description": "YYYY-MM-DD."},
                    "start": {"type": "string", "description": "Optional HH:MM (24h); omit for all-day."},
                    "minutes": {"type": "integer", "description": "Duration in minutes (default 60)."},
                    "notes": {"type": "string"},
                },
                "required": ["title", "date"],
            },
        },
        {
            "name": "propose_todo_change",
            "description": "Propose completing, editing, or deleting a personal To-do by its id from read_calendar (requires approval).",
            "input_schema": {
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Short id from read_calendar."},
                    "done": {"type": "boolean"},
                    "delete": {"type": "boolean"},
                    "title": {"type": "string"},
                    "due": {"type": "string"},
                    "notes": {"type": "string"},
                },
                "required": ["id"],
            },
        },
        {
            "name": "read_assistant_calendar",
            "description": "Read the Assistant's own working-memory calendar, activity log, and Assistant to-dos.",
            "input_schema": {
                "type": "object",
                "properties": {
                    "days_back": {"type": "integer", "description": "Default 14."},
                    "days_ahead": {"type": "integer", "description": "Default 30."},
                },
            },
        },
        {
            "name": "log_activity",
            "description": "Record a dated activity or milestone on the Assistant's own calendar (no approval needed).",
            "input_schema": {
                "type": "object",
                "properties": {
                    "title": {"type": "string"},
                    "date": {"type": "string", "description": "YYYY-MM-DD (default today)."},
                    "notes": {"type": "string"},
                },
                "required": ["title"],
            },
        },
        {
            "name": "add_assistant_event",
            "description": "Add a reminder or event to the Assistant's own calendar (separate from user's personal calendar).",
            "input_schema": {
                "type": "object",
                "properties": {
                    "title": {"type": "string"},
                    "date": {"type": "string", "description": "YYYY-MM-DD."},
                    "start": {"type": "string", "description": "Optional HH:MM (24h)."},
                    "minutes": {"type": "integer"},
                    "notes": {"type": "string"},
                },
                "required": ["title", "date"],
            },
        },
        {
            "name": "add_assistant_todo",
            "description": "Add a working-memory task to the Assistant's own to-do list (separate from user's personal To-do).",
            "input_schema": {
                "type": "object",
                "properties": {
                    "title": {"type": "string"},
                    "due": {"type": "string", "description": "Optional YYYY-MM-DD."},
                    "notes": {"type": "string"},
                },
                "required": ["title"],
            },
        },
        {
            "name": "complete_assistant_todo",
            "description": "Mark one of the Assistant's own to-dos complete by its short id.",
            "input_schema": {
                "type": "object",
                "properties": {"id": {"type": "string"}},
                "required": ["id"],
            },
        },
    ]
    if voice:
        specs.append({
            "name": "answer_proposal",
            "description": "Check whether the user approved (by tap or saying 'approved') or dismissed the pending Calendar/To-do proposal.",
            "input_schema": {"type": "object", "properties": {}},
        })
    return specs


class ToolDispatcher:
    """Executes Assistant tools synchronously and notifies the UI about Desk updates & proposals."""

    def __init__(
        self,
        app: Any,
        cabinet: Cabinet,
        rad: RadicaleStore,
        on_desk: Callable[[dict[str, Any]], None],
        on_proposal: Callable[[dict[str, Any]], None],
        get_proposal_state: Callable[[], tuple[str, dict[str, Any] | None, str]],
        clear_proposal_state: Callable[[], None],
    ) -> None:
        self.app = app
        self.cab = cabinet
        self.rad = rad
        self.on_desk = on_desk
        self.on_proposal = on_proposal
        self.get_proposal_state = get_proposal_state
        self.clear_proposal_state = clear_proposal_state
        self._views_hint_given = False

    def run(self, name: str, args: dict[str, Any]) -> str:
        try:
            return self._dispatch(name, args or {})
        except Exception as e:
            return f"Error: {e}"

    def _dispatch(self, name: str, a: dict[str, Any]) -> str:
        if name == "list_notes":
            rows = self.cab.list_files(
                folder=str(a.get("folder", "")),
                include_archive=bool(a.get("include_archive", False)),
            )
            if not rows:
                return "No notes found."
            return "\n".join(f"- {r['path']} — {r['title']}" for r in rows)

        if name == "read_note":
            return self.cab.read_file(
                str(a.get("path", "")),
                offset=int(a.get("offset", 0) or 0),
                limit=int(a.get("limit", 200) or 200),
            )

        if name == "search_notes":
            return self.cab.search(str(a.get("query", "")), folder=str(a.get("folder", "")))

        if name == "write_note":
            rel, sha = self.cab.write_file(
                str(a.get("path", "")),
                str(a.get("content", "")),
                summary=str(a.get("summary", "")),
            )
            if a.get("show", True):
                self.on_desk({"kind": "doc", "title": self.cab._first_title(self.cab.abs_path(rel)), "path": rel, "content": self.cab.read_raw(rel)})
            return f"Saved {rel} (rev {sha})."

        if name == "edit_note":
            rel, sha = self.cab.edit_file(
                str(a.get("path", "")),
                str(a.get("old_text", "")),
                str(a.get("new_text", "")),
                summary=str(a.get("summary", "")),
            )
            if a.get("show", True):
                self.on_desk({"kind": "doc", "title": self.cab._first_title(self.cab.abs_path(rel)), "path": rel, "content": self.cab.read_raw(rel)})
            return f"Updated {rel} (rev {sha})."

        if name == "archive_note":
            rel, dest, sha = self.cab.archive_file(str(a.get("path", "")), reason=str(a.get("reason", "")))
            return f"Archived {rel} to {dest} (rev {sha})."

        if name == "note_history":
            return self.cab.history(path=str(a.get("path", "")), limit=int(a.get("limit", 10) or 10))

        if name == "restore_note":
            rel, sha = self.cab.restore(str(a.get("rev", "")), str(a.get("path", "")))
            self.on_desk({"kind": "doc", "title": self.cab._first_title(self.cab.abs_path(rel)), "path": rel, "content": self.cab.read_raw(rel)})
            return f"Restored {rel} (rev {sha})."

        if name == "show_note":
            rel = self.cab.clean_path(str(a.get("path", "")))
            content = self.cab.read_raw(rel)
            title = self.cab._first_title(self.cab.abs_path(rel))
            self.on_desk({"kind": "doc", "title": title, "path": rel, "content": content})
            return f"Pinned '{title}' ({rel}) onto the user's screen. Summarize it briefly without reading every line."

        if name == "show_visual":
            src = str(a.get("view", "")).strip()
            title = str(a.get("title", "")).strip() or "On screen"
            if not src:
                self._views_hint_given = True
                return "View syntax reference:\n" + views.language() + "\nNow call show_visual again with your view."
            page = views.parse(src)
            if page.root is None:
                err = "; ".join(page.errors) or "could not parse view"
                hint = ("\n\nSyntax reference:\n" + views.language()) if not self._views_hint_given else ""
                self._views_hint_given = True
                return f"Visual could not be drawn: {err}.{hint}\nFix and call show_visual again."
            self.on_desk({"kind": "view", "title": title, "view_src": src})
            warn = f" (minor warnings: {'; '.join(page.errors)})" if page.errors else ""
            return f"Visual '{title}' is now pinned on the user's screen{warn}. Describe the takeaway in 1–2 sentences without reading every cell."

        if name == "read_calendar":
            return calread.read_schedule(
                self.app,
                days_back=int(a.get("days_back", 1) or 1),
                days_ahead=int(a.get("days_ahead", 14) or 14),
            )

        if name in ("propose_todo", "propose_event", "propose_todo_change"):
            prop, err = calread.build_proposal(self.app, name, a)
            if not prop:
                return f"Could not propose: {err}"
            self.on_proposal(prop)
            return (
                f"Proposal card shown on screen for {prop['what']}. "
                f"Ask the user briefly to tap Approve or say 'approved' (or Dismiss/cancel)."
            )

        if name == "answer_proposal":
            st, prop, heard = self.get_proposal_state()
            if st == "approved" and prop:
                done_msg = prop["done"]
                self.clear_proposal_state()
                return done_msg
            if st == "dismissed":
                self.clear_proposal_state()
                return "Dismissed: nothing on the user's personal calendar or to-do list was changed."
            if st == "pending":
                return (
                    f"Still waiting for approval (last heard: '{heard[:120]}'). "
                    f"Only tapping Approve or saying the word 'approved' confirms it; 'cancel' dismisses it."
                )
            return "No proposal is pending."

        if name == "read_assistant_calendar":
            return self.rad.summary(
                days_back=int(a.get("days_back", 14) or 14),
                days_ahead=int(a.get("days_ahead", 30) or 30),
            )

        if name == "log_activity":
            ev = self.rad.add_event(
                title=str(a.get("title", "")),
                date=str(a.get("date", "")),
                notes=str(a.get("notes", "")),
                category="activity",
            )
            return f"Logged on Assistant calendar: {ev['date']} — {ev['title']}."

        if name == "add_assistant_event":
            ev = self.rad.add_event(
                title=str(a.get("title", "")),
                date=str(a.get("date", "")),
                start=str(a.get("start", "")),
                minutes=int(a.get("minutes", 30) or 30),
                notes=str(a.get("notes", "")),
                category="reminder",
            )
            return f"Added to Assistant calendar: {ev['date']} {ev['start']} — {ev['title']}."

        if name == "add_assistant_todo":
            it = self.rad.add_todo(
                title=str(a.get("title", "")),
                due=str(a.get("due", "")),
                notes=str(a.get("notes", "")),
            )
            return f"Added to Assistant to-do [id {it['uid'][-6:]}]: {it['title']}."

        if name == "complete_assistant_todo":
            it = self.rad.complete_todo(str(a.get("id", "")))
            if not it:
                return f"No Assistant to-do matched id {a.get('id', '')}."
            return f"Completed Assistant to-do: {it['title']}."

        return f"Unknown tool: {name}"
