"""
kit_player.py — Reusable CyberSlate SDK full-featured audio player (chapters, sleep timer with 30 s fade-out,
Smart Speed & Voice Boost effects, bookmarks with 60 s clips, return-to-position marker, AI Transcript card &
read-along transcript viewer, Standby player face, AVRCP headset buttons, and Now Playing registration).
"""
from __future__ import annotations

import json
import math
import os
import re
import time
from typing import Any, Callable

import kit
import slate
from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, SERIF, SERIF_B, LEFT, RIGHT, CENTRE,
    BLACK, DARK, GRAY, LIGHT, PALE, WHITE,
    MARGIN, HEADER_H, HOT_BACK,
    RD_FAST, RD_FULL, RD_QUIET, PG_WRAP, PG_POP, pager_event,
    PLAYER_RATES,
)

# Shared Player hot IDs (exact match to existing tests & controls)
HOT_MINI = 60
HOT_MINI_PLAY = 61
HOT_ADD = 62

HOT_PREV = 65
HOT_BACK_SK = 66
HOT_PLAY = 67
HOT_FWD_SK = 68
HOT_NEXT = 69
HOT_SLOWER = 70
HOT_FASTER = 71
HOT_SLEEP = 72
HOT_CONTENTS = 73
HOT_MARK = 74
HOT_VOLDOWN = 75
HOT_VOLUP = 76
HOT_SCRUB = 77
HOT_FX = 78
HOT_NOTES = 79
HOT_RET = 80
HOT_AI = 82

# Sleep card
HOT_SL_CARD = 200
HOT_SL0 = 210

# Effects card
HOT_FX_CARD = 250
HOT_FX_SMART = 251
HOT_FX_BOOST = 252

# Contents / Bookmarks
HOT_CT_TAB0 = 900
HOT_CT_ROW0 = 1000
HOT_MK_ROW0 = 2000
HOT_MK_DEL0 = 3000

# AI Transcript card
HOT_AI_CARD = 90
HOT_AI_TRANS = 91
HOT_AI_NEW = 92
HOT_AI_READ = 93
HOT_AI_REDO = 94
HOT_AI_CHAT0 = 100

# Transcript read-along sentences
HOT_TR_SENT0 = 500

# Inline Player right-pane controls (Artwork | Show notes | Transcription)
HOT_PANE_TAB0 = 310          # 310 Artwork, 311 Show notes, 312 Transcription
HOT_PANE_TRANS = 315         # inline Transcribe button
HOT_PANE_UP = 316
HOT_PANE_DN = 317
HOT_PANE_LIVE = 318
HOT_PANE_SENT0 = 400         # 400..499 clickable live-transcript sentences in window

# Player dock front-button hot IDs (matching ui.h HOT_DOCK0)
HOT_DOCK_PAUSE = 9010
HOT_DOCK_BACK = 9011
HOT_DOCK_PLAY = 9013
HOT_DOCK_FWD = 9014

SL_MINS = (0, 15, 30, 45, 60, -1)
SL_LABELS = ("Off", "15 min", "30 min", "45 min", "1 hour", "End of chapter")
SKIP_CHOICES = (10, 15, 30, 45, 60)


def fmt_clock(ms: float) -> str:
    s = max(0, int(round(ms / 1000.0)))
    h, rem = divmod(s, 3600)
    m, sec = divmod(rem, 60)
    return f"{h}:{m:02d}:{sec:02d}" if h else f"{m}:{sec:02d}"


def _cfg_parse(raw: str) -> dict[str, str]:
    out: dict[str, str] = {}
    for ln in (raw or "").splitlines():
        if "=" in ln and not ln.lstrip().startswith("#"):
            k, v = ln.split("=", 1)
            out[k.strip()] = v.strip()
    return out


class AudioPlayerConf:
    """Persistent speed/volume/effects/skip settings in config/{podcasts,audiobooks}.conf."""
    def __init__(self, app: App, conf_name: str):
        self.app = app
        self.conf_name = conf_name
        self.rate = 2
        self.vol = 100
        self.smart = 1
        self.boost = 0
        self.back_s = 30
        self.fwd_s = 30
        self.load()

    def load(self) -> None:
        kv = _cfg_parse(self.app.audio_store_get("config", f"{self.conf_name}.conf"))
        for keys, attr, lo, hi in (
            (("rate",), "rate", 0, len(PLAYER_RATES) - 1),
            (("volume",), "vol", 0, 100),
            (("smart_speed", "smart"), "smart", 0, 1),
            (("voice_boost", "boost"), "boost", 0, 1),
            (("skip_back", "back"), "back_s", 5, 120),
            (("skip_fwd", "fwd"), "fwd_s", 5, 120),
        ):
            for k in keys:
                if k in kv:
                    try:
                        setattr(self, attr, max(lo, min(hi, int(kv[k]))))
                    except ValueError:
                        pass
                    break

    def save(self) -> None:
        txt = (
            f"rate={self.rate}\nvolume={self.vol}\n"
            f"smart_speed={self.smart}\nvoice_boost={self.boost}\n"
            f"skip_back={self.back_s}\nskip_fwd={self.fwd_s}\n"
        )
        self.app.audio_store_set("config", f"{self.conf_name}.conf", txt)

    def rate_x(self) -> float:
        return PLAYER_RATES[max(0, min(len(PLAYER_RATES) - 1, self.rate))]

    def vol_gain(self) -> float:
        v = self.app.vol_now(self.vol)
        return max(0.0, min(1.0, v / 100.0))


