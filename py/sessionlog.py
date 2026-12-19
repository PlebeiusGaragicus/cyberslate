"""
sessionlog.py — a session app's kept sessions (sessionkit): archived, listed, read, taken up again, deleted.

A session that ends (`+` in the header, another app's hand-over, a kept one taken up in its place) is written as
  `sessions/YYYY-MM-DD-HHMMSS.json`  its turns, visuals, what the model was sent (`llm_hist`), times, where it came from
  `sessions/YYYY-MM-DD-HHMMSS.md`    the same as Markdown, to read on the slate or carry off.
`chats.tsv` lists them, and the one held, newest first, a line each (ID, when, turns, clips waiting, key, what it is
about, its first words, 1 while an answer is coming; tabs between): what the slate's own screens read (chatdoor.c), and kept().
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


INDEX = "chats.tsv"
HELD = "held"   # the id of the session in front, in the list


def _flat(v: Any) -> str: return " ".join(str(v or "").split())


def _row(sid: str, when: float, turns: list[dict[str, Any]], visuals: Any, source: Any) -> dict[str, Any]:
    src = source if isinstance(source, dict) else {}
    said = sum(1 for t in turns if t.get("role") in ("user", "assistant") and (str(t.get("text", "")).strip() or t.get("audio")))
    return {"id": sid, "when": int(when), "turns": said, "pending": sum(1 for t in turns if (t.get("pending") and t.get("audio")) or t.get("unsent")),
            "key": _flat(src.get("key")), "about": _flat(" · ".join(i.get("title", "") for i in src.get("items") or []) or src.get("title")),
            "title": _flat(topic_of(turns, visuals) if has_user_turn(turns) else (src.get("title") or "No question yet")), "live": 0}


def _index_write(data_dir: str, rows: list[dict[str, Any]]) -> None:
    rows.sort(key=lambda r: (r["id"] == HELD, r["when"], r["id"]), reverse=True)
    tmp = os.path.join(data_dir, INDEX + ".tmp")
    with open(tmp, "w", encoding="utf-8") as f:
        for r in rows:
            f.write("\t".join([r["id"], str(r["when"]), str(r["turns"]), str(r["pending"]), r["key"], r["about"], r["title"], str(r.get("live", 0))]) + "\n")
    os.replace(tmp, os.path.join(data_dir, INDEX))


def _index_read(data_dir: str) -> list[dict[str, Any]]:
    """The list as it is kept; made again from the sessions themselves when it is missing."""
    try:
        with open(os.path.join(data_dir, INDEX), "r", encoding="utf-8") as f: lines = f.read().split("\n")
    except OSError:
        rows: list[dict[str, Any]] = []
        for r in list_sessions(data_dir):
            rec = load_session(data_dir, r["id"]) or {}
            rows.append(_row(r["id"], r["ended"], [t for t in (rec.get("turns") or []) if isinstance(t, dict)], rec.get("visuals"), rec.get("source")))
        try:
            d = json.loads(open(os.path.join(data_dir, "held.json"), "r", encoding="utf-8").read())
            turns = [t for t in (d.get("turns") or []) if isinstance(t, dict)]
            if turns or d.get("visuals"): rows.append(_row(HELD, float(d.get("updated") or 0), turns, d.get("visuals"), d.get("source")))
        except (OSError, ValueError, AttributeError):
            pass
        if os.path.isdir(data_dir): _index_write(data_dir, rows)
        return rows
    out = []
    for ln in lines:
        c = ln.split("\t")
        if len(c) in (7, 8) and (c[0] == HELD or _safe_id(c[0])):
            try: out.append({"id": c[0], "when": int(c[1]), "turns": int(c[2]), "pending": int(c[3]), "key": c[4], "about": c[5], "title": c[6],
                             "live": int(c[7]) if len(c) > 7 and c[7].isdigit() else 0})
            except ValueError: pass
    return out


def index_put(data_dir: str, sid: str, when: float, turns: list[dict[str, Any]], visuals: Any = None, source: Any = None) -> None:
    """SID's line written (the held session: sessionlog.HELD)."""
    rows = _index_read(data_dir)
    row = _row(sid, when, turns, visuals, source)
    row["live"] = next((r.get("live", 0) for r in rows if r["id"] == sid), 0)   # (an answer still coming stays marked)
    _index_write(data_dir, [r for r in rows if r["id"] != sid] + [row])


def index_live(data_dir: str, ids: "set[str]") -> None:
    """The Answering… marks: IDS' lines 1, the rest 0."""
    rows = _index_read(data_dir)
    if any(r.get("live", 0) != (1 if r["id"] in ids else 0) for r in rows):
        for r in rows: r["live"] = 1 if r["id"] in ids else 0
        _index_write(data_dir, rows)


