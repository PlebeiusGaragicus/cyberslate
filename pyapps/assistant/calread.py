"""
calread.py — read-only personal Calendar & To-do access + confirm-gated proposals.

Reads /mnt/us/cyberslate/calendar/ via the root `reads=calendar` mount grant (never writes there
directly). All changes to the user's personal Calendar or To-do list are built as Proposals and
handed to Calendar via app.hand("calendar", ...) only after the user's tap on Approve.
"""
from __future__ import annotations

import json
import os
import time
from typing import Any


def calendar_dir(app: Any) -> str:
    return os.path.join(os.path.dirname(app.data), "calendar")


def _ymd_ok(s: str) -> bool:
    if not isinstance(s, str) or len(s) != 10 or s[4] != "-" or s[7] != "-":
        return False
    try:
        y, m, d = int(s[:4]), int(s[5:7]), int(s[8:10])
        return 1970 <= y <= 2100 and 1 <= m <= 12 and 1 <= d <= 31
    except ValueError:
        return False


def _hm_ok(s: str) -> bool:
    if not isinstance(s, str) or len(s) != 5 or s[2] != ":":
        return False
    try:
        h, m = int(s[:2]), int(s[3:5])
        return 0 <= h < 24 and 0 <= m < 60
    except ValueError:
        return False


def _load_todos(cal_dir: str) -> list[dict[str, Any]]:
    path = os.path.join(cal_dir, "todo.jsonl")
    items: list[dict[str, Any]] = []
    if not os.path.isfile(path):
        return items
    try:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            for ln in f:
                ln = ln.strip()
                if not ln:
                    continue
                try:
                    d = json.loads(ln)
                    if isinstance(d, dict):
                        items.append(d)
                except ValueError:
                    pass
    except OSError:
        pass
    return items


def read_schedule(app: Any, days_back: int = 1, days_ahead: int = 14) -> str:
    """Read upcoming personal Calendar events + open personal To-dos (read-only)."""
    cal_dir = calendar_dir(app)
    now = time.time()
    lt = time.localtime(now)
    day0 = int(time.mktime((lt.tm_year, lt.tm_mon, lt.tm_mday, 0, 0, 0, 0, 0, -1)))
    days_back = max(0, min(int(days_back), 30))
    days_ahead = max(1, min(int(days_ahead), 90))
    t0 = day0 - days_back * 86400
    t1 = day0 + (days_ahead + 1) * 86400

    # Active non-hidden calendar feeds
    feeds_dir = os.path.join(cal_dir, "feeds")
    cals_path = os.path.join(cal_dir, "calendars.json")
    feed_paths: list[str] = []
    if os.path.isfile(cals_path):
        try:
            cals = json.loads(open(cals_path, "r", encoding="utf-8").read())
            for c in cals if isinstance(cals, list) else []:
                if not isinstance(c, dict) or c.get("hidden"):
                    continue
                cid = str(c.get("id", ""))
                fp = os.path.join(feeds_dir, f"{cid}.ics")
                if cid and os.path.isfile(fp):
                    feed_paths.append(fp)
        except (OSError, ValueError):
            pass
    elif os.path.isdir(feeds_dir):
        for fn in sorted(os.listdir(feeds_dir)):
            if fn.endswith(".ics"):
                feed_paths.append(os.path.join(feeds_dir, fn))

    evs: list[tuple[int, int, int, str, str]] = []
    if feed_paths:
        try:
            raw_evs = app.ical(feed_paths, t0, t1)
            for e in raw_evs:
                # (start, end, allday, cal_idx, title, loc, notes, uid)
                evs.append((int(e[0]), int(e[1]), int(e[2]), str(e[4] or ""), str(e[5] or "")))
        except Exception:
            pass

    # Merge locally added events not yet reflected in feed
    added_p = os.path.join(cal_dir, "added-events.jsonl")
    if os.path.isfile(added_p):
        try:
            for ln in open(added_p, "r", encoding="utf-8", errors="replace"):
                try:
                    d = json.loads(ln)
                except ValueError:
                    continue
                if not isinstance(d, dict):
                    continue
                st = int(d.get("start", 0))
                en = int(d.get("end", st + 3600))
                if en > t0 and st < t1:
                    evs.append((st, en, int(d.get("allday", 0)), str(d.get("title", "")), str(d.get("loc", ""))))
        except OSError:
            pass

    evs.sort(key=lambda x: (x[0], x[3]))
    out = ["Personal Calendar (read-only):"]
    if evs:
        for st, en, allday, title, loc in evs[:100]:
            ts = time.localtime(st)
            te = time.localtime(en)
            day = time.strftime("%a %Y-%m-%d", ts)
            when = "all day" if allday else f"{ts.tm_hour:02d}:{ts.tm_min:02d}-{te.tm_hour:02d}:{te.tm_min:02d}"
            loc_s = f", at {loc[:80]}" if loc else ""
            out.append(f"- {day} {when}  {title[:160]}{loc_s}")
    else:
        out.append("(no events in this range)")

    out.append("\nPersonal To-dos (open):")
    todos = [t for t in _load_todos(cal_dir) if not t.get("done")]
    if todos:
        for t in todos[:80]:
            uid = str(t.get("uid", ""))
            short_id = uid[-6:] if len(uid) > 6 else uid
            title = str(t.get("title", "Untitled"))[:180]
            due = str(t.get("due", ""))
            pri = str(t.get("priority", ""))
            bits = []
            if pri and pri != "soon":
                bits.append(pri.upper())
            if due:
                bits.append(f"due {due}")
            tail = (" (" + ", ".join(bits) + ")") if bits else ""
            out.append(f"- [id {short_id}] {title}{tail}")
    else:
        out.append("(none)")
    return "\n".join(out)


