"""
session_store.py — persistence, history format conversion, and question versioning for sessionkit.

Keeps held.json and status.txt in sync with sessionlog, translates between the call helper's OpenAI-shaped history
(`llm_hist`) and agentkit's Anthropic-shaped messages (`to_neutral` / `from_neutral`), and manages question edits,
deletes, and branch versions.
"""
from __future__ import annotations

import json
import os
import time
from typing import Any

import sessionlog
from slate import RD_FAST, RD_FLASH


def _is_placeholder(t: dict[str, Any]) -> bool:
    """Ephemeral `(no words heard)` speech bubble shown in-session until real speech replaces it (never persisted)."""
    return bool(t.get("placeholder")) or (
        t.get("role") == "user"
        and not t.get("audio")
        and str(t.get("text") or "").strip() == "(no words heard)"
    )


def _short_topic(turns: list[dict[str, Any]], visuals: list[dict[str, Any]]) -> str:
    for t in turns:
        if t.get("role") == "user" and t.get("text") and not _is_placeholder(t):
            s = " ".join(str(t["text"]).split())
            return s[:32] + ("…" if len(s) > 32 else "")
    if any(t.get("role") == "user" and t.get("audio") for t in turns):
        return "Saved voice clip"
    if visuals and visuals[-1].get("title"):
        return str(visuals[-1]["title"])[:32]
    return "Active session"


def _fmt_dur(secs: int) -> str:
    s = max(1, int(secs or 0))
    return f"{s // 60}:{s % 60:02d}"


def _fmt_time(ts: float) -> str:
    lt = time.localtime(ts)
    h = lt.tm_hour % 12 or 12
    ap = "AM" if lt.tm_hour < 12 else "PM"
    return f"{h}:{lt.tm_min:02d} {ap}"


def _status_line(
    turns: list[dict[str, Any]],
    visuals: list[dict[str, Any]],
    now: float,
    prop_pending: bool = False,
    prop_title: str = "",
) -> str:
    pend_a = sum(1 for t in turns if isinstance(t, dict) and t.get("pending") and t.get("audio"))
    unsent = sum(1 for t in turns if isinstance(t, dict) and t.get("unsent") and str(t.get("text", "")).strip())
    if pend_a > 0:
        return f"Pending · {pend_a} audio saved · {_fmt_time(now)}\n"
    if prop_pending:
        pt = (prop_title or "Review change")[:28]
        return f"Needs approval · {pt}\n"
    if unsent > 0:
        return f"Pending · Ready to send · {_fmt_time(now)}\n"
    topic = _short_topic(turns, visuals)
    return f"Holding: {topic} · {_fmt_time(now)}\n"


def _continuous_get(data_dir: str) -> bool:
    p = os.path.join(data_dir, "voice-dock.conf")
    try:
        for ln in open(p, encoding="utf-8"):
            k, eq, v = ln.strip().partition("=")
            if eq and k == "continuous":
                return v == "1"
    except OSError:
        pass
    return False


def _continuous_set(data_dir: str, on: bool) -> None:
    os.makedirs(data_dir, exist_ok=True)
    p = os.path.join(data_dir, "voice-dock.conf")
    with open(p + ".tmp", "w", encoding="utf-8") as f:
        f.write(f"continuous={1 if on else 0}\n")
    os.replace(p + ".tmp", p)


