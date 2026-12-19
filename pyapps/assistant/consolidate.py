"""
consolidate.py — idle/overnight local-Studio cabinet consolidation pass for Assistant.

Reviews active Markdown notes when the Kindle is plugged in, online, and the cabinet has
new commits since the last pass (throttled to at most once every 12 hours). Uses a strict
cabinet-only toolset (list_notes, read_note, edit_note, archive_note) so every change is
Git-versioned and restorable, and never touches calendars, tickets, or the web.
"""
from __future__ import annotations

import json
import os
import time
from typing import Any, Callable

import agentkit
from cabinet import Cabinet

MIN_INTERVAL_S = 12 * 3600
MAX_SNAPSHOT_CHARS = 32000
STATE_FILE = "consolidate_state.json"

CONSOLIDATE_SYSTEM = (
    "You are performing a quiet background maintenance pass over the user's personal Markdown cabinet.\n"
    "Your ONLY job is to keep the notes tidy, accurate, and non-redundant:\n"
    "- Remove resolved `(not noted yet)` or `(confirm)` placeholders when the real fact is present.\n"
    "- Merge obvious duplicate entries or redundant notes (archive the superseded copy with `archive_note`).\n"
    "- Fix broken or stale cross-references between notes.\n"
    "- NEVER invent facts, guess missing details, or delete real user information.\n"
    "- NEVER touch `archive/` or invent new top-level folders.\n"
    "- If the cabinet is already clean and nothing needs tidying, make NO tool calls and reply 'Cabinet is tidy.'\n"
    "- Keep edits surgical and concise."
)


def _state_path(app: Any) -> str:
    return os.path.join(app.data, STATE_FILE)


def load_state(app: Any) -> dict[str, Any]:
    try:
        d = json.loads(open(_state_path(app), "r", encoding="utf-8").read())
        return d if isinstance(d, dict) else {}
    except (OSError, ValueError):
        return {}


def save_state(app: Any, head: str, edits: int, now: float | None = None) -> None:
    p = _state_path(app)
    tmp = p + ".tmp"
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump({"last_head": head, "last_at": int(now if now is not None else time.time()), "edits": int(edits)}, f)
    os.replace(tmp, p)


def needs_consolidation(app: Any, cab: Cabinet, now: float | None = None) -> tuple[bool, str]:
    """Return (should_run, reason_or_head_sha) without doing any network I/O."""
    ts = float(now if now is not None else time.time())
    head = cab.repo.head_sha()
    if not head:
        return False, "no git head"
    if len(cab.repo.log(limit=2)) < 2:
        return False, "only initial seed"
    st = load_state(app)
    if st.get("last_head") == head:
        return False, "unchanged since last pass"
    last_at = float(st.get("last_at") or 0)
    if last_at and (ts - last_at) < MIN_INTERVAL_S:
        return False, "throttled"
    return True, head


def _cabinet_snapshot(cab: Cabinet) -> str:
    rows = cab.list_files(include_archive=False)
    chunks: list[str] = []
    total = 0
    for r in rows:
        rel = r["path"]
        try:
            raw = cab.read_raw(rel).strip()
        except OSError:
            continue
        block = f"### `{rel}`\n{raw}\n"
        if total + len(block) > MAX_SNAPSHOT_CHARS:
            chunks.append(f"### `{rel}`\n[Use read_note to inspect full contents.]\n")
            continue
        chunks.append(block)
        total += len(block)
    return "\n".join(chunks)