def _find_todo(cal_dir: str, short_id: str) -> dict[str, Any] | None:
    sid = (short_id or "").strip().lower()
    if not sid:
        return None
    for t in _load_todos(cal_dir):
        uid = str(t.get("uid", ""))
        if uid.lower().endswith(sid):
            return t
    return None


def build_proposal(app: Any, tool_name: str, args: dict[str, Any]) -> tuple[dict[str, Any] | None, str]:
    """Validate tool_name/args and build a confirm-gated Proposal dict, or (None, error)."""
    cal_dir = calendar_dir(app)
    title = str(args.get("title", "")).strip()
    notes = str(args.get("notes", "")).strip()
    due = str(args.get("due", "")).strip()
    remind = str(args.get("remind_at", "")).strip()
    date = str(args.get("date", "")).strip()
    start = str(args.get("start", "")).strip()
    minutes = int(args.get("minutes", 60) or 60)

    if due and not _ymd_ok(due):
        return None, f"due must be YYYY-MM-DD, not {due}"
    if remind and not _hm_ok(remind):
        return None, f"remind_at must be HH:MM (24h), not {remind}"

    if tool_name == "propose_todo":
        if not title:
            return None, "title is required"
        when = (due + (f" {remind}" if remind else "")).strip()
        return {
            "card_kind": "todo",
            "head": "Add to your personal To-do list?",
            "title": title,
            "when": when,
            "details": notes,
            "yes": "Approve",
            "no": "Dismiss",
            "what": f"adding to-do \"{title}\"" + (f" (due {when})" if when else ""),
            "done": f"Approved and added to your To-do list: \"{title}\".",
            "open_calendar": False,
            "inbox": {"kind": "todo_add", "title": title, "notes": notes, "due": due, "remind": remind},
        }, ""

    if tool_name == "propose_event":
        if not title:
            return None, "title is required"
        if not _ymd_ok(date):
            return None, "date must be YYYY-MM-DD"
        start_min = -1
        if start:
            if not _hm_ok(start):
                return None, "start must be HH:MM (24h)"
            start_min = int(start[:2]) * 60 + int(start[3:5])
        when = f"{date} {start}".strip() if start else f"{date} (All day)"
        ev_details = notes
        if start and minutes:
            dur = f"{minutes} min"
            ev_details = f"{dur} · {notes}" if notes else dur
        return {
            "card_kind": "event",
            "head": "Add to your personal Calendar?",
            "title": title,
            "when": when,
            "details": ev_details,
            "yes": "Open in Calendar",
            "no": "Dismiss",
            "what": f"adding calendar event \"{title}\" on {when}",
            "done": f"Opened \"{title}\" in Calendar ready to save.",
            "open_calendar": True,
            "inbox": {
                "kind": "event",
                "title": title,
                "notes": notes,
                "date": date,
                "start_min": start_min,
                "mins": max(5, min(minutes, 1440)),
            },
        }, ""

    if tool_name == "propose_todo_change":
        tid = str(args.get("id", "")).strip()
        item = _find_todo(cal_dir, tid)
        if not item:
            return None, f"no personal to-do matches id {tid} (call read_calendar first)"
        uid = str(item.get("uid", ""))
        old_title = str(item.get("title", ""))
        old_notes = str(item.get("notes", ""))
        old_due = str(item.get("due", ""))
        prev = {"uid": uid, "title": old_title, "notes": old_notes, "due": old_due}
        done_flag = bool(args.get("done", False))
        del_flag = bool(args.get("delete", False))
        if del_flag or done_flag:
            kind = "todo_delete" if del_flag else "todo_done"
            verb = "Delete" if del_flag else "Complete"
            det = ("Remove from To-do list" if del_flag else "Mark as completed") + (f"\nNote: {old_notes}" if old_notes else "")
            return {
                "card_kind": "todo",
                "head": f"{verb} this personal to-do?",
                "title": old_title,
                "when": old_due,
                "details": det,
                "prev": prev,
                "yes": "Delete" if del_flag else "Approve",
                "no": "Dismiss",
                "what": f"{'deleting' if del_flag else 'completing'} to-do \"{old_title}\"",
                "done": f"Approved: {verb.lower()}d to-do \"{old_title}\".",
                "open_calendar": False,
                "inbox": {"kind": kind, "uid": uid},
            }, ""
        new_title = title or old_title
        new_notes = notes if "notes" in args else old_notes
        new_due = due if "due" in args else old_due
        chg: list[str] = []
        if new_title != old_title:
            chg.append(f"Title: {old_title} → {new_title}")
        if "due" in args and new_due != old_due:
            chg.append(f"Due: {old_due or 'none'} → {new_due or 'none'}")
        if "notes" in args and new_notes:
            chg.append(f"Note: {new_notes}")
        elif "notes" in args:
            chg.append("Clear note")
        if remind:
            chg.append(f"Remind: {remind}")
        det = "\n".join(chg) if chg else (f"Note: {new_notes}" if new_notes else "")
        return {
            "card_kind": "todo",
            "head": "Update this personal to-do?",
            "title": new_title,
            "when": (new_due + (f" {remind}" if remind else "")).strip(),
            "details": det,
            "prev": prev,
            "yes": "Approve",
            "no": "Dismiss",
            "what": f"updating to-do \"{old_title}\" to \"{new_title}\"",
            "done": f"Approved: updated to-do \"{new_title}\".",
            "open_calendar": False,
            "inbox": {
                "kind": "todo_edit",
                "uid": uid,
                "title": new_title,
                "notes": new_notes,
                "due": new_due,
                "remind": remind,
            },
        }, ""

    return None, f"unknown proposal tool: {tool_name}"


