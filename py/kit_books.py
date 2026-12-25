"""
kit_reader.py — Reusable CyberSlate SDK book reader engine:
  - Native C FreeType layout & rendering (`d.reader_page`)
  - Typography Aa sheet, Jump scrubber, Light card, Contents TOC
  - Read Aloud TTS engine (`cyberslate-tts`, Studio + built-in voices, sentence chunking, underline)
  - Full-screen Listen player, Bookmarks (marks file + system BookmarkCard), Voice panel, Standby face
"""
from __future__ import annotations

import math
import os
import re
import time
from typing import Any, Callable

import kit
from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, SERIF, SERIF_B, LEFT, RIGHT, CENTRE,
    BLACK, DARK, GRAY, LIGHT, PALE, WHITE,
    DW, DH, MARGIN, HEADER_H, HOT_BACK,
    RD_FAST, RD_FULL, RD_FLASH, PG_WRAP, PG_POP, pager_event,
    PLAYER_RATES,
)

PT_STEPS = (8.0, 9.0, 9.75, 10.5, 11.5, 12.5, 13.75, 15.0, 17.0, 19.5)
SPACINGS = (1.15, 1.32, 1.52)
MARGINS = (36.0, 64.0, 96.0)
TEXT_TOP = 40.0
FOOT_Y = DH - 44.0
FOOT_TALL = 92.0

# Reader hot IDs
HOT_ASK, HOT_CONTENTS, HOT_AA, HOT_PREVCH, HOT_NEXTCH, HOT_SHEET = 60, 61, 62, 63, 64, 65
HOT_SIZE_DN, HOT_SIZE_UP, HOT_RLIGHT = 66, 67, 69
HOT_FONT0, HOT_SPACING0, HOT_MARGIN0, HOT_JUSTIFY0 = 70, 75, 80, 85
HOT_LISTEN, HOT_TOPLAYER, HOT_VOICE = 90, 96, 97
HOT_FVOLDOWN, HOT_FVOLUP, HOT_FSLOWER, HOT_FFASTER, HOT_FPLAY, HOT_FREADALOUD, HOT_FPAUSE = 900, 901, 902, 903, 904, 905, 955
HOT_BAND, HOT_SCRUB, HOT_JUMPBACK = 920, 921, 922

# Listen Player hot IDs (matched by bookmark-note-test.py & voice-pick-test.py!)
HOT_PL_READ, HOT_PL_PREVCH, HOT_PL_BACK30, HOT_PL_PLAY, HOT_PL_FWD30, HOT_PL_NEXTCH = 1, 2, 3, 4, 5, 6
HOT_PL_SLOWER, HOT_PL_FASTER, HOT_PL_MARK, HOT_PL_MARKS, HOT_PL_EXPR = 7, 8, 9, 10, 11
HOT_PL_VOLDOWN, HOT_PL_VOLUP = 12, 13
HOT_DOCK_FWD30 = 9014

# Voice panel hot IDs (NOTE: HOT_VP_NPICK = 11 matches voice-pick-test.py's VOICE = 11!)
HOT_VP_EXPR, HOT_VP_NAR0, HOT_VP_NAR1, HOT_VP_NDEEP = 1, 2, 3, 4
HOT_VP_CHR0, HOT_VP_CHR1, HOT_VP_CDEEP, HOT_VP_SHEET = 5, 6, 7, 8
HOT_VP_SRC0, HOT_VP_SRC1 = 9, 10
HOT_VP_NPICK, HOT_VP_CPICK = 11, 12

# Contents / Bookmarks hot IDs
HOT_MK_TAB0 = 900
HOT_CT0 = 1000
HOT_MK_DEL0 = 2000

_ABBR = {
    "mr", "mrs", "ms", "dr", "st", "jr", "sr", "prof", "mt", "vs", "etc",
    "no", "vol", "ch", "pp", "fig", "cf", "gen", "col", "capt", "lt", "sgt", "rev", "hon",
}


def _cfg_parse(text: str) -> dict[str, str]:
    out: dict[str, str] = {}
    for ln in (text or "").splitlines():
        if "=" in ln and not ln.lstrip().startswith("#"):
            k, v = ln.split("=", 1)
            out[k.strip()] = v.strip()
    return out


def _ends_sentence(s: str, nxt: str) -> bool:
    t = s.rstrip("\"'”’»)]")
    if not t:
        return False
    if not (t.endswith((".", "!", "?", "…"))):
        return False
    if nxt and "a" <= nxt[0] <= "z":
        return False
    if t.endswith("."):
        core = t[:-1].lstrip("\"'“‘«([")
        if len(core) == 1 and "A" <= core <= "Z":
            return False
        if core.lower() in _ABBR:
            return False
    return True


def _is_open_q(s: str) -> bool:
    return bool(s) and s[0] in ('"', "“", "«")


def _is_close_q(s: str) -> bool:
    t = s.rstrip(".,;:!?)")
    if not t:
        return False
    if t.endswith(("”", "»")):
        return True
    if t.endswith('"'):
        return len(t) > 1 or not _is_open_q(s)
    return False


class ReaderConf:
    """Shared Reader & Voice settings backed by $CYBERSLATE_HOME/books/reader.conf & reader-voice.conf."""
    def __init__(self, app: App):
        self.app = app
        self.pt = 10.5
        self.serif = 1
        self.spacing = 1
        self.margin = 1
        self.justify = 1
        self.bold = 0
        self.rate = 2
        self.expr = 1
        self.voice = 0
        self.chr = 0
        self.ndeep = 0
        self.cdeep = 1
        self.vol = 100
        self.stv_on = 1
        self.stv_nar = "bm_george"
        self.stv_chr = "bf_emma"
        self.load()

    def load(self) -> None:
        raw = self.app.book_store_get("reader.conf")
        kv = _cfg_parse(raw)
        if kv:
            try: self.pt = max(6.0, min(30.0, float(kv.get("pt", self.pt))))
            except ValueError: pass
            for k, attr, lo, hi in (
                ("serif", "serif", 0, 1), ("spacing", "spacing", 0, 2), ("margin", "margin", 0, 2),
                ("justify", "justify", 0, 1), ("bold", "bold", 0, 4), ("rate", "rate", 0, len(PLAYER_RATES) - 1),
                ("expression", "expr", 0, 1), ("voice", "voice", 0, 1), ("character", "chr", 0, 1),
                ("narrator_deep", "ndeep", 0, 1), ("character_deep", "cdeep", 0, 1), ("volume", "vol", 0, 100),
            ):
                if k in kv:
                    try: setattr(self, attr, max(lo, min(hi, int(kv[k]))))
                    except ValueError: pass
        sv = _cfg_parse(self.app.book_store_get("reader-voice.conf"))
        if sv:
            if "on" in sv:
                try: self.stv_on = 1 if int(sv["on"]) else 0
                except ValueError: pass
            if sv.get("narrator"):
                self.stv_nar = sv["narrator"]
            if sv.get("character"):
                self.stv_chr = sv["character"]

    def save(self) -> None:
        txt = (
            f"pt={self.pt:.2f}\nserif={self.serif}\nspacing={self.spacing}\nmargin={self.margin}\n"
            f"justify={self.justify}\nbold={self.bold}\nrate={self.rate}\nexpression={self.expr}\n"
            f"voice={self.voice}\ncharacter={self.chr}\nnarrator_deep={self.ndeep}\n"
            f"character_deep={self.cdeep}\nvolume={self.vol}\n"
        )
        self.app.book_store_set("reader.conf", txt)

    def save_stv(self) -> None:
        txt = f"on={self.stv_on}\nnarrator={self.stv_nar}\ncharacter={self.stv_chr}\n"
        self.app.book_store_set("reader-voice.conf", txt)

    def rate_x(self) -> float:
        return PLAYER_RATES[max(0, min(len(PLAYER_RATES) - 1, self.rate))]

    def vol_gain(self) -> float:
        v = self.app.vol_now(self.vol)
        return max(0.0, min(1.0, v / 100.0))


