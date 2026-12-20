"""
Music — the user's own songs, played through Bluetooth headphones.

The library is whatever is under app.data/library/ (on the Kindle /mnt/us/cyberslate/music/library/, a folder per album or
mix: copied there over SSH or USB), every .mp3, .m4a, .m4b, .mp4 and .wav in it, looked at again when the app comes to
the front and a folder changed. A song's artist and title come from its file's name ("Artist - Title.mp3"; no " - ":
the folder's name is the artist).

Songs: every song, by artist, under a letter heading (A–Z jumps to one); Shuffle plays them all in a random order. A tap
on a song plays it and then the ones after it (or, shuffled, the rest in a random order). The player at the foot shows
what plays (⏯ ⏭; a tap on it opens Now Playing: the bar to scrub, ⏮ 15 ⏯ 15 ⏭, Shuffle, Repeat).

Closing Music to Apps pauses playback and saves the current song and position (matching every other CyberSlate
audio app). The headphones' buttons: Play toggles, Pause/Stop pause, Next/Previous a song. Another sound taking the
headphones (a call, dictation) pauses it where it was.

Files (app.data): library/ (the songs: the user's), state.json (the queue, the song and the place, Shuffle, Repeat:
written at each change and every 15 s while it plays), lengths.json (each song's length once heard: {rel: ms}).
"""
import json
import os
import random
import re
import time
from typing import Any, TypedDict

import kit
import slate
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, PALE, RD_FAST, RD_QUIET, RIGHT,
                   SANS, SEMI, WHITE, Draw, Ev, log)

EXTS = (".mp3", ".m4a", ".m4b", ".mp4", ".wav")
ROW_H = 100.0
MINI_H = 116.0
SAVE_EVERY_S = 15.0
REPEAT_NAMES = ("Off", "All", "One")
HOT_SHUFFLE, HOT_AZ, HOT_MINI, HOT_MINI_PLAY, HOT_MINI_NEXT = 1, 2, 3, 4, 5
HOT_PREV, HOT_BACK15, HOT_PLAY, HOT_FWD15, HOT_NEXT, HOT_SCRUB, HOT_SHUF, HOT_REPEAT = 10, 11, 12, 13, 14, 15, 16, 17
HOT_LETTER0 = 100


class Track(TypedDict):
    """A song: its path under library/ (its key everywhere), and what its name says."""
    rel: str
    artist: str
    title: str


def track_of(rel: str) -> Track:
    """REL's artist and title, from its file's name ("Artist - Title.mp3"), else its folder's."""
    stem = " ".join(os.path.splitext(os.path.basename(rel))[0].replace("_", " ").split())
    m = re.match(r"^(.+?)\s*-\s+(.+)$", stem)
    if m: return {"rel": rel, "artist": m.group(1).strip(), "title": m.group(2).strip()}
    folder = " ".join(os.path.basename(os.path.dirname(rel)).split())
    return {"rel": rel, "artist": folder, "title": stem}


def sort_key(t: Track) -> tuple:
    a = t["artist"].lower()
    a = a[4:] if a.startswith("the ") else a
    return (a, t["title"].lower())


def letter(t: Track) -> str:
    """The heading a song is under: its artist's first letter, "#" for anything else."""
    k = sort_key(t)[0][:1].upper()
    return k if "A" <= k <= "Z" else "#"


