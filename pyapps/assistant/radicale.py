"""
radicale.py — the Assistant's OWN Radicale CalDAV calendar and to-do collections.

Uses dedicated collections on the user's self-hosted Radicale server so the user's personal
Google Calendar and personal To-do list (myca/todo/) are never touched:
  - Calendar (activity journal + Assistant's own reminders/events):
      https://cal.abvstudio.net/myca/assistant-cal/
  - To-do list (Assistant's own working-memory tasks):
      https://cal.abvstudio.net/myca/assistant-todo/

Credentials live in /var/local/cyberslate/pyapps/assistant/caldav.netrc (sent by cyberslate via
app.https(..., auth="caldav"); Python never sees the password). Local caches live in
app.data/radicale/ so reads work offline and writes push cleanly in the background.
"""
from __future__ import annotations

import json
import os
import re
import time
import uuid
from typing import Any, Callable

DEFAULT_CAL_URL = "https://mini-hoster.tailacb9e2.ts.net/myca/assistant-cal/"
DEFAULT_TODO_URL = "https://mini-hoster.tailacb9e2.ts.net/myca/assistant-todo/"
PRODID = "-//cyberslate//assistant//EN"

MKCAL_EVENT = (
    '<?xml version="1.0" encoding="utf-8"?>\n'
    '<C:mkcalendar xmlns:D="DAV:" xmlns:C="urn:ietf:params:xml:ns:caldav">\n'
    '  <D:set><D:prop>\n'
    '    <D:displayname>Assistant Log &amp; Calendar</D:displayname>\n'
    '    <C:supported-calendar-component-set>\n'
    '      <C:comp name="VEVENT"/><C:comp name="VJOURNAL"/>\n'
    '    </C:supported-calendar-component-set>\n'
    '  </D:prop></D:set>\n'
    '</C:mkcalendar>\n'
)

MKCAL_TODO = (
    '<?xml version="1.0" encoding="utf-8"?>\n'
    '<C:mkcalendar xmlns:D="DAV:" xmlns:C="urn:ietf:params:xml:ns:caldav">\n'
    '  <D:set><D:prop>\n'
    '    <D:displayname>Assistant To-do</D:displayname>\n'
    '    <C:supported-calendar-component-set>\n'
    '      <C:comp name="VTODO"/>\n'
    '    </C:supported-calendar-component-set>\n'
    '  </D:prop></D:set>\n'
    '</C:mkcalendar>\n'
)

REPORT_EVENTS = (
    '<?xml version="1.0" encoding="utf-8"?>\n'
    '<C:calendar-query xmlns:D="DAV:" xmlns:C="urn:ietf:params:xml:ns:caldav">\n'
    '<D:prop><D:getetag/><C:calendar-data/></D:prop>\n'
    '<C:filter><C:comp-filter name="VCALENDAR"><C:comp-filter name="VEVENT"/></C:comp-filter></C:filter>\n'
    '</C:calendar-query>\n'
)

REPORT_TODOS = (
    '<?xml version="1.0" encoding="utf-8"?>\n'
    '<C:calendar-query xmlns:D="DAV:" xmlns:C="urn:ietf:params:xml:ns:caldav">\n'
    '<D:prop><D:getetag/><C:calendar-data/></D:prop>\n'
    '<C:filter><C:comp-filter name="VCALENDAR"><C:comp-filter name="VTODO"/></C:comp-filter></C:filter>\n'
    '</C:calendar-query>\n'
)


def _ics_escape(s: str) -> str:
    return (s or "").replace("\\", "\\\\").replace(";", "\\;").replace(",", "\\,").replace("\r", "").replace("\n", "\\n")


def _ics_unescape(s: str) -> str:
    return re.sub(r"\\([nN,;\\])", lambda m: "\n" if m.group(1) in "nN" else m.group(1), s or "")   # (one pass: "\\\\n" is a backslash and an n)


def _utc_stamp(ts: float | None = None) -> str:
    return time.strftime("%Y%m%dT%H%M%SZ", time.gmtime(ts or time.time()))


