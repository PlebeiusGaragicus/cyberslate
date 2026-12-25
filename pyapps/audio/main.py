"""
pyapps/audio/main.py — Unified Audio, Podcasts, and Audiobooks app on the CyberSlate SDK
(replaces src/apps/audio/*).
"""
from __future__ import annotations

import json
import os
import random
import time
import urllib.parse
from typing import Any

import kit
import kit_player
import slate
from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, SERIF, SERIF_B, LEFT, RIGHT, CENTRE,
    BLACK, DARK, GRAY, LIGHT, PALE, WHITE,
    MARGIN, HEADER_H, HOT_BACK,
    RD_FAST, RD_FULL, PG_WRAP, PG_POP, pager_event,
)

HOT_TAB0 = 10
HOT_SUB0 = 16
HOT_SEARCH = 20
HOT_REFRESH = 21
HOT_SHUFFLE = 22
HOT_RECV_MUSIC = 23
HOT_ROW0 = 100
HOT_CARD0 = 300
HOT_BOOK0 = 500
HOT_DL0 = 700
HOT_AU_ACT0 = 3000    # Clips' first row × (tests/bookmark-note-test.py: ROW_X = 3000)

# Add Source card hot IDs
HOT_SRC_YT, HOT_SRC_WIFI, HOT_SRC_LS, HOT_SRC_OWN, HOT_SRC_CARD = 40, 41, 42, 43, 44

# Actions card hot IDs
HOT_ACT_CARD, HOT_ACT_PLAY, HOT_ACT_MARK, HOT_ACT_DEL, HOT_ACT_NOTES, HOT_ACT_UNSUB = 45, 46, 47, 48, 49, 50

# Settings hot IDs
HOT_S_BACK0, HOT_S_FWD0, HOT_S_SMART, HOT_S_BOOST = 10, 20, 30, 31

RADIO_STATIONS = [
    ("SomaFM · Groove Salad", "A nicely chilled plate of ambient/downtempo beats", "https://ice2.somafm.com/groovesalad-128-mp3"),
    ("SomaFM · Drone Zone", "Served best chilled, safe with most medications", "https://ice2.somafm.com/dronezone-128-mp3"),
    ("SomaFM · DEF CON Radio", "Music for hacking — electronic, glitch & synth", "https://ice2.somafm.com/defcon-128-mp3"),
]


def _fmt_date(ts: int) -> str:
    if not ts:
        return ""
    return time.strftime("%b %-d", time.localtime(ts))


