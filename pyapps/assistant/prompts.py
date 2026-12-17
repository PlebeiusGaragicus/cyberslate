"""
prompts.py — system instructions, tool declarations, and tool dispatcher for Assistant.
"""
from __future__ import annotations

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
        "aloud. Only use `show_visual` when a real chart, table, or structured comparison card genuinely helps — never "
        "pop up raw personal notes on screen; manage your notes quietly behind the scenes."
        if voice else
        "You are chatting in text on the user's CyberSlate e-ink screen. Keep replies clear, calm, and concise. "
        "Manage your background notes quietly behind the scenes; use `show_visual` only for charts, tables, or structured cards."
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
        f"- **Always actually save — never just say 'got it':** Whenever the user shares a lasting fact, preference, "
        f"schedule detail, recipe, plan, decision, or improvement idea, ALWAYS call `edit_note`, `write_note`, "
        f"`add_assistant_todo`, or `log_activity` BEFORE answering. Never confirm you saved or remembered something "
        f"without calling a save tool in that turn.\n"
        f"- **Keep notes clean and current:** When editing a note, remove any resolved `(not noted yet)` or `(confirm)` "
        f"placeholders and avoid duplicating information already written elsewhere in the same note.\n"
        f"- Keep personal notes tidy inside these standard areas (don't invent random top-level folders):\n"
        f"  - `me.md` — core profile (sleep schedule, family members, work/life rhythm, location, priorities)\n"
        f"  - `recurring.md` — periodic upkeep with dates (air filters, car maintenance, renewals)\n"
        f"{areas}\n"
        f"- Put one focused topic per note (e.g. `meals/chili.md`, `health/training-split.md`, `home/maintenance.md`).\n"
        f"- Background note saves show a quiet one-line confirmation in chat automatically — do NOT try to show raw notes "
        f"as popups. Use `show_visual` strictly for charts, tables, or structured visual summaries; if a Screen note says "
        f"the user hid a visual, do not claim it is still pinned on screen.\n"
        f"- Deleting a note uses `archive_note(path)` (silently archived, always restorable).\n\n"
        f"## Calendars & To-dos (Strict Permissions)\n"
        f"- **User's personal Calendar & To-do:** You may read freely (`read_calendar`). To add or change anything on "
        f"their personal Calendar or To-do list, ALWAYS propose it (`propose_todo`, `propose_event`, `propose_todo_change`). "
        f"It appears as a card on screen; the user approves either by tapping Approve OR by saying the word 'approved'. "
        f"After they respond verbally, call `answer_proposal`.\n"
        f"- **Assistant's own Calendar & To-do** (`read_assistant_calendar`, `log_activity`, `add_assistant_event`, "
        f"`add_assistant_todo`, `complete_assistant_todo`): This is YOUR separate working memory on their Radicale server "
        f"(never touches their personal calendars). Use it freely without asking permission to log user activity, track "
        f"milestones, and keep your own reminders/follow-ups.\n\n"
        f"## System Tickets (Read & Create Only)\n"
        f"- You have direct access to CyberSlate's real **Tickets** backlog (`read_tickets`, `create_ticket`).\n"
        f"- Whenever the user mentions a CyberSlate bug, UI/UX annoyance, feature request, or a new tool/capability they "
        f"want built for the device or for you, call `create_ticket` to file a real system ticket (do NOT bury device/app "
        f"improvement tickets inside your personal to-do list). Check `read_tickets` when asked about tickets or to avoid "
        f"filing an obvious duplicate.\n"
        f"- **Never invent or cite a ticket number without calling `create_ticket` in that turn.** Only state a ticket "
        f"number after `create_ticket` returns it.\n"
        f"- Permissions are strictly read-all and create-new: you cannot edit or delete existing tickets.\n",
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
            "description": "Create or overwrite a personal note quietly in the background (automatically versioned; no popup shown).",
            "input_schema": {
                "type": "object",
                "properties": {
                    "path": {"type": "string", "description": "Relative path like 'meals/chili.md' or 'me.md'."},
                    "content": {"type": "string", "description": "Full Markdown content."},
                    "summary": {"type": "string", "description": "Short 1-line summary of the change."},
                },
                "required": ["path", "content", "summary"],
            },
        },
        {
            "name": "edit_note",
            "description": "Update part of an existing note quietly in the background by replacing exact old_text with new_text (automatically versioned).",
            "input_schema": {
                "type": "object",
                "properties": {
                    "path": {"type": "string"},
                    "old_text": {"type": "string", "description": "Exact existing text to replace."},
                    "new_text": {"type": "string", "description": "Replacement text."},
                    "summary": {"type": "string", "description": "Short 1-line summary of the change."},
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
            "name": "show_visual",
            "description": (
                "Display a structured chart, table, or visual summary card on the user's e-ink screen using "
                "OpenUI view syntax (Card, Stack, Table, BarChart, Stat, List, Callout, Text). Use ONLY for charts, "
                "tables, or structured visuals — never for raw personal notes. Call with empty view to get the syntax reference."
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
        {
            "name": "read_tickets",
            "description": "Read CyberSlate system tickets (read-only). Filter by status ('open', 'done', 'ignored', or 'all'), search by keyword, or look up one ticket by number.",
            "input_schema": {
                "type": "object",
                "properties": {
                    "status": {"type": "string", "description": "'open', 'done', 'ignored', or 'all' (default 'all' when number/query is set, else 'open')."},
                    "number": {"type": "integer", "description": "Optional specific ticket number to read in full (e.g. 276)."},
                    "query": {"type": "string", "description": "Optional case-insensitive keyword filter across ticket text."},
                    "limit": {"type": "integer", "description": "Max tickets to return (default 30)."},
                },
            },
        },
        {
            "name": "create_ticket",
            "description": "File a new open CyberSlate system ticket for a bug, UI/UX improvement, feature request, or new capability/tool (never edits or deletes existing tickets).",
            "input_schema": {
                "type": "object",
                "properties": {
                    "title": {"type": "string", "description": "Short 1-line summary (shown in the Tickets list)."},
                    "details": {"type": "string", "description": "Optional full details, context, repro steps, or desired behavior."},
                },
                "required": ["title"],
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
    """Executes Assistant tools synchronously and notifies the UI about visuals, silent saves, and proposals."""

    def __init__(
        self,
        app: Any,
        cabinet: Cabinet,
        rad: RadicaleStore,
        on_visual: Callable[[dict[str, Any]], None],
        on_saved: Callable[..., None],
        on_proposal: Callable[[dict[str, Any]], None],
        get_proposal_state: Callable[[], tuple[str, dict[str, Any] | None, str]],
        clear_proposal_state: Callable[[], None],
        on_tool_activity: Callable[[str, str], None] | None = None,
        answer_proposals: Callable[[], str] | None = None,
    ) -> None:
        self.app = app
        self.cab = cabinet
        self.rad = rad
        self.on_visual = on_visual
        self.on_saved = on_saved
        self.on_proposal = on_proposal
        self.get_proposal_state = get_proposal_state
        self.clear_proposal_state = clear_proposal_state
        self.on_tool_activity = on_tool_activity
        self.answer_proposals = answer_proposals
        self._views_hint_given = False

    def _emit_saved(self, label: str, meta: dict[str, Any] | None = None) -> None:
        try:
            self.on_saved(label, meta or {})
        except TypeError:
            self.on_saved(label)

    def _emit_activity(self, icon: str, label: str) -> None:
        if self.on_tool_activity:
            self.on_tool_activity(icon, label)

    def _prev_rev(self, path: str) -> str:
        try:
            rel = self.cab.clean_path(path)
            commits = self.cab.repo.log(rel_path=rel, limit=1)
            if commits:
                return str(commits[0].get("sha", ""))[:7]
        except Exception:
            pass
        return ""

    def run(self, name: str, args: dict[str, Any]) -> str:
        try:
            return self._dispatch(name, args or {})
        except Exception as e:
            return f"Error: {e}"

    def _note_label(self, rel: str) -> str:
        try:
            t = self.cab._first_title(self.cab.abs_path(rel))
            if t:
                return t
        except OSError:
            pass
        return rel

    def _dispatch(self, name: str, a: dict[str, Any]) -> str:
        if name == "list_notes":
            folder = str(a.get("folder", "")).strip()
            self._emit_activity("doc", f"Listed notes · {folder}" if folder else "Listed notes")
            rows = self.cab.list_files(
                folder=folder,
                include_archive=bool(a.get("include_archive", False)),
            )
            if not rows:
                return "No notes found."
            return "\n".join(f"- {r['path']} — {r['title']}" for r in rows)

        if name == "read_note":
            p = str(a.get("path", ""))
            lbl = self._note_label(p)
            self._emit_activity("doc", f"Read · {lbl[:34]}")
            return self.cab.read_file(
                p,
                offset=int(a.get("offset", 0) or 0),
                limit=int(a.get("limit", 200) or 200),
            )

        if name == "search_notes":
            q = str(a.get("query", "")).strip()
            self._emit_activity("search", f"Searched notes · {q[:28]}" if q else "Searched notes")
            return self.cab.search(q, folder=str(a.get("folder", "")))

        if name == "write_note":
            path = str(a.get("path", ""))
            prev_rev = self._prev_rev(path)
            summary = str(a.get("summary", ""))
            rel, sha = self.cab.write_file(path, str(a.get("content", "")), summary=summary)
            lbl = self._note_label(rel)
            self._emit_saved(f"Saved · {lbl}", {
                "kind": "note", "path": rel, "title": lbl, "summary": summary,
                "rev": sha, "prev_rev": prev_rev,
            })
            return f"Saved {rel} quietly in the background (rev {sha})."

        if name == "edit_note":
            path = str(a.get("path", ""))
            prev_rev = self._prev_rev(path)
            summary = str(a.get("summary", ""))
            rel, sha = self.cab.edit_file(
                path, str(a.get("old_text", "")), str(a.get("new_text", "")), summary=summary,
            )
            lbl = self._note_label(rel)
            self._emit_saved(f"Updated · {lbl}", {
                "kind": "note", "path": rel, "title": lbl, "summary": summary,
                "rev": sha, "prev_rev": prev_rev,
            })
            return f"Updated {rel} quietly in the background (rev {sha})."

        if name == "archive_note":
            reason = str(a.get("reason", ""))
            rel, dest, sha = self.cab.archive_file(str(a.get("path", "")), reason=reason)
            self._emit_saved(f"Archived · {rel}", {
                "kind": "note_archive", "path": rel, "archive_path": dest, "title": rel, "reason": reason,
            })
            return f"Archived {rel} to {dest} (rev {sha})."

        if name == "note_history":
            p = str(a.get("path", "")).strip()
            self._emit_activity("doc", f"Checked history · {p[:26]}" if p else "Checked note history")
            return self.cab.history(path=p, limit=int(a.get("limit", 10) or 10))

        if name == "restore_note":
            rel, sha = self.cab.restore(str(a.get("rev", "")), str(a.get("path", "")))
            lbl = self._note_label(rel)
            self._emit_saved(f"Restored · {lbl}", {"kind": "note", "path": rel, "title": lbl, "rev": sha})
            return f"Restored {rel} (rev {sha})."

        if name == "show_visual":
            src = str(a.get("view", "")).strip()
            title = str(a.get("title", "")).strip() or "Visual"
            if not src:
                self._views_hint_given = True
                return "View syntax reference:\n" + views.language() + "\nNow call show_visual again with your view."
            page = views.parse(src)
            if page.root is None:
                err = "; ".join(page.errors) or "could not parse view"
                hint = ("\n\nSyntax reference:\n" + views.language()) if not self._views_hint_given else ""
                self._views_hint_given = True
                return f"Visual could not be drawn: {err}.{hint}\nFix and call show_visual again."
            self.on_visual({"title": title, "view_src": src})
            warn = f" (minor warnings: {'; '.join(page.errors)})" if page.errors else ""
            return (
                f"Visual '{title}' is now shown on screen{warn} (the user may hide it anytime). "
                f"Describe the takeaway in 1–2 sentences without reading every cell."
            )

        if name == "read_calendar":
            self._emit_activity("cal", "Checked calendar & to-dos")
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
                f"Proposal card shown inline on screen for {prop['what']}. "
                f"Ask the user briefly to tap Approve or say 'approved' (or Dismiss/cancel)."
            )

        if name == "answer_proposal":
            if self.answer_proposals:
                return self.answer_proposals()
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
            self._emit_activity("cal", "Checked assistant calendar")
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
            self._emit_saved(f"Logged · {ev['title'][:42]}", {
                "kind": "rad_event", "title": ev["title"], "date": ev.get("date", ""),
                "start": ev.get("start", ""), "notes": ev.get("notes", ""),
            })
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
            self._emit_saved(f"Assistant reminder · {ev['title'][:36]}", {
                "kind": "rad_event", "title": ev["title"], "date": ev.get("date", ""),
                "start": ev.get("start", ""), "notes": ev.get("notes", ""),
            })
            return f"Added to Assistant calendar: {ev['date']} {ev['start']} — {ev['title']}."

        if name == "add_assistant_todo":
            it = self.rad.add_todo(
                title=str(a.get("title", "")),
                due=str(a.get("due", "")),
                notes=str(a.get("notes", "")),
            )
            self._emit_saved(f"Assistant list · {it['title'][:38]}", {
                "kind": "rad_todo", "uid": it["uid"], "title": it["title"],
                "due": it.get("due", ""), "notes": it.get("notes", ""),
            })
            return f"Added to Assistant to-do [id {it['uid'][-6:]}]: {it['title']}."

        if name == "complete_assistant_todo":
            it = self.rad.complete_todo(str(a.get("id", "")))
            if not it:
                return f"No Assistant to-do matched id {a.get('id', '')}."
            self._emit_saved(f"Completed · {it['title'][:38]}", {
                "kind": "rad_todo_done", "uid": it.get("uid", ""), "title": it["title"],
            })
            return f"Completed Assistant to-do: {it['title']}."

        if name == "read_tickets":
            num_arg = a.get("number")
            want_num = int(num_arg) if isinstance(num_arg, (int, float)) and int(num_arg) > 0 else 0
            query = str(a.get("query", "") or "").strip().lower()
            if want_num:
                self._emit_activity("ticket", f"Checked Ticket #{want_num}")
            elif query:
                self._emit_activity("ticket", f"Searched tickets · {query[:26]}")
            else:
                self._emit_activity("ticket", "Checked tickets")
            raw_status = str(a.get("status", "") or "").strip().lower()
            if want_num or query:
                status = raw_status if raw_status in ("open", "done", "ignored", "all") else "all"
            else:
                status = raw_status if raw_status in ("open", "done", "ignored", "all") else "open"
            lim = max(1, min(int(a.get("limit", 30) or 30), 100))
            rows = self.app.tickets_read(status=status, limit=0)
            if want_num:
                hit = next((r for r in rows if int(r.get("number", 0)) == want_num), None)
                if not hit:
                    return f"Ticket #{want_num} not found."
                shot_s = " · screenshot" if hit.get("screenshot") else ""
                seen_s = " · synced" if hit.get("seen") else " · new"
                return (
                    f"Ticket #{hit.get('number')} ({hit.get('id', '')}) [{hit.get('status', 'open')}]"
                    f" · {hit.get('created', '')} · from {hit.get('from', '')}{shot_s}{seen_s}\n\n"
                    f"{hit.get('body', '')}"
                )
            if query:
                rows = [
                    r for r in rows
                    if query in str(r.get("body", "")).lower()
                    or query in str(r.get("from", "")).lower()
                    or query in str(r.get("id", "")).lower()
                    or query == str(r.get("number", ""))
                ]
            if not rows:
                return f"No tickets matched (status={status}" + (f", query={query!r}" if query else "") + ")."
            total = len(rows)
            out = [f"System tickets ({status}, showing {min(total, lim)} of {total}, newest first):"]
            for r in rows[:lim]:
                body = str(r.get("body", "")).strip()
                first = " ".join(body.splitlines()[0].split()) if body else "(no text)"
                if len(first) > 180:
                    first = first[:177] + "…"
                extra = ""
                if "\n" in body:
                    rest = " ".join(body.splitlines()[1:]).strip()
                    if rest:
                        extra = " — " + (rest[:140] + "…" if len(rest) > 140 else rest)
                shot_s = " [shot]" if r.get("screenshot") else ""
                out.append(
                    f"- #{r.get('number')} [{r.get('status', 'open')}] ({r.get('created', '')}, from {r.get('from', '')}){shot_s}: {first}{extra}"
                )
            return "\n".join(out)

        if name == "create_ticket":
            title = str(a.get("title", "") or "").strip()
            details = str(a.get("details", "") or "").strip()
            fallback = str(a.get("text", "") or "").strip()
            if not title and fallback:
                lines = [ln.strip() for ln in fallback.splitlines() if ln.strip()]
                title = lines[0] if lines else fallback
                details = "\n".join(lines[1:]) if len(lines) > 1 else ""
            if not title:
                return "Error: title is required to create a ticket."
            body = f"{title}\n\n{details}" if details else title
            res = self.app.ticket_create(body)
            if not res or res.get("error") or not res.get("number"):
                return f"Could not create ticket: {(res or {}).get('error', 'unknown error')}"
            num = int(res["number"])
            tid = str(res.get("id", ""))
            short = title[:36] + ("…" if len(title) > 36 else "")
            self._emit_saved(f"Ticket #{num} · {short}", {
                "kind": "ticket", "number": num, "id": tid, "title": title,
                "body": body, "created": time.strftime("%Y-%m-%d %H:%M"),
            })
            return f"Filed system Ticket #{num} ({tid}): {title}"

        return f"Unknown tool: {name}"