class AudioPlayerEngine:
    """Shared playback engine wrapping cyberslate-play for Podcasts & Audiobooks."""
    def __init__(self, app: App):
        self.app = app
        self.kind = "podcasts"            # "podcasts" or "audiobooks"
        self.conf = AudioPlayerConf(app, "podcasts")
        self.book: dict[str, Any] | None = None
        self.playing = 0                  # 0 stopped, 1 playing, 2 paused
        self.helper_up = False
        self.helper_ready = False
        self._had_err = False
        self._got_file = False
        self._last_save_t = 0.0
        self.file_idx = 0
        self.pos_ms = 0.0
        self.file_ms = 0.0
        self.total_ms = 0.0
        self.saved_book_ms = 0.0
        self.note = ""
        self.note_until = 0.0
        self.player_open = False          # True while PlayerScreen is active (keeps Play/Pause buttons live even when cued!)

        # Sleep timer (30 s fade-out, no awake_sleep)
        self.sleep_mins = 0
        self.sleep_at = 0.0               # monotonic deadline; 0 = off
        self.sleep_eoc = -1               # >= 0: chapter/file index to stop at
        self.sleep_fading = False

        # Return-to-position marker
        self.ret_file = -1
        self.ret_ms = 0.0
        self.ret_kept = False
        self.ret_landed = 0.0

        # Marks tracking
        self.last_mark_prefix = ""
        self.last_mark_clip = ""

        # Host callbacks
        self.on_place: Callable[[dict[str, Any]], None] | None = None
        self.on_ended: Callable[[dict[str, Any]], None] | None = None
        self.on_saved: Callable[[float], None] | None = None
        self.on_notes: Callable[[], None] | None = None
        self.on_need_download: Callable[[dict[str, Any]], bool] | None = None
        self.on_change: Callable[[], None] | None = None
        self.on_pos: Callable[[], None] | None = None
        self.saved_total_fn: Callable[[], float] | None = None

    def use_kind(self, kind: str) -> None:
        if kind != self.kind:
            self.kind = kind
            self.conf = AudioPlayerConf(self.app, kind)

    def dir_name(self) -> str:
        return "podcasts" if self.kind == "podcasts" else "audiobooks"

    def marks_filename(self) -> str:
        return f"{self.book['id']}.marks" if self.book else ""

    def total_elapsed_ms(self) -> float:
        if not self.book:
            return 0.0
        fs = self.book.get("files") or []
        if len(fs) <= 1:
            return self.pos_ms
        acc = 0.0
        for i, f in enumerate(fs):
            if i == self.file_idx:
                return acc + self.pos_ms
            acc += float(f[2] or 0.0)
        return acc

    def chapter_now(self) -> int:
        if not self.book:
            return 0
        chs = self.book.get("chs") or []
        if chs:
            cur = 0
            for i, (_nm, ms) in enumerate(chs):
                if self.pos_ms + 500 >= float(ms):
                    cur = i
            return cur
        return self.file_idx

    def _publish_now(self) -> None:
        if not self.book:
            self.app.now_playing(self.kind, "", "", "", "", state=0, clear=True)
            return
        # Publish state=2 (paused/cued) while PlayerScreen is open (or paused) so front Play/Pause/Skip
        # and headset buttons ALWAYS route to on_media_button (state=0 clears pa_ext_play_app in C!).
        st = 1 if self.playing == 1 else (2 if (self.playing == 2 or self.player_open) else 0)
        self.app.now_playing(
            self.kind, self.book["id"], self.book.get("title") or "",
            self.book.get("author") or "", self.book.get("cover") or "",
            state=st, clear=False, on_button=self.on_media_button,
        )

    def cue(self, book: dict[str, Any], kind: str) -> None:
        self.use_kind(kind)
        old_id = self.book.get("id") if self.book else None
        new_id = book.get("id")
        if self.book and old_id != new_id:
            if self.pos_ms > 0:
                self.save_place()
            if self.helper_up:
                self.app.ab_play_stop()
                self.helper_up = False
                self.helper_ready = False
            self.playing = 0
            self.note = ""
            self.note_until = 0.0
        self.book = dict(book)
        self.file_idx = int(book.get("file") or 0)
        self.pos_ms = float(book.get("at") or 0.0)
        self.total_ms = float(book.get("ms") or 0.0)
        fs = book.get("files") or []
        self.file_ms = float(fs[self.file_idx][2]) if 0 <= self.file_idx < len(fs) else self.total_ms
        self._publish_now()
        self.app.logm(f"{kind}: in the player: {self.book.get('title', '')}")

    def play(self, book: dict[str, Any], kind: str, at_file: int = -1, at_ms: float = -1.0,
             keep_ret: bool = False, add_mode: bool = False, force_respawn: bool = False) -> None:
        if keep_ret and self.book and self.book.get("id") == book.get("id"):
            self.ret_file, self.ret_ms, self.ret_landed = self.file_idx, self.pos_ms, time.monotonic()
        if self.book and self.book.get("id") != book.get("id") and self.pos_ms > 0:
            self.save_place()
        self.use_kind(kind)
        if kind == "podcasts" and not book.get("have", 1) and book.get("url") and self.on_need_download:
            if self.on_need_download(book):
                return
        self.note = ""
        self.note_until = 0.0
        same = bool(not force_respawn and self.book and self.book.get("id") == book.get("id") and self.helper_up)
        self.book = dict(book)
        self._last_add_mode = add_mode
        fs = self.book.get("files") or []
        paths = [str(f[0]) for f in fs if f and f[0]]
        if not paths:
            self.note, self.note_until = "No audio file", time.monotonic() + 4.0
            return
        if at_file >= 0:
            self.file_idx = max(0, min(len(paths) - 1, at_file))
        else:
            self.file_idx = max(0, min(len(paths) - 1, int(self.book.get("file") or 0)))
        if at_ms >= 0:
            self.pos_ms = at_ms
        else:
            self.pos_ms = float(self.book.get("at") or 0.0)
        self.total_ms = float(self.book.get("ms") or 0.0)
        self.playing = 1
        self._had_err = False
        self._last_save_t = time.monotonic()
        self.app.logm(f"audiobooks: playing {self.book.get('title', '')}")
        if not same:
            # Release any temporary cued player_pyapp slot (state=0) BEFORE ab_play_start claims pa_audio_player,
            # otherwise audio_claim(&pa_audio_player) fires pyapp_sound_quiet() -> on_button(-1) -> self.stop()!
            self.app.now_playing(
                self.kind, self.book["id"], self.book.get("title") or "",
                self.book.get("author") or "", self.book.get("cover") or "",
                state=0, clear=False, on_button=None,
            )
            self.helper_up = True
            self.helper_ready = False
            self._got_file = False
            self.app.ab_play_start(paths, self._on_line, add_mode=add_mode)
        else:
            self.app.ab_play_send(f"go {self.file_idx} {int(self.pos_ms)}")
        self._publish_now()
        if self.on_change:
            self.on_change()

    def pause(self, on: bool, tap_click: bool = False) -> None:
        if not self.book:
            return
        if on:
            if self.playing == 1:
                self.playing = 2
                self.app.logm("audiobooks: player: pause")
                if self.helper_up:
                    self.app.ab_play_send("pause")
                    if tap_click:
                        self.app.ab_play_send("click pause")
                self.save_place()
                self._publish_now()
        else:
            if not self.helper_up:
                self.play(self.book, self.kind)
                if tap_click and self.helper_up:
                    self.app.ab_play_send("click play")
                return
            if self.playing != 1:
                self.playing = 1
                self.app.logm("audiobooks: playing")
                self.app.ab_play_send("resume")
                if tap_click:
                    self.app.ab_play_send("click play")
                self._publish_now()
        if self.on_change:
            self.on_change()

    def toggle(self, tap_click: bool = False) -> None:
        if not self.book:
            return
        self.pause(self.playing == 1, tap_click=tap_click)

    def stop(self) -> None:
        if self.helper_up:
            self.save_place()
            self.app.ab_play_stop()
        self.helper_up = False
        self.helper_ready = False
        self.playing = 0
        self.sleep_at = 0.0
        self.sleep_eoc = -1
        self.sleep_fading = False
        self._publish_now()
        if self.on_change:
            self.on_change()

    def go(self, file_idx: int, ms: float) -> None:
        if not self.book:
            return
        fs = self.book.get("files") or []
        if not fs:
            return
        file_idx = max(0, min(len(fs) - 1, file_idx))
        ms = max(0.0, ms)
        if self.file_ms > 0 and ms > self.file_ms:
            ms = self.file_ms
        self.file_idx = file_idx
        self.pos_ms = ms
        if self.helper_up:
            self.app.ab_play_send(f"go {file_idx} {int(ms)}")
        self.save_place()
        if self.on_change:
            self.on_change()

    def go_global_s(self, secs: float, keep_ret: bool = True) -> None:
        if not self.book:
            return
        if keep_ret:
            self.ret_file, self.ret_ms, self.ret_landed = self.file_idx, self.pos_ms, time.monotonic()
        target_ms = max(0.0, secs * 1000.0)
        fs = self.book.get("files") or []
        if len(fs) <= 1:
            if not self.helper_up:
                self.play(self.book, self.kind, at_file=0, at_ms=target_ms, keep_ret=False)
            else:
                self.go(0, target_ms)
                if self.playing != 1:
                    self.pause(False)
            return
        acc = 0.0
        for i, f in enumerate(fs):
            dur = float(f[2] or 0.0)
            if acc + dur > target_ms or i == len(fs) - 1:
                if not self.helper_up:
                    self.play(self.book, self.kind, at_file=i, at_ms=target_ms - acc, keep_ret=False)
                else:
                    self.go(i, target_ms - acc)
                    if self.playing != 1:
                        self.pause(False)
                return
            acc += dur

    def skip(self, delta_s: float) -> None:
        if not self.book:
            return
        self.go(self.file_idx, max(0.0, self.pos_ms + delta_s * 1000.0))

    def step_chapter(self, delta: int) -> None:
        if not self.book:
            return
        chs = self.book.get("chs") or []
        if chs:
            c = max(0, min(len(chs) - 1, self.chapter_now() + delta))
            self.go(0, float(chs[c][1]))
        else:
            fs = self.book.get("files") or []
            if fs:
                self.go(max(0, min(len(fs) - 1, self.file_idx + delta)), 0.0)

    def send_fx(self) -> None:
        if not self.helper_up:
            return
        self.app.ab_play_send(f"speed {self.conf.rate_x():.2f}")
        self.app.ab_play_send(f"gain {self.conf.vol_gain():.4f}")
        self.app.ab_play_send(f"fx {self.conf.smart} {self.conf.boost}")

    def set_sleep(self, mins: int, label: str) -> None:
        self.sleep_mins = mins
        self.sleep_fading = False
        self.sleep_eoc = -1
        if mins > 0:
            self.sleep_at = time.monotonic() + mins * 60.0
        elif mins < 0:
            self.sleep_at = 0.0
            self.sleep_eoc = self.chapter_now()
        else:
            self.sleep_at = 0.0
        if self.helper_up:
            self.app.ab_play_send(f"gain {self.conf.vol_gain():.4f}")
        self.app.logm(f"audiobooks: sleep timer {label}")

    def sleep_mins_left(self) -> int:
        if self.sleep_at <= 0:
            return 0
        rem = self.sleep_at - time.monotonic()
        return max(1, int(math.ceil(rem / 60.0))) if rem > 0 else 0

    def tick_sleep(self) -> None:
        if self.playing != 1:
            return
        if self.sleep_eoc >= 0 and self.chapter_now() != self.sleep_eoc:
            self.sleep_eoc = -1
            self.sleep_mins = 0
            self.pause(True)
            self.app.logm("audiobooks: sleep timer (end of chapter): paused")
            return
        if self.sleep_at > 0:
            rem = self.sleep_at - time.monotonic()
            if rem <= 0:
                self.sleep_at = 0.0
                self.sleep_mins = 0
                self.sleep_fading = False
                self.pause(True)
                if self.helper_up:
                    self.app.ab_play_send(f"gain {self.conf.vol_gain():.4f}")
                self.app.logm("audiobooks: sleep timer: paused")
            elif rem < 30.0:
                self.sleep_fading = True
                scale = max(0.05, rem / 30.0)
                if self.helper_up:
                    self.app.ab_play_send(f"gain {self.conf.vol_gain() * scale:.4f}")

    def save_place(self) -> None:
        if not self.book:
            return
        self.book["file"] = self.file_idx
        self.book["at"] = self.pos_ms
        if self.on_place:
            self.on_place(self.book)

    # ---- Bookmarks & 60 s clips (FILE \t MS \t WHEN \t NOTE \t LABEL \t CLIP) ----
    def marks_list(self) -> list[list[str]]:
        if not self.book:
            return []
        raw = self.app.audio_store_get(self.dir_name(), self.marks_filename())
        out: list[list[str]] = []
        for ln in raw.splitlines():
            if not ln.strip():
                continue
            f = ln.split("\t")
            while len(f) < 6:
                f.append("")
            out.append(f[:6])
        return out

    def marks_save(self, rows: list[list[str]]) -> None:
        if not self.book:
            return
        self.app.audio_store_set(self.dir_name(), self.marks_filename(), "".join("\t".join(r[:6]) + "\n" for r in rows))

    def bookmark_add(self) -> tuple[str, str]:
        assert self.book is not None
        when = int(time.time())
        ms = int(self.pos_ms)
        show = self.book.get("author") or ""
        title = self.book.get("title") or ""
        label = f"{show} — {title}" if show else title
        clip = f"{self.book['id']}-{when}.wav" if self.kind == "podcasts" else ""
        row = [str(self.file_idx), str(ms), str(when), "", label, clip]
        rows = self.marks_list()
        rows.append(row)
        self.marks_save(rows)
        self.last_mark_prefix = f"{self.file_idx}\t{ms}\t{when}\t"
        self.last_mark_clip = clip
        if clip:
            fs = self.book.get("files") or []
            if 0 <= self.file_idx < len(fs):
                a_ms = max(0, ms - 45000)
                b_ms = ms + 15000
                self.app.ab_play_clip(str(fs[self.file_idx][0]), a_ms, b_ms, self.dir_name(), clip, lambda _ok, _o: None)
        return fmt_clock(ms), label

    def bookmark_note(self, text: str) -> None:
        rows = self.marks_list()
        clean = (text or "").replace("\t", " ").replace("\n", " ").strip()
        for i in range(len(rows) - 1, -1, -1):
            if ("\t".join(rows[i]) + "\t").startswith(self.last_mark_prefix):
                rows[i][3] = clean
                self.marks_save(rows)
                return

    def bookmark_undo(self) -> None:
        rows = self.marks_list()
        for i in range(len(rows) - 1, -1, -1):
            if ("\t".join(rows[i]) + "\t").startswith(self.last_mark_prefix):
                clip = rows[i][5]
                del rows[i]
                self.marks_save(rows)
                if clip:
                    self.app.audio_clip_drop(self.dir_name(), clip)
                self.app.logm("audiobooks: bookmark taken back")
                return

    def _on_line(self, line: str) -> None:
        if line == "ready":
            self.helper_ready = True
            self.send_fx()
            self.app.ab_play_send(f"go {self.file_idx} {int(self.pos_ms)}")
            return
        if line.startswith("err "):
            msg = line[4:].strip()
            self._had_err = True
            self.app.logm(f"audiobooks: player error: {msg}")
            self.note, self.note_until = msg, time.monotonic() + 5.0
            if self.on_change:
                self.on_change()
            return
        if line.startswith("out 0"):
            self.app.logm("open audiobook_headphones")
            if self.playing == 1:
                self.pause(True)
            self.app.out_card("audiobooks", True, name="audiobook_headphones")
            return
        if line.startswith("out 1"):
            self.app.logm(f"audiobooks: headphones connected ({line[6:]})")
            self.app.out_card_close()
            return
        if line.startswith("file "):
            parts = line.split()
            if len(parts) >= 3:
                try:
                    self._got_file = True
                    self.file_idx = int(parts[1])
                    self.file_ms = float(parts[2])
                    if self.book and self.total_ms <= 0:
                        self.total_ms = self.file_ms
                        self.book["ms"] = self.file_ms
                except ValueError:
                    pass
            if self.on_change:
                self.on_change()
            return
        if line.startswith("pos "):
            parts = line.split()
            if len(parts) >= 3:
                try:
                    self.file_idx = int(parts[1])
                    self.pos_ms = float(parts[2])
                except ValueError:
                    pass
            now = time.monotonic()
            if self.playing == 1 and now - self._last_save_t >= 10.0:
                self._last_save_t = now
                self.save_place()
            self.tick_sleep()
            if self.on_pos:
                self.on_pos()
            elif self.on_change:
                self.on_change()
            return
        if line.startswith("saved "):
            try:
                ms = float(line.split()[1])
                self.saved_book_ms += ms
                if self.on_saved:
                    self.on_saved(ms)
            except (IndexError, ValueError):
                pass
            return
        if line == "end":
            self.playing = 0
            self.helper_up = False
            if self._got_file and not self._had_err:
                self.save_place()
                if self.on_ended and self.book:
                    self.on_ended(self.book)
            self._publish_now()
            if self.on_change:
                self.on_change()
            return
        if line.startswith("button "):
            parts = line.split()
            try:
                b = int(parts[1])
                by_hand = int(parts[2]) != 0 if len(parts) >= 3 else False
                self.on_media_button(b, by_hand=by_hand)
            except (IndexError, ValueError):
                pass
            return
        if line == "release":
            # A2DP released for SCO Voice Memo: keep self.book and standby face so Play resumes after!
            self.save_place()
            self.helper_up = False
            self.helper_ready = False
            self.playing = 0
            if self.on_change:
                self.on_change()
            return
        if line == "ended":
            self.helper_up = False
            self.helper_ready = False
            if self.playing != 0:
                self.playing = 0
                self._publish_now()
            if self.on_change:
                self.on_change()

    def on_media_button(self, b: int, by_hand: bool = False) -> None:
        if not self.book:
            return
        was = self.playing
        if b == -1:
            self.stop()
            return
        if b == 0:
            if self.playing == 0:
                self.play(self.book, self.kind, at_file=self.file_idx, at_ms=self.pos_ms,
                          add_mode=getattr(self, "_last_add_mode", False))
            else:
                self.pause(self.playing == 1)
        elif b in (1, 2):
            if self.playing == 1:
                self.pause(True)
        elif b == 5:
            if self.playing == 0:
                self.play(self.book, self.kind, at_file=self.file_idx, at_ms=self.pos_ms,
                          add_mode=getattr(self, "_last_add_mode", False))
            elif self.playing == 2:
                self.pause(False)
        elif b in (6, 7):
            self.skip(self.conf.fwd_s if b == 6 else -self.conf.back_s)
        elif b in (3, 4):
            is_music = str(self.book.get("id") or "").startswith("musicqueue") and len(self.book.get("files") or []) > 1
            if is_music:
                self.step_chapter(1 if b == 3 else -1)
            else:
                self.skip(self.conf.fwd_s if b == 3 else -self.conf.back_s)
        if by_hand and self.helper_up and (b in (3, 4, 6, 7) or self.playing != was):
            kind = "fwd" if b in (3, 6) else "back" if b in (4, 7) else ("play" if self.playing == 1 else "pause")
            self.app.ab_play_send(f"click {kind}")