def clock(ms: float) -> str:
    s = int(max(0, ms) // 1000)
    return "%d:%02d:%02d" % (s // 3600, s // 60 % 60, s % 60) if s >= 3600 else "%d:%02d" % (s // 60, s % 60)


PREVIEW_SONGS = ["Aurora Lane - Glass Harbour", "Aurora Lane - Night Ferry", "Bright Static - Paper Moons",
                 "Bright Static - Slow Orbit (Tidewater Remix)", "Cedar & Pine - Hollow Hills", "Delta Fox - Warm Current",
                 "Delta Fox - Low Tide", "Ember Coast - Lanterns", "Fable Kids - Morning Radio", "Granite Bloom - Echoes"]


class Music(kit.App):
    """The library, the queue and the player: everything that goes on while no screen is open lives here."""
    tracks: "list[Track]"           # every song, in the list's order
    by_rel: "dict[str, Track]"
    queue: "list[str]"              # what plays, in order (rels): the list from the song tapped, or shuffled
    qi: int                         # the song in the queue that plays or is cued (-1: none)
    ms: float                       # where it is in that song
    lengths: "dict[str, float]"     # a song's length, once it was heard
    playing: bool                   # the player has the song (playing or paused)
    paused: bool
    shuffle: bool
    repeat: int                     # 0 off, 1 all, 2 one
    sig: tuple                      # the library's folders and their times: changed → looked at again
    saved_at: float
    errors: int                     # songs in a row that couldn't be played (all of them: stop)

    def setup(self) -> None:
        self.queue, self.qi, self.ms, self.lengths = [], -1, 0.0, {}
        self.playing = self.paused = self.shuffle = False
        self.repeat, self.sig, self.saved_at, self.errors = 0, (), 0.0, 0
        self.tracks, self.by_rel = [], {}
        if self.preview:
            self.set_tracks([track_of("Preview/%s.mp3" % s) for s in PREVIEW_SONGS])
            self.queue, self.qi, self.ms = [t["rel"] for t in self.tracks], 3, 83000.0
            self.lengths = {self.queue[3]: 214000.0}
            return
        self.load()
        self.scan()

    # ---- the library ----------------------------------------------------------------------------------------------
    def lib(self) -> str: return os.path.join(self.data, "library")

    def lib_sig(self) -> tuple:
        out = []
        for root, dirs, _ in os.walk(self.lib()):
            dirs[:] = sorted(x for x in dirs if not x.startswith("."))
            try: out.append((os.path.relpath(root, self.lib()), int(os.stat(root).st_mtime_ns)))
            except OSError: pass
        return tuple(out)

    def scan(self) -> None:
        """The songs under library/ (cached in .library_index.json by folder mtimes), in the list's order."""
        os.makedirs(self.lib(), exist_ok=True)
        t0 = time.monotonic()
        sig = self.lib_sig()
        idx_path = os.path.join(self.data, ".library_index.json")
        sig_list = [[r, m] for r, m in sig]
        try:
            with open(idx_path, encoding="utf-8") as f:
                raw = json.load(f)
            if isinstance(raw, dict) and raw.get("v") == 1 and raw.get("sig") == sig_list and isinstance(raw.get("tracks"), list):
                self.set_tracks(raw["tracks"])
                self.sig = sig
                self.queue = [r for r in self.queue if r in self.by_rel]
                if self.qi >= len(self.queue): self.qi = len(self.queue) - 1
                log("library: %d songs cached (%.2f s)" % (len(self.tracks), time.monotonic() - t0))
                return
        except (OSError, ValueError):
            pass
        found = []
        sig_rows = []
        for root, dirs, files in os.walk(self.lib()):
            dirs[:] = sorted(x for x in dirs if not x.startswith("."))
            try: sig_rows.append((os.path.relpath(root, self.lib()), int(os.stat(root).st_mtime_ns)))
            except OSError: pass
            for f in files:
                if not f.startswith(".") and f.lower().endswith(EXTS):
                    found.append(track_of(os.path.relpath(os.path.join(root, f), self.lib())))
        self.set_tracks(found)
        self.sig = tuple(sig_rows)
        self.queue = [r for r in self.queue if r in self.by_rel]
        if self.qi >= len(self.queue): self.qi = len(self.queue) - 1
        try:
            with open(idx_path + ".tmp", "w", encoding="utf-8") as f:
                json.dump({"v": 1, "sig": [[r, m] for r, m in self.sig], "tracks": self.tracks}, f, ensure_ascii=False, separators=(",", ":"))
            os.replace(idx_path + ".tmp", idx_path)
        except OSError:
            pass
        log("library: %d songs (%.2f s)" % (len(self.tracks), time.monotonic() - t0))

    def set_tracks(self, ts: "list[Track]") -> None:
        self.tracks = sorted(ts, key=sort_key)
        self.by_rel = {t["rel"]: t for t in self.tracks}

    def rescan_if_changed(self) -> None:
        if not self.preview and self.lib_sig() != self.sig: self.scan()

    # ---- what is kept ---------------------------------------------------------------------------------------------
    def load(self) -> None:
        try:
            with open(os.path.join(self.data, "state.json"), encoding="utf-8") as f: s = json.load(f)
            self.queue = [str(r) for r in s.get("queue", [])]
            self.qi = int(s.get("qi", -1))
            self.ms = float(s.get("ms", 0))
            self.shuffle = bool(s.get("shuffle", False))
            self.repeat = int(s.get("repeat", 0)) % 3
        except (OSError, ValueError, TypeError, AttributeError): pass
        try:
            with open(os.path.join(self.data, "lengths.json"), encoding="utf-8") as f: self.lengths = {str(k): float(v) for k, v in json.load(f).items()}
        except (OSError, ValueError, TypeError, AttributeError): self.lengths = {}

    def write(self, name: str, obj: Any) -> None:
        if self.preview: return
        p = os.path.join(self.data, name)
        with open(p + ".tmp", "w", encoding="utf-8") as f: json.dump(obj, f, ensure_ascii=False)
        os.replace(p + ".tmp", p)

    def save(self) -> None:
        self.saved_at = time.monotonic()
        self.write("state.json", {"queue": self.queue, "qi": self.qi, "ms": int(self.ms), "shuffle": self.shuffle, "repeat": self.repeat})

    # ---- the queue ------------------------------------------------------------------------------------------------
    def cur(self) -> "Track | None":
        return self.by_rel.get(self.queue[self.qi]) if 0 <= self.qi < len(self.queue) else None

    def next_track(self) -> "Track | None":
        if self.repeat == 2: return self.cur()
        if self.qi + 1 < len(self.queue): return self.by_rel.get(self.queue[self.qi + 1])
        return self.by_rel.get(self.queue[0]) if self.repeat == 1 and self.queue and not self.shuffle else None

    def length(self) -> float:
        t = self.cur()
        return self.lengths.get(t["rel"], 0.0) if t else 0.0

    def start(self, rel: str) -> None:
        """REL tapped in the list: it plays, then the list after it (shuffled: the rest in a random order)."""
        order = [t["rel"] for t in self.tracks]
        if self.shuffle:
            rest = [r for r in order if r != rel]
            random.shuffle(rest)
            self.queue, self.qi = [rel] + rest, 0
        else: self.queue, self.qi = order, order.index(rel)
        self.play_at(self.qi, 0)

    def shuffle_all(self) -> None:
        if not self.tracks: return
        self.shuffle = True
        self.queue = [t["rel"] for t in self.tracks]
        random.shuffle(self.queue)
        self.play_at(0, 0)

    def set_shuffle(self, on: bool) -> None:
        """Shuffle turned over: what's after the song playing is shuffled, or back in the list's order from it."""
        self.shuffle = on
        t = self.cur()
        order = [x["rel"] for x in self.tracks]
        if t and on:
            rest = [r for r in order if r != t["rel"]]
            random.shuffle(rest)
            self.queue, self.qi = [t["rel"]] + rest, 0
        elif t: self.queue, self.qi = order, order.index(t["rel"])
        self.save()

    # ---- the player -----------------------------------------------------------------------------------------------
    def play_at(self, qi: int, ms: float) -> None:
        if not 0 <= qi < len(self.queue): return
        self.qi, self.ms = qi, max(0.0, ms)
        t = self.cur()
        if not t: return
        if self.preview: self.playing, self.paused = True, False; return
        self.playing, self.paused = True, False
        self.play(os.path.join(self.lib(), t["rel"]), self.on_sound, at=self.ms)
        log("plays %s (%d of %d)" % (t["rel"], self.qi + 1, len(self.queue)))
        self.save()
        self.changed()

    def toggle(self) -> None:
        if self.playing and not self.paused:
            self.play_pause(); self.paused = True; self.save()
        elif self.playing: self.play_resume(); self.paused = False
        elif self.cur(): self.play_at(self.qi, self.ms if self.ms < self.length() - 2000 or not self.length() else 0)
        elif self.tracks: self.start(self.tracks[0]["rel"])
        self.changed()

    def skip(self, by: int, auto: bool = False) -> None:
        """The next song (BY 1) or the one before (-1). AUTO: the last one ended by itself."""
        if not self.queue: return
        if by < 0 and self.ms > 3000 and not auto:   # (a few seconds in: back to its start, as players do)
            self.seek(0); return
        if auto and self.repeat == 2: self.play_at(self.qi, 0); return
        i = self.qi + by
        if i >= len(self.queue):
            if self.shuffle and self.repeat == 1:
                random.shuffle(self.queue); i = 0
            elif self.repeat == 1 or not auto: i = 0
            else:   # (the end of the queue: cued at its first song, stopped)
                self.stop_player(); self.qi, self.ms = 0, 0.0; self.save(); self.changed(); return
        i = max(0, i)
        if self.playing and not self.paused or auto: self.play_at(i, 0)
        else:
            self.stop_player(); self.qi, self.ms = i, 0.0; self.save(); self.changed()

    def seek(self, ms: float) -> None:
        n = self.length()
        self.ms = max(0.0, min(ms, n - 1000) if n else ms)
        if self.playing and not self.paused: self.play_seek(self.ms)
        elif self.playing: self.play_at(self.qi, self.ms)
        self.changed()

    def stop_player(self) -> None:
        if self.playing: self.play_stop()
        self.playing = self.paused = False

    def on_sound(self, what: str, v: Any) -> None:
        t = self.cur()
        if what == "pos":
            self.ms, self.errors = float(v or 0), 0
            if time.monotonic() - self.saved_at > SAVE_EVERY_S: self.save()
            s = self.top() if self.visible else None
            if isinstance(s, NowPlaying): s.pos_changed()
        elif what == "len" and t:
            self.lengths[t["rel"]] = float(v or 0)
            self.write("lengths.json", self.lengths)
            self.changed()
        elif what == "button":
            b = int(v or 0)
            if b == 0: self.toggle()
            elif b in (1, 2):
                if self.playing and not self.paused: self.toggle()
            elif b in (3, 4): self.skip(1 if b == 3 else -1)
        elif what == "end":
            self.playing = self.paused = False
            if str(v) == "1":   # (another sound took the headphones: stopped where it was)
                log("another sound took the headphones")
                self.save(); self.changed(); return
            self.skip(1, auto=True)
        elif what == "err":
            self.playing = self.paused = False
            log("can't play %s: %s" % (t["rel"] if t else "?", v))
            if str(v).startswith("It can't") and self.errors < min(20, len(self.queue)):   # (a song it can't read: the next)
                self.errors += 1
                self.skip(1, auto=True)
                return
            if self.visible: self.toast(str(v))
            self.changed()

    def changed(self) -> None:
        if self.visible and self.stack: self.redraw(RD_FAST)


# ---- drawing ---------------------------------------------------------------------------------------------------------
def play_glyph(d: Draw, cx: float, cy: float, s: float, playing: bool, g: int = BLACK) -> None:
    """⏸ (PLAYING) or ▶, S high, centred."""
    if playing:
        w = s * 0.28
        d.fill_rect(cx - s * 0.36, cy - s / 2, w, s, g)
        d.fill_rect(cx + s * 0.36 - w, cy - s / 2, w, s, g)
    else: d.polygon([cx - s * 0.36, cy - s / 2, cx + s * 0.52, cy, cx - s * 0.36, cy + s / 2], g)


def next_glyph(d: Draw, cx: float, cy: float, s: float, g: int = BLACK) -> None:
    d.polygon([cx - s * 0.5, cy - s / 2, cx + s * 0.25, cy, cx - s * 0.5, cy + s / 2], g)
    d.fill_rect(cx + s * 0.25, cy - s / 2, s * 0.18, s, g)


def round_button(d: Draw, hot: int, cx: float, cy: float, r: float) -> None:
    """A ring with its touch area the same disc (the highlight is the button's shape)."""
    d.ring(cx, cy, r, 3, BLACK)
    d.hot(hot, cx - r, cy - r, 2 * r, 2 * r, r)


def record_art(d: Draw, cx: float, cy: float, r: float) -> None:
    """A record: black, its grooves, a center label (crimson on color panels, white on monochrome), the hole."""
    d.disc(cx, cy, r, BLACK)
    for k in (0.86, 0.72, 0.58):
        d.ring(cx, cy, r * k, 2, DARK)
    d.disc(cx, cy, r * 0.34, WHITE)
    if d.app.color:
        with d.tint(196, 44, 72):
            d.disc(cx, cy, r * 0.33, 0x22)
        d.ring(cx, cy, r * 0.24, 2, WHITE)
    else:
        d.ring(cx, cy, r * 0.24, 2, LIGHT)
    d.disc(cx, cy, r * 0.05, BLACK)


def mini_player(d: Draw, app: Music) -> None:
    """The band at the foot of Songs: what plays, ⏯ ⏭; a tap on its words opens Now Playing."""
    t = app.cur()
    if not t: return
    y0 = DH - MINI_H
    d.fill_rect(0, y0, DW, MINI_H, WHITE)
    d.hline(0, DW, y0, 2, BLACK)
    tw = DW - 2 * MARGIN - 200
    d.text_box(SEMI, 11, MARGIN, y0 + 20, tw, 40, LEFT, BLACK, app.fit_text(t["title"], SEMI, 11, tw))
    d.text_box(SANS, 9, MARGIN, y0 + 62, tw, 34, LEFT, DARK, app.fit_text(t["artist"] or "Unknown artist", SANS, 9, tw))
    d.hot_plain(HOT_MINI, 0, y0 + 4, MARGIN + tw, MINI_H - 4)
    cy, r = y0 + MINI_H / 2 + 1, 40.0
    px, nx = DW - MARGIN - 142, DW - MARGIN - 40
    round_button(d, HOT_MINI_PLAY, px, cy, r)
    play_glyph(d, px + (0 if app.playing and not app.paused else 3), cy, 30, app.playing and not app.paused)
    round_button(d, HOT_MINI_NEXT, nx, cy, r)
    next_glyph(d, nx, cy, 26)


# ---- the screens -----------------------------------------------------------------------------------------------------
class Songs(kit.ListScreen):
    """Every song by artist, a letter heading where the letter changes; the player at the foot."""
    name = "songs"
    title = "Music"
    app: Music

    def enter(self) -> None:
        kit.ListScreen.enter(self)
        t = self.app.cur()
        if t: self.show(t)

    def resume(self) -> None:
        self.app.rescan_if_changed()

    def leave(self) -> None:
        if self.app.playing:
            self.app.save()
            self.app.stop_player()

    def buttons(self) -> "list[tuple[str, int]]":
        return [("Shuffle", HOT_SHUFFLE), ("A–Z", HOT_AZ)] if self.app.tracks else []

    def items(self) -> list: return self.app.tracks
    def section(self, t: Track) -> str: return letter(t)
    def row_h(self, t: Track) -> float: return ROW_H
    def same(self, t: Track, shown: Track) -> bool: return t["rel"] == shown["rel"]
    def view_bottom(self) -> float: return DH - MINI_H if self.app.cur() else DH

    def draw_row(self, d: Draw, t: Track, y: float, h: float) -> None:
        a = self.app
        now = a.cur()
        on = now is not None and now["rel"] == t["rel"]
        tw = DW - 2 * MARGIN - (50 if on else 0)
        d.text_box(BOLD if on else SEMI, 11, MARGIN, y + 14, tw, 40, LEFT, BLACK, a.fit_text(t["title"], BOLD if on else SEMI, 11, tw))
        d.text_box(SANS, 9, MARGIN, y + 54, tw, 34, LEFT, DARK, a.fit_text(t["artist"] or "Unknown artist", SANS, 9, tw))
        if on: play_glyph(d, DW - MARGIN - 14, y + h / 2, 22, False, BLACK if a.playing and not a.paused else GRAY)
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, PALE)

    def draw_empty(self, d: Draw) -> None:
        d.text_box(SEMI, 15, MARGIN, 330, DW - 2 * MARGIN, 60, CENTRE, BLACK, "No music yet")
        d.text_wrap(SANS, 11, MARGIN + 30, 410, DW - 2 * MARGIN - 60, 0, 0, CENTRE, DARK,
                    "Copy your MP3s (or M4As) into the folder cyberslate/music/library on the Kindle, a folder for each "
                    "album or mix. They show here the next time Music opens.")

    def draw_over(self, d: Draw) -> None: mini_player(d, self.app)

    def on_row(self, t: Track) -> None: self.app.start(t["rel"])

    def on_button(self, id: int) -> None:
        a = self.app
        if id == HOT_SHUFFLE: a.shuffle_all()
        elif id == HOT_AZ: a.push(Letters, self)
        elif id == HOT_MINI: a.push(NowPlaying)
        elif id == HOT_MINI_PLAY: a.toggle()
        elif id == HOT_MINI_NEXT: a.skip(1)

    def jump(self, ch: str) -> None:
        """To letter CH's heading (from A–Z)."""
        self.build()
        for kind, it, y, _h in self.ents:
            if kind == "head" and it == ch: self.off = self.stop(y, 0); return


class Letters(kit.KitScreen):
    """A–Z: the letters that have songs; a tap goes to its heading in Songs."""
    name = "letters"
    app: Music

    def __init__(self, app: Music, songs: Songs) -> None:
        kit.KitScreen.__init__(self, app)
        self.songs = songs

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Go to")
        have = {letter(t) for t in self.app.tracks}
        cols, size, gap = 5, 116.0, 18.0
        x0 = (DW - cols * size - (cols - 1) * gap) / 2
        for i, ch in enumerate("ABCDEFGHIJKLMNOPQRSTUVWXYZ#"):
            x, y = x0 + (i % cols) * (size + gap), HEADER_H + 30 + (i // cols) * (size + gap)
            if ch in have:
                d.round_frame(x, y, size, size, 18, 3, BLACK)
                d.text_box(SEMI, 20, x, y, size, size, CENTRE, BLACK, ch)
                d.hot(HOT_LETTER0 + i, x, y, size, size, 18)
            else: d.text_box(SANS, 20, x, y, size, size, CENTRE, LIGHT, ch)

    def tap(self, hot: int, e: Ev) -> None:
        i = hot - HOT_LETTER0
        if 0 <= i < 27:
            self.songs.jump("ABCDEFGHIJKLMNOPQRSTUVWXYZ#"[i])
            self.app.pop()


class NowPlaying(kit.KitScreen):
    """The song playing: a record, its title and artist, the bar (a tap moves there), ⏮ 15 ⏯ 15 ⏭, Shuffle, Repeat,
    and what comes next."""
    name = "now"
    app: Music
    ART_Y, ART_R = HEADER_H + 190, 150.0
    TITLE_Y = HEADER_H + 370
    BAR_Y = HEADER_H + 540
    TRANSPORT_Y = HEADER_H + 680
    ROW_Y = HEADER_H + 790

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Now Playing")
        t = a.cur()
        if not t:
            d.text_box(SEMI, 15, MARGIN, 400, DW - 2 * MARGIN, 60, CENTRE, DARK, "Nothing playing")
            return
        record_art(d, DW / 2, self.ART_Y, self.ART_R)
        ay = d.text_wrap(SEMI, 15, MARGIN, self.TITLE_Y, DW - 2 * MARGIN, 2, 0, CENTRE, BLACK, t["title"])
        d.text_box(SANS, 11, MARGIN, ay + 6, DW - 2 * MARGIN, 40, CENTRE, DARK,
                   a.fit_text(t["artist"] or "Unknown artist", SANS, 11, DW - 2 * MARGIN))
        self.draw_bar(d)
        playing = a.playing and not a.paused
        d.ptransport(self.TRANSPORT_Y, playing, HOT_PREV, HOT_BACK15, HOT_PLAY, HOT_FWD15, HOT_NEXT, 15, 15,
                     BLACK if a.next_track() else LIGHT)
        bw, gap = 300.0, 30.0
        x0 = (DW - 2 * bw - gap) / 2
        d.small_button(HOT_SHUF, x0, self.ROW_Y, bw, 64, "Shuffle: %s" % ("On" if a.shuffle else "Off"), a.shuffle)
        d.small_button(HOT_REPEAT, x0 + bw + gap, self.ROW_Y, bw, 64, "Repeat: %s" % REPEAT_NAMES[a.repeat], a.repeat > 0)
        n = a.next_track()
        if n:
            d.text_box(SANS, 9, MARGIN, self.ROW_Y + 90, DW - 2 * MARGIN, 34, CENTRE, GRAY,
                       a.fit_text("Next: %s · %s" % (n["title"], n["artist"]), SANS, 9, DW - 2 * MARGIN))

    def draw_bar(self, d: Draw) -> None:
        a = self.app
        n = a.length()
        x0, x1, y = MARGIN + 10, DW - MARGIN - 10, self.BAR_Y
        f = min(1.0, a.ms / n) if n > 0 else 0.0
        kx = x0 + (x1 - x0) * f
        d.line(x0, y, x1, y, 6, LIGHT)
        with d.tint(28, 92, 168):
            d.line(x0, y, kx, y, 8, BLACK)
            d.disc(kx, y, 13, BLACK)
        d.hot_plain(HOT_SCRUB, MARGIN - 10, y - 34, DW - 2 * MARGIN + 20, 68)
        d.text_box(SANS, 9, MARGIN, y + 18, 200, 40, LEFT, DARK, clock(a.ms))
        d.text_box(SANS, 9, DW - MARGIN - 200, y + 18, 200, 40, RIGHT, DARK, "-" + clock(n - a.ms) if n else "")

    def pos_changed(self) -> None:   # (once a second while it plays: the bar and its times alone)
        self.app.redraw(RD_QUIET)
        self.app.update(MARGIN - 14, self.BAR_Y - 20, DW - 2 * MARGIN + 28, 80, "GL16")

    def tap(self, hot: int, e: Ev) -> None:
        a = self.app
        if hot == HOT_PLAY: a.toggle()
        elif hot == HOT_PREV: a.skip(-1)
        elif hot == HOT_NEXT: a.skip(1)
        elif hot in (HOT_BACK15, HOT_FWD15): a.seek(a.ms + (15000 if hot == HOT_FWD15 else -15000))
        elif hot == HOT_SCRUB and a.length():
            x0, x1 = MARGIN + 10, DW - MARGIN - 10
            a.seek((min(max(e.x, x0), x1) - x0) / (x1 - x0) * a.length())
        elif hot == HOT_SHUF: a.set_shuffle(not a.shuffle); a.redraw(RD_FAST)
        elif hot == HOT_REPEAT: a.repeat = (a.repeat + 1) % 3; a.save(); a.redraw(RD_FAST)


Music.id, Music.home = "music", Songs
app = Music()


def goto_now(a: Music) -> None:   # `rossini shot music+now`
    a.push(NowPlaying)


def goto_letters(a: Music) -> None:   # `rossini shot music+letters`
    s = a.top()
    if isinstance(s, Songs): a.push(Letters, s)