class AudioApp(App):
    id = "audio"

    def __init__(self) -> None:
        super().__init__("audio", AudioHomeScreen, sync=self._on_sync, inbox=self._on_inbox)
        self.eng: kit_player.AudioPlayerEngine | None = None
        self.pods: dict[str, Any] = {"saved": 0, "root": "", "shows": []}
        self.abooks: list[dict[str, Any]] = []
        self.songs: list[dict[str, str]] = []
        self.mode = "audio"          # "audio", "podcasts", "audiobooks"
        self.tab = 0                 # 0 Podcasts, 1 Audiobooks, 2 YouTube, 3 Music, 4 Radio
        self.pod_sub_tab = 0         # 0 Episodes, 1 Shows, 2 Clips (under Audio > Podcasts)
        self.pod_tab = 0             # 0 Episodes, 1 Shows, 2 Bookmarks (under standalone Podcasts)
        self.refreshing = False
        self.status_note = ""
        self._dl_id = ""
        self._dl_at_s = -1.0
        self._bg_dl_id = ""
        self._bg_failed: set[str] = set()
        self._has_paused_last = False
        self._auto_opened = False
        self._pending_resume: dict[str, Any] | None = None

    def _ensure_init(self) -> None:
        if self.eng is not None:
            return
        self.eng = kit_player.AudioPlayerEngine(self)
        self.eng.on_place = self._on_place
        self.eng.on_ended = self._on_ended
        self.eng.on_saved = self._on_saved
        self.eng.on_need_download = self._on_need_download
        self.eng.saved_total_fn = lambda: float(self.pods.get("saved") or 0)
        self.reload_all()
        self._cue_last()
        self._kick_bg_downloads()

    def reload_all(self) -> None:
        self.pods = self.pods_load()
        ab = self.abooks_load()
        self.abooks = ab.get("books") or []
        self.songs = self.music_scan()
        if ab.get("stale") or self.mode == "audiobooks":
            self.abook_index(lambda ok, _o: (self.reload_abooks(), self.redraw(RD_FAST)) if ok else None)

    def play_music(self, idx: int = 0, shuffle: bool = False) -> None:
        assert self.eng is not None
        if not self.songs:
            return
        order = list(self.songs)
        if shuffle:
            random.shuffle(order)
            idx = 0
        title = "Music · Shuffled" if shuffle else "Music"
        bid = "musicqueue-shuf" if shuffle else "musicqueue"
        bk = {
            "id": bid,
            "title": title,
            "author": order[idx].get("artist") or "Music Library",
            "cover": "",
            "cover_big": "",
            "url": "",
            "ms": 0.0,
            "file": idx,
            "at": 0.0,
            "files": [[t["path"], t["title"], 0.0, 0.0] for t in order],
            "chs": [],
        }
        self._dl_id = ""
        self.eng.on_notes = None
        self.eng.play(bk, "audiobooks", at_file=idx, at_ms=0.0, add_mode=True, force_respawn=shuffle)
        if not isinstance(self.top(), kit_player.PlayerScreen):
            self.push(kit_player.PlayerScreen, self.eng)

    def reload_abooks(self) -> None:
        ab = self.abooks_load()
        self.abooks = ab.get("books") or []

    def all_episodes(self) -> list[tuple[dict[str, Any], dict[str, Any]]]:
        rows: list[tuple[dict[str, Any], dict[str, Any]]] = []
        for s in self.pods.get("shows") or []:
            for e in s.get("eps") or []:
                if e.get("have") or e.get("added") or float(e.get("at") or 0) > 0:
                    rows.append((s, e))
        rows.sort(key=lambda se: (-int(se[1].get("when") or 0), -int(se[1].get("pub") or 0)))
        if not rows:
            for s in self.pods.get("shows") or []:
                for e in (s.get("eps") or [])[:3]:
                    rows.append((s, e))
            rows.sort(key=lambda se: -int(se[1].get("pub") or 0))
        return rows

    def ep_to_book(self, show: dict[str, Any], ep: dict[str, Any]) -> dict[str, Any]:
        return {
            "id": ep["id"],
            "sid": show["id"],
            "title": ep.get("title") or ep["id"],
            "author": show.get("title") or "",
            "cover": show.get("art_path") or "",
            "cover_big": show.get("art_big") or show.get("art_path") or "",
            "url": ep.get("url") or "",
            "have": int(ep.get("have") or 0),
            "ms": float(ep.get("ms") or 0),
            "file": 0,
            "at": float(ep.get("at") or 0),
            "files": [[ep.get("file") or "", ep.get("title") or "", float(ep.get("ms") or 0), 0.0]],
            "chs": [],
        }

    def find_episode(self, eid: str) -> tuple[dict[str, Any], dict[str, Any]] | None:
        for s in self.pods.get("shows") or []:
            for e in s.get("eps") or []:
                if e.get("id") == eid:
                    return s, e
        return None

    def find_abook(self, bid: str) -> dict[str, Any] | None:
        for b in self.abooks:
            if b.get("id") == bid:
                return b
        return None

    def _cue_last(self) -> None:
        assert self.eng is not None
        if self.eng.book:
            return
        self._has_paused_last = False
        # Check config/lastplay first: if the last item is unfinished & paused partway through,
        # cue it and open straight into PlayerScreen; if finished (played=1 or reset to 0:00), stay on the list.
        lp = self.audio_store_get("config", "lastplay").strip()
        if lp:
            f = lp.split("\t")
            if len(f) >= 2:
                app_k, item_id = f[0], f[1]
                if app_k == "podcasts":
                    hit = self.find_episode(item_id)
                    if hit:
                        ep = hit[1]
                        if not ep.get("played") and float(ep.get("at") or 0) > 0:
                            self.eng.cue(self.ep_to_book(*hit), "podcasts")
                            self.eng.on_notes = lambda s=hit[0], e=hit[1]: self.push(PodcastNotesScreen, s, e)
                            self._has_paused_last = True
                            return
                        elif not ep.get("played"):
                            self.eng.cue(self.ep_to_book(*hit), "podcasts")
                            self.eng.on_notes = lambda s=hit[0], e=hit[1]: self.push(PodcastNotesScreen, s, e)
                            return
                elif app_k == "audiobooks":
                    ab = self.find_abook(item_id)
                    if ab:
                        self.eng.cue(ab, "audiobooks")
                        self.eng.on_notes = None
                        self._has_paused_last = (int(ab.get("file") or 0) > 0 or float(ab.get("at") or 0) > 0)
                        return
        eps = self.all_episodes()
        if eps:
            self.eng.cue(self.ep_to_book(*eps[0]), "podcasts")
            self.eng.on_notes = lambda s=eps[0][0], e=eps[0][1]: self.push(PodcastNotesScreen, s, e)
        elif self.abooks:
            self.eng.cue(self.abooks[0], "audiobooks")
            self.eng.on_notes = None

    def _on_place(self, b: dict[str, Any]) -> None:
        assert self.eng is not None
        now_ts = int(time.time())
        if self.eng.kind == "podcasts" and b.get("sid"):
            at_v = float(b.get("at") or 0)
            ms_v = float(b.get("ms") or 0)
            hit = self.find_episode(str(b.get("id") or ""))
            if hit:
                hit[1]["at"] = at_v
                if ms_v > 0:
                    hit[1]["ms"] = ms_v
                hit[1]["when"] = now_ts
                if at_v > 0:
                    hit[1]["played"] = 0
            kw = {"sid": b["sid"], "eid": b["id"], "at": at_v, "ms": ms_v, "when": now_ts}
            if at_v > 5000:
                kw["played"] = 0
            self.pod_mutate("ep_state", **kw)
        else:
            ab = self.find_abook(str(b.get("id") or ""))
            if ab:
                ab["file"] = int(b.get("file") or 0)
                ab["at"] = float(b.get("at") or 0)
            self.abook_save_place(b["id"], int(b.get("file", 0)), float(b.get("at", 0)), 0)

    def _on_ended(self, b: dict[str, Any]) -> None:
        assert self.eng is not None
        now_ts = int(time.time())
        if self.eng.kind == "podcasts" and b.get("sid"):
            hit = self.find_episode(str(b.get("id") or ""))
            if hit:
                hit[1]["played"] = 1
                hit[1]["at"] = 0.0
                hit[1]["when"] = now_ts
            self.pod_mutate("ep_state", sid=b["sid"], eid=b["id"], played=1, at=0, when=now_ts)
        else:
            ab = self.find_abook(str(b.get("id") or ""))
            if ab:
                ab["file"] = 0
                ab["at"] = 0.0
            self.abook_save_place(b["id"], 0, 0.0, 1)

    def _on_saved(self, ms: float) -> None:
        self.pods["saved"] = float(self.pods.get("saved") or 0) + ms

    def _on_need_download(self, b: dict[str, Any]) -> bool:
        hit = self.find_episode(str(b.get("id") or ""))
        if not hit:
            return False
        show, ep = hit
        if ep.get("have") or not ep.get("url") or not ep.get("file"):
            return False
        if self._dl_id == ep["id"]:
            # Already downloading this exact episode: don't spawn a duplicate download or resume stale audio!
            return True
        self.play_episode(show, ep, open_player=False)
        return True

    def _pending_bg_eps(self) -> list[tuple[dict[str, Any], dict[str, Any]]]:
        """Original C Podcasts auto-download policy (wants_dl): queued, unplayed, undownloaded episodes, newest first."""
        out: list[tuple[dict[str, Any], dict[str, Any]]] = []
        for sh in (self.pods.get("shows") or []):
            for ep in (sh.get("eps") or []):
                if (ep.get("added") and not ep.get("played") and not ep.get("have")
                        and ep.get("url") and ep.get("file") and ep["id"] not in self._bg_failed):
                    out.append((sh, ep))
        out.sort(key=lambda pair: -int(pair[1].get("pub") or 0))
        return out

    def _is_online(self) -> bool:
        try:
            _st, on, held = self.wifi()
            return bool(on) and not held
        except Exception:
            return False

    def _kick_bg_downloads(self, on_all_done: Any = None) -> None:
        """Background-download queued unplayed podcast episodes one at a time while online."""
        if not self._is_online():
            if on_all_done:
                on_all_done(True)
            return
        if self._bg_dl_id:
            if on_all_done:
                on_all_done(True)
            return
        pending = self._pending_bg_eps()
        if not pending:
            if not self.refreshing and self.status_note.startswith("Downloading "):
                self.status_note = ""
                if self.top() and not isinstance(self.top(), kit_player.PlayerScreen):
                    self.redraw(RD_FAST)
            if on_all_done:
                on_all_done(True)
            return
        sh, ep = pending[0]
        dl_eid = ep["id"]
        if dl_eid == self._dl_id:
            # Already downloading in foreground; let foreground callback finish first
            if on_all_done:
                on_all_done(True)
            return
        self._bg_dl_id = dl_eid
        if not self.refreshing:
            self.status_note = f"Downloading {len(pending)} episode{'s' if len(pending) != 1 else ''}…"
            if self.top() and not isinstance(self.top(), kit_player.PlayerScreen):
                self.redraw(RD_FAST)

        def done_bg(ok: bool, _out: str) -> None:
            self._bg_dl_id = ""
            if ok:
                ep["have"] = 1
            else:
                self._bg_failed.add(dl_eid)
            # If the user tapped this exact episode while it was downloading in the background, start playing now!
            if self._dl_id == dl_eid and self.eng is not None:
                self._dl_id = ""
                at_s = self._dl_at_s
                self._dl_at_s = -1.0
                if ok:
                    self.eng.note, self.eng.note_until = "", 0.0
                    self.eng.play(self.ep_to_book(sh, ep), "podcasts", at_file=0,
                                  at_ms=(at_s * 1000.0 if at_s >= 0 else -1.0), force_respawn=True)
                else:
                    self.eng.note, self.eng.note_until = "Download failed (check Wi-Fi)", time.monotonic() + 6.0
                self.redraw(RD_FAST)
            elif self.top() and not isinstance(self.top(), kit_player.PlayerScreen):
                self.redraw(RD_FAST)
            self._kick_bg_downloads(on_all_done)

        self.pod_sub("fetch_ep", sh["id"], f"{ep['file']}\t{ep['url']}", done_bg)

    def _on_sync(self, _app: App, done: Any) -> None:
        self._ensure_init()
        if not self._is_online():
            done(True)
            return
        self.refresh_feeds(on_done=lambda: self._kick_bg_downloads(on_all_done=done))

    def play_episode(self, show: dict[str, Any], ep: dict[str, Any], open_player: bool = True, at_s: float = -1.0) -> None:
        assert self.eng is not None
        b = self.ep_to_book(show, ep)
        self.eng.on_notes = lambda s=show, e=ep: self.push(PodcastNotesScreen, s, e)
        if not ep.get("have") and ep.get("url") and ep.get("file"):
            # Episode isn't downloaded locally yet: cue on player (stopping any previous audio!), download, then auto-play!
            already = (self._dl_id == ep["id"] or self._bg_dl_id == ep["id"])
            self._dl_id = ep["id"]
            self._dl_at_s = at_s
            self.eng.cue(b, "podcasts")
            self.eng.note, self.eng.note_until = "Downloading episode…", time.monotonic() + 600.0
            if open_player and not isinstance(self.top(), kit_player.PlayerScreen):
                self.push(kit_player.PlayerScreen, self.eng)
            else:
                self.redraw(RD_FAST)
            if already:
                return

            dl_eid = ep["id"]

            def done_dl(ok: bool, out: str) -> None:
                assert self.eng is not None
                if ok:
                    ep["have"] = 1
                if self._dl_id != dl_eid:
                    # User switched to another episode while this downloaded; don't hijack playback!
                    self.redraw(RD_FAST)
                    self._kick_bg_downloads()
                    return
                self._dl_id = ""
                want_at = self._dl_at_s
                self._dl_at_s = -1.0
                if ok:
                    self.eng.note, self.eng.note_until = "", 0.0
                    self.eng.play(self.ep_to_book(show, ep), "podcasts", at_file=0,
                                  at_ms=(want_at * 1000.0 if want_at >= 0 else -1.0), force_respawn=True)
                else:
                    self.eng.note, self.eng.note_until = "Download failed (check Wi-Fi)", time.monotonic() + 6.0
                self.redraw(RD_FAST)
                self._kick_bg_downloads()

            self.pod_sub("fetch_ep", show["id"], f"{ep['file']}\t{ep['url']}", done_dl)
            return
        self._dl_id = ""
        self._dl_at_s = -1.0
        self.eng.note, self.eng.note_until = "", 0.0
        self.eng.play(b, "podcasts", at_file=0, at_ms=(at_s * 1000.0 if at_s >= 0 else -1.0))
        if open_player and not isinstance(self.top(), kit_player.PlayerScreen):
            self.push(kit_player.PlayerScreen, self.eng)

    def play_abook(self, ab: dict[str, Any], open_player: bool = True, at_s: float = -1.0) -> None:
        assert self.eng is not None
        self._dl_id = ""
        self._dl_at_s = -1.0
        self.eng.note, self.eng.note_until = "", 0.0
        self.eng.on_notes = None
        self.eng.play(ab, "audiobooks", at_ms=(at_s * 1000.0 if at_s >= 0 else -1.0))
        if open_player and not isinstance(self.top(), kit_player.PlayerScreen):
            self.push(kit_player.PlayerScreen, self.eng)

    def all_clips(self) -> list[dict[str, Any]]:
        out: list[dict[str, Any]] = []
        for dname in ("podcasts", "audiobooks"):
            for fn in self.audio_store_list(dname, ".marks"):
                item_id = fn[:-6]
                raw = self.audio_store_get(dname, fn)
                for idx, ln in enumerate(raw.splitlines()):
                    if not ln.strip():
                        continue
                    f = ln.split("\t")
                    while len(f) < 6:
                        f.append("")
                    out.append({
                        "dir": dname, "fn": fn, "id": item_id, "idx": idx,
                        "file": int(f[0] or 0), "ms": float(f[1] or 0), "when": int(f[2] or 0),
                        "note": f[3], "label": f[4], "clip": f[5],
                    })
        out.sort(key=lambda r: -r["when"])
        return out

    def delete_clip(self, row: dict[str, Any]) -> None:
        raw = self.audio_store_get(row["dir"], row["fn"])
        lines = [ln for ln in raw.splitlines() if ln.strip()]
        if 0 <= row["idx"] < len(lines):
            del lines[row["idx"]]
            self.audio_store_set(row["dir"], row["fn"], "".join(ln + "\n" for ln in lines))
        if row.get("clip"):
            self.audio_clip_drop(row["dir"], row["clip"])
        self.logm("podcasts: a bookmark deleted")

    def refresh_feeds(self, on_done: Any = None) -> None:
        self.logm("podcasts: refresh")
        if self.refreshing:
            if on_done:
                on_done()
            return
        shows = self.pods.get("shows") or []
        if not shows:
            if on_done:
                on_done()
            return
        self.refreshing = True
        self.status_note = "Refreshing feeds…"
        self.redraw(RD_FAST)
        todo = list(shows)

        def step() -> None:
            if not todo:
                self.refreshing = False
                self.status_note = ""
                self.reload_all()
                self.redraw(RD_FAST)
                if on_done:
                    on_done()
                else:
                    self._kick_bg_downloads()
                return
            sh = todo.pop(0)
            url = sh.get("feed") or ""
            art_url = sh.get("art") or ""
            need_art = bool(art_url and not sh.get("art_big"))

            def after_feed(ok: bool, _o: str) -> None:
                if ok:
                    self.pod_mutate("checked", sid=sh["id"], ts=int(time.time()))
                if need_art:
                    self.pod_sub("fetch_art", sh["id"], art_url, lambda _a, _b: step())
                else:
                    step()

            if url:
                self.pod_sub("fetch_feed", sh["id"], url, after_feed)
            elif need_art:
                self.pod_sub("fetch_art", sh["id"], art_url, lambda _a, _b: step())
            else:
                step()

        step()

    def _apply_resume(self, item: dict[str, Any]) -> None:
        self._ensure_init()
        assert self.eng is not None
        ak = str(item.get("app") or "podcasts")
        iid = str(item.get("id") or "")
        play = bool(item.get("play"))
        at_s = float(item.get("at_s") if item.get("at_s") is not None else -1.0)
        if ak == "podcasts":
            hit = self.find_episode(iid)
            if hit:
                if at_s >= 0:
                    self.logm(f"podcasts: a bookmark: {hit[1].get('title', iid)} from {int(round(at_s))} s")
                if play:
                    if os.environ.get("CYBERSLATE_ALL_APPS"):
                        self.logm("open podcasts")
                    self.play_episode(hit[0], hit[1], open_player=True, at_s=at_s)
                else:
                    self.eng.cue(self.ep_to_book(*hit), "podcasts")
                    self.eng.on_notes = lambda s=hit[0], e=hit[1]: self.push(PodcastNotesScreen, s, e)
                return
        elif ak == "audiobooks":
            ab = self.find_abook(iid)
            if ab:
                if play:
                    self.play_abook(ab, open_player=True, at_s=at_s)
                else:
                    self.eng.cue(ab, "audiobooks")
                    self.eng.on_notes = None

    def _on_inbox(self, _a: App) -> None:
        self._ensure_init()
        for path, item in self.inbox_items():
            if isinstance(item, dict) and item.get("kind") == "resume":
                try: os.unlink(path)
                except OSError: pass
                if not self.stack:
                    self._pending_resume = item
                else:
                    self._apply_resume(item)


