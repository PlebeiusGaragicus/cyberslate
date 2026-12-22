"""
sessionkit.py — a session with a model, voice first, for any app: the screen (SessionScreen) and its app (SessionApp).

The Assistant (the personal voice) and Blank Slate (the one that knows nothing of the owner) are this screen twice:
each app's own subclass says who the model is and what it can do, and nothing else differs. One session is held
(`held.json` in the app's data, a line in `status.txt`); `+` in the header archives it (sessionlog) and starts another.
With a headset it talks (app.call: hold to talk or continuous, live words, clips kept when the Studio is away); with
none it types (agentkit.run_turn). Both are one conversation to the model: `llm_hist`, in the call's shape, which
to_neutral() and from_neutral() turn to and from agentkit's.

Split across four modules:
  session_store.py  held.json persistence, archiving, question versioning, and to_neutral/from_neutral
  session_call.py   voice call lifecycle, VoiceDock callbacks, and audio clip preview
  session_draw.py   hot IDs, layout constants, and e-ink rendering (Desk, transcript, proposals, modals, footer)
  sessionkit.py     SessionScreen core/events, typed turns, QuestionCard, KeptScreen, SessionApp, and deep links
"""
from __future__ import annotations

import json
import os
import time
from typing import Any, Callable

import agentkit
import kit
import sessionlog
import slate
from session_call import _SessionCallMixin
from session_draw import (
    BUB_PX, BUB_PY, GPAD, HOT_ARCHIVE_TOGGLE, HOT_AUDIO_BODY0, HOT_AUDIO_PLAY0, HOT_BANNER,
    HOT_CALL_RETRY, HOT_DESK_CLOSE, HOT_DESK_EXPAND, HOT_DESK_NEXT, HOT_DESK_PREV, HOT_DESK_SHOW_ALL,
    HOT_FILE_ROW0, HOT_KEPT, HOT_LINK0, HOT_MODAL_BG, HOT_MODAL_CLOSE, HOT_MODAL_UNDO, HOT_NEW,
    HOT_PROP_NO0, HOT_PROP_YES0, HOT_Q0, HOT_SAVED0, HOT_SAVED_RETRY, HOT_START0, HOT_SWITCH_VOICE,
    HOT_TAB0, HOT_TALK_DOC, HOT_TTS, HOT_TYPE_SEND, HOT_TYPE_STOP, HOT_UNSENT_SEND, HOT_VER0,
    HOT_VIS_ROW0, HOT_VOICE, LINE_PT, PROP_DONE, SEND_W, TAIL_H, _SessionDrawMixin,
)
from session_store import (
    _SessionStoreMixin, _continuous_get, _continuous_set, _fmt_dur, _fmt_time, _is_placeholder,
    _short_topic, _status_line, from_neutral, to_neutral,
)
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, HEADER_H, HOT_BACK, LEFT, LIGHT,
    MARGIN, RD_FAST, SANS, SEMI, WHITE, Draw, Ev, Screen,
)