def index_drop(data_dir: str, sid: str) -> None:
    rows = _index_read(data_dir)
    if any(r["id"] == sid for r in rows): _index_write(data_dir, [r for r in rows if r["id"] != sid])


def kept(data_dir: str, key: str = "", held: bool = False) -> list[dict[str, Any]]:
    """The kept sessions, newest first: {"id", "when", "turns", "pending", "key", "about", "title"} each. KEY: only
    the ones with it; HELD: the one in front too (its id sessionlog.HELD), first."""
    return [r for r in _index_read(data_dir) if (held or r["id"] != HELD) and (not key or r["key"] == key)]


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
    llm_hist: list[dict[str, Any]] | None = None,
    settings: dict[str, Any] | None = None,
    versions: dict[str, Any] | None = None,
) -> str | None:
    """Persist a conversation into `sessions/YYYY-MM-DD-HHMMSS.{json,md}`. Returns session id or None if empty.
    SESSION_ID: the id it was kept under before (one taken up again keeps its place); LLM_HIST: what the model was
    sent, so the session can be taken up again as it was."""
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
    if llm_hist:
        rec["llm_hist"] = [m for m in llm_hist if isinstance(m, dict)][-80:]
    if settings:
        rec["settings"] = dict(settings)
    if versions:
        rec["versions"] = dict(versions)

    jp = os.path.join(sdir, f"{sid}.json")
    mp = os.path.join(sdir, f"{sid}.md")
    jtmp, mtmp = jp + ".tmp", mp + ".tmp"
    with open(jtmp, "w", encoding="utf-8") as f:
        json.dump(rec, f, ensure_ascii=False, indent=2)
    os.replace(jtmp, jp)
    with open(mtmp, "w", encoding="utf-8") as f:
        f.write(format_markdown(rec))
    os.replace(mtmp, mp)
    index_put(data_dir, sid, ts_end, clean_turns, clean_vis, source)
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


def append_session(data_dir: str, sid: str, started: float, turns: list[dict[str, Any]], hist: list[dict[str, Any]]) -> bool:
    """An answer that came for a session kept meanwhile (SID, or the one STARTED then), added to its end."""
    if not sid:
        for r in list_sessions(data_dir):
            rec = load_session(data_dir, r["id"]) or {}
            if float(rec.get("started") or 0.0) == started: sid = r["id"]; break
    rec = load_session(data_dir, sid) if sid else None
    if not rec: return False
    return archive_session(data_dir, list(rec.get("turns") or []) + turns, rec.get("visuals"), started=rec.get("started"), ended=time.time(),
                           source=rec.get("source"), session_id=sid, llm_hist=list(rec.get("llm_hist") or []) + hist,
                           settings=rec.get("settings"), versions=rec.get("versions")) is not None


def load_session(data_dir: str, sid: str) -> dict[str, Any] | None:
    """An archived session's record ({"id", "turns", "visuals", "started", "llm_hist"?, "source"?}), or None."""
    if not _safe_id(sid):
        return None
    try:
        d = json.loads(open(os.path.join(sessions_dir(data_dir), f"{sid}.json"), "r", encoding="utf-8").read())
    except (OSError, ValueError):
        return None
    return d if isinstance(d, dict) else None


def delete_session(data_dir: str, sid: str, clips: bool = True) -> bool:
    """Remove an archived session: its two files and, with CLIPS, the recordings still waiting for their words that
    only it holds (`audio/NAME`). Returns whether it was there."""
    if not _safe_id(sid):
        return False
    rec = load_session(data_dir, sid)
    sdir = sessions_dir(data_dir)
    gone = False
    for ext in (".json", ".md"):
        try:
            os.unlink(os.path.join(sdir, sid + ext))
            gone = True
        except OSError:
            pass
    index_drop(data_dir, sid)
    if clips and rec:
        still = set(pending_session_audios(data_dir))
        for t in rec.get("turns") or []:
            fn = os.path.basename(str(t.get("audio") or "")) if isinstance(t, dict) else ""
            if fn and fn not in still:
                try:
                    os.unlink(os.path.join(data_dir, "audio", fn))
                except OSError:
                    pass
    return gone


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
                index_put(data_dir, n[:-5], float(d.get("ended") or 0), [t for t in turns if isinstance(t, dict)], d.get("visuals"), d.get("source"))
                changed_any = True
        except (OSError, ValueError):
            continue
    return changed_any