# ---- Mini-player pill in header (HOT_MINI = 60, HOT_MINI_PLAY = 61) -------------------------------------------------
def _draw_mini(d: Draw, a: AudioApp, title_right: float = 210.0) -> None:
    assert a.eng is not None
    b = a.eng.book
    if not b:
        return
    dw = slate.DW
    pw = min(380.0, dw - title_right - 290.0)
    if pw < 140.0:
        return
    px = title_right + 16.0
    py, ph = 14.0, HEADER_H - 28.0
    d.round_rect(px, py, pw, ph, ph / 2.0, WHITE)
    d.round_frame(px, py, pw, ph, ph / 2.0, 2.5, BLACK)
    d.text_box(SEMI, 9.5, px + 18.0, py, pw - 78.0, ph, LEFT, BLACK,
               a.fit_text(b.get("title") or "", SEMI, 9.5, pw - 78.0))
    d.hot(kit_player.HOT_MINI, px, py, pw - 60.0, ph, ph / 2.0)
    # ⏯ button at pill's right edge
    bx = px + pw - 56.0
    d.disc(bx + 24.0, py + ph / 2.0, 22.0, BLACK)
    d.text_box(BOLD, 10.0, bx, py, 48.0, ph, CENTRE, WHITE, "❚❚" if a.eng.playing == 1 else "▶")
    d.hot(kit_player.HOT_MINI_PLAY, bx - 4.0, py - 4.0, 56.0, ph + 8.0, 24.0)