def _event_ics(ev: dict[str, Any]) -> str:
    uid = ev["uid"]
    title = _ics_escape(ev.get("title", "Note"))
    notes = _ics_escape(ev.get("notes", ""))
    date_s = ev.get("date", time.strftime("%Y-%m-%d"))
    start_s = ev.get("start", "")
    mins = int(ev.get("minutes", 30) or 30)
    cat = ev.get("category", "assistant")
    lines = [
        "BEGIN:VCALENDAR",
        "VERSION:2.0",
        "PRODID:" + PRODID,
        "BEGIN:VEVENT",
        "UID:" + uid,
        "DTSTAMP:" + _utc_stamp(),
        "SUMMARY:" + title,
        "CATEGORIES:" + _ics_escape(cat),
    ]
    if start_s and len(start_s) == 5 and start_s[2] == ":":
        try:
            y, mo, d = int(date_s[:4]), int(date_s[5:7]), int(date_s[8:10])
            hh, mm = int(start_s[:2]), int(start_s[3:5])
            t0 = time.mktime((y, mo, d, hh, mm, 0, 0, 0, -1))
            t1 = t0 + max(5, mins) * 60
            lines.append("DTSTART:" + _utc_stamp(t0))
            lines.append("DTEND:" + _utc_stamp(t1))
        except ValueError:
            d8 = date_s.replace("-", "")
            lines.append("DTSTART;VALUE=DATE:" + d8)
            lines.append("DTEND;VALUE=DATE:" + d8)
    else:
        d8 = date_s.replace("-", "")
        try:
            y, mo, d = int(date_s[:4]), int(date_s[5:7]), int(date_s[8:10])
            nxt = time.localtime(time.mktime((y, mo, d + 1, 12, 0, 0, 0, 0, -1)))
            d_end = time.strftime("%Y%m%d", nxt)
        except ValueError:
            d_end = d8
        lines.append("DTSTART;VALUE=DATE:" + d8)
        lines.append("DTEND;VALUE=DATE:" + d_end)
    if notes:
        lines.append("DESCRIPTION:" + notes)
    lines.extend(["END:VEVENT", "END:VCALENDAR", ""])
    return "\r\n".join(lines)


def _todo_ics(item: dict[str, Any]) -> str:
    uid = item["uid"]
    title = _ics_escape(item.get("title", "Task"))
    notes = _ics_escape(item.get("notes", ""))
    due = item.get("due", "")
    done = bool(item.get("done", False))
    lines = [
        "BEGIN:VCALENDAR",
        "VERSION:2.0",
        "PRODID:" + PRODID,
        "BEGIN:VTODO",
        "UID:" + uid,
        "DTSTAMP:" + _utc_stamp(),
        "SUMMARY:" + title,
        "STATUS:" + ("COMPLETED" if done else "NEEDS-ACTION"),
    ]
    if done:
        lines.append("COMPLETED:" + _utc_stamp())
    if due and len(due) == 10:
        lines.append("DUE;VALUE=DATE:" + due.replace("-", ""))
    if notes:
        lines.append("DESCRIPTION:" + notes)
    lines.extend(["END:VTODO", "END:VCALENDAR", ""])
    return "\r\n".join(lines)


