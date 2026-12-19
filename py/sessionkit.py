"""
sessionkit.py — a session with a model, voice first, for any app: the screen (SessionScreen) and its app (SessionApp).

The Assistant (the personal voice) and Blank Slate (the one that knows nothing of the owner) are this screen twice:
each app's own subclass says who the model is and what it can do, and nothing else differs. One session is held
(`held.json` in the app's data, a line in `status.txt`); `+` in the header archives it (sessionlog) and starts another.
With a headset it talks (app.call: hold to talk or continuous, live words, clips kept when the Studio is away); with
none it types (agentkit.run_turn). Both are one conversation to the model: `llm_hist`, in the call's shape, which
to_neutral() and from_neutral() turn to and from agentkit's.
"""
from __future__ import annotations

import json
import os
import time
from typing import Any, Callable

import agentkit
import kit
import slate
import sessionlog
import views
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, KB_TOP, LEFT, LIGHT,
    MARGIN, PALE, RD_FAST, RD_FLASH, RIGHT, SANS, SEMI, WHITE, Draw, Ev, Screen,
)


# Hot IDs for SessionScreen (kept well below kit.py's 9400+ HOT_ART_* range)
HOT_NEW = 1
HOT_VOICE = 2
HOT_DESK_EXPAND = 3
HOT_DESK_CLOSE = 4
HOT_DESK_PREV = 5
HOT_DESK_NEXT = 6
HOT_DESK_SHOW_ALL = 7
HOT_CALL_RETRY = 12
HOT_SAVED_RETRY = 13
HOT_TYPE_SEND = 14
HOT_TYPE_STOP = 15
HOT_UNSENT_SEND = 16
HOT_MODAL_CLOSE = 17
HOT_MODAL_UNDO = 18
HOT_MODAL_BG = 19
HOT_SWITCH_VOICE = 21
HOT_KEPT = 23
HOT_TTS = 25
HOT_START0 = 980  # an empty chat's starter chips (980..991)
HOT_Q0 = 860      # a question's bubble (860..919): hold it to edit or delete it
HOT_VER0 = 920    # its versions' ‹ › (920..979)
HOT_BANNER = 24
HOT_LINK0 = 800   # an answer's links (800..859)

# Inline visual pills (200..259), offline audio bubbles (300..459), tappable saved cards (500..559), inline proposals (600..759)
HOT_VIS_ROW0 = 200
HOT_AUDIO_PLAY0 = 300
HOT_AUDIO_BODY0 = 400
HOT_SAVED0 = 500
HOT_PROP_YES0 = 600
HOT_PROP_NO0 = 700

# An approved proposal's pill, by what Calendar was handed
PROP_DONE = {
    "todo_add": "Added to-do",
    "todo_edit": "Updated to-do",
    "todo_delete": "Removed to-do",
    "cal_add": "Added event",
    "cal_edit": "Updated event",
    "cal_delete": "Removed event",
}

# Hot IDs for FilesScreen & DocScreen
HOT_ARCHIVE_TOGGLE = 20
HOT_TAB0 = 22
HOT_FILE_ROW0 = 100
HOT_TALK_DOC = 30

LINE_PT = 9.0
BUB_PX = 16.0
BUB_PY = 10.0
TAIL_H = 16.0
GPAD = 12.0
SEND_W = 148.0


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


def _fmt_time(ts: float) -> str:
    lt = time.localtime(ts)
    h = lt.tm_hour % 12 or 12
    ap = "AM" if lt.tm_hour < 12 else "PM"
    return f"{h}:{lt.tm_min:02d} {ap}"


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


