"""
session_call.py — voice call lifecycle, event state machine, dock handlers, and audio clip preview for sessionkit.
"""
from __future__ import annotations

import json
import os
import time
from typing import Any

import agentkit
import kit
from session_store import _continuous_get, _continuous_set, _is_placeholder
from slate import RD_FAST, RD_FLASH


class _SessionCallMixin:
    """Voice call management (`app.call`), VoiceDock callbacks, offline clip playback, and periodic link/mic polling."""

    def _voice_changed(self: Any) -> None:
        if self.a.calling():
            _, _, r, rates = self.a.voice()
            if 0 <= r < len(rates):
                self.a.call_speed(rates[r])

    def _start_call(self: Any) -> None:
        if self.a.calling():
            return
        self.note = ""
        self.call_state = "starting"
        self.dock.holding = False
        # (in standby the left button is the microphone, and a call it begins with nothing to send first is the
        # owner's turn: begun open, so that what is said next is heard without a look at the screen)
        self.dock.continuous = True if (self.a.standby and not self._pending_first) else _continuous_get(self.a.data)
        self.dock.timer_reset()
        self.pieces_out = 0
        self.draft_open = False
        self.live_partial = ""
        self.has_voice = False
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

    def _has_pending_audio(self: Any) -> bool:
        return any(t.get("pending") and t.get("audio") for t in self.turns)

    def _unsent_texts(self: Any) -> list[str]:
        return [str(t.get("text", "")).strip() for t in self.turns if t.get("role") == "user" and t.get("unsent") and str(t.get("text", "")).strip()]

    def _has_live(self: Any) -> bool:
        """Words said in this call that Send would answer: written out, being written out, or being heard."""
        return self.draft_open or self.pieces_out > 0 or bool(self.live_partial) or self.has_voice

    def _can_send_voice(self: Any) -> bool:
        return (
            self._is_online()
            and (self._has_live() or bool(self._unsent_texts()))
            and not self.send_pending
            and self.call_state not in ("off", "starting", "ending")
            and self.saved_cnt == 0
        )

    def _stop_audio_preview(self: Any) -> None:
        if not self.playing_audio:
            return
        self.playing_audio = ""
        if self.a.calling():
            self.a.call_play_wav_stop()
        else:
            self.a.play_stop()

    def _on_audio_play_ev(self: Any, what: str, _v: Any) -> None:
        if what in ("end", "err") and self.playing_audio:
            self.playing_audio = ""
            self.a.redraw(RD_FAST)

    def _toggle_audio_bubble(self: Any, fname: str) -> None:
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

    def _on_hold_start(self: Any) -> None:
        self._stop_audio_preview()
        self.follow = True
        self.a.call_talk()
        self.a.redraw(RD_FAST)

    def _on_hold_end(self: Any) -> None:
        if self.call_state == "hearing":
            self.a.call_pause()
            if not self.pieces_out:
                self.pieces_out = 1
        self.a.redraw(RD_FAST)

    def _on_continuous_change(self: Any, on: bool) -> None:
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

    def _on_interrupt(self: Any) -> None:
        if self.call_state in ("speaking", "thinking"):
            self._stop_audio_preview()
            self.send_pending = False
            self.follow = True
            if self.dock.continuous:
                self.a.call_talk()
            else:
                self.a.call_cut()
            self.a.redraw(RD_FAST)

    def _send_unsent_turns(self: Any) -> bool:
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

    def _on_dock_send(self: Any) -> None:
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

    def tick(self: Any) -> None:
        if self.mode == "voice" and self.call_state not in ("off", "starting", "ending"):
            self.dock.tick_timer(active=(self.call_state == "hearing" or self.dock.holding))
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

    def _clear_placeholder(self: Any) -> None:
        self.turns = [t for t in self.turns if not _is_placeholder(t)]

    def _on_call(self: Any, what: str, v: Any) -> None:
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
                self.has_voice = False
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
                self.has_voice = False
            elif self.call_state == "listening":
                self.has_voice = False
                if not self.pieces_out:
                    self.tool_status = ""
                if self.dock.continuous and not self.dock.holding and not self.send_pending:
                    self.a.call_talk()
                    self.dock.timer_start()
                elif not self.dock.holding:
                    self.dock.timer_pause()
        elif what == "voiced":
            nv = str(v).strip() == "1"
            if nv != self.has_voice:
                self.has_voice = nv
                self.a.redraw(RD_FAST)
            return
        elif what == "holding":
            was_can = self._can_send_voice()
            try:
                self.pieces_out = int(v)
            except (ValueError, TypeError):
                pass
            if self._can_send_voice() == was_can:
                return
        elif what == "partial":
            self._clear_placeholder()
            s = str(v)
            if "\t" in s:
                lk, tl = kit.split_live_partial(s)
                nv = f"{lk}\t{tl}" if tl else lk
            else:
                nv = s.strip()
            if nv == self.live_partial:
                return
            self.live_partial = nv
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
                self.has_voice = False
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
            self.has_voice = False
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
            self.has_voice = False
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
            self.has_voice = False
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

    def _handle_call_tool(self: Any, v: Any) -> None:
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
            if len(res) > 24000:
                res = res[:23900] + "\n[Truncated]"
            self.a.call_result(tid, res)
            self.tool_status = ""
            self.a.redraw(RD_FAST)

        res = self.dispatcher.run(name, args)
        if isinstance(res, agentkit.Later): res.start(answer)   # (the web: its answer comes later; the call's tool waits 45 s)
        else: answer(res)