def _parse_multistatus_ics(xml_text: str, comp: str) -> list[dict[str, Any]]:
    """Extract VEVENT or VTODO records from a CalDAV REPORT XML response."""
    blocks = re.findall(r"<(?:[^:>\s]+:)?calendar-data[^>]*>(.*?)</(?:[^:>\s]+:)?calendar-data>", xml_text or "", re.S | re.I)
    out: list[dict[str, Any]] = []
    for raw in blocks:
        text = raw.replace("&lt;", "<").replace("&gt;", ">").replace("&amp;", "&").replace("&quot;", '"')
        # Unfold CRLF + space/tab
        text = re.sub(r"\r?\n[ \t]", "", text)
        m = re.search(rf"BEGIN:{comp}\r?\n(.*?)\r?\nEND:{comp}", text, re.S)
        if not m:
            continue
        rec: dict[str, Any] = {"uid": "", "title": "", "notes": "", "date": "", "start": "", "due": "", "done": False, "category": ""}
        for ln in m.group(1).splitlines():
            if ":" not in ln:
                continue
            k, v = ln.split(":", 1)
            key = k.split(";", 1)[0].upper()
            if key == "UID":
                rec["uid"] = v.strip()
            elif key == "SUMMARY":
                rec["title"] = _ics_unescape(v.strip())
            elif key == "DESCRIPTION":
                rec["notes"] = _ics_unescape(v.strip())
            elif key == "CATEGORIES":
                rec["category"] = _ics_unescape(v.strip())
            elif key == "STATUS" and v.strip().upper() == "COMPLETED":
                rec["done"] = True
            elif key == "DUE":
                d = re.sub(r"[^0-9]", "", v)[:8]
                if len(d) == 8:
                    rec["due"] = f"{d[:4]}-{d[4:6]}-{d[6:8]}"
            elif key == "DTSTART":
                d = v.strip()
                if len(d) >= 8 and d[:8].isdigit():
                    rec["date"] = f"{d[:4]}-{d[4:6]}-{d[6:8]}"
                    if "T" in d and len(d) >= 13:
                        if d.endswith("Z"):
                            try:
                                import calendar
                                tt = time.strptime(d[:15], "%Y%m%dT%H%M%S")
                                lt = time.localtime(calendar.timegm(tt))
                                rec["date"] = time.strftime("%Y-%m-%d", lt)
                                rec["start"] = time.strftime("%H:%M", lt)
                            except ValueError:
                                pass
                        else:
                            rec["start"] = f"{d[9:11]}:{d[11:13]}"
        if rec["uid"]:
            out.append(rec)
    return out


