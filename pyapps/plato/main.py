"""
The Academy — where Plato teaches us: bookshelf, learner intent, flowing narrated lessons with live sentence
underlining & auto page turns, always-present microphone glyph for off-the-cuff questions, distinct-voice
Thinking Pauses, and Debate's Oral Exam (2026-12-08/09; ../docs/proposal-plato.md & docs/research-ai-tutor-pedagogy.md).

Screens:
  Home            Read-Along-style bookshelf of book series (and Topics): covers with spines, lesson counts, progress.
  SeriesScreen    Inside one book: "What are you here for?" study mode selector (Explore · Understand · Mastery),
                  followed by the ordered lessons of that book.
  LessonOverview  Inside one lesson: essential question, why it matters, objectives, full table of contents (tap any
                  part to jump directly there), Begin/Resume, and Oral exam.
  Lesson          Flowing multi-page lecture player:
                  - Header: Back + title + Agent's native TTS voice/speed dropdown (kit.voice_card; no Ask button).
                  - Body: paginated rich text with live sentence underlining and automatic page turns as voice speaks.
                  - Thinking Pauses: spoken aloud in a distinct Studio voice (bf_emma / af_heart), typed by pedagogy
                    (Guess first [predict], Check your understanding [check], Apply it [apply]), with Another way /
                    Hear it again and Continue.
                  - Always-present bottom dock: Pause/Resume (left), centered Visual Microphone Glyph (press & hold
                    anytime to ask an off-the-cuff question or answer a pause — pops into talk.py and returns cleanly),
                    and ‹ › page/step turn buttons (right), plus a compact Type pill for silent environments.

Data (app.data): artifacts/ (lessons built by bookmaker.py), vo/ (audio cache), progress.json ({artifact_id: step}),
modes.json ({shelf_key: "explore"|"understand"|"mastery"}), talks/ (teacher chats), later.json (saved questions).
"""
import json
import os
import re
import time

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, RD_FAST, RD_FLASH, RD_FULL, RIGHT,
    SANS, SEMI, WHITE, Draw, Ev,
)

import talk
import voiceover

HERE = os.path.dirname(os.path.abspath(__file__))
AGORA = "debate"                     # Debate's app id (Oral exam / Socrates)
W = DW - 2 * MARGIN

# Agent-style TTS dropdown geometry (matches kit.CallScreen)
TTS_S = getattr(kit, "TTS_S", 68.0)
TTS_CARET = getattr(kit, "TTS_CARET", 36.0)
TTS_W = TTS_S + TTS_CARET

# Always-present bottom control dock geometry (centered visual microphone glyph)
DOCK_H = 108.0                       # 7 * 12 + 24 (matches stage.py & kit.CallScreen)
DOCK_Y = DH - 22.0 - DOCK_H          # 894.0
GLYPH_COLS = 26
GLYPH_W = GLYPH_COLS * 12.0 + 24.0   # 336.0
GLYPH_X = (DW - GLYPH_W) / 2.0       # 211.0 (pixel-exact center of 758)
BTN_Y = DOCK_Y + 12.0                # 906.0 (vertically centered 84px controls beside glyph)
BTN_H = 84.0
PAUSE_X, PAUSE_W = MARGIN, 148.0
PREV_X, TURN_W = 574.0, 70.0
NEXT_X = 652.0
STATUS_Y = DOCK_Y - 36.0             # 858.0

TEXT_PT = 12.0
PAUSE_VOICE_PRIMARY = "bf_emma"      # distinct voice for Thinking Pause questions (vs Micah v1 lecturer)
PAUSE_VOICE_ALT = "af_heart"

MODES = ("explore", "understand", "mastery")
MODE_LABEL = {"explore": "Explore", "understand": "Understand", "mastery": "Mastery"}
MODE_DESC = {
    "explore": "Curiosity & big ideas · light pauses, no gates",
    "understand": "Active checks & misconceptions · balanced pace",
    "mastery": "Deep mastery · check understanding before advancing",
}
PAUSE_TITLE = {
    "predict": "Guess first",
    "check": "Check your understanding",
    "apply": "Apply it",
}

# Hot-area IDs
HOT_TTS = 1
HOT_PAUSE = 2
HOT_PREV = 3
HOT_NEXT = 4
HOT_TYPE = 5
HOT_PLAIN = 6
HOT_AGAIN = 7
HOT_GO = 8
HOT_TEACH = 9
HOT_RESTART = 10
HOT_SHELF_PREV = 20
HOT_SHELF_NEXT = 21
HOT_ASK_SOON = 22
HOT_MODE0 = 30                       # 30, 31, 32
HOT_START = 40
HOT_EXAM = 41
HOT_ITEM0 = 100                      # books / lessons / parts

HEARD = [t for t in os.environ.get("PLATO_HEARD", "").split("|") if t]


# ---- helpers ----

def sentences(text: str) -> "list[str]":
    """Split TEXT into spoken sentences (short ones joined to the next so audio feels natural)."""
    clean = " ".join(re.sub(r"[*_#`]+", "", text or "").split())
    parts = [p.strip() for p in re.split(r"(?<=[.!?…])\s+", clean) if p.strip()]
    out: "list[str]" = []
    for p in parts:
        if out and len(out[-1]) < 40: out[-1] += " " + p
        else: out.append(p)
    return out


def md_escape(t: str) -> str:
    return re.sub(r"([\\`*_#>\[\]])", r"\\\1", t or "")


def pause_voice_for(lecturer_voice: str) -> str:
    return PAUSE_VOICE_ALT if lecturer_voice == PAUSE_VOICE_PRIMARY else PAUSE_VOICE_PRIMARY


def artifacts(data: str = "") -> "list[dict]":
    """Shipped artifacts in artifacts/, then reader-built ones in DATA/artifacts/."""
    out, seen = [], set()
    for d in (os.path.join(HERE, "artifacts"), os.path.join(data, "artifacts") if data else ""):
        for n in sorted(os.listdir(d)) if d and os.path.isdir(d) else []:
            if not n.endswith(".json"): continue
            try:
                with open(os.path.join(d, n), encoding="utf-8") as f: a = json.load(f)
                if a["id"] in seen: continue
                a["steps"] = steps(a)
                seen.add(a["id"])
                out.append(a)
            except (OSError, ValueError, KeyError, TypeError) as e:
                slate.log("artifact %s: %s" % (n, e))
    out.sort(key=lambda a: (shelf_of(a) == "Topics", shelf_of(a), a.get("order", 99)))
    return out


def steps(a: dict) -> "list[dict]":
    """Flat flow of an artifact: each step tagged with its part index, id, and title."""
    out = []
    for k, p in enumerate(a["parts"]):
        for s in p["flow"]:
            out.append(dict(s, part=k, part_id=p["id"], part_title=p["title"]))
    return out


def said_texts(a: dict) -> "list[str]":
    """All spoken sentences of an artifact (kept for compatibility & duration estimates)."""
    out = []
    for s in a["steps"]:
        t = s.get("say") or s.get("quote")
        if t: out.extend(sentences(t))
        if s.get("plain"): out.extend(sentences(s["plain"]))
    return out


def shelf_of(a: dict) -> str:
    b = a.get("sources", {}).get(a.get("book", ""), {})
    return "From %s" % (b.get("short") or b.get("title", "")) if b else "Topics"


def book_title_of(a: dict) -> str:
    b = a.get("sources", {}).get(a.get("book", ""), {})
    return (b.get("short") or b.get("title", "")) if b else "Topics"


def book_author_of(a: dict) -> str:
    b = a.get("sources", {}).get(a.get("book", ""), {})
    return b.get("by", "") if b else "Independent lessons"


