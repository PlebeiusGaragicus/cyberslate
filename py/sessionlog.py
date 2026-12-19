"""
sessions.py — permanent archiving and browsing of Assistant conversations.

Every completed Assistant conversation (before `+` Start fresh or a Journal handoff clears `held.json`)
is archived atomically as both:
  - `sessions/YYYY-MM-DD-HHMMSS.json` (full structured turns, visuals, timestamps, optional source link)
  - `sessions/YYYY-MM-DD-HHMMSS.md`   (clean Markdown mirror for read-only viewing on device or export)
"""
from __future__ import annotations

import json
import os
import re
import time
from typing import Any


def sessions_dir(data_dir: str) -> str:
    return os.path.join(data_dir, "sessions")


def topic_of(turns: list[dict[str, Any]], visuals: list[dict[str, Any]] | None = None, max_len: int = 64) -> str:
    for t in turns:
        if t.get("role") == "user" and t.get("text"):
            s = " ".join(str(t["text"]).split())
            if s:
                return s[:max_len] + ("…" if len(s) > max_len else "")
    if visuals:
        for v in reversed(visuals):
            if v.get("title"):
                s = " ".join(str(v["title"]).split())
                if s:
                    return s[:max_len] + ("…" if len(s) > max_len else "")
    return "Conversation"


def has_user_turn(turns: list[dict[str, Any]]) -> bool:
    return any(
        isinstance(t, dict)
        and t.get("role") == "user"
        and (bool(str(t.get("text", "")).strip()) or bool(t.get("audio")))
        for t in turns
    )


def _fmt_when(ts: float) -> str:
    lt = time.localtime(ts)
    h = lt.tm_hour % 12 or 12
    ap = "AM" if lt.tm_hour < 12 else "PM"
    return f"{time.strftime('%b %d, %Y', lt)} · {h}:{lt.tm_min:02d} {ap}"


def format_markdown(rec: dict[str, Any]) -> str:
    topic = str(rec.get("topic") or "Conversation").strip() or "Conversation"
    started = float(rec.get("started") or rec.get("ended") or time.time())
    turns = [t for t in (rec.get("turns") or []) if isinstance(t, dict)]
    spoken_n = sum(
        1 for t in turns
        if t.get("role") in ("user", "assistant") and (str(t.get("text", "")).strip() or t.get("audio"))
    )
    meta = [f"{_fmt_when(started)}", f"{spoken_n} turn{'s' if spoken_n != 1 else ''}"]
    src = rec.get("source")
    if isinstance(src, dict) and src.get("app") == "journal":
        en = src.get("entry")
        meta.append(f"From Journal #{en}" if en else "From Journal")
    lines = [f"# {topic}", "", f"_{' · '.join(meta)}_", ""]
    for t in turns:
        role = t.get("role", "")
        txt = str(t.get("text", "")).strip()
        if role == "user" and txt:
            lines.append(f"**You:** {txt}")
            lines.append("")
        elif role == "user" and t.get("audio"):
            secs = int(t.get("secs") or 0)
            dur = f"{secs // 60}:{secs % 60:02d}" if secs > 0 else "audio"
            lines.append(f"**You:** _[Saved voice clip ({dur}) — awaiting transcription]_")
            lines.append("")
        elif role == "assistant" and txt:
            if "\n" in txt or txt.startswith(("#", "-", "*", "1.", ">", "|")):
                lines.append("**Assistant:**")
                lines.append("")
                lines.append(txt)
            else:
                lines.append(f"**Assistant:** {txt}")
            lines.append("")
        elif role == "saved" and txt:
            lines.append(f"> ✓ {txt}")
            lines.append("")
        elif role == "tool" and txt:
            lines.append(f"> _{txt}_")
            lines.append("")
        elif role == "proposal":
            pr = t.get("prop") or {}
            st = t.get("state", "pending")
            pt = str(pr.get("title") or "").strip()
            if st == "approved":
                lines.append(f"> ✓ {pr.get('done') or pt}")
            elif st == "dismissed":
                lines.append(f"> _Dismissed: {pt}_")
            else:
                lines.append(f"> _Pending approval: {pt}_")
            lines.append("")
        elif role == "visual":
            vtitle = str(t.get("title") or "Visual").strip()
            lines.append(f"> Visual: {vtitle}")
            lines.append("")
        elif role == "note" and txt:
            lines.append(f"_{txt}_")
            lines.append("")
    return "\n".join(lines).rstrip() + "\n"


def _safe_id(sid: str) -> bool:
    return bool(sid) and bool(re.match(r"^[A-Za-z0-9._-]+$", sid)) and ".." not in sid


def archive_session(
    data_dir: str,
    turns: list[dict[str, Any]],
    visuals: list[dict[str, Any]] | None = None,
    started: float | None = None,
    ended: float | None = None,
    source: dict[str, Any] | None = None,
    session_id: str | None = None,
) -> str | None:
    """Persist a conversation into `sessions/YYYY-MM-DD-HHMMSS.{json,md}`. Returns session id or None if empty."""
    clean_turns = [dict(t) for t in turns if isinstance(t, dict)]
    if not has_user_turn(clean_turns):
        return None
    clean_vis = [dict(v) for v in (visuals or []) if isinstance(v, dict)]
    now = time.time()
    ts_end = float(ended if ended is not None else now)
    ts_start = float(started if started is not None else ts_end)
    if ts_start <= 0:
        ts_start = ts_end

    sdir = sessions_dir(data_dir)
    os.makedirs(sdir, exist_ok=True)

    if session_id and _safe_id(session_id):
        sid = session_id
    else:
        base = time.strftime("%Y-%m-%d-%H%M%S", time.localtime(ts_start))
        sid = base
        n = 2
        while os.path.exists(os.path.join(sdir, f"{sid}.json")):
            sid = f"{base}-{n}"
            n += 1

    rec: dict[str, Any] = {
        "id": sid,
        "started": ts_start,
        "ended": ts_end,
        "topic": topic_of(clean_turns, clean_vis, max_len=64),
        "turns": clean_turns,
        "visuals": clean_vis,
    }
    if source and isinstance(source, dict):
        rec["source"] = dict(source)

    jp = os.path.join(sdir, f"{sid}.json")
    mp = os.path.join(sdir, f"{sid}.md")
    jtmp, mtmp = jp + ".tmp", mp + ".tmp"
    with open(jtmp, "w", encoding="utf-8") as f:
        json.dump(rec, f, ensure_ascii=False, indent=2)
    os.replace(jtmp, jp)
    with open(mtmp, "w", encoding="utf-8") as f:
        f.write(format_markdown(rec))
    os.replace(mtmp, mp)
    return sid