class RadicaleStore:
    """Assistant's own Radicale calendar + to-do store with local cache and async push."""

    def __init__(self, app: Any) -> None:
        self.app = app
        self.dir = os.path.join(app.data, "radicale")
        os.makedirs(self.dir, exist_ok=True)
        self.cal_url, self.todo_url = self._load_urls()
        self.events: list[dict[str, Any]] = self._load_json("events.json")
        self.todos: list[dict[str, Any]] = self._load_json("todos.json")
        self.queue: list[dict[str, Any]] = self._load_json("queue.json")
        self._ensured: set[str] = set()
        self._syncing = False
        self._flushing = False

    def _load_urls(self) -> tuple[str, str]:
        cal_u, todo_u = DEFAULT_CAL_URL, DEFAULT_TODO_URL
        try:
            info = self.app.secret_info("caldav")
            if isinstance(info, dict) and info.get("machine"):
                mach = str(info["machine"]).strip().rstrip("/")
                user = str(info.get("login") or "myca").strip() or "myca"
                if mach and "://" not in mach:
                    cal_u = f"https://{mach}/{user}/assistant-cal/"
                    todo_u = f"https://{mach}/{user}/assistant-todo/"
        except Exception:
            pass
        cfg_p = os.path.join(self.app.data, "radicale.conf")
        if os.path.isfile(cfg_p):
            try:
                for ln in open(cfg_p, "r", encoding="utf-8"):
                    ln = ln.strip()
                    if ln.startswith("calendar="):
                        cal_u = ln.split("=", 1)[1].strip().rstrip("/") + "/"
                    elif ln.startswith("todo="):
                        todo_u = ln.split("=", 1)[1].strip().rstrip("/") + "/"
            except OSError:
                pass
        return cal_u, todo_u

    def _load_json(self, name: str) -> list[dict[str, Any]]:
        p = os.path.join(self.dir, name)
        if not os.path.isfile(p):
            return []
        try:
            d = json.loads(open(p, "r", encoding="utf-8").read())
            return d if isinstance(d, list) else []
        except (OSError, ValueError):
            return []

    def _save_json(self, name: str, data: list[dict[str, Any]]) -> None:
        p = os.path.join(self.dir, name)
        tmp = f"{p}.{os.getpid()}.tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(data, f, indent=1)
        os.replace(tmp, p)

    def _has_creds(self) -> bool:
        try:
            info = self.app.secret_info("caldav")
            return bool(isinstance(info, dict) and info.get("machine"))
        except Exception:
            return False

    def _ensure_collection(self, url: str, mk_body: str, cb: Callable[[bool], None]) -> None:
        if url in self._ensured:
            cb(True)
            return

        def on_probe(r: Any) -> None:
            if r.status in (200, 207):
                self._ensured.add(url)
                cb(True)
            elif r.status == 404:
                def on_mk(r2: Any) -> None:
                    if r2.status in (200, 201, 204, 405):
                        self._ensured.add(url)
                        cb(True)
                    else:
                        cb(False)

                self.app.https(
                    url, on_mk, method="MKCALENDAR",
                    headers={"Content-Type": "application/xml; charset=utf-8"},
                    body=mk_body, auth="caldav", timeout=20,
                )
            else:
                cb(False)

        self.app.https(url, on_probe, method="PROPFIND", headers={"Depth": "0"}, auth="caldav", timeout=20)

    def flush(self) -> None:
        """Push queued writes to Radicale strictly one at a time (non-blocking)."""
        if self._flushing or not self.queue or not self._has_creds():
            return
        if self.app.wifi()[0] < 2:
            return
        self._flushing = True
        job = self.queue[0]
        kind = job.get("kind", "event")
        url = self.cal_url if kind == "event" else self.todo_url
        mk = MKCAL_EVENT if kind == "event" else MKCAL_TODO

        def push_now(ok: bool) -> None:
            if not ok:
                self._flushing = False
                return
            item = job["item"]
            ics = _event_ics(item) if kind == "event" else _todo_ics(item)
            target = url + item["uid"] + ".ics"

            def on_put(r: Any) -> None:
                self._flushing = False
                refused = r.status in (400, 413, 415, 422)   # (the item itself: asking again gets the same answer)
                if r.status in (200, 201, 204) or refused:
                    if self.queue and self.queue[0] is job:
                        self.queue.pop(0)
                        self._save_json("queue.json", self.queue)
                        if refused:   # (kept aside, said in the log: the ones behind it go on)
                            self.app.logm("assistant: the server refused %s %s (HTTP %d): left out of the queue" % (kind, item.get("uid", ""), r.status))
                            self._save_json("refused.json", self._load_json("refused.json") + [job])
                        self.flush()

            self.app.https(
                target, on_put, method="PUT",
                headers={"Content-Type": "text/calendar; charset=utf-8"},
                body=ics, auth="caldav", timeout=20,
            )

        self._ensure_collection(url, mk, push_now)

    def sync(self) -> None:
        """Pull remote Radicale collections + flush pending local writes (non-blocking)."""
        if self._syncing or not self._has_creds():
            return
        if self.app.wifi()[0] < 2:
            return
        self._syncing = True
        self.flush()

        def pull_todos() -> None:
            def go(ok: bool) -> None:
                if not ok:
                    self._syncing = False
                    return

                def on_rep(r: Any) -> None:
                    self._syncing = False
                    if r.status in (200, 207):
                        remote = _parse_multistatus_ics(r.text, "VTODO")
                        queued_ids = {j["item"]["uid"] for j in self.queue if j.get("kind") == "todo"}
                        merged = [t for t in self.todos if t["uid"] in queued_ids]
                        seen = set(queued_ids)
                        for t in remote:
                            if t["uid"] not in seen:
                                merged.append(t)
                                seen.add(t["uid"])
                        self.todos = merged
                        self._save_json("todos.json", self.todos)

                self.app.https(
                    self.todo_url, on_rep, method="REPORT",
                    headers={"Depth": "1", "Content-Type": "application/xml; charset=utf-8"},
                    body=REPORT_TODOS, auth="caldav", timeout=25,
                )

            self._ensure_collection(self.todo_url, MKCAL_TODO, go)

        def go_cal(ok: bool) -> None:
            if not ok:
                pull_todos()
                return

            def on_rep(r: Any) -> None:
                if r.status in (200, 207):
                    remote = _parse_multistatus_ics(r.text, "VEVENT")
                    queued_ids = {j["item"]["uid"] for j in self.queue if j.get("kind") == "event"}
                    merged = [e for e in self.events if e["uid"] in queued_ids]
                    seen = set(queued_ids)
                    for e in remote:
                        if e["uid"] not in seen:
                            merged.append(e)
                            seen.add(e["uid"])
                    self.events = merged
                    self._save_json("events.json", self.events)
                pull_todos()

            self.app.https(
                self.cal_url, on_rep, method="REPORT",
                headers={"Depth": "1", "Content-Type": "application/xml; charset=utf-8"},
                body=REPORT_EVENTS, auth="caldav", timeout=25,
            )

        self._ensure_collection(self.cal_url, MKCAL_EVENT, go_cal)

    # ---- Tool operations (immediate local update + async Radicale push) ----
    def add_event(self, title: str, date: str = "", start: str = "", minutes: int = 30,
                  notes: str = "", category: str = "assistant") -> dict[str, Any]:
        ev = {
            "uid": str(uuid.uuid4()).upper(),
            "title": title.strip(),
            "date": date.strip() or time.strftime("%Y-%m-%d"),
            "start": start.strip(),
            "minutes": int(minutes or 30),
            "notes": notes.strip(),
            "category": category,
        }
        self.events.append(ev)
        self._save_json("events.json", self.events)
        self.queue.append({"kind": "event", "item": ev})
        self._save_json("queue.json", self.queue)
        self.flush()
        return ev

    def add_todo(self, title: str, due: str = "", notes: str = "") -> dict[str, Any]:
        item = {
            "uid": str(uuid.uuid4()).upper(),
            "title": title.strip(),
            "due": due.strip(),
            "notes": notes.strip(),
            "done": False,
        }
        self.todos.append(item)
        self._save_json("todos.json", self.todos)
        self.queue.append({"kind": "todo", "item": item})
        self._save_json("queue.json", self.queue)
        self.flush()
        return item

    def complete_todo(self, short_id: str) -> dict[str, Any] | None:
        sid = (short_id or "").strip().lower()
        if not sid: return None   # (every uid ends with "")
        for t in self.todos:
            if t.get("uid", "").lower().endswith(sid):
                t["done"] = True
                self._save_json("todos.json", self.todos)
                self.queue.append({"kind": "todo", "item": t})
                self._save_json("queue.json", self.queue)
                self.flush()
                return t
        return None

    def summary(self, days_back: int = 14, days_ahead: int = 30) -> str:
        now = time.time()
        d0 = time.strftime("%Y-%m-%d", time.localtime(now - max(0, days_back) * 86400))
        d1 = time.strftime("%Y-%m-%d", time.localtime(now + max(1, days_ahead) * 86400))
        evs = sorted(
            [e for e in self.events if d0 <= e.get("date", "") <= d1],
            key=lambda e: (e.get("date", ""), e.get("start", "")),
        )
        out = ["Assistant's Own Calendar & Activity Log:"]
        if evs:
            for e in evs[-40:]:
                when = (e.get("date", "") + (" " + e["start"] if e.get("start") else "")).strip()
                cat = f"[{e['category']}] " if e.get("category") and e["category"] != "assistant" else ""
                tail = f" — {e['notes'][:100]}" if e.get("notes") else ""
                out.append(f"- {when}  {cat}{e.get('title', '')}{tail}")
        else:
            out.append("(none yet)")
        open_todos = [t for t in self.todos if not t.get("done")]
        out.append("\nAssistant's Own To-dos:")
        if open_todos:
            for t in open_todos[:40]:
                sid = t["uid"][-6:] if len(t["uid"]) > 6 else t["uid"]
                due = f" (due {t['due']})" if t.get("due") else ""
                out.append(f"- [id {sid}] {t.get('title', '')}{due}")
        else:
            out.append("(none yet)")
        return "\n".join(out)