# ---- Unified Audio / Podcasts / Audiobooks Home Screen --------------------------------------------------------------
class AudioHomeScreen(Screen):
    name = "audio"
    seen_name = True
    moves = True

    def __init__(self, app: AudioApp, mode: str = "audio"):
        super().__init__(app)
        self.a = app
        self.mode = mode      # "audio" | "podcasts" | "audiobooks"
        self.name = mode
        self.page = 0

    def enter(self) -> None:
        self.a._ensure_init()
        self.a.mode = self.mode
        self.a.logm(f"open {self.mode}")
        if self.mode == "audiobooks":
            self.a.abook_index(lambda ok, _o: (self.a.reload_abooks(), self.a.redraw(RD_FAST)) if ok else None)
        if os.environ.get("CYBERSLATE_AUDIO_TAB"):
            at = int(os.environ["CYBERSLATE_AUDIO_TAB"])
            if at == 2:
                self.a.tab = 0
                self.a.pod_sub_tab = 2
            else:
                self.a.tab = at
        if os.environ.get("CYBERSLATE_POD_TAB"):
            self.a.pod_tab = int(os.environ["CYBERSLATE_POD_TAB"])
            self.a.pod_sub_tab = self.a.pod_tab
        if os.environ.get("CYBERSLATE_PAGE"):
            self.page = int(os.environ["CYBERSLATE_PAGE"])
        if self.a._pending_resume is not None:
            self.a._auto_opened = True
            it, self.a._pending_resume = self.a._pending_resume, None
            self.a._apply_resume(it)
        elif (self.mode == "audio" and not self.a._auto_opened
              and self.a._has_paused_last
              and not os.environ.get("CYBERSLATE_AUDIO_TAB")
              and not os.environ.get("CYBERSLATE_POD_TAB")
              and not os.environ.get("CYBERSLATE_PAGE")
              and self.a.eng is not None and self.a.eng.book):
            self.a._auto_opened = True
            self.a.push(kit_player.PlayerScreen, self.a.eng)

    def resume(self) -> None:
        self.a.reload_all()

    def draw(self, d: Draw) -> None:
        dw, dh = slate.DW, slate.DH
        d.clear(WHITE)
        if self.mode == "audiobooks":
            d.header_n("Audiobooks", [("+", kit_player.HOT_ADD)])
            self._draw_abooks(d, HEADER_H + 18.0)
            _draw_mini(d, self.a, 240.0)
        elif self.mode == "podcasts":
            d.header_n("Podcasts", [("+", HOT_SEARCH)])
            y = HEADER_H + 14.0
            d.segmented_pill(HOT_TAB0, MARGIN, y, dw - 2 * MARGIN, 60.0, ["Episodes", "Shows", "Bookmarks"], self.a.pod_tab)
            y += 66.0
            if self.a.pod_tab == 0:
                self._draw_status_bar(d, y)
                self._draw_episodes(d, y + 48.0)
            elif self.a.pod_tab == 1:
                self._draw_status_bar(d, y)
                self._draw_shows(d, y + 48.0)
            else:
                self._draw_clips(d, y + 8.0)
            _draw_mini(d, self.a, 220.0)
        else:
            # Unified 5-tab Audio: Podcasts | Audiobooks | YouTube | Music | Radio
            btns = [("+", kit_player.HOT_ADD if self.a.tab == 1 else HOT_SEARCH)]
            d.header_n("Audio", btns)
            tab_y = HEADER_H + 10.0     # 98..146 (center y = 122)
            sub_y = tab_y + 48.0 + 10.0 # 156..196 (center y = 176)
            list_y = sub_y + 40.0 + 8.0 # 204
            d.segmented_pill(HOT_TAB0, MARGIN, tab_y, dw - 2 * MARGIN, 48.0,
                             ["Podcasts", "Audiobooks", "YouTube", "Music", "Radio"], self.a.tab)
            if self.a.tab == 0:
                d.segmented_pill(HOT_SUB0, MARGIN, sub_y, min(420.0, dw - 2 * MARGIN - 160.0), 40.0,
                                 ["Episodes", "Shows", "Clips"], self.a.pod_sub_tab)
                d.text_box(SEMI, 9.5, dw - MARGIN - 112.0, sub_y, 112.0, 40.0, RIGHT, BLACK, "Refresh")
                d.hot(HOT_REFRESH, dw - MARGIN - 120.0, sub_y, 128.0, 40.0, 10)
                if self.a.pod_sub_tab == 0:
                    self._draw_episodes(d, list_y)
                elif self.a.pod_sub_tab == 1:
                    self._draw_shows(d, list_y)
                else:
                    self._draw_clips(d, list_y)
            elif self.a.tab == 1:
                self._draw_abooks_list(d, list_y)
            elif self.a.tab == 2:
                d.text_box(SEMI, 12, MARGIN, list_y + 80, dw - 2 * MARGIN, 44, CENTRE, BLACK, "YouTube audio downloads")
                d.button(HOT_SRC_YT, (dw - 260) / 2, list_y + 144, 260, 62, "Search YouTube", 1)
            elif self.a.tab == 3:
                self._draw_music(d, sub_y, list_y)
            else:
                self._draw_radio(d, list_y)
            _draw_mini(d, self.a, 180.0)

    def _draw_status_bar(self, d: Draw, y: float) -> None:
        dw = slate.DW
        shows = self.a.pods.get("shows") or []
        note = self.a.status_note or f"{len(shows)} shows"
        d.text_box(SANS, 9.0, MARGIN, y, dw - 2 * MARGIN - 130.0, 46.0, LEFT, GRAY, note)
        rw = 112.0
        rx = dw - MARGIN - rw
        d.text_box(SEMI, 9.5, rx, y, rw, 46.0, RIGHT, BLACK, "Refresh")
        d.hot(HOT_REFRESH, rx - 8.0, y, rw + 16.0, 46.0, 10)

    def _draw_episodes(self, d: Draw, y: float) -> None:
        dw, dh = slate.DW, slate.DH
        eps = self.a.all_episodes()
        rh = 84.0
        per = max(1, int((dh - 76.0 - y) / rh))
        np = max(1, (len(eps) + per - 1) // per)
        self.page = max(0, min(np - 1, self.page))
        i0 = self.page * per
        for k in range(per):
            if i0 + k >= len(eps):
                break
            sh, ep = eps[i0 + k]
            art = sh.get("art_path") or ""
            ax = MARGIN
            if art:
                d.image(art, ax, y + 8, 64, 64, 0, None)
            else:
                d.round_rect(ax, y + 8, 64, 64, 10, PALE)
            tx = MARGIN + 78.0
            tw = dw - MARGIN - tx - 16.0
            d.text_box(SEMI, 10.5, tx, y + 8, tw, 36, LEFT, BLACK,
                       self.a.fit_text(ep.get("title") or "", SEMI, 10.5, tw))
            sub = f"{sh.get('title') or ''} · {_fmt_date(int(ep.get('pub') or 0))}"
            at_ms = float(ep.get("at") or 0)
            dur_ms = float(ep.get("ms") or 0)
            if ep.get("played") and at_ms <= 0:
                sub += " · Played"
            elif at_ms >= 5000:
                if dur_ms > at_ms:
                    sub += f" · {kit_player.fmt_clock(dur_ms - at_ms)} left"
                else:
                    sub += f" · {kit_player.fmt_clock(at_ms)}"
            elif dur_ms > 0:
                sub += f" · {kit_player.fmt_clock(dur_ms)}"
            if not ep.get("have"):
                sub += " · Cloud"
            d.text_box(SANS, 8.8, tx, y + 44, tw, 30, LEFT, DARK, self.a.fit_text(sub, SANS, 8.8, tw))
            if at_ms >= 5000 and dur_ms > 0:
                frac = max(0.0, min(1.0, at_ms / dur_ms))
                d.fill_rect(tx, y + rh - 6, tw * frac, 3.0, BLACK)
            d.hot(HOT_ROW0 + k, MARGIN, y, dw - 2 * MARGIN, rh - 4, 10)
            d.hline(MARGIN, dw - MARGIN, y + rh - 2, 1.0, LIGHT)
            y += rh
        if not eps:
            d.text_box(SANS, 11, MARGIN, y + 60, dw - 2 * MARGIN, 48, CENTRE, GRAY, "No episodes yet. Tap + to search podcasts.")
        d.pager(dh - 76.0, self.page, np)

    def _draw_shows(self, d: Draw, y: float) -> None:
        dw, dh = slate.DW, slate.DH
        shows = self.a.pods.get("shows") or []
        cols = 3 if dw < 900 else 5
        rows_n = 3 if dw < 900 else 2
        per = cols * rows_n
        np = max(1, (len(shows) + per - 1) // per)
        self.page = max(0, min(np - 1, self.page))
        cw = (dw - 2 * MARGIN) / cols
        rh = (dh - 76.0 - y) / rows_n
        i0 = self.page * per
        for k in range(per):
            if i0 + k >= len(shows):
                break
            sh = shows[i0 + k]
            col, row = k % cols, k // cols
            x = MARGIN + col * cw + 8.0
            cy = y + row * rh + 6.0
            sz = min(cw - 16.0, rh - 48.0)
            art = sh.get("art_path") or ""
            if art:
                d.image(art, x + (cw - 16.0 - sz) / 2.0, cy, sz, sz, 0, None)
            else:
                d.round_rect(x + (cw - 16.0 - sz) / 2.0, cy, sz, sz, 12, PALE)
            d.text_box(SEMI, 9.2, x, cy + sz + 4.0, cw - 16.0, 34.0, CENTRE, BLACK,
                       self.a.fit_text(sh.get("title") or "", SEMI, 9.2, cw - 16.0))
            d.hot(HOT_CARD0 + k, x, cy, cw - 16.0, rh - 10.0, 12)
        d.pager(dh - 76.0, self.page, np)

    def _draw_abooks(self, d: Draw, y: float) -> None:
        dw, dh = slate.DW, slate.DH
        books = self.a.abooks
        cols = 5 if dw > 900 else 3
        rows_n = 2 if dw > 900 else 3
        per = cols * rows_n
        np = max(1, (len(books) + per - 1) // per)
        self.page = max(0, min(np - 1, self.page))
        cw = (dw - 2 * MARGIN) / cols
        rh = (dh - 76.0 - y) / rows_n
        i0 = self.page * per
        for k in range(per):
            if i0 + k >= len(books):
                break
            b = books[i0 + k]
            col, row = k % cols, k // cols
            x = MARGIN + col * cw + 8.0
            cy = y + row * rh + 6.0
            bw, bh = cw - 16.0, rh - 20.0
            cov = b.get("cover") or ""
            if cov:
                d.image(cov, x, cy, bw, bh, 0, None)
            else:
                d.round_rect(x, cy, bw, bh, 12, WHITE)
                d.round_frame(x, cy, bw, bh, 12, 2.0, BLACK)
                d.text_wrap(SEMI, 9.5, x + 10, cy + 16, bw - 20, 4, 0, CENTRE, BLACK, b.get("title") or "")
            d.hot(HOT_BOOK0 + k, x, cy, bw, bh, 12)
        if not books:
            d.text_box(SANS, 11, MARGIN, y + 60, dw - 2 * MARGIN, 48, CENTRE, GRAY, "No audiobooks yet. Tap + to add audio files.")
        d.pager(dh - 76.0, self.page, np)

    def _draw_abooks_list(self, d: Draw, y: float) -> None:
        dw, dh = slate.DW, slate.DH
        books = self.a.abooks
        rh = 96.0
        per = max(1, int((dh - 76.0 - y) / rh))
        np = max(1, (len(books) + per - 1) // per)
        self.page = max(0, min(np - 1, self.page))
        i0 = self.page * per
        for k in range(per):
            if i0 + k >= len(books):
                break
            b = books[i0 + k]
            ry = y + k * rh
            d.text_box(SEMI, 10.6, MARGIN, ry + 8, dw - 2 * MARGIN - 64, 38, LEFT, BLACK,
                       self.a.fit_text(b.get("title") or "", SEMI, 10.6, dw - 2 * MARGIN - 64))
            d.text_box(SANS, 8.8, MARGIN, ry + 50, dw - 2 * MARGIN - 64, 28, LEFT, DARK,
                       self.a.fit_text(b.get("author") or "Audiobook", SANS, 8.8, dw - 2 * MARGIN - 64))
            d.hot(HOT_BOOK0 + k, MARGIN, ry + 2, dw - 2 * MARGIN, rh - 4, 12)
            d.hline(MARGIN, dw - MARGIN, ry + rh - 1, 1.0, LIGHT)
        if not books:
            d.text_box(SANS, 11, MARGIN, y + 60, dw - 2 * MARGIN, 48, CENTRE, GRAY, "No audiobooks yet. Tap + to add audio files.")
        d.pager(dh - 76.0, self.page, np)

    def _draw_music(self, d: Draw, sub_y: float, list_y: float) -> None:
        dw, dh = slate.DW, slate.DH
        songs = self.a.songs
        n = len(songs)
        d.text_box(SANS, 9.2, MARGIN, sub_y, 320, 40, LEFT, DARK, f"{n} {'song' if n == 1 else 'songs'}")
        rx = dw - MARGIN
        if n > 1:
            rx -= 164.0
            d.small_button(HOT_SHUFFLE, rx, sub_y, 164.0, 40.0, "Shuffle all", 0)
            rx -= 12.0
        d.small_button(HOT_RECV_MUSIC, rx - 156.0, sub_y, 156.0, 40.0, "+ Receive", 0)
        if not songs:
            d.text_box(SEMI, 13, MARGIN, list_y + 100, dw - 2 * MARGIN, 48, CENTRE, BLACK, "No music files on this slate")
            return
        rh = 96.0
        per = max(1, int((dh - 76.0 - list_y) / rh))
        np = max(1, (n + per - 1) // per)
        self.page = max(0, min(np - 1, self.page))
        i0 = self.page * per
        assert self.a.eng is not None
        eb = self.a.eng.book
        mplaying = bool(eb and str(eb.get("id") or "").startswith("musicqueue"))
        cur_path = ""
        if mplaying and eb:
            fs = eb.get("files") or []
            if 0 <= self.a.eng.file_idx < len(fs):
                cur_path = str(fs[self.a.eng.file_idx][0])
        for k in range(per):
            if i0 + k >= n:
                break
            t = songs[i0 + k]
            ry = list_y + k * rh
            active = bool(mplaying and cur_path and cur_path == t["path"])
            r = 22.0
            cx = dw - MARGIN - r
            cy = ry + rh / 2.0
            tw = (cx - r - 18.0) - MARGIN
            if active:
                d.round_rect(14, ry + 8, 6, rh - 18, 3, BLACK)
            d.text_box(BOLD if active else SEMI, 10.6, MARGIN, ry + 8, tw, 38, LEFT, BLACK,
                       self.a.fit_text(t["title"], BOLD if active else SEMI, 10.6, tw))
            d.text_box(SANS, 8.8, MARGIN, ry + rh - 38, tw, 28, LEFT, DARK,
                       self.a.fit_text(t["artist"] or "Music Library", SANS, 8.8, tw))
            d.disc(cx, cy, r, BLACK if (active and self.a.eng.playing == 1) else WHITE)
            d.ring(cx, cy, r, 2.0, BLACK)
            d.text_box(BOLD, 10.0, cx - r, cy - r, 2 * r, 2 * r, CENTRE,
                       WHITE if (active and self.a.eng.playing == 1) else BLACK,
                       "❚❚" if (active and self.a.eng.playing == 1) else "▶")
            d.hot(HOT_ROW0 + k, MARGIN - 6, ry + 2, (cx - r - 6) - (MARGIN - 6), rh - 4, 12)
            d.hot(HOT_DL0 + k, cx - r - 8, ry, 2 * r + 16, rh, r)
            d.hline(MARGIN, dw - MARGIN, ry + rh - 1, 1.0, LIGHT)
        d.pager(dh - 76.0, self.page, np)

    def _draw_radio(self, d: Draw, y: float) -> None:
        dw = slate.DW
        rh = 96.0
        for k, (name, sub, _url) in enumerate(RADIO_STATIONS):
            ry = y + k * rh
            d.text_box(SEMI, 10.6, MARGIN, ry + 8, dw - 2 * MARGIN, 38, LEFT, BLACK, name)
            d.text_box(SANS, 8.8, MARGIN, ry + 50, dw - 2 * MARGIN, 28, LEFT, DARK, sub)
            d.hot(HOT_ROW0 + k, MARGIN, ry + 2, dw - 2 * MARGIN, rh - 4, 12)
            d.hline(MARGIN, dw - MARGIN, ry + rh - 1, 1.0, LIGHT)

    def _draw_clips(self, d: Draw, y: float) -> None:
        dw, dh = slate.DW, slate.DH
        clips = self.a.all_clips()
        rh = 84.0
        per = max(1, int((dh - 76.0 - y) / rh))
        np = max(1, (len(clips) + per - 1) // per)
        self.page = max(0, min(np - 1, self.page))
        i0 = self.page * per
        for k in range(per):
            if i0 + k >= len(clips):
                break
            r = clips[i0 + k]
            rw = dw - 2 * MARGIN - 64.0
            d.text_box(SEMI, 10.2, MARGIN, y + 6, rw, 36, LEFT, BLACK,
                       self.a.fit_text(f"{kit_player.fmt_clock(r['ms'])} · {r['label']}", SEMI, 10.2, rw))
            if r["note"]:
                d.text_box(SANS, 9.2, MARGIN, y + 42, rw, 32, LEFT, DARK, self.a.fit_text(r["note"], SANS, 9.2, rw))
            d.hot(HOT_ROW0 + k, MARGIN, y, rw, rh - 4, 10)
            d.text_box(SEMI, 13, dw - MARGIN - 56, y, 56, rh - 4, CENTRE, DARK, "×")
            d.hot(HOT_AU_ACT0 + k, dw - MARGIN - 60, y, 60, rh - 4, 12)
            d.hline(MARGIN, dw - MARGIN, y + rh - 2, 1.0, LIGHT)
            y += rh
        if not clips:
            d.text_box(SANS, 11, MARGIN, y + 60, dw - 2 * MARGIN, 48, CENTRE, GRAY, "No bookmarks yet.")
        d.pager(dh - 76.0, self.page, np)

    def event(self, e: Ev) -> None:
        dw, dh = slate.DW, slate.DH
        assert self.a.eng is not None
        if e.type == "hold":
            # Hold on an episode row -> episode actions (Mark played/unplayed, Delete download, Show notes)
            in_eps = (self.mode == "audio" and self.a.tab == 0 and self.a.pod_sub_tab == 0) or (self.mode == "podcasts" and self.a.pod_tab == 0)
            if in_eps and HOT_ROW0 <= e.hot < HOT_ROW0 + 50:
                eps = self.a.all_episodes()
                list_y = 204.0 if self.mode == "audio" else (HEADER_H + 128.0)
                per = max(1, int((dh - 76.0 - list_y) / 84.0))
                idx = self.page * per + (e.hot - HOT_ROW0)
                if 0 <= idx < len(eps):
                    self.a.backdrop()
                    self.a.push(PodcastActionsScreen, eps[idx][0], eps[idx][1])
                return
            # Hold on a show card -> show actions (Unsubscribe)
            in_shows = (self.mode == "audio" and self.a.tab == 0 and self.a.pod_sub_tab == 1) or (self.mode == "podcasts" and self.a.pod_tab == 1)
            if in_shows and HOT_CARD0 <= e.hot < HOT_CARD0 + 50:
                cols = 3 if dw < 900 else 5
                rows_n = 3 if dw < 900 else 2
                idx = self.page * (cols * rows_n) + (e.hot - HOT_CARD0)
                shows = self.a.pods.get("shows") or []
                if 0 <= idx < len(shows):
                    self.a.backdrop()
                    self.a.push(PodcastActionsScreen, shows[idx], None)
                return
            if HOT_BOOK0 <= e.hot < HOT_BOOK0 + 50:
                cols = 5 if dw > 900 else 3
                rows_n = 2 if dw > 900 else 3
                idx = self.page * (cols * rows_n) + (e.hot - HOT_BOOK0)
                if 0 <= idx < len(self.a.abooks):
                    self.a.backdrop()
                    self.a.push(AudiobookActionsScreen, self.a.abooks[idx])
                return
            return
        if e.type != "tap":
            res = pager_event(e, self.page, 10, PG_POP)
            if res is not None:
                if res == -1:
                    self.a.close()
                else:
                    self.page = res
                    self.a.redraw(RD_FAST)
            return
        h = e.hot
        if h == HOT_BACK:
            self.a.eng.stop()
            self.a.close()
            return
        if h == kit_player.HOT_MINI and self.a.eng.book:
            self.a.push(kit_player.PlayerScreen, self.a.eng)
            return
        if h == kit_player.HOT_MINI_PLAY and self.a.eng.book:
            self.a.eng.toggle(tap_click=True)
            self.a.redraw(RD_FAST)
            return
        if h == kit_player.HOT_ADD:
            self.a.backdrop()
            self.a.push(AddSourceScreen)
            return
        if h == HOT_SEARCH:
            self.a.push(PodcastSearchScreen)
            return
        if h == HOT_REFRESH:
            self.a.refresh_feeds()
            return
        if h == HOT_SHUFFLE:
            self.a.play_music(0, shuffle=True)
            return
        if h == HOT_RECV_MUSIC:
            self.a.receive_audio()
            return
        if h == HOT_SRC_YT:
            self.a.open_app("youtube")
            return
        if HOT_TAB0 <= h < HOT_TAB0 + 5:
            if self.mode == "podcasts":
                self.a.pod_tab = min(2, h - HOT_TAB0)
            else:
                self.a.tab = h - HOT_TAB0
            self.page = 0
            self.a.redraw(RD_FAST)
            return
        if HOT_SUB0 <= h < HOT_SUB0 + 3:
            self.a.pod_sub_tab = h - HOT_SUB0
            self.page = 0
            self.a.redraw(RD_FAST)
            return
        # Clips delete × (HOT_AU_ACT0 = 3000)
        if HOT_AU_ACT0 <= h < HOT_AU_ACT0 + 50:
            clips = self.a.all_clips()
            list_y = 204.0 if self.mode == "audio" else (HEADER_H + 88.0)
            per = max(1, int((dh - 76.0 - list_y) / 84.0))
            idx = self.page * per + (h - HOT_AU_ACT0)
            if 0 <= idx < len(clips):
                row = clips[idx]
                kit.Confirm.ask(
                    self.a, e, "Delete this bookmark?", "Its note and clip go with it.",
                    lambda: (self.a.delete_clip(row), self.a.redraw(RD_FAST)),
                )
            return
        # Show card tap
        if HOT_CARD0 <= h < HOT_CARD0 + 50:
            cols = 3 if dw < 900 else 5
            rows_n = 3 if dw < 900 else 2
            idx = self.page * (cols * rows_n) + (h - HOT_CARD0)
            shows = self.a.pods.get("shows") or []
            if 0 <= idx < len(shows):
                self.a.push(PodcastShowScreen, shows[idx])
            return
        # Audiobook card / list row tap
        if HOT_BOOK0 <= h < HOT_BOOK0 + 50:
            if self.mode == "audio" and self.a.tab == 1:
                per = max(1, int((dh - 76.0 - 204.0) / 96.0))
                idx = self.page * per + (h - HOT_BOOK0)
            else:
                cols = 5 if dw > 900 else 3
                rows_n = 2 if dw > 900 else 3
                idx = self.page * (cols * rows_n) + (h - HOT_BOOK0)
            if 0 <= idx < len(self.a.abooks):
                self.a.play_abook(self.a.abooks[idx])
            return
        # Music row right-side play/pause disc tap (HOT_DL0)
        if HOT_DL0 <= h < HOT_DL0 + 50 and self.mode == "audio" and self.a.tab == 3:
            per = max(1, int((dh - 76.0 - 204.0) / 96.0))
            idx = self.page * per + (h - HOT_DL0)
            if 0 <= idx < len(self.a.songs):
                t = self.a.songs[idx]
                eb = self.a.eng.book
                mplaying = bool(eb and str(eb.get("id") or "").startswith("musicqueue"))
                cur_path = ""
                if mplaying and eb:
                    fs = eb.get("files") or []
                    if 0 <= self.a.eng.file_idx < len(fs):
                        cur_path = str(fs[self.a.eng.file_idx][0])
                if mplaying and cur_path == t["path"]:
                    self.a.eng.toggle(tap_click=True)
                    self.a.redraw(RD_FAST)
                else:
                    self.a.play_music(idx, shuffle=False)
            return
        # Episode / clip / music / radio row tap
        if HOT_ROW0 <= h < HOT_ROW0 + 50:
            if self.mode == "audio" and self.a.tab == 3:
                per = max(1, int((dh - 76.0 - 204.0) / 96.0))
                idx = self.page * per + (h - HOT_ROW0)
                if 0 <= idx < len(self.a.songs):
                    t = self.a.songs[idx]
                    eb = self.a.eng.book
                    mplaying = bool(eb and str(eb.get("id") or "").startswith("musicqueue"))
                    cur_path = ""
                    if mplaying and eb:
                        fs = eb.get("files") or []
                        if 0 <= self.a.eng.file_idx < len(fs):
                            cur_path = str(fs[self.a.eng.file_idx][0])
                    if mplaying and cur_path == t["path"]:
                        self.a.push(kit_player.PlayerScreen, self.a.eng)
                    else:
                        self.a.play_music(idx, shuffle=False)
                return
            if self.mode == "audio" and self.a.tab == 4:
                idx = h - HOT_ROW0
                if 0 <= idx < len(RADIO_STATIONS):
                    name, sub, url = RADIO_STATIONS[idx]
                    bk = {"id": f"radiostream-{idx}", "title": name, "author": sub, "cover": "", "cover_big": "",
                          "url": url, "ms": 0.0, "file": 0, "at": 0.0, "files": [[url, name, 0.0, 0.0]], "chs": []}
                    self.a.eng.on_notes = None
                    self.a.eng.play(bk, "audiobooks", at_file=0, at_ms=0.0)
                    self.a.push(kit_player.PlayerScreen, self.a.eng)
                return
            in_clips = (self.mode == "audio" and self.a.tab == 0 and self.a.pod_sub_tab == 2) or (self.mode == "podcasts" and self.a.pod_tab == 2)
            if in_clips:
                clips = self.a.all_clips()
                list_y = 204.0 if self.mode == "audio" else (HEADER_H + 88.0)
                per = max(1, int((dh - 76.0 - list_y) / 84.0))
                idx = self.page * per + (h - HOT_ROW0)
                if 0 <= idx < len(clips):
                    r = clips[idx]
                    hit = self.a.find_episode(r["id"])
                    if hit:
                        self.a.play_episode(hit[0], hit[1], open_player=True, at_s=r["ms"] / 1000.0)
                    else:
                        ab = self.a.find_abook(r["id"])
                        if ab:
                            self.a.play_abook(ab, open_player=True, at_s=r["ms"] / 1000.0)
                return
            eps = self.a.all_episodes()
            list_y = 204.0 if self.mode == "audio" else (HEADER_H + 128.0)
            per = max(1, int((dh - 76.0 - list_y) / 84.0))
            idx = self.page * per + (h - HOT_ROW0)
            if 0 <= idx < len(eps):
                sh, ep = eps[idx]
                self.a.play_episode(sh, ep, open_player=True)


# ---- Podcast Show / Notes / Search / Actions Screens ----------------------------------------------------------------
class PodcastShowScreen(Screen):
    name = "podcast_show"
    seen_name = True
    moves = True

    def __init__(self, app: AudioApp, show: dict[str, Any]):
        super().__init__(app)
        self.a = app
        self.show = show
        self.page = 0

    def enter(self) -> None:
        self.a.logm("open podcast_show")

    def draw(self, d: Draw) -> None:
        dw, dh = slate.DW, slate.DH
        d.clear(WHITE)
        d.header(self.a.fit_text(self.show.get("title") or "Show", SEMI, 14, dw - 240))
        eps = self.show.get("eps") or []
        y = HEADER_H + 14.0
        rh = 82.0
        per = max(1, int((dh - 76.0 - y) / rh))
        np = max(1, (len(eps) + per - 1) // per)
        self.page = max(0, min(np - 1, self.page))
        i0 = self.page * per
        for k in range(per):
            if i0 + k >= len(eps):
                break
            ep = eps[i0 + k]
            d.text_box(SEMI, 10.5, MARGIN, y + 6, dw - 2 * MARGIN, 36, LEFT, BLACK,
                       self.a.fit_text(ep.get("title") or "", SEMI, 10.5, dw - 2 * MARGIN))
            sub = _fmt_date(int(ep.get("pub") or 0))
            at_ms = float(ep.get("at") or 0)
            dur_ms = float(ep.get("ms") or 0)
            if ep.get("played") and at_ms <= 0:
                sub += " · Played"
            elif at_ms >= 5000:
                sub += f" · {kit_player.fmt_clock(dur_ms - at_ms)} left" if dur_ms > at_ms else f" · {kit_player.fmt_clock(at_ms)}"
            elif dur_ms > 0:
                sub += f" · {kit_player.fmt_clock(dur_ms)}"
            if not ep.get("have"):
                sub += " · Cloud"
            d.text_box(SANS, 9.0, MARGIN, y + 42, dw - 2 * MARGIN, 30, LEFT, DARK, sub)
            if at_ms >= 5000 and dur_ms > 0:
                frac = max(0.0, min(1.0, at_ms / dur_ms))
                d.fill_rect(MARGIN, y + rh - 6, (dw - 2 * MARGIN) * frac, 3.0, BLACK)
            d.hot(HOT_ROW0 + k, MARGIN, y, dw - 2 * MARGIN, rh - 4, 10)
            d.hline(MARGIN, dw - MARGIN, y + rh - 2, 1.0, LIGHT)
            y += rh
        d.pager(dh - 76.0, self.page, np)

    def event(self, e: Ev) -> None:
        eps = self.show.get("eps") or []
        per = max(1, int((slate.DH - 76.0 - (HEADER_H + 14.0)) / 82.0))
        np = max(1, (len(eps) + per - 1) // per)
        if e.type == "hold":
            if HOT_ROW0 <= e.hot < HOT_ROW0 + per:
                idx = self.page * per + (e.hot - HOT_ROW0)
                if 0 <= idx < len(eps):
                    self.a.backdrop()
                    self.a.push(PodcastActionsScreen, self.show, eps[idx])
            return
        res = pager_event(e, self.page, np, PG_WRAP | PG_POP)
        if res is not None:
            if res == -1:
                self.a.pop()
            else:
                self.page = res
                self.a.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.a.pop()
            return
        if HOT_ROW0 <= e.hot < HOT_ROW0 + per:
            idx = self.page * per + (e.hot - HOT_ROW0)
            if 0 <= idx < len(eps):
                self.a.play_episode(self.show, eps[idx], open_player=True)


class PodcastNotesScreen(Screen):
    name = "podcast_notes"
    seen_name = True

    def __init__(self, app: AudioApp, show: dict[str, Any], ep: dict[str, Any]):
        super().__init__(app)
        self.a = app
        self.show = show
        self.ep = ep
        self.text = ""
        self.page = 0
        self._pages: list[tuple[float, float]] = [(0.0, 1e7)]

    def enter(self) -> None:
        self.a.logm("open podcast_notes")
        self.text = self.a.pod_notes(self.show["id"], self.ep["id"]) or "No episode notes."
        self.page = 0
        self._pages = [(0.0, 1e7)]

    def _paginate(self, w: float, vh: float) -> list[tuple[float, float]]:
        raw = self.a.rich_cuts(w, self.text, 10.0, 1.0, 1)
        total_h = float(raw[0]) if raw else 0.0
        tops = [0.0] + [float(y) for y in raw[1:] if float(y) > 0.5]
        if total_h <= vh or len(tops) <= 1:
            return [(0.0, max(total_h + 1.0, vh))]
        pages: list[tuple[float, float]] = []
        y0 = 0.0
        for i in range(1, len(tops)):
            next_bot = tops[i + 1] if i + 1 < len(tops) else total_h
            if next_bot - y0 > vh and tops[i] > y0:
                pages.append((y0, tops[i]))
                y0 = tops[i]
        pages.append((y0, total_h + 1.0))
        return pages or [(0.0, total_h + 1.0)]

    def draw(self, d: Draw) -> None:
        dw, dh = slate.DW, slate.DH
        d.clear(WHITE)
        d.header("Episode notes")
        ty_end = d.text_wrap(BOLD, 13, MARGIN, HEADER_H + 18, dw - 2 * MARGIN, 3, 0, LEFT, BLACK, self.ep.get("title") or "")
        by = max(HEADER_H + 80.0, ty_end + 18.0)
        d.hline(MARGIN, dw - MARGIN, by - 10.0, 1.0, LIGHT)
        w = dw - 2 * MARGIN
        vh = (dh - 92.0) - by
        self._pages = self._paginate(w, vh)
        self.page = max(0, min(self.page, len(self._pages) - 1))
        y0, y1 = self._pages[self.page]
        d.rich(MARGIN, by, w, self.text, pt=10.0, y0=y0, y1=y1, style=1)
        d.dock_pages(self.page, len(self._pages))

    def event(self, e: Ev) -> None:
        res = pager_event(e, self.page, len(self._pages), PG_POP)
        if res is not None:
            if res == -1:
                self.a.pop()
            else:
                self.page = res
                self.a.redraw(RD_FAST)
            return
        if e.type == "tap" and e.hot == HOT_BACK:
            self.a.pop()


class PodcastSearchScreen(Screen):
    name = "podcast_search"
    seen_name = True

    def __init__(self, app: AudioApp):
        super().__init__(app)
        self.a = app
        self.results: list[dict[str, Any]] = []
        self.msg = ""

    def enter(self) -> None:
        self.a.logm("open podcast_search")
        q = os.environ.get("CYBERSLATE_POD_SEARCH") or ""
        if q:
            self.msg = f"Search results for “{q}”"

    def draw(self, d: Draw) -> None:
        dw = slate.DW
        d.clear(WHITE)
        d.header("Add a podcast")
        d.editor("pod_search", MARGIN, dw - 2 * MARGIN, 11.5, HEADER_H + 16, HEADER_H + 84, HEADER_H + 84,
                 kb=True, text=os.environ.get("CYBERSLATE_POD_SEARCH") or "", single=True)
        y = HEADER_H + 104.0
        if self.msg:
            d.text_box(SANS, 9.5, MARGIN, y, dw - 2 * MARGIN, 34, LEFT, DARK, self.msg)
            y += 40.0
        for i, r in enumerate(self.results[:4]):
            d.text_box(SEMI, 10.5, MARGIN, y, dw - 2 * MARGIN - 130, 56, LEFT, BLACK,
                       self.a.fit_text(r.get("collectionName") or "", SEMI, 10.5, dw - 2 * MARGIN - 130))
            d.small_button(HOT_ROW0 + i, dw - MARGIN - 120, y + 6, 120, 44, "Follow", 1)
            d.hline(MARGIN, dw - MARGIN, y + 58, 1.0, LIGHT)
            y += 62.0

    def event(self, e: Ev) -> None:
        if e.type == "enter":
            q = (e.text or "").strip()
            if not q:
                return
            if q.startswith("http://") or q.startswith("https://"):
                self.a.pod_mutate("add", feed=q, title=q, author="", art="")
                self.a.reload_all()
                self.a.pop()
                return
            self.msg = "Searching…"
            self.a.redraw(RD_FAST)
            url = "https://itunes.apple.com/search?media=podcast&limit=10&term=" + urllib.parse.quote(q)
            def got(r) -> None:
                if r.ok:
                    try:
                        self.results = (r.json() or {}).get("results") or []
                        self.msg = f"{len(self.results)} shows found"
                    except Exception:
                        self.msg = "Search failed"
                else:
                    self.msg = "Offline"
                self.a.redraw(RD_FAST)
            self.a.https(url, got)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.a.pop()
        elif HOT_ROW0 <= e.hot < HOT_ROW0 + len(self.results):
            r = self.results[e.hot - HOT_ROW0]
            if r.get("feedUrl"):
                self.a.pod_mutate("add", feed=r["feedUrl"], title=r.get("collectionName") or "",
                                  author=r.get("artistName") or "", art=r.get("artworkUrl600") or "")
                self.a.reload_all()
                self.a.toast("Subscribed")
                self.a.pop()


class PodcastActionsScreen(Screen):
    name = "podcast_actions"
    seen_name = True

    def __init__(self, app: AudioApp, show: dict[str, Any], ep: dict[str, Any] | None = None):
        super().__init__(app)
        self.a = app
        self.show = show
        self.ep = ep

    def enter(self) -> None:
        self.a.logm("open podcast_actions")

    def draw(self, d: Draw) -> None:
        dw, dh = slate.DW, slate.DH
        d.backdrop()
        if self.ep:
            w = min(600.0, dw - 2 * MARGIN)
            h = 430.0
            x, y = (dw - w) / 2.0, (dh - h) / 2.0
            d.card_frame(x, y, w, h)
            d.hot_plain(HOT_ACT_CARD, x, y, w, h)
            # Title + Show subtitle (positioned dynamically below wrapped title so zero overlap!)
            ty_end = d.text_wrap(BOLD, 12.0, x + 26, y + 22, w - 52, 2, 0, LEFT, BLACK, self.ep.get("title") or "")
            sub_y = max(y + 68.0, ty_end + 6.0)
            sub = self.show.get("title") or ""
            if self.ep.get("have"):
                sub += " · Downloaded"
            elif self.ep.get("played"):
                sub += " · Played"
            d.text_box(SANS, 9.0, x + 26, sub_y, w - 52, 28, LEFT, DARK, self.a.fit_text(sub, SANS, 9.0, w - 52))
            by = y + h - 224.0
            d.button(HOT_ACT_PLAY, x + 26, by, w - 52, 58, "Play from start", 1)
            by += 70.0
            played = bool(self.ep.get("played"))
            hw = (w - 52 - 12.0) / 2.0
            d.small_button(HOT_ACT_MARK, x + 26, by, hw, 56, "Mark unplayed" if played else "Mark as played", 0)
            d.small_button(HOT_ACT_NOTES, x + 26 + hw + 12.0, by, hw, 56, "Show notes", 0)
            by += 70.0
            del_lbl = "Delete download" if self.ep.get("have") else "Remove from queue"
            d.round_rect(x + 26, by, w - 52, 58, 16, WHITE)
            d.round_frame(x + 26, by, w - 52, 58, 16, 2.0, BLACK)
            kit.trash_icon(d, x + 64, by + 30, 30)
            d.text_box(SEMI, 10.2, x + 88, by, w - 120, 58, LEFT, BLACK, del_lbl)
            d.hot(HOT_ACT_DEL, x + 26, by, w - 52, 58, 16)
        else:
            w, h = min(580.0, dw - 2 * MARGIN), 280.0
            x, y = (dw - w) / 2.0, (dh - h) / 2.0
            d.card_frame(x, y, w, h)
            d.hot_plain(HOT_ACT_CARD, x, y, w, h)
            d.text_wrap(BOLD, 13.5, x + 28, y + 24, w - 56, 2, 0, LEFT, BLACK, self.show.get("title") or "")
            if self.show.get("author"):
                d.text_box(SANS, 9.5, x + 28, y + 96, w - 56, 30, LEFT, DARK,
                           self.a.fit_text(self.show["author"], SANS, 9.5, w - 56))
            d.button(HOT_ACT_UNSUB, x + 28, y + h - 94, w - 56, 64, "Unsubscribe", 0)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        h = e.hot
        if self.ep:
            if h == HOT_ACT_PLAY:
                self.a.pop()
                self.a.play_episode(self.show, self.ep, open_player=True, at_s=0.0)
                return
            if h == HOT_ACT_MARK:
                now_p = 0 if self.ep.get("played") else 1
                self.ep["played"] = now_p
                self.ep["at"] = 0.0
                if now_p:
                    self.ep["added"] = 0
                self.a.pod_mutate("ep_state", sid=self.show["id"], eid=self.ep["id"],
                                  played=now_p, at=0, added=0 if now_p else int(time.time()), when=int(time.time()))
                self.a.pop()
                self.a.redraw(RD_FAST)
                return
            if h == HOT_ACT_NOTES:
                self.a.replace_top(PodcastNotesScreen, self.show, self.ep)
                return
            if h == HOT_ACT_DEL:
                ep = self.ep
                sh = self.show
                if ep.get("have"):
                    def do_del() -> None:
                        self.a.pod_mutate("drop_file", sid=sh["id"], eid=ep["id"])
                        ep["have"] = 0
                        ep["at"] = 0.0
                        ep["added"] = 0
                        self.a.pod_mutate("ep_state", sid=sh["id"], eid=ep["id"], played=1, at=0, added=0, when=int(time.time()))
                        ep["played"] = 1
                        if self.a.eng and self.a.eng.book and self.a.eng.book.get("id") == ep["id"]:
                            self.a.eng.stop()
                        self.a.pop()
                        self.a.redraw(RD_FAST)
                    kit.Confirm.ask(self.a, e, "Delete download?", "Removes the downloaded audio file from this slate.", do_del)
                else:
                    ep["played"] = 1
                    ep["at"] = 0.0
                    ep["added"] = 0
                    self.a.pod_mutate("ep_state", sid=sh["id"], eid=ep["id"], played=1, at=0, added=0, when=int(time.time()))
                    self.a.pop()
                    self.a.redraw(RD_FAST)
                return
        elif h == HOT_ACT_UNSUB:
            kit.Confirm.ask(
                self.a, e, "Unsubscribe?", "Its downloaded episodes will be removed.",
                lambda: (self.a.pod_mutate("remove", sid=self.show["id"]), self.a.reload_all(), self.a.pop()),
            )
            return
        if h != HOT_ACT_CARD:
            self.app.pop()


class AudiobookActionsScreen(Screen):
    name = "audiobook_actions"
    seen_name = True

    def __init__(self, app: AudioApp, book: dict[str, Any]):
        super().__init__(app)
        self.a = app
        self.book = book

    def draw(self, d: Draw) -> None:
        dw, dh = slate.DW, slate.DH
        d.backdrop()
        w, h = min(580.0, dw - 2 * MARGIN), 320.0
        x, y = (dw - w) / 2.0, (dh - h) / 2.0
        d.card_frame(x, y, w, h)
        d.hot_plain(HOT_ACT_CARD, x, y, w, h)
        d.text_wrap(BOLD, 13.5, x + 28, y + 24, w - 56, 2, 0, LEFT, BLACK, self.book.get("title") or "")
        d.button(HOT_ACT_PLAY, x + 28, y + 120, w - 56, 68, "Play from start", 1)
        d.button(HOT_ACT_MARK, x + 28, y + 204, w - 56, 68, "Mark finished", 0)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_ACT_PLAY:
            self.a.pop()
            self.a.play_abook(self.book, at_s=0.0)
        elif e.hot == HOT_ACT_MARK:
            self.a.abook_save_place(self.book["id"], 0, 0.0, 1)
            self.a.reload_abooks()
            self.a.pop()
        elif e.hot != HOT_ACT_CARD:
            self.a.pop()


# ---- Add Audiobooks Source Picker & Direct Wi-Fi Hotspot Upload Screen ----------------------------------------------
class AddSourceScreen(Screen):
    name = "audiobook_source"
    seen_name = True

    def __init__(self, app: AudioApp):
        super().__init__(app)
        self.a = app

    def enter(self) -> None:
        self.a.logm("open audiobook_source")

    def draw(self, d: Draw) -> None:
        dw, dh = slate.DW, slate.DH
        d.backdrop()
        w, h = min(680.0, dw - 2 * MARGIN), 452.0
        x, y = (dw - w) / 2.0, (dh - h) / 2.0
        d.card_frame(x, y, w, h)
        d.hot_plain(HOT_SRC_CARD, x, y, w, h)
        d.text_box(BOLD, 14, x + 28, y + 22, w - 56, 44, LEFT, BLACK, "Add audio")
        rows = [
            (HOT_SRC_YT, "Search YouTube", "Download talks and lectures"),
            (HOT_SRC_WIFI, "Over Wi-Fi", "Upload from a phone on the same network"),
            (HOT_SRC_LS, "From the LocalSend app", "Send audio files straight from your phone"),
            (HOT_SRC_OWN, "Direct Wi-Fi hotspot", "No shared Wi-Fi needed — the slate makes its own"),
        ]
        ry = y + 80.0
        for hid, title, sub in rows:
            d.text_box(SEMI, 11.0, x + 28, ry + 6, w - 80, 34, LEFT, BLACK, title)
            d.text_box(SANS, 9.0, x + 28, ry + 40, w - 80, 28, LEFT, DARK, sub)
            d.text_box(SEMI, 13, x + w - 56, ry, 32, 80, RIGHT, DARK, "›")
            d.hot(hid, x + 16, ry, w - 32, 82, 12)
            d.hline(x + 28, x + w - 28, ry + 84, 1.0, LIGHT)
            ry += 88.0

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK or e.hot < 0:
            self.a.pop()
            return
        if e.hot == HOT_SRC_CARD:
            return
        if e.hot == HOT_SRC_YT:
            self.a.pop()
            self.a.open_app("youtube")
        elif e.hot == HOT_SRC_LS:
            self.a.pop()
            self.a.receive_audio()
        elif e.hot == HOT_SRC_WIFI:
            self.a.replace_top(AddUploadScreen, False)
        elif e.hot == HOT_SRC_OWN:
            self.a.replace_top(AddUploadScreen, True)


class AddUploadScreen(Screen):
    name = "audiobook_add"
    seen_name = True
    ticks = True

    def __init__(self, app: AudioApp, own_net: bool = False):
        super().__init__(app)
        self.a = app
        self.own_net = own_net
        self.code = f"{random.randint(1000, 9999)}"
        self.own_info: dict[str, Any] = {}
        self.was_up = False
        self.ended_msg = ""
        self.tick_ms = 500

    def enter(self) -> None:
        self.a.logm("open audiobook_add")
        if os.environ.get("CYBERSLATE_AB_ADD_OWN"):
            self.own_net = True
        if self.own_net and not os.environ.get("CYBERSLATE_AB_ADD_DEMO"):
            self.a.ownnet(True, "audiobooks")
        self.a.ab_serve(True, self.code, "8088", "", lambda _l: self.a.redraw(RD_FAST))
        self.own_info = self.a.ownnet_get()

    def leave(self) -> None:
        self.a.ab_serve(False)
        if self.own_net:
            self.a.ownnet(False, "audiobooks")

    def tick(self) -> None:
        if not self.own_net:
            return
        ni = self.a.ownnet_get()
        st = int(ni.get("state") or 0)
        if st == 2:
            self.was_up = True
        if self.was_up and st != 2 and not self.ended_msg:
            self.ended_msg = "The slate's own network was ended at the control center."
        if ni != self.own_info or self.ended_msg:
            self.own_info = ni
            self.app.redraw(RD_FAST)

    def draw(self, d: Draw) -> None:
        dw = slate.DW
        d.clear(WHITE)
        d.header("Add audiobooks")
        y = HEADER_H + 24.0
        demo = bool(os.environ.get("CYBERSLATE_AB_ADD_DEMO"))
        if self.own_net:
            ssid = "CyberSlate-DEMO" if demo else (self.own_info.get("ssid") or "Starting…")
            psk = "demo123456" if demo else (self.own_info.get("psk") or "")
            ip = "10.42.0.1" if demo else (self.own_info.get("ip") or "10.42.0.1")
            if self.ended_msg:
                d.text_wrap(SEMI, 12.0, MARGIN, y + 60, dw - 2 * MARGIN, 3, 0, CENTRE, BLACK, self.ended_msg)
                return
            d.text_box(BOLD, 14, MARGIN, y, dw - 2 * MARGIN, 44, LEFT, BLACK, f"1. Join Wi-Fi: {ssid}")
            d.text_box(SANS, 11, MARGIN, y + 48, dw - 2 * MARGIN, 36, LEFT, DARK, f"Password: {psk}")
            d.text_box(BOLD, 14, MARGIN, y + 110, dw - 2 * MARGIN, 44, LEFT, BLACK, f"2. Open http://{ip}:8088")
            d.text_box(SANS, 10.5, MARGIN, y + 158, dw - 2 * MARGIN, 36, LEFT, DARK, f"Upload code: {self.code}")
        else:
            ip = "192.168.1.42" if demo else (self.a.wifi()[2] or "127.0.0.1")
            d.text_box(BOLD, 14, MARGIN, y, dw - 2 * MARGIN, 44, CENTRE, BLACK, f"Open http://{ip}:8088")
            d.text_box(SANS, 11, MARGIN, y + 54, dw - 2 * MARGIN, 36, CENTRE, DARK, f"Upload code: {self.code}")
            d.qr(f"http://{ip}:8088/?code={self.code}", (dw - 260) / 2, y + 120, 260)

    def event(self, e: Ev) -> None:
        if e.type == "tap" and e.hot == HOT_BACK:
            self.a.pop()


# ---- Audio Settings Screen (name = "audio_settings") ----------------------------------------------------------------
class AudioSettingsScreen(Screen):
    name = "audio_settings"
    seen_name = True

    def __init__(self, app: AudioApp):
        super().__init__(app)
        self.a = app

    def enter(self) -> None:
        self.a._ensure_init()
        self.a.logm("open app_info")

    def _save_both(self) -> None:
        assert self.a.eng is not None
        c = self.a.eng.conf
        for name in ("podcasts", "audiobooks"):
            c.conf_name = name
            c.save()
        c.conf_name = self.a.eng.kind

    def draw(self, d: Draw) -> None:
        self.a._ensure_init()
        assert self.a.eng is not None
        c = self.a.eng.conf
        dw = slate.DW
        d.clear(WHITE)
        d.header("Audio")
        y = HEADER_H + 20.0
        w = dw - 2 * MARGIN
        d.text_box(SEMI, 9.0, MARGIN, y, w, 30, LEFT, DARK, "SKIP BUTTONS")
        y += 40.0
        lbls = [f"{s} s" for s in kit_player.SKIP_CHOICES]
        bsel = kit_player.SKIP_CHOICES.index(c.back_s) if c.back_s in kit_player.SKIP_CHOICES else 2
        fsel = kit_player.SKIP_CHOICES.index(c.fwd_s) if c.fwd_s in kit_player.SKIP_CHOICES else 2
        d.text_box(SEMI, 10.5, MARGIN, y, 180, 56, LEFT, BLACK, "Skip back")
        d.segmented_pill(HOT_S_BACK0, MARGIN + 190, y, w - 190, 56, lbls, bsel)
        y += 74.0
        d.text_box(SEMI, 10.5, MARGIN, y, 180, 56, LEFT, BLACK, "Skip forward")
        d.segmented_pill(HOT_S_FWD0, MARGIN + 190, y, w - 190, 56, lbls, fsel)
        # Smart Speed row at y = 530..596 (center y = 563): ONLY the toggle pill on the right is tappable!
        sy = 530.0
        d.hline(MARGIN, dw - MARGIN, sy - 10, 1.0, LIGHT)
        d.text_box(SEMI, 10.8, MARGIN, sy, w - 160, 36, LEFT, BLACK, "Smart Speed")
        d.text_box(SANS, 9.0, MARGIN, sy + 34, w - 160, 28, LEFT, DARK, "Shortens silences without distorting voices")
        d.switch_pill(dw - MARGIN - 112, sy + 6, bool(c.smart))
        d.hot(HOT_S_SMART, dw - MARGIN - 120, sy, 128, 66, 30)
        # Voice Boost row below
        by = 612.0
        d.hline(MARGIN, dw - MARGIN, by - 10, 1.0, LIGHT)
        d.text_box(SEMI, 10.8, MARGIN, by, w - 160, 36, LEFT, BLACK, "Voice Boost")
        d.text_box(SANS, 9.0, MARGIN, by + 34, w - 160, 28, LEFT, DARK, "Evens out quiet and loud speakers")
        d.switch_pill(dw - MARGIN - 112, by + 6, bool(c.boost))
        d.hot(HOT_S_BOOST, dw - MARGIN - 120, by, 128, 66, 30)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.a.pop()
            return
        assert self.a.eng is not None
        c = self.a.eng.conf
        if HOT_S_BACK0 <= e.hot < HOT_S_BACK0 + len(kit_player.SKIP_CHOICES):
            c.back_s = kit_player.SKIP_CHOICES[e.hot - HOT_S_BACK0]
            self._save_both()
            self.a.redraw(RD_FAST)
        elif HOT_S_FWD0 <= e.hot < HOT_S_FWD0 + len(kit_player.SKIP_CHOICES):
            c.fwd_s = kit_player.SKIP_CHOICES[e.hot - HOT_S_FWD0]
            self._save_both()
            self.a.redraw(RD_FAST)
        elif e.hot == HOT_S_SMART:
            c.smart = 0 if c.smart else 1
            self._save_both()
            self.a.eng.send_fx()
            self.a.redraw(RD_FAST)
        elif e.hot == HOT_S_BOOST:
            c.boost = 0 if c.boost else 1
            self._save_both()
            self.a.eng.send_fx()
            self.a.redraw(RD_FAST)


# ---- Deep links & shots.sh `audio/podcasts/audiobooks+SCREEN` hooks -------------------------------------------------
def goto_podcasts(a: AudioApp) -> None:
    a._ensure_init()
    a.replace_top(AudioHomeScreen, "podcasts")


def goto_audiobooks(a: AudioApp) -> None:
    a._ensure_init()
    a.replace_top(AudioHomeScreen, "audiobooks")


def goto_music(a: AudioApp) -> None:
    a._ensure_init()
    a.tab = 3
    a.replace_top(AudioHomeScreen, "audio")


def goto_youtube(a: AudioApp) -> None:
    a.open_app("youtube")


def goto_radio(a: AudioApp) -> None:
    a._ensure_init()
    a.tab = 4
    a.replace_top(AudioHomeScreen, "audio")


def goto_audiobook(a: AudioApp) -> None:
    a._ensure_init()
    assert a.eng is not None
    if os.environ.get("CYBERSLATE_AB_PLAYING"):
        a.eng.playing = 1
    a.push(kit_player.PlayerScreen, a.eng)


def goto_audiobook_contents(a: AudioApp) -> None:
    a._ensure_init()
    assert a.eng is not None
    a.push(kit_player.ContentsBookmarksScreen, a.eng)


def goto_audiobook_sleep(a: AudioApp) -> None:
    a._ensure_init()
    assert a.eng is not None
    a.backdrop()
    a.push(kit_player.SleepTimerScreen, a.eng)


def goto_audiobook_headphones(a: AudioApp) -> None:
    a._ensure_init()
    a.out_card("audiobooks", True, name="audiobook_headphones")


def goto_audiobook_effects(a: AudioApp) -> None:
    a._ensure_init()
    assert a.eng is not None
    a.backdrop()
    a.push(kit_player.EffectsScreen, a.eng)


def goto_audiobook_actions(a: AudioApp) -> None:
    a._ensure_init()
    if a.abooks:
        a.backdrop()
        a.push(AudiobookActionsScreen, a.abooks[0])


def goto_audiobook_add(a: AudioApp) -> None:
    a._ensure_init()
    a.push(AddUploadScreen, bool(os.environ.get("CYBERSLATE_AB_ADD_OWN")))


def goto_audiobook_source(a: AudioApp) -> None:
    a._ensure_init()
    a.backdrop()
    a.push(AddSourceScreen)


def goto_podcast_show(a: AudioApp) -> None:
    a._ensure_init()
    shows = a.pods.get("shows") or []
    if shows:
        a.push(PodcastShowScreen, shows[0])


def goto_podcast_search(a: AudioApp) -> None:
    a._ensure_init()
    a.push(PodcastSearchScreen)


def goto_podcast_notes(a: AudioApp) -> None:
    a._ensure_init()
    eps = a.all_episodes()
    if eps:
        a.push(PodcastNotesScreen, eps[0][0], eps[0][1])


def goto_podcast_actions(a: AudioApp) -> None:
    a._ensure_init()
    shows = a.pods.get("shows") or []
    if shows:
        a.backdrop()
        a.push(PodcastActionsScreen, shows[0], None)


def goto_open(a: AudioApp) -> None:
    if a._pending_resume is not None:
        it, a._pending_resume = a._pending_resume, None
        a._apply_resume(it)
    else:
        a._on_inbox(a)


def goto_player_mark(a: AudioApp) -> None:
    a._ensure_init()
    a.player_mark("0:12", True, lambda _w, _t: None)


def goto_settings(a: AudioApp) -> None:
    a._ensure_init()
    a.push(AudioSettingsScreen)


app = AudioApp()