class SessionScreen(Screen):
    """A session with a model, voice first: the transcript, the Desk of pinned visuals, quiet saved badges, live
    transcription, hold or continuous talking, typing when there is no headset, one session held and the rest
    archived (sessionlog). An app's own screen is a subclass that says who the model is and what it can do:

        title               the header's word; hint_voice, hint_typed: the line of an empty session
        build_system(voice) the instructions (the same for the life of a session)
        make_dispatcher()   its tools: an object with tools(voice) → agentkit's {name: (spec, fn)} and run(name, input)
        on_begin()          once, as a session starts in front (a sync of the app's own)
        do_proposal(prop)   the user tapped Approve on a card the tools proposed (on_proposal)
        build_detail(i)     a saved badge's card for turn I ({"title", …}; None: it has none)
        undo_detail()       its Undo
        seed_preview()      True if the screen was filled for a picture (the app's previews)
        kept_list           True: "…" in the header lists the kept sessions, to take one up again or delete it
        banner()            (what the session is about, a button's word or ""): a strip under the header; on_banner()
        link_text(text)     an answer as it is drawn, with [words](address) links to tap; on_link(address)

    Another app opens a session here with an item in the app's inbox, {"kind": "open", …}, and the app opened at
    "open" (goto_open; C: chatdoor.c): "sid" a kept session taken up again; "key" the newest one kept under it
    ("fresh": a new one; "pick": its sessions to choose from); "about" and "title" what a new one is about (kept in
    its `source`, for the app's own build_system); "text" its first message, sent; "user" (+ "shown") and "answer" an
    exchange it begins with."""
    title = "Session"
    kept_list = False                                      # True: "…" in the header opens the kept sessions (KeptScreen)
    hint_voice = "Speak naturally."                        # the line of an empty session, with a headset
    hint_typed = "No headset connected — type anything."   # … and without

    name = "session"
    moves = True
    ticks = True

    def __init__(self, app: "SessionApp", seed_doc: str = "", seed_item: dict[str, Any] | None = None, preview_kind: str = "") -> None:
        super().__init__(app)
        self.a: SessionApp = app
        self.seed_doc = seed_doc
        self.seed_item: dict[str, Any] | None = dict(seed_item) if isinstance(seed_item, dict) else None
        self.preview_kind = preview_kind
        self.turns: list[dict[str, Any]] = []
        self.visuals: list[dict[str, Any]] = []
        self.started_at = 0.0
        self.sid = ""   # the id this session was kept under, if it was taken up again from the kept ones
        self.source: dict[str, Any] | None = None
        self._pending_first = ""
        self._seed_echo = ""
        self.active_vis: int | None = None
        self.last_vis = 0
        self.desk_full = False
        self.desk_off = 0.0
        self.desk_max_off = 0.0
        self.desk_rect = (0.0, 0.0, 0.0, 0.0)
        self.vis_hot_map: dict[int, int] = {}
        self.audio_play_map: dict[int, str] = {}
        self.audio_body_map: dict[int, str] = {}
        self.saved_hot_map: dict[int, int] = {}
        self.prop_yes_map: dict[int, str] = {}
        self.prop_no_map: dict[int, str] = {}
        self.link_map: dict[int, str] = {}
        self.playing_audio = ""
        self._resolved_wav_text = ""
        self.scroll_off = 0.0
        self.scroll_max = 0.0
        self.follow = True
        self.tx_top = 0.0
        self.tx_bot = 0.0

        # Header voice/speed selector card state
        self.voice_card_open = False
        self.vx = 230.0

        # Inline multi-proposal state + exact LLM history + turn round tracking + tappable detail popup
        self.llm_hist: list[dict[str, Any]] = []
        self.cur_seg = 0
        self.tool_seg = 0
        self._prop_seq = 0
        self._recent_prop_results: list[str] = []
        self.detail_modal: dict[str, Any] | None = None

        # Voice call state (shared kit.VoiceDock: State A Paused / State B PTT Held / State C Continuous)
        self.mode = "voice"        # voice | text (automatic fallback when no mic)
        self.call_state = "off"    # off | starting | listening | hearing | thinking | speaking | ending
        self.pieces_out = 0
        self.draft_open = False
        self.send_pending = False
        self.live_partial = ""
        self.saved_cnt = 0
        self.saved_secs = 0
        self.note = ""
        self.tool_status = ""
        self._session_started = False
        self._paused_for_list = False
        self._last_online = True
        self._last_mic_ready = False
        self.dock = kit.VoiceDock(
            self.a,
            continuous=_continuous_get(self.a.data) if self.a.data else False,
            on_hold_start=self._on_hold_start,
            on_hold_end=self._on_hold_end,
            on_continuous_change=self._on_continuous_change,
            on_action=self._on_dock_send,
            on_glyph_tap=self._on_glyph_tap,
        )

        # Text fallback state
        self.conv: agentkit.Conversation | None = None
        self._conv_base = 0   # how many of conv's messages the kept history holds already
        self.active_turn: Any = None
        self.live_reply = ""
        self.ed_id = f"asst-{int(time.time() * 1000)}"
        self.ed_text = ""
        self.kb_up = False
        self.draft_text = ""

        self.chat_set: dict[str, Any] = {}       # this chat's settings (model, thinking, terse, mode, …): default_settings()
        self.versions: dict[str, Any] = {}       # a question's versions: {str(turn index): {"list": [{"turns", "hist"}], "cur"}}
        self.editing: int | None = None          # the question being edited (its turn index)
        self.ctx_used = self.ctx_max = 0         # the last answer's prompt and the model's window, in tokens
        self.q_hot_map: dict[int, int] = {}
        self.starter_map: dict[int, str] = {}
        self.ver_hot_map: dict[int, tuple[int, int]] = {}
        self.dispatcher = self.make_dispatcher()

    # ---- what the app's own screen says (the class's docstring) ----
    def build_system(self, voice: bool) -> str: return ""
    def make_dispatcher(self) -> Any: raise NotImplementedError("a session's screen gives its tools: make_dispatcher()")
    def on_begin(self) -> None: pass
    def do_proposal(self, prop: dict[str, Any]) -> None: pass
    def build_detail(self, turn_idx: int) -> "dict[str, Any] | None": return None
    def undo_detail(self) -> None: pass
    def seed_preview(self) -> bool: return False
    def default_settings(self) -> dict[str, Any]: return {}            # a new chat's settings (chat_set)
    def turn_model(self) -> str: return str(self.chat_set.get("model") or "default")
    def turn_effort(self) -> "str | None": return self.chat_set.get("thinking") or None
    def long_replies(self) -> bool: return not self.chat_set.get("terse")
    def prepare_message(self, msg: str) -> "tuple[str, str | None]": return msg, None   # (what is sent for MSG, its turn's effort)
    def on_items_changed(self) -> None: pass                          # what the chat is about changed (source["items"])
    def header_extra(self) -> "list[tuple[str, int]]": return []     # more of the header's round buttons, right of + ([(label, hot)])
    def on_header(self, hot: int) -> None: pass
    def starters(self) -> "list[tuple[str, str]]": return []        # an empty chat's questions to start with: [(chip, what is asked)]
    def banner(self) -> "tuple[str, str] | None": return None   # (what the session is about, its button's word) under the header
    def on_banner(self) -> None: pass
    def link_text(self, text: str) -> str: return text        # an answer as drawn: its own [words](address) links are tappable
    def on_link(self, address: str) -> None: pass

    def enter(self) -> None:
        self._load_held()
        if not self.turns and not self.chat_set: self.chat_set = dict(self.default_settings())
        self.dock.continuous = _continuous_get(self.a.data)
        if self.seed_item is not None:
            item, self.seed_item = self.seed_item, None
            if item.get("kind") == "open": self.apply_open(item, start_now=False)
            else: self.apply_seed(item, start_now=False)
        if self.seed_preview():
            return
        # Defer starting audio/sync one beat so `goto_files` / `goto_doc` / `goto_seed` settle cleanly.
        self.a.after(0.01, self._begin_session)

    def resume(self) -> None:
        if self._paused_for_list:   # (back from the kept sessions: the one held, or the one taken up, goes on)
            self._paused_for_list = False
            self._session_started = False
            self.a.after(0.05, self._restart_seeded)   # (it waits for the call that was ended to be gone)
        self.a.redraw(RD_FAST)

    def _is_online(self) -> bool:
        pk = getattr(self, "preview_kind", "")
        if pk in ("offline_text", "offline_voice"):
            return False
        if getattr(self.a, "preview", False):
            return True
        return bool(self.a.wifi()[1] or self.a.piggyback())

    def _has_headset(self) -> bool:
        pk = getattr(self, "preview_kind", "")
        if pk == "offline_voice":
            return True
        if pk == "offline_text" or getattr(self.a, "preview", False):
            return False
        return self.a.mic() >= 2

    def _begin_session(self) -> None:
        if self._session_started or self._paused_for_list or self.a.top() is not self:
            return
        self._session_started = True
        self._last_online = self._is_online()
        self.on_begin()
        if any(t.get("pending") and t.get("audio") for t in self.turns) and self._last_online:
            self.a.sync_pending_audio()
        has_mic = self._has_headset()
        self._last_mic_ready = has_mic
        self.mode = "voice" if has_mic else "text"
        if self.mode == "voice":
            self._start_call()
        else:
            self._ensure_conv()
            if self._pending_first:
                msg, self._pending_first, self._seed_echo = self._pending_first, "", ""
                self._send_text(msg, already_shown=True)
            else:
                self.a.redraw(RD_FAST)

    def _quiet(self) -> None:
        """Nothing heard or said: the call ended; a typed answer coming goes on by itself (_let_go)."""
        self._stop_audio_preview()
        self.dock.sync_capturing(False)
        if self.a.calling():
            self.a.call_end()
        self._let_go()

    def _let_go(self) -> None:
        """A typed answer coming goes on without this screen: it lands in its session wherever that is by then
        (SessionApp.land: in front, held, or kept), and Recent chats says "Answering…" meanwhile."""
        self.active_turn = None
        self.live_reply = ""
        self.tool_status = ""

    def new_with(self, item: dict[str, Any]) -> None:
        """The held session kept, and a new one begun as ITEM says (the class's docstring)."""
        self._quiet()
        self._archive_held()
        self._clear_held()
        self.started_at = time.time()
        src: dict[str, Any] = {}
        for k in ("key", "about", "title"):
            if item.get(k): src[k] = str(item[k])
        if src.get("about"): src["items"] = [{"about": src["about"], "title": src.get("title", "")}]
        self.source = src or None
        user, answer, text = str(item.get("user") or "").strip(), str(item.get("answer") or "").strip(), str(item.get("text") or "").strip()
        if user and answer:
            self.turns = [{"role": "user", "text": str(item.get("shown") or "").strip() or user}, {"role": "assistant", "text": answer}]
            self.llm_hist = [{"role": "user", "content": user}, {"role": "assistant", "content": answer}]
        elif text:
            self.turns = [{"role": "user", "text": text}]
            self._pending_first = self._seed_echo = text
        self.note = self.tool_status = ""
        self.follow = True
        self._save_held()

    def apply_open(self, item: dict[str, Any], start_now: bool = True) -> None:
        """Another app's item {"kind": "open", …} (the class's docstring): the session it names in front. "add": one
        more thing this chat is about (the picker's choice: the slate's chatpick.c), up to four."""
        if item.get("add"):
            name, title = str(item["add"]), str(item.get("title") or "")
            src = dict(self.source or {})
            items = [i for i in (src.get("items") or ([{"about": src["about"], "title": src.get("title", "")}] if src.get("about") else [])) if i.get("about") != name]
            if len(items) >= 4: self.a.toast("A chat is about four things at most"); return
            items.append({"about": name, "title": title})
            src["items"] = items
            if not src.get("key"): src.update(key="about:" + name, about=name, title=title)
            self.source = src
            if not self.started_at: self.started_at = time.time()
            self.on_items_changed()
            self._save_held()
            self.a.redraw(RD_FAST)
            return
        sid, key = str(item.get("sid") or ""), str(item.get("key") or "")
        mine = bool(key) and (self.source or {}).get("key") == key and bool(self.turns)
        rows = sessionlog.kept(self.a.data, key) if key else []
        pick = bool(item.get("pick")) and (mine or bool(rows))
        if sid:
            if sid != sessionlog.HELD and not self.take_up(sid): self.a.toast("That chat can't be opened")
        elif pick:
            self._quiet()
            self._paused_for_list = True
            self.a.after(0.02, lambda: self.a.push(KeptScreen, self, key, item))
        elif key and not item.get("fresh") and (mine or rows):
            if not mine: self.take_up(rows[0]["id"])
        else:
            self.new_with(item)
        if start_now and not pick:
            self._session_started = False
            self.a.after(0.05, self._restart_seeded)
        self.a.redraw(RD_FAST)

    def apply_seed(self, item: dict[str, Any], start_now: bool = True) -> None:
        """Archive any active held session and seed Turn 1 from another app (e.g. Journal).
        If a voice call is already live, reset it in-session over the open SCO link instead of hanging up."""
        text = str(item.get("text") or "").strip()
        if not text:
            return
        live_call = bool(start_now and self.a.calling())
        if not live_call and self.a.calling():
            self.a.call_end()
        self._let_go()
        self._archive_held()
        self._clear_held()
        self.started_at = time.time()
        src_app = str(item.get("source") or "").strip()
        if src_app:
            src: dict[str, Any] = {"app": src_app}
            if item.get("entry") is not None:
                src["entry"] = item.get("entry")
            if item.get("audio"):
                src["audio"] = str(item.get("audio"))
            self.source = src
        else:
            self.source = None
        self.turns = [{"role": "user", "text": text}]
        self._seed_echo = text
        self.note = ""
        self.tool_status = ""
        self.follow = True
        self._save_held()
        if live_call:
            self._pending_first = ""
            self.send_pending = True
            self.call_state = "thinking"
            self.a.call_reset(self.build_system(voice=True))
            self.a.call_say(text)
        else:
            self._pending_first = text
            if start_now:
                self._session_started = False
                self.a.after(0.05, self._restart_seeded)
        self.a.redraw(RD_FAST)

    def _restart_seeded(self) -> None:
        if self.a.top() is not self:
            return
        if self.a.calling():
            self.a.after(0.1, self._restart_seeded)
            return
        self._begin_session()

    def leave(self) -> None:
        self._stop_audio_preview()
        self.dock.sync_capturing(False)
        if self.a.calling():
            self.a.call_end()
        self._let_go()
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

    def _save_held(self) -> None:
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

    def _archive_held(self) -> str | None:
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

    def take_up(self, sid: str) -> bool:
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

    def _clear_held(self) -> None:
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
        self.saved_cnt = 0
        self.saved_secs = 0
        self.conv = None

    def _start_fresh(self) -> None:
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

    # ---- Tool UI callbacks ----
    def _insert_after_seg(self, seg_id: int, item: dict[str, Any]) -> None:
        """Insert a tool/saved/proposal/visual item right after its originating LLM round (prevents mid-sentence splice)."""
        if seg_id > 0:
            item["after_seg"] = seg_id
            for idx in range(len(self.turns) - 1, -1, -1):
                t = self.turns[idx]
                if t.get("role") == "user":
                    break
                if t.get("seg") == seg_id or t.get("after_seg") == seg_id:
                    self.turns.insert(idx + 1, item)
                    return
        self.turns.append(item)

    def _add_visual(self, vis: dict[str, Any]) -> None:
        idx = len(self.visuals)
        self.visuals.append(vis)
        self.active_vis = idx
        self.last_vis = idx
        self.desk_off = 0.0
        self.desk_full = False
        self._insert_after_seg(self.tool_seg, {"role": "visual", "vis_idx": idx, "title": str(vis.get("title") or "Visual")})
        self.follow = True
        self._save_held()
        self.a.redraw(RD_FAST)

    def _add_tool_activity(self, icon: str, label: str) -> None:
        self._insert_after_seg(self.tool_seg, {"role": "tool", "icon": icon, "text": label})
        self.follow = True
        self._save_held()
        self.a.redraw(RD_FAST)

    def _add_saved_badge(self, label: str, meta: dict[str, Any] | None = None) -> None:
        item: dict[str, Any] = {"role": "saved", "text": label}
        if meta:
            item["meta"] = dict(meta)
        self._insert_after_seg(self.tool_seg, item)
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

    def _pending_proposals(self) -> list[dict[str, Any]]:
        return [t for t in self.turns if t.get("role") == "proposal" and t.get("state") == "pending"]

    def _add_proposal(self, prop: dict[str, Any]) -> None:
        self._prop_seq += 1
        pid = f"p-{int(time.time() * 1000)}-{self._prop_seq}"
        self._insert_after_seg(self.tool_seg, {
            "role": "proposal",
            "prop_id": pid,
            "prop": dict(prop),
            "state": "pending",
        })
        self.follow = True
        self._save_held()
        self.a.redraw(RD_FAST)

    def _answer_proposals(self) -> str:
        parts: list[str] = []
        if self._recent_prop_results:
            parts.extend(self._recent_prop_results)
            self._recent_prop_results = []
        pends = self._pending_proposals()
        if pends:
            names = ", ".join(f"\"{(p.get('prop') or {}).get('title', '')}\"" for p in pends)
            parts.append(
                f"Still waiting for the user's tap on: {names}. Only a tap on Approve does it, a tap on Dismiss "
                f"drops it; nothing they say counts as either."
            )
        return " ".join(parts) if parts else "No proposal is pending."

    def _approve_proposal(self, prop_id: str | None = None) -> None:
        targets = [
            t for t in self._pending_proposals()
            if prop_id is None or t.get("prop_id") == prop_id
        ]
        if not targets:
            return
        for t in targets:
            prop = t.get("prop") or {}
            self.do_proposal(prop)
            t["state"] = "approved"
            t["meta"] = {"kind": "proposal", "proposal": dict(prop), "reverted": False}
            done_s = str(prop.get("done") or f"Approved: {prop.get('title', '')}")
            self._recent_prop_results.append(done_s)
        self._save_held()
        self.a.redraw(RD_FAST)

    def _dismiss_proposal(self, prop_id: str | None = None) -> None:
        targets = [
            t for t in self._pending_proposals()
            if prop_id is None or t.get("prop_id") == prop_id
        ]
        if not targets:
            return
        for t in targets:
            prop = t.get("prop") or {}
            t["state"] = "dismissed"
            self._recent_prop_results.append(f"Dismissed \"{prop.get('title', '')}\".")
        self._save_held()
        self.a.redraw(RD_FAST)

    # ---- Tappable confirmation card modal ----
    def _voice_changed(self) -> None:
        if self.a.calling():
            _, _, r, rates = self.a.voice()
            if 0 <= r < len(rates):
                self.a.call_speed(rates[r])

    # ---- Voice call management ----
    def _start_call(self) -> None:
        if self.a.calling():
            return
        self.note = ""
        self.call_state = "starting"
        self.dock.holding = False
        self.dock.continuous = _continuous_get(self.a.data)
        self.dock.timer_reset()
        self.pieces_out = 0
        self.draft_open = False
        self.live_partial = ""
        self.saved_cnt = 0
        self.saved_secs = 0
        first_turn = self._pending_first
        self._pending_first = ""
        # Hold off automatic Continuous `call_talk()` on startup `state listening` until `first_turn` enters thinking.
        self.send_pending = bool(first_turn)
        if self.llm_hist:
            # Resume with exact structured LLM history (including tool_calls + tool results) just like the original chat
            hist = list(self.llm_hist[-60:])
            while hist and hist[0].get("role") != "user":
                hist.pop(0)
        else:
            hist = [
                {"role": t["role"], "content": t["text"]}
                for t in self.turns[-30:]
                if t.get("role") in ("user", "assistant")
                and t.get("text")
                and not t.get("pending")
                and not t.get("unsent")
            ]
        if first_turn and hist and hist[-1].get("role") == "user" and hist[-1].get("content") == first_turn:
            hist = hist[:-1]
        # Always run cyberslate-call in explicit-send mode (`ptt=True`) so both PTT holds (State B) and hands-free
        # Continuous streaming (State C) buffer cleanly until Send is tapped, with zero mid-thought VAD cutoffs.
        self.a.call(
            instructions=self.build_system(voice=True),
            on=self._on_call,
            first=first_turn or None,
            model=self.turn_model(),
            tools=[dict(spec, name=n) for n, (spec, _fn) in self.dispatcher.tools(voice=True).items()],
            wave=True,
            ptt=True,
            history=hist if hist else None,
            long_replies=self.long_replies(),
        )
        self.a.call_continuous(self.dock.continuous)
        self.a.redraw(RD_FAST)

    def _has_pending_audio(self) -> bool:
        return any(t.get("pending") and t.get("audio") for t in self.turns)

    def _unsent_texts(self) -> list[str]:
        return [str(t.get("text", "")).strip() for t in self.turns if t.get("role") == "user" and t.get("unsent") and str(t.get("text", "")).strip()]

    def _has_live(self) -> bool:
        """Words said in this call that Send would answer: written out, being written out, or being heard."""
        return self.draft_open or self.pieces_out > 0 or bool(self.live_partial)

    def _can_send_voice(self) -> bool:
        return (
            self._is_online()
            and (self._has_live() or bool(self._unsent_texts()))
            and not self.send_pending
            and self.call_state not in ("off", "starting", "ending")
            and self.saved_cnt == 0
        )

    def _stop_audio_preview(self) -> None:
        if not self.playing_audio:
            return
        self.playing_audio = ""
        if self.a.calling():
            self.a.call_play_wav_stop()
        else:
            self.a.play_stop()

    def _on_audio_play_ev(self, what: str, _v: Any) -> None:
        if what in ("end", "err") and self.playing_audio:
            self.playing_audio = ""
            self.a.redraw(RD_FAST)

    def _toggle_audio_bubble(self, fname: str) -> None:
        if not fname:
            return
        if self.playing_audio == fname:
            self._stop_audio_preview()
            self.a.redraw(RD_FAST)
            return
        self._stop_audio_preview()
        abs_p = os.path.join(self.a.data, "audio", os.path.basename(fname))
        if not os.path.isfile(abs_p):
            self.a.toast("Audio file missing")
            return
        self.playing_audio = os.path.basename(fname)
        if self.a.calling():
            self.a.call_play_wav(abs_p)
        else:
            self.a.play(abs_p, on=self._on_audio_play_ev)
        self.a.redraw(RD_FAST)

    def _on_hold_start(self) -> None:
        self._stop_audio_preview()
        self.follow = True
        self.a.call_talk()
        self.a.redraw(RD_FAST)

    def _on_hold_end(self) -> None:
        if self.call_state == "hearing":
            self.a.call_pause()
            if not self.pieces_out:
                self.pieces_out = 1
        self.a.redraw(RD_FAST)

    def _on_continuous_change(self, on: bool) -> None:
        _continuous_set(self.a.data, on)
        self.a.call_continuous(on)
        if on:
            self.follow = True
            if self.call_state in ("listening", "speaking") and not self.send_pending:
                self.a.call_talk()
        else:
            if self.call_state == "hearing":
                self.a.call_pause()
                if not self.pieces_out:
                    self.pieces_out = 1
        self._save_held()
        self.a.redraw(RD_FAST)

    def _on_glyph_tap(self) -> None:
        if self.call_state in ("speaking", "thinking"):
            self._stop_audio_preview()
            self.follow = True
            self.a.call_talk()
            self.a.redraw(RD_FAST)

    def _send_unsent_turns(self) -> bool:
        if not self._is_online():
            return False
        parts = self._unsent_texts()
        if not parts:
            return False
        combined = "\n\n".join(parts) if self.mode == "text" else " ".join(parts)
        for t in self.turns:
            if t.get("unsent"):
                t.pop("unsent", None)
        self._save_held()
        if self.mode == "voice" and self.a.calling():
            self._seed_echo = combined
            self.send_pending = True
            self.follow = True
            self.dock.timer_reset()
            self.a.call_say(combined)
            self.a.redraw(RD_FAST)
        else:
            self._send_text(combined, already_shown=True)
        return True

    def _on_dock_send(self) -> None:
        self._stop_audio_preview()
        if not self._is_online():
            if self.dock.continuous and self.call_state not in ("off", "starting", "ending"):
                self.dock.continuous = False
                self.dock.timer_pause()
                self.dock.sync_capturing(enabled=True)
                self.a.call_continuous(False)
                if self.call_state == "hearing":
                    self.a.call_pause()
                    if not self.pieces_out:
                        self.pieces_out = 1
                self.a.redraw(RD_FAST)
            return
        if not self._can_send_voice():
            return
        if not self._has_live() and self._unsent_texts():
            self._send_unsent_turns()
            return
        self.send_pending = True
        self.follow = True
        self.dock.timer_reset()
        self.a.call_send()
        self.a.redraw(RD_FAST)

    def tick(self) -> None:
        if self.mode == "voice" and self.call_state not in ("off", "starting", "ending"):
            self.dock.tick_timer(active=True)
        if self.a.preview or not self._session_started:
            return
        dirty = False
        on_net = self._is_online()
        if on_net != self._last_online:
            self._last_online = on_net
            if on_net:
                if self.a.calling():
                    self.a.call_retry()
                if self._has_pending_audio():
                    self.a.sync_pending_audio()
            dirty = True
        if self.mode == "text":
            mic_ready = self._has_headset()
            if mic_ready != self._last_mic_ready:
                self._last_mic_ready = mic_ready
                dirty = True
        if dirty:
            self.a.redraw(RD_FAST)

    def _clear_placeholder(self) -> None:
        self.turns = [t for t in self.turns if not _is_placeholder(t)]

    def _on_call(self, what: str, v: Any) -> None:
        if what == "state":
            self.call_state = str(v)
            if self.call_state == "thinking":
                self.dock.timer_reset()
                self.send_pending = False
                self.draft_open = False
                for t in self.turns:
                    t.pop("draft", None)
                self.pieces_out = 0
                self.live_partial = ""
                self.follow = True
            elif self.call_state == "hearing":
                self.dock.timer_start()
                self.send_pending = False
                self.tool_status = ""
                self.follow = True
            elif self.call_state == "speaking":
                self.dock.timer_pause()
                self.send_pending = False
                self.tool_status = ""
                self.live_partial = ""
            elif self.call_state == "listening":
                if not self.pieces_out:
                    self.tool_status = ""
                if self.dock.continuous and not self.dock.holding and not self.send_pending:
                    self.a.call_talk()
                    self.dock.timer_start()
                elif not self.dock.holding:
                    self.dock.timer_pause()
        elif what == "holding":
            try:
                self.pieces_out = int(v)
            except (ValueError, TypeError):
                pass
        elif what == "partial":
            self._clear_placeholder()
            s = str(v)
            if "\t" in s:
                lk, tl = kit.split_live_partial(s)
                self.live_partial = f"{lk}\t{tl}" if tl else lk
            else:
                self.live_partial = s.strip()
            self.follow = True
        elif what == "wav_done":
            if self.playing_audio:
                self.playing_audio = ""
        elif what == "saved_wav":
            parts = str(v).split()
            fname = os.path.basename(parts[0]) if parts else ""
            try:
                secs = max(1, int(parts[1])) if len(parts) > 1 else 1
            except ValueError:
                secs = 1
            if fname and self.call_state not in ("off", "ending"):
                self.a._call_clips.add(fname)
            if fname and not any(t.get("audio") == fname for t in self.turns):
                self._clear_placeholder()
                if not self.started_at:
                    self.started_at = time.time()
                self.turns.append({"role": "user", "audio": fname, "secs": secs, "text": "", "pending": True})
                self.send_pending = False
                self.live_partial = ""
                self.follow = True
                self._save_held()
        elif what == "saved_ok":
            parts = str(v).split(" ", 1)
            fname = os.path.basename(parts[0]) if parts else ""
            said = parts[1].strip() if len(parts) > 1 else ""
            if fname:
                self.a._call_clips.discard(fname)
                if self.playing_audio == fname:
                    self._stop_audio_preview()
                for t in self.turns:
                    if t.get("audio") == fname and t.get("pending"):
                        t["text"] = said or "(no words heard)"
                        t.pop("pending", None)
                        t.pop("audio", None)
                        t.pop("secs", None)
                        if said:
                            t.pop("placeholder", None)
                            t["draft"] = True
                            self.draft_open = True
                            self._resolved_wav_text = said
                        else:
                            t["placeholder"] = True
                        break
                self.follow = True
                self._save_held()
        elif what == "saved_giveup":
            fname = os.path.basename(str(v).strip())
            if fname:
                self.a._call_clips.discard(fname)
            return
        elif what == "saved":
            parts = str(v).split()
            try:
                self.saved_cnt = int(parts[0]) if len(parts) > 0 else 0
                self.saved_secs = int(parts[1]) if len(parts) > 1 else 0
            except ValueError:
                self.saved_cnt, self.saved_secs = 0, 0
            if self.saved_cnt > 0:
                self.send_pending = False
        elif what in ("heard+", "heard"):
            s = str(v)
            self._clear_placeholder()
            if self.pieces_out > 0:
                self.pieces_out -= 1
            self.live_partial = ""
            if self._resolved_wav_text and s.strip() == self._resolved_wav_text.strip():
                self._resolved_wav_text = ""
            else:
                self._resolved_wav_text = ""
                if not self.started_at:
                    self.started_at = time.time()
                if self.draft_open and self.turns and self.turns[-1]["role"] == "user" and not self.turns[-1].get("pending"):
                    self.turns[-1]["text"] += " " + s
                    self.turns[-1]["draft"] = True
                else:
                    self.turns.append({"role": "user", "text": s, "draft": True})
                    self.draft_open = True
                self.follow = True
                self._save_held()
        elif what in ("you", "typed"):
            s = str(v)
            self._clear_placeholder()
            self.live_partial = ""
            self.draft_open = False
            if not self.started_at:
                self.started_at = time.time()
            if self._seed_echo and s.strip() == self._seed_echo.strip() and self.turns and self.turns[-1].get("role") == "user":
                self._seed_echo = ""
            else:
                self._seed_echo = ""
                self.turns.append({"role": "user", "text": s})
            self.follow = True
            self._save_held()
        elif what == "hist":
            try:
                msg = json.loads(str(v))
            except ValueError:
                return
            if isinstance(msg, dict) and msg.get("role") in ("user", "assistant", "tool"):
                role = msg["role"]
                if (
                    role in ("user", "assistant")
                    and "tool_calls" not in msg
                    and self.llm_hist
                    and self.llm_hist[-1].get("role") == role
                    and "tool_calls" not in self.llm_hist[-1]
                ):
                    self.llm_hist[-1]["content"] = (str(self.llm_hist[-1].get("content") or "") + " " + str(msg.get("content") or "")).strip()
                else:
                    self.llm_hist.append(msg)
                self._save_held()
            return
        elif what == "turn_seg":
            try:
                self.cur_seg = int(v)
            except (ValueError, TypeError):
                self.cur_seg = 0
            return
        elif what == "tool_round":
            try:
                self.tool_seg = int(v)
            except (ValueError, TypeError):
                self.tool_seg = 0
            return
        elif what == "agent":
            s = str(v)
            self.send_pending = False
            self.tool_status = ""
            placed = False
            if self.cur_seg > 0:
                for idx in range(len(self.turns) - 1, -1, -1):
                    t = self.turns[idx]
                    if t.get("role") == "user":
                        break
                    if t.get("role") == "assistant" and t.get("seg") == self.cur_seg:
                        t["text"] += " " + s
                        placed = True
                        break
            elif self.turns and self.turns[-1].get("role") == "assistant":
                self.turns[-1]["text"] += " " + s
                placed = True
            if not placed:
                after_tool = bool(self.turns and self.turns[-1].get("role") in ("tool", "saved", "proposal", "visual"))
                item: dict[str, Any] = {"role": "assistant", "text": s}
                if self.cur_seg > 0:
                    item["seg"] = self.cur_seg
                if after_tool:
                    item["after_tool"] = True
                self.turns.append(item)
            self.follow = True
            self._save_held()
        elif what == "cut":
            self.tool_status = ""
            if self.turns and self.turns[-1]["role"] == "assistant" and not str(self.turns[-1].get("text", "")).endswith("…"):
                self.turns[-1]["text"] += "…"
                self._save_held()
            return
        elif what == "tool":
            self._handle_call_tool(v)
            return
        elif what == "unheard":
            if self.pieces_out > 0:
                self.pieces_out -= 1
            self.live_partial = ""
            if not self.draft_open and self.pieces_out <= 0:
                self.send_pending = False
                self._clear_placeholder()
                self.turns.append({"role": "user", "text": "(no words heard)", "placeholder": True})
                self.follow = True
        elif what == "err":
            self.note = str(v)
            self.send_pending = False
        elif what == "ending":
            self.call_state = "ending"
            self.dock.timer_pause()
            self.dock.sync_capturing(False)
            return
        elif what == "ended":
            dirty = False
            if self.live_partial and self.note:
                clean_p = " ".join(p for p in kit.split_live_partial(self.live_partial) if p)
                if clean_p:
                    if self.draft_open and self.turns and self.turns[-1]["role"] == "user" and not self.turns[-1].get("pending"):
                        self.turns[-1]["text"] += " " + clean_p
                        self.turns[-1]["draft"] = True
                    else:
                        self.turns.append({"role": "user", "text": clean_p, "draft": True})
                    dirty = True
            for t in self.turns:
                if t.pop("draft", None):
                    if t.get("role") == "user" and str(t.get("text") or "").strip():
                        t["unsent"] = True
                        dirty = True
            if dirty:
                self._save_held()
            self.call_state = "off"
            self.a._call_clips.clear()
            self.dock.holding = False
            self.dock.timer_reset()
            self.dock.sync_capturing(False)
            self.pieces_out = 0
            self.draft_open = False
            self.send_pending = False
            self.live_partial = ""
            self.saved_cnt = 0
            self.saved_secs = 0
            self.tool_status = ""
            if self.note and ("headset" in self.note.lower() or "mic" in self.note.lower()):
                self.mode = "text"
                self._last_mic_ready = self._has_headset()
                self._ensure_conv()
                if self._seed_echo:
                    msg, self._seed_echo = self._seed_echo, ""
                    self._send_text(msg, already_shown=True)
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
        def answer(res: Any, _error: bool = False) -> None:
            res = res if isinstance(res, str) else json.dumps(res, ensure_ascii=False)
            if len(res) > 7000:
                res = res[:6900] + "\n[Truncated]"
            self.a.call_result(tid, res)
            self.tool_status = ""
            self.a.redraw(RD_FAST)
        res = self.dispatcher.run(name, args)
        if isinstance(res, agentkit.Later): res.start(answer)   # (the web: its answer comes later; the call's tool waits 30 s)
        else: answer(res)

    # ---- Text fallback mode (Studio-only agentkit.run_turn, used ONLY when no mic is connected) ----
    def _ensure_conv(self) -> None:
        """A typed turn's conversation, made from the one kept history (llm_hist: what a call told and heard too), so
        typing after talking goes on with the same conversation. What the turn adds goes back by _conv_sync()."""
        p = os.path.join(self.a.data, "text-conv.jsonl")
        try: os.unlink(p)   # (agentkit's own record of this turn: a scratch file, the history is held.json's)
        except OSError: pass
        if not self.llm_hist:   # (a session from before it was kept: its bubbles' words)
            self.llm_hist = [{"role": t["role"], "content": t["text"]} for t in self.turns
                             if t.get("role") in ("user", "assistant") and t.get("text") and not t.get("pending") and not t.get("unsent")]
        self.conv = agentkit.Conversation(p)
        self.conv.messages = to_neutral(self.llm_hist)
        self._conv_base = len(self.conv.messages)

    def _conv_sync(self) -> None:
        """What the typed turn added to its conversation, into the kept history."""
        if self.conv is None: return
        self.llm_hist.extend(from_neutral(self.conv.messages[self._conv_base:]))
        self._conv_base = len(self.conv.messages)

    def _send_text(self, text: str, already_shown: bool = False) -> None:
        msg = (text or "").strip()
        if not msg or self.active_turn:
            return
        if self.editing is not None:   # (an edited question: the chat from there kept as a version, then asked anew)
            self._fork_at(self.editing)
            self.editing = None
        if not self._is_online():
            self.note = ""
            if not self.started_at:
                self.started_at = time.time()
            if not already_shown:
                self.turns.append({"role": "user", "text": msg, "unsent": True})
            elif self.turns and self.turns[-1].get("role") == "user":
                self.turns[-1]["unsent"] = True
            self.ed_id = f"asst-{int(time.time() * 1000)}"
            self.ed_text = ""
            self.draft_text = ""
            self.follow = True
            self._save_held()
            self.a.redraw(RD_FAST)
            return
        self._ensure_conv()
        assert self.conv is not None
        self.note = ""
        if not self.started_at:
            self.started_at = time.time()
        if not already_shown:
            self.turns.append({"role": "user", "text": msg})
        elif self.conv.messages and self.conv.messages[-1].get("role") == "user" and self.conv.messages[-1].get("content") == msg:
            self.conv.messages.pop()
        tapped = ""
        if self._recent_prop_results:   # (cards tapped since the last answer: the model is told with the next message)
            tapped = "(Since your last answer, on the cards you showed: " + " ".join(self._recent_prop_results) + ")\n\n"
            self._recent_prop_results = []
        sent, effort = self.prepare_message(msg)
        base = len(self.conv.messages)
        self.conv.user(msg, sent=tapped + sent if (tapped or sent != msg) else None)   # (it adds the local time to what is sent, and keeps MSG as what is shown)
        self.ed_id = f"asst-{int(time.time() * 1000)}"
        self.ed_text = ""
        self.draft_text = ""
        self.live_reply = ""
        self.follow = True
        self._save_held()

        tools_map = self.dispatcher.tools(voice=False)
        conv, token, app = self.conv, self.started_at, self.a

        def landed(final: str) -> None:   # (the answer into its session, wherever that is now)
            app.running.pop(token, None)
            app.land(token, [{"role": "assistant", "text": final}] if final else [], from_neutral(conv.messages[base:]))
            app.mark_live()
            scr = app.screen_for(token)
            if scr is not None and final and scr.read_aloud(): scr._say(final)

        def on_turn(what: str, val: Any) -> None:
            scr = app.screen_for(token)
            if what == "text":
                if scr is not None:
                    scr.live_reply += str(val or "")
                    scr.follow = True
                    app.redraw(RD_FAST)
            elif what == "tool":
                if scr is not None:
                    scr.tool_status = str(val.get("name", "")).replace("_", " ") if isinstance(val, dict) else "working"
                    app.redraw(RD_FAST)
            elif what == "usage":
                if scr is not None and isinstance(val, dict) and val.get("in"):
                    scr.ctx_used, scr.ctx_max = int(val.get("in") or 0), int(val.get("context") or 0)
            elif what in ("done", "err", "stopped"):
                final = (scr.live_reply.strip() if scr is not None else "")
                if what == "done" and not final and conv.messages:
                    final = agentkit.text_of(conv.messages[-1]).strip()
                if what == "stopped" and final: final += " [stopped]"
                if scr is not None:
                    scr.active_turn = None
                    scr.tool_status = ""
                    scr.live_reply = ""
                    scr.follow = True
                    if what == "err": scr.note = str(val)
                landed(final if what != "err" else "")
                app.redraw(RD_FAST)

        self.active_turn = agentkit.run_turn(
            self.a,
            self.conv,
            model=self.turn_model(),
            system=self.build_system(voice=False),
            tools=tools_map,
            on=on_turn,
            effort=effort or self.turn_effort(),
        )
        app.running[token] = self.active_turn
        app.mark_live()
        self.a.redraw(RD_FAST)

    # ---- a question edited or deleted; its versions ----
    def _hist_at(self, idx: int) -> int:
        """Where turn IDX (a question) starts in the kept history: its user message (the questions that reached the
        model are counted; a clip or a message waiting to be sent never did)."""
        k = sum(1 for t in self.turns[:idx] if t.get("role") == "user" and not t.get("pending") and not t.get("unsent"))
        seen = 0
        for h, m in enumerate(self.llm_hist):
            if m.get("role") == "user":
                if seen == k: return h
                seen += 1
        return len(self.llm_hist)

    def _next_q(self, idx: int) -> int:
        for k in range(idx + 1, len(self.turns)):
            if self.turns[k].get("role") == "user": return k
        return len(self.turns)

    def _fork_at(self, idx: int) -> None:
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

    def _show_version(self, idx: int, step: int) -> None:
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

    def _edit_question(self, idx: int) -> None:
        if self.mode != "text" or self.active_turn: self.a.toast("Edit a question when typing, with no answer coming"); return
        self.editing = idx
        self.ed_id = f"asst-{int(time.time() * 1000)}"
        self.ed_text = str(self.turns[idx].get("text") or "")
        self.kb_up = True
        self.a.redraw(RD_FAST)

    def _delete_question(self, idx: int) -> None:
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

    # ---- read aloud ----
    def read_aloud(self) -> bool:
        return os.path.exists(os.path.join(self.a.data, "read-aloud")) and self.mode == "text"

    def _say(self, text: str) -> None:
        self.a.speak(text, chosen=True)

    # ---- Drawing ----
    def _draw_voice_btn(self, d: Draw) -> None:
        """Native speaking-head + ▾ voice/speed selector right next to the title (matches Agent & Academy)."""
        self.vx = 76.0 + self.a.text_w(SEMI, 15.0, self.title) + 12.0
        x = self.vx
        y = (HEADER_H - kit.TTS_S) / 2.0 - 1.0
        w_tot = kit.TTS_S + kit.TTS_CARET
        on = self.mode == "voice" or self.read_aloud()   # (typed: the head is read aloud's switch, black when on)
        fg = WHITE if on else BLACK
        d.round_rect(x, y, w_tot, kit.TTS_S, 16, BLACK if on else WHITE)
        if not on: d.round_frame(x, y, w_tot, kit.TTS_S, 16, 2.5, BLACK)
        d.line(x + kit.TTS_S, y + 14, x + kit.TTS_S, y + kit.TTS_S - 14, 1.5, GRAY)
        cx = x + kit.TTS_S + kit.TTS_CARET / 2.0 - 2.0
        cy = y + kit.TTS_S / 2.0 + 3.0
        d.polygon([cx - 9, cy - 5, cx + 9, cy - 5, cx, cy + 6], fg)
        d.glyph("speaking_head", x + kit.TTS_S / 2.0, y + kit.TTS_S / 2.0, kit.TTS_S * 0.66, fg)
        if self.mode == "voice": d.hot(HOT_VOICE, x, y, w_tot, kit.TTS_S, 16)
        else:
            d.hot(HOT_TTS, x, y, kit.TTS_S, kit.TTS_S, 16)
            d.hot(HOT_VOICE, x + kit.TTS_S, y, kit.TTS_CARET, kit.TTS_S, 16)

    def draw(self, d: Draw) -> None:
        d.fill_rect(0, 0, DW, DH, WHITE)
        d.header_n(self.title, [("+", HOT_NEW)] + ([("…", HOT_KEPT)] if self.kept_list else []) + self.header_extra())
        self._draw_voice_btn(d)

        w = DW - 2 * MARGIN
        y = HEADER_H + 10.0
        on_net = self._is_online()
        if not on_net:
            d.fill_rect(0, HEADER_H, DW, 40.0, PALE)
            d.hline(0, DW, HEADER_H + 40.0, 1.0, LIGHT)
            banner = "No Wi-Fi · Audio saves until connected" if self.mode == "voice" else "No Wi-Fi · Messages queue until connected"
            d.text_box(SEMI, 8.5, MARGIN, HEADER_H, w, 40.0, CENTRE, DARK, banner)
            y = HEADER_H + 40.0 + 10.0
        about = self.banner()
        if about:   # what the session is about, and the way to it
            by, word = y - 10.0, about[1]
            bw = (self.a.text_w(SEMI, 8.5, word) + 36.0) if word else 0.0
            d.text_box(SEMI, 9.0, MARGIN, by, w - bw - (14.0 if word else 0.0), 52.0, LEFT, BLACK, about[0])
            if word:
                d.round_frame(DW - MARGIN - bw, by + 6.0, bw, 40.0, 14, 1.5, BLACK)
                d.text_box(SEMI, 8.5, DW - MARGIN - bw, by + 6.0, bw, 40.0, CENTRE, BLACK, word)
                d.hot_shape(HOT_BANNER, DW - MARGIN - bw - 8, by, bw + 16, 52.0, DW - MARGIN - bw, by + 6.0, bw, 40.0, 14)
            d.hline(0, DW, by + 52.0, 1.0, LIGHT)
            y = by + 52.0 + 10.0

        if self.note:
            d.text_wrap(SANS, 8.5, MARGIN, y, w, 2, 0, LEFT, BLACK, self.note)
            y += 38.0

        # Footer geometry (unified kit.VoiceDock in voice mode: zero layout jump across all 3 states)
        if self.mode == "voice":
            footer_top = kit.DOCK_TOP
        else:
            box_h = 84.0
            bot_y = (KB_TOP - 8.0) if self.kb_up else (DH - 20.0)
            ed_y = bot_y - box_h
            footer_top = ed_y - 10.0

        # Legacy saved-audio banner ONLY when online (e.g. Studio temporarily unreachable) and no inline audio bubble is shown
        if self.saved_cnt > 0 and on_net and not self._has_pending_audio() and footer_top - y > 160:
            sh = 74.0
            scy = footer_top - sh - 6.0
            self._draw_saved_audio_card(d, MARGIN, scy, w, sh)
            footer_top = scy - 6.0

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
        if self.detail_modal:
            self._draw_detail_modal(d, self.detail_modal)

    def _draw_tool_icon(self, d: Draw, icon: str, cx: float, cy: float) -> None:
        """Crisp 14x14 vector mini-icon for inline tool-activity pills."""
        if icon == "search":
            d.ring(cx - 1.5, cy - 1.5, 4.5, 1.6, DARK)
            d.line(cx + 1.8, cy + 1.8, cx + 6.0, cy + 6.0, 1.8, DARK)
        elif icon == "cal":
            d.round_frame(cx - 6.0, cy - 5.5, 12.0, 11.5, 2.0, 1.5, DARK)
            d.fill_rect(cx - 6.0, cy - 5.5, 12.0, 3.5, DARK)
            d.disc(cx - 2.2, cy + 2.0, 1.3, DARK)
            d.disc(cx + 2.2, cy + 2.0, 1.3, DARK)
        elif icon == "ticket":
            d.round_frame(cx - 6.5, cy - 4.5, 13.0, 9.0, 2.0, 1.5, DARK)
            d.hline(cx - 3.0, cx + 3.5, cy - 1.2, 1.3, DARK)
            d.hline(cx - 3.0, cx + 1.5, cy + 1.8, 1.3, DARK)
        else:   # doc / note
            d.round_frame(cx - 5.0, cy - 6.0, 10.0, 12.0, 1.8, 1.5, DARK)
            d.hline(cx - 2.5, cx + 2.5, cy - 1.8, 1.3, DARK)
            d.hline(cx - 2.5, cx + 2.5, cy + 1.8, 1.3, DARK)

    def _proposal_card_h(self, w: float, prop: dict[str, Any]) -> float:
        title = str(prop.get("title") or "")
        when = str(prop.get("when") or "")
        details = str(prop.get("details") or "").strip()
        iw = w - 36.0
        n_title = min(2, max(1, self.a.text_lines(SEMI, 10.5, iw, title)))
        h = 12.0 + 26.0 + n_title * self.a.line_h(SEMI, 10.5)
        if when:
            h += 26.0
        if details:
            n_det = min(4, max(1, self.a.text_lines(SANS, 8.5, iw, details)))
            h += 6.0 + n_det * self.a.line_h(SANS, 8.5)
        return h + 14.0 + 48.0 + 14.0

    def _draw_inline_proposal(
        self, d: Draw, x: float, y: float, w: float, card_h: float,
        prop: dict[str, Any], yes_hot: int, no_hot: int,
        clip_top: float, clip_bot: float,
    ) -> None:
        d.round_rect(x + 3, y + 4, w, card_h, 14, LIGHT)
        d.round_rect(x, y, w, card_h, 14, PALE if prop.get("card_kind") == "todo" else WHITE)
        d.round_frame(x, y, w, card_h, 14, 2.2, BLACK)
        iw = w - 36.0
        cy = y + 12.0
        d.text_box(SEMI, 8.5, x + 18, cy, iw, 24, LEFT, DARK, str(prop.get("head") or "Approve change?"))
        cy += 26.0
        title = str(prop.get("title") or "")
        n_title = min(2, max(1, self.a.text_lines(SEMI, 10.5, iw, title)))
        d.text_wrap(SEMI, 10.5, x + 18, cy, iw, 2, 0, LEFT, BLACK, title)
        cy += n_title * self.a.line_h(SEMI, 10.5)
        when = str(prop.get("when") or "")
        if when:
            d.text_box(SEMI, 8.5, x + 18, cy, iw, 24, LEFT, DARK, when)
            cy += 26.0
        details = str(prop.get("details") or "").strip()
        if details:
            cy += 6.0
            d.text_wrap(SANS, 8.5, x + 18, cy, iw, 4, 0, LEFT, DARK, details)
        bw = (w - 50.0) / 2.0
        by = y + card_h - 62.0
        no_lbl = str(prop.get("no") or "Dismiss")
        yes_lbl = str(prop.get("yes") or "Approve")
        if yes_hot and by >= clip_top - 4.0 and by + 48.0 <= clip_bot + 4.0:
            d.small_button(no_hot, x + 18.0, by, bw, 48.0, no_lbl, 0)
            d.small_button(yes_hot, x + 32.0 + bw, by, bw, 48.0, yes_lbl, 1)
        else:
            d.round_rect(x + 18.0, by, bw, 48.0, 12, WHITE)
            d.round_frame(x + 18.0, by, bw, 48.0, 12, 2.0, BLACK)
            d.text_box(SEMI, 9.0, x + 18.0, by, bw, 48.0, CENTRE, BLACK, no_lbl)
            d.round_rect(x + 32.0 + bw, by, bw, 48.0, 12, BLACK)
            d.text_box(SEMI, 9.0, x + 32.0 + bw, by, bw, 48.0, CENTRE, WHITE, yes_lbl)

    def _draw_detail_modal(self, d: Draw, m: dict[str, Any]) -> None:
        """Popup detail card for tapping a ticket, to-do, calendar event, or note pill."""
        d.hot_plain(HOT_MODAL_BG, 0, 0, DW, DH)
        cw = DW - 2 * MARGIN - 24.0
        cx = (DW - cw) / 2.0
        iw = cw - 44.0
        title = str(m.get("title") or "")
        sub = str(m.get("sub") or "")
        body = str(m.get("body") or "").strip()
        n_t = min(3, max(1, self.a.text_lines(SEMI, 11.5, iw, title))) if title else 0
        lh_t = self.a.line_h(SEMI, 11.5)
        n_b = min(11, max(1, self.a.text_lines(SANS, 9.0, iw, body))) if body else 0
        lh_b = self.a.line_h(SANS, 9.0)
        ch = 24.0 + 28.0 + n_t * lh_t + (28.0 if sub else 0.0) + (14.0 + n_b * lh_b if body else 0.0) + 24.0 + 54.0 + 22.0
        ch = min(DH - 160.0, max(230.0, ch))
        cy = (DH - ch) / 2.0
        d.round_rect(cx + 6, cy + 8, cw, ch, 18, DARK)
        d.round_rect(cx, cy, cw, ch, 18, WHITE)
        d.round_frame(cx, cy, cw, ch, 18, 2.5, BLACK)
        ty = cy + 20.0
        d.text_box(SEMI, 8.5, cx + 22, ty, iw, 26, LEFT, DARK, str(m.get("head") or "Details"))
        ty += 28.0
        if title:
            d.text_wrap(SEMI, 11.5, cx + 22, ty, iw, 3, 0, LEFT, BLACK, title)
            ty += n_t * lh_t + 4.0
        if sub:
            d.text_box(SANS, 8.5, cx + 22, ty, iw, 24, LEFT, GRAY, sub)
            ty += 28.0
        if body:
            d.hline(cx + 22, cx + cw - 22, ty + 2, 1.0, LIGHT)
            ty += 12.0
            max_lines = max(2, int((cy + ch - 82.0 - ty) / max(12.0, lh_b)))
            d.text_wrap(SANS, 9.0, cx + 22, ty, iw, min(11, max_lines), 0, LEFT, BLACK, body)
        by = cy + ch - 74.0
        undo_lbl = str(m.get("undo_label") or "")
        if undo_lbl:
            bw = (cw - 58.0) / 2.0
            d.small_button(HOT_MODAL_CLOSE, cx + 22.0, by, bw, 52.0, "Close", 0)
            d.small_button(HOT_MODAL_UNDO, cx + 36.0 + bw, by, bw, 52.0, undo_lbl, 1)
        else:
            d.small_button(HOT_MODAL_CLOSE, cx + 22.0, by, cw - 44.0, 52.0, "Close", 1)

    def _draw_saved_audio_card(self, d: Draw, x: float, y: float, w: float, h: float) -> None:
        on_net = self.a.wifi()[1] or self.a.piggyback()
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
        self.q_hot_map = {}
        self.ver_hot_map = {}
        self.vis_hot_map = {}
        self.audio_play_map = {}
        self.audio_body_map = {}
        self.saved_hot_map = {}
        self.prop_yes_map = {}
        self.prop_no_map = {}
        if view_h < 30:
            return
        rows = [(idx, dict(r)) for idx, r in enumerate(self.turns)]
        if self.live_partial:
            p_lk, p_tl = kit.split_live_partial(self.live_partial)
            tail_disp = f"{p_tl}…" if p_tl else ""
            if self.draft_open and rows and rows[-1][1].get("role") == "user" and not rows[-1][1].get("pending"):
                if p_lk:
                    rows[-1][1]["text"] = f"{rows[-1][1]['text']} {p_lk}".strip()
                if tail_disp:
                    rows[-1][1]["tail"] = tail_disp
            else:
                rows.append((-1, {"role": "user", "text": p_lk, "tail": tail_disp}))
        if self.live_reply:
            rows.append((-1, {"role": "assistant", "text": self.live_reply}))
        elif self.active_turn or self.call_state == "thinking" or self.send_pending:
            rows.append((-1, {"role": "note", "text": f"{self.tool_status}…" if self.tool_status else "Thinking…"}))
        elif self.mode == "text" and self._unsent_texts():
            rows.append((-1, {"role": "unsent_action", "text": ""}))

        on_net = self._is_online()
        if not rows:
            if self.mode == "voice":
                prompt = (
                    self.hint_voice
                    if on_net
                    else "Speak naturally — your voice saves here until Wi-Fi returns."
                )
            else:
                prompt = (
                    self.hint_typed
                    if on_net
                    else "No headset connected — type anything to queue it until Wi-Fi returns."
                )
            py = d.text_wrap(SANS, 9.5, x + 20, y + 24, w - 40, 4, 0, CENTRE, DARK, prompt) + 24
            self.starter_map = {}
            cx = x
            for k, (lbl, ask) in enumerate(self.starters()[:12]):   # (chips: a tap puts its question in the box, or says it in a call)
                cw = self.a.text_w(SEMI, 9.0, lbl) + 40
                if cx + cw > x + w: cx, py = x, py + 66
                if py + 56 > y + view_h: break
                d.round_frame(cx, py, cw, 54, 27, 2, BLACK)
                d.text_box(SEMI, 9.0, cx, py, cw, 54, CENTRE, BLACK, lbl)
                d.hot(HOT_START0 + k, cx, py, cw, 54, 27)
                self.starter_map[HOT_START0 + k] = ask
                cx += cw + 12
            self.scroll_max = 0.0
            return

        heights: list[float] = []
        for _, r in rows:
            role, txt = r.get("role", "assistant"), str(r.get("text", ""))
            if role == "user" and r.get("pending") and r.get("audio"):
                h = 84.0 + TAIL_H + 16.0
            elif role == "user":
                tw = w * 0.92 - 2 * BUB_PX
                btail = str(r.get("tail", ""))
                if btail and txt:
                    n_ln = max(1, len(kit.live_text_lines(self.a, SANS, LINE_PT, tw, txt, btail)))
                elif btail:
                    n_ln = self.a.text_lines(SANS, LINE_PT, tw, btail)
                else:
                    n_ln = self.a.text_lines(SANS, LINE_PT, tw, txt)
                h = n_ln * self.a.line_h(SANS, LINE_PT) + 2 * BUB_PY + TAIL_H + 16
            elif role == "unsent_action":
                h = 58.0
            elif role == "tool":
                h = 38.0
            elif role == "saved":
                h = 46.0
            elif role == "proposal":
                pst = r.get("state", "pending")
                if pst == "pending":
                    h = self._proposal_card_h(w, r.get("prop") or {}) + 16.0
                elif pst == "approved":
                    h = 46.0
                else:
                    h = 34.0
            elif role == "visual":
                h = 56.0
            elif role == "note":
                h = self.a.text_lines(SANS, 8.5, w, txt) * self.a.line_h(SANS, 8.5) + 14
            else:
                indent = 18.0 if r.get("after_tool") else 0.0
                top_pad = 6.0 if r.get("after_tool") else 0.0
                h = self.a.rich_h(w - indent, self.link_text(txt), pt=LINE_PT) + 18.0 + top_pad
            heights.append(h)

        total = sum(heights) + 8
        self.scroll_max = max(0.0, total - view_h)
        if self.follow:
            self.scroll_off = self.scroll_max
        else:
            self.scroll_off = max(0.0, min(self.scroll_off, self.scroll_max))

        ly = y + 4 - self.scroll_off
        vis_hot_n = 0
        aud_hot_n = 0
        saved_hot_n = 0
        prop_hot_n = 0
        self.link_map = {}
        with d.clip(0, y, DW, view_h):
            for (tidx, r), h in zip(rows, heights):
                if ly + h > y - 4 and ly < y + view_h:
                    role, txt = r.get("role", "assistant"), str(r.get("text", ""))
                    if role == "user" and r.get("pending") and r.get("audio"):
                        fname = os.path.basename(str(r.get("audio") or ""))
                        secs = max(1, int(r.get("secs") or 1))
                        bh = 84.0
                        bw = min(w * 0.92, 468.0)
                        bx = x + w - bw
                        d.bubble(bx, ly, bw, bh, 20)
                        pcx, pcy, pr = bx + 42.0, ly + bh / 2.0, 23.0
                        is_play = self.playing_audio == fname
                        d.disc(pcx, pcy, pr, BLACK if is_play else WHITE)
                        d.ring(pcx, pcy, pr, 2.5, BLACK)
                        if is_play:
                            d.fill_rect(pcx - 7.5, pcy - 9.0, 5.0, 18.0, WHITE)
                            d.fill_rect(pcx + 2.5, pcy - 9.0, 5.0, 18.0, WHITE)
                        else:
                            d.polygon([pcx - 5.5, pcy - 9.5, pcx + 10.5, pcy, pcx - 5.5, pcy + 9.5], BLACK)
                        gx, gmid = bx + 80.0, ly + 29.0
                        for bi, bar_h in enumerate((10.0, 19.0, 27.0, 15.0, 24.0, 17.0, 11.0)):
                            d.round_rect(gx + bi * 8.0, gmid - bar_h / 2.0, 4.5, bar_h, 2.2, BLACK)
                        d.text_box(SEMI, 10.0, gx + 68.0, ly + 12.0, bw - 166.0, 34.0, LEFT, BLACK, _fmt_dur(secs))
                        sub = (
                            "Playing…" if is_play
                            else "Transcribing…" if fname in self.a._transcribing
                            else "Audio saved · tap to transcribe" if on_net
                            else "Audio saved · syncs on Wi-Fi"
                        )
                        d.text_box(SANS, 8.0, bx + 80.0, ly + 47.0, bw - 98.0, 28.0, LEFT, DARK, sub)
                        if aud_hot_n < 60 and ly >= y - 10 and ly + bh <= y + view_h + 10:
                            pid = HOT_AUDIO_PLAY0 + aud_hot_n
                            bid = HOT_AUDIO_BODY0 + aud_hot_n
                            self.audio_play_map[pid] = fname
                            self.audio_body_map[bid] = fname
                            d.hot_shape(pid, bx + 10.0, ly + 10.0, 64.0, bh - 20.0, pcx - pr, pcy - pr, pr * 2, pr * 2, pr)
                            d.hot_shape(bid, bx + 76.0, ly + 6.0, bw - 82.0, bh - 12.0, bx, ly, bw, bh, 20)
                            aud_hot_n += 1
                    elif role == "user":
                        tw = w * 0.92 - 2 * BUB_PX
                        btail = str(r.get("tail", ""))
                        full_u = " ".join(p for p in (txt, btail) if p)
                        one = self.a.text_w(SANS, LINE_PT, full_u)
                        bw = max(68.0, min(one, tw) + 2 * BUB_PX)
                        bx = x + w - bw
                        d.bubble(bx, ly, bw, h - 16 - TAIL_H, 20)
                        lh_u = self.a.line_h(SANS, LINE_PT)
                        if r.get("placeholder"):
                            d.text_wrap(SANS, LINE_PT, bx + BUB_PX, ly + BUB_PY, bw - 2 * BUB_PX + 2, 0, 0, LEFT, GRAY, txt)
                        else:
                            kit.draw_live_text(d, self.a, SANS, LINE_PT, bx + BUB_PX, ly + BUB_PY, bw - 2 * BUB_PX, lh_u, txt, btail)
                        bh_u = h - 16 - TAIL_H
                        if tidx >= 0 and not r.get("placeholder") and not r.get("pending") and len(self.q_hot_map) < 60 and ly >= y - 4 and ly + bh_u <= y + view_h + 4:
                            qid = HOT_Q0 + len(self.q_hot_map)   # (held: Edit or Delete)
                            self.q_hot_map[qid] = tidx
                            d.hot(qid, bx, ly, bw, bh_u, 20)
                        vs = self.versions.get(str(tidx)) if tidx >= 0 else None
                        if vs and len(vs.get("list") or []) > 1 and bx - x > 150 and len(self.ver_hot_map) < 58:   # ‹ 1/2 ›: its versions
                            vy, lbl = ly + bh_u / 2.0 - 22, "%d/%d" % (vs["cur"] + 1, len(vs["list"]))
                            vx0 = bx - 150
                            d.text_box(SEMI, 9.0, vx0, vy, 140, 44, CENTRE, DARK, lbl)
                            for k, (sx, step, ch) in enumerate(((vx0, -1, "‹"), (vx0 + 100, 1, "›"))):
                                vid = HOT_VER0 + len(self.ver_hot_map)
                                self.ver_hot_map[vid] = (tidx, step)
                                d.text_box(BOLD, 13.0, sx, vy - 2, 40, 44, CENTRE, BLACK if 0 <= vs["cur"] + step < len(vs["list"]) else LIGHT, ch)
                                d.hot(vid, sx - 6, vy - 8, 52, 60, 12)
                    elif role == "unsent_action":
                        sh = 46.0
                        if on_net:
                            sw = 188.0
                            sx = x + w - sw
                            d.small_button(HOT_UNSENT_SEND, sx, ly + 2, sw, sh, "Send now ›", 1)
                        else:
                            d.text_box(SANS, 8.5, x, ly + 2, w, sh, RIGHT, GRAY, "Queued · waiting for Wi-Fi")
                    elif role == "tool":
                        ph = 30.0
                        pw = min(w, self.a.text_w(SANS, 8.0, txt) + 46.0)
                        d.round_rect(x, ly + 2, pw, ph, 15, WHITE)
                        d.round_frame(x, ly + 2, pw, ph, 15, 1.2, LIGHT)
                        self._draw_tool_icon(d, str(r.get("icon") or "doc"), x + 18.0, ly + 2 + ph / 2.0)
                        d.text_box(SANS, 8.0, x + 32.0, ly + 2, pw - 44.0, ph, LEFT, DARK, txt)
                    elif role == "saved" or (role == "proposal" and r.get("state") == "approved"):
                        meta = r.get("meta") or {}
                        reverted = bool(meta.get("reverted"))
                        if role == "proposal":
                            pr = r.get("prop") or {}
                            _pk = PROP_DONE.get(str((pr.get("inbox") or {}).get("kind") or pr.get("kind") or ""), "Approved")
                            _pt = str(pr.get("title") or "").strip()
                            base_txt = f"{_pk} · {_pt}" if _pt else str(pr.get("done") or _pk)
                            if not meta:
                                meta = {"kind": "proposal", "proposal": pr}
                        else:
                            base_txt = txt
                        tappable = bool(meta) and tidx >= 0
                        prefix = "↩  Reverted · " if reverted else "✓  "
                        suffix = "  ›" if tappable else ""
                        # Trim long pill labels cleanly so the trailing › chevron is never clipped off
                        max_tw = w - 30.0
                        lbl = f"{prefix}{base_txt}{suffix}"
                        if tappable and self.a.text_w(SEMI, 8.0, lbl) > max_tw:
                            trimmed = base_txt
                            while len(trimmed) > 8 and self.a.text_w(SEMI, 8.0, f"{prefix}{trimmed}…{suffix}") > max_tw:
                                trimmed = trimmed[:-2].rstrip()
                            lbl = f"{prefix}{trimmed}…{suffix}"
                        ph = 36.0
                        pw = min(w, self.a.text_w(SEMI, 8.0, lbl) + 30.0)
                        d.round_rect(x, ly + 2, pw, ph, 16, WHITE if reverted else PALE)
                        d.round_frame(x, ly + 2, pw, ph, 16, 1.5 if tappable else 1.0, DARK if (tappable and not reverted) else LIGHT)
                        d.text_box(SEMI, 8.0, x + 15, ly + 2, pw - 30, ph, LEFT, GRAY if reverted else BLACK if tappable else DARK, lbl)
                        if tappable and saved_hot_n < 60 and ly + 2 >= y - 4 and ly + 2 + ph <= y + view_h + 4:
                            hid = HOT_SAVED0 + saved_hot_n
                            self.saved_hot_map[hid] = tidx
                            d.hot(hid, x, ly + 2, pw, ph, 16)
                            saved_hot_n += 1
                    elif role == "proposal":
                        pst = r.get("state", "pending")
                        pr = r.get("prop") or {}
                        if pst == "pending":
                            ch = h - 16.0
                            pid = str(r.get("prop_id") or "")
                            if prop_hot_n < 60 and pid:
                                yh = HOT_PROP_YES0 + prop_hot_n
                                nh = HOT_PROP_NO0 + prop_hot_n
                                self.prop_yes_map[yh] = pid
                                self.prop_no_map[nh] = pid
                                prop_hot_n += 1
                            else:   # (no way to say which card a tap is for: its buttons drawn, not live)
                                yh = nh = 0
                            self._draw_inline_proposal(d, x, ly + 4.0, w, ch, pr, yh, nh, y, y + view_h)
                        else:
                            d.text_box(SANS, 8.0, x + 6, ly + 2, w - 12, 26, LEFT, GRAY, f"Dismissed · {pr.get('title', 'proposal')}")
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
                        shown = self.link_text(txt)
                        rx, ry, rw = (x + 18.0, ly + 6.0, w - 18.0) if r.get("after_tool") else (x, ly, w)
                        if r.get("after_tool"):
                            lh_a = self.a.line_h(SANS, LINE_PT)
                            d.disc(x + 6.0, ly + 6.0 + lh_a * 0.48, 3.5, DARK)
                        d.rich(rx, ry, rw, shown, pt=LINE_PT)
                        if shown is not txt and tidx >= 0:   # (its links: a tap on one is on_link(address))
                            for lx, lyy, lw, lh, addr in self.a.rich_links(rw, shown, LINE_PT):
                                if len(self.link_map) < 60 and ry + lyy >= y and ry + lyy + lh <= y + view_h:
                                    hid = HOT_LINK0 + len(self.link_map)
                                    self.link_map[hid] = addr
                                    d.hot(hid, rx + lx - 4, ry + lyy - 4, lw + 8, lh + 8, 6)
                ly += h

        if self.scroll_max > 4 and view_h > 40:
            sh = max(28.0, view_h * view_h / total)
            sby = y + (view_h - sh) * (self.scroll_off / self.scroll_max)
            d.round_rect(DW - 12, y, 4, view_h, 2, LIGHT)
            d.round_rect(DW - 12, sby, 4, sh, 2, GRAY)

    def _draw_footer(self, d: Draw, w: float) -> None:
        on_net = self._is_online()
        if self.mode == "voice":
            in_call = self.call_state != "off"
            if in_call:
                dock_en = self.call_state not in ("starting", "ending")
                status = (
                    "Connecting…" if self.call_state == "starting"
                    else "Recording" if (self.dock.holding or (self.dock.continuous and self.call_state == "hearing"))
                    else "Thinking…" if (self.call_state == "thinking" or self.send_pending)
                    else "Writing out…" if self.pieces_out > 0
                    else "Speaking" if self.call_state == "speaking"
                    else "Ending…" if self.call_state == "ending"
                    else "Recording" if self.dock.continuous
                    else "Paused"
                )
                offline_cont = (not on_net) and self.dock.continuous
                self.dock.draw(
                    d,
                    enabled=dock_en,
                    status=status,
                    action_label="Done" if offline_cont else "Send",
                    action_enabled=dock_en if offline_cont else self._can_send_voice(),
                    action_primary=not offline_cont,
                    done_label="",
                    ptt_sub="" if (self.draft_open or self.live_partial) else "Hold anywhere",
                    glyph_tappable=(self.call_state in ("speaking", "thinking")),
                )
            else:
                self.dock.sync_capturing(False)
                d.button(HOT_CALL_RETRY, MARGIN, kit.DOCK_R2_Y, w, kit.DOCK_R2_H, "Start voice call", 1)
        else:
            self.dock.sync_capturing(False)
            box_h = 84.0
            bot_y = (KB_TOP - 8.0) if self.kb_up else (DH - 20.0)
            ed_y = bot_y - box_h
            talk_s = 64.0
            gap = 12.0
            btn_w = 112.0
            ed_w = w - btn_w - gap - talk_s - gap
            d.round_frame(MARGIN, ed_y, ed_w, box_h, 20, 2, BLACK)
            d.editor(
                self.ed_id, MARGIN + 14, ed_w - 28, 10.5, ed_y + 10,
                DH - 28.0, KB_TOP - 16.0, kb=self.kb_up, text=self.ed_text,
                fx=MARGIN + 8, fw=ed_w - 16, single=1,
            )
            sx = MARGIN + ed_w + gap
            if self.ctx_max > 0 and not self.kb_up:   # (the last answer's prompt against the model's window)
                k = lambda n: "%dk" % round(n / 1000) if n >= 1000 else str(n)
                d.text_box(SANS, 7.5, MARGIN, ed_y - 30, DW - 2 * MARGIN, 26, RIGHT, GRAY, "%s / %s" % (k(self.ctx_used), k(self.ctx_max)))
            if self.editing is not None:
                d.text_box(SEMI, 8.0, MARGIN + 6, ed_y - 30, 300, 26, LEFT, DARK, "Editing a question")
            if self.active_turn:
                d.small_button(HOT_TYPE_STOP, sx, ed_y + 10, btn_w, 64, "Stop", 1)
            else:
                d.small_button(HOT_TYPE_SEND, sx, ed_y + 10, btn_w, 64, "Send", 1)
            tcx = sx + btn_w + gap + talk_s / 2.0
            tcy = ed_y + box_h / 2.0
            voice_on = (not self.active_turn) and self._last_mic_ready
            vc = BLACK if voice_on else LIGHT
            d.ring(tcx, tcy, talk_s / 2.0 - 1.5, 3.0, vc)
            bs = 34.0
            for bi, bh in enumerate((0.30, 0.62, 0.92, 0.62, 0.30)):
                d.round_rect(tcx + 2.0 - bs * 0.5 + bi * bs * 0.22, tcy - bh * bs / 2.0, bs * 0.13, bh * bs, bs * 0.065, vc)
            if voice_on:
                d.hot(HOT_SWITCH_VOICE, tcx - talk_s / 2.0, tcy - talk_s / 2.0, talk_s, talk_s, talk_s / 2.0)

    # ---- Events ----
    def event(self, e: Ev) -> None:
        if e.text is not None:
            self.draft_text = e.text

        # The power button stops the microphone whatever card is open over the dock
        if e.type == "stop_capture":
            if self.mode == "voice" and self.call_state != "off":
                self.dock.event(e, enabled=self.call_state not in ("starting", "ending"))
            return

        # Tappable detail modal captures all taps while open
        if self.detail_modal:
            if e.type == "tap":
                if e.hot == HOT_MODAL_UNDO:
                    self.undo_detail()
                else:
                    self.detail_modal = None
                    self.a.redraw(RD_FAST)
            return

        # Voice/speed dropdown card captures taps while open
        if self.voice_card_open and e.type == "tap":
            if kit.voice_card_tap(self.a, e.hot, self._voice_changed):
                self.a.redraw(RD_FAST)
                return
            self.voice_card_open = False
            self.a.redraw(RD_FAST)
            return

        # Unified Voice Capture Dock (screen-wide PTT latch, Continuous pill, Send, Power stop)
        if self.mode == "voice" and not self.voice_card_open and self.call_state != "off":
            dock_en = self.call_state not in ("starting", "ending")
            if self.dock.event(e, enabled=dock_en):
                return

        if e.type == "headset_press":   # (the headset's Play in a call: Talk, then Send)
            if self.mode == "voice" and self.call_state not in ("off", "starting", "ending"):
                if self.call_state == "hearing": self._on_dock_send()
                else:
                    self._stop_audio_preview()
                    self.follow = True
                    self.a.call_talk()
                    self.a.redraw(RD_FAST)
            return

        if e.type == "kb":
            self.kb_up = bool(e.kb)   # (the event's field: every event of a screen with an editor carries it)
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

        if e.type == "hold" and e.hot in self.q_hot_map:   # a question held: Edit or Delete
            idx = self.q_hot_map[e.hot]
            self.a.backdrop()
            self.a.push(QuestionCard, self, idx, e.y)
            return

        if e.type != "tap":
            return

        if e.hot in self.ver_hot_map:
            self._show_version(*self.ver_hot_map[e.hot])
            return

        if e.hot in self.starter_map and not self.turns:
            ask = self.starter_map[e.hot]
            if self.mode == "voice" and self.call_state not in ("off", "starting", "ending"):
                self.turns.append({"role": "user", "text": ask})
                self._seed_echo = ask   # (the call's echo of it is this bubble)
                self.send_pending = True
                self._save_held()
                self.a.call_say(ask)
            else:
                self.ed_id = f"asst-{int(time.time() * 1000)}"
                self.ed_text = ask
                self.kb_up = True
            self.a.redraw(RD_FAST)
            return

        if any(e.hot == h for _l, h in self.header_extra()):
            self.on_header(e.hot)
            return

        if e.hot == HOT_TTS and self.mode == "text":
            p = os.path.join(self.a.data, "read-aloud")
            if os.path.exists(p):
                os.unlink(p)
                self.a.speak_stop()
            else:
                open(p, "w").close()
                last = next((t.get("text") for t in reversed(self.turns) if t.get("role") == "assistant" and t.get("text")), "")
                if last: self._say(str(last))
            self.a.redraw(RD_FAST)
            return

        if e.hot == HOT_BACK:
            # Default: silently hold the session and go back (no popup)
            self._stop_audio_preview()
            if self.a.calling():
                self.a.call_end()
            self._let_go()
            self._save_held()
            self.a.pop()
            return

        if e.hot == HOT_VOICE:
            self.voice_card_open = not self.voice_card_open
            self.a.redraw(RD_FAST)
            return

        if e.hot == HOT_BANNER:
            self.on_banner()
            return

        if e.hot in self.link_map:
            self.on_link(self.link_map[e.hot])
            return

        if e.hot == HOT_KEPT and self.kept_list:
            self._quiet()   # (the list is not the session: the microphone and a running turn stop here)
            if self.turns or self.visuals:
                self._save_held()
            self._paused_for_list = True
            self.a.push(KeptScreen, self)
            return

        if e.hot == HOT_NEW:
            if not self.turns and not self.visuals:
                return
            kit.Confirm.ask(
                self.a, e,
                "Start a fresh chat?",
                "This chat will be archived.",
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

        if e.hot in self.audio_play_map:
            self._toggle_audio_bubble(self.audio_play_map[e.hot])
            return

        if e.hot in self.audio_body_map:
            if self.a.wifi()[1] or self.a.piggyback():
                if self.a.calling():
                    self.a.call_retry()
                self.a.sync_pending_audio()
                self.a.redraw(RD_FAST)
            else:
                self.a.toast("Will transcribe when Wi-Fi returns")
            return

        if e.hot == HOT_UNSENT_SEND:
            self._send_unsent_turns()
            return

        if e.hot == HOT_SAVED_RETRY and self.saved_cnt > 0:
            self.a.call_retry()
            self.a.redraw(RD_FAST)
            return

        if e.hot in self.saved_hot_map:
            tidx = self.saved_hot_map[e.hot]
            modal = self.build_detail(tidx)
            if modal:
                self.detail_modal = modal
                self.a.redraw(RD_FAST)
            return

        if e.hot in self.prop_yes_map:
            self._approve_proposal(self.prop_yes_map[e.hot])
            return

        if e.hot in self.prop_no_map:
            self._dismiss_proposal(self.prop_no_map[e.hot])
            return

        if e.hot == HOT_CALL_RETRY and self.call_state == "off":
            self._start_call()
            return

        if e.hot == HOT_TYPE_SEND and self.mode == "text":
            self._send_text(self.draft_text)
            return

        if e.hot == HOT_SWITCH_VOICE and self.mode == "text" and not self.active_turn and self._has_headset():
            self.kb_up = False
            self.mode = "voice"
            self._start_call()
            return

        if e.hot == HOT_TYPE_STOP and self.active_turn:
            self.active_turn.stop()   # (Stop: the answer's "stopped" lands what came)
            return


class QuestionCard(kit.Confirm):
    """A question held: Edit (its words back in the box; sent, the chat from there is kept as a version) or Delete
    (a card asks; the question and its answer go)."""
    name = "session_question"

    def __init__(self, app: "SessionApp", scr: SessionScreen, idx: int, at_y: float) -> None:
        kit.Confirm.__init__(self, app, "This question", str(scr.turns[idx].get("text") or "")[:90], lambda: None, "Edit", at_y, None)
        self.scr, self.idx = scr, idx

    def draw(self, d: Draw) -> None:
        x, y, w, h = (DW - kit.CONFIRM_W) / 2, self.y, kit.CONFIRM_W, kit.CONFIRM_H
        d.backdrop()
        d.round_rect(x, y, w, h, 34, WHITE)
        d.round_frame(x, y, w, h, 34, 3, BLACK)
        d.text_box(BOLD, 14, x + 30, y + 26, w - 60, 60, CENTRE, BLACK, self.title)
        d.text_wrap(SANS, 10, x + 40, y + 94, w - 80, 2, 0, CENTRE, DARK, self.note)
        bw = (w - 60 - 20) / 2
        d.button(kit.HOT_CONFIRM_NO, x + 30, y + h - 34 - 88, bw, 88, "Delete", 0)
        d.button(kit.HOT_CONFIRM_YES, x + 30 + bw + 20, y + h - 34 - 88, bw, 88, "Edit", 1)

    def event(self, e: Ev) -> None:
        if e.type != "tap": return
        scr, idx = self.scr, self.idx
        if e.hot == kit.HOT_CONFIRM_YES:
            self.app.pop()
            scr._edit_question(idx)
            return
        if e.hot == kit.HOT_CONFIRM_NO:
            self.app.pop()
            kit.Confirm.ask(self.app, e, "Delete this question?", "Its answer goes with it.", lambda: scr._delete_question(idx))
            return
        self.app.pop()


HOT_KEPT_ROW0 = 100
HOT_KEPT_DEL0 = 140
HOT_KEPT_NEW = 160
HOT_KEPT_F0 = 170
KEPT_PER = 7
KEPT_ROW_H = 104.0


class KeptScreen(Screen):
    """A session app's kept sessions, newest first: a tap takes one up again in place of the one held (which is kept
    in its turn); the bin at a row's right asks, then deletes it. The one held is first ("Open now"). KEY: only the
    sessions kept under it (a book's), and New chat begins another as ITEM says (SessionScreen.new_with)."""
    name = "session_kept"

    def __init__(self, app: "SessionApp", scr: SessionScreen, key: str = "", item: "dict[str, Any] | None" = None, closes: bool = False) -> None:
        super().__init__(app)
        self.a: SessionApp = app
        self.scr = scr
        self.key, self.item, self.closes = key, item, closes or item is not None   # (CLOSES: ‹ leaves the app: the list was what was asked for)
        self.rows: list[dict[str, Any]] = []
        self.page = 0
        self.filter = 0   # 0 All | 1 Chats (about nothing) | 2 Reading (about a book, a paper, an article, a recording)

    def enter(self) -> None: self._refresh()

    def resume(self) -> None: self._refresh()

    def _refresh(self) -> None:
        rows = sessionlog.kept(self.a.data, self.key, held=True)
        self.rows = [r for r in rows if self.filter == 0 or (self.filter == 1) == (not r.get("about"))]
        self.page = max(0, min(self.page, (len(self.rows) - 1) // KEPT_PER))

    def _pages(self) -> int: return max(1, (len(self.rows) + KEPT_PER - 1) // KEPT_PER)

    def draw(self, d: Draw) -> None:
        d.fill_rect(0, 0, DW, DH, WHITE)
        if self.item is not None: d.header("Chats", "New chat", HOT_KEPT_NEW)
        else: d.header("Recent chats")
        w = DW - 2 * MARGIN
        y = HEADER_H + 14.0
        if not self.key:
            d.segmented_pill(HOT_KEPT_F0, MARGIN, y, w, 60, ["All", "Chats", "Reading"], self.filter)
            y += 76.0
        if self.item is not None and self.item.get("title"):
            d.text_box(SANS, 9.0, MARGIN, y, w, 30, LEFT, DARK, "About · " + str(self.item["title"]))
            y += 40.0
        if not self.rows:
            d.text_wrap(SANS, 10.5, MARGIN + 30, y + 90, w - 60, 0, 0, CENTRE, DARK, "No chats yet. Every chat is kept here.")
            return
        tw = w - kit.TRASH_W - 22.0
        for k, r in enumerate(self.rows[self.page * KEPT_PER:(self.page + 1) * KEPT_PER]):
            ry = y + k * KEPT_ROW_H
            nt = int(r.get("turns") or 0)
            held = r["id"] == sessionlog.HELD
            sub = ("Answering…" if r.get("live") else "Open now" if held else time.strftime("%b %d, %Y", time.localtime(r["when"])) + " · " + _fmt_time(r["when"])) + f" · {nt} turn{'s' if nt != 1 else ''}"
            if r.get("pending"): sub += " · Pending"
            if r.get("about") and not self.key: sub += " · " + r["about"]
            d.text_box(SEMI, 11.5, MARGIN, ry + 10, tw, 42, LEFT, BLACK, r["title"])
            d.text_box(SANS, 9.0, MARGIN, ry + 54, tw, 34, LEFT, DARK, sub)
            d.hline(MARGIN, DW - MARGIN, ry + KEPT_ROW_H - 2, 1.5, LIGHT)
            d.hot(HOT_KEPT_ROW0 + k, MARGIN - 12, ry + 2, tw + 16, KEPT_ROW_H - 6, 14)
            if not held: kit.trash_button(d, HOT_KEPT_DEL0 + k, DW - MARGIN - kit.TRASH_W, ry + (KEPT_ROW_H - kit.TRASH_H) / 2 - 2)
        if self._pages() > 1:
            d.pager(DH - 74, self.page, self._pages())

    def _delete(self, sid: str) -> None:
        sessionlog.delete_session(self.a.data, sid)
        self._refresh()
        self.a.redraw(RD_FAST)

    def event(self, e: Ev) -> None:
        np = slate.pager_event(e, self.page, self._pages())
        if np is not None:
            self.page = np
            self.a.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if HOT_KEPT_F0 <= e.hot < HOT_KEPT_F0 + 3 and not self.key:
            self.filter, self.page = e.hot - HOT_KEPT_F0, 0
            self._refresh()
            self.a.redraw(RD_FAST)
            return
        if e.hot == HOT_BACK:
            if self.closes: self.a.close()   # (asked for from outside the app: back there)
            else: self.a.pop()
            return
        if e.hot == HOT_KEPT_NEW and self.item is not None:
            self.scr.new_with(self.item)
            self.a.pop()   # (the session screen's resume() starts it)
            return
        first = self.page * KEPT_PER
        k = e.hot - HOT_KEPT_DEL0
        if 0 <= k < KEPT_PER and first + k < len(self.rows) and self.rows[first + k]["id"] != sessionlog.HELD:
            r = self.rows[first + k]
            kit.Confirm.ask(self.a, e, "Delete this chat?", r["title"][:70], lambda sid=r["id"]: self._delete(sid))
            return
        k = e.hot - HOT_KEPT_ROW0
        if 0 <= k < KEPT_PER and first + k < len(self.rows):
            sid = self.rows[first + k]["id"]
            if sid == sessionlog.HELD or self.scr.take_up(sid):
                self.a.pop()   # (the session screen's resume() starts it)
            else:
                self.a.toast("That chat can't be opened")
                self._refresh()
                self.a.redraw(RD_FAST)


class SessionApp(kit.App):
    """The app of a SessionScreen: the recorded clips still waiting for their words (a session's, held or archived)
    sent for transcription when the Studio can be reached, each bubble given its words. Its `home` is the app's own
    SessionScreen."""
    home = SessionScreen

    def setup(self) -> None:
        self.running: dict[float, Any] = {}     # the typed answers coming, by their session (its started time)
        self.live_sid: dict[float, str] = {}    # … of those, the ones whose session was kept meanwhile: its id
        self._transcribing: set[str] = set()
        self._sync_queued: set[str] = set()
        # The saved clips the running call's helper still holds: it sends them itself when the link is back, so the
        # sync here leaves them alone until their words come (`saved_ok`), it gives up (`saved_giveup`), or the call ends.
        self._call_clips: set[str] = set()

    def _collect_pending_audios(self) -> list[str]:
        found: list[str] = []
        hp = os.path.join(self.data, "held.json")
        if os.path.isfile(hp):
            try:
                d = json.loads(open(hp, "r", encoding="utf-8").read())
                if isinstance(d, dict):
                    for t in d.get("turns") or []:
                        if isinstance(t, dict) and t.get("pending") and t.get("audio"):
                            fn = os.path.basename(str(t["audio"]))
                            if fn and fn not in found:
                                found.append(fn)
            except (OSError, ValueError):
                pass
        for fn in sessionlog.pending_session_audios(self.data):
            if fn not in found:
                found.append(fn)
        return [
            fn for fn in found
            if os.path.isfile(os.path.join(self.data, "audio", fn))
            and fn not in self._transcribing
            and fn not in self._sync_queued
            and fn not in self._call_clips
        ]

    def _apply_transcribed_audio(self, fname: str, text: str) -> None:
        clean = (text or "").strip()
        hp = os.path.join(self.data, "held.json")
        if os.path.isfile(hp):
            try:
                d = json.loads(open(hp, "r", encoding="utf-8").read())
                if isinstance(d, dict):
                    turns = d.get("turns") or []
                    new_turns = []
                    hit = False
                    for t in turns:
                        if isinstance(t, dict) and t.get("pending") and os.path.basename(str(t.get("audio") or "")) == fname:
                            hit = True
                            if clean:
                                t["text"] = clean
                                t["unsent"] = True
                                t.pop("pending", None)
                                t.pop("audio", None)
                                t.pop("secs", None)
                                new_turns.append(t)
                        elif isinstance(t, dict) and not _is_placeholder(t):
                            new_turns.append(t)
                    if hit:
                        vis = d.get("visuals") if isinstance(d.get("visuals"), list) else []
                        sp = os.path.join(self.data, "status.txt")
                        if not new_turns and not vis:
                            for p in (hp, sp):
                                try:
                                    os.unlink(p)
                                except OSError:
                                    pass
                        else:
                            now = time.time()
                            d["turns"] = new_turns
                            d["topic"] = _short_topic(new_turns, vis)
                            d["updated"] = now
                            tmp = hp + ".tmp"
                            with open(tmp, "w", encoding="utf-8") as f:
                                json.dump(d, f)
                            os.replace(tmp, hp)
                            st = _status_line(new_turns, vis, now)
                            with open(sp + ".tmp", "w", encoding="utf-8") as f:
                                f.write(st)
                            os.replace(sp + ".tmp", sp)
            except (OSError, ValueError):
                pass
        sessionlog.resolve_session_audio(self.data, fname, clean)
        for scr in self.stack:
            if isinstance(scr, SessionScreen):
                changed = False
                for t in scr.turns:
                    if t.get("pending") and os.path.basename(str(t.get("audio") or "")) == fname:
                        if scr.playing_audio == fname:
                            scr._stop_audio_preview()
                        t["text"] = clean or "(no words heard)"
                        t.pop("pending", None)
                        t.pop("audio", None)
                        t.pop("secs", None)
                        if clean:
                            t.pop("placeholder", None)
                            t["unsent"] = True
                        else:
                            t["placeholder"] = True
                        changed = True
                if changed:
                    scr._save_held()
                    if self.top() is scr:
                        self.redraw(RD_FAST)
        try:
            os.unlink(os.path.join(self.data, "audio", fname))
        except OSError:
            pass

    def sync_pending_audio(self, done: Callable[[Any], None] | None = None) -> None:
        todo = self._collect_pending_audios()
        if not todo:
            if done:
                done(True)
            return
        if not self.wifi()[1] and not self.piggyback():
            if done:
                done(-1)
            return
        queue = list(todo)
        self._sync_queued.update(queue)
        state = {"left": len(queue), "active": 0, "ok": True, "finished": False}
        self.logm(f"{self.id}: syncing {len(queue)} pending audio clip(s)")

        def _maybe_done() -> None:
            if state["left"] <= 0 and not state["finished"]:
                state["finished"] = True
                if done:
                    done(state["ok"])

        def _pump() -> None:
            while state["active"] < 2 and queue:
                fn = queue.pop(0)
                self._sync_queued.discard(fn)
                abs_p = os.path.join(self.data, "audio", fn)
                if not os.path.isfile(abs_p) or fn in self._transcribing or fn in self._call_clips:
                    state["left"] -= 1
                    continue
                self._transcribing.add(fn)
                state["active"] += 1
                self.transcribe(abs_p, lambda ok, out, _fn=fn: _finish_one(_fn, bool(ok), str(out or "")))
            _maybe_done()

        def _finish_one(fn: str, ok: bool, out: str) -> None:
            self._transcribing.discard(fn)
            state["active"] = max(0, state["active"] - 1)
            if not ok:
                state["ok"] = False
                self.logm(f"{self.id}: sync audio {fn} failed: {out}")
            else:
                self.logm(f"{self.id}: synced audio {fn} ({len((out or '').strip())} chars)")
                self._apply_transcribed_audio(fn, out or "")
            state["left"] -= 1
            _pump()

        _pump()

    def sync(self, done: Callable[[Any], None]) -> None:
        """System Wi-Fi/background sync: transcribe any offline audio bubbles in place without auto-sending."""
        if self.calling() and self._call_clips:
            self.call_retry()
        self.sync_pending_audio(done)


def _screen_for(a: SessionApp, token: float) -> "SessionScreen | None":
    for scr in reversed(a.stack):
        if isinstance(scr, SessionScreen) and scr.started_at == token: return scr
    return None


def _land(a: SessionApp, token: float, turns: list[dict[str, Any]], hist: list[dict[str, Any]]) -> None:
    """An answer that came for session TOKEN, put where that session is now: on the screen, in held.json, or kept."""
    scr = _screen_for(a, token)
    if scr is not None:
        scr.turns.extend(turns)
        scr.llm_hist.extend(hist)
        scr.conv = None
        scr._save_held()
        return
    hp = os.path.join(a.data, "held.json")
    try:
        d = json.loads(open(hp, "r", encoding="utf-8").read())
    except (OSError, ValueError):
        d = None
    if isinstance(d, dict) and float(d.get("started") or 0.0) == token:
        d["turns"] = list(d.get("turns") or []) + turns
        d["llm_hist"] = (list(d.get("llm_hist") or []) + hist)[-80:]
        d["updated"] = time.time()
        with open(hp + ".tmp", "w", encoding="utf-8") as f: json.dump(d, f)
        os.replace(hp + ".tmp", hp)
        sessionlog.index_put(a.data, sessionlog.HELD, d["updated"], d["turns"], d.get("visuals"), d.get("source"))
        return
    sessionlog.append_session(a.data, a.live_sid.pop(token, ""), token, turns, hist)


def _mark_live(a: SessionApp) -> None:
    """chats.tsv's Answering… marks: the held chat's if its answer is coming, and those kept meanwhile."""
    ids = set(a.live_sid[t] for t in a.running if t in a.live_sid)
    try:
        d = json.loads(open(os.path.join(a.data, "held.json"), "r", encoding="utf-8").read())
        st = float(d.get("started") or 0.0)
        if st in a.running and st not in a.live_sid: ids.add(sessionlog.HELD)
    except (OSError, ValueError, AttributeError):
        pass
    sessionlog.index_live(a.data, ids)


SessionApp.screen_for = _screen_for       # type: ignore[attr-defined]
SessionApp.land = _land                   # type: ignore[attr-defined]
SessionApp.mark_live = _mark_live         # type: ignore[attr-defined]


def _pop_seed_inbox(a: SessionApp) -> dict[str, Any] | None:
    seed: dict[str, Any] | None = None
    for path, item in a.inbox_items():
        if isinstance(item, dict) and item.get("kind") == "seed":
            seed = item
            try:
                os.unlink(path)
            except OSError:
                pass
    return seed


def goto_session(a: SessionApp) -> None:
    if a.stack and isinstance(a.stack[-1], SessionScreen):
        return
    if a.stack:
        a.replace_top(a.home)
    else:
        a.push(a.home)


def goto_seed(a: SessionApp) -> None:
    item = _pop_seed_inbox(a)
    if a.stack and isinstance(a.stack[-1], SessionScreen):
        if item is not None:
            a.stack[-1].apply_seed(item, start_now=not a.in_hello)
        return
    if a.stack:
        a.replace_top(a.home, "", item)
    else:
        a.push(a.home, "", item)


def goto_open(a: SessionApp) -> None:
    """Another app's {"kind": "open", …} item (SessionScreen's docstring), the last one waiting."""
    item: dict[str, Any] | None = None
    for path, it in a.inbox_items():
        if isinstance(it, dict) and it.get("kind") == "open":
            item = it
            try: os.unlink(path)
            except OSError: pass
    while len(a.stack) > 1 and not isinstance(a.stack[-1], SessionScreen): a.pop()   # (its own list was in front)
    if a.stack and isinstance(a.stack[-1], SessionScreen):
        if item is not None: a.stack[-1].apply_open(item, start_now=not a.in_hello)
        return
    if a.stack: a.replace_top(a.home, "", item)
    else: a.push(a.home, "", item)


def goto_kept(a: SessionApp) -> None:
    """The kept sessions, to take one up again (the slate's own list of them opens here); ‹ leaves the app."""
    goto_session(a)
    scr = a.stack[-1]
    scr._quiet()
    scr._paused_for_list = True
    a.push(KeptScreen, scr, "", None, True)