# ---- Sleep Timer Overlay (name = "audiobook_sleep") -----------------------------------------------------------------
class SleepTimerScreen(Screen):
    name = "audiobook_sleep"
    seen_name = True

    def __init__(self, app: App, eng: AudioPlayerEngine):
        super().__init__(app)
        self.eng = eng

    def enter(self) -> None:
        self.app.logm("open audiobook_sleep")

    def _label(self, i: int) -> str:
        if i == 0:
            return "End of episode" if self.eng.kind == "podcasts" else "End of book"
        return SL_LABELS[i]

    def draw(self, d: Draw) -> None:
        dw, dh = slate.DW, slate.DH
        d.backdrop()
        w, h = min(680.0, dw - 2 * MARGIN), 450.0
        x, y = (dw - w) / 2.0, (dh - h) / 2.0
        d.card_frame(x, y, w, h)
        d.hot_plain(HOT_SL_CARD, x, y, w, h)
        d.picon("moon", x + 52.0, y + 54.0, -1, 40.0)
        d.text_box(BOLD, 14.5, x + 92.0, y + 28.0, w - 120.0, 48.0, LEFT, BLACK, "Sleep timer")
        if self.eng.sleep_eoc >= 0:
            sub = "Stops at the end of this chapter"
        elif self.eng.sleep_at > 0:
            sub = f"Stops in {self.eng.sleep_mins_left()} min"
        else:
            sub = f"Pauses the {'episode' if self.eng.kind == 'podcasts' else 'book'}, then the slate sleeps"
        d.text_box(SANS, 10.0, x + 32.0, y + 84.0, w - 64.0, 38.0, LEFT, DARK, sub)
        bw = (w - 64.0 - 16.0) / 2.0
        bh = 74.0
        gy = y + 144.0
        for i, mins in enumerate(SL_MINS):
            col, row = i % 2, i // 2
            bx = x + 32.0 + col * (bw + 16.0)
            by = gy + row * (bh + 14.0)
            sel = (self.eng.sleep_mins == mins and ((mins == 0 and self.eng.sleep_at <= 0 and self.eng.sleep_eoc < 0) or
                                                    (mins > 0 and self.eng.sleep_at > 0) or
                                                    (mins < 0 and self.eng.sleep_eoc >= 0)))
            d.button(HOT_SL0 + i, bx, by, bw, bh, self._label(i), 1 if sel else 0)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK or e.hot < 0:
            self.app.pop()
            return
        if e.hot == HOT_SL_CARD:
            return
        if HOT_SL0 <= e.hot < HOT_SL0 + len(SL_MINS):
            i = e.hot - HOT_SL0
            self.eng.set_sleep(SL_MINS[i], self._label(i))
            self.app.pop()
            return
        self.app.pop()


# ---- Effects Overlay (name = "audiobook_effects") -------------------------------------------------------------------
class EffectsScreen(Screen):
    name = "audiobook_effects"
    seen_name = True

    def __init__(self, app: App, eng: AudioPlayerEngine):
        super().__init__(app)
        self.eng = eng

    def draw(self, d: Draw) -> None:
        dw, dh = slate.DW, slate.DH
        d.backdrop()
        w, h = min(660.0, dw - 2 * MARGIN), 340.0
        x, y = (dw - w) / 2.0, (dh - h) / 2.0
        d.card_frame(x, y, w, h)
        d.hot_plain(HOT_FX_CARD, x, y, w, h)
        d.text_box(BOLD, 14, x + 28, y + 24, w - 56, 44, LEFT, BLACK, "Effects")
        c = self.eng.conf
        ry = y + 92.0
        d.text_box(SEMI, 11, x + 28, ry, w - 160, 34, LEFT, BLACK, "Smart Speed")
        saved = self.eng.saved_total_fn() if self.eng.saved_total_fn else self.eng.saved_book_ms
        d.text_box(SANS, 9, x + 28, ry + 34, w - 160, 28, LEFT, DARK,
                   f"Shortens silences · {fmt_clock(saved)} saved" if saved > 1000 else "Shortens silences without distorting voices")
        d.switch_pill(x + w - 28 - 112, ry + 4, bool(c.smart))
        d.hot(HOT_FX_SMART, x + w - 28 - 120, ry, 128, 68, 30)
        ry += 96.0
        d.text_box(SEMI, 11, x + 28, ry, w - 160, 34, LEFT, BLACK, "Voice Boost")
        d.text_box(SANS, 9, x + 28, ry + 34, w - 160, 28, LEFT, DARK, "Evens out quiet and loud speakers")
        d.switch_pill(x + w - 28 - 112, ry + 4, bool(c.boost))
        d.hot(HOT_FX_BOOST, x + w - 28 - 120, ry, 128, 68, 30)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK or e.hot < 0:
            self.app.pop()
            return
        if e.hot == HOT_FX_CARD:
            return
        if e.hot == HOT_FX_SMART:
            self.eng.conf.smart = 0 if self.eng.conf.smart else 1
            self.eng.conf.save()
            self.eng.send_fx()
            self.app.redraw(RD_FAST)
        elif e.hot == HOT_FX_BOOST:
            self.eng.conf.boost = 0 if self.eng.conf.boost else 1
            self.eng.conf.save()
            self.eng.send_fx()
            self.app.redraw(RD_FAST)
        else:
            self.app.pop()