def execute_proposal(app: Any, proposal: dict[str, Any]) -> None:
    """Hand an approved proposal to the Calendar app via the generic inbox contract."""
    inbox = proposal["inbox"]
    if inbox.get("kind") == "todo_add" and not inbox.get("added_at"):
        inbox["added_at"] = str(int(time.time() * 1000))
    app.hand(
        "calendar",
        inbox,
        open="handed" if proposal.get("open_calendar") else "",
        keep=True,
    )


def revert_proposal(app: Any, proposal: dict[str, Any]) -> tuple[bool, str]:
    """Undo/revert an already-approved personal to-do proposal via Calendar's inbox contract."""
    inbox = proposal.get("inbox") or {}
    kind = inbox.get("kind", "")
    prev = proposal.get("prev") or {}
    if kind == "todo_edit" and prev.get("uid"):
        app.hand(
            "calendar",
            {
                "kind": "todo_edit",
                "uid": prev["uid"],
                "title": prev.get("title", ""),
                "notes": prev.get("notes", ""),
                "due": prev.get("due", ""),
            },
            open="",
            keep=True,
        )
        return True, f"Reverted to-do \"{prev.get('title', '')}\""
    if kind == "todo_delete" and prev.get("title"):
        app.hand(
            "calendar",
            {
                "kind": "todo_add",
                "title": prev.get("title", ""),
                "notes": prev.get("notes", ""),
                "due": prev.get("due", ""),
                "remind": "",
            },
            open="",
            keep=True,
        )
        return True, f"Restored to-do \"{prev.get('title', '')}\""
    if kind == "todo_add" and inbox.get("title"):
        cal_dir = calendar_dir(app)
        title = str(inbox.get("title", "")).strip()
        added_at = str(inbox.get("added_at") or "").strip()
        want = title.lower()
        todos = _load_todos(cal_dir)
        if added_at:
            hit = next(
                (t for t in reversed(todos)
                 if str(t.get("added_at", "")).strip() == added_at
                 and str(t.get("title", "")).strip().lower() == want
                 and t.get("uid")),
                None,
            )
            payload: dict[str, Any] = (
                {"kind": "todo_delete", "uid": str(hit["uid"])}
                if hit else
                {"kind": "todo_delete", "title": title, "added_at": added_at}
            )
        else:
            hit = next((t for t in reversed(todos) if str(t.get("title", "")).strip().lower() == want and t.get("uid")), None)
            payload = {"kind": "todo_delete", "uid": str(hit["uid"])} if hit else {"kind": "todo_delete", "title": title}
        app.hand("calendar", payload, open="", keep=True)
        return True, f"Removed to-do \"{title}\""
    return False, "Cannot revert this item automatically"