def run_consolidate(
    app: Any,
    cab: Cabinet,
    done: Callable[[bool], None],
    model: str = "default",
) -> None:
    """Run one bounded local-Studio consolidation turn over CAB, then call DONE(ok)."""
    snap = _cabinet_snapshot(cab)
    if not snap.strip():
        save_state(app, cab.repo.head_sha(), 0)
        done(True)
        return

    scratch_dir = os.path.join(app.data, ".consolidate")
    os.makedirs(scratch_dir, exist_ok=True)
    conv_path = os.path.join(scratch_dir, f"c-{os.getpid()}-{int(time.time() * 1000)}.jsonl")
    conv = agentkit.Conversation(conv_path)
    conv.user("Review the current cabinet notes below and tidy any duplicates, stale placeholders, or stale cross-references.\n\n" + snap, when=True)

    edits = [0]

    def _list(inp: dict[str, Any]) -> str:
        rows = cab.list_files(folder=str(inp.get("folder", "")).strip(), include_archive=False)
        return "\n".join(f"- {r['path']} — {r['title']}" for r in rows) if rows else "No notes."

    def _read(inp: dict[str, Any]) -> str:
        return cab.read_file(str(inp.get("path", "")), offset=int(inp.get("offset", 0) or 0), limit=int(inp.get("limit", 200) or 200))

    def _edit(inp: dict[str, Any]) -> str:
        rel, sha = cab.edit_file(
            str(inp.get("path", "")),
            str(inp.get("old_text", "")),
            str(inp.get("new_text", "")),
            summary="Consolidate: " + (str(inp.get("summary", "")).strip() or "tidy note"),
        )
        edits[0] += 1
        return f"Updated {rel} (rev {sha})."

    def _archive(inp: dict[str, Any]) -> str:
        rel, dest, sha = cab.archive_file(
            str(inp.get("path", "")),
            reason="Consolidate: " + (str(inp.get("reason", "")).strip() or "merged duplicate"),
        )
        edits[0] += 1
        return f"Archived {rel} to {dest} (rev {sha})."

    tools: agentkit.Tools = {
        "list_notes": (
            {"description": "List active cabinet notes.", "input_schema": {"type": "object", "properties": {"folder": {"type": "string"}}}},
            _list,
        ),
        "read_note": (
            {"description": "Read a cabinet note.", "input_schema": {"type": "object", "properties": {"path": {"type": "string"}, "offset": {"type": "integer"}, "limit": {"type": "integer"}}, "required": ["path"]}},
            _read,
        ),
        "edit_note": (
            {"description": "Surgically replace exact old_text with new_text in an existing note.", "input_schema": {"type": "object", "properties": {"path": {"type": "string"}, "old_text": {"type": "string"}, "new_text": {"type": "string"}, "summary": {"type": "string"}}, "required": ["path", "old_text", "new_text", "summary"]}},
            _edit,
        ),
        "archive_note": (
            {"description": "Archive a superseded duplicate note (never deletes).", "input_schema": {"type": "object", "properties": {"path": {"type": "string"}, "reason": {"type": "string"}}, "required": ["path"]}},
            _archive,
        ),
    }

    settled = [False]

    def finish(ok: bool, note: str = "") -> None:
        if settled[0]:
            return
        settled[0] = True
        try:
            os.unlink(conv_path)
        except OSError:
            pass
        if ok:
            save_state(app, cab.repo.head_sha(), edits[0])
            app.logm(f"assistant: consolidation pass done ({edits[0]} edit(s))")
        else:
            app.logm(f"assistant: consolidation pass skipped/failed: {note}")
        done(ok)

    def on_ev(what: str, v: Any) -> None:
        if what == "done":
            finish(True)
        elif what in ("err", "stopped"):
            finish(False, str(v or what))

    try:
        agentkit.run_turn(
            app,
            conv,
            model=model,
            system=CONSOLIDATE_SYSTEM,
            tools=tools,
            on=on_ev,
            max_rounds=8,
            think=False,
            cache=False,
            private=True,
        )
    except Exception as e:
        finish(False, str(e))


def maybe_consolidate(app: Any, cab: Cabinet, done: Callable[[bool], None]) -> None:
    """Run overnight/idle consolidation only when charging, on Wi-Fi, and the cabinet has new commits."""
    batt = app.battery()
    if not (batt and batt[1]):
        done(True)
        return
    if not app.wifi()[1]:
        done(True)
        return
    should, _why = needs_consolidation(app, cab)
    if not should:
        done(True)
        return
    run_consolidate(app, cab, done)