# ---- Contents & Bookmarks Screen (name = "audiobook_contents") ------------------------------------------------------
class ContentsBookmarksScreen(Screen):
    name = "audiobook_contents"
    seen_name = True

    def __init__(self, app: App, eng: AudioPlayerEngine):
        super().__init__(app)
        self.eng = eng
        self.tab = 0
        self.page = 0

    def enter(self) -> None:
        self.app.logm("open audiobook_contents")
        self.tab = 0 if self._has_tabs() else 1
        self.page = 0

    def _has_tabs(self) -> bool:
        b = self.eng.book
        if not b:
            return False
        return bool(b.get("chs")) or (self.eng.kind == "audiobooks" and len(b.get("files") or []) > 1)

    def draw(self, d: Draw) -> None:
        dw, dh = slate.DW, slate.DH
        d.clear(WHITE)
        tabs = self._has_tabs()
        if not tabs:
            self.tab = 1
        d.header("Bookmarks" if self.tab == 1 else "Chapters")
        y = HEADER_H + 14.0
        if tabs:
            d.segmented_pill(HOT_CT_TAB0, MARGIN, y, dw - 2 * MARGIN, 56, ["Chapters", "Bookmarks"], self.tab)
            y += 72.0
        b = self.eng.book or {}
        if self.tab == 0:
            rows = b.get("chs") or [[f[1] or f"Part {i+1}", f[2]] for i, f in enumerate(b.get("files") or [])]
        else:
            rows = list(reversed(self.eng.marks_list()))
        rh = 84.0 if self.tab == 1 else 68.0
        per = max(1, int((dh - 76.0 - y) / rh))
        np = max(1, (len(rows) + per - 1) // per)
        self.page = max(0, min(np - 1, self.page))
        i0 = self.page * per
        for k in range(per):
            if i0 + k >= len(rows):
                break
            r = rows[i0 + k]
            if self.tab == 0:
                nm, ms = str(r[0]), float(r[1] or 0)
                d.text_box(SEMI, 10.5, MARGIN, y, dw - 2 * MARGIN - 110, rh - 4, LEFT, BLACK,
                           self.app.fit_text(nm, SEMI, 10.5, dw - 2 * MARGIN - 110))
                d.text_box(SANS, 9.5, dw - MARGIN - 100, y, 100, rh - 4, RIGHT, DARK, fmt_clock(ms))
                d.hot(HOT_CT_ROW0 + i0 + k, MARGIN, y, dw - 2 * MARGIN, rh - 4, 10)
            else:
                ms = float(r[1] or 0)
                note, lbl = r[3], r[4]
                rw = dw - 2 * MARGIN - 64.0
                d.text_box(SEMI, 10.2, MARGIN, y + 6, rw, 34, LEFT, BLACK,
                           self.app.fit_text(f"{fmt_clock(ms)} · {lbl}", SEMI, 10.2, rw))
                if note:
                    d.text_box(SANS, 9.2, MARGIN, y + 40, rw, 34, LEFT, DARK, self.app.fit_text(note, SANS, 9.2, rw))
                d.hot(HOT_MK_ROW0 + i0 + k, MARGIN, y, rw, rh - 4, 10)
                d.text_box(SEMI, 13, dw - MARGIN - 56, y, 56, rh - 4, CENTRE, DARK, "×")
                d.hot(HOT_MK_DEL0 + i0 + k, dw - MARGIN - 60, y, 60, rh - 4, 12)
            d.hline(MARGIN, dw - MARGIN, y + rh - 2, 1.0, LIGHT)
            y += rh
        if not rows:
            d.text_box(SANS, 11, MARGIN, y + 60, dw - 2 * MARGIN, 48, CENTRE, GRAY,
                       "No bookmarks yet." if self.tab == 1 else "No chapters.")
        d.pager(dh - 76.0, self.page, np)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.hot in (HOT_CT_TAB0, HOT_CT_TAB0 + 1):
            self.tab = e.hot - HOT_CT_TAB0
            self.page = 0
            self.app.redraw(RD_FAST)
            return
        b = self.eng.book or {}
        if self.tab == 0 and HOT_CT_ROW0 <= e.hot < HOT_CT_ROW0 + 500:
            idx = e.hot - HOT_CT_ROW0
            chs = b.get("chs") or []
            if chs and idx < len(chs):
                self.eng.go(0, float(chs[idx][1]))
            else:
                self.eng.go(idx, 0.0)
            self.app.pop()
            return
        marks = list(reversed(self.eng.marks_list()))
        if self.tab == 1 and HOT_MK_ROW0 <= e.hot < HOT_MK_ROW0 + len(marks):
            r = marks[e.hot - HOT_MK_ROW0]
            self.eng.go(int(r[0] or 0), float(r[1] or 0))
            if self.eng.playing != 1:
                self.eng.pause(False)
            self.app.pop()
            return
        if self.tab == 1 and HOT_MK_DEL0 <= e.hot < HOT_MK_DEL0 + len(marks):
            rev_i = e.hot - HOT_MK_DEL0
            real_i = len(marks) - 1 - rev_i
            def do_del() -> None:
                all_m = self.eng.marks_list()
                if 0 <= real_i < len(all_m):
                    clip = all_m[real_i][5]
                    del all_m[real_i]
                    self.eng.marks_save(all_m)
                    if clip:
                        self.app.audio_clip_drop(self.eng.dir_name(), clip)
                self.app.redraw(RD_FAST)
            kit.Confirm.ask(self.app, e, "Delete this bookmark?", "Its note and clip go with it.", do_del)


# ---- AI Transcript Popup Card (name = "audiobook_ai") ---------------------------------------------------------------
class AiTranscriptCard(Screen):
    name = "audiobook_ai"
    seen_name = True
    ticks = True

    def __init__(self, app: App, eng: AudioPlayerEngine):
        super().__init__(app)
        self.eng = eng
        self.info: dict[str, Any] = {}
        self.tick_ms = 800

    def _key(self) -> str:
        b = self.eng.book or {}
        pfx = "podcast" if self.eng.kind == "podcasts" else "audiobook"
        return f"{pfx}:{b.get('id', '')}"

    def _files_arg(self) -> list[list[Any]]:
        b = self.eng.book or {}
        return [[str(f[0]), float(f[2] or 0) / 1000.0] for f in (b.get("files") or []) if f and f[0]]

    def enter(self) -> None:
        self.app.logm("open audiobook_ai")
        self.info = self.app.transcript_info(self._key())

    def tick(self) -> None:
        ni = self.app.transcript_info(self._key())
        if ni.get("state") != self.info.get("state") or ni.get("pct") != self.info.get("pct"):
            self.info = ni
            self.app.redraw(RD_FAST)

    def draw(self, d: Draw) -> None:
        dw, dh = slate.DW, slate.DH
        d.backdrop()
        w, h = min(680.0, dw - 2 * MARGIN), 500.0
        x, y = (dw - w) / 2.0, (dh - h) / 2.0
        d.card_frame(x, y, w, h)
        d.hot_plain(HOT_AI_CARD, x, y, w, h)
        st = int(self.info.get("state") or 0)   # 0 NONE, 1 RUN, 2 DONE, 3 ERR
        pct = int(self.info.get("pct") or 0)
        why = str(self.info.get("why") or "")
        chats = self.info.get("chats") or []
        d.text_box(BOLD, 14, x + 28, y + 22, w - 56, 44, LEFT, BLACK, "Transcript & Chat")
        cy = y + 76.0
        if st == 2:
            hw = (w - 56 - 14) / 2.0
            d.button(HOT_AI_READ, x + 28, cy, hw, 62, "Read transcript", 1)
            d.button(HOT_AI_REDO, x + 28 + hw + 14, cy, hw, 62, "Redo", 0)
        elif st == 1:
            d.text_box(SEMI, 10.5, x + 28, cy, w - 56, 36, LEFT, DARK, f"Transcribing… {pct}% {why}")
            d.progress_bar(x + 28, cy + 40, w - 56, 14, pct / 100.0)
        else:
            d.button(HOT_AI_TRANS, x + 28, cy, w - 56, 62, "Transcribe", 1)
            if st == 3 and why:
                d.text_box(SANS, 8.8, x + 28, cy + 64, w - 56, 26, LEFT, DARK, why)
        cy += 84.0
        d.hline(x + 28, x + w - 28, cy, 1.0, LIGHT)
        cy += 14.0
        d.text_box(SEMI, 9.5, x + 28, cy, 200, 38, LEFT, DARK, "CHATS")
        d.small_button(HOT_AI_NEW, x + w - 28 - 180, cy - 4, 180, 44, "+ New chat", 0)
        cy += 52.0
        for i, ch in enumerate(chats[:4]):
            d.text_box(SEMI, 10.5, x + 28, cy, w - 56, 52, LEFT, BLACK,
                       self.app.fit_text(ch.get("title") or "Chat", SEMI, 10.5, w - 56))
            d.hot(HOT_AI_CHAT0 + i, x + 20, cy, w - 40, 52, 10)
            d.hline(x + 28, x + w - 28, cy + 52, 1.0, LIGHT)
            cy += 56.0
        if not chats:
            d.text_box(SANS, 9.8, x + 28, cy + 16, w - 56, 36, CENTRE, GRAY, "No chats about this recording yet.")

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        h = e.hot
        if h == HOT_BACK or h < 0:
            self.app.pop()
            return
        if h == HOT_AI_CARD:
            return
        b = self.eng.book or {}
        kw = dict(
            key=self._key(), title=b.get("title") or "", author=b.get("author") or "",
            app=self.eng.kind, url=b.get("url") or "", files=self._files_arg(),
            secs=float(b.get("ms") or 0) / 1000.0,
        )
        if h == HOT_AI_TRANS:
            self.app.transcript_cmd("start", **kw)
            self.info = self.app.transcript_info(self._key())
            self.app.redraw(RD_FAST)
        elif h == HOT_AI_REDO:
            self.app.transcript_cmd("redo", **kw)
            self.info = self.app.transcript_info(self._key())
            self.app.redraw(RD_FAST)
        elif h == HOT_AI_NEW:
            self.app.pop()
            self.app.transcript_cmd("chat", **kw)
        elif h == HOT_AI_READ:
            self.app.replace_top(TranscriptReadScreen, self.eng, self.info.get("paper") or "", self.info.get("sents") or "")
        elif HOT_AI_CHAT0 <= h < HOT_AI_CHAT0 + len(self.info.get("chats") or []):
            ch = self.info["chats"][h - HOT_AI_CHAT0]
            self.app.pop()
            self.app.transcript_cmd("chat", chat_id=ch.get("id") or "", **kw)


# ---- Read-Along Transcript Viewer (name = "audiobook_transcript") ---------------------------------------------------
def _parse_transcript_sentences(paper_md: str, sents_tsv: str = "") -> list[tuple[float, float, str]]:
    """Parse sentences.tsv (exact START\\tEND\\tTEXT per line), falling back to paper.md paragraphs.
    Returns (start_s, end_s, text) tuples so split sentences can turn pages mid-sentence accurately."""
    sents: list[tuple[float, float, str]] = []
    if sents_tsv:
        for ln in sents_tsv.splitlines():
            f = ln.split("\t")
            if len(f) >= 3 and f[2].strip():
                try:
                    t0 = float(f[0])
                    t1 = float(f[1])
                    txt = f[2].strip()
                    if t1 <= t0:
                        t1 = t0 + max(1.5, len(txt) / 14.0)
                    sents.append((t0, t1, txt))
                except ValueError:
                    pass
        if sents:
            return sents
    raw: list[tuple[float, str]] = []
    for para in paper_md.splitlines():
        para = para.strip()
        if not para.startswith("["):
            continue
        m = re.match(r"^\[(\d+):(\d{2})(?::(\d{2}))?\]\s*(.*)$", para, re.S)
        if not m:
            continue
        if m.group(3) is not None:
            t0 = int(m.group(1)) * 3600 + int(m.group(2)) * 60 + int(m.group(3))
        else:
            t0 = int(m.group(1)) * 60 + int(m.group(2))
        body = " ".join(m.group(4).split())
        parts = [p.strip() for p in re.split(r"(?<=[.!?])\s+", body) if p.strip()]
        for idx, p in enumerate(parts):
            raw.append((float(t0) + idx * 4.0, p))
    for i, (t0, txt) in enumerate(raw):
        est = max(1.5, len(txt) / 14.0)
        if i + 1 < len(raw) and raw[i + 1][0] > t0:
            t1 = min(raw[i + 1][0], t0 + max(est, 4.0))
        else:
            t1 = t0 + est
        sents.append((t0, t1, txt))
    return sents


class TranscriptReadScreen(Screen):
    name = "audiobook_transcript"
    seen_name = True

    def __init__(self, app: App, eng: AudioPlayerEngine, paper_md: str, sents_tsv: str = ""):
        super().__init__(app)
        self.eng = eng
        self.sents = _parse_transcript_sentences(paper_md, sents_tsv)
        self.page = 0

    def enter(self) -> None:
        self.app.logm("open audiobook_transcript")

    def _per(self) -> int:
        return 8

    def draw(self, d: Draw) -> None:
        dw, dh = slate.DW, slate.DH
        d.clear(WHITE)
        d.header("Transcript")
        # Top-bar mini ⏯ (HOT_MINI_PLAY = 61)
        px, py = dw - MARGIN - 160.0, 14.0
        d.small_button(HOT_MINI_PLAY, px, py, 64.0, HEADER_H - 28.0, "❚❚" if self.eng.playing == 1 else "▶", 1)

        per = self._per()
        np = max(1, (len(self.sents) + per - 1) // per)
        self.page = max(0, min(np - 1, self.page))
        i0 = self.page * per
        y = HEADER_H + 18.0
        rh = 72.0
        cur_s = self.eng.pos_ms / 1000.0
        for k in range(per):
            if i0 + k >= len(self.sents):
                break
            st, _en, txt = self.sents[i0 + k]
            active = abs(cur_s - st) < 3.5 and self.eng.playing == 1
            d.text_box(SANS, 8.8, MARGIN, y + 6, 76, 30, LEFT, DARK, fmt_clock(st * 1000.0))
            d.text_wrap(SEMI if active else SERIF, 10.0, MARGIN + 82, y + 4, dw - 2 * MARGIN - 82, 2, 0, LEFT, BLACK, txt)
            if active:
                d.hline(MARGIN + 82, dw - MARGIN, y + rh - 10, 2.5, BLACK)
            d.hot_plain(HOT_TR_SENT0 + i0 + k, MARGIN, y, dw - 2 * MARGIN, rh - 4)
            d.hline(MARGIN, dw - MARGIN, y + rh - 2, 1.0, PALE)
            y += rh
        d.pager(dh - 76.0, self.page, np)

    def event(self, e: Ev) -> None:
        per = self._per()
        np = max(1, (len(self.sents) + per - 1) // per)
        res = pager_event(e, self.page, np, PG_WRAP | PG_POP)
        if res is not None:
            if res == -1:
                self.app.pop()
            else:
                self.page = res
                self.app.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.hot == HOT_MINI_PLAY:
            self.eng.toggle(tap_click=True)
            self.app.redraw(RD_FAST)
            return
        if HOT_TR_SENT0 <= e.hot < HOT_TR_SENT0 + len(self.sents):
            st, _en, _txt = self.sents[e.hot - HOT_TR_SENT0]
            self.app.logm(f"audiobooks: the transcript: from {int(round(st))} s")
            self.eng.go_global_s(st, keep_ret=True)
            self.app.redraw(RD_FAST)


# ---- Main Audio Player Screen (name = "audiobook") ------------------------------------------------------------------
class PlayerScreen(Screen):
    name = "audiobook"
    seen_name = True
    ticks = True

    def __init__(self, app: App, eng: AudioPlayerEngine):
        super().__init__(app)
        self.eng = eng
        self.tick_ms = 800
        self.transcript_on = False   # False: Title view (default); True: live underlined Transcript window
        self._book_id = ""
        self._tinfo: dict[str, Any] = {}
        self._sents: list[tuple[float, float, str]] = []
        self._follow_live = True
        self._tr_page = 0
        # Fixed-page transcript cache (Journal-style: steady uniform SERIF text, zero window refresh on sentence change!)
        self._tr_layout_key: tuple[str, int, int, int] | None = None
        # Each segment: (ry, sx0, sx1, txt_s, sent_idx, seg_ts, word_spans: [(wx0, wx1, word_ts), ...])
        self._tr_pages: list[list[tuple[float, float, float, str, int, float, list[tuple[float, float, float]]]]] = []
        self._tr_sent_page: dict[int, int] = {}
        self._tr_sent_spans: dict[int, list[tuple[int, float]]] = {}   # sent_idx -> [(page_idx, char_frac_start), ...]
        self._tr_sent_uls: dict[int, dict[int, list[tuple[float, float, float]]]] = {}   # sent_idx -> {pg: [(x0, x1, uy)]}
        self._tr_laid_next = 0
        self._tr_cur_y = 0.0
        self._tr_cur_x = 0.0
        self._tr_para_chars = 0
        self._tr_prev_end = -1e9
        self._tr_lh = 30.0
        self._tr_ul_off = 25.0
        self._tr_box = (448.0, 102.0, 546.0, 394.0)
        self._shown_sent = -1
        self._shown_pg = -1
        self._shown_sec = -1
        self._sent_hits: list[tuple[float, list[tuple[float, float, float]], float]] = []

    def _load_tr_vis_map(self) -> dict[str, int]:
        try:
            raw = self.app.audio_store_get("podcasts", "transcript_vis.json").strip()
            if raw:
                obj = json.loads(raw)
                if isinstance(obj, dict):
                    return {str(k): (1 if v else 0) for k, v in obj.items()}
        except Exception:
            pass
        return {}

    def _save_tr_vis(self, key: str, on: bool) -> None:
        if not key:
            return
        try:
            mp = self._load_tr_vis_map()
            mp[key] = 1 if on else 0
            # Keep map compact (most recent 256 items)
            if len(mp) > 256:
                for k in list(mp.keys())[:-256]:
                    del mp[k]
            self.app.audio_store_set("podcasts", "transcript_vis.json", json.dumps(mp, separators=(",", ":")))
        except Exception:
            pass

    def _tkey(self) -> str:
        b = self.eng.book or {}
        pfx = "podcast" if self.eng.kind == "podcasts" else "audiobook"
        return f"{pfx}:{b.get('id', '')}"

    def _files_arg(self) -> list[list[Any]]:
        b = self.eng.book or {}
        return [[str(f[0]), float(f[2] or 0) / 1000.0] for f in (b.get("files") or []) if f and f[0]]

    def _reset_tr_layout(self) -> None:
        self._tr_layout_key = None
        self._tr_pages = []
        self._tr_sent_page = {}
        self._tr_sent_spans = {}
        self._tr_sent_uls = {}
        self._tr_laid_next = 0
        self._tr_cur_y = 0.0
        self._tr_cur_x = 0.0
        self._tr_para_chars = 0
        self._tr_prev_end = -1e9
        self._tr_page = 0
        self._shown_sent = -1
        self._shown_pg = -1

    def _sync_book_data(self, force: bool = False) -> None:
        b = self.eng.book or {}
        bid = str(b.get("id") or "")
        if not force and bid == self._book_id:
            return
        changed_book = (bid != self._book_id)
        self._book_id = bid
        self._follow_live = True
        self._reset_tr_layout()
        if bid and changed_book:
            self.transcript_on = bool(self._load_tr_vis_map().get(self._tkey(), 0))
        self._tinfo = self.app.transcript_info(self._tkey()) if bid else {}
        if int(self._tinfo.get("state") or 0) == 2:
            self._sents = _parse_transcript_sentences(
                self._tinfo.get("paper") or "", self._tinfo.get("sents") or ""
            )
        else:
            self._sents = []

    def _ensure_tr_pages(self, want_sent: int, pw: float, ph: float, want_page: int = -1) -> None:
        """Lazily lay out fixed Journal-style transcript pages in uniform SERIF so text NEVER shifts when
        the sentence underline moves! Only computes pages up to want_sent / want_page (+1 page buffer)."""
        if not self._sents:
            return
        pt = 8.4
        key = (self._book_id, len(self._sents), int(round(pw)), int(round(ph)))
        if self._tr_layout_key != key:
            self._reset_tr_layout()
            self._tr_layout_key = key
            lh_base = self.app.line_h(SERIF, pt)
            self._tr_lh = lh_base + 6.0
            self._tr_ul_off = lh_base - 1.5
            self._tr_pages = [[]]

        lh = self._tr_lh
        ul_off = self._tr_ul_off
        para_gap = 10.0
        n_sents = len(self._sents)
        if want_sent >= n_sents:
            want_sent = n_sents - 1

        # Extend layout in compact chunks until both want_sent and want_page (+1) are laid out
        while self._tr_laid_next < n_sents:
            done_sent = (want_sent < 0 or want_sent < self._tr_laid_next)
            done_page = (want_page < 0 or len(self._tr_pages) > want_page + 1)
            if done_sent and done_page and len(self._tr_pages) >= 1 and self._tr_laid_next > 0:
                break
            chunk_end = min(n_sents, self._tr_laid_next + 40)
            uniq: dict[str, None] = {" ": None}
            chunk_ws: list[tuple[int, float, float, list[str]]] = []
            for idx in range(self._tr_laid_next, chunk_end):
                ts, te, txt = self._sents[idx]
                ws = txt.split()
                if ws:
                    chunk_ws.append((idx, ts, te, ws))
                    for wd in ws:
                        uniq[wd] = None
            wlist = list(uniq.keys())
            wm = dict(zip(wlist, self.app.text_w_many([(SERIF, pt, wd) for wd in wlist])))
            sp = wm.get(" ", 6.0)

            for idx, ts, te, ws in chunk_ws:
                # Flow sentences continuously into natural book-like paragraphs; only start a new paragraph
                # on a genuine silence gap (>2.5 s after previous sentence ENDED) or after ~520 chars of prose!
                silence_gap = (self._tr_prev_end > -1e8 and (ts - self._tr_prev_end) > 2.5)
                if self._tr_para_chars > 0 and (silence_gap or self._tr_para_chars >= 520):
                    self._tr_cur_y += lh + para_gap
                    self._tr_cur_x = 0.0
                    self._tr_para_chars = 0
                    if self._tr_cur_y + lh > ph + 1.0:
                        self._tr_pages.append([])
                        self._tr_cur_y = 0.0

                total_wt = float(sum(len(w) + 1 for w in ws)) or 1.0
                dur = max(0.5, te - ts)
                if idx + 1 < n_sents:
                    nxt_ts = self._sents[idx + 1][0]
                    if nxt_ts > ts and ts + dur > nxt_ts:
                        dur = max(0.5, nxt_ts - ts)

                seg_words: list[str] = []
                seg_wspans: list[tuple[float, float, float]] = []
                seg_x0 = self._tr_cur_x
                seg_w = 0.0
                seg_wt_before = 0.0
                done_wt = 0.0
                self._tr_sent_page[idx] = len(self._tr_pages) - 1
                spans = self._tr_sent_spans.setdefault(idx, [])
                uls_by_pg = self._tr_sent_uls.setdefault(idx, {})

                def flush_seg() -> None:
                    nonlocal seg_words, seg_wspans, seg_x0, seg_w
                    if not seg_words:
                        return
                    pg_i = len(self._tr_pages) - 1
                    frac = seg_wt_before / total_wt
                    if not spans:
                        self._tr_sent_page[idx] = pg_i
                        spans.append((pg_i, 0.0))
                    elif spans[-1][0] != pg_i:
                        spans.append((pg_i, frac))
                    seg_ts = ts if pg_i == spans[0][0] else (ts + dur * frac)
                    txt_s = " ".join(seg_words)
                    self._tr_pages[pg_i].append((self._tr_cur_y, seg_x0, seg_x0 + seg_w, txt_s, idx, seg_ts, seg_wspans))
                    uls_by_pg.setdefault(pg_i, []).append((seg_x0, seg_x0 + seg_w, self._tr_cur_y + ul_off))
                    self._tr_cur_x = seg_x0 + seg_w
                    seg_words = []
                    seg_wspans = []
                    seg_w = 0.0

                def new_line() -> None:
                    self._tr_cur_y += lh
                    self._tr_cur_x = 0.0
                    if self._tr_cur_y + lh > ph + 1.0:
                        self._tr_pages.append([])
                        self._tr_cur_y = 0.0

                for wd in ws:
                    ww = wm.get(wd, 20.0)
                    w_ts = ts + dur * (done_wt / total_wt)
                    need_sp = sp if (self._tr_cur_x > 0.0 or seg_words) else 0.0
                    if seg_words and seg_x0 + seg_w + need_sp + ww > pw:
                        flush_seg()
                        new_line()
                        seg_wt_before = done_wt
                        seg_x0 = 0.0
                        seg_words = [wd]
                        seg_wspans = [(0.0, ww, w_ts)]
                        seg_w = ww
                    elif not seg_words and self._tr_cur_x > 0.0 and self._tr_cur_x + need_sp + ww > pw:
                        new_line()
                        seg_wt_before = done_wt
                        seg_x0 = 0.0
                        seg_words = [wd]
                        seg_wspans = [(0.0, ww, w_ts)]
                        seg_w = ww
                    else:
                        if not seg_words:
                            if self._tr_cur_y + lh > ph + 1.0:
                                self._tr_pages.append([])
                                self._tr_cur_y = 0.0
                                self._tr_cur_x = 0.0
                            seg_wt_before = done_wt
                            seg_x0 = self._tr_cur_x + (sp if self._tr_cur_x > 0.0 else 0.0)
                            seg_words = [wd]
                            seg_wspans = [(seg_x0, seg_x0 + ww, w_ts)]
                            seg_w = ww
                        else:
                            wx0 = seg_x0 + seg_w + sp
                            seg_words.append(wd)
                            seg_wspans.append((wx0, wx0 + ww, w_ts))
                            seg_w += sp + ww
                    done_wt += len(wd) + 1
                flush_seg()
                self._tr_para_chars += int(total_wt)
                self._tr_prev_end = max(te, ts)
            self._tr_laid_next = chunk_end

    def _target_page_for_sent(self, idx: int, cur_s: float) -> int:
        """Return which fixed page should be shown for sentence IDX at playback time CUR_S.
        If sentence IDX spans across a page break, flips cleanly to the next page MID-SENTENCE
        right as playback reaches the first word on that next page (matching Journal's page-turn feel)."""
        if idx < 0 or idx >= len(self._sents):
            return 0
        spans = self._tr_sent_spans.get(idx)
        if not spans:
            return self._tr_sent_page.get(idx, 0)
        if len(spans) == 1:
            return spans[0][0]
        ts, te, _txt = self._sents[idx]
        dur = max(0.5, te - ts)
        if idx + 1 < len(self._sents):
            nxt_ts = self._sents[idx + 1][0]
            if nxt_ts > ts and ts + dur > nxt_ts:
                dur = max(0.5, nxt_ts - ts)
        pg = spans[0][0]
        for sp_pg, sp_frac in spans[1:]:
            lead = min(0.45, dur * sp_frac * 0.5)
            if cur_s + lead >= ts + dur * sp_frac:
                pg = sp_pg
            else:
                break
        return pg

    def _active_sent_idx(self) -> int:
        if not self._sents:
            return -1
        cur_s = self.eng.total_elapsed_ms() / 1000.0
        # Binary search last sentence with start <= cur_s
        lo, hi = 0, len(self._sents) - 1
        ans = 0
        while lo <= hi:
            mid = (lo + hi) >> 1
            if self._sents[mid][0] <= cur_s + 0.15:
                ans = mid
                lo = mid + 1
            else:
                hi = mid - 1
        return ans

    def enter(self) -> None:
        self.app.logm("open audiobook")
        self.eng.player_open = True
        self.eng.on_change = self._changed
        self.eng.on_pos = self._on_pos
        self._sync_book_data(force=True)
        self.eng._publish_now()
        self._update_standby()
        if os.environ.get("CYBERSLATE_AB_RET"):
            self.eng.ret_file = 0
            self.eng.ret_ms = float(os.environ["CYBERSLATE_AB_RET"]) * 1000.0
            self.eng.ret_kept = bool(os.environ.get("CYBERSLATE_AB_KEPT"))
            self.eng.ret_landed = time.monotonic()

    def resume(self) -> None:
        self.eng.player_open = True
        self.eng.on_change = self._changed
        self.eng.on_pos = self._on_pos
        self._sync_book_data(force=True)
        self.eng._publish_now()

    def leave(self) -> None:
        self.eng.player_open = False
        if self.eng.pos_ms > 0:
            self.eng.save_place()
        if self.eng.on_pos is self._on_pos:
            self.eng.on_pos = None
        self.eng._publish_now()
        self.app.standby_face(None)

    def _changed(self) -> None:
        self._sync_book_data(force=False)
        self._update_standby()
        if self.app.top() is self:
            self.app.redraw(RD_FAST)

    def _on_pos(self) -> None:
        """Journal-style zero-flash live updates:
        - Same fixed transcript page: moves ONLY the thin underline strip(s) in fast DU (ZERO window refresh!).
        - Next fixed transcript page: flips ONLY the transcript window in GL16 (clean page turn!).
        - Bottom timeline: ticks ONLY the slim timeline strip in DU once per second."""
        self._update_standby()
        if self.app.top() is not self:
            return
        dw, dh = slate.DW, slate.DH
        sec = int(self.eng.pos_ms / 1000.0)
        tl_dirty = (sec != self._shown_sec)

        rx, py, rw, ph = self._tr_box
        px, py_in, pw, ph_in = rx + 18.0, py + 12.0, rw - 36.0, ph - 24.0
        ul_rects: list[tuple[float, float, float, float]] = []
        page_flipped = False

        if self.transcript_on and self._sents:
            cur_s = self.eng.total_elapsed_ms() / 1000.0
            cur_i = self._active_sent_idx()
            self._ensure_tr_pages(cur_i, pw, ph_in)
            cur_pg = self._target_page_for_sent(cur_i, cur_s)
            old_sent = self._shown_sent
            old_pg = self._shown_pg
            if self._follow_live and cur_pg != old_pg:
                # Page turn — fires cleanly even MID-SENTENCE when a sentence wraps onto the next page!
                self._tr_page = cur_pg
                page_flipped = True
            elif cur_i != old_sent and self._tr_page == old_pg:
                # Same fixed page: ONLY erase old sentence underline + draw new sentence underline!
                for si in (old_sent, cur_i):
                    if si >= 0:
                        for sx0, sx1, uy in self._tr_sent_uls.get(si, {}).get(self._tr_page, ()):
                            ul_rects.append((px + sx0 - 2.0, py_in + uy - 3.0, (sx1 - sx0) + 4.0, 9.0))

        if not tl_dirty and not ul_rects and not page_flipped:
            return
        self.app.redraw(RD_QUIET)
        if page_flipped:
            self.app.update(rx, py, rw, ph, "GL16")
        else:
            for ux, uy, uw, uh in ul_rects:
                self.app.update(ux, uy, uw, uh, "DU")
        if tl_dirty:
            tl_y = dh - 134.0
            self.app.update(MARGIN, tl_y - 24.0, dw - 2 * MARGIN, 48.0, "DU")

    def _update_standby(self) -> None:
        b = self.eng.book
        if not b:
            self.app.standby_face(None)
            return
        def draw_sb(d: Draw) -> None:
            dw = slate.DW
            d.clear(WHITE)
            cov = b.get("cover_big") or b.get("cover") or ""
            if cov:
                d.image(cov, (dw - 300) / 2, 40, 300, 300, 4, None)
            d.text_box(BOLD, 15, MARGIN, 360, dw - 2 * MARGIN, 50, CENTRE, BLACK,
                       self.app.fit_text(b.get("title") or "", BOLD, 15, dw - 2 * MARGIN))
            d.text_box(SANS, 10.5, MARGIN, 416, dw - 2 * MARGIN, 38, CENTRE, DARK,
                       f"{'Playing' if self.eng.playing == 1 else 'Paused'} · {fmt_clock(self.eng.pos_ms)}")
        self.app.standby_face(
            draw_sb,
            look=self.eng.playing * 10000 + int(self.eng.pos_ms / 10000),
            back_s=self.eng.conf.back_s, fwd_s=self.eng.conf.fwd_s,
        )

    def tick(self) -> None:
        self.eng.tick_sleep()
        # Poll transcription progress when running
        if int(self._tinfo.get("state") or 0) == 1:
            ni = self.app.transcript_info(self._tkey())
            if ni.get("state") != self._tinfo.get("state") or ni.get("pct") != self._tinfo.get("pct"):
                self._tinfo = ni
                if int(ni.get("state") or 0) == 2:
                    self._sents = _parse_transcript_sentences(ni.get("paper") or "", ni.get("sents") or "")
                    self._reset_tr_layout()
                if self.app.top() is self:
                    self.app.redraw(RD_FAST)

    def _draw_live_transcript(self, d: Draw, x: float, y: float, w: float, h: float) -> None:
        """Journal-style fixed-page live transcript: uniform SERIF text stays static while ONLY the
        sentence underline moves in fast DU; flips cleanly to the next page when the sentence crosses."""
        self._tr_box = (x, y, w, h)
        self._sent_hits = []
        d.round_rect(x, y, w, h, 14.0, WHITE)
        d.round_frame(x, y, w, h, 14.0, 1.5, LIGHT)

        st = int(self._tinfo.get("state") or 0)
        pct = int(self._tinfo.get("pct") or 0)
        why = str(self._tinfo.get("why") or "")

        if st == 1:
            d.text_box(SEMI, 10.5, x + 24, y + h / 2 - 36, w - 48, 34, CENTRE, BLACK, f"Transcribing… {pct}%")
            d.progress_bar(x + 48, y + h / 2 + 8, w - 96, 14.0, max(0.0, min(1.0, pct / 100.0)))
            if why:
                d.text_box(SANS, 8.5, x + 24, y + h / 2 + 30, w - 48, 26, CENTRE, DARK, why)
            return

        if not self._sents:
            d.text_box(SEMI, 10.5, x + 20, y + h / 2 - 64, w - 40, 34, CENTRE, DARK,
                       "Live transcript")
            d.text_box(SANS, 8.2, x + 20, y + h / 2 - 30, w - 40, 26, CENTRE, GRAY,
                       "Underlines as it plays · tap any line to jump")
            bw = 230.0
            d.button(HOT_PANE_TRANS, x + (w - bw) / 2.0, y + h / 2 + 12, bw, 56.0, "Transcribe", 1)
            if st == 3 and why:
                d.text_box(SANS, 8.2, x + 20, y + h - 38, w - 40, 26, CENTRE, DARK,
                           self.app.fit_text(why, SANS, 8.2, w - 40))
            return

        px, py = x + 18.0, y + 12.0
        pw, ph = w - 36.0, h - 24.0
        pt = 8.4
        cur_s = self.eng.total_elapsed_ms() / 1000.0
        cur_i = self._active_sent_idx()
        self._ensure_tr_pages(cur_i, pw, ph, want_page=self._tr_page)

        if self._follow_live:
            self._tr_page = self._target_page_for_sent(cur_i, cur_s)
        self._tr_page = max(0, min(len(self._tr_pages) - 1, self._tr_page))
        self._shown_sent = cur_i
        self._shown_pg = self._tr_page

        lh = self._tr_lh
        ul_off = self._tr_ul_off
        with d.clip(px - 2.0, py - 2.0, pw + 4.0, ph + 4.0):
            for ry, sx0, sx1, txt, idx, ts, wspans in self._tr_pages[self._tr_page]:
                sy = py + ry
                # Uniform SERIF BLACK text across all sentences -> zero reflow when underline moves!
                d.text(SERIF, pt, px + sx0, sy, BLACK, txt)
                if idx == cur_i:
                    d.hline(px + sx0, px + sx1, sy + ul_off, 2.5, BLACK)
                if len(self._sent_hits) < 95:
                    slot = len(self._sent_hits)
                    self._sent_hits.append((px, wspans, ts))
                    d.hot_plain(HOT_PANE_SENT0 + slot, px + sx0, sy, max(24.0, sx1 - sx0), lh)

        if not self._follow_live:
            d.small_button(HOT_PANE_LIVE, x + w - 96.0, y + h - 42.0, 82.0, 32.0, "Live", 1)

    def _draw_notes_pane(self, d: Draw, x: float, y: float, w: float, h: float) -> None:
        """Scrollable Show notes / Book details window on the right (swipe up/down to scroll)."""
        d.round_rect(x, y, w, h, 14.0, WHITE)
        d.round_frame(x, y, w, h, 14.0, 1.5, LIGHT)
        px, py = x + 18.0, y + 14.0
        pw, ph = w - 36.0, h - 28.0
        txt = self._notes_text or "No show notes for this episode."
        self._notes_h = self.app.rich_h(pw, txt, 9.5, 1)
        self._notes_y = max(0.0, min(max(0.0, self._notes_h - ph), self._notes_y))
        with d.clip(px, py, pw, ph):
            d.rich(px, py, pw, txt, pt=9.5, y0=self._notes_y, y1=self._notes_y + ph, style=1)

    def _draw_artwork_info_pane(self, d: Draw, x: float, y: float, w: float, h: float, b: dict[str, Any]) -> None:
        """Serene Artwork-mode right pane showing full title, show/author, chapter & return chip."""
        cy = y + 18.0
        end_y = d.text_wrap(BOLD, 14.5, x + 6.0, cy, w - 12.0, 4, 0, LEFT, BLACK, b.get("title") or "")
        cy = max(cy + 48.0, end_y + 10.0)
        if b.get("author"):
            d.text_box(SEMI, 10.5, x + 6.0, cy, w - 12.0, 34.0, LEFT, DARK,
                       self.app.fit_text(b["author"], SEMI, 10.5, w - 12.0))
            cy += 40.0
        chs = b.get("chs") or []
        if chs:
            cur_ch = ""
            for nm, st_ms in chs:
                if float(st_ms or 0) <= self.eng.pos_ms + 500:
                    cur_ch = str(nm)
            if cur_ch:
                d.text_box(SANS, 9.5, x + 6.0, cy, w - 12.0, 30.0, LEFT, GRAY,
                           self.app.fit_text(cur_ch, SANS, 9.5, w - 12.0))
                cy += 36.0
        if self.eng.note and time.monotonic() < self.eng.note_until:
            d.text_box(SEMI, 9.5, x + 6.0, cy + 8.0, w - 12.0, 34.0, LEFT, DARK,
                       self.app.fit_text(self.eng.note, SEMI, 9.5, w - 12.0))
            cy += 44.0
        if self.eng.ret_file >= 0:
            d.small_button(HOT_RET, x + 6.0, cy + 12.0, 240.0, 46.0, f"‹ Back to {fmt_clock(self.eng.ret_ms)}", 0)

    def draw(self, d: Draw) -> None:
        self._sync_book_data(force=False)
        dw, dh = slate.DW, slate.DH
        d.clear(WHITE)
        b = self.eng.book or {}
        d.header("Audio")

        # Top bar: ‹ Audio          (Transcript)  (💬 Chat)  (Genie) (Status)
        ch_btn = HEADER_H - 32.0
        cy_btn = 16.0
        cw_chat = 118.0
        cx_chat = dw - MARGIN - slate.STATUS_W - 12.0 - 58.0 - 16.0 - cw_chat
        d.round_rect(cx_chat, cy_btn, cw_chat, ch_btn, ch_btn / 2.0, WHITE)
        d.round_frame(cx_chat, cy_btn, cw_chat, ch_btn, ch_btn / 2.0, 2.5, BLACK)
        d.glyph("agent", cx_chat + 28.0, cy_btn + ch_btn / 2.0, 26.0, BLACK)
        d.text_box(SEMI, 10.0, cx_chat + 46.0, cy_btn, cw_chat - 54.0, ch_btn, LEFT, BLACK, "Chat")
        d.hot(HOT_AI, cx_chat, cy_btn, cw_chat, ch_btn, ch_btn / 2.0)

        # Single crisp Transcript toggle pill right beside Chat (dynamically sized -> ZERO ellipsis!)
        cw_tr = max(176.0, self.app.text_w(SEMI, 10.0, "Transcript") + 44.0)
        cx_tr = cx_chat - 14.0 - cw_tr
        d.round_rect(cx_tr, cy_btn, cw_tr, ch_btn, ch_btn / 2.0, BLACK if self.transcript_on else WHITE)
        d.round_frame(cx_tr, cy_btn, cw_tr, ch_btn, ch_btn / 2.0, 2.5, BLACK)
        d.text_box(SEMI, 10.0, cx_tr + 8.0, cy_btn, cw_tr - 16.0, ch_btn, CENTRE,
                   WHITE if self.transcript_on else BLACK, "Transcript")
        d.hot(HOT_PANE_TAB0, cx_tr, cy_btn, cw_tr, ch_btn, ch_btn / 2.0)

        # ---- Upper Split Stage: [Full-Height Large Artwork]  |  [Title (default) OR Full-Height Live Transcript] ----
        top_y = HEADER_H + 14.0
        ctrl_ry = dh - 216.0          # 542 on 758h
        stage_bot = ctrl_ry - 46.0    # 496 on 758h

        lx = MARGIN
        cov_h = stage_bot - top_y     # 394 du full-height large artwork!
        lw = min(382.0, cov_h)
        cov = b.get("cover_big") or b.get("cover") or ""
        if cov:
            d.image(cov, lx, top_y, lw, cov_h, 4, None)
        else:
            d.round_rect(lx + 4, top_y + 5, lw, cov_h, 14, LIGHT)
            d.round_rect(lx, top_y, lw, cov_h, 14, WHITE)
            d.round_frame(lx, top_y, lw, cov_h, 14, 2.0, BLACK)
            d.text_wrap(SERIF_B, 13.0, lx + 20, top_y + 56, lw - 40, 5, 0, CENTRE, BLACK, b.get("title") or "")

        # Subtle vertical divider
        d.line(lx + lw + 18.0, top_y + 4.0, lx + lw + 18.0, stage_bot - 4.0, 1.2, LIGHT)

        # Right Column: full 394-du height for Title (default) or Journal-style Fixed-Page Live Transcript!
        rx = lx + lw + 36.0
        rw = dw - MARGIN - rx
        py = top_y
        ph = stage_bot - py
        if self.transcript_on:
            self._draw_live_transcript(d, rx, py, rw, ph)
        else:
            self._draw_artwork_info_pane(d, rx, py, rw, ph, b)

        # ---- Unified Controls Strip: (chapters) (bookmark+) [notes] (volume) (speed) (fx) (sleep) ----
        avail_w = dw - 2 * MARGIN
        has_notes = bool(self.eng.on_notes)
        vol_w = (232.0 if has_notes else 250.0) if avail_w >= 900 else 184.0
        spd_w = 190.0
        fx_w = 90.0
        ic_w = 52.0
        n_items = 7 if has_notes else 6
        used_w = ic_w * (4 if has_notes else 3) + vol_w + spd_w + fx_w
        gap = max(10.0, (avail_w - used_w) / (n_items - 1))
        cx = MARGIN
        d.picon("contents", cx + ic_w / 2.0, ctrl_ry, HOT_CONTENTS)
        cx += ic_w + gap
        d.picon("bookmark", cx + ic_w / 2.0, ctrl_ry, HOT_MARK)
        cx += ic_w + gap
        if has_notes:
            # Crisp vector show-notes page icon right next to Bookmark (opens full-screen PodcastNotesScreen!)
            nx, ny = cx + ic_w / 2.0, ctrl_ry
            d.round_frame(nx - 17.0, ny - 21.0, 34.0, 42.0, 5.0, 2.6, BLACK)
            for dy in (-10.0, -2.0, 6.0):
                d.line(nx - 9.0, ny + dy, nx + 9.0, ny + dy, 2.4, BLACK)
            d.line(nx - 9.0, ny + 14.0, nx + 2.0, ny + 14.0, 2.4, BLACK)
            d.hot(HOT_NOTES, cx - 10.0, ctrl_ry - 34.0, ic_w + 20.0, 68.0, 14.0)
            cx += ic_w + gap
        d.pvolume(cx, ctrl_ry, vol_w, self.eng.conf.vol, HOT_VOLDOWN, HOT_VOLUP)
        cx += vol_w + gap
        d.pspeed(cx, ctrl_ry, self.eng.conf.rate, HOT_SLOWER, HOT_FASTER)
        cx += spd_w + gap
        d.small_button(HOT_FX, cx, ctrl_ry - 28.0, fx_w, 56.0, "FX",
                       1 if (self.eng.conf.smart or self.eng.conf.boost) else 0)
        cx += fx_w + gap
        mx = min(dw - MARGIN - 26.0, cx + ic_w / 2.0)
        d.picon("moon", mx, ctrl_ry, HOT_SLEEP, 34.0)
        if self.eng.sleep_at > 0:
            d.text_box(BOLD, 9.0, mx - 26.0, ctrl_ry + 16.0, 52.0, 24.0, CENTRE, BLACK, str(self.eng.sleep_mins_left()))

        # ---- Full-Width Player Timeline RIGHT ABOVE Bottom Buttons:  20:21 <---|----------> 1:10:23 ----
        self._shown_sec = int(self.eng.pos_ms / 1000.0)
        tl_y = dh - 134.0   # 624 on 758h (cleanly above the 86 du bottom dock at y = 672!)
        d.hline(MARGIN, dw - MARGIN, tl_y - 36.0, 1.0, PALE)
        dur = self.eng.file_ms or self.eng.total_ms or 600000.0
        frac = max(0.0, min(1.0, self.eng.pos_ms / max(1.0, dur)))
        lbl_w = 124.0
        tx0 = MARGIN + lbl_w + 10.0
        tw = dw - MARGIN - lbl_w - 10.0 - tx0
        d.text_box(SEMI, 9.8, MARGIN, tl_y - 18.0, lbl_w, 36.0, LEFT, BLACK, fmt_clock(self.eng.pos_ms))
        d.text_box(SEMI, 9.8, dw - MARGIN - lbl_w, tl_y - 18.0, lbl_w, 36.0, RIGHT, DARK, fmt_clock(dur))
        # Clean full-pill progress bar (========-------): fills monotonically left-to-right
        # with NO moving O knob, eliminating e-ink DU ghosting trails completely!
        bar_h = 14.0
        bar_y = tl_y - bar_h / 2.0
        d.round_rect(tx0, bar_y, tw, bar_h, 7.0, WHITE)
        if frac > 0.0:
            fw = max(5.0, min(tw, tw * frac))
            with d.clip(tx0, bar_y, fw, bar_h):
                d.round_rect(tx0, bar_y, tw, bar_h, 7.0, BLACK)
        d.round_frame(tx0, bar_y, tw, bar_h, 7.0, 2.0, BLACK)
        for _nm, ch_ms in (b.get("chs") or []):
            cf = float(ch_ms or 0) / max(1.0, dur)
            if 0.01 < cf < 0.99:
                d.fill_rect(tx0 + tw * cf, bar_y + 2.0, 1.8, bar_h - 4.0, WHITE if cf <= frac else GRAY)
        d.hot_plain(HOT_SCRUB, tx0 - 10.0, tl_y - 28.0, tw + 20.0, 56.0)

        # ---- Bottom Front-Button Media Dock: (● Journal) (15s | Pause) (Play | 15s) (✎ Scratch) ----
        d.dock_media(self.eng.playing == 1, self.eng.conf.back_s, self.eng.conf.fwd_s)

    def _add_bookmark(self) -> None:
        when_lbl, _lbl = self.eng.bookmark_add()
        def on_pm(what: str, text: str) -> None:
            if what == "toggle":
                self.eng.toggle()
            elif what == "undo":
                self.eng.bookmark_undo()
            elif what == "note":
                self.eng.bookmark_note(text)
            self.app.redraw(RD_FAST)
        self.app.player_mark(when_lbl, self.eng.playing == 1, on_pm)

    def event(self, e: Ev) -> None:
        if e.type == "key":
            if e.key == "pageup":
                self.eng.skip(-self.eng.conf.back_s)
            elif e.key == "pagedown":
                self.eng.skip(self.eng.conf.fwd_s)
            return
        if e.type == "swipe" and e.dir in ("u", "d", "l", "r"):
            # Swipe inside the transcript pane flips fixed pages cleanly!
            if self.transcript_on and self._sents and e.x >= MARGIN + 380.0 and HEADER_H < e.y < slate.DH - 220.0:
                rx, py, rw, ph = self._tr_box
                self._follow_live = False
                step = 1 if e.dir in ("u", "l") else -1
                want_pg = max(0, self._tr_page + step)
                self._ensure_tr_pages(-1, rw - 36.0, ph - 24.0, want_page=want_pg)
                self._tr_page = max(0, min(len(self._tr_pages) - 1, want_pg))
                self.app.redraw(RD_QUIET)
                self.app.update(rx, py, rw, ph, "GL16")
            return
        if e.type != "tap":
            return
        h = e.hot
        if h == HOT_BACK:
            self.app.pop()
        elif h == HOT_PANE_TAB0:
            self.transcript_on = not self.transcript_on
            if self.transcript_on:
                self._follow_live = True
            self._save_tr_vis(self._tkey(), self.transcript_on)
            self.app.redraw(RD_FAST)
        elif h == HOT_PANE_TRANS:
            b = self.eng.book or {}
            self.app.transcript_cmd(
                "start", key=self._tkey(), title=b.get("title") or "", author=b.get("author") or "",
                app=self.eng.kind, url=b.get("url") or "", files=self._files_arg(),
                secs=float(b.get("ms") or 0) / 1000.0,
            )
            self._tinfo = self.app.transcript_info(self._tkey())
            self.app.redraw(RD_FAST)
        elif h == HOT_PANE_LIVE:
            self._follow_live = True
            self.app.redraw(RD_FAST)
        elif h in (HOT_PANE_UP, HOT_PANE_DN):
            if self.transcript_on and self._sents:
                rx, py, rw, ph = self._tr_box
                self._follow_live = False
                want_pg = max(0, self._tr_page + (-1 if h == HOT_PANE_UP else 1))
                self._ensure_tr_pages(-1, rw - 36.0, ph - 24.0, want_page=want_pg)
                self._tr_page = max(0, min(len(self._tr_pages) - 1, want_pg))
                self.app.redraw(RD_QUIET)
                self.app.update(rx, py, rw, ph, "GL16")
        elif HOT_PANE_SENT0 <= h < HOT_PANE_SENT0 + len(self._sent_hits):
            px_hit, wspans, fallback_ts = self._sent_hits[h - HOT_PANE_SENT0]
            # Jump straight to the exact tapped word (not the start of the sentence!), matching Journal!
            st = fallback_ts
            if wspans:
                rel_x = e.x - px_hit
                best_d = 1e9
                for wx0, wx1, w_ts in wspans:
                    if wx0 - 2.0 <= rel_x <= wx1 + 2.0:
                        st = w_ts
                        break
                    dist = abs(rel_x - (wx0 + wx1) * 0.5)
                    if dist < best_d:
                        best_d = dist
                        st = w_ts
            self.app.logm(f"audiobooks: the transcript: from {st:.1f} s")
            old_sent = self._shown_sent
            old_pg = self._shown_pg
            self._follow_live = True
            self.eng.go_global_s(st, keep_ret=True)
            if self.eng.playing != 1:
                self.eng.pause(False)
            # If the tapped word stays on the SAME fixed page, move ONLY the underline in DU (zero window refresh!)
            cur_i = self._active_sent_idx()
            new_pg = self._target_page_for_sent(cur_i, st)
            rx, py, rw, ph = self._tr_box
            px, py_in = rx + 18.0, py + 12.0
            if new_pg == old_pg:
                self.app.redraw(RD_QUIET)
                for si in (old_sent, cur_i):
                    if si >= 0:
                        for sx0, sx1, uy in self._tr_sent_uls.get(si, {}).get(old_pg, ()):
                            self.app.update(px + sx0 - 2.0, py_in + uy - 3.0, (sx1 - sx0) + 4.0, 9.0, "DU")
                tl_y = slate.DH - 134.0
                self.app.update(MARGIN, tl_y - 24.0, slate.DW - 2 * MARGIN, 48.0, "DU")
            else:
                self.app.redraw(RD_QUIET)
                self.app.update(rx, py, rw, ph, "GL16")
                tl_y = slate.DH - 134.0
                self.app.update(MARGIN, tl_y - 24.0, slate.DW - 2 * MARGIN, 48.0, "DU")
        elif h == HOT_PLAY:
            self.eng.toggle(tap_click=True)
        elif h in (HOT_BACK_SK, HOT_DOCK_BACK):
            self.eng.skip(-self.eng.conf.back_s)
        elif h in (HOT_FWD_SK, HOT_DOCK_FWD):
            self.eng.skip(self.eng.conf.fwd_s)
        elif h in (HOT_PREV, HOT_NEXT):
            self.eng.step_chapter(1 if h == HOT_NEXT else -1)
        elif h in (HOT_SLOWER, HOT_FASTER):
            self.eng.conf.rate = max(0, min(len(PLAYER_RATES) - 1, self.eng.conf.rate + (1 if h == HOT_FASTER else -1)))
            self.eng.conf.save()
            self.eng.send_fx()
            self.app.redraw(RD_FAST)
        elif h in (HOT_VOLDOWN, HOT_VOLUP):
            self.app.vol_step(1 if h == HOT_VOLUP else -1, self.eng.conf.vol)
            self.eng.conf.vol = self.app.vol_now(self.eng.conf.vol)
            self.eng.conf.save()
            self.eng.send_fx()
            self.app.redraw(RD_FAST)
        elif h == HOT_SCRUB:
            lbl_w = 124.0
            tx0 = MARGIN + lbl_w + 10.0
            tw = slate.DW - MARGIN - lbl_w - 10.0 - tx0
            dur = self.eng.file_ms or self.eng.total_ms or 600000.0
            frac = max(0.0, min(1.0, (e.x - tx0) / max(1.0, tw)))
            old_ms = self.eng.pos_ms
            new_ms = frac * dur
            self.eng.go(self.eng.file_idx, new_ms)
            if new_ms < old_ms:
                # Backward scrub clears black->white cleanly in GL16 so the progress bar leaves zero ghosting!
                tl_y = slate.DH - 134.0
                self.app.redraw(RD_QUIET)
                self.app.update(MARGIN, tl_y - 24.0, slate.DW - 2 * MARGIN, 48.0, "GL16")
        elif h == HOT_SLEEP:
            self.app.backdrop()
            self.app.push(SleepTimerScreen, self.eng)
        elif h == HOT_FX:
            self.app.backdrop()
            self.app.push(EffectsScreen, self.eng)
        elif h == HOT_CONTENTS:
            self.app.push(ContentsBookmarksScreen, self.eng)
        elif h == HOT_MARK:
            self._add_bookmark()
        elif h == HOT_AI:
            self.app.backdrop()
            self.app.push(AiTranscriptCard, self.eng)
        elif h == HOT_NOTES and self.eng.on_notes:
            self.eng.on_notes()
        elif h == HOT_RET and self.eng.ret_file >= 0:
            rf, rm = self.eng.ret_file, self.eng.ret_ms
            self.eng.ret_file = -1
            self.eng.go(rf, rm)