class ReaderSession:
    """Active book + layout + Read Aloud TTS state shared between ReaderScreen, ListenPlayerScreen, TOC & Voice panel."""
    def __init__(self, app: App, conf: ReaderConf):
        self.app = app
        self.conf = conf
        self.dir = ""
        self.sha = ""
        self.title = "Reader"
        self.author = ""
        self.cover = ""
        self.nchapters = 0
        self.sizes: list[int] = []
        self.total_size = 0
        self.toc: list[list[Any]] = []   # [level, ch, off, title]
        self.ch = 0
        self.page = 0                     # 0-based page index
        self.npages = 1
        self.pages: list[list[int]] = [[0, 0]]
        self.nwords = 0
        self.block = 0
        self.foot_tall = False
        self.from_chat = False
        self.back_mark: dict[str, int] | None = None

        # Read Aloud / Listen TTS state
        self.listening = 0                # 0 idle, 1 speaking, 2 paused
        self.tts_running = False
        self.tts_ready = False
        self.words_cache: list[list[Any]] = []
        self.cur_a = -1
        self.cur_b = -1
        self.cur_text = ""
        self.lp_ch = -1
        self.lp_blk = -1
        self.lp_wi = -1
        self.next_word = 0
        self.serial = 0
        self.sent_q: list[dict[str, Any]] = []
        self.in_quote = False
        self.last_mark_prefix = ""
        self.last_mark_line = ""
        self.on_change: Callable[[], None] | None = None

    def open_dir(self, cache_dir: str, title: str = "", author: str = "", cover: str = "",
                 from_chat: bool = False, quote: str = "", ch_title: str = "") -> bool:
        info = self.app.book_open(cache_dir)
        if not info:
            return False
        self.dir = info["dir"]
        self.sha = info["sha"]
        self.title = title or info.get("title") or "Reader"
        self.author = author or info.get("author") or ""
        self.cover = cover or ""
        self.nchapters = int(info.get("nchapters") or 0)
        self.sizes = [int(x) for x in (info.get("sizes") or [])]
        self.total_size = sum(self.sizes) or 1
        self.toc = info.get("toc") or []
        self.from_chat = from_chat
        self.ch = 0
        self.page = 0
        self.block = 0
        self.lp_ch = self.lp_blk = self.lp_wi = -1
        self.back_mark = None
        self._load_state()
        if quote or ch_title:
            hit = self.app.book_find(self.dir, quote, ch_title)
            if hit:
                self.back_mark = {"ch": self.ch, "page": self.page, "blk": self.block, "pct": int(self.book_frac() * 100 + 0.5)}
                self.ch, self.block = hit[0], hit[1]
        self.open_chapter(self.ch, at_block=self.block)
        return True

    def _load_state(self) -> None:
        if not self.sha:
            return
        raw = self.app.book_store_get(f"{self.sha}.state").strip()
        if not raw:
            return
        f = raw.split("\t")
        try:
            if len(f) >= 2:
                c = int(f[0])
                if 0 <= c < self.nchapters:
                    self.ch = c
                self.page = max(0, int(f[1]))
            if len(f) >= 4:
                self.block = int(f[3])
            if len(f) >= 9:
                self.lp_ch, self.lp_blk, self.lp_wi = int(f[6]), int(f[7]), int(f[8])
            if len(f) >= 13:
                bc = int(f[9])
                if 0 <= bc < self.nchapters:
                    self.back_mark = {"ch": bc, "page": int(f[10]), "blk": int(f[11]), "pct": int(f[12])}
        except ValueError:
            pass

    def save_state(self) -> None:
        if not self.sha:
            return
        b0 = self.pages[self.page][0] if 0 <= self.page < len(self.pages) else self.block
        b1 = self.pages[self.page][1] if 0 <= self.page < len(self.pages) else b0
        if b0 < 0:
            b0 = self.block
        if b1 < 0:
            b1 = b0
        pct = int(self.book_frac() * 100 + 0.5)
        parts = [
            str(self.ch), str(self.page), f"{self.conf.pt:.2f}", str(b0), str(b1),
            str(pct), str(self.lp_ch), str(self.lp_blk), str(self.lp_wi),
        ]
        if self.back_mark:
            parts.extend([str(self.back_mark["ch"]), str(self.back_mark["page"]),
                          str(self.back_mark["blk"]), str(self.back_mark["pct"])])
        self.app.book_store_set(f"{self.sha}.state", "\t".join(parts) + "\n")

    def open_chapter(self, ch: int, at_end: bool = False, at_block: int = -1) -> bool:
        if self.nchapters <= 0:
            return False
        ch = max(0, min(self.nchapters - 1, ch))
        self.ch = ch
        self.words_cache = []
        bot = (DH - FOOT_TALL - 6.0) if self.foot_tall else (FOOT_Y - 14.0)
        res = self.app.book_layout(
            self.dir, ch, self.conf.pt, self.conf.serif,
            SPACINGS[self.conf.spacing], MARGINS[self.conf.margin],
            self.conf.justify, TEXT_TOP, bot,
        )
        if not res:
            self.npages, self.pages, self.nwords = 1, [[0, 0]], 0
            self.page = 0
            return False
        self.npages = max(1, int(res.get("npages") or 1))
        self.nwords = int(res.get("nwords") or 0)
        self.pages = res.get("pages") or [[0, 0]]
        if at_end:
            self.page = self.npages - 1
        elif at_block >= 0:
            self.page = self.page_of_block(at_block)
        else:
            self.page = max(0, min(self.npages - 1, self.page))
        self.block = max(0, self.pages[self.page][0]) if self.pages else 0
        self.save_state()
        return True

    def relayout(self) -> None:
        blk = self.block
        self.open_chapter(self.ch, at_block=blk)

    def page_of_block(self, blk: int) -> int:
        best = 0
        for i, (b0, b1) in enumerate(self.pages):
            if b0 <= blk <= b1:
                return i
            if b0 >= 0 and b0 <= blk:
                best = i
        return best

    def book_frac(self) -> float:
        if not self.sizes:
            return 0.0
        before = sum(self.sizes[:self.ch])
        in_ch = self.sizes[self.ch] * ((self.page + 1) / max(1, self.npages)) if self.ch < len(self.sizes) else 0.0
        return max(0.0, min(1.0, (before + in_ch) / max(1, self.total_size)))

    def sec_title(self) -> str:
        best = ""
        for _lv, c, off, ttl in self.toc:
            if c < 0:
                continue
            if c < self.ch or (c == self.ch and off <= self.block):
                best = ttl
        return best or (f"Chapter {self.ch + 1}" if self.nchapters > 1 else self.title)

    def load_words(self) -> list[list[Any]]:
        if self.words_cache or self.nwords <= 0:
            return self.words_cache
        out: list[list[Any]] = []
        i = 0
        while i < self.nwords:
            chunk = self.app.book_words(i, 1000)
            if not chunk:
                break
            out.extend(chunk)
            i += len(chunk)
        self.words_cache = out
        return out

    def page_first_word(self, page_1based: int) -> int:
        ws = self.load_words()
        for w in ws:
            if w[1] == page_1based and not w[4] and not w[5] and w[7]:
                return int(w[0])
        return 0

    def studio_on(self) -> bool:
        v = self.app.book_voices(self.conf.stv_nar, self.conf.stv_chr)
        return bool(self.conf.stv_on and v.get("studio"))

    # ---- Marks (CH \t BLK \t WI \t WHEN \t SNIPPET [\t NOTE]) ----
    def marks_list(self) -> list[list[str]]:
        if not self.sha:
            return []
        raw = self.app.book_store_get(f"{self.sha}.marks")
        return [ln.split("\t") for ln in raw.splitlines() if ln.strip()]

    def marks_save(self, rows: list[list[str]]) -> None:
        if not self.sha:
            return
        self.app.book_store_set(f"{self.sha}.marks", "".join("\t".join(r) + "\n" for r in rows))

    def bookmark_add(self) -> tuple[str, str]:
        ch = self.lp_ch if self.lp_ch >= 0 else self.ch
        blk = self.lp_blk if self.lp_blk >= 0 else self.block
        wi = self.lp_wi if self.lp_wi >= 0 else self.page_first_word(self.page + 1)
        snip = (self.cur_text or self.sec_title() or self.title).replace("\t", " ").replace("\n", " ").strip()[:160]
        if not snip:
            snip = f"Chapter {ch + 1}"
        when = str(int(time.time()))
        row = [str(ch), str(blk), str(wi), when, snip]
        rows = self.marks_list()
        rows.append(row)
        self.marks_save(rows)
        self.last_mark_prefix = f"{ch}\t{blk}\t{wi}\t{when}\t"
        self.last_mark_line = "\t".join(row)
        self.app.logm(f"listen: bookmark at chapter {ch + 1} block {blk}")
        return f"ch. {ch + 1}, {int(self.book_frac() * 100 + 0.5)}%", snip

    def bookmark_note(self, note: str) -> None:
        rows = self.marks_list()
        note_clean = (note or "").replace("\t", " ").replace("\n", " ").strip()
        for i in range(len(rows) - 1, -1, -1):
            if ("\t".join(rows[i]) + "\t").startswith(self.last_mark_prefix):
                while len(rows[i]) < 5:
                    rows[i].append("")
                if len(rows[i]) == 5:
                    rows[i].append(note_clean)
                else:
                    rows[i][5] = note_clean
                self.marks_save(rows)
                return

    def bookmark_undo(self) -> None:
        rows = self.marks_list()
        found = False
        for i in range(len(rows) - 1, -1, -1):
            if ("\t".join(rows[i]) + "\t").startswith(self.last_mark_prefix):
                del rows[i]
                found = True
                break
        if found:
            self.marks_save(rows)
        self.app.logm(f"listen: bookmark taken back: {'done' if found else 'not found'}")

    def bookmark_delete_idx(self, idx: int) -> None:
        rows = self.marks_list()
        if 0 <= idx < len(rows):
            r = rows.pop(idx)
            self.marks_save(rows)
            self.app.logm(f"listen: a bookmark deleted (chapter {int(r[0]) + 1} block {int(r[1])})")

    # ---- Read Aloud TTS engine ----
    def _publish_now(self) -> None:
        self.app.now_playing(
            "reader", self.sha, self.title, self.author or self.sec_title(), self.cover,
            state=self.listening, clear=(self.listening == 0), on_button=self.on_media_button,
        )

    def _spawn_tts(self) -> None:
        if self.tts_running:
            return
        st_on = self.studio_on()
        vinfo = self.app.book_voices(self.conf.stv_nar, self.conf.stv_chr)
        salli = bool(vinfo.get("salli"))
        nar = 1 if (self.conf.voice == 1 and salli) else 0
        v2 = bool(self.conf.expr and salli and ((1 if self.conf.chr == 1 else 0) != nar))
        self.tts_running = True
        self.tts_ready = False
        self.app.tts_start(self.sha, st_on, nar, v2, self._on_tts_line)

    def listen_start(self, from_word: int = -1) -> None:
        self.load_words()
        if from_word < 0:
            if self.lp_ch == self.ch and self.lp_wi >= 0:
                from_word = self.lp_wi
            else:
                from_word = self.page_first_word(self.page + 1)
        self.listening = 1
        self.foot_tall = True
        self.sent_q.clear()
        self.next_word = max(0, from_word)
        self.cur_a = self.cur_b = -1
        self.in_quote = False
        self._spawn_tts()
        self._publish_now()
        self.app.logm(f"listen: from chapter {self.ch + 1} page {self.page + 1} at {self.conf.rate_x():.2f}x")
        if self.tts_ready:
            self._fill_queue()

    def listen_pause(self, pause: bool) -> None:
        if self.listening == 0:
            return
        if pause and self.listening == 1:
            self.listening = 2
            self.app.tts_send("pause")
            self._publish_now()
        elif not pause and self.listening == 2:
            self.listening = 1
            self.app.tts_send("resume")
            self._publish_now()
        if self.on_change:
            self.on_change()

    def listen_toggle(self) -> None:
        if self.listening == 0:
            self.listen_start()
        elif self.listening == 1:
            self.listen_pause(True)
        else:
            self.listen_pause(False)

    def listen_stop(self, keep_helper: bool = False) -> None:
        if self.listening != 0 or self.tts_running:
            self.app.logm("listen: stopped")
        self.listening = 0
        self.sent_q.clear()
        self.cur_a = self.cur_b = -1
        if self.tts_running:
            self.app.tts_send("stop")
            if not keep_helper:
                self.app.tts_stop()
                self.tts_running = False
                self.tts_ready = False
        self._publish_now()
        if self.on_change:
            self.on_change()

    def listen_restart(self, from_word: int = -1) -> None:
        was = self.listening
        w = from_word if from_word >= 0 else (self.cur_a if self.cur_a >= 0 else self.page_first_word(self.page + 1))
        if self.tts_running:
            self.app.tts_send("stop")
        self.sent_q.clear()
        self.next_word = max(0, w)
        if was == 1:
            self.listening = 1
            if not self.tts_running:
                self._spawn_tts()
            elif self.tts_ready:
                self._fill_queue()
            self._publish_now()

    def listen_skip_words(self, delta_words: int) -> None:
        ws = self.load_words()
        if not ws:
            return
        cur = self.cur_a if self.cur_a >= 0 else (self.lp_wi if self.lp_wi >= 0 else self.page_first_word(self.page + 1))
        nxt = max(0, min(len(ws) - 1, cur + delta_words))
        self.lp_ch = self.ch
        self.lp_blk = ws[nxt][2]
        self.lp_wi = nxt
        self.page = max(0, ws[nxt][1] - 1)
        self.block = max(0, self.pages[self.page][0]) if self.pages else self.lp_blk
        self.save_state()
        if self.listening == 1:
            self.listen_restart(nxt)
        else:
            self.cur_a = nxt
            self.cur_b = min(len(ws), nxt + 12)
        if self.on_change:
            self.on_change()

    def listen_rate(self, delta: int) -> None:
        self.conf.rate = max(0, min(len(PLAYER_RATES) - 1, self.conf.rate + delta))
        self.conf.save()
        if self.listening:
            self.listen_restart()

    def send_sample(self, voice_id: str) -> None:
        self._spawn_tts()
        sample = "It was the best of times, it was the worst of times."
        if voice_id.startswith("kindle:"):
            self.app.tts_send(f"sayx 99 0 100 1.00 1.00 150 {sample}")
        else:
            self.app.tts_send(f"sayc 99 0 100 1.00 1.00 150 {voice_id} 1.00 {sample}")

    def _next_sentence(self) -> tuple[int, int, str, int, bool] | None:
        ws = self.load_words()
        n = len(ws)
        i = self.next_word
        while i < n and (ws[i][4] or ws[i][5] or not ws[i][7]):
            i += 1
        if i >= n:
            return None
        a = i
        blk0 = ws[a][2]
        kind0 = ws[a][6]
        words_txt: list[str] = []
        in_q = self.in_quote
        while i < n:
            w = ws[i]
            if w[2] != blk0 and words_txt:
                break
            if w[4] or w[5] or not w[7]:
                i += 1
                continue
            tok = str(w[7])
            if _is_open_q(tok):
                in_q = True
            words_txt.append(tok)
            nxt_tok = str(ws[i + 1][7]) if i + 1 < n else ""
            if _is_close_q(tok):
                in_q = False
            i += 1
            if len(words_txt) >= 28 or _ends_sentence(tok, nxt_tok):
                break
        self.next_word = i
        self.in_quote = in_q
        txt = " ".join(words_txt).replace("\n", " ").replace("\r", " ").strip()
        if not txt:
            return self._next_sentence()
        return a, i, txt, kind0, in_q

    def _fill_queue(self) -> None:
        if self.listening != 1 or not self.tts_running or not self.tts_ready:
            return
        st_on = self.studio_on()
        rate_pct = int(round(self.conf.rate_x() * 100))
        spd = f"{self.conf.rate_x():.2f}"
        while len(self.sent_q) < 3:
            item = self._next_sentence()
            if not item:
                break
            a, b, txt, _kind, is_q = item
            self.serial += 1
            sid = self.serial
            self.sent_q.append({"id": sid, "a": a, "b": b, "text": txt})
            if st_on:
                vid = self.conf.stv_chr if (self.conf.expr and is_q and self.conf.stv_chr) else self.conf.stv_nar
                self.app.tts_send(f"sayc {sid} 0 {rate_pct} 1.00 1.00 200 {vid} {spd} {txt}")
            else:
                vidx = 1 if (self.conf.expr and is_q and self.conf.chr != self.conf.voice) else 0
                pitch = 0.78 if (self.conf.expr and (self.conf.cdeep if is_q else self.conf.ndeep)) else 1.00
                self.app.tts_send(f"sayx {sid} {vidx} {rate_pct} 1.00 {pitch:.2f} 200 {txt}")

    def _on_tts_line(self, line: str) -> None:
        if line.startswith("ready"):
            self.tts_ready = True
            self.app.tts_send(f"gain {self.conf.vol_gain():.3f}")
            if self.listening == 1:
                self._fill_queue()
        elif line.startswith("start "):
            try:
                sid = int(line.split()[1])
            except (IndexError, ValueError):
                return
            for u in self.sent_q:
                if u["id"] == sid:
                    self.cur_a, self.cur_b, self.cur_text = u["a"], u["b"], u["text"]
                    ws = self.load_words()
                    if 0 <= self.cur_a < len(ws):
                        w = ws[self.cur_a]
                        self.lp_ch, self.lp_blk, self.lp_wi = self.ch, w[2], self.cur_a
                        pg0 = max(0, w[1] - 1)
                        if pg0 != self.page:
                            self.page = pg0
                            self.block = max(0, self.pages[self.page][0]) if self.pages else self.lp_blk
                            self.save_state()
                    if self.on_change:
                        self.on_change()
                    break
        elif line.startswith("done "):
            try:
                sid = int(line.split()[1])
            except (IndexError, ValueError):
                return
            self.sent_q = [u for u in self.sent_q if u["id"] != sid]
            if self.listening == 1:
                self._fill_queue()
                if not self.sent_q:
                    if self.ch + 1 < self.nchapters:
                        self.open_chapter(self.ch + 1, at_block=0)
                        self.next_word = 0
                        self._fill_queue()
                    else:
                        self.app.logm("listen: the end of the book")
                        self.listen_stop()
        elif line.startswith("out 0"):
            if self.listening == 1:
                self.listen_pause(True)
                self.app.out_card("listen", True)
        elif line.startswith("out 1"):
            self.app.out_card_close()
        elif line == "ended":
            self.tts_running = False
            self.tts_ready = False
            if self.listening != 0:
                self.listening = 0
                self._publish_now()
            if self.on_change:
                self.on_change()

    def on_media_button(self, code: int) -> None:
        if code == -1:
            self.listen_stop()
        elif code in (0, 1):
            self.listen_toggle()
        elif code == 2:
            self.listen_stop()
        elif code == 3:
            self.listen_skip_words(75)
        elif code == 4:
            self.listen_skip_words(-75)