# ---- the one conversation in the two shapes its two ways of talking need ----
def to_neutral(hist: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """The kept messages as agentkit's: an assistant's tool_calls as tool_use blocks, the `tool` messages after it as
    one user message of tool_result blocks. What doesn't fit (a result with no call before it) is left out."""
    out: list[dict[str, Any]] = []
    for m in hist:
        role, text = m.get("role"), m.get("content")
        text = text if isinstance(text, str) else ""
        if role == "user":
            if text: out.append({"role": "user", "content": text})
        elif role == "assistant":
            blocks: list[dict[str, Any]] = [{"type": "text", "text": text}] if text else []
            for c in m.get("tool_calls") or []:
                fn = c.get("function") or {}
                try: inp = json.loads(fn.get("arguments") or "{}")
                except ValueError: inp = {}
                blocks.append({"type": "tool_use", "id": str(c.get("id", "")), "name": str(fn.get("name", "")), "input": inp if isinstance(inp, dict) else {}})
            if blocks: out.append({"role": "assistant", "content": blocks if len(blocks) > 1 or blocks[0]["type"] != "text" else text})
        elif role == "tool":
            res = {"type": "tool_result", "tool_use_id": str(m.get("tool_call_id", "")), "content": text}
            asked = out and out[-1]["role"] == "assistant" and isinstance(out[-1]["content"], list) and any(b.get("type") == "tool_use" for b in out[-1]["content"])
            more = out and out[-1]["role"] == "user" and isinstance(out[-1]["content"], list) and all(b.get("type") == "tool_result" for b in out[-1]["content"])
            if more: out[-1]["content"].append(res)
            elif asked: out.append({"role": "user", "content": [res]})
    while out and out[0]["role"] != "user": out.pop(0)
    return out


def from_neutral(msgs: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """agentkit's messages as the kept ones (the other way round)."""
    out: list[dict[str, Any]] = []
    for m in msgs:
        c = m.get("content")
        if isinstance(c, str):
            if c: out.append({"role": m.get("role", "user"), "content": c})
            continue
        if not isinstance(c, list): continue
        text = "\n\n".join(b.get("text", "") for b in c if isinstance(b, dict) and b.get("type") == "text" and b.get("text"))
        if m.get("role") == "assistant":
            calls = [{"id": b.get("id", ""), "type": "function", "function": {"name": b.get("name", ""), "arguments": json.dumps(b.get("input") or {}, ensure_ascii=False)}}
                     for b in c if isinstance(b, dict) and b.get("type") == "tool_use"]
            if calls: out.append({"role": "assistant", "content": text, "tool_calls": calls})
            elif text: out.append({"role": "assistant", "content": text})
        else:
            for b in c:
                if isinstance(b, dict) and b.get("type") == "tool_result":
                    r = b.get("content")
                    r = r if isinstance(r, str) else " ".join(x.get("text", "") for x in r if isinstance(x, dict)) if isinstance(r, list) else ""
                    out.append({"role": "tool", "tool_call_id": b.get("tool_use_id", ""), "content": r})
            if text: out.append({"role": "user", "content": text})
    return out


class _SessionStoreMixin:
    """Held-session persistence, archiving, taking up a kept session, and question branch versioning."""

    # ---- Held session persistence (at most one held thread, held silently on Back) ----
    def _held_path(self: Any) -> str:
        return os.path.join(self.a.data, "held.json")

    def _status_path(self: Any) -> str:
        return os.path.join(self.a.data, "status.txt")

    def _load_held(self: Any) -> None:
        p = self._held_path()
        if not os.path.isfile(p):
            return
        try:
            d = json.loads(open(p, "r", encoding="utf-8").read())
            if isinstance(d, dict):
                self.turns = [t for t in d.get("turns", []) if isinstance(t, dict) and not _is_placeholder(t)]
                lh = d.get("llm_hist")
                if isinstance(lh, list):
                    self.llm_hist = [m for m in lh if isinstance(m, dict) and m.get("role") in ("user", "assistant", "tool")]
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
                self.started_at = float(d.get("started") or d.get("updated") or 0.0)
                self.sid = str(d.get("sid") or "")
                self.chat_set = dict(d["settings"]) if isinstance(d.get("settings"), dict) else {}
                self.versions = dict(d["versions"]) if isinstance(d.get("versions"), dict) else {}
                self.active_turn = self.a.running.get(self.started_at)
                src = d.get("source")
                self.source = dict(src) if isinstance(src, dict) else None
        except (OSError, ValueError):
            pass

    def _save_held(self: Any) -> None:
        real_turns = [
            ({**{k: v for k, v in t.items() if k != "draft"}, "unsent": True} if t.get("draft") else t)
            for t in self.turns if not _is_placeholder(t)
        ]
        if not real_turns and not self.visuals and not (self.source or {}).get("items"):   # (an empty chat about something is kept: it was asked for)
            for p in (self._held_path(), self._status_path()):
                try:
                    os.unlink(p)
                except OSError:
                    pass
            sessionlog.index_drop(self.a.data, sessionlog.HELD)
            return
        now = time.time()
        if not self.started_at:
            self.started_at = now
        topic = _short_topic(real_turns, self.visuals)
        data: dict[str, Any] = {
            "topic": topic,
            "started": self.started_at,
            "updated": now,
            "continuous": self.dock.continuous,
            "turns": real_turns,
            "llm_hist": self.llm_hist[-80:],
            "visuals": self.visuals[-48:],
            "active_vis": self.active_vis,
        }
        if self.source:
            data["source"] = self.source
        if self.sid:
            data["sid"] = self.sid
        if self.chat_set:
            data["settings"] = self.chat_set
        if self.versions:
            data["versions"] = self.versions
        tmp = self._held_path() + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(data, f)
        os.replace(tmp, self._held_path())
        pend_props = self._pending_proposals()
        st = _status_line(
            real_turns,
            self.visuals,
            now,
            prop_pending=bool(pend_props),
            prop_title=str(((pend_props[-1].get("prop") or {}).get("title") or "") if pend_props else ""),
        )
        stmp = self._status_path() + ".tmp"
        with open(stmp, "w", encoding="utf-8") as f:
            f.write(st)
        os.replace(stmp, self._status_path())
        sessionlog.index_put(self.a.data, sessionlog.HELD, now, real_turns, self.visuals, self.source)

    def _archive_held(self: Any) -> str | None:
        """Permanently archive the current or on-disk held session before clearing it."""
        turns = [t for t in self.turns if not _is_placeholder(t)]
        visuals = self.visuals
        started = self.started_at or None
        source = self.source
        sid, hist, cs, vers = self.sid, self.llm_hist, self.chat_set, self.versions
        token = self.started_at
        if not sessionlog.has_user_turn(turns):
            p = self._held_path()
            if os.path.isfile(p):
                try:
                    d = json.loads(open(p, "r", encoding="utf-8").read())
                    if isinstance(d, dict):
                        turns = [t for t in (d.get("turns") or []) if isinstance(t, dict)]
                        visuals = [v for v in (d.get("visuals") or []) if isinstance(v, dict)]
                        started = float(d.get("started") or d.get("updated") or 0.0) or None
                        src = d.get("source")
                        source = dict(src) if isinstance(src, dict) else None
                        sid = str(d.get("sid") or "")
                        hist = [m for m in (d.get("llm_hist") or []) if isinstance(m, dict)]
                        cs = d.get("settings") if isinstance(d.get("settings"), dict) else {}
                        vers = d.get("versions") if isinstance(d.get("versions"), dict) else {}
                        token = float(d.get("started") or 0.0)
                except (OSError, ValueError):
                    turns = []
        if not sessionlog.has_user_turn(turns):
            return None
        kept = sessionlog.archive_session(
            self.a.data,
            turns,
            visuals,
            started=started,
            ended=time.time(),
            source=source,
            session_id=sid or None,
            llm_hist=hist,
            settings=cs,
            versions=vers,
        )
        if kept and token in self.a.running:   # (its answer still coming: it lands there, Answering… meanwhile)
            self.a.live_sid[token] = kept
            self.a.mark_live()
        return kept

    def take_up(self: Any, sid: str) -> bool:
        """Take a kept session up again in place of the one held: the held one is archived, the kept one becomes the
        held one (its turns, visuals and what the model was sent; one kept without that is rebuilt from its words) and
        keeps its id, so `+` files it where it was."""
        rec = sessionlog.load_session(self.a.data, sid)
        if not rec:
            return False
        self._quiet()
        if sid != self.sid:
            self._archive_held()
        self._clear_held()
        self.turns = [t for t in (rec.get("turns") or []) if isinstance(t, dict) and not _is_placeholder(t)]
        self.visuals = [v for v in (rec.get("visuals") or []) if isinstance(v, dict) and v.get("view_src")]
        hist = rec.get("llm_hist")
        if isinstance(hist, list) and hist:
            self.llm_hist = [m for m in hist if isinstance(m, dict) and m.get("role") in ("user", "assistant", "tool")]
        else:
            self.llm_hist = [{"role": t["role"], "content": str(t["text"])} for t in self.turns
                             if t.get("role") in ("user", "assistant") and str(t.get("text") or "").strip() and not t.get("pending")]
        self.started_at = float(rec.get("started") or 0.0)
        src = rec.get("source")
        self.source = dict(src) if isinstance(src, dict) else None
        self.chat_set = dict(rec["settings"]) if isinstance(rec.get("settings"), dict) else {}
        self.versions = dict(rec["versions"]) if isinstance(rec.get("versions"), dict) else {}
        self.active_turn = self.a.running.get(self.started_at)
        self.a.live_sid.pop(self.started_at, None)
        self.sid = sid
        self.last_vis = max(0, len(self.visuals) - 1)
        self.follow = True
        self._save_held()
        sessionlog.delete_session(self.a.data, sid, clips=False)
        self._session_started = False
        return True

    def _clear_held(self: Any) -> None:
        for p in (self._held_path(), self._status_path(), os.path.join(self.a.data, "text-conv.jsonl")):
            try:
                os.unlink(p)
            except OSError:
                pass
        sessionlog.index_drop(self.a.data, sessionlog.HELD)
        self.turns = []
        self.llm_hist = []
        self.visuals = []
        self.started_at = 0.0
        self.sid = ""
        self.source = None
        self.chat_set = dict(self.default_settings())
        self.versions = {}
        self.editing = None
        self.ctx_used = self.ctx_max = 0
        self._pending_first = ""
        self._seed_echo = ""
        self.active_vis = None
        self.last_vis = 0
        self.desk_full = False
        self.desk_off = 0.0
        self.cur_seg = 0
        self.tool_seg = 0
        self._recent_prop_results = []
        self.detail_modal = None
        self.live_partial = ""
        self.has_voice = False
        self.saved_cnt = 0
        self.saved_secs = 0
        self.conv = None
        self.dispatcher = self.make_dispatcher()

    def _start_fresh(self: Any) -> None:
        self._let_go()
        self._archive_held()
        self._clear_held()
        self.note = ""
        self.tool_status = ""
        self.pieces_out = 0
        self.draft_open = False
        self.send_pending = False
        self.dock.holding = False
        self.dock.timer_reset()
        if self.mode == "voice":
            if self.a.calling():
                # Keep warm SCO link open — clear conversation history and reload prompt silently with zero BT beeps
                self.a.call_reset(self.build_system(voice=True))
                self.a._call_clips.clear()   # (the helper lets go of what it held: the archived thread's clips are the sync's)
                self.call_state = "listening"
                self.dock.sync_capturing(enabled=True)
            else:
                self._start_call()
        else:
            self._ensure_conv()
        self.a.redraw(RD_FLASH)

    # ---- a question edited or deleted; its versions ----
    def _hist_at(self: Any, idx: int) -> int:
        """Where turn IDX (a question) starts in the kept history: its user message (the questions that reached the
        model are counted; a clip or a message waiting to be sent never did)."""
        k = sum(1 for t in self.turns[:idx] if t.get("role") == "user" and not t.get("pending") and not t.get("unsent"))
        seen = 0
        for h, m in enumerate(self.llm_hist):
            if m.get("role") == "user":
                if seen == k: return h
                seen += 1
        return len(self.llm_hist)

    def _next_q(self: Any, idx: int) -> int:
        for k in range(idx + 1, len(self.turns)):
            if self.turns[k].get("role") == "user": return k
        return len(self.turns)

    def _fork_at(self: Any, idx: int) -> None:
        """The chat from question IDX on, kept as one of its versions; the chat cut there."""
        h = self._hist_at(idx)
        v = self.versions.setdefault(str(idx), {"list": [], "cur": 0})
        if not v["list"]: v["list"].append({})
        v["list"][v["cur"]] = {"turns": self.turns[idx:], "hist": self.llm_hist[h:]}
        v["list"].append({})
        v["cur"] = len(v["list"]) - 1
        self.turns = self.turns[:idx]
        self.llm_hist = self.llm_hist[:h]
        for k in [k for k in self.versions if int(k) > idx]: self.versions.pop(k)   # (later questions' versions belonged to that branch)

    def _show_version(self: Any, idx: int, step: int) -> None:
        v = self.versions.get(str(idx))
        if not v or self.active_turn: return
        n = v["cur"] + step
        if not 0 <= n < len(v["list"]) or not v["list"][n]: return
        h = self._hist_at(idx)
        v["list"][v["cur"]] = {"turns": self.turns[idx:], "hist": self.llm_hist[h:]}
        self.turns = self.turns[:idx] + list(v["list"][n]["turns"])
        self.llm_hist = self.llm_hist[:h] + list(v["list"][n]["hist"])
        v["cur"] = n
        self.conv = None
        self._save_held()
        self.a.redraw(RD_FAST)

    def _edit_question(self: Any, idx: int) -> None:
        if self.mode != "text" or self.active_turn: self.a.toast("Edit a question when typing, with no answer coming"); return
        self.editing = idx
        self.ed_id = f"asst-{int(time.time() * 1000)}"
        self.ed_text = str(self.turns[idx].get("text") or "")
        self.kb_up = True
        self.a.redraw(RD_FAST)

    def _delete_question(self: Any, idx: int) -> None:
        """Question IDX and its answer gone (what the model was sent with them too)."""
        if self.active_turn: return
        end = self._next_q(idx)
        h0, h1 = self._hist_at(idx), (self._hist_at(end) if end < len(self.turns) else len(self.llm_hist))
        self.turns = self.turns[:idx] + self.turns[end:]
        self.llm_hist = self.llm_hist[:h0] + self.llm_hist[h1:]
        self.versions = {k: v for k, v in self.versions.items() if int(k) < idx}
        self.conv = None
        self._save_held()
        self.a.toast("Deleted")
        self.a.redraw(RD_FAST)