def book_year_of(a: dict) -> int:
    pin = a.get("pin") or {}
    return int(pin.get("year") or 0) if isinstance(pin, dict) else 0


def build_shelves(arts: "list[dict]") -> "list[dict]":
    """Group artifacts into Read-Along-style bookshelf entries."""
    by_key: "dict[str, dict]" = {}
    order: "list[str]" = []
    for a in arts:
        key = shelf_of(a)
        if key not in by_key:
            order.append(key)
            by_key[key] = {
                "key": key,
                "title": book_title_of(a),
                "author": book_author_of(a),
                "year": book_year_of(a),
                "arts": [],
            }
        by_key[key]["arts"].append(a)
    for s in by_key.values():
        s["arts"].sort(key=lambda x: x.get("order", 99))
    return [by_key[k] for k in order]


def minutes(a: dict) -> int:
    wc = sum(len((s.get("say") or s.get("quote") or "").split()) for s in a["steps"])
    return max(1, round(wc / 175))


def first_step_of_part(art: dict, part_idx: int) -> int:
    for idx, st in enumerate(art["steps"]):
        if st["part"] == part_idx: return idx
    return 0


# ---- Screen 1: Bookshelf Home (Read-Along style) ----

class Home(kit.KitScreen):
    """Bookshelf of courses/books (Read-Along style): 2x2 book covers with spines, lesson counts, progress bars,
    and active study mode. Tap a book to open its lessons."""
    name = "plato"
    app: "PlatoApp"
    PER_PAGE = 4

    def __init__(self, app: "PlatoApp") -> None:
        super().__init__(app)
        self.page = 0

    def shelves(self) -> "list[dict]":
        return build_shelves(self.app.arts)

    def npages(self, n: int) -> int:
        return max(1, (n + self.PER_PAGE - 1) // self.PER_PAGE)

    def draw_book_cover(self, d: Draw, shelf: dict, slot: int, idx: int) -> None:
        col, row = slot % 2, slot // 2
        cw, ch = 310.0, 326.0
        gap_x, gap_y = W - 2 * cw, 58.0
        x = MARGIN + col * (cw + gap_x)
        y = HEADER_H + 30.0 + row * (ch + gap_y + 44.0)

        # Classic book cover with spine accent
        d.round_rect(x, y, cw, ch, 12, WHITE)
        d.round_frame(x, y, cw, ch, 12, 3, BLACK)
        d.line(x + 22, y + 2, x + 22, y + ch - 2, 2, BLACK)
        d.line(x + 28, y + 2, x + 28, y + ch - 2, 1, LIGHT)

        tx, tw = x + 40, cw - 54
        if shelf["author"]:
            d.text_box(SEMI, 8.5, tx, y + 22, tw, 28, LEFT, GRAY, shelf["author"])
        d.text_wrap(BOLD, 14, tx, y + 66, tw, 4, 0, LEFT, BLACK, shelf["title"])

        # Footer inside cover: lesson count + year + mode badge
        n_less = len(shelf["arts"])
        meta = "%d lesson%s" % (n_less, "" if n_less == 1 else "s")
        if shelf["year"]: meta += " · %d" % shelf["year"]
        d.text_box(SANS, 9, tx, y + ch - 82, tw, 28, LEFT, DARK, meta)

        mode = MODE_LABEL.get(self.app.mode_of(shelf["key"]), "Understand")
        mw = self.app.text_w(SEMI, 8, mode) + 24
        d.round_frame(tx, y + ch - 46, mw, 30, 15, 1.5, GRAY)
        d.text_box(SEMI, 8, tx, y + ch - 46, mw, 30, CENTRE, DARK, mode)

        # Progress bar cleanly under the cover
        done = sum(1 for a in shelf["arts"] if self.app.progress.get(a["id"], 0) >= len(a["steps"]))
        started = sum(1 for a in shelf["arts"] if 0 < self.app.progress.get(a["id"], 0) < len(a["steps"]))
        pct = sum(min(1.0, self.app.progress.get(a["id"], 0) / max(1, len(a["steps"]))) for a in shelf["arts"]) / max(1, n_less)
        py = y + ch + 14
        d.round_rect(x, py, cw, 8, 4, LIGHT)
        if pct > 0:
            d.round_rect(x, py, max(12.0, cw * pct), 8, 4, BLACK)
        status = ("%d of %d finished" % (done, n_less)) if done else (
            "%d in progress" % started if started else "Not started"
        )
        d.text_box(SANS, 8.5, x, py + 12, cw, 26, LEFT, GRAY, status)

        d.hot_shape(HOT_ITEM0 + idx, x, y, cw, ch + 40, x, y, cw, ch, 12)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Academy")
        shelves = self.shelves()
        if not shelves:
            d.text_box(BOLD, 14, MARGIN, 400, W, 50, CENTRE, BLACK, "Your bookshelf is empty")
            d.text_wrap(SANS, 10.5, MARGIN + 30, 460, W - 60, 0, 0, CENTRE, GRAY,
                        "Add lesson artifacts to your Academy folder to begin studying.")
            return
        np = self.npages(len(shelves))
        self.page = max(0, min(self.page, np - 1))
        lo = self.page * self.PER_PAGE
        hi = min(len(shelves), lo + self.PER_PAGE)
        for slot, idx in enumerate(range(lo, hi)):
            self.draw_book_cover(d, shelves[idx], slot, idx)

        if np > 1:
            py = DH - 160
            d.text_box(SANS, 9.5, MARGIN, py, W, 38, CENTRE, DARK, "Shelf %d of %d" % (self.page + 1, np))
            if self.page > 0: d.small_button(HOT_SHELF_PREV, MARGIN, py - 8, 120, 54, "‹ Prev")
            if self.page + 1 < np: d.small_button(HOT_SHELF_NEXT, DW - MARGIN - 120, py - 8, 120, 54, "Next ›")

        # Compact bottom strip: Ask Plato anything / saved questions
        ay = DH - 104
        d.round_frame(MARGIN, ay, W, 76, 20, 2, LIGHT)
        n = len(self.app.later)
        d.text_box(BOLD, 11, MARGIN + 24, ay + 12, W - 48, 30, LEFT, GRAY, "Ask Plato anything")
        d.text_box(SANS, 8.5, MARGIN + 24, ay + 42, W - 48, 24, LEFT, GRAY,
                   ("Saved for later: %d question%s · " % (n, "" if n == 1 else "s") if n else "")
                   + "Soon: turn any question or book into a course on device")
        d.hot_shape(HOT_ASK_SOON, MARGIN, ay, W, 76, MARGIN, ay, W, 76, 20)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_SHELF_PREV and self.page > 0:
            self.page -= 1; self.app.redraw(RD_FLASH); return
        if hot == HOT_SHELF_NEXT:
            self.page += 1; self.app.redraw(RD_FLASH); return
        if hot == HOT_ASK_SOON:
            self.app.toast("Coming soon: ask anything and it becomes a lesson"); return
        if hot >= HOT_ITEM0:
            shelves = self.shelves()
            idx = hot - HOT_ITEM0
            if 0 <= idx < len(shelves):
                self.app.push(SeriesScreen, shelves[idx])

    def resume(self) -> None:
        self.app.redraw(RD_FLASH)


# ---- Screen 2: Inside a Book / Course (Study Mode + Lesson List) ----

class SeriesScreen(kit.KitScreen):
    """A book's course screen: choose 'What are you here for?' (Explore / Understand / Mastery) and pick a lesson."""
    name = "plato_series"
    app: "PlatoApp"
    PER_PAGE = 4

    def __init__(self, app: "PlatoApp", shelf: dict) -> None:
        super().__init__(app)
        self.shelf = shelf
        self.page = 0

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(self.shelf["title"])
        y = HEADER_H + 16

        # "What are you here for?" Study Mode selector (3-segment pill)
        d.text_box(SEMI, 9, MARGIN, y, W, 26, LEFT, GRAY, "What are you here for?")
        y += 30
        cur_mode = self.app.mode_of(self.shelf["key"])
        sw = W / 3.0
        sh = 52.0
        d.round_frame(MARGIN, y, W, sh, 26, 2.5, BLACK)
        for i, m in enumerate(MODES):
            sx = MARGIN + i * sw
            active = (m == cur_mode)
            if active:
                d.round_rect(sx + 3, y + 3, sw - 6, sh - 6, 23, BLACK)
            elif i > 0:
                d.line(sx, y + 10, sx, y + sh - 10, 1.5, LIGHT)
            d.text_box(SEMI if active else SANS, 10, sx, y, sw, sh, CENTRE, WHITE if active else BLACK, MODE_LABEL[m])
            d.hot_shape(HOT_MODE0 + i, sx, y - 6, sw, sh + 12, sx + 3, y + 3, sw - 6, sh - 6, 23)
        y += sh + 8
        d.text_box(SANS, 8.5, MARGIN, y, W, 24, CENTRE, DARK, MODE_DESC[cur_mode])
        y += 34
        d.hline(MARGIN, DW - MARGIN, y, 1.5, LIGHT)
        y += 18

        arts = self.shelf["arts"]
        np = max(1, (len(arts) + self.PER_PAGE - 1) // self.PER_PAGE)
        self.page = max(0, min(self.page, np - 1))
        lo = self.page * self.PER_PAGE
        hi = min(len(arts), lo + self.PER_PAGE)

        card_h = 166.0
        gap = 12.0
        for idx in range(lo, hi):
            art = arts[idx]
            d.round_rect(MARGIN, y, W, card_h, 22, WHITE)
            d.round_frame(MARGIN, y, W, card_h, 22, 2.5, BLACK)
            num = "%02d" % (art.get("order") or (idx + 1))
            d.round_rect(MARGIN + 18, y + 14, 48, 36, 10, BLACK)
            d.text_box(BOLD, 10.5, MARGIN + 18, y + 14, 48, 36, CENTRE, WHITE, num)
            d.text_box(BOLD, 13.5, MARGIN + 80, y + 12, W - 104, 40, LEFT, BLACK, art["title"])
            d.text_wrap(SANS, 9.5, MARGIN + 22, y + 58, W - 44, 2, 0, LEFT, DARK, art["question"])
            at = self.app.progress.get(art["id"], 0)
            nst = len(art["steps"])
            where = (
                "Finished" if at >= nst else
                "Part %d of %d" % (art["steps"][at]["part"] + 1, len(art["parts"])) if at > 0 else
                "About %d min" % minutes(art)
            )
            n_obj = len(art.get("objectives") or [])
            foot = "%d parts · %s" % (len(art["parts"]), where)
            if n_obj: foot = "%d objectives · %s" % (n_obj, foot)
            d.text_box(SANS, 8.5, MARGIN + 22, y + card_h - 34, W - 44, 24, LEFT, GRAY, foot)
            d.hot_shape(HOT_ITEM0 + idx, MARGIN, y, W, card_h, MARGIN, y, W, card_h, 22)
            y += card_h + gap

        if np > 1:
            py = DH - 74
            d.text_box(SANS, 9.5, MARGIN, py + 8, W, 36, CENTRE, DARK, "Page %d of %d" % (self.page + 1, np))
            if self.page > 0: d.small_button(HOT_SHELF_PREV, MARGIN, py, 130, 52, "‹ Prev")
            if self.page + 1 < np: d.small_button(HOT_SHELF_NEXT, DW - MARGIN - 130, py, 130, 52, "Next ›")

    def tap(self, hot: int, e: Ev) -> None:
        if HOT_MODE0 <= hot < HOT_MODE0 + len(MODES):
            self.app.set_mode(self.shelf["key"], MODES[hot - HOT_MODE0])
            self.app.logm("series: mode %s" % MODES[hot - HOT_MODE0])
            self.app.redraw(RD_FAST); return
        if hot == HOT_SHELF_PREV and self.page > 0:
            self.page -= 1; self.app.redraw(RD_FLASH); return
        if hot == HOT_SHELF_NEXT:
            self.page += 1; self.app.redraw(RD_FLASH); return
        if hot >= HOT_ITEM0:
            idx = hot - HOT_ITEM0
            arts = self.shelf["arts"]
            if 0 <= idx < len(arts):
                self.app.push(LessonOverview, arts[idx], self.shelf["key"])

    def resume(self) -> None:
        self.app.redraw(RD_FLASH)


# ---- Screen 3: Lesson Contents / Overview (tap any part or Begin/Resume) ----

class LessonOverview(kit.KitScreen):
    """Contents of one lesson: question, why it matters, objectives, every part (tap to jump straight in),
    Begin/Resume, and Oral exam."""
    name = "plato_overview"
    app: "PlatoApp"

    def __init__(self, app: "PlatoApp", art: dict, shelf_key: str = "") -> None:
        super().__init__(app)
        self.art = art
        self.shelf_key = shelf_key or shelf_of(art)
        self.part_page = 0

    def part_tags(self, part: dict) -> str:
        tags = []
        if any("quote" in s for s in part["flow"]): tags.append("Quote")
        kinds = [s.get("kind") for s in part["flow"] if s.get("think")]
        if "predict" in kinds: tags.append("Guess")
        elif "check" in kinds: tags.append("Check")
        elif "apply" in kinds: tags.append("Apply")
        elif any("think" in s for s in part["flow"]): tags.append("Pause")
        return " · ".join(tags)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(self.art["title"])
        y = HEADER_H + 18
        y = d.text_wrap(BOLD, 12, MARGIN, y, W, 3, 0, LEFT, BLACK, self.art["question"]) + 10
        if self.art.get("why_it_matters"):
            y = d.text_wrap(SANS, 9.5, MARGIN, y, W, 3, 0, LEFT, DARK, self.art["why_it_matters"]) + 10
        mode = MODE_LABEL.get(self.app.mode_of(self.shelf_key), "Understand")
        n_obj = len(self.art.get("objectives") or [])
        meta = "About %d min · %d parts · %s mode" % (minutes(self.art), len(self.art["parts"]), mode)
        if n_obj: meta = "%d objectives · %s" % (n_obj, meta)
        d.text_box(SANS, 8.5, MARGIN, y, W, 24, LEFT, GRAY, meta)
        y += 32
        d.hline(MARGIN, DW - MARGIN, y, 1.5, LIGHT)
        y += 14

        d.text_box(SEMI, 9.5, MARGIN, y, W, 28, LEFT, GRAY, "Lesson contents (tap any part to jump in)")
        y += 34

        at = self.app.progress.get(self.art["id"], 0)
        cur_part = self.art["steps"][at]["part"] if 0 < at < len(self.art["steps"]) else (len(self.art["parts"]) if at >= len(self.art["steps"]) else -1)

        parts = self.art["parts"]
        row_h = 64.0
        max_rows = max(4, int((DH - 140 - y) // row_h))
        np = max(1, (len(parts) + max_rows - 1) // max_rows)
        self.part_page = max(0, min(self.part_page, np - 1))
        lo = self.part_page * max_rows
        hi = min(len(parts), lo + max_rows)

        for idx in range(lo, hi):
            p = parts[idx]
            ry = y + (idx - lo) * row_h
            done = (idx < cur_part)
            active = (idx == cur_part)
            badge = "✓" if done else "%d" % (idx + 1)
            if active:
                d.round_rect(MARGIN, ry + 10, 40, 40, 20, BLACK)
                d.text_box(BOLD, 10, MARGIN, ry + 10, 40, 40, CENTRE, WHITE, badge)
            else:
                d.round_frame(MARGIN, ry + 10, 40, 40, 20, 2, BLACK if done else GRAY)
                d.text_box(SEMI, 10, MARGIN, ry + 10, 40, 40, CENTRE, BLACK if done else DARK, badge)
            tags = self.part_tags(p)
            tw = self.app.text_w(SANS, 8.5, tags) + 12 if tags else 0
            d.text_box(BOLD if active else SANS, 11, MARGIN + 56, ry + 10, W - 64 - tw, 40, LEFT, BLACK, p["title"])
            if tags:
                d.text_box(SANS, 8.5, DW - MARGIN - tw, ry + 14, tw, 32, RIGHT, GRAY, tags)
            d.hline(MARGIN + 56, DW - MARGIN, ry + row_h - 1, 1, LIGHT)
            d.hot_shape(HOT_ITEM0 + idx, MARGIN, ry + 2, W, row_h - 4, MARGIN, ry + 4, W, row_h - 8, 12)

        if np > 1:
            py = DH - 142
            if self.part_page > 0: d.small_button(HOT_SHELF_PREV, MARGIN, py, 110, 44, "‹ More")
            if self.part_page + 1 < np: d.small_button(HOT_SHELF_NEXT, DW - MARGIN - 110, py, 110, 44, "More ›")

        # Bottom action buttons: Begin/Resume (primary) + Oral exam
        by = DH - 96
        exam_w = 210.0
        start_w = W - exam_w - 16
        label = (
            "Hear again" if at >= len(self.art["steps"]) else
            "Resume · Part %d" % (cur_part + 1) if cur_part >= 0 else
            "Begin lesson"
        )
        d.button(HOT_START, MARGIN, by, start_w, 74, label, 1)
        d.button(HOT_EXAM, MARGIN + start_w + 16, by, exam_w, 74, "Oral exam", 0)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_START:
            self.app.push(Lesson, self.art, None, "", self.shelf_key); return
        if hot == HOT_EXAM:
            self.app.teach(self.art); return
        if hot == HOT_SHELF_PREV and self.part_page > 0:
            self.part_page -= 1; self.app.redraw(RD_FAST); return
        if hot == HOT_SHELF_NEXT:
            self.part_page += 1; self.app.redraw(RD_FAST); return
        if hot >= HOT_ITEM0:
            pidx = hot - HOT_ITEM0
            if 0 <= pidx < len(self.art["parts"]):
                self.app.push(Lesson, self.art, first_step_of_part(self.art, pidx), "", self.shelf_key)

    def resume(self) -> None:
        self.app.redraw(RD_FLASH)


# ---- Screen 4: Flowing Lecture Player ----

class Lesson(kit.KitScreen):
    """Flowing paginated lecture player with Agent TTS dropdown, live sentence underlining, automatic page turns,
    distinct-voice Thinking Pauses, and an always-present centered Visual Microphone Glyph for off-the-cuff questions."""
    name = "plato_lesson"
    moves = True                     # down/up events for press-and-hold on the centered microphone glyph
    app: "PlatoApp"

    def __init__(self, app: "PlatoApp", art: dict, at: "int | None" = None, state: str = "", shelf_key: str = ""):
        super().__init__(app)
        self.art, self.st = art, art["steps"]
        self.shelf_key = shelf_key or shelf_of(art)
        self.vo = voiceover.VoiceOver(app, app.active_voice() or art.get("voice") or voiceover.VOICE)
        self.pause_vo = voiceover.VoiceOver(app, pause_voice_for(self.vo.voice))
        self.why = ""
        self.shown_plain = False
        self.tts_card = False        # Agent TTS voice/speed dropdown card open
        self.i = app.progress.get(art["id"], 0) if at is None else at
        if self.i >= len(self.st): self.i = 0
        if at is None and self.i:
            p = self.st[self.i]["part"]
            while self.i and self.st[self.i - 1]["part"] == p: self.i -= 1
        self.state = state or "voice"   # voice · playing · waiting · held · pause · plain · again · silent · end
        self.replay = False
        self.gen = 0
        # Flowing rich-text pagination + sentence underlining state (matches debate/stage.py)
        self.view_text = ""
        self.view_italic = False
        self.ss: "list[str]" = []
        self.sent_at = -1            # sentence index currently underlined (-1: none)
        self.sent_frac = 0.0
        self.page = 0
        self.pages: "list[float]" = [0.0, 1.0]
        self.boxes: "list[list[tuple]]" = []
        self.layout_key = None
        # Always-present microphone glyph state
        self.mic = "idle"            # idle · starting · listening · hearing
        self.held = False
        self.mic_note = ""
        self.wav = os.path.join(app.data, "lesson-ask.wav")
        self.answered_steps: "set[int]" = set()

    # ---- voice & speed ----

    def sync_voice(self) -> None:
        """Align VoiceOver instances with the user's chosen voice in Agent's TTS dropdown."""
        vid = self.app.active_voice() or self.art.get("voice") or voiceover.VOICE
        if vid != self.vo.voice:
            self.vo = voiceover.VoiceOver(self.app, vid)
            self.pause_vo = voiceover.VoiceOver(self.app, pause_voice_for(vid))
            self.why = ""

    def rate(self) -> float:
        return self.app.active_rate()

    def voice_changed(self) -> None:
        r = self.rate()
        try: self.app.play_rate(r)
        except Exception: pass
        self.sync_voice()
        self.app.logm("lesson: voice %s @ %gx" % (self.vo.voice, r))

    def prefetch_step(self, idx: int) -> None:
        """Eagerly fetch sentences for step IDX (and its plain & pause question in the secondary voice)."""
        if self.app.preview or idx < 0 or idx >= len(self.st): return
        s = self.st[idx]
        t = s.get("say") or s.get("quote") or ""
        if t: self.vo.want(sentences(t), parallel=2)
        if s.get("plain"): self.vo.want(sentences(s["plain"]), parallel=2)
        if s.get("think"): self.pause_vo.want(sentences(s["think"]), parallel=2)

    # ---- lifecycle ----

    def enter(self) -> None:
        if self.state != "voice":
            if self.i < len(self.st): self.load_view(self.display_text(self.i), bool(self.st[self.i].get("quote") and not self.shown_plain))
            return
        if self.app.preview:
            self.go(self.i, force_silent=True)
            return
        self.sync_voice()
        self.prefetch_step(self.i)
        self.prefetch_step(self.i + 1)
        self.go(self.i)

    def leave(self) -> None:
        self.hush()
        if self.mic in ("starting", "listening"):
            self.mic = "idle"
            try: self.app.record_stop()
            except Exception: pass
        self.app.keep_progress(self.art["id"], self.i)

    def hush(self) -> None:
        self.gen += 1
        self.vo.stop()
        self.pause_vo.stop()
        self.sent_at = -1

    # ---- view & pagination (matches debate/stage.py) ----

    def display_text(self, i: int) -> str:
        s = self.st[i]
        if s.get("quote") and self.shown_plain and s.get("plain"): return s["plain"]
        if s.get("quote"): return "“%s”" % s["quote"]
        if s.get("say"): return s["say"]
        if "think" in s and i > 0:
            prev = self.st[i - 1]
            return prev.get("say") or prev.get("quote") or ""
        return ""

    def load_view(self, text: str, italic: bool = False) -> None:
        self.view_text = text
        self.view_italic = italic
        self.ss = sentences(text)
        self.sent_at = -1
        self.sent_frac = 0.0
        self.page = 0
        self.layout_key = None

    def rich_md(self) -> str:
        esc = md_escape(self.view_text)
        return ("*%s*" % esc) if (self.view_italic and esc) else esc

    def lay_out(self, w: float, band: float) -> None:
        key = (self.view_text, self.view_italic, round(w, 1), round(band, 1))
        if key == self.layout_key: return
        self.layout_key = key
        a = self.app
        md = self.rich_md()
        if not md:
            self.boxes, self.pages = [], [0.0, 1.0]
            return
        cuts = a.rich_cuts(w, md, TEXT_PT, 1.0)
        height = float(cuts[0]) if cuts else 0.0
        lines = sorted(float(c) for c in cuts[1:]) + [height]
        words = a.rich_words(w, md, TEXT_PT, 0.0, height + 1)
        boxes: "list[list[tuple]]" = [[] for _ in self.ss]
        k, need, got = 0, [len(re.sub(r"\s", "", s)) for s in self.ss], 0
        for wd in words:
            if k >= len(boxes): break
            boxes[k].append((wd[0], wd[1], wd[2], wd[3]))
            got += len(re.sub(r"\s", "", wd[5].replace("\\", "")))
            if got >= need[k]: k, got = k + 1, 0
        self.boxes = boxes
        starts, prev = [0.0], 0.0
        for t in lines:
            if t - starts[-1] > band: starts.append(prev if prev > starts[-1] else t)
            prev = t
        if len(starts) > 1 and height - starts[-1] < 1: starts.pop()
        self.pages = starts + [height + 1]

    def page_of(self, y: float) -> int:
        n = 0
        while n + 2 < len(self.pages) and self.pages[n + 1] <= y + 0.5: n += 1
        return n

    def npages(self) -> int:
        return max(1, len(self.pages) - 1)

    # ---- playback & flow ----

    def speak_sentences(self, ss: "list[str]", then, start_k: int = 0) -> None:
        """Speak sentences SS one by one in the lecturer voice, underlining each live and turning pages automatically."""
        gen = self.gen
        if not ss or self.app.preview or self.why or self.vo.why:
            self.state = "silent"
            self.sent_at = -1
            self.app.redraw()
            return
        self.vo.want(ss, parallel=2)

        def nxt(k: int) -> None:
            if gen != self.gen: return
            if k >= len(ss):
                self.sent_at = -1
                then()
                return
            if not self.vo.ready(ss[k]):
                self.state = "waiting"
                self.app.redraw()
                self.app.after(0.25, lambda: nxt(k))
                return
            if self.vo.why or not self.vo.have(ss[k]):
                self.why = self.vo.why or "The voice isn't reachable"
                self.state = "silent"
                self.sent_at = -1
                self.app.redraw()
                return
            if self.state == "waiting": self.state = "playing"
            self.sent_at, self.sent_frac = k, 0.0
            self.app.redraw(RD_FAST)
            ln = [0.0]

            def pos(what: str, ms: float) -> None:
                if gen != self.gen or self.sent_at != k: return
                if what == "len": ln[0] = float(ms or 0); return
                if ln[0] <= 0: return
                p0 = self.page
                self.sent_frac = min(1.0, float(ms) / ln[0])
                b = self.boxes[k] if k < len(self.boxes) else []
                if b and self.page_of(b[min(len(b) - 1, int(self.sent_frac * len(b)))][1]) != p0:
                    self.app.redraw(RD_FAST)

            self.vo.say(ss[k], lambda: nxt(k + 1), rate=self.rate(), pos=pos)

        nxt(start_k)

    def speak_pause_question(self, s: dict) -> None:
        """Speak the Thinking Pause question aloud in a DIFFERENT Studio voice (bf_emma / af_heart)."""
        q = s.get("think") or ""
        if not q or self.app.preview or self.why or self.pause_vo.why: return
        qss = sentences(q)
        if not qss: return
        self.pause_vo.want(qss, parallel=2)
        gen = self.gen

        def nxt(k: int) -> None:
            if gen != self.gen or self.state != "pause" or k >= len(qss): return
            if not self.pause_vo.ready(qss[k]):
                self.app.after(0.25, lambda: nxt(k)); return
            if self.pause_vo.have(qss[k]):
                self.pause_vo.say(qss[k], lambda: nxt(k + 1), rate=self.rate())

        nxt(0)

    def go(self, i: int, force_silent: bool = False) -> None:
        self.hush()
        self.i, self.shown_plain = i, False
        self.mic_note = ""
        if i >= len(self.st):
            self.state = "end"
            self.app.logm("the end: Socrates' questions")
            self.app.keep_progress(self.art["id"], i)
            self.app.redraw(RD_FULL)
            return
        self.prefetch_step(i)
        self.prefetch_step(i + 1)
        s = self.st[i]
        if "think" in s and not s.get("quote"):
            self.load_view(self.display_text(i), False)
            if not self.app.pauses():
                self.app.logm("step %d (%s): a thinking pause, off" % (i, s["part_id"]))
                self.app.after(0, lambda: self.go(i + 1))
                return
            self.state = "pause"
            self.app.logm("step %d (%s): a thinking pause" % (i, s["part_id"]))
            self.app.redraw()
            self.speak_pause_question(s)
            return

        is_quote = bool(s.get("quote"))
        self.load_view(self.display_text(i), is_quote)
        if force_silent or self.app.preview or self.why:
            self.state = "silent"
            self.app.logm("step %d (%s): silent" % (i, s["part_id"]))
            self.app.redraw()
            return
        self.state = "playing"
        self.app.logm("step %d (%s): playing" % (i, s["part_id"]))
        self.speak_sentences(self.ss, lambda: self.passage_said(i))

    def passage_said(self, i: int) -> None:
        if self.why:
            self.state = "silent"; self.app.redraw(); return
        if self.st[i].get("quote") and self.app.pauses():
            self.state = "pause"
            self.app.logm("step %d: a thinking pause after the quotation" % i)
            self.app.redraw()
            self.speak_pause_question(self.st[i])
        else:
            self.go(i + 1)

    def from_pause(self, what: str) -> None:
        """Another way (plain English) or Hear it again (original quote), spoken sentence-by-sentence with underline."""
        s = self.st[self.i]
        self.hush()
        self.shown_plain = (what == "plain")
        self.app.logm("step %d: %s" % (self.i, "another way" if what == "plain" else "again"))
        self.state = what
        txt = s.get("plain", "") if what == "plain" else ("“%s”" % s["quote"])
        self.load_view(txt, italic=(what != "plain"))
        if self.app.preview or self.why:
            self.state = "pause"
            self.app.redraw()
            return

        def back() -> None:
            self.state = "pause"
            self.app.redraw()

        self.speak_sentences(self.ss, back)

    # ---- always-present microphone glyph (press & hold anytime to ask or answer!) ----

    def in_glyph(self, e: Ev) -> bool:
        x, y = getattr(e, "x0", e.x), getattr(e, "y0", e.y)
        return GLYPH_X <= x < GLYPH_X + GLYPH_W and DOCK_Y <= y < DOCK_Y + DOCK_H

    def open_talk(self, mode: str, initial_question: str = "") -> None:
        if self.state in ("playing", "waiting", "plain", "again"):
            self.hush()
            self.state, self.replay = ("pause" if self.state in ("plain", "again") else "held"), True
        elif self.state == "pause":
            self.pause_vo.stop()
        step_idx = min(self.i, len(self.st) - 1)
        self.app.logm("step %d: %s" % (step_idx, "answering the pause" if mode == "answer" else "a raised hand"))

        def mark_answered() -> None:
            if mode == "answer": self.answered_steps.add(step_idx)

        self.app.push(talk.Talk, self.art, step_idx, mode, initial_question, mark_answered)

    def press_down(self) -> None:
        a = self.app
        self.hush()
        if self.state in ("playing", "waiting"): self.state, self.replay = "held", True
        if HEARD:
            self.mic = "hearing"
            a.redraw(RD_FAST)
            a.after(0.25, lambda: self.glyph_heard(True, HEARD.pop(0)))
            return
        m = a.mic()
        if m < 2:
            self.held = False
            self.mic_note = "Connect your headset to talk (or tap Type)" if m == 1 else "No microphone: tap Type"
            a.redraw(RD_FAST); return
        self.mic, self.mic_note = "starting", ""
        g = self.gen

        def on(what, v):
            if g != self.gen: return
            if what == "rec": self.mic = "listening"; a.redraw(RD_FAST)
            elif what == "done":
                if float(v or 0) < 0.5:
                    self.mic, self.mic_note = "idle", "Hold the glyph while you talk"
                    a.redraw(RD_FAST); return
                self.mic = "hearing"; a.redraw(RD_FAST)
                a.transcribe(self.wav, lambda ok, text, *r: self.glyph_heard(ok, text))
            elif what == "err":
                self.mic, self.mic_note = "idle", str(v); a.redraw(RD_FAST)

        a.record(self.wav, on, max_s=180, wave=True)
        a.redraw(RD_FAST)

    def press_up(self) -> None:
        if self.mic in ("starting", "listening"):
            try: self.app.record_stop()
            except Exception: self.mic = "idle"
        self.app.redraw(RD_FAST)

    def glyph_heard(self, ok: bool, text: str) -> None:
        self.mic = "idle"
        t = " ".join((text or "").split())
        if not ok or not t:
            self.mic_note = text if not ok else "Didn't catch that — try holding the glyph again"
            self.app.redraw(RD_FAST); return
        self.mic_note = ""
        mode = "answer" if self.state == "pause" else "ask"
        self.open_talk(mode, initial_question=t)

    # ---- drawing ----

    def draw_tts_pill(self, d: Draw) -> float:
        """Agent's native TTS voice/speed dropdown pill placed cleanly to the left of the system status pill."""
        x = 562.0 - TTS_W                  # 458.0: sits cleanly left of the status pill (x=576..758)
        y = (HEADER_H - TTS_S) / 2.0 - 1.0
        d.text_box(SEMI, 14.5, 76.0, 0, x - 88.0, HEADER_H, LEFT, BLACK, self.art["title"])
        d.round_rect(x, y, TTS_S + TTS_CARET, TTS_S, 16, BLACK)
        d.line(x + TTS_S, y + 14, x + TTS_S, y + TTS_S - 14, 1.5, GRAY)
        cx, cy = x + TTS_S + TTS_CARET / 2.0 - 2.0, y + TTS_S / 2.0 + 3.0
        d.polygon([cx - 9, cy - 5, cx + 9, cy - 5, cx, cy + 6], WHITE)
        d.glyph("speaking_head", x + TTS_S / 2.0, y + TTS_S / 2.0, TTS_S * 0.66, WHITE)
        d.hot(HOT_TTS, x - 6, y - 4, TTS_W + 12, TTS_S + 8, 16)
        return x + TTS_S + TTS_CARET / 2.0

    def think_text(self, s: dict) -> str:
        return s.get("think") or "Take a moment with that."

    def pause_card_h(self, s: dict) -> float:
        n = self.app.text_lines(BOLD, 10.5, W - 56, self.think_text(s))
        extra = 26.0 if (self.app.mode_of(self.shelf_key) == "mastery" and s.get("kind") == "check" and self.i not in self.answered_steps) else 0.0
        return 46.0 + n * self.app.line_h(BOLD, 10.5) + 18.0 + 68.0 + 20.0 + extra

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("")
        ax = self.draw_tts_pill(d)
        n = len(self.st)
        d.progress_bar(MARGIN, HEADER_H + 8, W, 10, min(self.i, n) / max(1, n))

        if self.state == "end":
            self.draw_end(d)
            if self.tts_card: kit.voice_card(d, self.app, ax)
            return

        s = self.st[self.i]
        is_pause = self.state in ("pause", "plain", "again")
        pause_top = (STATUS_Y - 12.0 - self.pause_card_h(s)) if is_pause else STATUS_Y - 10.0

        # Sub-header: Part N of M · Title  (left)  |  Page X of Y (right)
        sub_y = HEADER_H + 26.0
        d.text_box(SANS, 9.5, MARGIN, sub_y, W - 150, 30, LEFT, GRAY,
                   "Part %d of %d · %s" % (s["part"] + 1, len(self.art["parts"]), s["part_title"]))

        body_y = sub_y + 42.0
        # Quote citation reserves 36px at bottom of body band
        cite_h = 36.0 if (s.get("quote") and not self.shown_plain) else 0.0
        band = max(120.0, pause_top - body_y - cite_h - 8.0)
        text_x = MARGIN + (24.0 if (s.get("quote") and not self.shown_plain) else 0.0)
        text_w = W - (24.0 if (s.get("quote") and not self.shown_plain) else 0.0)

        self.lay_out(text_w, band)
        # Auto-follow page as sentence advances
        if 0 <= self.sent_at < len(self.boxes) and self.boxes[self.sent_at]:
            b = self.boxes[self.sent_at]
            self.page = self.page_of(b[min(len(b) - 1, int(self.sent_frac * len(b)))][1])
        np = self.npages()
        p = max(0, min(self.page, np - 1))
        self.page = p

        if np > 1:
            d.text_box(SANS, 9, DW - MARGIN - 140, sub_y, 140, 30, RIGHT, GRAY, "Page %d of %d" % (p + 1, np))

        y0, y1 = self.pages[p], self.pages[p + 1]
        if self.view_text:
            d.rich(text_x, body_y, text_w, self.rich_md(), TEXT_PT, y0, y1)
            if s.get("quote") and not self.shown_plain:
                bar_h = min(band, max(36.0, y1 - y0))
                d.fill_rect(MARGIN, body_y + 4, 4, bar_h - 8, BLACK)
                d.text_box(SANS, 9, text_x, body_y + bar_h + 4, text_w, 28, LEFT, GRAY, self.cite(s))
            # Live underline on the exact sentence currently being read aloud!
            if 0 <= self.sent_at < len(self.boxes):
                lines: "dict[float, list[float]]" = {}
                for bx, by, bw, bh in self.boxes[self.sent_at]:
                    if not (y0 - 0.5 <= by < y1 - 0.5): continue
                    l = lines.setdefault(round(by, 1), [bx, bx + bw, bh])
                    l[0], l[1], l[2] = min(l[0], bx), max(l[1], bx + bw), max(l[2], bh)
                for by, (lx0, lx1, bh) in lines.items():
                    d.hline(text_x + lx0, text_x + lx1, body_y + by - y0 + bh * 0.93, 2.5, BLACK)

        if is_pause:
            self.draw_pause_card(d, s, pause_top)

        self.draw_dock(d, is_pause)
        if self.tts_card:
            kit.voice_card(d, self.app, ax)

    def cite(self, s: dict) -> str:
        src = self.art.get("sources", {}).get(s.get("source", ""), {})
        return ", ".join(x for x in (src.get("by", ""), src.get("short") or src.get("title", ""), s.get("cite", "")) if x)

    def draw_pause_card(self, d: Draw, s: dict, y: float) -> None:
        h = STATUS_Y - 12.0 - y
        d.round_rect(MARGIN, y, W, h, 24, WHITE)
        d.round_frame(MARGIN, y, W, h, 24, 3, BLACK)
        kind = s.get("kind", "")
        label = PAUSE_TITLE.get(kind, "Thinking pause")
        d.text_box(SEMI, 9.5, MARGIN + 26, y + 14, W - 52, 28, LEFT, GRAY, label)
        qy = d.text_wrap(BOLD, 10.5, MARGIN + 26, y + 46, W - 52, 0, 0, LEFT, BLACK, self.think_text(s))

        need_check = (self.app.mode_of(self.shelf_key) == "mastery" and kind == "check" and self.i not in self.answered_steps)
        if need_check:
            d.text_box(SANS, 8.5, MARGIN + 26, qy + 4, W - 52, 24, LEFT, DARK, "Mastery mode: hold the glyph below to answer first")

        busy = self.state != "pause"
        by = y + h - 84.0
        has_quote = bool(s.get("quote"))
        if has_quote:
            bw = (W - 52 - 16) / 2.0
            if s.get("plain") and not self.shown_plain:
                d.small_button(HOT_PLAIN, MARGIN + 26, by, bw, 68, "Saying it…" if self.state == "plain" else "Another way")
            else:
                d.small_button(HOT_AGAIN, MARGIN + 26, by, bw, 68, "Saying it…" if self.state == "again" else "Hear it again")
            d.small_button(HOT_GO, MARGIN + 26 + bw + 16, by, bw, 68, "Continue", 0 if (busy or need_check) else 1)
        else:
            d.small_button(HOT_GO, MARGIN + 26, by, W - 52, 68, "Continue", 0 if (busy or need_check) else 1)

    def dock_status(self, is_pause: bool) -> str:
        if self.mic_note: return self.mic_note
        if self.mic == "starting": return "Wait for the beep…"
        if self.mic == "listening": return "Listening… let go to send"
        if self.mic == "hearing": return "Hearing you…"
        if self.state == "waiting": return "Getting the voice ready…"
        if self.state == "held": return "Paused · hold the glyph anytime to ask"
        if self.why: return "%s · reading silently" % self.why
        if is_pause: return "Hold the glyph to answer aloud"
        return "Hold the glyph anytime to ask a question"

    def draw_dock(self, d: Draw, is_pause: bool) -> None:
        # Status line + compact Type pill at right (for noisy rooms / no mic)
        tw = 96.0
        d.text_box(SANS, 8.5, MARGIN, STATUS_Y, W - tw - 12, 28, LEFT, GRAY, self.dock_status(is_pause))
        d.round_frame(DW - MARGIN - tw, STATUS_Y - 4, tw, 34, 17, 1.8, DARK)
        d.text_box(SEMI, 8.5, DW - MARGIN - tw, STATUS_Y - 4, tw, 34, CENTRE, DARK, "Type")
        d.hot_shape(HOT_TYPE, DW - MARGIN - tw - 8, STATUS_Y - 10, tw + 16, 46, DW - MARGIN - tw, STATUS_Y - 4, tw, 34, 17)

        # Left: Pause / Resume
        paused = self.state in ("held", "silent")
        p_label = "Resume" if self.state == "held" else ("Play" if self.state == "silent" else "Pause")
        d.button(HOT_PAUSE, PAUSE_X, BTN_Y, PAUSE_W, BTN_H, p_label, 1 if paused else 0)

        # Center: Always-present Visual Microphone Glyph (press & hold anytime!)
        active = self.held or self.mic in ("starting", "listening")
        d.round_rect(GLYPH_X, DOCK_Y, GLYPH_W, DOCK_H, 24, WHITE)
        d.round_frame(GLYPH_X, DOCK_Y, GLYPH_W, DOCK_H, 24, 7 if active else 3, BLACK)
        d.vglyph(GLYPH_X + 12, DOCK_Y + 12, 3, GLYPH_COLS)

        # Right: Page / step turn buttons (‹ and ›)
        can_prev = (self.page > 0 or self.i > 0)
        d.round_rect(PREV_X, BTN_Y, TURN_W, BTN_H, 20, WHITE)
        d.round_frame(PREV_X, BTN_Y, TURN_W, BTN_H, 20, 2.5, BLACK if can_prev else LIGHT)
        d.text_box(BOLD, 16, PREV_X, BTN_Y, TURN_W, BTN_H, CENTRE, BLACK if can_prev else LIGHT, "‹")
        if can_prev: d.hot_shape(HOT_PREV, PREV_X - 4, BTN_Y - 6, TURN_W + 8, BTN_H + 12, PREV_X, BTN_Y, TURN_W, BTN_H, 20)

        d.round_rect(NEXT_X, BTN_Y, TURN_W, BTN_H, 20, BLACK if self.state == "silent" else WHITE)
        d.round_frame(NEXT_X, BTN_Y, TURN_W, BTN_H, 20, 2.5, BLACK)
        d.text_box(BOLD, 16, NEXT_X, BTN_Y, TURN_W, BTN_H, CENTRE, WHITE if self.state == "silent" else BLACK, "›")
        d.hot_shape(HOT_NEXT, NEXT_X - 4, BTN_Y - 6, TURN_W + 8, BTN_H + 12, NEXT_X, BTN_Y, TURN_W, BTN_H, 20)

    def draw_end(self, d: Draw) -> None:
        y = HEADER_H + 50
        d.text_box(BOLD, 15, MARGIN, y, W, 50, LEFT, BLACK, "Socrates would like a word")
        y = d.text_wrap(SANS, 10.5, MARGIN, y + 60, W, 0, 0, LEFT, DARK,
                        "He knows nothing about it, he says. In Debate, teach it to him: he'll ask until you find "
                        "what you can explain, and what you can't yet.") + 24
        a, stop = self.app, DH - 250
        for k, q in enumerate(self.art.get("socrates", [])):
            if y + min(2, a.text_lines(SANS, 10.5, W - 44, q["ask"])) * a.line_h(SANS, 10.5) > stop: break
            d.text_box(BOLD, 10.5, MARGIN, y, 40, 32, LEFT, BLACK, "%d" % (k + 1))
            y = d.text_wrap(SANS, 10.5, MARGIN + 44, y, W - 44, 2, 0, LEFT, BLACK, q["ask"]) + 18
        d.button(HOT_TEACH, MARGIN, DH - 230, W, 84, "Defend it in an oral exam", 1)
        d.small_button(HOT_RESTART, MARGIN, DH - 120, W, 72, "Hear the lesson again")

    # ---- navigation & events ----

    def step_prev(self) -> None:
        if self.page > 0:
            self.hush()
            self.page -= 1
            if self.state == "playing": self.state = "held"; self.replay = True
            self.app.redraw(RD_FAST)
        elif self.i > 0:
            self.go(self.i - 1, force_silent=(self.state == "silent"))

    def step_next(self) -> None:
        if self.page + 1 < self.npages():
            self.hush()
            self.page += 1
            if self.state == "playing": self.state = "held"; self.replay = True
            self.app.redraw(RD_FAST)
            return
        s = self.st[self.i]
        if self.state in ("pause", "plain", "again"):
            self.hush(); self.go(self.i + 1)
        elif s.get("quote") and self.app.pauses():
            self.hush()
            self.state = "pause"
            self.app.logm("step %d: a thinking pause after the quotation" % self.i)
            self.app.redraw()
            self.speak_pause_question(s)
        else:
            self.go(self.i + 1, force_silent=(self.state == "silent"))

    def resume(self) -> None:
        self.sync_voice()
        self.app.redraw(RD_FLASH)

    def tap(self, hot: int, e: Ev) -> None:
        if self.tts_card:
            if kit.voice_card_tap(self.app, hot, self.voice_changed):
                self.app.redraw(RD_FAST); return
            self.tts_card = False
            self.app.redraw(RD_FAST); return
        if hot == HOT_TTS:
            self.tts_card = True; self.app.redraw(RD_FAST); return
        if hot == HOT_TYPE:
            self.open_talk("answer" if self.state == "pause" else "ask"); return
        if hot == HOT_PAUSE:
            if self.state in ("playing", "waiting"):
                self.app.play_pause(); self.state = "held"; self.app.redraw(RD_FAST)
            elif self.state == "held":
                if self.replay:
                    self.replay = False; self.go(self.i)
                else:
                    self.app.play_resume(); self.state = "playing"; self.app.redraw(RD_FAST)
            elif self.state == "silent":
                self.why = ""; self.go(self.i)
            elif self.state in ("plain", "again"):
                self.hush(); self.state = "pause"; self.app.redraw(RD_FAST)
            return
        if hot == HOT_PREV: self.step_prev(); return
        if hot == HOT_NEXT: self.step_next(); return
        if hot == HOT_GO and self.state in ("pause", "plain", "again"):
            self.hush(); self.go(self.i + 1); return
        if hot == HOT_PLAIN and self.state == "pause": self.from_pause("plain"); return
        if hot == HOT_AGAIN and self.state == "pause": self.from_pause("again"); return
        if hot == HOT_TEACH and self.state == "end": self.app.teach(self.art); return
        if hot == HOT_RESTART and self.state == "end":
            self.why = ""; self.app.redraw(RD_FLASH); self.go(0); return

    def other(self, e: Ev) -> None:
        if self.tts_card or self.state == "end": return
        if e.type == "down" and self.in_glyph(e) and self.mic == "idle":
            self.held = True
            self.press_down()
        elif e.type == "up" and self.held:
            self.held = False
            self.press_up()
        elif e.type == "key":   # physical page-turn buttons (Oasis)
            k = getattr(e, "key", "")
            if k in ("next", "down"): self.step_next()
            elif k in ("prev", "up"): self.step_prev()


# ---- Settings & App ----

class PlatoSettings(kit.Settings):
    title = "Academy"
    pauses: bool = kit.Switch("Thinking pauses", default=True, heading="Lessons",
                              note="Stop for predictions, checks, and quotations (spoken in a second voice).")
    voice: str = kit.VoicePick("Voice", default=voiceover.VOICE, default_name=voiceover.VOICE_NAME,
                               note="The default lecturer voice through headphones.")
    push_to_talk: bool = kit.Switch("Push to talk", default=True, heading="Talking with the teacher",
                                    note=lambda on: "Hold the glyph while you talk." if on else "Tap to start talking, tap again to send.")
    model: str = kit.ModelPick("Model", note="The teacher who answers when you ask a question.")

    def voice_id(self) -> str:
        v = self.voice
        return voiceover.VOICE if v in ("", "1") else "" if v == kit.NO_VOICE else v


class PlatoApp(kit.App):
    id = "plato"
    home = Home
    settings = PlatoSettings
    inbox = lambda a: a.file_inbox()
    later: "list[dict]"
    arts: "list[dict]"
    progress: "dict[str, int]"
    modes: "dict[str, str]"

    def setup(self) -> None:
        self.arts = artifacts(self.data)
        self.later = []
        try:
            with open(os.path.join(self.data, "later.json"), encoding="utf-8") as f: self.later = json.load(f)
        except (OSError, ValueError): pass
        self.progress = {}
        try:
            with open(os.path.join(self.data, "progress.json"), encoding="utf-8") as f: self.progress = json.load(f)
        except (OSError, ValueError): pass
        self.modes = {}
        try:
            with open(os.path.join(self.data, "modes.json"), encoding="utf-8") as f: self.modes = json.load(f)
        except (OSError, ValueError): pass

    def active_voice(self) -> str:
        """Studio voice from the Agent TTS dropdown (if a Studio voice is chosen), else Academy's setting."""
        try: vid, _, _, _ = self.voice()
        except Exception: vid = ""
        if vid and not vid.startswith("kindle:"):
            return vid[7:] if vid.startswith("studio:") else vid
        return self.settings.voice_id() or voiceover.VOICE

    def active_rate(self) -> float:
        """Reading speed from the Agent TTS dropdown (0.6×..2.0×)."""
        try:
            _, _, r, rates = self.voice()
            f = rates[r] if 0 <= r < len(rates) else 1.0
            return min(2.0, max(0.6, float(f)))
        except Exception:
            return 1.0

    def pauses(self) -> bool:
        return bool(self.settings.pauses)

    def mode_of(self, shelf_key: str) -> str:
        m = self.modes.get(shelf_key, "understand")
        return m if m in MODES else "understand"

    def set_mode(self, shelf_key: str, mode: str) -> None:
        if mode not in MODES: return
        self.modes[shelf_key] = mode
        p = os.path.join(self.data, "modes.json")
        try:
            with open(p + ".tmp", "w", encoding="utf-8") as f: json.dump(self.modes, f, indent=1)
            os.replace(p + ".tmp", p)
        except OSError: pass

    def keep_later(self, q: str, aid: str) -> None:
        self.later.append({"q": q, "from": aid, "at": int(time.time())})
        self.toast("Saved for later: it can be a lesson of its own")
        self.save_later()

    def file_inbox(self) -> None:
        n = 0
        for path, it in self.inbox_items():
            q = " ".join(str(it.get("q", "")).split())[:300] if it.get("kind") == "question" else ""
            if q: self.later.append({"q": q, "from": str(it.get("from", "agora"))[:40], "at": int(time.time())}); n += 1
            try: os.unlink(path)
            except OSError: pass
        if n:
            self.save_later()
            self.logm("academy: %d question%s from Debate" % (n, "" if n == 1 else "s"))

    def save_later(self) -> None:
        p = os.path.join(self.data, "later.json")
        try:
            with open(p + ".tmp", "w", encoding="utf-8") as f: json.dump(self.later, f, indent=1)
            os.replace(p + ".tmp", p)
        except OSError: pass

    def teach(self, art: dict) -> None:
        asks = [str(q.get("ask", "")) for q in art.get("socrates", []) if q.get("ask")][:5]
        self.logm("academy: %s, to the oral exam" % art["id"])
        self.hand(AGORA, {"kind": "teach", "id": art["id"], "title": art["title"], "question": art.get("question", ""),
                          "asks": asks}, open="teach", keep=True)

    def keep_progress(self, aid: str, i: int) -> None:
        self.progress[aid] = i
        p = os.path.join(self.data, "progress.json")
        try:
            with open(p + ".tmp", "w", encoding="utf-8") as f: json.dump(self.progress, f)
            os.replace(p + ".tmp", p)
        except OSError: pass


app = PlatoApp()


def goto_series(a: PlatoApp, idx: str = "0") -> None:
    shelves = build_shelves(a.arts)
    a.push(SeriesScreen, shelves[min(int(idx), len(shelves) - 1)])


def goto_overview(a: PlatoApp, aid: str = "smith-invisible-hand") -> None:
    art = next(x for x in a.arts if x["id"] == aid)
    a.push(LessonOverview, art)


def goto_lesson(a: PlatoApp, aid: str = "smith-invisible-hand", at: str = "0", state: str = "silent", plain: str = "", tts: str = "") -> None:
    """(`shot plato+lesson:ID:STEP:STATE[:plain[:tts]]`)"""
    art = next(x for x in a.arts if x["id"] == aid)
    a.push(Lesson, art, int(at), state)
    top = a.top()
    top.shown_plain = bool(plain)
    top.tts_card = bool(tts)
    if state == "playing":
        top.sent_at = 0


def goto_talk(a: PlatoApp, aid: str = "smith-invisible-hand", at: str = "11", mode: str = "answer") -> None:
    """(`shot plato+talk:ID:STEP:MODE`)"""
    art = next(x for x in a.arts if x["id"] == aid)
    a.push(talk.Talk, art, int(at), mode)