class SessionScreen(_SessionStoreMixin, _SessionCallMixin, _SessionDrawMixin, Screen):
    """A voice-first session with a model (typing when there is no headset): transcript, pinned visuals, saved
    badges; one session held, the rest archived (sessionlog). An app subclasses it to say who the model is and what
    it can do:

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

    Another app opens a session here with an inbox item {"kind": "open", …} and the app opened at "open"
    (goto_open): "sid" a kept session taken up again; "key" the newest one kept under it ("fresh": a new one; "pick":
    choose); "about" and "title" what a new one is about (kept in its `source`, for build_system); "text" its first
    message, sent; "user" (+ "shown") and "answer" an exchange it begins with."""
    title = "Session"
    new_button = True                                      # True: "+" in the header archives and starts a fresh session
    kept_list = False                                      # True: "…" in the header opens the kept sessions (KeptScreen)
    hint_voice = "Speak naturally."                        # the line of an empty session, with a headset
    hint_typed = "No headset connected — type anything."   # … and without

    name = "session"
    moves = True
    ticks = True
    # A voice session to the system (shown through a standby, run by the front buttons, ended with it) while it is
    # spoken; a typed chat is a screen like any other, with standby's face over it.
    voice = property(lambda self: getattr(self, "mode", "voice") == "voice")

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
        self.has_voice = False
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
            on_interrupt=self._on_interrupt,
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
    def draw_empty(self, d: Draw, x: float, y: float, w: float, view_h: float) -> bool: return False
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

    # ---- Text fallback mode (agentkit.run_turn, used when no mic is connected) ----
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

    # ---- read aloud ----
    def read_aloud(self) -> bool:
        return os.path.exists(os.path.join(self.a.data, "read-aloud")) and self.mode == "text"

    def _say(self, text: str) -> None:
        self.a.speak(text, chosen=True)

    # ---- Events ----
    def event(self, e: Ev) -> None:
        if e.text is not None:
            self.draft_text = e.text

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

        if self.mode == "voice" and self.call_state == "off" and e.type == "key" and e.key == "sb_left":
            self._start_call()   # (standby's Record on a chat whose call has ended: the same chat goes on)
            return

        # Unified Voice Capture Dock (screen-wide PTT latch, Continuous pill, Send, Left/Right buttons)
        if self.mode == "voice" and not self.voice_card_open and self.call_state != "off":
            dock_en = self.call_state not in ("starting", "ending")
            if dock_en and e.type == "key" and e.key in ("pageup", "sb_left") and self.call_state in ("speaking", "thinking"):
                self.dock.continuous = True
                self.dock.timer_start()
                self.dock.sync_capturing(True)
                _continuous_set(self.a.data, True)
                self.a.call_continuous(True)
                self._save_held()
                self._on_interrupt()
                return
            if self.dock.event(e, enabled=dock_en):
                return

        if e.type == "key" and e.key in ("pageup", "pagedown") and self.mode == "text":
            if e.key == "pagedown" and self.draft_text.strip() and not self.active_turn:
                self._send_text(self.draft_text)
                return
            if self.scroll_max > 4:
                step = (self.tx_bot - self.tx_top) * 0.82
                self.scroll_off = max(0.0, min(self.scroll_max, self.scroll_off + (-step if e.key == "pageup" else step)))
                self.follow = self.scroll_off >= self.scroll_max - 4
                self.a.redraw(RD_FAST)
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
                self.a.backdrop()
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
        d.round_rect(x, y, w, h, 30, WHITE)
        d.round_frame(x, y, w, h, 30, 3, BLACK)
        d.text_box(BOLD, 14, x + 30, y + 22, w - 60, 52, CENTRE, BLACK, self.title)
        d.text_wrap(SANS, 10, x + 40, y + 84, w - 80, 2, 0, CENTRE, DARK, self.note)
        bw = (w - 60 - 20) / 2
        by, bh = y + h - 28 - 80, 80.0
        d.button(kit.HOT_CONFIRM_NO, x + 30, by, bw, bh, "Delete", 0)
        d.button(kit.HOT_CONFIRM_YES, x + 30 + bw + 20, by, bw, bh, "Edit", 1)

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
KEPT_PER = 5
KEPT_ROW_H = 98.0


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
        y = HEADER_H + 10.0
        if not self.key:
            d.segmented_pill(HOT_KEPT_F0, MARGIN, y, w, 52, ["All", "Chats", "Reading"], self.filter)
            y += 64.0
        if self.item is not None and self.item.get("title"):
            d.text_box(SANS, 9.0, MARGIN, y, w, 28, LEFT, DARK, "About · " + str(self.item["title"]))
            y += 34.0
        if not self.rows:
            d.text_wrap(SANS, 10.5, MARGIN + 30, y + 70, w - 60, 0, 0, CENTRE, DARK, "No chats yet. Every chat is kept here.")
            return
        tw = w - kit.TRASH_W - 22.0
        for k, r in enumerate(self.rows[self.page * KEPT_PER:(self.page + 1) * KEPT_PER]):
            ry = y + k * KEPT_ROW_H
            nt = int(r.get("turns") or 0)
            held = r["id"] == sessionlog.HELD
            sub = ("Answering…" if r.get("live") else "Open now" if held else time.strftime("%b %d, %Y", time.localtime(r["when"])) + " · " + _fmt_time(r["when"])) + f" · {nt} turn{'s' if nt != 1 else ''}"
            if r.get("pending"): sub += " · Pending"
            if r.get("about") and not self.key: sub += " · " + r["about"]
            d.text_box(SEMI, 11.0, MARGIN, ry + 8, tw, 40, LEFT, BLACK, r["title"])
            d.text_box(SANS, 8.8, MARGIN, ry + 50, tw, 32, LEFT, DARK, sub)
            d.hline(MARGIN, DW - MARGIN, ry + KEPT_ROW_H - 2, 1.5, LIGHT)
            d.hot(HOT_KEPT_ROW0 + k, MARGIN - 12, ry + 2, tw + 16, KEPT_ROW_H - 6, 14)
            if not held: kit.trash_button(d, HOT_KEPT_DEL0 + k, DW - MARGIN - kit.TRASH_W, ry + (KEPT_ROW_H - kit.TRASH_H) / 2 - 2)
        if self._pages() > 1:
            d.pager(DH - 68, self.page, self._pages())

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

    def screen_for(self, token: float) -> "SessionScreen | None":
        for scr in reversed(self.stack):
            if isinstance(scr, SessionScreen) and scr.started_at == token: return scr
        return None

    def land(self, token: float, turns: list[dict[str, Any]], hist: list[dict[str, Any]]) -> None:
        """An answer that came for session TOKEN, put where that session is now: on the screen, in held.json, or kept."""
        scr = self.screen_for(token)
        if scr is not None:
            scr.turns.extend(turns)
            scr.llm_hist.extend(hist)
            scr.conv = None
            scr._save_held()
            return
        hp = os.path.join(self.data, "held.json")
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
            sessionlog.index_put(self.data, sessionlog.HELD, d["updated"], d["turns"], d.get("visuals"), d.get("source"))
            return
        sessionlog.append_session(self.data, self.live_sid.pop(token, ""), token, turns, hist)

    def mark_live(self) -> None:
        """chats.tsv's Answering… marks: the held chat's if its answer is coming, and those kept meanwhile."""
        ids = set(self.live_sid[t] for t in self.running if t in self.live_sid)
        try:
            d = json.loads(open(os.path.join(self.data, "held.json"), "r", encoding="utf-8").read())
            st = float(d.get("started") or 0.0)
            if st in self.running and st not in self.live_sid: ids.add(sessionlog.HELD)
        except (OSError, ValueError, AttributeError):
            pass
        sessionlog.index_live(self.data, ids)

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