# ---- Voice Panel Screen (name = "voice") ----------------------------------------------------------------------------
class VoicePanelScreen(Screen):
    name = "voice"
    seen_name = True

    def __init__(self, app: App, ses: ReaderSession):
        super().__init__(app)
        self.ses = ses

    def enter(self) -> None:
        self.app.logm("open voice")

    def draw(self, d: Draw) -> None:
        d.backdrop()
        w = min(680.0, DW - 2 * MARGIN)
        h = 460.0
        x = (DW - w) / 2.0
        y0 = (DH - h) / 2.0
        d.card_frame(x, y0, w, h)
        d.hot_plain(HOT_VP_SHEET, x, y0, w, h)
        c = self.ses.conf
        vinfo = self.app.book_voices(c.stv_nar, c.stv_chr)
        has_st = bool(vinfo.get("studio"))
        st = bool(c.stv_on and has_st)
        y = y0 + 24.0
        d.text_box(BOLD, 14, x + 28, y, w - 56, 44, LEFT, BLACK, "Voice")
        y += 56.0
        if has_st:
            d.segmented_pill(HOT_VP_SRC0, x + 28, y, w - 56, 56, ["Studio", "Built-in"], 0 if st else 1)
            y += 72.0
        # Expressive checkbox row
        d.text_box(SEMI, 10.5, x + 28, y, w - 160, 52, LEFT, BLACK, "Expressive voices")
        d.switch_pill(x + w - 28 - 112, y - 4, bool(c.expr))
        d.hot(HOT_VP_EXPR, x + w - 28 - 120, y - 6, 128, 64, 30)
        y += 68.0
        if st:
            d.text_box(SEMI, 10, x + 28, y, 160, 56, LEFT, DARK, "Narrator")
            d.small_button(HOT_VP_NPICK, x + 200, y, w - 228, 56, f"{vinfo.get('nar_name', c.stv_nar)} ›", 0)
            y += 72.0
            d.text_box(SEMI, 10, x + 28, y, 160, 56, LEFT, DARK if c.expr else GRAY, "Characters")
            d.small_button(HOT_VP_CPICK, x + 200, y, w - 228, 56, f"{vinfo.get('chr_name', c.stv_chr)} ›", 0)
        else:
            d.text_box(SEMI, 10, x + 28, y, 160, 56, LEFT, DARK, "Narrator")
            d.segmented_pill(HOT_VP_NAR0, x + 200, y, w - 228, 56, ["Joanna", "Salli"], c.voice)
            y += 72.0
            d.text_box(SEMI, 10, x + 28, y, 160, 56, LEFT, DARK if c.expr else GRAY, "Characters")
            d.segmented_pill(HOT_VP_CHR0, x + 200, y, w - 228, 56, ["Joanna", "Salli"], c.chr)

    def _open_picker(self, is_chr: bool) -> None:
        c = self.ses.conf
        was_playing = self.ses.listening == 1
        if was_playing:
            self.ses.listen_stop(keep_helper=True)
        cur = c.stv_chr if is_chr else c.stv_nar
        title = "The characters' voice" if is_chr else "The narrator's voice"

        def on_vp(what: str, vid: str, vname: str) -> None:
            if what == "pick" and vid:
                if is_chr:
                    c.stv_chr = vid
                else:
                    c.stv_nar = vid
                c.save_stv()
                self.ses.send_sample(vid)
                self.app.redraw(RD_FAST)
            elif what == "done":
                if was_playing:
                    self.ses.listen_start()
                self.app.redraw(RD_FAST)

        self.app.voice_pick_ex(title, cur, False, "", on_vp)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        h = e.hot
        c = self.ses.conf
        if h == HOT_BACK or h < 0:
            self.app.pop()
            return
        if h == HOT_VP_SHEET:
            return
        if h == HOT_VP_EXPR:
            c.expr = 0 if c.expr else 1
            c.save()
        elif h in (HOT_VP_SRC0, HOT_VP_SRC1):
            c.stv_on = 1 if h == HOT_VP_SRC0 else 0
            c.save_stv()
        elif h in (HOT_VP_NAR0, HOT_VP_NAR1):
            c.voice = h - HOT_VP_NAR0
            c.save()
        elif h in (HOT_VP_CHR0, HOT_VP_CHR1):
            c.chr = h - HOT_VP_CHR0
            c.save()
        elif h == HOT_VP_NPICK:
            self._open_picker(False)
            return
        elif h == HOT_VP_CPICK:
            self._open_picker(True)
            return
        else:
            self.app.pop()
            return
        if self.ses.listening:
            self.ses.listen_restart()
        self.app.redraw(RD_FAST)