def list_sessions(data_dir: str) -> list[dict[str, Any]]:
    """Return archived sessions newest-first for the read-only Sessions browser."""
    sdir = sessions_dir(data_dir)
    if not os.path.isdir(sdir):
        return []
    out: list[dict[str, Any]] = []
    try:
        names = [n for n in os.listdir(sdir) if n.endswith(".json") and not n.endswith(".tmp")]
    except OSError:
        return []
    for n in names:
        sid = n[:-5]
        if not _safe_id(sid):
            continue
        jp = os.path.join(sdir, n)
        try:
            d = json.loads(open(jp, "r", encoding="utf-8").read())
            if not isinstance(d, dict):
                continue
            turns = [t for t in (d.get("turns") or []) if isinstance(t, dict)]
            spoken_n = sum(
                1 for t in turns
                if t.get("role") in ("user", "assistant") and (str(t.get("text", "")).strip() or t.get("audio"))
            )
            started = float(d.get("started") or d.get("ended") or os.path.getmtime(jp))
            ended = float(d.get("ended") or started)
            out.append({
                "id": sid,
                "title": str(d.get("topic") or topic_of(turns, d.get("visuals"))),
                "started": started,
                "ended": ended,
                "turns": spoken_n,
                "source": d.get("source") if isinstance(d.get("source"), dict) else None,
            })
        except (OSError, ValueError):
            continue
    out.sort(key=lambda r: (r["ended"], r["id"]), reverse=True)
    return out


def read_session_md(data_dir: str, sid: str) -> tuple[str, str]:
    """Return (title, markdown_text) for an archived session id."""
    if not _safe_id(sid):
        return ("Session", "_Invalid session id._")
    sdir = sessions_dir(data_dir)
    jp = os.path.join(sdir, f"{sid}.json")
    mp = os.path.join(sdir, f"{sid}.md")
    title = sid
    rec: dict[str, Any] | None = None
    if os.path.isfile(jp):
        try:
            d = json.loads(open(jp, "r", encoding="utf-8").read())
            if isinstance(d, dict):
                rec = d
                title = str(d.get("topic") or sid)
        except (OSError, ValueError):
            pass
    if os.path.isfile(mp):
        try:
            return (title, open(mp, "r", encoding="utf-8").read())
        except OSError:
            pass
    if rec is not None:
        return (title, format_markdown(rec))
    return (title, "_Could not open archived session._")


def pending_session_audios(data_dir: str) -> list[str]:
    """Return unique audio basenames still marked pending in any archived session."""
    sdir = sessions_dir(data_dir)
    if not os.path.isdir(sdir):
        return []
    seen: list[str] = []
    for n in sorted(os.listdir(sdir)):
        if not n.endswith(".json"):
            continue
        jp = os.path.join(sdir, n)
        try:
            d = json.loads(open(jp, "r", encoding="utf-8").read())
            if not isinstance(d, dict):
                continue
            for t in d.get("turns") or []:
                if isinstance(t, dict) and t.get("pending") and t.get("audio"):
                    fn = os.path.basename(str(t["audio"]))
                    if fn and fn not in seen:
                        seen.append(fn)
        except (OSError, ValueError):
            continue
    return seen


def resolve_session_audio(data_dir: str, fname: str, text: str) -> bool:
    """Replace pending audio FNAME with transcribed TEXT in archived sessions, updating both .json and .md."""
    sdir = sessions_dir(data_dir)
    if not os.path.isdir(sdir):
        return False
    base = os.path.basename(fname)
    changed_any = False
    for n in sorted(os.listdir(sdir)):
        if not n.endswith(".json"):
            continue
        jp = os.path.join(sdir, n)
        mp = os.path.join(sdir, n[:-5] + ".md")
        try:
            d = json.loads(open(jp, "r", encoding="utf-8").read())
            if not isinstance(d, dict):
                continue
            turns = d.get("turns") or []
            hit = False
            for t in turns:
                if isinstance(t, dict) and t.get("pending") and os.path.basename(str(t.get("audio") or "")) == base:
                    t["text"] = text.strip() or "(no words heard)"
                    t.pop("pending", None)
                    t.pop("audio", None)
                    t.pop("secs", None)
                    hit = True
            if hit:
                d["topic"] = topic_of(turns, d.get("visuals"), max_len=64)
                jtmp, mtmp = jp + ".tmp", mp + ".tmp"
                with open(jtmp, "w", encoding="utf-8") as f:
                    json.dump(d, f, ensure_ascii=False, indent=2)
                os.replace(jtmp, jp)
                with open(mtmp, "w", encoding="utf-8") as f:
                    f.write(format_markdown(d))
                os.replace(mtmp, mp)
                changed_any = True
        except (OSError, ValueError):
            continue
    return changed_any