# ---- Contents & Bookmarks Screen (name = "contents" or "reader_toc") ------------------------------------------------
class TocMarksScreen(Screen):
    seen_name = True

    def __init__(self, app: App, ses: ReaderSession, show_tabs: bool = False, screen_name: str = "reader_toc"):
        super().__init__(app)
        self.name = screen_name
        self.ses = ses
        self.show_tabs = show_tabs
        self.tab = 0     # 0 Contents, 1 Bookmarks
        self.page = 0

    def enter(self) -> None:
        self.app.logm(f"open {self.name}")
        self.page = 0

    def _rows(self) -> list[Any]:
        return self.ses.toc if self.tab == 0 else list(reversed(self.ses.marks_list()))

    def _per(self) -> int:
        top_y = HEADER_H + (80.0 if self.show_tabs else 16.0)
        return max(1, int((DH - 76.0 - top_y) / (92.0 if self.tab == 1 else 62.0)))

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Contents" if not self.show_tabs else ("Contents" if self.tab == 0 else "Bookmarks"))
        y = HEADER_H + 12.0
        if self.show_tabs:
            d.segmented_pill(HOT_MK_TAB0, MARGIN, y, DW - 2 * MARGIN, 56, ["Contents", "Bookmarks"], self.tab)
            y += 68.0
        rows = self._rows()
        per = self._per()
        np = max(1, (len(rows) + per - 1) // per)
        self.page = max(0, min(np - 1, self.page))
        rh = 92.0 if self.tab == 1 else 62.0
        i0 = self.page * per
        for k in range(per):
            if i0 + k >= len(rows):
                break
            r = rows[i0 + k]
            if self.tab == 0:
                lv, ch, _off, ttl = r
                indent = min(3, max(0, int(lv))) * 24.0
                d.text_box(SEMI if ch == self.ses.ch else SANS, 10.5, MARGIN + indent, y, DW - 2 * MARGIN - indent, rh - 4,
                           LEFT, BLACK if ch >= 0 else GRAY, self.app.fit_text(str(ttl), SANS, 10.5, DW - 2 * MARGIN - indent))
                if ch >= 0:
                    d.hot(HOT_CT0 + i0 + k, MARGIN, y, DW - 2 * MARGIN, rh - 4, 10)
            else:
                # bookmark: [ch, blk, wi, when, snip, (note)]
                ch = int(r[0]) if len(r) > 0 and r[0].isdigit() else 0
                snip = r[4] if len(r) > 4 else ""
                note = r[5] if len(r) > 5 else ""
                rw = DW - 2 * MARGIN - 64.0
                d.text_box(SEMI, 10.2, MARGIN, y + 6, rw, 36, LEFT, BLACK,
                           self.app.fit_text(f"Ch. {ch + 1} · {snip}", SEMI, 10.2, rw))
                if note:
                    d.text_box(SANS, 9.2, MARGIN, y + 44, rw, 34, LEFT, DARK, self.app.fit_text(note, SANS, 9.2, rw))
                d.hot(HOT_CT0 + i0 + k, MARGIN, y, rw, rh - 4, 10)
                d.text_box(SEMI, 13, DW - MARGIN - 56, y, 56, rh - 4, CENTRE, DARK, "×")
                d.hot(HOT_MK_DEL0 + i0 + k, DW - MARGIN - 60, y, 60, rh - 4, 12)
            d.hline(MARGIN, DW - MARGIN, y + rh - 2, 1.0, LIGHT)
            y += rh
        if not rows:
            d.text_box(SANS, 11, MARGIN, y + 60, DW - 2 * MARGIN, 48, CENTRE, GRAY,
                       "No bookmarks yet." if self.tab == 1 else "No table of contents.")
        d.pager(DH - 76.0, self.page, np)
        d.dock_pages(self.page, np)

    def event(self, e: Ev) -> None:
        rows = self._rows()
        per = self._per()
        np = max(1, (len(rows) + per - 1) // per)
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
        if self.show_tabs and e.hot in (HOT_MK_TAB0, HOT_MK_TAB0 + 1):
            self.tab = e.hot - HOT_MK_TAB0
            self.page = 0
            self.app.redraw(RD_FAST)
            return
        if HOT_CT0 <= e.hot < HOT_CT0 + len(rows):
            idx = e.hot - HOT_CT0
            r = rows[idx]
            if self.tab == 0:
                _lv, ch, off, _ttl = r
                if ch >= 0:
                    self.ses.open_chapter(ch, at_block=off)
                    if self.ses.listening:
                        self.ses.listen_restart(self.ses.page_first_word(self.ses.page + 1))
            else:
                ch = int(r[0]) if len(r) > 0 and r[0].isdigit() else 0
                blk = int(r[1]) if len(r) > 1 and r[1].isdigit() else 0
                wi = int(r[2]) if len(r) > 2 and r[2].isdigit() else 0
                self.ses.open_chapter(ch, at_block=blk)
                if self.ses.listening:
                    self.ses.listen_restart(wi)
            self.app.pop()
            return
        if self.tab == 1 and HOT_MK_DEL0 <= e.hot < HOT_MK_DEL0 + len(rows):
            rev_idx = e.hot - HOT_MK_DEL0
            real_idx = len(self.ses.marks_list()) - 1 - rev_idx
            kit.Confirm.ask(
                self.app, e, "Delete this bookmark?", "Its note is removed with it.",
                lambda: (self.ses.bookmark_delete_idx(real_idx), self.app.redraw(RD_FAST)),
            )


# ---- Listen Player Screen (name = "player") -------------------------------------------------------------------------
class ListenPlayerScreen(Screen):
    name = "player"
    seen_name = True

    def __init__(self, app: App, ses: ReaderSession, auto_play: bool = True):
        super().__init__(app)
        self.ses = ses
        self.auto_play = auto_play

    def enter(self) -> None:
        self.app.logm("open player")
        self.ses.on_change = self._changed
        if self.auto_play and self.ses.listening == 0:
            self.ses.listen_start()
        self._update_standby()

    def leave(self) -> None:
        self.app.standby_face(None)

    def _changed(self) -> None:
        self._update_standby()
        if self.app.top() is self:
            self.app.redraw(RD_FAST)

    def _update_standby(self) -> None:
        if self.ses.listening == 0:
            self.app.standby_face(None)
            return
        def draw_sb(d: Draw) -> None:
            d.clear(WHITE)
            pct = int(self.ses.book_frac() * 100 + 0.5)
            d.text_box(BOLD, 16, MARGIN, 120, DW - 2 * MARGIN, 60, CENTRE, BLACK,
                       self.app.fit_text(self.ses.title, BOLD, 16, DW - 2 * MARGIN))
            d.text_box(SANS, 11, MARGIN, 190, DW - 2 * MARGIN, 44, CENTRE, DARK,
                       self.app.fit_text(self.ses.sec_title(), SANS, 11, DW - 2 * MARGIN))
            d.text_box(SEMI, 12, MARGIN, 260, DW - 2 * MARGIN, 44, CENTRE, BLACK,
                       f"{'Playing' if self.ses.listening == 1 else 'Paused'} · {pct}%")
        self.app.standby_face(draw_sb, look=self.ses.listening * 1000 + int(self.ses.book_frac() * 100), back_s=30, fwd_s=30)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(self.app.fit_text(self.ses.title, SEMI, 14, DW - 260))
        # Left column: cover art + quick controls (Contents, Bookmark, Read page)
        cx, cy, cs = MARGIN + 20.0, HEADER_H + 24.0, 320.0
        if self.ses.cover and os.path.exists(self.ses.cover):
            d.image(self.ses.cover, cx, cy, cs, cs, 0, None)
        else:
            d.round_rect(cx, cy, cs, cs, 16, PALE)
            d.round_frame(cx, cy, cs, cs, 16, 2.5, BLACK)
            d.text_wrap(SERIF_B, 14, cx + 20, cy + 70, cs - 40, 5, 0, CENTRE, BLACK, self.ses.title)
        d.hot(HOT_PL_READ, cx, cy, cs, cs, 16)
        iy = cy + cs + 44.0
        d.picon("contents", MARGIN + 40.0, iy, HOT_PL_MARKS)
        d.picon("bookmark", MARGIN + 124.0, iy, HOT_PL_MARK)
        d.small_button(HOT_PL_READ, MARGIN + 178.0, iy - 24.0, 174.0, 48.0, "Read page", 0)

        # Right column: title, section, progress bar, transport, bottom controls (volume, speed, voice)
        rx = MARGIN + 390.0
        rw = DW - MARGIN - rx
        d.text_box(BOLD, 14, rx, HEADER_H + 30.0, rw, 50, LEFT, BLACK, self.app.fit_text(self.ses.title, BOLD, 14, rw))
        d.text_box(SANS, 10.5, rx, HEADER_H + 86.0, rw, 40, LEFT, DARK,
                   self.app.fit_text(self.ses.author or self.ses.sec_title(), SANS, 10.5, rw))
        pct = self.ses.book_frac()
        d.progress_bar(rx, HEADER_H + 144.0, rw, 16.0, pct)
        d.text_box(SANS, 9.5, rx, HEADER_H + 166.0, rw, 30, LEFT, DARK,
                   f"Chapter {self.ses.ch + 1} of {max(1, self.ses.nchapters)} · {int(pct * 100 + 0.5)}%")
        d.small_button(HOT_PL_PREVCH, rx, HEADER_H + 204.0, 152.0, 44.0, "‹ Section", 0)
        d.small_button(HOT_PL_NEXTCH, rx + 166.0, HEADER_H + 204.0, 152.0, 44.0, "Section ›", 0)

        # Transport row
        d.ptransport_small(rx, DW - MARGIN, HEADER_H + 324.0, 1 if self.ses.listening == 1 else 0,
                           HOT_PL_BACK30, HOT_PL_PLAY, HOT_PL_FWD30, 30, 30)

        # Bottom controls row: Volume, Speed, Voice button (HOT_PL_EXPR = 11)
        ry = DH - 88.0
        vw = 240.0
        d.pvolume(rx, ry, vw, self.ses.conf.vol, HOT_PL_VOLDOWN, HOT_PL_VOLUP)
        d.pspeed(rx + vw + 18.0, ry, self.ses.conf.rate, HOT_PL_SLOWER, HOT_PL_FASTER)
        d.picon("voice", DW - MARGIN - 72.0, ry - 36.0, HOT_PL_EXPR, 72.0)

        # Invisible dock skip hot (matches bookmark-note-test.py FWD30 = 9014)
        d.hot_plain(HOT_DOCK_FWD30, DW - 180, DH - 44, 180, 44)

    def _add_bookmark(self) -> None:
        when_lbl, _snip = self.ses.bookmark_add()
        def on_pm(what: str, text: str) -> None:
            if what == "toggle":
                self.ses.listen_toggle()
            elif what == "undo":
                self.ses.bookmark_undo()
            elif what == "note":
                self.ses.bookmark_note(text)
            self.app.redraw(RD_FAST)
        self.app.player_mark(when_lbl, self.ses.listening == 1, on_pm)

    def event(self, e: Ev) -> None:
        if e.type == "key":
            if e.key in ("pageup", "pagedown"):
                self.ses.listen_skip_words(75 if e.key == "pagedown" else -75)
                self.app.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        h = e.hot
        if h == HOT_BACK:
            self.ses.listen_stop()
            self.app.pop()
        elif h == HOT_PL_READ:
            self.app.pop()
        elif h == HOT_PL_PLAY:
            self.ses.listen_toggle()
            self.app.redraw(RD_FAST)
        elif h in (HOT_PL_BACK30, HOT_PL_FWD30, HOT_DOCK_FWD30):
            self.ses.listen_skip_words(75 if h != HOT_PL_BACK30 else -75)
            self.app.redraw(RD_FAST)
        elif h in (HOT_PL_PREVCH, HOT_PL_NEXTCH):
            self.ses.open_chapter(self.ses.ch + (1 if h == HOT_PL_NEXTCH else -1), at_block=0)
            if self.ses.listening:
                self.ses.listen_restart(0)
            self.app.redraw(RD_FAST)
        elif h in (HOT_PL_SLOWER, HOT_PL_FASTER):
            self.ses.listen_rate(1 if h == HOT_PL_FASTER else -1)
            self.app.redraw(RD_FAST)
        elif h in (HOT_PL_VOLDOWN, HOT_PL_VOLUP):
            self.app.vol_step(1 if h == HOT_PL_VOLUP else -1, self.ses.conf.vol)
            self.ses.conf.vol = self.app.vol_now(self.ses.conf.vol)
            self.ses.conf.save()
            if self.ses.tts_running:
                self.app.tts_send(f"gain {self.ses.conf.vol_gain():.3f}")
            self.app.redraw(RD_FAST)
        elif h == HOT_PL_MARK:
            self._add_bookmark()
        elif h == HOT_PL_MARKS:
            self.app.push(TocMarksScreen, self.ses, True, "contents")
        elif h == HOT_PL_EXPR:
            self.app.backdrop()
            self.app.push(VoicePanelScreen, self.ses)


# ---- Main Book Reader Screen (name = "reader") ----------------------------------------------------------------------
class BookReaderScreen(Screen):
    name = "reader"
    seen_name = True

    def __init__(self, app: App, ses: ReaderSession, open_listen: int = 0):
        super().__init__(app)
        self.ses = ses
        self.open_listen = open_listen   # 1: full Listen player, 2: page Read Aloud
        self.menu = 0                    # 0 reading, 1 top bar + jump band, 2 Aa sheet

    def enter(self) -> None:
        self.app.logm("open reader")
        self.ses.on_change = self._changed
        if os.environ.get("CYBERSLATE_READER_CHAPTER"):
            self.ses.open_chapter(max(0, int(os.environ["CYBERSLATE_READER_CHAPTER"]) - 1), at_block=0)
        if os.environ.get("CYBERSLATE_READER_PAGE"):
            self.ses.page = max(0, min(self.ses.npages - 1, int(os.environ["CYBERSLATE_READER_PAGE"]) - 1))
        if os.environ.get("CYBERSLATE_READER_MENU"):
            self.menu = int(os.environ["CYBERSLATE_READER_MENU"])
        if os.environ.get("CYBERSLATE_READER_LISTEN"):
            lv = int(os.environ["CYBERSLATE_READER_LISTEN"])
            self.ses.listening = lv
            self.ses.foot_tall = True
            self.ses.relayout()
        if os.environ.get("CYBERSLATE_READER_LIGHT"):
            self.app.light_card(HEADER_H + 16)
        elif os.environ.get("CYBERSLATE_READER_VOICE"):
            self.app.backdrop()
            self.app.push(VoicePanelScreen, self.ses)
        elif os.environ.get("CYBERSLATE_READER_PLAYER") or self.open_listen == 1:
            self.open_listen = 0
            self.app.push(ListenPlayerScreen, self.ses, not bool(os.environ.get("CYBERSLATE_READER_PLAYER")))
        elif self.open_listen == 2:
            self.open_listen = 0
            self.ses.listen_start()

    def leave(self) -> None:
        self.ses.save_state()

    def _changed(self) -> None:
        if self.app.top() is self:
            self.app.redraw(RD_FAST)

    def _turn(self, d: int) -> None:
        if d > 0:
            if self.ses.page + 1 < self.ses.npages:
                self.ses.page += 1
                self.ses.block = max(0, self.ses.pages[self.ses.page][0])
                self.ses.save_state()
            elif self.ses.ch + 1 < self.ses.nchapters:
                self.ses.open_chapter(self.ses.ch + 1, at_block=0)
        else:
            if self.ses.page > 0:
                self.ses.page -= 1
                self.ses.block = max(0, self.ses.pages[self.ses.page][0])
                self.ses.save_state()
            elif self.ses.ch > 0:
                self.ses.open_chapter(self.ses.ch - 1, at_end=True)
        self.app.redraw(RD_FAST)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.reader_page(self.ses.page + 1, self.ses.cur_a if self.ses.listening else -1,
                      self.ses.cur_b if self.ses.listening else -1)
        # Footer
        pct = int(self.ses.book_frac() * 100 + 0.5)
        if self.ses.listening:
            ry = DH - 48.0
            d.hline(MARGIN, DW - MARGIN, DH - FOOT_TALL, 1.0, LIGHT)
            d.pvolume(MARGIN, ry, 210.0, self.ses.conf.vol, HOT_FVOLDOWN, HOT_FVOLUP)
            d.pspeed(MARGIN + 226.0, ry, self.ses.conf.rate, HOT_FSLOWER, HOT_FFASTER)
            d.small_button(HOT_FPAUSE if self.ses.listening == 1 else HOT_FPLAY, DW - MARGIN - 160.0, ry - 26.0, 160.0, 52.0,
                           "Pause" if self.ses.listening == 1 else "Play", 1)
        else:
            d.text_box(SANS, 9.0, MARGIN, FOOT_Y, DW - 2 * MARGIN - 150.0, 36.0, LEFT, GRAY,
                       f"Page {self.ses.page + 1} of {self.ses.npages} · {pct}%")
            d.small_button(HOT_FREADALOUD, DW - MARGIN - 144.0, FOOT_Y - 4.0, 144.0, 40.0, "Read Aloud", 0)
            d.dock_pages(self.ses.page, self.ses.npages)

        if self.menu == 1:
            # Top menu bar
            d.fill_rect(0, 0, DW, HEADER_H, WHITE)
            d.header_n(self.app.fit_text(self.ses.title, SEMI, 14, DW - 460), [
                ("Ask", HOT_ASK), ("Listen", HOT_LISTEN), ("Light", HOT_RLIGHT), ("Contents", HOT_CONTENTS), ("Aa", HOT_AA),
            ])
            # Bottom jump band
            by = DH - 148.0
            d.fill_rect(0, by, DW, 148.0, WHITE)
            d.hline(0, DW, by, 2.0, BLACK)
            d.hot_plain(HOT_BAND, 0, by, DW, 148.0)
            d.text_box(SEMI, 10.5, MARGIN + 60, by + 14, DW - 2 * MARGIN - 120, 38, CENTRE, BLACK,
                       self.app.fit_text(self.ses.sec_title(), SEMI, 10.5, DW - 2 * MARGIN - 120))
            if self.ses.ch > 0:
                d.small_button(HOT_PREVCH, MARGIN, by + 10, 56, 44, "‹", 0)
            if self.ses.ch + 1 < self.ses.nchapters:
                d.small_button(HOT_NEXTCH, DW - MARGIN - 56, by + 10, 56, 44, "›", 0)
            d.progress_bar(MARGIN, by + 76, DW - 2 * MARGIN, 18.0, self.ses.book_frac())
            d.hot_plain(HOT_SCRUB, MARGIN, by + 56, DW - 2 * MARGIN, 58.0)
        elif self.menu == 2:
            # Aa typography sheet
            sh = 390.0
            y0 = DH - sh
            d.fill_rect(0, y0, DW, sh, WHITE)
            d.hline(0, DW, y0, 2.5, BLACK)
            d.hot_plain(HOT_SHEET, 0, y0, DW, sh)
            c = self.ses.conf
            y = y0 + 20.0
            d.text_box(SEMI, 10, MARGIN, y, 160, 52, LEFT, DARK, "Size")
            d.small_button(HOT_SIZE_DN, MARGIN + 170, y, 110, 52, "A−", 0)
            d.text_box(SEMI, 11, MARGIN + 290, y, 110, 52, CENTRE, BLACK, f"{c.pt:.1f} pt")
            d.small_button(HOT_SIZE_UP, MARGIN + 410, y, 110, 52, "A+", 0)
            y += 68.0
            d.text_box(SEMI, 10, MARGIN, y, 160, 52, LEFT, DARK, "Font")
            d.segmented_pill(HOT_FONT0, MARGIN + 170, y, DW - 2 * MARGIN - 170, 52, ["Sans", "Serif"], c.serif)
            y += 68.0
            d.text_box(SEMI, 10, MARGIN, y, 160, 52, LEFT, DARK, "Spacing")
            d.segmented_pill(HOT_SPACING0, MARGIN + 170, y, DW - 2 * MARGIN - 170, 52, ["Tight", "Normal", "Loose"], c.spacing)
            y += 68.0
            d.text_box(SEMI, 10, MARGIN, y, 160, 52, LEFT, DARK, "Margins")
            d.segmented_pill(HOT_MARGIN0, MARGIN + 170, y, DW - 2 * MARGIN - 170, 52, ["Narrow", "Normal", "Wide"], c.margin)
            y += 68.0
            d.text_box(SEMI, 10, MARGIN, y, 160, 52, LEFT, DARK, "Alignment")
            d.segmented_pill(HOT_JUSTIFY0, MARGIN + 170, y, DW - 2 * MARGIN - 170, 52, ["Left", "Justified"], c.justify)

    def event(self, e: Ev) -> None:
        if e.type == "key":
            if e.key in ("pageup", "pagedown"):
                self._turn(1 if e.key == "pagedown" else -1)
            return
        if e.type == "swipe":
            if self.menu == 0:
                if e.dir in ("l", "r"):
                    self._turn(1 if e.dir == "l" else -1)
            return
        if e.type != "tap":
            return
        h = e.hot
        if h == HOT_BACK:
            self.ses.listen_stop()
            self.app.pop()
            return
        if h == HOT_FREADALOUD:
            self.ses.listen_start()
            self.ses.relayout()
            self.app.redraw(RD_FAST)
            return
        if h in (HOT_FPAUSE, HOT_FPLAY):
            self.ses.listen_pause(h == HOT_FPAUSE)
            self.app.redraw(RD_FAST)
            return
        if h in (HOT_FSLOWER, HOT_FFASTER):
            self.ses.listen_rate(1 if h == HOT_FFASTER else -1)
            self.app.redraw(RD_FAST)
            return
        if h in (HOT_FVOLDOWN, HOT_FVOLUP):
            self.app.vol_step(1 if h == HOT_FVOLUP else -1, self.ses.conf.vol)
            self.ses.conf.vol = self.app.vol_now(self.ses.conf.vol)
            self.ses.conf.save()
            self.app.redraw(RD_FAST)
            return
        if self.menu == 1:
            if h == HOT_AA:
                self.menu = 2
                self.app.redraw(RD_FAST)
                return
            if h == HOT_CONTENTS:
                self.menu = 0
                self.app.push(TocMarksScreen, self.ses, False, "reader_toc")
                return
            if h == HOT_RLIGHT:
                self.menu = 0
                self.app.light_card(HEADER_H + 16)
                return
            if h == HOT_LISTEN:
                self.menu = 0
                self.app.push(ListenPlayerScreen, self.ses, True)
                return
            if h == HOT_ASK:
                self.menu = 0
                self.app.chat_about(self.ses.sha, self.ses.title)
                return
            if h in (HOT_PREVCH, HOT_NEXTCH):
                self.ses.open_chapter(self.ses.ch + (1 if h == HOT_NEXTCH else -1), at_block=0)
                self.app.redraw(RD_FAST)
                return
            if h == HOT_SCRUB:
                f = max(0.0, min(1.0, (e.x - MARGIN) / max(1.0, DW - 2 * MARGIN)))
                target = int(f * self.ses.total_size)
                acc = 0
                for ci, sz in enumerate(self.ses.sizes):
                    if acc + sz >= target or ci == self.ses.nchapters - 1:
                        self.ses.open_chapter(ci, at_block=0)
                        break
                    acc += sz
                self.app.redraw(RD_FAST)
                return
            if h == HOT_BAND:
                return
            self.menu = 0
            self.app.redraw(RD_FAST)
            return
        if self.menu == 2:
            c = self.ses.conf
            changed = False
            if h in (HOT_SIZE_DN, HOT_SIZE_UP):
                idx = min(range(len(PT_STEPS)), key=lambda i: abs(PT_STEPS[i] - c.pt))
                idx = max(0, min(len(PT_STEPS) - 1, idx + (1 if h == HOT_SIZE_UP else -1)))
                c.pt = PT_STEPS[idx]
                changed = True
            elif HOT_FONT0 <= h < HOT_FONT0 + 2:
                c.serif = h - HOT_FONT0; changed = True
            elif HOT_SPACING0 <= h < HOT_SPACING0 + 3:
                c.spacing = h - HOT_SPACING0; changed = True
            elif HOT_MARGIN0 <= h < HOT_MARGIN0 + 3:
                c.margin = h - HOT_MARGIN0; changed = True
            elif HOT_JUSTIFY0 <= h < HOT_JUSTIFY0 + 2:
                c.justify = h - HOT_JUSTIFY0; changed = True
            elif h == HOT_SHEET:
                return
            else:
                self.menu = 0
                self.app.redraw(RD_FAST)
                return
            if changed:
                c.save()
                self.ses.relayout()
                self.app.redraw(RD_FAST)
            return
        # Reading mode taps: center opens menu, left/right turn pages
        if DW * 0.28 <= e.x <= DW * 0.72 and e.y < DH - 110:
            self.menu = 1
            self.app.redraw(RD_FAST)
        else:
            self._turn(1 if e.x >= DW * 0.5 else -1)
