"""
The Academy — where Plato teaches us: bookshelf, learner intent, flowing narrated lessons with live sentence
underlining & auto page turns, always-present microphone glyph for off-the-cuff questions, distinct-voice
Thinking Pauses, and Debate's Oral Exam.

Screens:
  Home            Read-Along-style bookshelf of book series (and Topics): covers with spines, lesson counts, progress.
  SeriesScreen    Inside one book at one of the sizes it was made at (the book in 30 minutes, 1/8 or 1/4 of it):
                  the size, and Sizes for the others (SizesSheet: open one, or make one); how engaged (Listen · Pause
                  and think · Answer aloud; the 30 minutes is only listened to); then the units in order.
  SizesSheet      A book's three sizes over the screen that asked. Home shows it for a book that has two or more.
  LessonOverview  Inside one lesson: essential question, why it matters, objectives, full table of contents (tap any
                  part to jump directly there), Begin/Resume, and Oral exam.
  Lesson          Flowing multi-page lecture player:
                  - Header: Back + Agent's native TTS voice/speed dropdown (kit.voice_card) + Aa font adjuster.
                  - Body: paginated rich text with live sentence underlining and automatic page turns as voice speaks.
                  - A lesson's bottom lines and cast: lists, said row by row; a recap asks for them first and waits
                    two seconds. The bottom lines stay a tap away; "In the book" opens Read Along at a step's paragraphs.
                  - Thinking Pauses: spoken aloud in a distinct Studio voice (bf_emma / af_heart), typed by pedagogy
                    (Guess first [predict], Check your understanding [check], Apply it [apply]), with Another way /
                    Hear it again and Continue. Played as the engagement dial says: Listen asks, waits two seconds
                    and answers without stopping; Pause and think stops until a tap, then says the answer; Answer
                    aloud stops for a spoken answer, and a skipped check earns nothing.
                  - Always-present bottom dock: Visual Microphone Glyph on the left (press & hold anytime to ask an
                    off-the-cuff question or answer a pause — pops into talk.py and returns cleanly) and ⏮ ⏸/▶ ⏭
                    transport buttons on the right.

Data (app.data): artifacts/ (lessons built by bookmaker.py), vo/ (audio cache), progress.json ({artifact_id: step}),
modes.json ({shelf_key: "explore"|"understand"|"mastery"}: Listen, Pause and think, Answer aloud), talks/ (teacher
chats), index/ (each book's paragraphs, for the teacher: booklook.py), later.json (saved questions).
"""
import json
import os
import re
import time
from typing import Any, Callable

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, PALE, RD_FAST, RD_FLASH, RD_FULL,
    RICH_LOOSE, RICH_SERIF, RICH_TIGHT, RIGHT, SANS, SEMI, WHITE, Draw, Ev,
)

DEFAULT_VOICE = "mine:0ccfdfea1671"   # Micah v1 (matches voiceover.VOICE)
DEFAULT_VOICE_NAME = "Micah v1"
_scene_zoom_cls: Any = None


def _scene_zoom_screen():
    global _scene_zoom_cls
    if _scene_zoom_cls is None:
        import visuals
        _scene_zoom_cls = visuals.make_zoom_screen(kit, slate)
    return _scene_zoom_cls


def norm_book_key(title: str) -> str:
    s = re.sub(r"[^a-z0-9]+", " ", (title or "").lower()).strip()
    if s.startswith("the ") and len(s) > 6:
        s = s[4:].strip()
    return s


def done_unit_set(m: dict) -> "set[int]":
    du = m.get("done_units")
    if isinstance(du, list):
        return {int(x) for x in du if isinstance(x, int) and x >= 0}
    if isinstance(du, int) and du > 0:
        return set(range(du))
    return set()


def _slug(s: str, n: int = 40) -> str:
    t = s or ""
    if not t.isascii():
        import unicodedata
        t = unicodedata.normalize("NFKD", t).encode("ascii", "ignore").decode()
    t = re.sub(r"[^a-z0-9]+", "-", t.lower()).strip("-")
    if len(t) > n:
        t = t[:n + 1].rsplit("-", 1)[0] if "-" in t[:n + 1] else t[:n]
    return t or "book"

HERE = os.path.dirname(os.path.abspath(__file__))
DEBATE = "debate"                     # Debate's app id (Oral exam / Socrates)
W = DW - 2 * MARGIN

# Agent-style TTS dropdown geometry (matches kit.CallScreen)
TTS_S = getattr(kit, "TTS_S", 68.0)
TTS_CARET = getattr(kit, "TTS_CARET", 36.0)
TTS_W = TTS_S + TTS_CARET

# Always-present voice-first bottom dock:
#   Left: [ Visual Microphone Glyph ] (396)   Right: [⏮] (84) [⏸/▶] (86) [⏭] (84)
DOCK_H = 108.0                       # 7 * 12 + 24 (matches stage.py & kit.CallScreen)
DOCK_Y = DH - 22.0 - DOCK_H          # 894.0
GLYPH_COLS = 31
GLYPH_W = GLYPH_COLS * 12.0 + 24.0   # 396.0
GLYPH_X = MARGIN                     # 36.0..432.0
BTN_Y = DOCK_Y + 12.0                # 906.0 (vertically centered 84px audio transport)
BTN_H = 84.0
PREV_X, PREV_W = 448.0, 84.0         # 448..532: ⏮ previous section/block
PAUSE_X, PAUSE_W = 542.0, 86.0       # 542..628: ⏸ / ▶ play/pause vector icon
NEXT_X, NEXT_W = 638.0, 84.0         # 638..722: ⏭ next section/block
STATUS_Y = DOCK_Y - 36.0             # 858.0

TEXT_PT = 12.0
QUOTE_PT = 11.2                      # slightly refined size for italic book quotes

# Bottom pause card (covers/replaces the bottom transport dock cleanly so it NEVER covers the quote)
CARD_BOTTOM = DH - 20.0              # 1004.0
CARD_H = 248.0
CARD_Y = CARD_BOTTOM - CARD_H        # 756.0 (leaves 545+ px above for italic quotes)
PAU_GLYPH_COLS = 50
PAU_GLYPH_W = PAU_GLYPH_COLS * 12.0 + 24.0   # 624.0
PAU_GLYPH_X = MARGIN + (W - PAU_GLYPH_W) / 2.0
PAU_GLYPH_Y = CARD_Y + 48.0          # 804.0
PAU_GLYPH_H = 108.0

PAUSE_VOICE_PRIMARY = "bf_emma"      # distinct voice for Thinking Pause questions (vs Micah v1 lecturer)
PAUSE_VOICE_ALT = "af_heart"

# How engaged (modes.json keeps these keys): the same narration at each stop, the pauses played differently.
MODES = ("explore", "understand", "mastery")
MODE_LABEL = {"explore": "Listen", "understand": "Pause and think", "mastery": "Answer aloud"}
MODE_DESC = {
    "explore": "Never stops · each question is asked, then answered",
    "understand": "Stops at each question until you tap",
    "mastery": "Stops for your answer aloud · the teacher checks it",
}
LISTEN_GAP = 2.0                     # seconds of quiet between a question and its answer
STATUS_LABEL = {"explored": "Explored", "completed": "Completed", "mastered": "Mastered"}
STATUS_RANK = {"": 0, "explored": 1, "completed": 2, "mastered": 3}
PAUSE_TITLE = {
    "predict": "Guess first",
    "check": "Check your understanding",
    "apply": "Apply it",
    "faded": "Complete the step",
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
HOT_HINT = 11
HOT_HEAR_PAUSE = 12
HOT_SHELF_PREV = 20
HOT_SHELF_NEXT = 21
HOT_ASK_SOON = 22
HOT_ADD = 23
HOT_TIMELINE = 24
HOT_REVIEW = 25
HOT_HOME_RESUME = 26
HOT_SER_RESUME = 27
HOT_LESSON_MODE = 28
HOT_MODE0 = 30                       # 30, 31, 32 (SeriesScreen 3-segment pill)
HOT_MODE_PICK0 = 33                  # 33, 34, 35 (overlay mode switcher card)
HOT_START = 40
HOT_EXAM = 41
HOT_OV_TAB0 = 42
HOT_OV_TAB1 = 43
HOT_TEST_OUT = 44                    # ZPD Diagnostic Placement ("Test out ›") on LessonOverview
HOT_PL_DONTKNOW = 45                 # PlacementScreen "I don't know"
HOT_PL_NEXT = 46                     # PlacementScreen "Next question" / "Start at Part N" / "Back to course"
HOT_REV_SHOW = 50
HOT_REV_RATE1 = 51                   # 51..54 (Again, Hard, Good, Easy)
HOT_PAGE_PREV = 56
HOT_PAGE_NEXT = 57
HOT_AA = 60                          # Header Aa font adjuster pill
HOT_AA_CARD = 61                     # Tap inside Aa card (absorbs)
HOT_AA_DISMISS = 62                  # Tap outside Aa card (closes)
HOT_AA_SMALLER = 63
HOT_AA_LARGER = 64
HOT_AA_FONT0 = 65                    # 65=Sans, 66=Serif
HOT_AA_SPC0 = 67                     # 67=Tight, 68=Normal, 69=Loose
HOT_SCENE_ZOOM = 74                  # Tap inline scene.py diagram to view full-screen
HOT_WE_REVEAL = 75                   # Understand-mode optional reveal for a faded worked-example step
HOT_BUILD_ED = 78                    # SeriesScreen: the strip of a size that is being made (opens its build)
HOT_NEXT_ART = 79                    # the next lesson's button (a Book Overview's end -> Lesson 01)
HOT_DEL_ART = 81                     # LessonOverview trash button (opens kit.Confirm popup)
HOT_DEL_EDITION = 82                 # SeriesScreen trash button (deletes the size shown, or the whole book, via kit.Confirm)
HOT_READ_ASSIGN = 83                 # LessonOverview Reading Assignment strip (opens Read Along at the passage)
HOT_ASK_GO = 84                      # AskIntroScreen CTA ("Ask your question")
HOT_LINES = 85                       # Lesson: the bottom lines, a tap away
HOT_IN_BOOK = 86                     # Lesson: Read Along at the paragraphs this step condenses
HOT_SIZES = 87                       # SeriesScreen: the size shown, and the others (SizesSheet)
HOT_SIZE0 = 90                       # SizesSheet: 90.. one per size
HOT_OV_TAB2 = 89                     # LessonOverview third tab
HOT_PLAN = 88                        # LessonOverview, a lesson course's overview: its plan, to change (the build's screen)
HOT_BUILD0 = 300                     # active/plan-ready build covers on Home
ASK_HERO = os.path.join(HERE, "assets", "ask-plato-hero.jpg")

# A book is made at a size, and may be made at more than one (lessonmaker.py): the whole of it in thirty minutes, or
# lessons at 1/8 or 1/4 of its length. "course" is what was not made from a book that way: Ask Plato's and the
# courses Academy ships with (bookmaker.py's Course).
SIZES = ("quick", "lesson8", "lesson4")
EDITIONS = SIZES + ("course",)
EDITION_LABEL = {"quick": "30 min", "lesson8": "1/8", "lesson4": "1/4", "course": "Course"}
EDITION_WHAT = {
    "quick": ("The book in 30 minutes", "The bottom lines, then the argument in the author's order in one sitting. Only listened to."),
    "lesson8": ("1/8 of the book", "Lessons of about fifteen minutes: the book in the author's order, the time spent where it hangs."),
    "lesson4": ("1/4 of the book", "The same lessons with twice the room: more of the author's examples and reasoning."),
    "course": ("Course", "A guided course."),
}

THRESHOLDS = {
    1: "Threshold 1 · The Big Bang",
    2: "Threshold 2 · Stars Light Up",
    3: "Threshold 3 · New Chemical Elements",
    4: "Threshold 4 · Earth & Solar System",
    5: "Threshold 5 · Life on Earth",
    6: "Threshold 6 · Collective Learning",
    7: "Threshold 7 · Agriculture",
    8: "Threshold 8 · The Modern Revolution",
}
HOT_ITEM0 = 100                      # books / lessons / parts

HEARD = [t for t in os.environ.get("ACADEMY_HEARD", "").split("|") if t]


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


def listed_rows(s: dict) -> "list[str]":
    """What each row of a listed step (a lesson's bottom lines, its cast) is said as, in order."""
    if s.get("points"): return [str(p.get("text") or "") for p in s["points"]]
    return ["%s, %s." % (c.get("name", ""), c.get("role", "")) for c in s.get("cast") or []]


def listed_said(s: dict) -> "tuple[list[str], int]":
    """A listed step as it is said: (its `say` cut at its rows: the opening words' sentences, then one utterance a
    row; how many utterances come before the first row). (sentences of `say`, -1) when a row is not in it."""
    said = " ".join(str(s.get("say") or "").split())
    cuts: "list[int]" = []
    pos = 0
    for t in listed_rows(s):
        at = said.find(" ".join(t.split())[:24], pos) if t.strip() else -1
        if at < 0: return sentences(said), -1
        cuts.append(at)
        pos = at + 1
    if not cuts: return sentences(said), -1
    head = sentences(said[:cuts[0]])
    rows = [said[a:b].strip() for a, b in zip(cuts, cuts[1:] + [len(said)])]
    return head + rows, len(head)


def spoken(s: dict) -> "list[str]":
    """The utterances of a step's `say` or quotation, as the player says and caches them."""
    if s.get("points") or s.get("cast"): return listed_said(s)[0]
    return sentences(s.get("say") or s.get("quote") or "")


def md_escape(t: str) -> str:
    return re.sub(r"([\\`*_#>\[\]])", r"\\\1", t or "")


def pause_voice_for(lecturer_voice: str) -> str:
    return PAUSE_VOICE_ALT if lecturer_voice == PAUSE_VOICE_PRIMARY else PAUSE_VOICE_PRIMARY


def style_of(a: dict) -> str:
    st = str(a.get("style") or (a.get("made") or {}).get("style") or "course").strip().lower()
    return "lesson" if st == "lesson" else "course"


def edition_of(a: dict) -> str:
    """Which of EDITIONS an artifact (or a build's meta) belongs to. A lesson's ratio 0 is the thirty minutes."""
    if style_of(a) != "lesson": return "course"
    r = a.get("ratio")
    if r is None: r = (a.get("made") or {}).get("ratio", 8)
    return {"0": "quick", "4": "lesson4"}.get(str(r), "lesson8")


def edition_style(ed: str) -> "tuple[str, int]":
    """(build style, ratio) of an edition."""
    return ("lesson", {"quick": 0, "lesson4": 4}.get(ed, 8)) if ed in SIZES else (ed, 0)


def is_quick(a: dict) -> bool:
    """The book in thirty minutes: one sitting, only listened to."""
    return style_of(a) == "lesson" and edition_of(a) == "quick"


def is_overview(a: dict) -> bool:
    return a.get("kind") == "overview" or a.get("order") == 0


def reading_assignment_of(art: dict) -> "dict | None":
    """Return reading assignment dict {book_file, covers, chapter_title, start_quote, read_min} for ART, or None."""
    if is_overview(art):
        return None
    ra = art.get("reading_assignment")
    if isinstance(ra, dict) and (ra.get("covers") or ra.get("chapter_title") or ra.get("start_quote")):
        return {
            "book_file": str(ra.get("book_file") or (art.get("made") or {}).get("from") or ""),
            "covers": str(ra.get("covers") or ra.get("chapter_title") or "").strip(),
            "chapter_title": str(ra.get("chapter_title") or ra.get("covers") or "").strip(),
            "start_quote": str(ra.get("start_quote") or "").strip(),
            "read_min": int(ra.get("read_min") or 0),
        }
    book_file = str((art.get("made") or {}).get("from") or "")
    if not book_file:
        where = str((art.get("sources") or {}).get(art.get("book", "book"), {}).get("where") or "")
        if where.lower().startswith("your copy:"):
            book_file = where.split(":", 1)[1].strip()
    first_cite, first_quote = "", ""
    for st in art.get("steps") or []:
        if st.get("quote"):
            first_cite = str(st.get("cite") or "").strip()
            first_quote = str(st.get("quote") or "").strip()[:160]
            break
    if not (first_cite or first_quote):
        return None
    return {
        "book_file": book_file,
        "covers": first_cite or art.get("title", ""),
        "chapter_title": first_cite,
        "start_quote": first_quote,
        "read_min": 0,
    }


def deleted_ids(data: str = "") -> "set[str]":
    """Artifact IDs explicitly deleted on device (kept so bundled lessons or Studio sync don't resurrect them)."""
    if not data: return set()
    try:
        with open(os.path.join(data, "deleted.json"), encoding="utf-8") as f:
            raw = json.load(f)
        if isinstance(raw, list):
            return {str(x) for x in raw if x}
    except (OSError, ValueError):
        pass
    return set()


INDEX_VER = 3


def step_count(a: dict) -> int:
    if "steps" in a: return len(a["steps"])
    return int(a.get("_step_count") or 0)


def part_count(a: dict) -> int:
    if "parts" in a: return len(a["parts"])
    return int(a.get("_part_count") or 0)


def step_part(a: dict, idx: int) -> int:
    if "steps" in a:
        st = a["steps"]
        return int(st[idx]["part"]) if 0 <= idx < len(st) else 0
    sp = a.get("_step_parts") or ()
    return int(sp[idx]) if 0 <= idx < len(sp) else 0


def _summarize_art(a: dict, path: str) -> dict:
    """Compact metadata record cached in .arts_index.json so Home/Series/Timeline skip parsing full lesson JSONs."""
    parts = a.get("parts") or []
    step_parts: "list[int]" = []
    wc = 0
    for k, p in enumerate(parts):
        for s in (p.get("flow") or []):
            step_parts.append(k)
            wc += len((s.get("say") or s.get("quote") or "").split())
    bkey = str(a.get("book") or "")
    bsrc = (a.get("sources") or {}).get(bkey)
    sources_slim = {}
    if bkey and isinstance(bsrc, dict):
        sources_slim[bkey] = {k: bsrc[k] for k in ("short", "title", "by", "where") if k in bsrc}
    made = a.get("made")
    made_slim = {k: made[k] for k in ("from", "style", "ratio") if k in made} if isinstance(made, dict) else {}
    objs = [
        {"id": o["id"], "bloom": o.get("bloom", "understand"), "statement": o["statement"]}
        for o in (a.get("objectives") or [])
        if isinstance(o, dict) and o.get("id") and o.get("statement")
    ]
    summary: dict = {
        "id": a["id"],
        "title": a.get("title", ""),
        "order": a.get("order", 99),
        "kind": a.get("kind", ""),
        "style": a.get("style", ""),
        "ratio": a.get("ratio", 0),
        "book": bkey,
        "sources": sources_slim,
        "question": a.get("question", ""),
        "why_it_matters": a.get("why_it_matters", ""),
        "objectives": objs,
        "prerequisites": list(a.get("prerequisites") or []),
        "pin": a.get("pin") if isinstance(a.get("pin"), dict) else None,
        "made": made_slim,
        "_step_count": len(step_parts),
        "_part_count": len(parts),
        "_step_parts": step_parts,
        "_minutes": max(1, round(wc / 175)),
        "_path": path,
    }
    if a.get("unit_id"):
        summary["unit_id"] = a["unit_id"]
    return summary


def artifact_summaries(data: str = "") -> "list[dict]":
    """User-built artifacts in DATA/artifacts/ merged with shipped courses in HERE/artifacts/, backed by a
    size+mtime metadata cache (DATA/.arts_index.json) so opening Academy avoids parsing every lesson JSON."""
    idx_path = os.path.join(data, ".arts_index.json") if data else ""
    cached: "dict[str, dict]" = {}
    if idx_path:
        try:
            with open(idx_path, encoding="utf-8") as f:
                raw = json.load(f)
            if isinstance(raw, dict) and raw.get("v") == INDEX_VER and isinstance(raw.get("files"), dict):
                cached = raw["files"]
        except (OSError, ValueError):
            cached = {}

    out: "list[dict]" = []
    seen: "set[str]" = set()
    tomb = deleted_ids(data)
    new_cache: "dict[str, dict]" = {}
    dirty = False

    def _scan(d: str) -> None:
        nonlocal dirty
        if not d or not os.path.isdir(d):
            return
        try:
            entries = sorted(
                (e for e in os.scandir(d) if not e.name.startswith(".") and e.name.endswith(".json")),
                key=lambda e: e.name,
            )
        except OSError:
            return
        for ent in entries:
            p = ent.path
            try:
                st = ent.stat()
            except OSError:
                continue
            sz, mt = st.st_size, int(st.st_mtime_ns)
            rec = cached.get(p)
            if isinstance(rec, dict) and rec.get("sz") == sz and rec.get("mt") == mt and isinstance(rec.get("m"), dict):
                m = rec["m"]
                m["_path"] = p
                new_cache[p] = rec
            else:
                try:
                    with open(p, encoding="utf-8") as f:
                        full = json.load(f)
                    if not isinstance(full, dict) or not full.get("id") or not isinstance(full.get("parts"), list):
                        continue
                    if full.get("style") == "cliffnotes": continue   # (not a kind Academy plays)
                    m = _summarize_art(full, p)
                    new_cache[p] = {"sz": sz, "mt": mt, "m": m}
                    dirty = True
                except (OSError, ValueError, KeyError, TypeError) as e:
                    slate.log("artifact %s: %s" % (ent.name, e))
                    continue
            aid = m["id"]
            if aid in seen or aid in tomb:
                continue
            seen.add(aid)
            out.append(m)

    if data:
        _scan(os.path.join(data, "artifacts"))
    _scan(os.path.join(HERE, "artifacts"))
    if idx_path and (dirty or len(new_cache) != len(cached)):
        try:
            with open(idx_path + ".tmp", "w", encoding="utf-8") as f:
                json.dump({"v": INDEX_VER, "files": new_cache}, f, ensure_ascii=False, separators=(",", ":"))
            os.replace(idx_path + ".tmp", idx_path)
        except OSError:
            pass
    out.sort(key=lambda a: (shelf_of(a) == "Topics", shelf_of(a), EDITIONS.index(edition_of(a)), a.get("order", 99)))
    return out


def artifacts(data: str = "") -> "list[dict]":
    """User-built artifacts in DATA/artifacts/ merged with shipped built-in explainer courses in HERE/artifacts/."""
    out: "list[dict]" = []
    seen: "set[str]" = set()
    tomb = deleted_ids(data)

    def _scan(d: str) -> None:
        for n in sorted(os.listdir(d)) if d and os.path.isdir(d) else []:
            if n.startswith(".") or not n.endswith(".json"): continue
            try:
                p = os.path.join(d, n)
                with open(p, encoding="utf-8") as f: a = json.load(f)
                if a["id"] in seen or a["id"] in tomb or a.get("style") == "cliffnotes": continue
                a["steps"] = steps(a)
                a["_path"] = p
                seen.add(a["id"])
                out.append(a)
            except (OSError, ValueError, KeyError, TypeError) as e:
                slate.log("artifact %s: %s" % (n, e))

    if data:
        _scan(os.path.join(data, "artifacts"))
    _scan(os.path.join(HERE, "artifacts"))
    out.sort(key=lambda a: (shelf_of(a) == "Topics", shelf_of(a), EDITIONS.index(edition_of(a)), a.get("order", 99)))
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
    """Group artifacts into one cover per source book, each size it was made at inside (`by_style`, `styles`)."""
    by_norm: "dict[str, dict]" = {}
    order: "list[str]" = []
    for a in arts:
        key = shelf_of(a)
        nkey = "topics" if key == "Topics" else (norm_book_key(book_title_of(a)) or key.lower())
        if nkey not in by_norm:
            order.append(nkey)
            by_norm[nkey] = {
                "key": key,
                "norm_key": nkey,
                "title": book_title_of(a),
                "author": book_author_of(a),
                "year": book_year_of(a),
                "arts": [],
                "by_style": {ed: [] for ed in EDITIONS},
                "styles": [],
            }
        s = by_norm[nkey]
        s["arts"].append(a)
        s["by_style"][edition_of(a)].append(a)
        if not s["author"] and book_author_of(a):
            s["author"] = book_author_of(a)
        if not s["year"] and book_year_of(a):
            s["year"] = book_year_of(a)
    for s in by_norm.values():
        for st in EDITIONS:
            s["by_style"][st].sort(key=lambda x: (x.get("order", 99), x["id"]))
        s["arts"] = [a for ed in EDITIONS for a in s["by_style"][ed]]
        s["styles"] = [st for st in EDITIONS if s["by_style"][st]]
    out_list = [by_norm[k] for k in order]
    out_list.sort(key=lambda s: (s["key"] == "Topics", s["title"].strip().lower()))
    return out_list


def edition_count_label(arts: "list[dict]", style: str) -> str:
    n_main = sum(1 for a in arts if not is_overview(a) and a.get("kind") != "review")
    n = n_main or len(arts)
    if style == "quick":
        return "30 min"
    if style.startswith("lesson"):
        return "%s · %d lesson%s" % (EDITION_LABEL[style], n, "" if n == 1 else "s")
    return "%d lesson%s" % (n, "" if n == 1 else "s")


def shelf_label(shelf: dict) -> str:
    """What a book holds, for the line under its cover."""
    eds = shelf.get("styles") or []
    if len(eds) == 1: return edition_count_label(shelf["by_style"][eds[0]], eds[0])
    return " · ".join(EDITION_LABEL[e] for e in eds)


def minutes_label(m: int) -> str:
    """A length as it is shown: "25 min", "1 h", "1 h 35" (lessonmaker.minutes_label's)."""
    return "%d min" % m if m < 60 else ("%d h" % (m // 60) if m % 60 < 3 else "%d h %02d" % (m // 60, 5 * round((m % 60) / 5)))


def minutes(a: dict) -> int:
    if "_minutes" in a:
        return int(a["_minutes"])
    wc = sum(len((s.get("say") or s.get("quote") or "").split()) for s in a["steps"])
    return max(1, round(wc / 175))


def first_step_of_part(art: dict, part_idx: int) -> int:
    for idx, st in enumerate(art["steps"]):
        if st["part"] == part_idx: return idx
    return 0


def draw_aa_card(d: Draw, app: "AcademyApp", ax: float) -> None:
    """Crisp font-size / typeface / spacing dropdown anchored cleanly under the header's Aa button."""
    t = app.text_prefs()
    sizes = kit.ART_SIZES
    idx = min(range(len(sizes)), key=lambda k: abs(sizes[k] - t["pt"]))
    cw, ch = 540.0, 294.0
    x = max(MARGIN - 10.0, min(ax - cw / 2.0, DW - MARGIN + 10.0 - cw))
    y = HEADER_H + 6.0
    cx = max(x + 28.0, min(ax, x + cw - 28.0))
    d.hot_plain(HOT_AA_DISMISS, 0, HEADER_H, DW, DH - HEADER_H)
    d.round_rect(x, y, cw, ch, 22, WHITE)
    d.round_frame(x, y, cw, ch, 22, 3, BLACK)
    d.hot_plain(HOT_AA_CARD, x, y, cw, ch)
    d.polygon([cx - 14, y + 2, cx + 14, y + 2, cx, y - 10], BLACK)

    # Row 1: Size  − | 12 pt | +
    ry = y + 22.0
    d.text_box(SEMI, 9.5, x + 24, ry, 106, 56, LEFT, DARK, "Size")
    px, pw, ph, seg = x + 136.0, cw - 160.0, 56.0, 66.0
    lo, hi = idx > 0, idx + 1 < len(sizes)
    d.round_frame(px, ry, pw, ph, ph / 2.0, 2.5, BLACK)
    d.line(px + seg, ry + 12, px + seg, ry + ph - 12, 1.5, LIGHT)
    d.line(px + pw - seg, ry + 12, px + pw - seg, ry + ph - 12, 1.5, LIGHT)
    d.hline(px + 20, px + 46, ry + ph / 2.0, 3.5, BLACK if lo else LIGHT)
    d.hline(px + pw - 46, px + pw - 20, ry + ph / 2.0, 3.5, BLACK if hi else LIGHT)
    d.line(px + pw - 33, ry + ph / 2.0 - 13, px + pw - 33, ry + ph / 2.0 + 13, 3.5, BLACK if hi else LIGHT)
    d.text_box(BOLD, 10.5, px + seg, ry, pw - 2 * seg, ph, CENTRE, BLACK, "%g pt" % sizes[idx])
    if lo: d.hot(HOT_AA_SMALLER, px - 6, ry - 6, seg + 12, ph + 12, 16)
    if hi: d.hot(HOT_AA_LARGER, px + pw - seg - 6, ry - 6, seg + 12, ph + 12, 16)

    # Row 2: Font  Sans | Serif
    ry += 84.0
    d.hline(x + 20, x + cw - 20, ry - 14, 1.5, LIGHT)
    d.text_box(SEMI, 9.5, x + 24, ry, 106, 54, LEFT, DARK, "Font")
    d.segmented_pill(HOT_AA_FONT0, px, ry, pw, 54, ["Sans", "Serif"], int(t["serif"]))

    # Row 3: Spacing  Tight | Normal | Loose
    ry += 84.0
    d.hline(x + 20, x + cw - 20, ry - 14, 1.5, LIGHT)
    d.text_box(SEMI, 9.5, x + 24, ry, 106, 54, LEFT, DARK, "Spacing")
    d.segmented_pill(HOT_AA_SPC0, px, ry, pw, 54, ["Tight", "Normal", "Loose"], int(t["spacing"]))


def draw_mode_card(d: Draw, app: "AcademyApp", shelf_key: str) -> None:
    """The engagement dial as a card over a lesson: Listen / Pause and think / Answer aloud."""
    cur = app.mode_of(shelf_key)
    cw, ch = 640.0, 366.0
    cx, cy = (DW - cw) / 2.0, 210.0
    d.round_rect(cx, cy, cw, ch, 24, WHITE)
    d.round_frame(cx, cy, cw, ch, 24, 3, BLACK)
    d.text_box(BOLD, 13, cx + 28, cy + 20, cw - 56, 36, LEFT, BLACK, "How engaged")
    d.text_box(SANS, 8.5, cx + 28, cy + 56, cw - 56, 24, LEFT, GRAY, "The same lesson each way. Change it whenever you like.")
    y = cy + 94.0
    for i, m in enumerate(MODES):
        active = (m == cur)
        rh = 76.0
        d.round_rect(cx + 22, y, cw - 44, rh, 16, BLACK if active else WHITE)
        d.round_frame(cx + 22, y, cw - 44, rh, 16, 2.5, BLACK)
        d.text_box(BOLD, 11, cx + 40, y + 10, cw - 110, 30, LEFT, WHITE if active else BLACK, MODE_LABEL[m])
        d.text_box(SANS, 8.0, cx + 40, y + 42, cw - 96, 24, LEFT, LIGHT if active else DARK, MODE_DESC[m])
        if active:
            d.text_box(BOLD, 12, cx + cw - 70, y, 36, rh, CENTRE, WHITE, "✓")
        d.hot_shape(HOT_MODE_PICK0 + i, cx + 22, y, cw - 44, rh, cx + 22, y, cw - 44, rh, 16)
        y += rh + 12.0


# ---- Screen 1: Bookshelf Home (Read-Along style) ----

class Home(kit.KitScreen):
    """Bookshelf of courses/books (Read-Along style): 2x2 book covers with spines, lesson counts, progress bars,
    and active study mode. Tap a book to open its lessons."""
    name = "academy"
    app: "AcademyApp"
    PER_PAGE = 4

    def __init__(self, app: "AcademyApp") -> None:
        super().__init__(app)
        self.page = 0

    def _deferred_sync(self) -> None:
        self.app.builder.sync_remote()

    def enter(self) -> None:
        if not self.app.preview:
            self.app.after_frame(self._deferred_sync)

    def shelves(self) -> "list[dict]":
        return self.app.shelves()

    def entries(self, shelves: "list[dict] | None" = None, builds: "list[dict] | None" = None) -> "list[tuple[str, dict]]":
        """Strict 1 book = 1 card in constant alphabetical order. Books with any finished lesson appear as one
        book cover (a size still being made shows inside the book); books with zero finished
        lessons yet appear as a single deduplicated build card."""
        if shelves is None:
            shelves = self.shelves()
        if builds is None:
            builds = self.app.list_builds()
        shelf_keys = {s["norm_key"] for s in shelves}
        # Deduplicate standalone builds per book (preferring active/plan_ready over queued)
        prio = {"plan_ready": 0, "building": 1, "blueprint": 2, "cards": 3, "researching": 4, "uploading": 5, "queued": 6, "paused": 7, "error": 8}
        by_bkey: "dict[str, dict]" = {}
        for b in builds:
            bk = norm_book_key(b.get("short") or b.get("title") or "") or b.get("slug", "")
            if bk in shelf_keys:
                continue
            prev = by_bkey.get(bk)
            if prev is None or prio.get(b.get("status", ""), 9) < prio.get(prev.get("status", ""), 9):
                by_bkey[bk] = b
        out: "list[tuple[str, dict]]" = [("shelf", s) for s in shelves] + [("build", b) for b in by_bkey.values()]
        out.sort(key=lambda item: (
            item[0] == "shelf" and item[1].get("key") == "Topics",
            str(item[1].get("short") or item[1].get("title") or "").strip().lower(),
        ))
        return out

    def npages(self, n: int) -> int:
        return max(1, (n + self.PER_PAGE - 1) // self.PER_PAGE)

    def how(self, art: dict, shelf_key: str) -> str:
        """How ART is being taken, for the resume banner: the engagement dial's setting, or "30 min"."""
        return EDITION_LABEL["quick"] if is_quick(art) else MODE_LABEL.get(self.app.mode_of(shelf_key), "")

    def draw_build_cover(self, d: Draw, b: dict, slot: int, bidx: int, top_y: float, ch: float = 316.0, gap_y: float = 54.0) -> None:
        col, row = slot % 2, slot // 2
        cw = 310.0
        gap_x = W - 2 * cw
        x = MARGIN + col * (cw + gap_x)
        y = top_y + row * (ch + gap_y + 40.0)
        d.round_rect(x, y, cw, ch, 12, WHITE)
        d.round_frame(x, y, cw, ch, 12, 3, BLACK)
        d.round_frame(x + 6, y + 6, cw - 12, ch - 12, 8, 1.5, GRAY)
        tx, tw = x + 24, cw - 48
        st = b.get("status", "cards")
        b_ed = EDITION_LABEL.get(edition_of(b), "Course")
        badge = (
            "Uploading…" if st == "uploading" else
            "Queued" if st == "queued" else
            "Researching…" if st == "researching" else
            "Plan ready" if st == "plan_ready" else
            "Paused" if st == "paused" else
            "Error" if st == "error" else
            "Building…"
        )
        bw = self.app.text_w(SEMI, 8.5, badge) + 22
        d.round_rect(tx, y + 22, bw, 28, 14, BLACK if st == "plan_ready" else DARK)
        d.text_box(SEMI, 8.5, tx, y + 22, bw, 28, CENTRE, WHITE, badge)
        d.text_wrap(BOLD, 13.5, tx, y + 64, tw, 4, 0, LEFT, BLACK, b.get("title", "New course"))
        d.text_wrap(SANS, 8.5, tx, y + ch - 78, tw, 2, 0, LEFT, DARK, b.get("note", ""))
        tot = max(1, int(b.get("total_cards") or 1))
        done_u = len(done_unit_set(b))
        if st in ("uploading", "queued", "researching"):
            frac = 0.08
        elif st == "cards":
            frac = max(0.05, int(b.get("done_cards") or 0) / tot)
        elif st == "blueprint":
            frac = 0.92
        elif st == "building" and b.get("total_units"):
            frac = max(0.08, done_u / max(1, len(b.get("target_units") or []) or int(b["total_units"])))
        else:
            frac = 1.0 if st == "plan_ready" else (int(b.get("done_cards") or 0) / tot)
        py = y + ch + 14
        d.round_rect(x, py, cw, 6, 3, LIGHT)
        if frac > 0: d.round_rect(x, py, max(10.0, cw * min(1.0, frac)), 6, 3, BLACK)
        sub_cap = (
            "Plan ready" if st == "plan_ready" else
            "Queued" if st == "queued" else
            "Paused" if st == "paused" else
            "Error" if st == "error" else
            "Building %s…" % b_ed
        )
        d.text_box(SANS, 8.5, x, py + 11, cw, 24, LEFT, GRAY, sub_cap)
        d.hot_shape(HOT_BUILD0 + bidx, x, y, cw, ch + 40, x, y, cw, ch, 14)

    def shelf_cover(self, shelf: dict) -> str:
        """Return cached cover image path for SHELF if present (user covers/ first, then shipped covers/)."""
        ck = shelf.get("norm_key") or shelf.get("key") or ""
        hit = self.app._cover_cache.get(ck)
        if hit is not None:
            return hit
        keys = [shelf.get("key") or ""]
        tslug = re.sub(r"[^a-z0-9]+", "-", (shelf.get("title") or "").lower()).strip("-")[:28].rstrip("-")
        for cand in (tslug, re.sub(r"^the-", "", tslug)):
            if cand and cand not in keys: keys.append(cand)
        found = ""
        for root in (os.path.join(self.app.data, "covers"), os.path.join(HERE, "covers")):
            if not os.path.isdir(root): continue
            for k in keys:
                if not k: continue
                for ext in (".jpg", ".png", ".gif", ".bmp"):
                    p = os.path.join(root, k + ext)
                    if os.path.isfile(p):
                        found = p
                        break
                if found: break
            if found: break
        self.app._cover_cache[ck] = found
        return found

    def draw_book_cover(self, d: Draw, shelf: dict, slot: int, idx: int, top_y: float, ch: float = 316.0,
                        gap_y: float = 54.0, builds_by_key: "dict[str, list[dict]] | None" = None) -> None:
        col, row = slot % 2, slot // 2
        cw = 310.0
        gap_x = W - 2 * cw
        x = MARGIN + col * (cw + gap_x)
        y = top_y + row * (ch + gap_y + 40.0)

        n_less = len(shelf["arts"])
        base_lbl = shelf_label(shelf)
        cov = self.shelf_cover(shelf)

        # Subtle tactile book-edge accent behind cover (right & bottom)
        d.round_rect(x + 5, y + 5, cw, ch, 14, PALE)
        d.round_frame(x + 5, y + 5, cw, ch, 14, 1.5, LIGHT)

        if cov:
            # Clean full-bleed framed EPUB cover art (no mode badge or bottom bar obscuring artwork)
            d.round_rect(x, y, cw, ch, 14, WHITE)
            d.image(cov, x + 6, y + 6, cw - 12, ch - 12, mode=0)
            d.round_frame(x, y, cw, ch, 14, 2.5, BLACK)
        else:
            # Minimal typographic hardcover: spine rule, quiet author eyebrow, bold title, clean footer
            d.round_rect(x, y, cw, ch, 14, WHITE)
            d.round_frame(x, y, cw, ch, 14, 2.5, BLACK)
            d.line(x + 22, y + 2, x + 22, y + ch - 2, 2, BLACK)
            d.line(x + 28, y + 2, x + 28, y + ch - 2, 1, LIGHT)

            tx, tw = x + 42, cw - 58
            compact = (ch < 300.0)
            if shelf["author"]:
                d.text_box(SEMI, 8.5, tx, y + (22 if compact else 30), tw, 26, LEFT, GRAY, shelf["author"])
            d.text_wrap(BOLD, 13.5 if compact else 15.0, tx, y + (56 if compact else 72), tw, 4 if compact else 5, 0, LEFT, BLACK, shelf["title"])

        # Clean minimal progress bar + single functional caption line underneath (no duplicate count inside cover!)
        done = sum(1 for a in shelf["arts"] if self.app.progress.get(a["id"], 0) >= step_count(a))
        started = sum(1 for a in shelf["arts"] if 0 < self.app.progress.get(a["id"], 0) < step_count(a))
        pct = sum(min(1.0, self.app.progress.get(a["id"], 0) / max(1, step_count(a))) for a in shelf["arts"]) / max(1, n_less)
        py = y + ch + 14
        d.round_rect(x, py, cw, 6, 3, LIGHT)
        if pct > 0:
            d.round_rect(x, py, max(10.0, cw * pct), 6, 3, BLACK)
        if builds_by_key is not None:
            act_builds = builds_by_key.get(shelf.get("norm_key") or "", [])
        else:
            act_builds = [
                b for b in self.app.list_builds()
                if norm_book_key(b.get("short") or b.get("title") or "") == shelf.get("norm_key")
            ]
        if act_builds:
            ab = act_builds[0]
            ab_st = ab.get("status", "")
            ab_ed = EDITION_LABEL.get(edition_of(ab), "Course")
            b_tag = "Plan ready" if ab_st == "plan_ready" else ("Queued" if ab_st == "queued" else ("Building %s…" % ab_ed))
            status = "%s · %s" % (base_lbl, b_tag) if b_tag == "Plan ready" else b_tag
        elif done >= n_less:
            status = "Finished ✓" if n_less == 1 else "%s · Finished ✓" % base_lbl
        elif done > 0 or started > 0:
            status = "%d%% complete" % max(1, round(100 * pct)) if n_less == 1 else "%d of %d done · %d%%" % (done, n_less, max(1, round(100 * pct)))
        else:
            status = base_lbl
        d.text_box(SEMI if (done or started or act_builds) else SANS, 8.5, x, py + 11, cw, 24, LEFT, DARK if (done or started or act_builds) else GRAY, status)

        d.hot_shape(HOT_ITEM0 + idx, x, y, cw, ch + 40, x, y, cw, ch, 14)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Academy")
        # Clean top-bar action left of the system status pill (x < 562): Timeline
        hy = (HEADER_H - 52.0) / 2.0
        tl_w = 126.0
        tl_x = 562.0 - tl_w
        d.round_frame(tl_x, hy, tl_w, 52, 16, 2.2, BLACK)
        d.text_box(SEMI, 9.5, tl_x, hy, tl_w, 52, CENTRE, BLACK, "Timeline")
        d.hot_shape(HOT_TIMELINE, tl_x - 4, hy - 6, tl_w + 8, 64, tl_x, hy, tl_w, 52, 16)

        # Primary 2-button action row right below the top bar: (Build a lesson)  (Ask Plato anything)
        top_y = HEADER_H + 14.0
        act_h = 54.0
        act_gap = 14.0
        act_w = (W - act_gap) / 2.0
        d.round_rect(MARGIN, top_y, act_w, act_h, 18, BLACK)
        d.text_box(BOLD, 10.2, MARGIN, top_y, act_w, act_h, CENTRE, WHITE, "Build a lesson")
        d.hot_shape(HOT_ADD, MARGIN, top_y - 4, act_w, act_h + 8, MARGIN, top_y, act_w, act_h, 18)

        ax2 = MARGIN + act_w + act_gap
        d.round_rect(ax2, top_y, act_w, act_h, 18, WHITE)
        d.round_frame(ax2, top_y, act_w, act_h, 18, 2.5, BLACK)
        d.text_box(BOLD, 10.2, ax2, top_y, act_w, act_h, CENTRE, BLACK, "Ask Plato anything")
        d.hot_shape(HOT_ASK_SOON, ax2, top_y - 4, act_w, act_h + 8, ax2, top_y, act_w, act_h, 18)
        top_y += act_h + 18.0

        due_n = self.app.due_count()
        res = self.app.last_in_progress()
        if res and due_n:
            bh = 74.0
            rw = 182.0
            lw = W - rw - 12.0
            r_art, r_shelf, r_step = res
            r_part = step_part(r_art, r_step) + 1
            # Left: 1-tap Resume banner
            d.round_rect(MARGIN, top_y, lw, bh, 18, WHITE)
            d.round_frame(MARGIN, top_y, lw, bh, 18, 2.5, BLACK)
            d.round_rect(MARGIN + 14, top_y + 15, 44, 44, 22, BLACK)
            d.polygon([MARGIN + 30, top_y + 27, MARGIN + 30, top_y + 47, MARGIN + 46, top_y + 37], WHITE)
            d.text_box(BOLD, 10.5, MARGIN + 70, top_y + 10, lw - 84, 28, LEFT, BLACK, "Resume: %s" % r_art["title"])
            d.text_box(SANS, 8.5, MARGIN + 70, top_y + 40, lw - 84, 24, LEFT, DARK,
                       "Part %d of %d · %s" % (r_part, part_count(r_art), self.how(r_art, r_shelf)))
            d.hot_shape(HOT_HOME_RESUME, MARGIN, top_y, lw, bh, MARGIN, top_y, lw, bh, 18)
            # Right: compact Spaced Review card
            rx = MARGIN + lw + 12.0
            d.round_rect(rx, top_y, rw, bh, 18, BLACK)
            d.text_box(BOLD, 10.0, rx + 14, top_y + 12, rw - 28, 26, CENTRE, WHITE, "Review")
            d.text_box(SANS, 8.5, rx + 14, top_y + 40, rw - 28, 24, CENTRE, LIGHT, "%d due ›" % due_n)
            d.hot_shape(HOT_REVIEW, rx, top_y, rw, bh, rx, top_y, rw, bh, 18)
            top_y += bh + 16.0
        elif res:
            bh = 74.0
            r_art, r_shelf, r_step = res
            r_part = step_part(r_art, r_step) + 1
            d.round_rect(MARGIN, top_y, W, bh, 18, WHITE)
            d.round_frame(MARGIN, top_y, W, bh, 18, 2.5, BLACK)
            d.round_rect(MARGIN + 16, top_y + 15, 44, 44, 22, BLACK)
            d.polygon([MARGIN + 32, top_y + 27, MARGIN + 32, top_y + 47, MARGIN + 48, top_y + 37], WHITE)
            d.text_box(BOLD, 11.0, MARGIN + 74, top_y + 10, W - 150, 28, LEFT, BLACK, "Resume: %s" % r_art["title"])
            d.text_box(SANS, 8.5, MARGIN + 74, top_y + 40, W - 150, 24, LEFT, DARK,
                       "%s · Part %d of %d · %s" % (book_title_of(r_art), r_part, part_count(r_art), self.how(r_art, r_shelf)))
            d.text_box(BOLD, 13, DW - MARGIN - 48, top_y, 32, bh, RIGHT, BLACK, "›")
            d.hot_shape(HOT_HOME_RESUME, MARGIN, top_y, W, bh, MARGIN, top_y, W, bh, 18)
            top_y += bh + 16.0
        elif due_n:
            bh = 58.0
            d.round_rect(MARGIN, top_y, W, bh, 18, BLACK)
            d.text_box(BOLD, 11, MARGIN + 22, top_y, W - 120, bh, LEFT, WHITE,
                       "Spaced review · %d card%s due" % (due_n, "" if due_n == 1 else "s"))
            d.text_box(SEMI, 10, DW - MARGIN - 110, top_y, 90, bh, RIGHT, WHITE, "Start ›")
            d.hot_shape(HOT_REVIEW, MARGIN, top_y, W, bh, MARGIN, top_y, W, bh, 18)
            top_y += bh + 18.0

        has_banner = bool(res or due_n)
        shelves = self.shelves()
        builds = self.app.list_builds()
        items = self.entries(shelves, builds)
        builds_by_key: "dict[str, list[dict]]" = {}
        for b in builds:
            bk = norm_book_key(b.get("short") or b.get("title") or "")
            if bk:
                builds_by_key.setdefault(bk, []).append(b)
        np = self.npages(len(items)) if items else 1
        if has_banner:
            cov_h = 256.0 if np > 1 else 284.0
            cov_gap = 20.0 if np > 1 else 26.0
        else:
            cov_h = 296.0 if np > 1 else 326.0
            cov_gap = 24.0 if np > 1 else 34.0

        if not items:
            d.text_box(BOLD, 14, MARGIN, 420, W, 50, CENTRE, BLACK, "Your bookshelf is empty")
            d.text_wrap(SANS, 10.5, MARGIN + 30, 480, W - 60, 0, 0, CENTRE, GRAY,
                        "Tap Build a lesson to turn a book into lessons, or Ask Plato anything above.")
        else:
            self.page = max(0, min(self.page, np - 1))
            lo = self.page * self.PER_PAGE
            hi = min(len(items), lo + self.PER_PAGE)
            for slot, idx in enumerate(range(lo, hi)):
                kind, obj = items[idx]
                if kind == "build":
                    bidx = builds.index(obj)
                    self.draw_build_cover(d, obj, slot, bidx, top_y, cov_h, cov_gap)
                else:
                    sidx = shelves.index(obj)
                    self.draw_book_cover(d, obj, slot, sidx, top_y, cov_h, cov_gap, builds_by_key)
            if np > 1:
                py = DH - 74
                d.text_box(SANS, 9.5, MARGIN, py + 8, W, 38, CENTRE, DARK, "Shelf %d of %d" % (self.page + 1, np))
                if self.page > 0: d.small_button(HOT_SHELF_PREV, MARGIN, py, 126, 54, "‹ Prev")
                if self.page + 1 < np: d.small_button(HOT_SHELF_NEXT, DW - MARGIN - 126, py, 126, 54, "Next ›")

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_ADD:
            import builder
            self.app.push(builder.BookPickScreen); return
        if hot == HOT_TIMELINE:
            self.app.push(TimelineScreen); return
        if hot == HOT_REVIEW:
            self.app.push(ReviewScreen); return
        if hot == HOT_HOME_RESUME:
            res = self.app.last_in_progress()
            if res:
                r_art, r_shelf, _ = res
                self.app.logm("home: resume %s" % r_art["id"])
                self.app.push(Lesson, r_art, None, "", r_shelf)
            return
        if hot == HOT_SHELF_PREV and self.page > 0:
            self.page -= 1; self.app.redraw(RD_FLASH); return
        if hot == HOT_SHELF_NEXT:
            self.page += 1; self.app.redraw(RD_FLASH); return
        if hot == HOT_ASK_SOON:
            self.app.push(AskIntroScreen); return
        if hot >= HOT_BUILD0:
            import builder
            builds = self.app.list_builds()
            bidx = hot - HOT_BUILD0
            if 0 <= bidx < len(builds):
                self.app.push(builder.BuildScreen, builds[bidx]["slug"]); return
        if hot >= HOT_ITEM0:
            shelves = self.shelves()
            idx = hot - HOT_ITEM0
            if 0 <= idx < len(shelves):
                self.app.open_shelf(shelves[idx])

    def other(self, e: Ev) -> None:
        if e.type == "book_err":
            msg = str((getattr(e, "data", None) or {}).get("msg") or "Could not open book in Read Along")
            self.app.toast(msg)

    def resume(self) -> None:
        self.app.file_inbox()
        if not self.app.preview:
            self.app.after_frame(self._deferred_sync)
        self.app.redraw(RD_FLASH)


# ---- Screen 1B: Ask Plato Intro / Explainer (Hero illustration -> Ask your question) ----

class AskIntroScreen(kit.KitScreen):
    """Quick, calm explainer with e-ink Hero illustration before opening the live Ask Plato conversation."""
    name = "academy_ask_intro"
    app: "AcademyApp"

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Ask Plato anything")
        y = HEADER_H + 18.0
        hero_h = 436.0
        if os.path.isfile(ASK_HERO):
            d.round_rect(MARGIN, y, W, hero_h, 24, WHITE)
            d.image(ASK_HERO, MARGIN + 8, y + 8, W - 16, hero_h - 16, mode=0)
            d.round_frame(MARGIN, y, W, hero_h, 24, 2.5, BLACK)
            y += hero_h + 26.0
        else:
            y += 28.0
        d.text_box(BOLD, 14.5, MARGIN, y, W, 42, LEFT, BLACK, "Turn any question into a lesson")
        y += 50.0
        y = d.text_wrap(
            SANS, 10.2, MARGIN, y, W, 5, 0, LEFT, DARK,
            "Hold to talk with Plato about whatever you're curious about. He'll ask a quick follow-up to align "
            "with your angle, then research authoritative sources and build a spoken lesson just for you.",
        ) + 18.0
        n = len(self.app.later)
        if n:
            d.text_box(SEMI, 9.0, MARGIN, y, W, 28, LEFT, GRAY,
                       "Saved for later: %d question%s ready to explore" % (n, "" if n == 1 else "s"))
        d.button(HOT_ASK_GO, MARGIN, DH - 104, W, 76, "Ask your question", 1)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_ASK_GO:
            import ask
            self.app.push(ask.AskScreen)


# ---- Screen 2: Inside a Book / Course (Study Mode + Lesson List) ----

class SizesSheet(kit.SheetScreen):
    """A book's sizes, over the screen that asked: the ones it has (a tap opens one), one being made (its build), and
    the ones it could have (a tap makes it). ON_PICK(edition) runs, the sheet closed, for a size the book has."""
    name = "academy_sizes"
    app: "AcademyApp"
    ROW_H = 172.0

    def __init__(self, app: "AcademyApp", shelf: dict, cur: str = "", on_pick: "Callable[[str], None] | None" = None) -> None:
        super().__init__(app)
        self.shelf, self.cur, self.on_pick = shelf, cur, on_pick

    def sheet_title(self) -> str:
        return self.shelf["title"]

    def body(self, d: Draw, x: float, y: float, w: float, foot: float) -> None:
        by = self.shelf.get("by_style") or {}
        d.text_box(BOLD, 14, x, y, w, 44, CENTRE, BLACK, "Which size?")
        y += 64
        for i, ed in enumerate(SIZES):
            arts = by.get(ed) or []
            act = None if arts else self.app.builder.find_active_build(self.shelf["title"], ed)
            title, what = EDITION_WHAT[ed]
            shown = bool(arts) and ed == self.cur
            rh = self.ROW_H
            d.round_rect(x, y, w, rh, 22, BLACK if shown else WHITE)
            d.round_frame(x, y, w, rh, 22, 2.5 if arts else 1.8, BLACK if arts else GRAY)
            fg, sub = (WHITE, LIGHT) if shown else (BLACK, DARK)
            if arts:
                n = sum(1 for a in arts if not is_overview(a) and a.get("kind") != "review") or len(arts)
                mins = sum(minutes(a) for a in arts if a.get("kind") != "review")
                what = "About %s" % minutes_label(mins) if ed == "quick" else "%d lesson%s · about %s" % (n, "" if n == 1 else "s", minutes_label(mins))
                cta = "Open now" if shown else "Open ›"
            elif act:
                what, cta = (act.get("note") or "Being made."), "View ›"
            else:
                cta = "Make ›"
            cw = self.app.text_w(BOLD, 9.5, cta) + 34.0
            d.text_box(BOLD, 12.5, x + 24, y + 18, w - cw - 60, 36, LEFT, fg, title)
            d.text_wrap(SANS, 9.0, x + 24, y + 64, w - 48, 3, 0, LEFT, sub, what)
            if arts or act:
                d.round_rect(x + w - 20 - cw, y + 16, cw, 42, 21, WHITE if shown else BLACK)
                d.text_box(BOLD, 9.5, x + w - 20 - cw, y + 16, cw, 42, CENTRE, BLACK if shown else WHITE, cta)
            else:
                d.round_frame(x + w - 20 - cw, y + 16, cw, 42, 21, 2, BLACK)
                d.text_box(BOLD, 9.5, x + w - 20 - cw, y + 16, cw, 42, CENTRE, BLACK, cta)
            d.hot_shape(HOT_SIZE0 + i, x, y, w, rh, x, y, w, rh, 22)
            y += rh + 14

    def tap(self, hot: int, e: Ev) -> None:
        if not HOT_SIZE0 <= hot < HOT_SIZE0 + len(SIZES): return
        import builder
        ed = SIZES[hot - HOT_SIZE0]
        shelf, pick = self.shelf, self.on_pick
        if (shelf.get("by_style") or {}).get(ed):
            self.app.pop()
            self.app.logm("sizes: open %s" % ed)
            if pick: pick(ed)
            return
        act = self.app.builder.find_active_build(shelf["title"], ed)
        self.app.pop()
        if act:
            self.app.push(builder.BuildScreen, act["slug"]); return
        self.app.logm("sizes: make %s" % ed)
        slug, err = self.app.builder.start_edition(shelf, ed, on_open=lambda sl: self.app.push(builder.BuildScreen, sl))
        if err: self.app.toast(err)


class SeriesScreen(kit.KitScreen):
    """Inside one book, at one of the sizes it was made at: the size and a way to the others (SizesSheet), the
    engagement dial (Listen · Pause and think · Answer aloud; the thirty minutes is only listened to), then the
    units in order."""
    name = "academy_series"
    app: "AcademyApp"
    PER_PAGE = 4

    def __init__(self, app: "AcademyApp", shelf: dict, edition: str = "") -> None:
        super().__init__(app)
        self.shelf = shelf
        styles = shelf.get("styles") or ["course"]
        self.edition = edition if edition in styles else styles[0]
        self.page = 0

    def live_shelf(self) -> dict:
        nkey = self.shelf.get("norm_key")
        key = self.shelf.get("key")
        for s in self.app.shelves():
            if (nkey and s.get("norm_key") == nkey) or s.get("key") == key:
                self.shelf = s
                return s
        return self.shelf

    def active_arts(self, shelf: "dict | None" = None) -> "list[dict]":
        s = shelf or self.live_shelf()
        return list((s.get("by_style") or {}).get(self.edition) or [])

    def active_build(self, shelf: dict) -> "dict | None":
        """The build still at work on this book: the size shown first, else another of its sizes."""
        for ed in [self.edition] + [e for e in SIZES if e != self.edition and self.edition in SIZES]:
            b = self.app.builder.find_active_build(shelf["title"], ed)
            if b: return b
        return None

    def show_size(self, ed: str) -> None:
        if ed != self.edition:
            self.edition, self.page = ed, 0
            self.app.logm("series: size %s" % ed)
        self.app.redraw(RD_FLASH)

    def enter(self) -> None:
        self.app.prefetch_book(self.live_shelf())

    def draw(self, d: Draw) -> None:
        shelf = self.live_shelf()
        d.clear(WHITE)
        d.header(shelf["title"])
        y = HEADER_H + 12

        have = shelf.get("styles") or []
        if self.edition not in have and have: self.edition = have[0]
        arts = self.active_arts(shelf)
        is_lesson = self.edition in SIZES
        quick = self.edition == "quick"

        if is_lesson:
            # The size shown, and the way to the book's other sizes
            sh = 50.0
            mins = sum(minutes(a) for a in arts if a.get("kind") != "review")
            n = sum(1 for a in arts if not is_overview(a) and a.get("kind") != "review")
            what = ("The book in 30 minutes" if quick else
                    "%s of the book · %d lesson%s · %s" % (EDITION_LABEL[self.edition], n, "" if n == 1 else "s", minutes_label(mins)))
            pl = "Sizes ›"
            pw = self.app.text_w(BOLD, 9.2, pl) + 36.0
            d.text_box(SEMI, 9.8, MARGIN + 4, y, W - pw - 20, sh, LEFT, BLACK, what)
            d.round_frame(DW - MARGIN - pw, y + 4, pw, sh - 8, 21, 2.2, BLACK)
            d.text_box(BOLD, 9.2, DW - MARGIN - pw, y + 4, pw, sh - 8, CENTRE, BLACK, pl)
            d.hot_shape(HOT_SIZES, DW - MARGIN - pw - 8, y - 4, pw + 16, sh + 8, DW - MARGIN - pw, y + 4, pw, sh - 8, 21)
            y += sh + 8

        if quick:
            d.text_box(SANS, 8.4, MARGIN + 4, y, W - 8, 24, LEFT, DARK, "One sitting, only listened to. A spoken check at the end if you like.")
            y += 32
        else:
            # How engaged: Listen | Pause and think | Answer aloud
            cur_mode = self.app.mode_of(shelf["key"])
            sw = W / 3.0
            sh = 44.0
            d.round_frame(MARGIN, y, W, sh, 22, 2.2, BLACK)
            for i, m in enumerate(MODES):
                sx = MARGIN + i * sw
                active = (m == cur_mode)
                if active:
                    d.round_rect(sx + 3, y + 3, sw - 6, sh - 6, 19, BLACK)
                elif i > 0:
                    d.line(sx, y + 9, sx, y + sh - 9, 1.5, LIGHT)
                d.text_box(SEMI if active else SANS, 9.5, sx, y, sw, sh, CENTRE, WHITE if active else BLACK, MODE_LABEL[m])
                d.hot_shape(HOT_MODE0 + i, sx, y - 5, sw, sh + 10, sx + 3, y + 3, sw - 6, sh - 6, 19)
            y += sh + 6
            d.text_box(SANS, 8.2, MARGIN, y, W, 22, CENTRE, DARK, MODE_DESC[cur_mode])
            y += 28
        d.hline(MARGIN, DW - MARGIN, y, 1.5, LIGHT)
        y += 12

        # If this edition is still building or has a plan ready, show one clean status strip right inside the book
        act_ed_b = self.active_build(shelf)
        if act_ed_b:
            sbh = 50.0
            d.round_rect(MARGIN, y, W, sbh, 14, PALE)
            d.round_frame(MARGIN, y, W, sbh, 14, 1.8, BLACK)
            bn = act_ed_b.get("note") or ("Plan ready" if act_ed_b.get("status") == "plan_ready" else "Building…")
            if edition_of(act_ed_b) != self.edition: bn = "%s: %s" % (EDITION_LABEL[edition_of(act_ed_b)], bn)
            d.text_box(SEMI, 8.8, MARGIN + 18, y, W - 136, sbh, LEFT, BLACK, bn)
            d.text_box(BOLD, 8.8, DW - MARGIN - 114, y, 96, sbh, RIGHT, BLACK, "View ›")
            d.hot_shape(HOT_BUILD_ED, MARGIN, y, W, sbh, MARGIN, y, W, sbh, 14)
            y += sbh + 10

        res = self.app.book_resume(shelf, style=self.edition)
        if res:
            r_art, r_step = res
            r_part = step_part(r_art, r_step) + 1
            bh = 68.0
            d.round_rect(MARGIN, y, W, bh, 18, BLACK)
            d.polygon([MARGIN + 24, y + 23, MARGIN + 24, y + 45, MARGIN + 42, y + 34], WHITE)
            if is_overview(r_art):
                r_lbl = "Resume Book Overview · Part %d of %d" % (r_part, part_count(r_art))
            elif r_art.get("kind") == "review":
                r_lbl = "Resume the review · Part %d of %d" % (r_part, part_count(r_art))
            elif quick:
                r_lbl = "Resume · Part %d of %d" % (r_part, part_count(r_art))
            else:
                r_lbl = "Resume Lesson %02d · Part %d of %d" % (r_art.get("order") or 1, r_part, part_count(r_art))
            d.text_box(BOLD, 10.2, MARGIN + 56, y + 9, W - 120, 26, LEFT, WHITE, r_lbl)
            d.text_box(SANS, 8.3, MARGIN + 56, y + 39, W - 120, 22, LEFT, LIGHT, r_art["title"])
            d.text_box(BOLD, 13, DW - MARGIN - 46, y, 30, bh, RIGHT, WHITE, "›")
            d.hot_shape(HOT_SER_RESUME, MARGIN, y, W, bh, MARGIN, y, W, bh, 18)
            y += bh + 12
        card_h = 160.0
        gap = 12.0
        per_page = max(3, int((DH - 88 - y) // (card_h + gap)))
        np = max(1, (len(arts) + per_page - 1) // per_page)
        self.page = max(0, min(self.page, np - 1))
        lo = self.page * per_page
        hi = min(len(arts), lo + per_page)

        rec_art = None if quick else self.app.model.recommended_next(arts)
        for idx in range(lo, hi):
            art = arts[idx]
            ov = is_overview(art)
            summ = self.app.model.unit_summary(art)
            miss_pre = [] if ov else self.app.model.missing_prereqs(art, arts)
            is_rec = bool(rec_art and rec_art["id"] == art["id"])
            d.round_rect(MARGIN, y, W, card_h, 22, WHITE)
            d.round_frame(MARGIN, y, W, card_h, 22, 2.5, BLACK)
            ord_val = art.get("order")
            num = "00" if ov else ("%02d" % (ord_val if isinstance(ord_val, int) and ord_val > 0 else (idx + 1)))
            d.round_rect(MARGIN + 18, y + 14, 48, 36, 10, BLACK)
            d.text_box(BOLD, 10.5, MARGIN + 18, y + 14, 48, 36, CENTRE, WHITE, num)
            st_lbl = STATUS_LABEL.get(self.app.status_of(art["id"]), "")
            badge_lbl = st_lbl or ("Overview" if (ov and not is_rec) else ("Review" if art.get("kind") == "review" else ("Recommended" if is_rec else "")))
            badge_solid = (self.app.status_of(art["id"]) == "mastered") or (not st_lbl and is_rec)
            st_w = (self.app.text_w(SEMI, 7.5, badge_lbl) + 22.0) if badge_lbl else 0.0
            d.text_box(BOLD, 13.0, MARGIN + 80, y + 12, W - 104 - st_w, 38, LEFT, BLACK, art["title"])
            if badge_lbl:
                bx = DW - MARGIN - 18 - st_w
                d.round_rect(bx, y + 18, st_w, 28, 14, BLACK if badge_solid else WHITE)
                d.round_frame(bx, y + 18, st_w, 28, 14, 1.5, BLACK if badge_solid else GRAY)
                d.text_box(SEMI, 7.5, bx, y + 18, st_w, 28, CENTRE, WHITE if badge_solid else DARK, badge_lbl)
            sub_txt = (art.get("why_it_matters") or art["question"]) if ov else art["question"]
            d.text_wrap(SANS, 9.2, MARGIN + 22, y + 56, W - 44, 2, 0, LEFT, DARK, sub_txt)
            at = self.app.progress.get(art["id"], 0)
            nst = step_count(art)
            npt = part_count(art)
            where = (
                (st_lbl or "Finished") if at >= nst else
                "Part %d of %d" % (step_part(art, at) + 1, npt) if at > 0 else
                "About %d min" % minutes(art)
            )
            n_obj = summ["total"]
            if ov:
                foot = "Book overview · %d parts · %s" % (npt, where)
            elif is_lesson and art.get("kind") == "review":
                foot = "Every lesson's bottom lines · %s" % where
            elif is_lesson and not (summ["fragile"] or summ["mastered"] or summ["developing"]):
                foot = "%d bottom lines · %s" % (n_obj, where) if n_obj else where
            elif miss_pre and not st_lbl:
                p_ord = miss_pre[0].get("order") or 1
                foot = "Builds on Lesson %02d · %s" % (p_ord, where)
            elif summ["fragile"] > 0:
                foot = "%d fragile · %d/%d mastered · %s" % (summ["fragile"], summ["mastered"], n_obj, where)
            elif summ["mastered"] > 0 or summ["developing"] > 0:
                tail = "" if (where == st_lbl and summ["mastered"] >= n_obj > 0) else (" · " + where)
                foot = "%d/%d mastered · %d parts%s" % (summ["mastered"], n_obj, npt, tail)
            else:
                foot = "%d parts · %s" % (npt, where)
                if n_obj: foot = "%d obj · %s" % (n_obj, foot)
            d.text_box(SANS, 8.5, MARGIN + 22, y + card_h - 32, W - 44, 24, LEFT, GRAY, foot)
            d.hot_shape(HOT_ITEM0 + idx, MARGIN, y, W, card_h, MARGIN, y, W, card_h, 22)
            y += card_h + gap

        foot_y = DH - 78
        if np > 1:
            nav_r = DW - MARGIN - kit.TRASH_W - 14
            d.text_box(SANS, 9.5, MARGIN + 132, foot_y + 12, nav_r - 130 - (MARGIN + 132), 36, CENTRE, DARK,
                       "Page %d of %d" % (self.page + 1, np))
            if self.page > 0: d.small_button(HOT_SHELF_PREV, MARGIN, foot_y + 4, 126, 56, "‹ Prev")
            if self.page + 1 < np: d.small_button(HOT_SHELF_NEXT, nav_r - 126, foot_y + 4, 126, 56, "Next ›")
        kit.trash_button(d, HOT_DEL_EDITION, DW - MARGIN - kit.TRASH_W, foot_y)

    def _delete_edition_now(self) -> None:
        shelf = self.live_shelf()
        title = shelf["title"]
        del_ed = self.edition
        self.app.delete_edition(shelf, del_ed)
        rem_shelf = None
        for s in self.app.shelves():
            if s.get("norm_key") == shelf.get("norm_key"):
                rem_shelf = s; break
        if not rem_shelf or not rem_shelf.get("arts"):
            self.app.pop()
            self.app.toast("Deleted %s" % title)
        else:
            self.shelf = rem_shelf
            self.edition = (rem_shelf.get("styles") or ["course"])[0]
            self.page = 0
            self.app.toast("Deleted the %s" % EDITION_LABEL[del_ed])
            self.app.redraw(RD_FLASH)

    def tap(self, hot: int, e: Ev) -> None:
        shelf = self.live_shelf()
        if hot == HOT_DEL_EDITION:
            arts = self.active_arts(shelf)
            if not arts: return
            only_ed = len(shelf.get("styles") or []) <= 1
            n = len(arts)
            if only_ed:
                q = "Delete this book?"
                note = 'Remove "%s" (%d lesson%s) from Academy.' % (shelf["title"], n, "" if n == 1 else "s")
            else:
                q = "Delete the %s?" % EDITION_LABEL[self.edition]
                note = "Remove this size of %s. The book's other sizes stay." % shelf["title"]
            kit.Confirm.ask(self.app, e, q, note, self._delete_edition_now)
            return
        if hot == HOT_SIZES:
            SizesSheet.over(self.app, shelf, self.edition, self.show_size)
            return
        if hot == HOT_BUILD_ED:
            import builder
            act_b = self.active_build(shelf)
            if act_b: self.app.push(builder.BuildScreen, act_b["slug"])
            return
        if hot == HOT_SER_RESUME:
            arts = self.active_arts(shelf)
            res = self.app.book_resume(shelf, style=self.edition)
            if res:
                r_art, _ = res
                self.app.logm("series: resume %s" % r_art["id"])
                self.app.push(Lesson, r_art, None, "", shelf["key"])
            elif arts:
                self.app.logm("series: listen %s" % arts[0]["id"])
                self.app.push(Lesson, arts[0], 0, "", shelf["key"])
            return
        if HOT_MODE0 <= hot < HOT_MODE0 + len(MODES):
            self.app.set_mode(shelf["key"], MODES[hot - HOT_MODE0])
            self.app.logm("series: mode %s" % MODES[hot - HOT_MODE0])
            self.app.redraw(RD_FAST); return
        if hot == HOT_SHELF_PREV and self.page > 0:
            self.page -= 1; self.app.redraw(RD_FLASH); return
        if hot == HOT_SHELF_NEXT:
            self.page += 1; self.app.redraw(RD_FLASH); return
        if hot >= HOT_ITEM0:
            idx = hot - HOT_ITEM0
            arts = self.active_arts(shelf)
            if 0 <= idx < len(arts):
                self.app.push(LessonOverview, arts[idx], shelf["key"])

    def other(self, e: Ev) -> None:
        if e.type == "book_err":
            msg = str((getattr(e, "data", None) or {}).get("msg") or "Could not open book in Read Along")
            self.app.toast(msg)

    def resume(self) -> None:
        self.app.file_inbox()
        if not self.app.preview:
            self.app.after(0.05, lambda: self.app.visible and not getattr(self.app, "_closing", False) and self.app.builder.sync_remote())
        self.app.redraw(RD_FLASH)


# ---- Screen 3: Lesson Contents / Overview (tap any part or Begin/Resume) ----

class LessonOverview(kit.KitScreen):
    """Contents of one lesson: question, why it matters, objectives, every part (tap to jump straight in),
    Begin/Resume, and Oral exam."""
    name = "academy_overview"
    app: "AcademyApp"

    def __init__(self, app: "AcademyApp", art: dict, shelf_key: str = "") -> None:
        super().__init__(app)
        self.art = app.full_art(art)
        self.shelf_key = shelf_key or shelf_of(self.art)
        self.tab = 0                 # 0 = Contents, 1 = objectives / takeaways / bottom lines / the plan, 2 = the timeline
        self.part_page = 0
        self.mode_card = False

    def enter(self) -> None:
        at = self.app.progress.get(self.art["id"], 0)
        self.app.prefetch_lesson(self.art, start=at, front=True)

    def part_tags(self, part: dict) -> str:
        tags = []
        if any("worked_example" in s for s in part["flow"]): tags.append("Worked")
        if any("scene" in s or "scene_frame" in s for s in part["flow"]): tags.append("Diagram")
        if any("quote" in s for s in part["flow"]): tags.append("Quote")
        kinds = [s.get("kind") for s in part["flow"] if s.get("think")]
        if "predict" in kinds: tags.append("Guess")
        elif "faded" in kinds: tags.append("Complete")
        elif "check" in kinds: tags.append("Check")
        elif "apply" in kinds: tags.append("Apply")
        elif any("think" in s for s in part["flow"]): tags.append("Pause")
        return " · ".join(tags)

    def list_items(self, tab: int) -> "list[tuple[str, str, str]]":
        """A lesson's tab as a list of (a black tag or "", a bold heading or "", text): its bottom lines (who says
        each) and cast; a Book Overview's plan, and the book's timeline."""
        a = self.art
        out: "list[tuple[str, str, str]]" = []
        if style_of(a) != "lesson": return out
        if tab == 2:
            return [("", str(t.get("when") or ""), str(t.get("what") or "")) for t in (a.get("timeline") or []) if isinstance(t, dict)]
        plan = a.get("plan") if isinstance(a.get("plan"), dict) else None
        if plan:
            tot = max(1, int(plan.get("words") or 1))
            for c in plan.get("chapters") or []:
                share = "%d%% of the course" % max(1, round(100.0 * int(c.get("words") or 0) / tot)) if c.get("words") else "passed over"
                txt = str(c.get("why") or "")
                if c.get("skip"): txt += " Passed over: %s" % c["skip"]
                out.append(("", "%s · %s" % (c.get("title", ""), share), txt))
            return out
        for k, b in enumerate(a.get("bottom_lines") or [], 1):
            out.append(("%d · %s" % (k, "THE AUTHOR ARGUES" if b.get("stance") == "argues" else "THE BOOK REPORTS"), "", str(b.get("text") or "")))
        out += [("", str(c["name"]), str(c["role"])) for c in (a.get("cast") or []) if isinstance(c, dict) and c.get("name")]
        return out

    def plan_build(self) -> str:
        """The build this lesson course was made by, if the slate still knows it ("" if not): where its plan is changed."""
        bs = self.app.builder.find_builds_for_book(book_title_of(self.art), edition_of(self.art))
        return str(bs[0].get("slug") or "") if bs else ""

    def draw(self, d: Draw) -> None:
        is_lesson = (style_of(self.art) == "lesson")
        quick = is_quick(self.art)
        is_ov = is_overview(self.art)
        is_review = self.art.get("kind") == "review"
        d.clear(WHITE)
        d.header(self.art["title"])
        y = HEADER_H + 18
        y = d.text_wrap(BOLD, 12, MARGIN, y, W, 3, 0, LEFT, BLACK, self.art["question"]) + 10
        if self.art.get("why_it_matters") and self.art["why_it_matters"].strip() != self.art["question"].strip():
            y = d.text_wrap(SANS, 9.5, MARGIN, y, W, 4 if is_ov else 3, 0, LEFT, DARK, self.art["why_it_matters"]) + 10
        mode = MODE_LABEL.get(self.app.mode_of(self.shelf_key), "Understand")
        objs = [o for o in (self.art.get("objectives") or []) if isinstance(o, dict) and o.get("statement")]
        meta = "%d min · %d parts" % (minutes(self.art), len(self.art["parts"]))
        if objs and is_lesson and not is_ov: meta = "%d bottom lines · %s" % (len(objs), meta)
        elif objs and not is_ov: meta = "%d obj · %s" % (len(objs), meta)
        st_lbl = STATUS_LABEL.get(self.app.status_of(self.art["id"]), "")
        if st_lbl: meta += " · " + st_lbl
        exam_res = self.app.exam_of(self.art["id"])
        if exam_res.get("verdict") and not st_lbl:
            meta += " · Exam: %s" % exam_res["verdict"]
        if quick or is_ov or is_review:
            mp_txt = "Listen" if quick else ("Review" if is_review else "Overview")
            mp_w = self.app.text_w(SEMI, 8.5, mp_txt) + 22.0
            mp_x = DW - MARGIN - mp_w
            d.text_box(SANS, 8.5, MARGIN, y + 3, W - mp_w - 12, 24, LEFT, GRAY, meta)
            d.round_frame(mp_x, y - 2, mp_w, 32, 16, 1.5, GRAY)
            d.text_box(SEMI, 8.5, mp_x, y - 2, mp_w, 32, CENTRE, DARK, mp_txt)
        else:
            mp_txt = "%s ▾" % mode
            mp_w = self.app.text_w(SEMI, 8.5, mp_txt) + 24.0
            mp_x = DW - MARGIN - mp_w
            d.text_box(SANS, 8.5, MARGIN, y + 3, W - mp_w - 12, 24, LEFT, GRAY, meta)
            d.round_frame(mp_x, y - 2, mp_w, 32, 16, 1.8, BLACK)
            d.text_box(SEMI, 8.5, mp_x, y - 2, mp_w, 32, CENTRE, BLACK, mp_txt)
            d.hot_shape(HOT_LESSON_MODE, mp_x - 6, y - 8, mp_w + 12, 44, mp_x, y - 2, mp_w, 32, 16)
        y += 38
        if exam_res.get("verdict") and not is_ov:
            ev = exam_res["verdict"]
            solo = exam_res.get("solo") or ""
            ex_txt = "Oral exam: %s%s" % (ev, (" · %s" % solo.replace("_", " ")) if solo else "")
            d.text_box(SEMI, 8.5, MARGIN, y, W, 24, LEFT, DARK if ev == "Passed" else GRAY, ex_txt)
            y += 26
        ra = reading_assignment_of(self.art)
        if ra and not is_ov:
            ra_h = 50.0
            can_open = self.app.has_readable_book(ra["book_file"], book_title_of(self.art))
            lbl = "Reading: %s" % ra["covers"]
            if ra.get("read_min"):
                lbl += " · ~%d min" % ra["read_min"]
            d.round_rect(MARGIN, y, W, ra_h, 14, PALE if can_open else WHITE)
            d.round_frame(MARGIN, y, W, ra_h, 14, 1.8 if can_open else 1.2, BLACK if can_open else LIGHT)
            if can_open:
                cta_w = 108.0
                d.text_box(SEMI, 8.6, MARGIN + 16, y, W - cta_w - 22, ra_h, LEFT, BLACK, lbl)
                d.text_box(BOLD, 8.6, DW - MARGIN - cta_w, y, cta_w - 14, ra_h, RIGHT, BLACK, "Read ›")
                d.hot_shape(HOT_READ_ASSIGN, MARGIN, y, W, ra_h, MARGIN, y, W, ra_h, 14)
            else:
                d.text_box(SANS, 8.5, MARGIN + 16, y, W - 32, ra_h, LEFT, DARK, lbl)
            y += ra_h + 10
        parts = self.art["parts"]
        listed = is_lesson               # (tab 1 is list_items', not a Course's objectives)
        n1 = len(self.list_items(1)) if listed else len(objs)
        n2 = len(self.list_items(2)) if is_lesson else 0
        has_tab1 = n1 > 0
        tab1_lbl = (
            "The plan (%d)" % n1 if (is_lesson and is_ov) else
            "Bottom lines (%d)" % len(self.art.get("bottom_lines") or []) if is_lesson else
            "Course goals (%d)" % len(objs) if is_ov else
            "Objectives (%d)" % len(objs)
        )
        import learner
        can_place = (not quick and not is_ov and not is_review and self.app.status_of(self.art["id"]) not in ("completed", "mastered")
                     and bool(learner.placement_questions(self.art, limit=2)))
        if has_tab1:
            # The tabs: Contents | what the unit holds | (a lesson course's overview: the book's timeline), and 'Test out ›'
            tab_h = 44.0
            labels = ["Contents (%d)" % len(parts), tab1_lbl] + (["Timeline (%d)" % n2] if n2 else [])
            self.tab = min(self.tab, len(labels) - 1)
            tx = MARGIN
            for k, lbl in enumerate(labels):
                tw_k = self.app.text_w(BOLD, 10, lbl) + 24.0
                on = (self.tab == k)
                d.text_box(BOLD if on else SANS, 10, tx, y, tw_k, tab_h, LEFT, BLACK if on else GRAY, lbl)
                if on: d.hline(tx, tx + tw_k - 14, y + tab_h - 1.5, 3.5, BLACK)
                d.hot_shape((HOT_OV_TAB0, HOT_OV_TAB1, HOT_OV_TAB2)[k], tx - 6, y - 4, tw_k + 12, tab_h + 8, tx, y, tw_k - 8, tab_h, 8)
                tx += tw_k + 18
            if can_place:
                pl_txt = "Test out ›"
                pl_w = self.app.text_w(SEMI, 8.2, pl_txt) + 22.0
                pl_x = DW - MARGIN - pl_w
                d.round_frame(pl_x, y + 6, pl_w, 30, 15, 1.5, BLACK)
                d.text_box(SEMI, 8.2, pl_x, y + 6, pl_w, 30, CENTRE, BLACK, pl_txt)
                d.hot_shape(HOT_TEST_OUT, pl_x - 6, y, pl_w + 12, tab_h, pl_x, y + 6, pl_w, 30, 15)
            elif is_lesson and is_ov and self.tab == 1 and self.plan_build():
                pl_txt = "Change ›"
                pl_w = self.app.text_w(SEMI, 8.2, pl_txt) + 22.0
                pl_x = DW - MARGIN - pl_w
                d.round_frame(pl_x, y + 6, pl_w, 30, 15, 1.5, BLACK)
                d.text_box(SEMI, 8.2, pl_x, y + 6, pl_w, 30, CENTRE, BLACK, pl_txt)
                d.hot_shape(HOT_PLAN, pl_x - 6, y, pl_w + 12, tab_h, pl_x, y + 6, pl_w, 30, 15)
            d.hline(MARGIN, DW - MARGIN, y + tab_h, 1.5, LIGHT)
            y += tab_h + 12
        else:
            d.hline(MARGIN, DW - MARGIN, y, 1.5, LIGHT)
            y += 14
            d.text_box(SEMI, 9.5, MARGIN, y, W - (130 if can_place else 0), 28, LEFT, GRAY, "Contents (tap any part to jump in)")
            if can_place:
                pl_txt = "Test out ›"
                pl_w = self.app.text_w(SEMI, 8.2, pl_txt) + 22.0
                pl_x = DW - MARGIN - pl_w
                d.round_frame(pl_x, y - 2, pl_w, 30, 15, 1.5, BLACK)
                d.text_box(SEMI, 8.2, pl_x, y - 2, pl_w, 30, CENTRE, BLACK, pl_txt)
                d.hot_shape(HOT_TEST_OUT, pl_x - 6, y - 6, pl_w + 12, 38, pl_x, y - 2, pl_w, 30, 15)
            y += 34

        at = self.app.progress.get(self.art["id"], 0)
        cur_part = self.art["steps"][at]["part"] if 0 < at < len(self.art["steps"]) else (len(self.art["parts"]) if at >= len(self.art["steps"]) else -1)

        if self.tab >= 1 and has_tab1 and listed:
            # A list: takeaways and terms, bottom lines and cast, the plan, the timeline
            bot_lim = DH - 148.0
            items_cn = self.list_items(self.tab)
            st_pt = 9.0
            lh = self.app.line_h(SANS, st_pt)
            pages_cn: "list[list[tuple[str, str, str, int, float]]]" = [[]]
            cur_h = 0.0
            avail = max(200.0, bot_lim - y)
            for tag, head, txt in items_cn:
                nl = min(5, self.app.text_lines(SANS, st_pt, W - 16, txt))
                ch = (28.0 + nl * lh + 12.0)
                if pages_cn[-1] and cur_h + ch > avail:
                    pages_cn.append([])
                    cur_h = 0.0
                pages_cn[-1].append((tag, head, txt, nl, ch))
                cur_h += ch + 6.0
            np = len(pages_cn)
            self.part_page = max(0, min(self.part_page, np - 1))
            for k, (tag, head, txt, nl, ch) in enumerate(pages_cn[self.part_page]):
                if not tag:
                    d.text_box(BOLD, 9.5, MARGIN + 4, y + 2, W - 8, 24, LEFT, BLACK, head)
                else:
                    bw = self.app.text_w(BOLD, 7.5, tag) + 18.0
                    d.round_rect(MARGIN, y + 2, bw, 22, 11, BLACK)
                    d.text_box(BOLD, 7.5, MARGIN, y + 2, bw, 22, CENTRE, WHITE, tag)
                d.text_wrap(SANS, st_pt, MARGIN + 4, y + 28, W - 8, nl, 0, LEFT, DARK, txt)
                if k + 1 < len(pages_cn[self.part_page]):
                    d.hline(MARGIN, DW - MARGIN, y + ch - 2, 1.0, LIGHT)
                y += ch + 6.0
            if np > 1:
                py = DH - 142
                d.text_box(SANS, 8.5, MARGIN, py + 8, W, 28, CENTRE, GRAY, "Page %d of %d" % (self.part_page + 1, np))
                if self.part_page > 0: d.small_button(HOT_SHELF_PREV, MARGIN, py, 110, 44, "‹ More")
                if self.part_page + 1 < np: d.small_button(HOT_SHELF_NEXT, DW - MARGIN - 110, py, 110, 44, "More ›")
        elif self.tab == 1 and objs:
            # Render ALL Learning Objectives with live mastery band pills + active misconceptions, paginated if >1 page
            bot_lim = DH - 148.0
            cards: "list[tuple[str, str, str, str, str]]" = []
            for idx, ob in enumerate(objs):
                rec = self.app.model.objective_of(self.art, ob["id"])
                band = str(rec.get("band") or "unseen")
                misc = (rec.get("active_misconceptions") or [""])[0]
                cards.append((str(ob.get("bloom") or "understand").upper(), "Objective %d" % (idx + 1),
                              str(ob["statement"]).strip(), band, misc))
            eu = (self.art.get("enduring_understanding") or "").strip()
            if eu:
                cards.append(("BIG IDEA", "", eu, "", ""))

            st_pt = 9.0
            lh = self.app.line_h(SANS, st_pt)
            pages: "list[list[tuple[str, str, str, str, str, int, float]]]" = [[]]
            cur_h = 0.0
            avail = max(200.0, bot_lim - y)
            for tag, sub, txt, band, misc in cards:
                nl = min(6, self.app.text_lines(SANS, st_pt, W - 24, txt))
                m_txt = ("Watch out: " + misc) if misc else ""
                mnl = min(2, self.app.text_lines(SEMI, 8.0, W - 8, m_txt)) if m_txt else 0
                mh = (mnl * self.app.line_h(SEMI, 8.0) + 4.0) if mnl else 0.0
                ch = (32.0 + nl * lh + 16.0) if tag == "BIG IDEA" else (28.0 + nl * lh + 14.0 + mh)
                if pages[-1] and cur_h + ch > avail:
                    pages.append([])
                    cur_h = 0.0
                pages[-1].append((tag, sub, txt, band, m_txt, nl, ch))
                cur_h += ch + 8.0

            np = len(pages)
            self.part_page = max(0, min(self.part_page, np - 1))
            for k, (tag, sub, txt, band, misc, nl, ch) in enumerate(pages[self.part_page]):
                if tag == "BIG IDEA":
                    d.round_rect(MARGIN, y, W, ch, 14, PALE)
                    d.round_frame(MARGIN, y, W, ch, 14, 1.5, LIGHT)
                    d.text_box(BOLD, 8.0, MARGIN + 16, y + 8, W - 32, 22, LEFT, DARK, "BIG IDEA")
                    d.text_wrap(SANS, st_pt, MARGIN + 16, y + 32, W - 32, nl, 0, LEFT, BLACK, txt)
                else:
                    bw = self.app.text_w(BOLD, 7.5, tag) + 20.0
                    d.round_rect(MARGIN, y + 2, bw, 24, 12, BLACK)
                    d.text_box(BOLD, 7.5, MARGIN, y + 2, bw, 24, CENTRE, WHITE, tag)
                    d.text_box(SEMI, 8.0, MARGIN + bw + 10, y + 2, 160, 24, LEFT, GRAY, sub)
                    if band and band != "unseen":
                        blbl = learner.BAND_LABEL.get(band, band.title())
                        blw = self.app.text_w(SEMI, 7.5, blbl) + 18.0
                        blx = DW - MARGIN - blw
                        if band == "mastered":
                            d.round_rect(blx, y + 2, blw, 24, 12, BLACK)
                            d.text_box(SEMI, 7.5, blx, y + 2, blw, 24, CENTRE, WHITE, blbl)
                        elif band == "fragile":
                            d.round_rect(blx, y + 2, blw, 24, 12, PALE)
                            d.round_frame(blx, y + 2, blw, 24, 12, 1.8, BLACK)
                            d.text_box(BOLD, 7.5, blx, y + 2, blw, 24, CENTRE, BLACK, blbl)
                        else:
                            d.round_frame(blx, y + 2, blw, 24, 12, 1.2, GRAY)
                            d.text_box(SEMI, 7.5, blx, y + 2, blw, 24, CENTRE, DARK, blbl)
                    ty_end = d.text_wrap(SANS, st_pt, MARGIN + 4, y + 30, W - 8, nl, 0, LEFT, BLACK, txt)
                    if misc:
                        d.text_wrap(SEMI, 8.0, MARGIN + 4, ty_end + 2, W - 8, 2, 0, LEFT, DARK, misc)
                    if k + 1 < len(pages[self.part_page]):
                        d.hline(MARGIN, DW - MARGIN, y + ch - 2, 1.0, LIGHT)
                y += ch + 8.0
            if np > 1:
                py = DH - 142
                d.text_box(SANS, 8.5, MARGIN, py + 8, W, 28, CENTRE, GRAY, "Page %d of %d" % (self.part_page + 1, np))
                if self.part_page > 0: d.small_button(HOT_SHELF_PREV, MARGIN, py, 110, 44, "‹ More")
                if self.part_page + 1 < np: d.small_button(HOT_SHELF_NEXT, DW - MARGIN - 110, py, 110, 44, "More ›")
        else:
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

        # Bottom action buttons: Begin/Resume (primary) + Oral exam / Ask Plato / Next lesson + small trash button
        by = DH - 96
        tw = kit.TRASH_W
        tx = DW - MARGIN - tw
        ty = by + (74.0 - kit.TRASH_H) / 2.0
        avail_w = W - tw - 12.0
        has_exam = bool(self.art.get("socrates")) and not is_ov
        nxt_art = self.app.next_in_edition(self.art) if is_ov else None
        if is_ov:
            label = "Hear again" if at >= len(self.art["steps"]) else ("Resume · Part %d" % (cur_part + 1) if cur_part >= 0 else "Begin overview")
        else:
            label = "Hear again" if at >= len(self.art["steps"]) else ("Resume · Part %d" % (cur_part + 1) if cur_part >= 0 else ("Listen" if quick else "Begin lesson"))
        if has_exam:
            exam_w = 246.0 if quick else 216.0
            start_w = avail_w - exam_w - 12.0
            d.button(HOT_START, MARGIN, by, start_w, 74, label, 1)
            d.button(HOT_EXAM, MARGIN + start_w + 12.0, by, exam_w, 74, "What stuck?" if quick else "Oral exam", 0)
        elif is_ov and nxt_art:
            sec_w = 236.0
            start_w = avail_w - sec_w - 12.0
            d.button(HOT_START, MARGIN, by, start_w, 74, label, 1)
            d.button(HOT_NEXT_ART, MARGIN + start_w + 12.0, by, sec_w, 74, "Lesson 1 ›", 0)
        else:
            d.button(HOT_START, MARGIN, by, avail_w, 74, label, 1)
        kit.trash_button(d, HOT_DEL_ART, tx, ty)
        if self.mode_card:
            draw_mode_card(d, self.app, self.shelf_key)

    def _delete_art_now(self) -> None:
        nkey = norm_book_key(book_title_of(self.art))
        title = self.art["title"]
        self.app.delete_artifact(self.art)
        self.app.pop()   # pop LessonOverview
        # If this was the very last lesson in the whole book, pop SeriesScreen back to Home too
        if isinstance(self.app.top(), SeriesScreen):
            still = any(norm_book_key(book_title_of(a)) == nkey for a in self.app.arts)
            if not still:
                self.app.pop()
        self.app.toast("Deleted %s" % title)

    def tap(self, hot: int, e: Ev) -> None:
        if self.mode_card:
            if HOT_MODE_PICK0 <= hot < HOT_MODE_PICK0 + len(MODES):
                m = MODES[hot - HOT_MODE_PICK0]
                self.app.set_mode(self.shelf_key, m)
                self.app.logm("overview: mode %s" % m)
            self.mode_card = False
            self.app.redraw(RD_FAST); return
        if hot == HOT_DEL_ART:
            is_ov = is_overview(self.art)
            kind_w = "overview" if is_ov else ("review" if self.art.get("kind") == "review" else "lesson")
            kit.Confirm.ask(
                self.app, e,
                "Delete this %s?" % kind_w,
                '"%s" and its saved progress will be removed.' % self.art["title"],
                self._delete_art_now,
            )
            return
        if hot == HOT_READ_ASSIGN:
            ra = reading_assignment_of(self.art)
            if ra:
                self.app.logm("overview: open Read Along -> %s (%s)" % (ra["book_file"] or book_title_of(self.art), ra["covers"]))
                self.app.open_book(
                    file=ra["book_file"],
                    title=book_title_of(self.art),
                    quote=ra["start_quote"],
                    chapter=ra["chapter_title"],
                )
            return
        if hot == HOT_LESSON_MODE:
            self.mode_card = True; self.app.redraw(RD_FAST); return
        if hot == HOT_OV_TAB0:
            self.tab, self.part_page = 0, 0; self.app.redraw(RD_FAST); return
        if hot == HOT_OV_TAB1:
            self.tab, self.part_page = 1, 0; self.app.redraw(RD_FAST); return
        if hot == HOT_OV_TAB2:
            self.tab, self.part_page = 2, 0; self.app.redraw(RD_FAST); return
        if hot == HOT_PLAN:
            sl = self.plan_build()
            if sl:
                import builder
                self.app.push(builder.BuildScreen, sl)
            return
        if hot == HOT_TEST_OUT:
            self.app.push(PlacementScreen, self.art, self.shelf_key); return
        if hot == HOT_START:
            self.app.push(Lesson, self.art, None, "", self.shelf_key); return
        if hot == HOT_EXAM:
            self.app.teach(self.art); return
        if hot == HOT_NEXT_ART:
            nxt = self.app.next_in_edition(self.art)
            if nxt:
                self.app.pop()
                self.app.push(LessonOverview, nxt, self.shelf_key)
            return
        if hot == HOT_SHELF_PREV and self.part_page > 0:
            self.part_page -= 1; self.app.redraw(RD_FAST); return
        if hot == HOT_SHELF_NEXT:
            self.part_page += 1; self.app.redraw(RD_FAST); return
        if hot >= HOT_ITEM0:
            pidx = hot - HOT_ITEM0
            if 0 <= pidx < len(self.art["parts"]):
                self.app.push(Lesson, self.art, first_step_of_part(self.art, pidx), "", self.shelf_key)

    def other(self, e: Ev) -> None:
        if e.type == "book_err":
            msg = str((getattr(e, "data", None) or {}).get("msg") or "Could not open book in Read Along")
            self.app.toast(msg)

    def resume(self) -> None:
        self.app.file_inbox()
        if not self.app.preview:
            self.app.after(0.05, lambda: self.app.visible and not getattr(self.app, "_closing", False) and self.app.builder.sync_remote())
        self.app.redraw(RD_FLASH)


# ---- Screen 4: Flowing Lecture Player ----

class Lesson(kit.KitScreen):
    """Flowing paginated lecture player with Agent TTS dropdown, live sentence underlining, automatic page turns,
    distinct-voice Thinking Pauses, and an always-present Visual Microphone Glyph for off-the-cuff questions."""
    name = "academy_lesson"
    moves = True                     # down/up events for press-and-hold on the microphone glyph
    app: "AcademyApp"

    def __init__(self, app: "AcademyApp", art: dict, at: "int | None" = None, state: str = "", shelf_key: str = ""):
        super().__init__(app)
        art = app.full_art(art)
        self.art, self.st = art, art["steps"]
        self.shelf_key = shelf_key or shelf_of(art)
        self.is_lesson = (style_of(art) == "lesson")
        self.is_quick = is_quick(art)   # (the book in thirty minutes: only listened to)
        self.is_overview = is_overview(art)
        vid = app.active_voice() or art.get("voice") or DEFAULT_VOICE
        self.vo = app.vo_for(vid)
        self.pause_vo = app.vo_for(pause_voice_for(self.vo.voice))
        self.why = ""
        self.audio_note = ""
        self.shown_plain = False
        self.shown_hint = False
        self.tts_card = False        # Agent TTS voice/speed dropdown card open
        self.aa_card = False         # Font size / typeface / spacing dropdown card open
        self.mode_card = False       # the engagement dial's card open
        self.lines_card = False      # the lesson's bottom lines, over the lesson
        # The book itself (booklook.py), read off the loop as the lesson opens: where each step came from, for the
        # "In the book" link here and for the teacher when a hand is raised
        self.book: Any = None
        if self.is_lesson and not app.preview:
            import booklook
            self.book = booklook.book_of(app, art, lambda: None)
        self.asking = False          # a recap's question is being asked: its points are hidden until it is answered
        self.shown_answer = False    # a pause's answer is on the screen (said after the question, or on Continue)
        self.i = app.progress.get(art["id"], 0) if at is None else at
        if self.i >= len(self.st): self.i = 0
        if at is None and self.i:
            p = self.st[self.i]["part"]
            while self.i and self.st[self.i - 1]["part"] == p: self.i -= 1
        st0 = state or "voice"
        if st0 in ("pause", "quote_pause") and self.i < len(self.st):
            st0 = "think_pause" if self.st[self.i].get("think") else "silent"
        self.state = st0             # voice · playing · waiting · held · plain · again · think_pause · asked · silent · end
        self.replay = False
        self.left = (-1, 0)          # (step, sentence) being said when the voice last stopped: where ▶ takes it up
        self.list_lead = -1          # a listed step: the utterances before its first row (-1: its rows are not told apart)
        self.list_np = 1             # … and how many pages its rows take
        self.gen = 0
        # Flowing rich-text pagination + sentence underlining state (textbook sections)
        self.run_end = self.i        # last step index in the current contiguous 'say' block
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
        self.answered_steps: "set[int]" = app.answered_of(art["id"])
        # Worked examples (faded completion) & ManimCE `scene.py` diagrams
        self.we_revealed = False
        self.we_npages = 1
        self.scene_frame = None
        self.scene_key = ""
        self.scene_loading = False
        self.scene_err = ""

    # ---- voice & speed ----

    def clear_voice_errors(self) -> None:
        """Clear transient playback errors (like 'no headphones') on both shared VoiceOver pools."""
        self.why = ""
        self.audio_note = ""
        self.vo.clear_error()
        self.pause_vo.clear_error()

    def sync_voice(self) -> None:
        """Align VoiceOver instances with the user's chosen voice in Agent's TTS dropdown."""
        vid = self.app.active_voice() or self.art.get("voice") or DEFAULT_VOICE
        if vid != self.vo.voice:
            self.vo = self.app.vo_for(vid)
            self.pause_vo = self.app.vo_for(pause_voice_for(vid))
            self.clear_voice_errors()
            self.app.prefetch_lesson(self.art, start=self.i, front=True)

    def rate(self) -> float:
        return self.app.active_rate()

    def voice_changed(self) -> None:
        r = self.rate()
        try: self.app.play_rate(r)
        except Exception: pass
        self.sync_voice()
        self.app.logm("lesson: voice %s @ %gx" % (self.vo.voice, r))

    def prefetch_step(self, idx: int, front: bool = False) -> None:
        """Eagerly fetch sentences for step IDX (and its plain, pause question, and hint)."""
        if self.app.preview or idx < 0 or idx >= len(self.st): return
        s = self.st[idx]
        ss = spoken(s)
        if not ss and isinstance(s.get("worked_example"), dict):
            import visuals
            ss = sentences(visuals.worked_example_speech(s["worked_example"], self.active_fade_at(s)))
        if ss: self.vo.want(ss, parallel=2, front=front)
        if s.get("plain"): self.vo.want(sentences(s["plain"]), parallel=2)
        if s.get("ask"): self.vo.want(sentences(s["ask"]), parallel=1, front=front)
        if s.get("answer"): self.vo.want(sentences(s["answer"]), parallel=1)
        if s.get("think"): self.pause_vo.want(sentences(s["think"]), parallel=1, front=front)
        if s.get("hint"): self.pause_vo.want(sentences(s["hint"]), parallel=1)

    def active_fade_at(self, s: dict) -> "int | None":
        we = s.get("worked_example")
        if not isinstance(we, dict): return None
        import visuals
        return visuals.effective_fade_at(
            we, self.app.mode_of(self.shelf_key),
            revealed=self.we_revealed, answered=(self.i in self.answered_steps),
        )

    def load_scene_for(self, s: dict) -> None:
        """Load or render a step's `scene.py` diagram (sync in preview/cached, background thread otherwise)."""
        code = (s.get("scene") or "").strip() if isinstance(s.get("scene"), str) else ""
        pre = s.get("scene_frame") if isinstance(s.get("scene_frame"), dict) else None
        key = "%d:%s:%d" % (self.i, code[:64], 1 if pre else 0)
        if not code and not pre:
            self.scene_frame, self.scene_key, self.scene_loading, self.scene_err = None, "", False, ""
            return
        if key == self.scene_key and (self.scene_frame is not None or self.scene_loading):
            return
        import visuals
        self.scene_key, self.scene_frame, self.scene_err = key, None, ""
        cache_dir = os.path.join(self.app.data, "scenes")
        aspect = 0.38 if isinstance(s.get("worked_example"), dict) else 0.42
        if self.app.preview or pre:
            fr, errs = visuals.render_scene(code, aspect=aspect, cache_dir=cache_dir, prebaked=pre)
            self.scene_frame = fr
            self.scene_err = errs[0] if errs else ""
            self.scene_loading = False
            return
        # Fast-path: check on-disk scene frame cache synchronously (<10 ms) so repeat visits never flash "Drawing diagram…"
        cached = visuals.load_cached_scene(code, aspect=aspect, cache_dir=cache_dir)
        if cached is not None:
            self.scene_frame, self.scene_loading = cached, False
            return
        self.scene_loading = True
        g = self.gen

        def worker() -> None:
            fr, errs = visuals.render_scene(code, aspect=aspect, cache_dir=cache_dir, prebaked=pre)
            if g != self.gen or self.scene_key != key:
                return
            self.scene_frame = fr
            self.scene_err = errs[0] if errs else ""
            self.scene_loading = False
            self.app.redraw(RD_FAST)

        import threading
        threading.Thread(target=worker, daemon=True).start()

    # ---- lifecycle ----

    def enter(self) -> None:
        if self.state != "voice":
            if self.i < len(self.st):
                self.load_scene_for(self.st[self.i])
                self.load_view(self.display_text(self.i), bool(self.st[self.i].get("quote") and not self.shown_plain))
            return
        if self.app.preview:
            self.go(self.i, force_silent=True)
            return
        self.sync_voice()
        self.clear_voice_errors()
        self.app.prefetch_lesson(self.art, start=self.i, front=True)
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
        self.audio_note = ""
        self.vo.stop()
        self.pause_vo.stop()
        if self.mic in ("starting", "listening"):
            self.mic = "idle"
            self.held = False
            try: self.app.record_stop()
            except Exception: pass
        self.sent_at = -1

    def mode(self) -> str:
        return "explore" if self.is_quick else self.app.mode_of(self.shelf_key)

    def should_pause(self, s: dict) -> bool:
        """Whether the lesson stops at step S's pause: never when only listening (Listen: the question is asked
        and answered, listen_pause), nor with the Thinking pauses switch off."""
        return bool(self.app.pauses() and s.get("think") and self.mode() != "explore")

    # ---- view & textbook-section pagination ----

    def _is_plain_say(self, st: dict) -> bool:
        return bool(st.get("say") and not st.get("quote") and not st.get("scene")
                    and not st.get("scene_frame") and not st.get("worked_example") and not self.is_listed(st))

    @staticmethod
    def is_listed(st: dict) -> bool:
        """A step shown as a list and said row by row: a lesson's bottom lines (`points`) or its cast."""
        return bool(st.get("points") or st.get("cast"))

    def listed_at(self, s: dict) -> int:
        """The row being said now (-1: none, or the step's opening words)."""
        if self.sent_at < 0 or self.asking or self.list_lead < 0: return -1
        k = self.sent_at - self.list_lead
        return k if 0 <= k < len(listed_rows(s)) else -1

    def say_run_end(self, i: int) -> int:
        """Index of the last contiguous plain 'say' step in the same part starting at I (rendered as one textbook block)."""
        if i < 0 or i >= len(self.st) or not self._is_plain_say(self.st[i]): return i
        part = self.st[i]["part"]
        j = i
        while j + 1 < len(self.st) and self.st[j + 1]["part"] == part and self._is_plain_say(self.st[j + 1]):
            j += 1
        return j

    def display_text(self, i: int) -> str:
        s = self.st[i]
        if self.is_listed(s): return ""
        if s.get("quote") and self.shown_plain and s.get("plain"): return s["plain"]
        if s.get("quote"): return "“%s”" % s["quote"]
        if isinstance(s.get("worked_example"), dict):
            import visuals
            return s.get("say") or visuals.worked_example_speech(s["worked_example"], self.active_fade_at(s))
        if s.get("say"):
            j = self.say_run_end(i)
            return "\n\n".join(self.st[k]["say"] for k in range(i, j + 1))
        if "think" in s and i > 0:
            prev = self.st[i - 1]
            return prev.get("say") or prev.get("quote") or ""
        return ""

    def load_view(self, text: str, italic: bool = False) -> None:
        self.view_text = text
        self.view_italic = italic
        self.ss = []
        for para in (text or "").split("\n\n"):
            self.ss.extend(sentences(para))
        self.sent_at = -1
        self.sent_frac = 0.0
        self.page = 0
        self.layout_key = None

    def rich_md(self) -> str:
        esc = md_escape(self.view_text)
        return ("*%s*" % esc) if (self.view_italic and esc) else esc

    def body_pt(self) -> float:
        t = self.app.text_prefs()
        return max(8.5, t["pt"] - 0.8) if self.view_italic else t["pt"]

    def body_style(self) -> int:
        t = self.app.text_prefs()
        sp = (RICH_TIGHT, 0, RICH_LOOSE)[int(t["spacing"])]
        if self.view_italic:
            return RICH_SERIF | sp
        return (RICH_SERIF if t["serif"] else 0) | sp

    def lay_out(self, w: float, band: float) -> None:
        pt = self.body_pt()
        style = self.body_style()
        key = (self.view_text, self.view_italic, pt, style, round(w, 1), round(band, 1))
        if key == self.layout_key: return
        self.layout_key = key
        a = self.app
        md = self.rich_md()
        if not md:
            self.boxes, self.pages = [], [0.0, 1.0]
            return
        cuts = a.rich_cuts(w, md, pt, 1.0, style)
        height = float(cuts[0]) if cuts else 0.0
        lines = sorted(float(c) for c in cuts[1:]) + [height]
        words = a.rich_words(w, md, pt, 0.0, height + 1, style)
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
        if 0 <= self.i < len(self.st) and isinstance(self.st[self.i].get("worked_example"), dict):
            return max(1, self.we_npages)
        if self.i < len(self.st) and self.is_listed(self.st[self.i]): return max(1, self.list_np)
        return max(1, len(self.pages) - 1)

    # ---- playback & flow ----

    def speak_sentences(self, ss: "list[str]", then, start_k: int = 0) -> None:
        """Speak sentences SS one by one in the lecturer voice, underlining each live and turning pages automatically."""
        gen = self.gen
        if not ss or self.app.preview or self.why or self.vo.why:
            if not self.why and self.vo.why: self.why = self.vo.why
            self.state = "silent"
            self.sent_at = -1
            self.app.redraw()
            return
        self.vo.want(ss, parallel=2, front=True)

        def nxt(k: int) -> None:
            if gen != self.gen: return
            if k >= len(ss):
                self.audio_note = ""
                self.sent_at = -1
                if ss is self.ss: self.left = (-1, 0)
                then()
                return
            if ss is self.ss and not self.asking: self.left = (self.i, k)
            if self.vo.why:
                self.audio_note = ""
                self.why = self.vo.why
                self.state = "silent"
                self.sent_at = -1
                self.app.redraw(RD_FAST)
                return
            if not self.vo.ready(ss[k]):
                if self.state != "waiting":
                    self.state = "waiting"
                    self.app.redraw(RD_FAST)
                self.app.after(0.25, lambda: nxt(k))
                return
            if self.vo.why or not self.vo.have(ss[k]):
                self.audio_note = ""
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
                if self.audio_note:
                    self.audio_note = ""
                    self.app.redraw(RD_FAST)
                if what == "len": ln[0] = float(ms or 0); return
                if ln[0] <= 0: return
                p0 = self.page
                self.sent_frac = min(1.0, float(ms) / ln[0])
                b = self.boxes[k] if k < len(self.boxes) else []
                if b and self.page_of(b[min(len(b) - 1, int(self.sent_frac * len(b)))][1]) != p0:
                    self.app.redraw(RD_FAST)

            def on_wait(msg: str) -> None:
                if gen != self.gen: return
                self.audio_note = msg
                self.app.redraw(RD_FAST)

            def on_err(msg: str) -> None:
                if gen != self.gen: return
                self.audio_note = ""
                self.why = msg
                self.state = "silent"
                self.sent_at = -1
                self.app.redraw(RD_FAST)

            self.vo.say(ss[k], lambda: nxt(k + 1), rate=self.rate(), pos=pos, on_err=on_err, on_wait=on_wait)

        nxt(start_k)

    def speak_pause_text(self, text: str, then=None, vo=None) -> None:
        """Say a pause's question or hint in the second voice (VO: another voice, for its answer), then THEN.
        The lesson's state is left as it is: a pause (think_pause) or a question while listening (asked)."""
        vo = vo or self.pause_vo
        if not text or self.app.preview or self.why or vo.why: return
        qss = sentences(text)
        if not qss: return
        vo.want(qss, parallel=2, front=True)
        gen = self.gen
        live = ("think_pause", "asked")

        def on_wait(msg: str) -> None:
            if gen != self.gen or self.state not in live: return
            self.audio_note = msg
            self.app.redraw(RD_FAST)

        def on_err(msg: str) -> None:
            if gen != self.gen or self.state not in live: return
            self.audio_note = ""
            self.why = msg
            self.app.redraw(RD_FAST)

        def on_pos(_what: str, _ms: float) -> None:
            if gen != self.gen or not self.audio_note: return
            self.audio_note = ""
            self.app.redraw(RD_FAST)

        def nxt(k: int) -> None:
            if gen != self.gen or self.state not in live: return
            if k >= len(qss):
                if then: then()
                return
            if vo.why:
                on_err(vo.why); return
            if not vo.ready(qss[k]):
                self.app.after(0.25, lambda: nxt(k)); return
            if vo.have(qss[k]):
                vo.say(qss[k], lambda: nxt(k + 1), rate=self.rate(), pos=on_pos, on_err=on_err, on_wait=on_wait)
            else:
                on_err(vo.why or "The voice isn't reachable")

        nxt(0)

    def listen_pause(self, i: int) -> None:
        """Listen: step I's question is asked, two seconds pass, it is answered, and the lesson goes on."""
        s = self.st[i]
        self.hush()
        self.state, self.shown_answer, self.mic_note = "asked", False, ""
        self.app.logm("step %d (%s): asked and answered" % (i, s["part_id"]))
        self.app.redraw(RD_FAST)
        gen = self.gen

        def answer() -> None:
            if gen != self.gen or self.state != "asked": return
            self.shown_answer = True
            self.app.redraw(RD_FAST)
            self.speak_pause_text(s["answer"], then=lambda: self.go(i + 1), vo=self.vo)

        self.speak_pause_text(s["think"], then=lambda: self.app.after(LISTEN_GAP, answer))

    def say_answer(self, i: int) -> None:
        """Pause and think: on Continue the pause's answer is shown and said, then the lesson goes on."""
        s = self.st[i]
        self.hush()
        self.shown_answer = True
        self.app.logm("step %d: the answer, then on" % i)
        self.app.redraw(RD_FAST)
        self.speak_pause_text(s["answer"], then=lambda: self.go(self.run_end + 1), vo=self.vo)

    def speak_listed(self, s: dict, start_k: int = 0) -> None:
        """Say a listed step: its rows one after another, from utterance START_K. A recap first asks (its `ask`),
        hides the rows, and leaves two seconds to bring them back before saying them."""
        gen = self.gen
        ask = str(s.get("ask") or "")

        def rows() -> None:
            if gen != self.gen: return
            self.asking = False
            if self.state != "playing":       # (paused meanwhile: ▶ starts the step again)
                self.replay = True
                self.app.redraw(RD_FAST); return
            self.speak_sentences(self.ss, lambda: self.passage_said(self.run_end), start_k)

        if not ask or start_k:
            rows(); return
        self.asking = True
        self.speak_sentences(sentences(ask), lambda: self.app.after(LISTEN_GAP, rows))

    def speak_pause_question(self, s: dict) -> None:
        self.speak_pause_text(s.get("think") or "")

    def enter_think_pause(self, i: int) -> None:
        """Open the dedicated Thinking Pause step (with Hint + Hear again + Voice Glyph + Skip/Continue)."""
        self.hush()
        self.shown_hint = False
        self.shown_answer = False
        self.mic_note = ""
        self.state = "think_pause"
        self.app.logm("step %d (%s): a thinking pause" % (i, self.st[i]["part_id"]))
        self.app.redraw(RD_FAST)
        self.speak_pause_question(self.st[i])

    def switch_artifact(self, nxt: dict) -> None:
        """Go on to the next lesson on the same player screen."""
        self.hush()
        nxt = self.app.full_art(nxt)
        self.art, self.st = nxt, nxt["steps"]
        self.is_lesson = (style_of(nxt) == "lesson")
        self.is_quick = is_quick(nxt)
        self.is_overview = is_overview(nxt)
        self.answered_steps = self.app.answered_of(nxt["id"])
        self.scene_frame, self.scene_key, self.scene_loading, self.scene_err = None, "", False, ""
        self.app.prefetch_lesson(nxt, start=0, front=True)
        after_nxt = self.app.next_in_edition(nxt)
        if after_nxt:
            self.app.prefetch_lesson(after_nxt, start=0, front=False)
        self.app.toast("Next: %s" % nxt["title"][:44])
        self.app.logm("lesson: auto-advance -> %s" % nxt["id"])
        self.go(0)

    def go(self, i: int, force_silent: bool = False, resume: bool = False) -> None:
        """Step I, from its start; RESUME: from the sentence being said when the voice last stopped there."""
        self.hush()
        start_k = self.left[1] if (resume and self.left[0] == i) else 0
        self.left = (-1, 0)
        self.i, self.shown_plain, self.shown_hint, self.we_revealed, self.we_npages = i, False, False, False, 1
        self.asking, self.shown_answer = False, False
        self.run_end = self.say_run_end(i) if i < len(self.st) else i
        self.mic_note = ""
        if not self.app.preview and i < len(self.st):
            self.app.keep_progress(self.art["id"], i)
            self.app.touch_lesson(self.art, self.shelf_key, i)
            self.app.model.record_exposed(self.art, self.st[i]["part"])
        if i >= len(self.st):
            self.app.keep_progress(self.art["id"], i)
            if self.mode() == "explore" or self.is_overview or self.art.get("kind") == "review":
                self.app.upgrade_status(self.art["id"], "explored")
            else:
                self.app.upgrade_status(self.art["id"], "completed")
                self.app.deck.enroll_artifact(self.art)
            self.state = "end"
            self.app.logm("the end: Socrates' questions")
            self.app.redraw(RD_FULL)
            return
        # Promote this step & next step to the front of the background TTS cache queue
        for k in range(self.run_end, i - 1, -1):
            self.prefetch_step(k, front=True)
        self.prefetch_step(self.run_end + 1)
        s = self.st[i]
        self.load_scene_for(s)
        if "think" in s and not s.get("quote") and not s.get("worked_example") and not s.get("say"):
            if not self.should_pause(s):
                if (s.get("answer") and self.app.pauses() and self.mode() == "explore"
                        and not (force_silent or self.app.preview or self.why)):
                    self.listen_pause(i)
                    return
                self.app.logm("step %d (%s): a thinking pause, skipped by mode" % (i, s["part_id"]))
                self.app.after(0, lambda: self.go(i + 1))
                return
            self.enter_think_pause(i)
            return

        is_quote = bool(s.get("quote"))
        self.load_view(self.display_text(i), is_quote)
        self.list_lead, self.list_np = -1, 1
        if self.is_listed(s): self.ss, self.list_lead = listed_said(s)
        if start_k >= len(self.ss): start_k = 0
        if force_silent or self.app.preview or self.why:
            self.state = "silent"
            self.app.logm("step %d (%s): silent" % (i, s["part_id"]))
            self.app.redraw()
            return
        self.state = "playing"
        self.app.logm("step %d (%s): playing" % (i, s["part_id"]))
        if self.is_listed(s): self.speak_listed(s, start_k)
        else: self.speak_sentences(self.ss, lambda: self.passage_said(self.run_end), start_k)

    def passage_said(self, i: int) -> None:
        if self.why:
            self.state = "silent"; self.app.redraw(); return
        # A Course holds on a quotation until Continue; a lesson, and anything only listened to, plays on.
        if self.st[i].get("quote") and not self.is_lesson and self.mode() != "explore":
            self.sent_at = -1
            self.state = "quote_pause"
            self.app.logm("step %d (%s): quote pause" % (i, self.st[i]["part_id"]))
            self.app.redraw(RD_FAST)
            return
        if self.should_pause(self.st[i]):
            self.enter_think_pause(i)
        else:
            self.go(i + 1)

    def toggle_quote_plain(self, what: str) -> None:
        """On-demand 'Another way' (plain English) or 'Original quote' pill right under the quote."""
        s = self.st[self.i]
        was_silent = (self.state == "silent")
        self.hush()
        self.shown_plain = (what == "plain")
        self.app.logm("step %d: %s" % (self.i, "another way" if what == "plain" else "again"))
        txt = s.get("plain", "") if what == "plain" else ("“%s”" % s["quote"])
        self.load_view(txt, italic=(what != "plain"))
        if was_silent or self.app.preview or self.why:
            self.state = "silent"
            self.app.redraw(RD_FAST)
            return
        self.state = what
        self.vo.want(self.ss, parallel=2, front=True)
        self.speak_sentences(self.ss, lambda: self.passage_said(self.run_end))

    # ---- always-present microphone glyph (press & hold anytime to ask or answer!) ----

    def is_pause_card(self) -> bool:
        return self.state == "think_pause"

    def in_glyph(self, e: Ev) -> bool:
        x, y = getattr(e, "x0", e.x), getattr(e, "y0", e.y)
        if self.is_pause_card():
            return PAU_GLYPH_X <= x < PAU_GLYPH_X + PAU_GLYPH_W and PAU_GLYPH_Y <= y < PAU_GLYPH_Y + PAU_GLYPH_H
        return GLYPH_X <= x < GLYPH_X + GLYPH_W and DOCK_Y <= y < DOCK_Y + DOCK_H

    def open_talk(self, mode: str, initial_question: str = "") -> None:
        if self.state in ("playing", "waiting", "plain", "again", "asked"):
            self.hush()
            self.state, self.replay = "held", True
        elif self.state == "think_pause":
            self.pause_vo.stop()
        step_idx = min(self.i, len(self.st) - 1)
        log_why = "answering the pause" if mode == "answer" else ("unpacking the quote" if mode == "quote" else "a raised hand")
        self.app.logm("step %d: %s" % (step_idx, log_why))

        def on_turn(outcome: dict) -> None:
            if mode == "answer" and isinstance(outcome, dict):
                self.app.model.record_check(self.art, self.st[step_idx], outcome)

        def mark_answered(outcome=None) -> None:
            if mode != "answer": return
            if isinstance(outcome, dict) and not outcome.get("resolved"):
                return
            self.answered_steps.add(step_idx)
            if isinstance(self.st[step_idx].get("worked_example"), dict):
                self.we_revealed = True
            self.app.mark_answered(self.art["id"], step_idx, outcome if isinstance(outcome, dict) else None)
            if isinstance(outcome, dict) and outcome.get("fragile"):
                self.app.deck.enroll_fragile(self.art, self.st[step_idx], step_idx,
                                             outcome.get("misconception", ""))

        prereq = self.app.model.detour_prereq(self.art, self.app.shelf_arts_of(self.art)) if mode == "answer" else None

        def on_detour(p_art: dict) -> None:
            self.app.logm("lesson: detour to prerequisite %s" % p_art["id"])
            self.app.push(LessonOverview, p_art, self.shelf_key)

        import talk
        self.app.push(talk.Talk, self.art, step_idx, mode, initial_question, mark_answered,
                      on_turn, prereq, on_detour)

    def press_down(self) -> None:
        a = self.app
        self.hush()
        if self.state in ("playing", "waiting", "asked"): self.state, self.replay = "held", True
        if HEARD:
            self.mic = "hearing"
            a.redraw(RD_FAST)
            a.after(0.25, lambda: self.glyph_heard(True, HEARD.pop(0)))
            return
        m = a.mic()
        if m < 2:
            self.held = False
            self.mic_note = "Connect your Bluetooth headset to talk" if m == 1 else "No microphone connected"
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
        if self.state == "think_pause": mode = "answer"
        elif self.i < len(self.st) and self.st[self.i].get("quote"): mode = "quote"
        else: mode = "ask"
        self.open_talk(mode, initial_question=t)

    # ---- drawing ----

    def draw_top_controls(self, d: Draw) -> "tuple[float, float]":
        """Clean title-free header controls on the left (next to ‹ Back): TTS voice/speed pill + Aa font adjuster."""
        x = 84.0
        y = (HEADER_H - TTS_S) / 2.0 - 1.0
        # 1. Left-aligned Agent TTS voice/speed dropdown pill
        d.round_rect(x, y, TTS_S + TTS_CARET, TTS_S, 16, BLACK)
        d.line(x + TTS_S, y + 14, x + TTS_S, y + TTS_S - 14, 1.5, GRAY)
        cx, cy = x + TTS_S + TTS_CARET / 2.0 - 2.0, y + TTS_S / 2.0 + 3.0
        d.polygon([cx - 9, cy - 5, cx + 9, cy - 5, cx, cy + 6], WHITE)
        d.glyph("speaking_head", x + TTS_S / 2.0, y + TTS_S / 2.0, TTS_S * 0.66, WHITE)
        d.hot(HOT_TTS, x - 6, y - 4, TTS_W + 12, TTS_S + 8, 16)
        tts_ax = x + TTS_S + TTS_CARET / 2.0

        # 2. (Aa) Font adjuster pill right beside TTS
        aa_x = x + TTS_W + 14.0
        aa_w = 78.0
        if self.aa_card:
            d.round_rect(aa_x, y, aa_w, TTS_S, 16, BLACK)
            d.text_box(BOLD, 12.0, aa_x, y, aa_w, TTS_S, CENTRE, WHITE, "Aa")
        else:
            d.round_rect(aa_x, y, aa_w, TTS_S, 16, WHITE)
            d.round_frame(aa_x, y, aa_w, TTS_S, 16, 2.5, BLACK)
            d.text_box(BOLD, 12.0, aa_x, y, aa_w, TTS_S, CENTRE, BLACK, "Aa")
        d.hot_shape(HOT_AA, aa_x - 6, y - 4, aa_w + 12, TTS_S + 8, aa_x, y, aa_w, TTS_S, 16)
        return tts_ax, aa_x + aa_w / 2.0

    def think_text(self, s: dict) -> str:
        return s.get("think") or "Take a moment with that."

    def pause_card_h(self, s: dict) -> float:
        n = self.app.text_lines(BOLD, 10.5, W - 56, self.think_text(s))
        extra = 26.0 if (self.app.mode_of(self.shelf_key) == "mastery" and s.get("kind") == "check" and self.i not in self.answered_steps) else 0.0
        return 46.0 + n * self.app.line_h(BOLD, 10.5) + 18.0 + 68.0 + 20.0 + extra

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("")
        ax, aa_ax = self.draw_top_controls(d)
        n = len(self.st)
        d.progress_bar(MARGIN, HEADER_H + 8, W, 10, min(self.i, n) / max(1, n))

        if self.state == "end":
            self.draw_end(d)
            if self.tts_card: kit.voice_card(d, self.app, ax)
            elif self.aa_card: draw_aa_card(d, self.app, aa_ax)
            elif self.mode_card: draw_mode_card(d, self.app, self.shelf_key)
            return

        s = self.st[self.i]

        # Textbook-style section header: eyebrow ("SECTION 1 OF 8") + live Mode Pill + bold heading + accent rule
        sub_y = HEADER_H + 22.0
        d.text_box(SEMI, 8.5, MARGIN, sub_y, 260, 26, LEFT, GRAY,
                   "SECTION %d OF %d" % (s["part"] + 1, len(self.art["parts"])))
        head_y = sub_y + 28.0
        d.text_box(BOLD, 14, MARGIN, head_y, W, 42, LEFT, BLACK, s["part_title"])
        rule_y = head_y + 48.0
        d.hline(MARGIN, MARGIN + 72, rule_y, 2.5, BLACK)
        d.hline(MARGIN + 72, DW - MARGIN, rule_y, 1.0, LIGHT)

        body_y = rule_y + 18.0
        np = 1
        if self.state == "think_pause":
            self.draw_think_body(d, s, body_y)
            self.draw_think_card(d, s)
        elif self.state == "asked" or (self.state == "held" and s.get("think") and not (s.get("say") or s.get("quote"))):
            self.draw_think_body(d, s, body_y, bottom=STATUS_Y - 10.0)
            self.draw_dock(d, False)
        elif self.is_listed(s):
            np = self.list_np = self.draw_listed(d, s, body_y, STATUS_Y - 10.0)
            self.draw_pager(d, sub_y, self.page, np)
            self.draw_dock(d, False)
        else:
            # Optional inline ManimCE (`scene.py`) diagram canvas at top of step (tappable to zoom full-screen)
            body_bot = STATUS_Y - 10.0
            has_we = isinstance(s.get("worked_example"), dict)
            if s.get("scene") or s.get("scene_frame"):
                body_y = self.draw_scene_box(d, s, body_y, compact=has_we)

            if has_we:
                np = self.draw_worked_example(d, s, body_y, body_bot, sub_y)
                self.draw_dock(d, False)
            else:
                # Flowing lecture or italic quote screen (with optional inline 'Hear it another way' pill on quotes)
                has_q = bool(s.get("quote"))
                is_q = bool(has_q and not self.shown_plain)
                has_plain_pill = bool(has_q and s.get("plain"))
                extra_h = (54.0 if is_q else 0.0) + (62.0 if has_plain_pill else 0.0)
                band = max(120.0, body_bot - body_y - extra_h - 8.0)
                text_x = MARGIN + (24.0 if is_q else 0.0)
                text_w = W - (24.0 if is_q else 0.0)

                self.lay_out(text_w, band)
                # Auto-follow page as sentence advances
                if 0 <= self.sent_at < len(self.boxes) and self.boxes[self.sent_at]:
                    b = self.boxes[self.sent_at]
                    self.page = self.page_of(b[min(len(b) - 1, int(self.sent_frac * len(b)))][1])
                np = self.npages()
                p = max(0, min(self.page, np - 1))
                self.page = p

                self.draw_pager(d, sub_y, p, np)

                y0, y1 = self.pages[p], self.pages[p + 1]
                if self.view_text:
                    pt = self.body_pt()
                    style = self.body_style()
                    d.rich(text_x, body_y, text_w, self.rich_md(), pt, y0, y1, style)
                    below_y = body_y + min(band, max(36.0, y1 - y0))
                    if is_q:
                        bar_h = min(band, max(36.0, y1 - y0))
                        d.fill_rect(MARGIN, body_y + 4, 4, bar_h - 8, BLACK)
                        below_y = d.text_wrap(SANS, 8.5, text_x, body_y + bar_h + 6, text_w, 2, 0, LEFT, GRAY, self.cite(s))
                    elif has_q and self.shown_plain:
                        d.text_box(SEMI, 8.5, MARGIN, body_y - 18, W, 20, LEFT, GRAY, "IN PLAIN WORDS")
                    if has_plain_pill:
                        py = min(body_bot - 52.0, below_y + 14.0)
                        if not self.shown_plain:
                            lbl = "Hear it another way"
                            lw = self.app.text_w(SEMI, 9.0, lbl) + 34.0
                            d.round_frame(text_x, py, lw, 46, 23, 2, BLACK)
                            d.text_box(SEMI, 9.0, text_x, py, lw, 46, CENTRE, BLACK, lbl)
                            d.hot_shape(HOT_PLAIN, text_x - 6, py - 6, lw + 12, 58, text_x, py, lw, 46, 23)
                        else:
                            lbl = "Show original quote"
                            lw = self.app.text_w(SEMI, 9.0, lbl) + 34.0
                            d.round_frame(MARGIN, py, lw, 46, 23, 2, BLACK)
                            d.text_box(SEMI, 9.0, MARGIN, py, lw, 46, CENTRE, BLACK, lbl)
                            d.hot_shape(HOT_AGAIN, MARGIN - 6, py - 6, lw + 12, 58, MARGIN, py, lw, 46, 23)
                    # Live underline on the exact sentence currently being read aloud!
                    if 0 <= self.sent_at < len(self.boxes):
                        lines: "dict[float, list[float]]" = {}
                        for bx, by, bw, bh in self.boxes[self.sent_at]:
                            if not (y0 - 0.5 <= by < y1 - 0.5): continue
                            l = lines.setdefault(round(by, 1), [bx, bx + bw, bh])
                            l[0], l[1], l[2] = min(l[0], bx), max(l[1], bx + bw), max(l[2], bh)
                        for by, (lx0, lx1, bh) in lines.items():
                            d.hline(text_x + lx0, text_x + lx1, body_y + by - y0 + bh * 0.93, 2.5, BLACK)

                self.draw_dock(d, False)

        # The engagement dial's pill on the eyebrow row (a badge where there is no dial: an overview, a review, the
        # thirty minutes)
        if self.is_quick or self.is_overview or self.art.get("kind") == "review":
            mp_txt = "30 min" if self.is_quick else ("Overview" if self.is_overview else "Review")
            mp_w = self.app.text_w(SEMI, 8.0, mp_txt) + 20.0
            mp_right = (DW - MARGIN - 138.0) if np > 1 else (DW - MARGIN)
            mp_x = mp_right - mp_w
            d.round_frame(mp_x, sub_y - 2, mp_w, 28, 14, 1.2, LIGHT)
            d.text_box(SEMI, 8.0, mp_x, sub_y - 2, mp_w, 28, CENTRE, GRAY, mp_txt)
        else:
            mp_txt = "%s ▾" % MODE_LABEL.get(self.app.mode_of(self.shelf_key), "Understand")
            mp_w = self.app.text_w(SEMI, 8.0, mp_txt) + 22.0
            mp_right = (DW - MARGIN - 138.0) if np > 1 else (DW - MARGIN)
            mp_x = mp_right - mp_w
            d.round_frame(mp_x, sub_y - 2, mp_w, 28, 14, 1.5, GRAY)
            d.text_box(SEMI, 8.0, mp_x, sub_y - 2, mp_w, 28, CENTRE, DARK, mp_txt)
            d.hot_shape(HOT_LESSON_MODE, mp_x - 6, sub_y - 8, mp_w + 12, 40, mp_x, sub_y - 2, mp_w, 28, 14)
        # A lesson's bottom lines, a tap away for as long as it plays
        if self.art.get("bottom_lines") and not self.is_listed(s):
            bl_txt = "Bottom lines"
            bl_w = self.app.text_w(SEMI, 8.0, bl_txt) + 22.0
            bl_x = mp_x - 10.0 - bl_w
            d.round_frame(bl_x, sub_y - 2, bl_w, 28, 14, 1.5, GRAY)
            d.text_box(SEMI, 8.0, bl_x, sub_y - 2, bl_w, 28, CENTRE, DARK, bl_txt)
            d.hot_shape(HOT_LINES, bl_x - 6, sub_y - 8, bl_w + 12, 40, bl_x, sub_y - 2, bl_w, 28, 14)

        if self.tts_card:
            kit.voice_card(d, self.app, ax)
        elif self.aa_card:
            draw_aa_card(d, self.app, aa_ax)
        elif self.mode_card:
            draw_mode_card(d, self.app, self.shelf_key)
        elif self.lines_card:
            self.draw_lines_card(d)

    def draw_pager(self, d: Draw, sub_y: float, p: int, np: int) -> None:
        """"2 / 3" with ‹ ›, on the eyebrow row, when a section has pages."""
        if np <= 1: return
        pw = 126.0
        px = DW - MARGIN - pw
        d.text_box(SEMI, 9, px + 26, sub_y, pw - 52, 26, CENTRE, DARK, "%d / %d" % (p + 1, np))
        d.text_box(BOLD, 10.5, px, sub_y - 2, 26, 28, CENTRE, BLACK if p > 0 else LIGHT, "‹")
        d.text_box(BOLD, 10.5, px + pw - 26, sub_y - 2, 26, 28, CENTRE, BLACK if p + 1 < np else LIGHT, "›")
        if p > 0: d.hot_shape(HOT_PAGE_PREV, px - 10, sub_y - 8, pw / 2 + 10, 40, px, sub_y - 2, 34, 28, 8)
        if p + 1 < np: d.hot_shape(HOT_PAGE_NEXT, px + pw / 2, sub_y - 8, pw / 2 + 10, 40, px + pw - 34, sub_y - 2, 34, 28, 8)

    def point_h(self, p: dict, w: float, pt: float) -> float:
        a = self.app
        return 22.0 + a.text_lines(SANS, pt, w - 46, str(p.get("text") or "")) * a.line_h(SANS, pt) + 18.0

    def draw_point(self, d: Draw, k: int, p: dict, x: float, y: float, w: float, pt: float, on: bool = False) -> None:
        """Bottom line K (from 0) under who says it; ON: the one being said, its number filled and a bar beside it."""
        d.round_rect(x, y + 2, 32, 32, 16, BLACK if on else WHITE)
        d.round_frame(x, y + 2, 32, 32, 16, 2, BLACK)
        d.text_box(BOLD, 9.5, x, y + 2, 32, 32, CENTRE, WHITE if on else BLACK, "%d" % (k + 1))
        if on: d.fill_rect(x + 14, y + 40, 4, max(0.0, self.point_h(p, w, pt) - 58.0), BLACK)
        d.text_box(SEMI, 7.5, x + 46, y, w - 46, 20, LEFT, GRAY,
                   "THE AUTHOR ARGUES" if p.get("stance") == "argues" else "THE BOOK REPORTS")
        d.text_wrap(SANS, pt, x + 46, y + 22, w - 46, 0, 0, LEFT, BLACK, str(p.get("text") or ""))

    def draw_points(self, d: Draw, pts: "list[dict]", x: float, y: float, w: float, bottom: float, pt: float = 10.5) -> None:
        """Bottom lines as a numbered list on a card, the type shrunk until they fit above BOTTOM."""
        while pt > 8.0 and y + sum(self.point_h(p, w, pt) for p in pts) > bottom: pt -= 0.5
        for k, p in enumerate(pts):
            h = self.point_h(p, w, pt)
            if y + h > bottom + 4: break
            self.draw_point(d, k, p, x, y, w, pt)
            y += h

    def draw_listed(self, d: Draw, s: dict, y: float, bottom: float) -> int:
        """A lesson's bottom lines or its cast, as a list in as many pages as its rows take: the row being said is
        marked and its page shown. Returns the pages."""
        a = self.app
        if self.asking:   # (a recap: the question alone, the rows held back while the listener brings them to mind)
            d.text_wrap(BOLD, 14, MARGIN, y + 60, W, 0, 0, LEFT, BLACK, str(s.get("ask") or ""))
            return 1
        at = self.listed_at(s)
        lead = str(s.get("lead") or "")
        pts = s.get("points")
        rows = pts or s.get("cast") or []
        pt = min(12.0, a.text_prefs()["pt"])
        nw = 0.0
        heads = [0.0] * len(rows)          # (the room over a row for "BACK FROM EARLIER")
        if pts:
            hs = [self.point_h(p, W, pt) for p in pts]
        else:
            nw = min(280.0, max([a.text_w(BOLD, 11.5, str(c.get("name") or "")) for c in rows] + [120.0]) + 22.0)
            hs = [max(40.0, min(3, a.text_lines(SANS, 10.5, W - nw - 14, str(c.get("role") or ""))) * a.line_h(SANS, 10.5) + 14.0)
                  for c in rows]
            for k, c in enumerate(rows):
                if c.get("tag") == "back" and (k == 0 or rows[k - 1].get("tag") != "back"): heads[k] = 38.0
        lead_h = (min(6, a.text_lines(SANS, 9.5, W, lead)) * a.line_h(SANS, 9.5) + 16.0) if lead else 0.0
        pages: "list[list[int]]" = [[]]
        used = lead_h
        for k, h in enumerate(hs):
            if pages[-1] and y + used + heads[k] + h > bottom:
                pages.append([]); used = 0.0
            pages[-1].append(k); used += heads[k] + h
        if at >= 0: self.page = next((i for i, pg in enumerate(pages) if at in pg), self.page)
        self.page = max(0, min(self.page, len(pages) - 1))
        if lead and self.page == 0:
            y = d.text_wrap(SANS, 9.5, MARGIN, y, W, 6, 0, LEFT, DARK, lead) + 16.0
        for k in pages[self.page]:
            if pts:
                self.draw_point(d, k, pts[k], MARGIN, y, W, pt, k == at)
            else:
                c = rows[k]
                if heads[k]:
                    d.text_box(SEMI, 8.0, MARGIN, y + 8, W, 24, LEFT, GRAY, "BACK FROM EARLIER")
                    y += heads[k]
                if k == at: d.fill_rect(MARGIN, y + 4, 5, hs[k] - 12, BLACK)
                d.text_box(BOLD, 11.5, MARGIN + 16, y + 5, nw - 16, 34, LEFT, BLACK, str(c.get("name") or ""))
                d.text_wrap(SANS, 10.5, MARGIN + nw + 14, y + 3, W - nw - 14, 3, 0, LEFT, DARK, str(c.get("role") or ""))
                d.hline(MARGIN + 16, DW - MARGIN, y + hs[k] - 3, 1.0, LIGHT)
            y += hs[k]
        return len(pages)

    def draw_lines_card(self, d: Draw) -> None:
        """The lesson's bottom lines over the lesson (a tap anywhere closes it)."""
        pts = self.art.get("bottom_lines") or []
        cx, cw = MARGIN - 8.0, W + 16.0
        cy, ch = HEADER_H + 70.0, DH - HEADER_H - 70.0 - 150.0
        d.round_rect(cx, cy, cw, ch, 24, WHITE)
        d.round_frame(cx, cy, cw, ch, 24, 3, BLACK)
        d.text_box(BOLD, 13, cx + 28, cy + 18, cw - 56, 36, LEFT, BLACK, "The bottom lines")
        self.draw_points(d, pts, cx + 28, cy + 70, cw - 56, cy + ch - 20)

    def draw_scene_box(self, d: Draw, s: dict, y: float, compact: bool = False) -> float:
        """Draw inline `scene.py` vector diagram box (tappable to zoom full-screen) and return next Y."""
        sh = 204.0 if compact else 276.0
        d.round_rect(MARGIN, y, W, sh, 16, WHITE)
        d.round_frame(MARGIN, y, W, sh, 16, 2, BLACK)
        if self.scene_frame is not None:
            import visuals
            visuals.draw_scene_frame(d, self.scene_frame, (MARGIN + 14, y + 10, W - 28, sh - 20))
            zlbl = "Zoom"
            zw = self.app.text_w(SEMI, 7.5, zlbl) + 18.0
            zx, zy = DW - MARGIN - zw - 8.0, y + sh - 30.0
            d.round_rect(zx, zy, zw, 22, 11, WHITE)
            d.round_frame(zx, zy, zw, 22, 11, 1.2, GRAY)
            d.text_box(SEMI, 7.5, zx, zy, zw, 22, CENTRE, DARK, zlbl)
            d.hot_shape(HOT_SCENE_ZOOM, MARGIN, y, W, sh, MARGIN, y, W, sh, 16)
        elif self.scene_loading:
            d.text_box(SANS, 9.5, MARGIN, y, W, sh, CENTRE, GRAY, "Drawing diagram…")
        else:
            d.text_box(SANS, 9.0, MARGIN + 16, y, W - 32, sh, CENTRE, GRAY, self.scene_err or "Diagram")
        y += sh + 6.0
        cap = (s.get("scene_caption") or "").strip()
        if cap:
            y = d.text_wrap(SANS, 8.2, MARGIN + 4, y, W - 8, 2, 0, LEFT, GRAY, cap) + 8.0
        else:
            y += 6.0
        return y

    def draw_worked_example(self, d: Draw, s: dict, y: float, bot: float, sub_y: float) -> int:
        """Render a Sweller worked-example card stack with optional faded completion step (returns page count)."""
        we = s["worked_example"]
        mode = self.app.mode_of(self.shelf_key)
        fade_at = self.active_fade_at(s)
        eyebrow = "WORKED EXAMPLE" if fade_at is None else "FADED WORKED EXAMPLE"
        bw = self.app.text_w(BOLD, 7.5, eyebrow) + 20.0
        d.round_rect(MARGIN, y, bw, 24, 12, BLACK)
        d.text_box(BOLD, 7.5, MARGIN, y, bw, 24, CENTRE, WHITE, eyebrow)
        tit = (we.get("title") or "").strip()
        if tit:
            d.text_box(SEMI, 8.5, MARGIN + bw + 10, y, W - bw - 10, 24, LEFT, DARK, tit)
        y += 30.0
        prob = (we.get("problem") or "").strip()
        if prob:
            y = d.text_wrap(BOLD, 9.8, MARGIN, y, W, 3, 0, LEFT, BLACK, prob) + 10.0

        steps = we.get("steps") or []
        m_pt, w_pt = 9.2, 8.5
        mlh, wlh = self.app.line_h(BOLD, m_pt), self.app.line_h(SANS, w_pt)
        tx = MARGIN + 40.0
        tw = W - 44.0
        avail = max(90.0, bot - y)

        # Build visual row items (stopping at the first faded step) and greedily paginate across avail height
        rows: "list[tuple[bool, int, dict, float]]" = []
        for idx, st in enumerate(steps, 1):
            if fade_at is not None and idx >= fade_at:
                rows.append((True, idx, st, 82.0))
                break
            math_s = str(st.get("math") or "").strip()
            why_s = str(st.get("why") or "").strip()
            mn = min(2, self.app.text_lines(BOLD, m_pt, tw, math_s)) if math_s else 0
            wn = min(3, self.app.text_lines(SANS, w_pt, tw, why_s)) if why_s else 0
            rh = max(36.0, mn * mlh + wn * wlh + 14.0)
            rows.append((False, idx, st, rh))

        we_pages: "list[list[tuple[bool, int, dict, float]]]" = [[]]
        cur_h = 0.0
        for item in rows:
            if we_pages[-1] and cur_h + item[3] > avail:
                we_pages.append([])
                cur_h = 0.0
            we_pages[-1].append(item)
            cur_h += item[3]

        np = len(we_pages)
        self.we_npages = np
        p = max(0, min(self.page, np - 1))
        self.page = p
        if np > 1:
            pw = 126.0
            px = DW - MARGIN - pw
            d.text_box(SEMI, 9, px + 26, sub_y, pw - 52, 26, CENTRE, DARK, "%d / %d" % (p + 1, np))
            d.text_box(BOLD, 10.5, px, sub_y - 2, 26, 28, CENTRE, BLACK if p > 0 else LIGHT, "‹")
            d.text_box(BOLD, 10.5, px + pw - 26, sub_y - 2, 26, 28, CENTRE, BLACK if p + 1 < np else LIGHT, "›")
            if p > 0: d.hot_shape(HOT_PAGE_PREV, px - 10, sub_y - 8, pw / 2 + 10, 40, px, sub_y - 2, 34, 28, 8)
            if p + 1 < np: d.hot_shape(HOT_PAGE_NEXT, px + pw / 2, sub_y - 8, pw / 2 + 10, 40, px + pw - 34, sub_y - 2, 34, 28, 8)

        page_rows = we_pages[p]
        for k, (is_faded, idx, st, rh) in enumerate(page_rows):
            if is_faded:
                fh = 76.0
                d.round_rect(MARGIN, y, W, fh, 14, PALE)
                d.round_frame(MARGIN, y, W, fh, 14, 2, BLACK)
                d.round_rect(MARGIN + 12, y + 14, 28, 28, 14, BLACK)
                d.text_box(BOLD, 8.5, MARGIN + 12, y + 14, 28, 28, CENTRE, WHITE, "%d" % idx)
                can_rev = (mode != "mastery")
                rw = 110.0 if can_rev else 0.0
                d.text_box(BOLD, 9.2, MARGIN + 48, y + 10, W - 62 - rw, 26, LEFT, BLACK,
                           "Your turn — complete %s" % (st.get("label") or ("Step %d" % idx)))
                sub_msg = ("Hold glyph below or tap ⏭ to answer aloud"
                           if s.get("think") else "Hold glyph below to explain this step aloud")
                d.text_box(SANS, 8.2, MARGIN + 48, y + 38, W - 62 - rw, 24, LEFT, DARK, sub_msg)
                if can_rev:
                    rx = DW - MARGIN - rw - 10.0
                    d.round_rect(rx, y + 18, rw, 40, 20, WHITE)
                    d.round_frame(rx, y + 18, rw, 40, 20, 1.8, BLACK)
                    d.text_box(SEMI, 8.2, rx, y + 18, rw, 40, CENTRE, BLACK, "Reveal")
                    d.hot_shape(HOT_WE_REVEAL, rx - 4, y + 10, rw + 8, 56, rx, y + 18, rw, 40, 20)
                y += fh + 8.0
                break
            math_s = str(st.get("math") or "").strip()
            why_s = str(st.get("why") or "").strip()
            d.round_rect(MARGIN, y + 2, 28, 28, 14, BLACK)
            d.text_box(BOLD, 8.5, MARGIN, y + 2, 28, 28, CENTRE, WHITE, "%d" % idx)
            cy = y
            if math_s:
                cy = d.text_wrap(BOLD, m_pt, tx, cy, tw, 2, 0, LEFT, BLACK, math_s) + 2.0
            if why_s:
                cy = d.text_wrap(SANS, w_pt, tx, cy, tw, 3, 0, LEFT, DARK, why_s) + 4.0
            y = max(y + 34.0, cy + 4.0)
            if k + 1 < len(page_rows) and y + 4 < bot:
                d.hline(tx, DW - MARGIN, y - 3, 1.0, LIGHT)
        return np

    def cite(self, s: dict) -> str:
        src = self.art.get("sources", {}).get(s.get("source", ""), {})
        return ", ".join(x for x in (src.get("by", ""), src.get("short") or src.get("title", ""), s.get("cite", "")) if x)

    def _draw_card_glyph(self, d: Draw, prompt: str) -> None:
        """Draw the shared bottom pause card frame, status prompt, and full-width Voice Microphone Glyph."""
        d.round_rect(MARGIN, CARD_Y, W, CARD_H, 24, WHITE)
        d.round_frame(MARGIN, CARD_Y, W, CARD_H, 24, 3, BLACK)
        if self.mic_note: msg = self.mic_note
        elif self.mic == "starting": msg = "Wait for the beep…"
        elif self.mic == "listening": msg = "Listening… let go to send"
        elif self.mic == "hearing": msg = "Hearing you…"
        else: msg = prompt
        d.text_box(SEMI, 9.0, MARGIN + 24, CARD_Y + 14, W - 48, 28, CENTRE, DARK, msg)
        active = self.held or self.mic in ("starting", "listening")
        d.round_rect(PAU_GLYPH_X, PAU_GLYPH_Y, PAU_GLYPH_W, PAU_GLYPH_H, 22, WHITE)
        d.round_frame(PAU_GLYPH_X, PAU_GLYPH_Y, PAU_GLYPH_W, PAU_GLYPH_H, 22, 7 if active else 3, BLACK)
        d.vglyph(PAU_GLYPH_X + 12, PAU_GLYPH_Y + 12, 3, PAU_GLYPH_COLS)

    def draw_quote_card(self, d: Draw, s: dict) -> None:
        """Quote understanding card covering the bottom dock (NEVER covers the quote)."""
        if self.state == "plain": prompt = "Saying it in plain words…"
        elif self.state == "again": prompt = "Reading the quote again…"
        else: prompt = "Hold glyph to say it in your own words or ask"
        self._draw_card_glyph(d, prompt)
        by = CARD_Y + 168.0
        bw = (W - 48.0 - 16.0) / 2.0
        busy = self.state != "quote_pause"
        if s.get("plain") and not self.shown_plain:
            d.small_button(HOT_PLAIN, MARGIN + 24, by, bw, 64, "Saying it…" if self.state == "plain" else "Another way")
        elif s.get("plain") and self.shown_plain:
            d.small_button(HOT_AGAIN, MARGIN + 24, by, bw, 64, "Original quote")
        else:
            d.small_button(HOT_AGAIN, MARGIN + 24, by, bw, 64, "Saying it…" if self.state == "again" else "Hear again")
        d.small_button(HOT_GO, MARGIN + 24 + bw + 16, by, bw, 64, "Continue", 0 if busy else 1)

    def draw_think_body(self, d: Draw, s: dict, y: float, bottom: float = CARD_Y - 14.0) -> None:
        """A pause's question, with its hint once asked for and its answer once given (BOTTOM: where the body ends:
        above the pause card, or above the dock when the lesson is only listened to)."""
        kind = s.get("kind", "")
        badge = PAUSE_TITLE.get(kind, "Thinking pause")
        bw = self.app.text_w(SEMI, 9, badge) + 28.0
        d.round_rect(MARGIN, y + 6, bw, 34, 17, BLACK)
        d.text_box(SEMI, 9, MARGIN, y + 6, bw, 34, CENTRE, WHITE, badge)
        q_txt = self.think_text(s)
        # Scale down gracefully if a long question + revealed hint need more room
        q_pt = 13.0
        if self.shown_hint and s.get("hint"):
            q_h = self.app.text_lines(BOLD, q_pt, W, q_txt) * self.app.line_h(BOLD, q_pt)
            h_h = self.app.text_lines(SANS, 9.5, W - 36, "Hint: " + s["hint"]) * self.app.line_h(SANS, 9.5) + 28.0
            if (y + 54 + q_h + 16 + h_h) > CARD_Y - 14:
                q_pt = 11.2
        y = d.text_wrap(BOLD, q_pt, MARGIN, y + 54, W, 0, 0, LEFT, BLACK, q_txt) + 16.0
        if self.shown_answer and s.get("answer"):
            d.hline(MARGIN, MARGIN + 72, y + 4, 2.5, BLACK)
            y = d.text_wrap(SANS, 11.0, MARGIN, y + 20, W, max(2, int((bottom - y - 24) // self.app.line_h(SANS, 11.0))), 0, LEFT, BLACK, s["answer"]) + 12.0
            return
        if self.shown_hint and s.get("hint"):
            h_txt = "Hint: " + s["hint"]
            h_pt = 9.5
            avail = max(60.0, CARD_Y - 14.0 - y)
            max_l = max(2, int((avail - 24.0) // self.app.line_h(SANS, h_pt)))
            hn = min(max_l, self.app.text_lines(SANS, h_pt, W - 36, h_txt))
            hh = min(avail, hn * self.app.line_h(SANS, h_pt) + 24.0)
            d.round_rect(MARGIN, y, W, hh, 14, WHITE)
            d.round_frame(MARGIN, y, W, hh, 14, 2, BLACK)
            d.text_wrap(SANS, h_pt, MARGIN + 18, y + 12, W - 36, max_l, 0, LEFT, DARK, h_txt)
            y += hh + 12.0
        need_check = (self.app.mode_of(self.shelf_key) == "mastery" and kind in ("check", "apply", "faded") and self.i not in self.answered_steps)
        chk = self.app.check_of(self.art["id"], self.i)
        if chk.get("fragile") and y + 28 < CARD_Y - 8:
            d.text_box(SEMI, 9, MARGIN, y, W, 28, LEFT, DARK, "Explained · added to your spaced review deck")
        elif need_check and y + 28 < CARD_Y - 8:
            d.text_box(SEMI, 9, MARGIN, y, W, 28, LEFT, DARK, "Mastery check · answer aloud to pass this gate")

    def draw_think_card(self, d: Draw, s: dict) -> None:
        """Thinking Pause bottom card covering the bottom dock: Voice Glyph + [Hint/Hear again] + [Skip/Continue]."""
        answered = self.i in self.answered_steps
        chk = self.app.check_of(self.art["id"], self.i)
        need_check = (self.app.mode_of(self.shelf_key) == "mastery" and s.get("kind") in ("check", "apply", "faded") and not answered)
        if answered and chk.get("fragile"):
            prompt = "Explained · scheduled for review · tap Continue"
        elif answered:
            prompt = "Passed · tap Continue when ready"
        elif self.shown_answer:
            prompt = "The answer · the lesson goes on after it"
        else:
            prompt = "Hold glyph to answer aloud"
        self._draw_card_glyph(d, prompt)
        by = CARD_Y + 168.0
        bw = (W - 48.0 - 16.0) / 2.0
        if s.get("hint") and not self.shown_hint:
            d.small_button(HOT_HINT, MARGIN + 24, by, bw, 64, "Hint")
        else:
            d.small_button(HOT_HEAR_PAUSE, MARGIN + 24, by, bw, 64, "Hear again")
        if answered or self.shown_answer or (s.get("answer") and not need_check):
            d.small_button(HOT_GO, MARGIN + 24 + bw + 16, by, bw, 64, "Continue", 1)
        elif need_check:
            d.small_button(HOT_GO, MARGIN + 24 + bw + 16, by, bw, 64, "Skip (no mastery)", 0)
        else:
            d.small_button(HOT_GO, MARGIN + 24 + bw + 16, by, bw, 64, "Skip", 0)

    def dock_status(self, is_pause: bool) -> str:
        if self.mic_note: return self.mic_note
        if self.mic == "starting": return "Wait for the beep…"
        if self.mic == "listening": return "Listening… let go to send"
        if self.mic == "hearing": return "Hearing you…"
        if self.audio_note: return self.audio_note
        if self.state == "waiting": return "Getting the voice ready…"
        if self.state == "asked": return "The answer follows" if not self.shown_answer else "Hold glyph anytime to ask"
        if self.state == "quote_pause": return "Paused on quote · tap ⏭ for next"
        if self.state == "held": return "Paused · hold the glyph anytime to ask"
        if self.why: return "%s · tap ▶ to retry" % self.why
        if is_pause: return "Hold glyph to answer aloud"
        return "Hold glyph anytime to ask"

    def book_pids(self) -> "list[str]":
        """The book's paragraphs the step on screen stands on ([] when the book isn't on the slate, or not read yet)."""
        b = self.book
        if b is None or not b.ready or b.err or not (0 <= self.i < len(self.st)): return []
        out: "list[str]" = []
        for k in range(self.i, min(len(self.st), max(self.i, self.run_end) + 1)):   # (the block on screen: one step, or a run of them)
            out += [p for p in b.step_pids(self.st[k]) if p not in out]
        return out

    def draw_dock(self, d: Draw, is_pause: bool) -> None:
        # Clean status line above dock (mentions swipe when multi-page, unless showing an active audio/mic status)
        st_txt = self.dock_status(is_pause)
        emph = bool(self.audio_note or self.why) and not self.mic_note and self.mic == "idle"
        if self.npages() > 1 and not self.mic_note and self.mic == "idle" and not emph:
            st_txt = "Swipe ‹ › for pages · " + st_txt
        lw = 0.0
        if self.book_pids():   # (Read Along, at what this step condenses or passes over)
            lbl = "In the book ›"
            lw = self.app.text_w(SEMI, 8.5, lbl) + 24.0
            lx = DW - MARGIN - lw
            d.round_frame(lx, STATUS_Y - 4, lw, 32, 16, 1.5, GRAY)
            d.text_box(SEMI, 8.5, lx, STATUS_Y - 4, lw, 32, CENTRE, DARK, lbl)
            d.hot_shape(HOT_IN_BOOK, lx - 6, STATUS_Y - 12, lw + 12, 46, lx, STATUS_Y - 4, lw, 32, 16)
        d.text_box(SEMI if emph else SANS, 8.5, MARGIN, STATUS_Y, W - lw - (10 if lw else 0), 28, LEFT, DARK if emph else GRAY, st_txt)

        # Left: Always-present Visual Microphone Glyph (press & hold anytime!)
        active = self.held or self.mic in ("starting", "listening")
        d.round_rect(GLYPH_X, DOCK_Y, GLYPH_W, DOCK_H, 24, WHITE)
        d.round_frame(GLYPH_X, DOCK_Y, GLYPH_W, DOCK_H, 24, 7 if active else 3, BLACK)
        d.vglyph(GLYPH_X + 12, DOCK_Y + 12, 3, GLYPH_COLS)

        # Right 1: ⏮ Previous section/block
        can_prev = (self.page > 0 or self.i > 0)
        fg_prev = BLACK if can_prev else LIGHT
        d.round_rect(PREV_X, BTN_Y, PREV_W, BTN_H, 20, WHITE)
        d.round_frame(PREV_X, BTN_Y, PREV_W, BTN_H, 20, 2.5, fg_prev)
        cx, cy = PREV_X + PREV_W / 2.0, BTN_Y + BTN_H / 2.0
        d.fill_rect(cx - 14, cy - 13, 4.5, 26, fg_prev)
        d.polygon([cx - 8, cy, cx + 13, cy - 13, cx + 13, cy + 13], fg_prev)
        if can_prev:
            d.hot_shape(HOT_PREV, PREV_X - 4, BTN_Y - 6, PREV_W + 8, BTN_H + 12, PREV_X, BTN_Y, PREV_W, BTN_H, 20)

        # Right 2: ⏸ / ▶ Play / Pause vector icon
        playing = self.state in ("playing", "waiting", "plain", "again", "asked")
        emph_play = (not playing) and self.state != "quote_pause"
        fill_bg = BLACK if emph_play else WHITE
        icon_fg = WHITE if emph_play else BLACK
        d.round_rect(PAUSE_X, BTN_Y, PAUSE_W, BTN_H, 20, fill_bg)
        d.round_frame(PAUSE_X, BTN_Y, PAUSE_W, BTN_H, 20, 2.5, BLACK)
        cx, cy = PAUSE_X + PAUSE_W / 2.0, BTN_Y + BTN_H / 2.0
        if playing:
            d.fill_rect(cx - 11, cy - 14, 7, 28, icon_fg)
            d.fill_rect(cx + 4, cy - 14, 7, 28, icon_fg)
        else:
            d.polygon([cx - 9, cy - 14, cx - 9, cy + 14, cx + 15, cy], icon_fg)
        d.hot_shape(HOT_PAUSE, PAUSE_X - 4, BTN_Y - 6, PAUSE_W + 8, BTN_H + 12, PAUSE_X, BTN_Y, PAUSE_W, BTN_H, 20)

        # Right 3: ⏭ Next section/block
        nxt_fill = BLACK if self.state in ("silent", "quote_pause") else WHITE
        nxt_fg = WHITE if self.state in ("silent", "quote_pause") else BLACK
        d.round_rect(NEXT_X, BTN_Y, NEXT_W, BTN_H, 20, nxt_fill)
        d.round_frame(NEXT_X, BTN_Y, NEXT_W, BTN_H, 20, 2.5, BLACK)
        cx, cy = NEXT_X + NEXT_W / 2.0, BTN_Y + BTN_H / 2.0
        d.polygon([cx - 13, cy - 13, cx - 13, cy + 13, cx + 8, cy], nxt_fg)
        d.fill_rect(cx + 9.5, cy - 13, 4.5, 26, nxt_fg)
        d.hot_shape(HOT_NEXT, NEXT_X - 4, BTN_Y - 6, NEXT_W + 8, BTN_H + 12, NEXT_X, BTN_Y, NEXT_W, BTN_H, 20)

    def draw_end(self, d: Draw) -> None:
        """A unit's end: a Book Overview's goes on to Lesson 01; a lesson's offers its oral exam (the thirty
        minutes': a spoken check of what stuck, and the book's longer sizes)."""
        y = HEADER_H + 28
        a = self.app
        nxt = a.next_in_edition(self.art)
        if self.is_overview or not self.art.get("socrates"):
            head = "Book overview complete" if self.is_overview else ("Finished · %s" % self.art["title"])
            d.text_box(BOLD, 14.0, MARGIN, y, W, 42, LEFT, BLACK, head)
            y += 50
            sub = ("You have the map of the whole work. Ready to dive straight into the first lesson?" if self.is_overview
                   else "Where it ended up:" if self.art.get("takeaways") else "")
            if sub: y = d.text_wrap(SANS, 9.5, MARGIN, y, W, 3, 0, LEFT, DARK, sub) + 18
            stop = DH - 224
            pt = 9.2
            lh = a.line_h(SANS, pt)
            for k, tk in enumerate(self.art.get("takeaways") or [], 1):
                if y + lh * 2 > stop: break
                d.text_box(BOLD, pt, MARGIN, y, 30, lh, LEFT, BLACK, "%d." % k)
                y = d.text_wrap(SANS, pt, MARGIN + 34, y, W - 34, 3, 0, LEFT, BLACK, str(tk)) + 12
            if nxt:
                d.button(HOT_NEXT_ART, MARGIN, DH - 214, W, 82,
                         "Start Lesson 01 ›" if self.is_overview else "Next: %s ›" % nxt["title"][:32], 1)
            d.small_button(HOT_RESTART, MARGIN, DH - 114, W, 70, "Hear again")
            return
        quick = self.is_quick
        d.text_box(BOLD, 14.5, MARGIN, y, W, 42, LEFT, BLACK, "That is the book" if quick else "Socrates would like a word")
        y = d.text_wrap(SANS, 9.5, MARGIN, y + 48, W, 0, 0, LEFT, DARK,
                        "If you like, say back what stuck. Four questions, answered aloud, and Socrates tells you what held."
                        if quick else
                        "In Debate, defend what you learned: he'll probe until you find what you can explain clearly.") + 18
        stop = DH - (310 if quick else 224)
        pt = 9.0
        lh = a.line_h(SANS, pt)
        for k, q in enumerate(self.art.get("socrates", [])):
            lines_needed = a.text_lines(SANS, pt, W - 38, q["ask"])
            if y + lines_needed * lh > stop:
                avail = max(1, int((stop - y) // lh))
                if avail <= 0: break
                d.text_box(BOLD, pt, MARGIN, y, 34, lh, LEFT, BLACK, "%d." % (k + 1))
                d.text_wrap(SANS, pt, MARGIN + 38, y, W - 38, avail, 0, LEFT, BLACK, q["ask"])
                break
            d.text_box(BOLD, pt, MARGIN, y, 34, lh, LEFT, BLACK, "%d." % (k + 1))
            y = d.text_wrap(SANS, pt, MARGIN + 38, y, W - 38, 0, 0, LEFT, BLACK, q["ask"]) + 12
        if quick:
            d.button(HOT_TEACH, MARGIN, DH - 300, W, 82, "Check what stuck", 1)
            d.small_button(HOT_SIZES, MARGIN, DH - 204, W, 70, "Want more of this book? ›")
            d.small_button(HOT_RESTART, MARGIN, DH - 114, W, 70, "Hear it again")
        else:
            d.button(HOT_TEACH, MARGIN, DH - 214, W, 82, "Defend it in an oral exam", 1)
            d.small_button(HOT_RESTART, MARGIN, DH - 114, W, 70, "Hear the lesson again")

    # ---- navigation & events (including swipe left/right page turns!) ----

    def event(self, e: Ev) -> None:
        """Allow left/right swipes to turn pages inside multi-page sections without popping the screen."""
        if e.type == "swipe" and not self.tts_card and not self.mode_card and not self.lines_card and self.state != "end":
            if e.dir == "l": self.turn_page(1); return
            if e.dir == "r": self.turn_page(-1); return
        super().event(e)

    def turn_page(self, delta: int) -> None:
        """Turn pages within a multi-page section (via swipe or ‹ › page indicator)."""
        np = self.npages()
        target = self.page + delta
        if 0 <= target < np:
            self.hush()
            self.page = target
            if self.state == "playing": self.state = "held"; self.replay = True
            self.app.redraw(RD_FAST)
        elif delta > 0:
            self.step_next()
        elif delta < 0:
            self.step_prev()

    def step_prev(self) -> None:
        if self.state == "think_pause" and (self.st[self.i].get("quote") or self.st[self.i].get("worked_example") or self.st[self.i].get("say")):
            self.go(self.i, force_silent=(self.state == "silent"))
            return
        if self.page > 0:
            self.turn_page(-1); return
        if self.i <= 0: return
        # Jump cleanly to the start of the previous block / section
        k = self.i - 1
        part = self.st[k]["part"]
        if self._is_plain_say(self.st[k]):
            while k > 0 and self.st[k - 1]["part"] == part and self._is_plain_say(self.st[k - 1]):
                k -= 1
        self.go(k, force_silent=(self.state == "silent"))

    def step_next(self) -> None:
        if self.state != "think_pause" and self.page + 1 < self.npages():
            self.turn_page(1); return
        s = self.st[self.run_end]
        if self.state == "think_pause":
            self.hush(); self.go(self.run_end + 1)
        elif self.should_pause(s):
            self.enter_think_pause(self.run_end)
        else:
            self.go(self.run_end + 1, force_silent=(self.state == "silent"))

    def other(self, e: Ev) -> None:
        if e.type == "book_err":
            msg = str((getattr(e, "data", None) or {}).get("msg") or "Could not open book in Read Along")
            self.app.toast(msg)

    def resume(self) -> None:
        self.app.file_inbox()
        self.sync_voice()
        self.app.redraw(RD_FLASH)

    def tap(self, hot: int, e: Ev) -> None:
        if self.lines_card:
            self.lines_card = False
            self.app.redraw(RD_FAST); return
        if self.mode_card:
            if HOT_MODE_PICK0 <= hot < HOT_MODE_PICK0 + len(MODES):
                m = MODES[hot - HOT_MODE_PICK0]
                self.app.set_mode(self.shelf_key, m)
                self.app.logm("lesson: mode %s" % m)
                self.mode_card = False
                # Turned to Listen while stopped at a pause: the lesson goes on from it (asked and answered)
                if self.state == "think_pause" and not self.should_pause(self.st[self.i]):
                    self.hush(); self.go(self.i); return
                self.app.redraw(RD_FAST); return
            self.mode_card = False
            self.app.redraw(RD_FAST); return
        if self.aa_card:
            t = self.app.text_prefs()
            sizes = kit.ART_SIZES
            idx = min(range(len(sizes)), key=lambda k: abs(sizes[k] - t["pt"]))
            if hot == HOT_AA_SMALLER and idx > 0:
                self.app.set_text_prefs(pt=sizes[idx - 1]); self.layout_key = None; self.app.redraw(RD_FAST); return
            if hot == HOT_AA_LARGER and idx + 1 < len(sizes):
                self.app.set_text_prefs(pt=sizes[idx + 1]); self.layout_key = None; self.app.redraw(RD_FAST); return
            if HOT_AA_FONT0 <= hot < HOT_AA_FONT0 + 2:
                self.app.set_text_prefs(serif=hot - HOT_AA_FONT0); self.layout_key = None; self.app.redraw(RD_FAST); return
            if HOT_AA_SPC0 <= hot < HOT_AA_SPC0 + 3:
                self.app.set_text_prefs(spacing=hot - HOT_AA_SPC0); self.layout_key = None; self.app.redraw(RD_FAST); return
            if hot == HOT_AA_CARD:
                return
            self.aa_card = False
            self.app.redraw(RD_FAST); return
        if self.tts_card:
            if kit.voice_card_tap(self.app, hot, self.voice_changed):
                self.app.redraw(RD_FAST); return
            self.tts_card = False
            self.app.redraw(RD_FAST); return
        if hot == HOT_READ_ASSIGN:
            ra = reading_assignment_of(self.art)
            if ra:
                self.app.logm("overview: open Read Along -> %s (%s)" % (ra["book_file"] or book_title_of(self.art), ra["covers"]))
                self.app.open_book(
                    file=ra["book_file"],
                    title=book_title_of(self.art),
                    quote=ra["start_quote"],
                    chapter=ra["chapter_title"],
                )
            return
        if hot == HOT_LESSON_MODE:
            self.mode_card = True; self.app.redraw(RD_FAST); return
        if hot == HOT_IN_BOOK:
            pids = self.book_pids()
            if pids:
                if self.state in ("playing", "waiting", "plain", "again", "asked"):
                    self.hush(); self.state, self.replay = "held", True
                made = self.art.get("made") or {}
                self.app.logm("lesson: Read Along at %s" % pids[0])
                self.app.open_book(file=str(made.get("from") or ""), title=book_title_of(self.art),
                                   quote=" ".join(self.book.text(pids[0]).split())[:160], chapter=self.book.chapter_title(pids[0]))
                self.app.redraw(RD_FAST)
            return
        if hot == HOT_LINES:
            self.lines_card = True
            self.app.logm("lesson: the bottom lines")
            self.app.redraw(RD_FAST); return
        if hot == HOT_TTS:
            self.tts_card = True; self.app.redraw(RD_FAST); return
        if hot == HOT_AA:
            self.aa_card = True; self.app.redraw(RD_FAST); return
        if hot == HOT_PAUSE:
            if self.state == "asked":   # (between a question and its answer: ▶ asks it again)
                self.hush(); self.state, self.replay = "held", True; self.app.redraw(RD_FAST)
            elif self.state in ("playing", "waiting", "plain", "again"):
                self.app.play_pause(); self.state = "held"; self.app.redraw(RD_FAST)
            elif self.state == "held":
                if self.replay:
                    self.replay = False; self.go(self.i, resume=True)
                else:
                    self.app.play_resume(); self.state = "playing"; self.app.redraw(RD_FAST)
            elif self.state == "quote_pause":
                self.toggle_quote_plain("plain" if self.shown_plain else "again")
            elif self.state == "silent":
                self.clear_voice_errors(); self.go(self.i, resume=True)
            return
        if hot == HOT_PREV: self.step_prev(); return
        if hot == HOT_NEXT: self.step_next(); return
        if hot == HOT_PAGE_PREV: self.turn_page(-1); return
        if hot == HOT_PAGE_NEXT: self.turn_page(1); return
        if hot == HOT_SCENE_ZOOM and self.scene_frame is not None and self.i < len(self.st):
            s = self.st[self.i]
            self.app.push(_scene_zoom_screen(), s.get("part_title", "Diagram"), self.scene_frame, s.get("scene_caption", ""))
            return
        if hot == HOT_WE_REVEAL and self.i < len(self.st):
            self.we_revealed = True
            self.app.redraw(RD_FAST); return
        if hot == HOT_GO and self.state == "think_pause":
            s = self.st[self.i]
            bypassed = (self.app.mode_of(self.shelf_key) == "mastery"
                        and s.get("kind") in ("check", "apply", "faded")
                        and self.i not in self.answered_steps)
            if bypassed:
                self.app.mark_skipped(self.art["id"], self.i)
                self.app.toast("Skipped · a skipped check earns nothing")
                self.app.logm("step %d: mastery check skipped -> %d" % (self.i, self.run_end + 1))
            elif (s.get("answer") and not self.shown_answer and self.i not in self.answered_steps
                  and not (self.app.preview or self.why)):
                self.say_answer(self.i); return
            else:
                self.app.logm("step %d: pause continue/skip -> %d" % (self.i, self.run_end + 1))
            self.hush(); self.go(self.run_end + 1); return
        if hot == HOT_PLAIN and self.i < len(self.st) and self.st[self.i].get("plain"):
            self.toggle_quote_plain("plain"); return
        if hot == HOT_AGAIN and self.i < len(self.st) and self.st[self.i].get("quote"):
            self.toggle_quote_plain("again"); return
        if hot == HOT_HINT and self.state == "think_pause":
            self.shown_hint = True
            self.app.redraw(RD_FAST)
            hint = self.st[self.i].get("hint") or ""
            if hint:
                self.hush()
                self.speak_pause_text(hint)
            return
        if hot == HOT_HEAR_PAUSE and self.state == "think_pause":
            self.hush(); self.speak_pause_question(self.st[self.i]); return
        if hot == HOT_TEACH and self.state == "end": self.app.teach(self.art); return
        if hot == HOT_NEXT_ART and self.state == "end":
            nxt = self.app.next_in_edition(self.art)
            if nxt: self.switch_artifact(nxt)
            return
        if hot == HOT_SIZES and self.state == "end":
            shelf = next((x for x in self.app.shelves() if x.get("key") == self.shelf_key), None)
            if shelf: SizesSheet.over(self.app, shelf, edition_of(self.art), lambda ed: self.app.open_size(shelf, ed))
            return
        if hot == HOT_RESTART and self.state == "end":
            self.clear_voice_errors(); self.app.redraw(RD_FLASH); self.go(0); return

    def other(self, e: Ev) -> None:
        if self.tts_card or self.aa_card or self.mode_card or self.lines_card or self.state == "end": return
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


# ---- Screen 5: FSRS Spaced Review & Screen 6: Universal Timeline ----

class ReviewScreen(kit.KitScreen):
    """Hands-free FSRS spaced-retrieval session: distinct voice speaks the recall prompt; reveal answer and rate
    Again / Hard / Good / Easy with deterministic FSRS intervals."""
    name = "academy_review"
    app: "AcademyApp"

    def __init__(self, app: "AcademyApp") -> None:
        super().__init__(app)
        import voiceover
        self.queue = app.deck.due_cards()
        self.shown = False
        self.vo = voiceover.VoiceOver(app, PAUSE_VOICE_PRIMARY)
        self.gen = 0

    def enter(self) -> None:
        self.speak_current()

    def leave(self) -> None:
        self.gen += 1
        self.vo.stop()

    def speak_current(self) -> None:
        if not self.queue or self.app.preview: return
        q = self.queue[0]["prompt"]
        ss = sentences(q)
        if not ss: return
        self.vo.want(ss, parallel=2)
        g = self.gen

        def nxt(k: int) -> None:
            if g != self.gen or k >= len(ss): return
            if not self.vo.ready(ss[k]): self.app.after(0.25, lambda: nxt(k)); return
            if self.vo.have(ss[k]): self.vo.say(ss[k], lambda: nxt(k + 1), rate=self.app.active_rate())
        nxt(0)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Spaced review")
        if not self.queue:
            d.text_box(BOLD, 15, MARGIN, 380, W, 50, CENTRE, BLACK, "All caught up!")
            d.text_wrap(SANS, 10.5, MARGIN + 30, 444, W - 60, 0, 0, CENTRE, DARK,
                        "Your memory schedule is up to date. Finish more lessons or come back when cards are due.")
            return
        c = self.queue[0]
        y = HEADER_H + 22
        d.text_box(SEMI, 9.5, MARGIN, y, W, 28, LEFT, GRAY,
                   "%d remaining · From: %s" % (len(self.queue), c.get("art_title", "")))
        y += 42
        y = d.text_wrap(BOLD, 13, MARGIN, y, W, 6, 0, LEFT, BLACK, c["prompt"]) + 28
        if self.shown:
            d.hline(MARGIN, DW - MARGIN, y, 1.5, LIGHT)
            y += 22
            d.text_box(SEMI, 9, MARGIN, y, W, 26, LEFT, GRAY, "What a solid recall includes")
            y += 32
            d.text_wrap(SANS, 11, MARGIN, y, W, 8, 0, LEFT, DARK, c["answer"])
            # 4 deterministic FSRS rating buttons with preview intervals
            import fsrs
            by = DH - 122
            bw = (W - 3 * 12) / 4.0
            labels = [(1, "Again"), (2, "Hard"), (3, "Good"), (4, "Easy")]
            for i, (r, name) in enumerate(labels):
                _, iv = fsrs.schedule(c, r)
                bx = MARGIN + i * (bw + 12)
                primary = (r == 3)
                d.round_rect(bx, by, bw, 88, 18, BLACK if primary else WHITE)
                d.round_frame(bx, by, bw, 88, 18, 2.5, BLACK)
                d.text_box(BOLD, 10.5, bx, by + 16, bw, 30, CENTRE, WHITE if primary else BLACK, name)
                d.text_box(SANS, 8.5, bx, by + 48, bw, 24, CENTRE, WHITE if primary else GRAY, fsrs.fmt_interval(iv))
                d.hot_shape(HOT_REV_RATE1 + i, bx, by, bw, 88, bx, by, bw, 88, 18)
        else:
            d.text_wrap(SANS, 10, MARGIN, y + 10, W, 3, 0, LEFT, GRAY,
                        "Try recalling the answer in your own words before revealing it.")
            d.button(HOT_REV_SHOW, MARGIN, DH - 116, W, 84, "Show answer", 1)

    def tap(self, hot: int, e: Ev) -> None:
        if not self.queue: return
        if hot == HOT_REV_SHOW and not self.shown:
            self.shown = True; self.app.redraw(RD_FAST); return
        if self.shown and HOT_REV_RATE1 <= hot <= HOT_REV_RATE1 + 3:
            rating = (hot - HOT_REV_RATE1) + 1
            c = self.queue.pop(0)
            self.app.deck.rate(c["id"], rating)
            if c.get("art_id") and c.get("objective"):
                self.app.model.record_review(c["art_id"], c["objective"], rating)
            self.shown = False
            self.gen += 1
            self.vo.stop()
            self.app.redraw(RD_FAST)
            self.speak_current()


class PlacementScreen(kit.KitScreen):
    """ZPD Diagnostic Placement ('Already know this?'): 2 quick spoken checks to test out or jump to your edge."""
    name = "academy_placement"
    moves = True
    app: "AcademyApp"

    def __init__(self, app: "AcademyApp", art: dict, shelf_key: str = "") -> None:
        super().__init__(app)
        import learner
        art = app.full_art(art)
        self.art = art
        self.shelf_key = shelf_key or shelf_of(art)
        self.qs = learner.placement_questions(art, limit=2)
        self.idx = 0
        self.results: "list[dict]" = []
        self.state = "ask"      # ask · starting · listening · hearing · grading · feedback · done
        self.held = False
        self.note = ""
        self.feedback = ""
        self.last_verdict = ""
        self.passed = False
        self.missed_part = 0
        self.gen = 0
        self.wav = os.path.join(app.data, "placement.wav")
        vid = app.active_voice() or art.get("voice") or DEFAULT_VOICE
        self.vo = app.vo_for(pause_voice_for(vid))

    def enter(self) -> None:
        if not self.qs:
            self.app.pop(); return
        self.speak_text(self.qs[0]["question"])

    def leave(self) -> None:
        self.hush()

    def hush(self) -> None:
        self.gen += 1
        self.audio_note = ""
        self.vo.stop()
        if self.state in ("starting", "listening"):
            self.state = "ask"
            try: self.app.record_stop()
            except Exception: pass

    def speak_text(self, text: str) -> None:
        if not text or self.app.preview: return
        self.vo.clear_error()
        ss = sentences(text)
        if not ss: return
        self.vo.want(ss, parallel=2, front=True)
        g = self.gen

        def nxt(k: int) -> None:
            if g != self.gen or k >= len(ss): return
            if not self.vo.ready(ss[k]): self.app.after(0.25, lambda: nxt(k)); return
            if self.vo.have(ss[k]): self.vo.say(ss[k], lambda: nxt(k + 1), rate=self.app.active_rate())
        nxt(0)

    def _in_glyph(self, e: Ev) -> bool:
        x, y = getattr(e, "x0", e.x), getattr(e, "y0", e.y)
        return PAU_GLYPH_X <= x < PAU_GLYPH_X + PAU_GLYPH_W and PAU_GLYPH_Y <= y < PAU_GLYPH_Y + PAU_GLYPH_H

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Quick check")
        y = HEADER_H + 24.0
        if self.state == "done":
            if self.passed:
                import learner
                d.round_rect(MARGIN, y, 160, 32, 16, BLACK)
                d.text_box(BOLD, 8.5, MARGIN, y, 160, 32, CENTRE, WHITE, "MASTERED")
                y += 46
                y = d.text_wrap(BOLD, 15, MARGIN, y, W, 2, 0, LEFT, BLACK, "You already know this lesson!") + 16
                d.text_wrap(SANS, 10.5, MARGIN, y, W, 4, 0, LEFT, DARK,
                            "All %d objectives are now marked Mastered and you're cleared to move straight to the next unit."
                            % len(learner.art_objectives(self.art)))
                d.button(HOT_PL_NEXT, MARGIN, DH - 116, W, 84, "Back to course", 1)
            else:
                ptit = self.art["parts"][self.missed_part]["title"] if 0 <= self.missed_part < len(self.art["parts"]) else ""
                d.round_rect(MARGIN, y, 190, 32, 16, PALE)
                d.round_frame(MARGIN, y, 190, 32, 16, 1.5, BLACK)
                d.text_box(BOLD, 8.5, MARGIN, y, 190, 32, CENTRE, BLACK, "FOUND YOUR EDGE")
                y += 46
                y = d.text_wrap(BOLD, 14, MARGIN, y, W, 2, 0, LEFT, BLACK,
                                "Start at Part %d: %s" % (self.missed_part + 1, ptit)) + 16
                ok_n = sum(1 for r in self.results if r["verdict"] == "correct")
                d.text_wrap(SANS, 10.5, MARGIN, y, W, 4, 0, LEFT, DARK,
                            "You got %d of %d right. Everything you already nailed is credited; jump right into the part that closes the gap."
                            % (ok_n, len(self.results)))
                d.button(HOT_PL_NEXT, MARGIN, DH - 116, W, 84, "Jump to Part %d" % (self.missed_part + 1), 1)
            return

        q = self.qs[self.idx]
        d.text_box(SEMI, 9.0, MARGIN, y, W, 28, LEFT, GRAY,
                   "QUICK CHECK %d OF %d · ALREADY KNOW THIS?" % (self.idx + 1, len(self.qs)))
        y += 38
        y = d.text_wrap(BOLD, 13, MARGIN, y, W, 6, 0, LEFT, BLACK, q["question"]) + 16
        if self.state != "feedback":
            d.text_wrap(SANS, 9.5, MARGIN, y, W, 3, 0, LEFT, GRAY,
                        "Answer %s in your own words to test out of this lesson, or tap below to jump straight to what's new."
                        % ("both" if len(self.qs) == 2 else "this"))
        if self.state == "feedback" and self.feedback:
            is_ok = (self.last_verdict == "correct")
            d.round_rect(MARGIN, y, 130, 30, 15, BLACK if is_ok else PALE)
            if not is_ok: d.round_frame(MARGIN, y, 130, 30, 15, 1.5, BLACK)
            d.text_box(BOLD, 8.5, MARGIN, y, 130, 30, CENTRE, WHITE if is_ok else BLACK, "GOT IT" if is_ok else "GAP FOUND")
            y += 40
            d.text_wrap(SANS, 10.5, MARGIN, y, W, 6, 0, LEFT, DARK, self.feedback)
            lbl = "Next question ›" if self.idx + 1 < len(self.qs) else "See result ›"
            d.button(HOT_PL_NEXT, MARGIN, DH - 116, W, 84, lbl, 1)
            return

        # Bottom press-and-hold glyph card + "I don't know yet"
        d.round_rect(MARGIN, CARD_Y, W, CARD_H, 24, WHITE)
        d.round_frame(MARGIN, CARD_Y, W, CARD_H, 24, 3, BLACK)
        msg = self.note or {
            "ask": "Hold glyph to answer aloud in your own words",
            "starting": "Wait for the beep…",
            "listening": "Listening… let go to send",
            "hearing": "Hearing you…",
            "grading": "Checking your answer…",
        }.get(self.state, "")
        d.text_box(SEMI, 9.0, MARGIN + 24, CARD_Y + 14, W - 48, 28, CENTRE, DARK, msg)
        active = self.held or self.state in ("starting", "listening")
        d.round_rect(PAU_GLYPH_X, PAU_GLYPH_Y, PAU_GLYPH_W, PAU_GLYPH_H, 22, WHITE)
        d.round_frame(PAU_GLYPH_X, PAU_GLYPH_Y, PAU_GLYPH_W, PAU_GLYPH_H, 22, 7 if active else 3, BLACK)
        d.vglyph(PAU_GLYPH_X + 12, PAU_GLYPH_Y + 12, 3, PAU_GLYPH_COLS)
        d.small_button(HOT_PL_DONTKNOW, MARGIN + 24, CARD_Y + 168.0, W - 48, 64, "I don't know this yet")

    def _submit_answer(self, text: str) -> None:
        import agentkit, learner, talk
        q = self.qs[self.idx]
        self.state, self.note = "grading", ""
        self.app.redraw(RD_FAST)
        g = self.gen
        buf: "list[str]" = []
        conv = agentkit.Conversation(os.path.join(self.app.data, ".placement-tmp.jsonl"))
        conv.messages = []
        conv.user(text)

        def on(what, v):
            if g != self.gen: return
            if what == "text": buf.append(str(v or ""))
            elif what == "done":
                spoken, verdict, misc, _ = talk.parse_reply("".join(buf), "answer", "check", 1)
                self.results.append({"obj_id": q["obj_id"], "part_idx": q["part_idx"], "verdict": verdict, "misconception": misc})
                self.last_verdict = verdict
                self.feedback = spoken or ("Got it!" if verdict == "correct" else "Good to know — the lesson covers this directly.")
                self.state = "feedback"
                self.app.redraw(RD_FAST)
                self.speak_text(self.feedback)
            elif what == "err":
                self.state, self.note = "ask", "Could not reach model: %s" % v
                self.app.redraw(RD_FAST)

        agentkit.run_turn(self.app, conv, model=self.app.settings.model or "",
                          system=learner.placement_prompt(self.art, q), on=on, effort="none", max_tokens=400, think=False)

    def _finish(self) -> None:
        self.hush()
        self.passed, self.missed_part = self.app.model.record_placement(self.art, self.results)
        if self.passed:
            self.app.keep_progress(self.art["id"], len(self.art["steps"]))
        self.state = "done"
        self.app.logm("placement %s: passed=%s missed_part=%d" % (self.art["id"], self.passed, self.missed_part))
        self.app.redraw(RD_FLASH)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_PL_DONTKNOW and self.state == "ask":
            q = self.qs[self.idx]
            self.results.append({"obj_id": q["obj_id"], "part_idx": q["part_idx"], "verdict": "partial", "misconception": ""})
            self._finish(); return
        if hot == HOT_PL_NEXT:
            if self.state == "feedback":
                self.hush()
                self.idx += 1
                if self.idx >= len(self.qs):
                    self._finish(); return
                self.state, self.feedback = "ask", ""
                self.app.redraw(RD_FAST)
                self.speak_text(self.qs[self.idx]["question"])
                return
            if self.state == "done":
                self.app.pop()
                if not self.passed:
                    step0 = first_step_of_part(self.art, self.missed_part)
                    self.app.push(Lesson, self.art, step0, "", self.shelf_key)
                return

    def other(self, e: Ev) -> None:
        if self.state not in ("ask", "starting", "listening"): return
        if e.type == "down" and self._in_glyph(e) and self.state == "ask":
            self.hush()
            if HEARD:
                self.state = "hearing"; self.app.redraw(RD_FAST)
                self.app.after(0.25, lambda: self._submit_answer(HEARD.pop(0)))
                return
            m = self.app.mic()
            if m < 2:
                self.note = "Connect your Bluetooth headset to talk" if m == 1 else "No microphone connected"
                self.app.redraw(RD_FAST); return
            self.held, self.state, self.note = True, "starting", ""
            g = self.gen

            def on(what, v):
                if g != self.gen: return
                if what == "rec": self.state = "listening"; self.app.redraw(RD_FAST)
                elif what == "done":
                    if float(v or 0) < 0.5:
                        self.state, self.note = "ask", "Hold the glyph while you talk"
                        self.app.redraw(RD_FAST); return
                    self.state = "hearing"; self.app.redraw(RD_FAST)
                    self.app.transcribe(self.wav, lambda ok, text, *r: (
                        self._submit_answer(" ".join((text or "").split()))
                        if ok and (text or "").strip() else self._retry(g, text if not ok else "Didn't catch that — try again")
                    ))
                elif what == "err":
                    self.state, self.note = "ask", str(v); self.app.redraw(RD_FAST)

            self.app.record(self.wav, on, max_s=120, wave=True)
            self.app.redraw(RD_FAST)
        elif e.type == "up" and self.held:
            self.held = False
            if self.state in ("starting", "listening"):
                try: self.app.record_stop()
                except Exception: self.state = "ask"
            self.app.redraw(RD_FAST)

    def _retry(self, g: int, msg: str) -> None:
        if g != self.gen: return
        self.state, self.note = "ask", msg
        self.app.redraw(RD_FAST)


class TimelineScreen(kit.KitScreen):
    """Shared Universal Timeline (Big History's 8 thresholds): every pinned book/topic ordered chronologically."""
    name = "academy_timeline"
    app: "AcademyApp"

    def pins(self) -> "list[dict]":
        by_label: "dict[str, dict]" = {}
        for a in self.app.arts:
            pin = a.get("pin")
            if not isinstance(pin, dict) or not pin.get("year"): continue
            lab = str(pin.get("label") or book_title_of(a))
            if lab not in by_label:
                by_label[lab] = {
                    "year": int(pin["year"]),
                    "threshold": int(pin.get("threshold") or 8),
                    "label": lab,
                    "shelf_key": shelf_of(a),
                    "count": 0,
                }
            by_label[lab]["count"] += 1
        return sorted(by_label.values(), key=lambda x: (x["threshold"], x["year"], x["label"]))

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Timeline")
        pins = self.pins()
        if not pins:
            d.text_box(BOLD, 13, MARGIN, 400, W, 44, CENTRE, BLACK, "No timeline pins yet")
            return
        y = HEADER_H + 22
        last_th = None
        for idx, p in enumerate(pins):
            if y + 92 > DH - 40: break
            if p["threshold"] != last_th:
                last_th = p["threshold"]
                d.text_box(SEMI, 9, MARGIN, y, W, 28, LEFT, GRAY, THRESHOLDS.get(last_th, "Threshold %d" % last_th))
                y += 34
            # Vertical timeline spine + node
            cx = MARGIN + 56
            d.line(cx, y, cx, y + 84, 2, LIGHT)
            d.round_rect(MARGIN, y + 14, 112, 42, 21, BLACK)
            yr = "%d BCE" % abs(p["year"]) if p["year"] < 0 else str(p["year"])
            d.text_box(BOLD, 10, MARGIN, y + 14, 112, 42, CENTRE, WHITE, yr)
            d.round_frame(MARGIN + 128, y + 4, W - 128, 66, 16, 2, BLACK)
            d.text_box(BOLD, 11.5, MARGIN + 146, y + 10, W - 166, 30, LEFT, BLACK, p["label"])
            d.text_box(SANS, 8.5, MARGIN + 146, y + 40, W - 166, 24, LEFT, GRAY,
                       "%d lesson%s · tap to open" % (p["count"], "" if p["count"] == 1 else "s"))
            d.hot_shape(HOT_ITEM0 + idx, MARGIN + 128, y + 4, W - 128, 66, MARGIN + 128, y + 4, W - 128, 66, 16)
            y += 84

    def tap(self, hot: int, e: Ev) -> None:
        if hot >= HOT_ITEM0:
            pins = self.pins()
            idx = hot - HOT_ITEM0
            if 0 <= idx < len(pins):
                key = pins[idx]["shelf_key"]
                s = next((x for x in self.app.shelves() if x["key"] == key), None)
                if s: self.app.push(SeriesScreen, s)


# ---- Settings & App ----

class AcademySettings(kit.Settings):
    title = "Academy"
    pauses: bool = kit.Switch("Thinking pauses", default=True, heading="Lessons",
                              note=lambda on: "A lesson's questions are asked, in a second voice, as its engagement dial says." if on else "No questions: a lesson plays straight through.")
    voice: str = kit.VoicePick("Voice", default=DEFAULT_VOICE, default_name=DEFAULT_VOICE_NAME,
                               note="The default lecturer voice through headphones.")
    push_to_talk: bool = kit.Switch("Push to talk", default=True, heading="Talking with the teacher",
                                    note=lambda on: "Hold the glyph while you talk." if on else "Tap to start talking, tap again to send.")
    model: str = kit.ModelPick("Model", note="The teacher who answers when you ask a question.")

    def voice_id(self) -> str:
        v = self.voice
        return DEFAULT_VOICE if v in ("", "1") else "" if v == kit.NO_VOICE else v


class AcademyApp(kit.App):
    id = "academy"
    home = Home
    settings = AcademySettings
    inbox = lambda a: a.file_inbox()
    later: "list[dict]"
    arts: "list[dict]"
    progress: "dict[str, int]"
    modes: "dict[str, str]"

    def setup(self) -> None:
        self._full_arts: "dict[str, dict]" = {}
        self._shelves_cache: "list[dict] | None" = None
        self._cover_cache: "dict[str, str]" = {}
        self._builder: Any = None
        self._builds_fast: "list[dict] | None" = None
        self._deck: Any = None
        self._model: Any = None
        self._learner_last: dict = {}
        self._vos: "dict[str, Any]" = {}
        self.arts = artifact_summaries(self.data)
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
        try:
            with open(os.path.join(self.data, "learner.json"), encoding="utf-8") as f:
                raw = json.load(f)
            if isinstance(raw, dict) and isinstance(raw.get("last"), dict):
                self._learner_last = raw["last"]
        except (OSError, ValueError): pass

    @property
    def builder(self) -> Any:
        if self._builder is None:
            import builder as _b
            self._builder = _b.BuildManager(self)
            self._builds_fast = None
        return self._builder

    @property
    def deck(self) -> Any:
        if self._deck is None:
            import fsrs as _f
            self._deck = _f.ReviewDeck(self.data)
        return self._deck

    @property
    def model(self) -> Any:
        if self._model is None:
            import learner as _l
            self._model = _l.LearnerStore(self.data)
        return self._model

    @property
    def learner(self) -> dict:
        return self.model.data

    def shelves(self) -> "list[dict]":
        if self._shelves_cache is None:
            self._shelves_cache = build_shelves(self.arts)
        return self._shelves_cache

    def open_shelf(self, shelf: dict) -> None:
        """A book from the shelf: straight in when it was made at one size, else the sheet that asks which."""
        have = [ed for ed in SIZES if (shelf.get("by_style") or {}).get(ed)]
        if len(have) >= 2:
            SizesSheet.over(self, shelf, "", lambda ed: self.push(SeriesScreen, shelf, ed))
        else:
            self.push(SeriesScreen, shelf)

    def open_size(self, shelf: dict, ed: str) -> None:
        """Book SHELF at size ED, in place of whatever of that book is open (a lesson, its contents, another size)."""
        while len(self.stack) > 1 and not isinstance(self.top(), Home): self.pop()
        self.push(SeriesScreen, shelf, ed)

    def invalidate_covers(self) -> None:
        self._cover_cache.clear()

    def list_builds(self) -> "list[dict]":
        """Incomplete/plan-ready builds without forcing builder.py import during initial Home draw."""
        if self._builder is not None:
            return self._builder.list_builds()
        if self._builds_fast is not None:
            return self._builds_fast
        root = os.path.join(self.data, "builds")
        out: "list[dict]" = []
        if os.path.isdir(root):
            try:
                for ent in sorted(os.scandir(root), key=lambda e: e.name):
                    if ent.name.startswith(".") or not ent.is_dir():
                        continue
                    p = os.path.join(ent.path, "meta.json")
                    try:
                        with open(p, encoding="utf-8") as f:
                            m = json.load(f)
                        if isinstance(m, dict) and m.get("status") != "done":
                            out.append(m)
                    except (OSError, ValueError):
                        pass
            except OSError:
                pass
            out.sort(key=lambda x: -float(x.get("updated", 0)))
        self._builds_fast = out
        return out

    def due_count(self) -> int:
        if self._deck is not None:
            return len(self._deck.due_cards())
        p = os.path.join(self.data, "review.json")
        if not os.path.isfile(p):
            return 0
        try:
            with open(p, encoding="utf-8") as f:
                raw = json.load(f)
            if not isinstance(raw, dict):
                return 0
            now = time.time()
            return sum(1 for v in raw.values() if isinstance(v, dict) and float(v.get("due", 0.0)) <= now)
        except (OSError, ValueError):
            return 0

    def full_art(self, art: dict) -> dict:
        """Ensure ART has full parts/steps loaded from disk (cached in memory by artifact id)."""
        if "parts" in art and "steps" in art:
            return art
        aid = str(art.get("id") or "")
        hit = self._full_arts.get(aid)
        if hit is not None:
            return hit
        p = str(art.get("_path") or "")
        if p and os.path.isfile(p):
            try:
                with open(p, encoding="utf-8") as f:
                    full = json.load(f)
                full["steps"] = steps(full)
                full["_path"] = p
                self._full_arts[aid] = full
                return full
            except (OSError, ValueError, KeyError, TypeError) as e:
                slate.log("artifact %s: %s" % (p, e))
        return art

    def shelf_arts_of(self, art: dict) -> "list[dict]":
        nkey = norm_book_key(book_title_of(art))
        st = edition_of(art)
        out = [a for a in self.arts if edition_of(a) == st and (norm_book_key(book_title_of(a)) == nkey or shelf_of(a) == shelf_of(art))]
        out.sort(key=lambda x: (x.get("order", 99), x["id"]))
        return out

    def next_in_edition(self, art: dict) -> "dict | None":
        """The next unit of the same book at the same size, or None."""
        siblings = self.shelf_arts_of(art)
        for idx, a in enumerate(siblings):
            if a["id"] == art["id"] and idx + 1 < len(siblings):
                return siblings[idx + 1]
        return None

    def text_prefs(self) -> dict:
        """Persistent reader typography preferences for Lesson screens (pt, serif, spacing)."""
        t = self.learner.get("type") if isinstance(self.learner.get("type"), dict) else {}
        pt = float(t.get("pt", TEXT_PT)) if 8.0 <= float(t.get("pt", TEXT_PT)) <= 20.0 else TEXT_PT
        serif = 1 if int(t.get("serif", 0)) else 0
        spacing = max(0, min(2, int(t.get("spacing", 1))))
        return {"pt": pt, "serif": serif, "spacing": spacing}

    def set_text_prefs(self, pt: "float | None" = None, serif: "int | None" = None, spacing: "int | None" = None) -> None:
        cur = self.text_prefs()
        if pt is not None: cur["pt"] = float(pt)
        if serif is not None: cur["serif"] = 1 if int(serif) else 0
        if spacing is not None: cur["spacing"] = max(0, min(2, int(spacing)))
        self.learner["type"] = cur
        self.save_learner()

    def save_learner(self) -> None:
        self.model.save()

    def touch_lesson(self, art: dict, shelf_key: str, step: int) -> None:
        self.learner["last"] = {"id": art["id"], "shelf": shelf_key, "step": int(step), "at": int(time.time())}
        self.save_learner()

    def answered_of(self, aid: str) -> "set[int]":
        return set(int(x) for x in (self.learner["answered"].get(aid) or []))

    def check_of(self, aid: str, step: int) -> dict:
        m = self.learner.get("checks", {}).get(aid)
        return dict(m.get(str(step)) or {}) if isinstance(m, dict) else {}

    def exam_of(self, aid: str) -> dict:
        ex = self.learner.get("exams", {}).get(aid)
        return dict(ex) if isinstance(ex, dict) else {}

    def mark_answered(self, aid: str, step: int, outcome: "dict | None" = None) -> None:
        s = self.answered_of(aid)
        changed = False
        if step not in s:
            s.add(step)
            self.learner["answered"][aid] = sorted(s)
            changed = True
        sk = set(int(x) for x in (self.learner["skipped"].get(aid) or []))
        if step in sk:
            sk.discard(step)
            self.learner["skipped"][aid] = sorted(sk)
            changed = True
        if isinstance(outcome, dict):
            cm = self.learner["checks"].setdefault(aid, {})
            cm[str(step)] = {
                "verdict": str(outcome.get("verdict", "")),
                "attempts": int(outcome.get("attempts", 1)),
                "fragile": bool(outcome.get("fragile", False)),
                "misconception": str(outcome.get("misconception", ""))[:160],
                "at": int(time.time()),
            }
            changed = True
        if changed:
            self.save_learner()

    def mark_skipped(self, aid: str, step: int) -> None:
        sk = set(int(x) for x in (self.learner["skipped"].get(aid) or []))
        if step not in sk:
            sk.add(step)
            self.learner["skipped"][aid] = sorted(sk)
            self.save_learner()

    def status_of(self, aid: str) -> str:
        st = str(self.learner["status"].get(aid, ""))
        return st if st in STATUS_RANK else ""

    def upgrade_status(self, aid: str, level: str) -> None:
        cur = self.status_of(aid)
        if STATUS_RANK.get(level, 0) > STATUS_RANK.get(cur, 0):
            self.learner["status"][aid] = level
            self.save_learner()

    def last_in_progress(self) -> "tuple[dict, str, int] | None":
        """Return (art, shelf_key, step) for the most recently listened-to unfinished lesson, or None."""
        by_id = {a["id"]: a for a in self.arts}
        last = (self._model.data.get("last") if self._model is not None else self._learner_last) or {}
        lid = last.get("id") or ""
        if lid in by_id:
            a = by_id[lid]
            step = self.progress.get(lid, 0)
            if 0 < step < step_count(a):
                return (a, last.get("shelf") or shelf_of(a), step)
        for a in self.arts:
            step = self.progress.get(a["id"], 0)
            if 0 < step < step_count(a):
                return (a, shelf_of(a), step)
        return None

    def book_resume(self, shelf: dict, style: "str | None" = None) -> "tuple[dict, int] | None":
        """Return (art, step) for the active/most-recent in-progress lesson inside SHELF (optionally filtered by STYLE)."""
        last_id = ((self._model.data.get("last") if self._model is not None else self._learner_last) or {}).get("id") or ""
        arts = ((shelf.get("by_style") or {}).get(style) if style else shelf.get("arts")) or []
        for a in arts:
            if a["id"] == last_id:
                st = self.progress.get(a["id"], 0)
                if 0 < st < step_count(a): return (a, st)
        for a in arts:
            st = self.progress.get(a["id"], 0)
            if 0 < st < step_count(a): return (a, st)
        return None

    def reload_arts(self) -> None:
        self._full_arts.clear()
        self._shelves_cache = None
        self._cover_cache.clear()
        self.arts = artifact_summaries(self.data)
        self._dev_books_cache = None

    def has_readable_book(self, book_file: str, title: str) -> bool:
        """True if an EPUB/ebook matching BOOK_FILE or TITLE exists in the Kindle library or academy/imports/."""
        ext_ok = (".epub", ".azw3", ".mobi", ".kfx")
        bf = os.path.basename(book_file or "").strip()
        if bf and bf.lower().endswith(ext_ok) and os.path.isfile(os.path.join(self.data, "imports", bf)):
            return True
        now = time.monotonic()
        cache = getattr(self, "_dev_books_cache", None)
        if not cache or (now - cache[0]) > 10.0:
            try:
                bs = self.device_books()
            except Exception:
                bs = []
            cache = (now, bs)
            self._dev_books_cache = cache
        want_fn = norm_book_key(bf)
        want_ti = norm_book_key(title)
        for rel, _ in cache[1]:
            if not rel.lower().endswith(ext_ok):
                continue
            bn = os.path.basename(rel)
            if bf and bn.lower() == bf.lower():
                return True
            ck = norm_book_key(bn)
            if (len(want_ti) >= 6 and want_ti in ck) or (len(want_fn) >= 8 and want_fn in ck):
                return True
        return False

    def deleted_ids(self) -> "set[str]":
        return deleted_ids(self.data)

    def _save_deleted(self, ids: "set[str]") -> None:
        p = os.path.join(self.data, "deleted.json")
        try:
            with open(p + ".tmp", "w", encoding="utf-8") as f:
                json.dump(sorted(ids), f, indent=1)
            os.replace(p + ".tmp", p)
        except OSError:
            pass

    def mark_deleted(self, aids: "list[str]") -> None:
        cur = self.deleted_ids()
        before = len(cur)
        for a in aids:
            if a: cur.add(str(a))
        if len(cur) != before:
            self._save_deleted(cur)

    def clear_deleted_for_book(self, title: str) -> None:
        """Clear tombstones matching a book slug when the user explicitly rebuilds that book."""
        pref = _slug(title or "", 28)
        if not pref: return
        cur = self.deleted_ids()
        kept = {x for x in cur if not x.startswith(pref)}
        if len(kept) != len(cur):
            self._save_deleted(kept)

    def _remove_cover_if_unused(self, title: str) -> None:
        nkey = norm_book_key(title)
        if not nkey: return
        if any(norm_book_key(book_title_of(a)) == nkey for a in self.arts):
            return
        if self.builder.find_builds_for_book(title):
            return
        cdir = os.path.join(self.data, "covers")
        if not os.path.isdir(cdir): return
        cand_slugs = {_slug(title, 28)}
        for n in list(os.listdir(cdir)):
            stem = os.path.splitext(n)[0]
            if stem in cand_slugs or norm_book_key(stem) == nkey:
                try: os.unlink(os.path.join(cdir, n))
                except OSError: pass
        self._cover_cache.clear()

    def _unlink_artifact_file(self, aid: str) -> None:
        adir = os.path.join(self.data, "artifacts")
        if not os.path.isdir(adir): return
        direct = os.path.join(adir, aid + ".json")
        if os.path.isfile(direct):
            try: os.unlink(direct)
            except OSError: pass
        # Also sweep any file whose JSON id matches (in case filename differed)
        for n in list(os.listdir(adir)):
            if not n.endswith(".json"): continue
            fp = os.path.join(adir, n)
            try:
                with open(fp, encoding="utf-8") as f:
                    if json.load(f).get("id") == aid:
                        os.unlink(fp)
            except (OSError, ValueError):
                pass

    def delete_artifact(self, art: dict) -> None:
        """Delete a single lesson/chapter on device (file, progress, learner records, FSRS cards, tombstone)."""
        aid = str(art.get("id") or "")
        if not aid: return
        title = book_title_of(art)
        self._unlink_artifact_file(aid)
        self.mark_deleted([aid])
        if aid in self.progress:
            self.progress.pop(aid, None)
            try:
                p = os.path.join(self.data, "progress.json")
                with open(p + ".tmp", "w", encoding="utf-8") as f: json.dump(self.progress, f)
                os.replace(p + ".tmp", p)
            except OSError: pass
        self.model.remove_artifact(aid)
        self.deck.remove_artifact(aid)
        self.logm("delete: artifact %s" % aid)
        self.reload_arts()
        self._remove_cover_if_unused(title)

    def delete_edition(self, shelf: dict, edition: str) -> None:
        """Delete a book at one of its sizes (its units, its Studio or local build, and the cover if nothing else uses it)."""
        arts = list((shelf.get("by_style") or {}).get(edition) or [])
        title = str(shelf.get("title") or "")
        for a in arts:
            aid = str(a.get("id") or "")
            if not aid: continue
            self._unlink_artifact_file(aid)
            self.progress.pop(aid, None)
            self.model.remove_artifact(aid)
            self.deck.remove_artifact(aid)
        self.mark_deleted([str(a.get("id") or "") for a in arts if a.get("id")])
        try:
            p = os.path.join(self.data, "progress.json")
            with open(p + ".tmp", "w", encoding="utf-8") as f: json.dump(self.progress, f)
            os.replace(p + ".tmp", p)
        except OSError: pass
        for b in self.builder.find_builds_for_book(title, edition):
            self.builder.delete_build(b["slug"])
        self.logm("delete: edition %s (%s, %d arts)" % (title, edition, len(arts)))
        self.reload_arts()
        self._remove_cover_if_unused(title)

    def vo_for(self, voice: str) -> Any:
        """Shared VoiceOver pool per voice so background prefetches carry seamlessly into Lesson playback."""
        import voiceover
        vid = voice or DEFAULT_VOICE
        vo = self._vos.get(vid)
        if vo is None:
            vo = voiceover.VoiceOver(self, vid)
            self._vos[vid] = vo
        return vo

    def prefetch_lesson(self, art: dict, start: int = 0, front: bool = False) -> None:
        """Cache ALL audio for ART in the background (lecturer + pause voice), starting from step START."""
        if self.preview or not art: return
        art = self.full_art(art)
        sts = art.get("steps") or []
        if not sts: return
        vid = self.active_voice() or art.get("voice") or DEFAULT_VOICE
        vo = self.vo_for(vid)
        pvo = self.vo_for(pause_voice_for(vid))
        i0 = max(0, min(start, len(sts) - 1))
        order = list(range(i0, len(sts))) + list(range(0, i0))
        lec_ss: "list[str]" = []
        pau_ss: "list[str]" = []
        for idx in order:
            s = sts[idx]
            lec_ss.extend(spoken(s))
            if s.get("plain"): lec_ss.extend(sentences(s["plain"]))
            if s.get("ask"): lec_ss.extend(sentences(s["ask"]))
            if s.get("answer"): lec_ss.extend(sentences(s["answer"]))
            if s.get("think"): pau_ss.extend(sentences(s["think"]))
            if s.get("hint"): pau_ss.extend(sentences(s["hint"]))
        if lec_ss: vo.want(lec_ss, parallel=2, front=front)
        if pau_ss: pvo.want(pau_ss, parallel=1, front=front)

    def prefetch_book(self, shelf: dict) -> None:
        """When a book is opened, immediately cache its active/unfinished lesson first, then queue the rest lazily."""
        if self.preview or not shelf: return
        arts = shelf.get("arts") or []
        if not arts: return
        cur_idx = 0
        for idx, a in enumerate(arts):
            if self.progress.get(a["id"], 0) < step_count(a):
                cur_idx = idx; break
        cur = arts[cur_idx]
        self.prefetch_lesson(cur, start=self.progress.get(cur["id"], 0), front=True)
        rest = [a for idx, a in enumerate(arts) if idx != cur_idx]
        if rest:
            def _more() -> None:
                if not self.visible or getattr(self, "_closing", False):
                    return
                for a in rest:
                    self.prefetch_lesson(a, start=0, front=False)
            self.after(0.4, _more)

    def active_voice(self) -> str:
        """Studio voice from the Agent TTS dropdown (if a Studio voice is chosen), else Academy's setting."""
        try: vid, _, _, _ = self.voice()
        except Exception: vid = ""
        if vid and not vid.startswith("kindle:"):
            return vid[7:] if vid.startswith("studio:") else vid
        return self.settings.voice_id() or DEFAULT_VOICE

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
        n_q, n_ex = 0, 0
        for path, it in self.inbox_items():
            kind = str(it.get("kind", ""))
            if kind == "question":
                q = " ".join(str(it.get("q", "")).split())[:300]
                if q:
                    self.later.append({"q": q, "from": str(it.get("from", "debate"))[:40], "at": int(time.time())})
                    n_q += 1
            elif kind == "exam_result":
                aid = str(it.get("id", "")).strip()
                verdict = str(it.get("verdict", "")).strip()
                solo = str(it.get("solo", "")).strip()
                aporia = " ".join(str(it.get("aporia", "")).split())[:300]
                if aid and verdict:
                    self.learner["exams"][aid] = {
                        "verdict": verdict, "solo": solo, "aporia": aporia,
                        "thesis": str(it.get("thesis", ""))[:220],
                        "at": int(it.get("at") or time.time()),
                    }
                    self.save_learner()
                    self.deck.record_exam(aid, verdict)
                    art_obj = next((a for a in self.arts if a["id"] == aid), None)
                    if art_obj:
                        self.model.record_exam(self.full_art(art_obj), verdict, solo)
                    if verdict == "Passed":
                        self.upgrade_status(aid, "mastered")
                        self.toast("Oral exam passed · Lesson mastered!")
                    elif verdict == "Passed with revisions":
                        self.upgrade_status(aid, "completed")
                        self.toast("Oral exam: passed with revisions")
                    else:
                        self.toast("Oral exam: review & try again")
                    if aporia:
                        self.later.append({"q": aporia, "from": "exam:%s" % aid[:24], "at": int(time.time())})
                        n_q += 1
                    n_ex += 1
                    self.logm("academy: exam_result %s -> %s (solo=%s)" % (aid, verdict, solo or "-"))
            try: os.unlink(path)
            except OSError: pass
        if n_q:
            self.save_later()
            self.logm("academy: %d question%s from Debate" % (n_q, "" if n_q == 1 else "s"))
        if n_ex:
            self.save_learner()

    def save_later(self) -> None:
        p = os.path.join(self.data, "later.json")
        try:
            with open(p + ".tmp", "w", encoding="utf-8") as f: json.dump(self.later, f, indent=1)
            os.replace(p + ".tmp", p)
        except OSError: pass

    def teach(self, art: dict) -> None:
        """Hand a lesson to Debate's Oral Exam; mastery is awarded ONLY when the exam verdict comes back Passed."""
        art = self.full_art(art)
        asks = [str(q.get("ask", "")) for q in art.get("socrates", []) if q.get("ask")][:5]
        objs = [str(o.get("statement", "")) for o in art.get("objectives", []) if isinstance(o, dict) and o.get("statement")][:4]
        miscs = [str(m) for m in art.get("misconceptions", []) if m][:5]
        self.logm("academy: %s, to the oral exam" % art["id"])
        self.hand(DEBATE, {
            "kind": "teach", "id": art["id"], "title": art["title"],
            "question": art.get("question", ""), "asks": asks,
            "objectives": objs, "misconceptions": miscs,
        }, open="teach", keep=True)

    def keep_progress(self, aid: str, i: int) -> None:
        self.progress[aid] = i
        p = os.path.join(self.data, "progress.json")
        try:
            with open(p + ".tmp", "w", encoding="utf-8") as f: json.dump(self.progress, f)
            os.replace(p + ".tmp", p)
        except OSError: pass


app = AcademyApp()


def _pick_art(a: AcademyApp, aid: str, prefer_non_overview: bool = False) -> dict:
    hit = next((x for x in a.arts if x["id"] == aid), None)
    if hit: return hit
    if prefer_non_overview:
        hit = next((x for x in a.arts if not is_overview(x)), None)
        if hit: return hit
    return a.arts[0]


def goto_series(a: AcademyApp, idx: str = "0", edition: str = "") -> None:
    shelves = a.shelves()
    a.push(SeriesScreen, shelves[min(int(idx), len(shelves) - 1)], edition)


def goto_sizes(a: AcademyApp, idx: str = "0", cur: str = "") -> None:
    """(`shot academy+sizes:N[:EDITION]`) the sizes of shelf N, over Home."""
    shelves = a.shelves()
    shelf = shelves[min(int(idx), len(shelves) - 1)]
    a.push(SizesSheet, shelf, cur, None)


def goto_overview(a: AcademyApp, aid: str = "", tab: str = "0") -> None:
    art = _pick_art(a, aid, prefer_non_overview=True)
    a.push(LessonOverview, art)
    if tab in ("1", "objectives", "takeaways"):
        a.top().tab = 1


def goto_lesson(a: AcademyApp, aid: str = "", at: str = "0", state: str = "silent", plain: str = "", tts: str = "") -> None:
    """(`shot academy+lesson:ID:STEP:STATE[:plain[:tts]]`)"""
    art = _pick_art(a, aid, prefer_non_overview=True)
    a.push(Lesson, art, int(at), state)
    top = a.top()
    top.shown_plain = bool(plain)
    top.tts_card = bool(tts)
    if state == "playing":
        top.sent_at = 0


def goto_add(a: AcademyApp) -> None:
    import builder
    a.push(builder.AddScreen)


def goto_make(a: AcademyApp, idx: str = "0") -> None:
    """(`shot academy+make`) the sizes a book on the slate can be made at."""
    import bookmaker
    import builder
    books = a.device_books()
    if not books: return
    got = a.import_book(books[min(int(idx), len(books) - 1)][0])
    if got:
        full = os.path.join(a.data, got)
        a.push(builder.SizePickScreen, full, bookmaker.read_source(full))


def goto_timeline(a: AcademyApp) -> None:
    a.push(TimelineScreen)


def goto_ask(a: AcademyApp) -> None:
    import ask
    a.push(ask.AskScreen)


def goto_review(a: AcademyApp) -> None:
    if not a.deck.cards and a.arts:
        a.deck.enroll_artifact(a.full_art(_pick_art(a, "", prefer_non_overview=True)))
    a.push(ReviewScreen)


def goto_talk(a: AcademyApp, aid: str = "", at: str = "11", mode: str = "answer") -> None:
    """(`shot academy+talk:ID:STEP:MODE`)"""
    import talk
    art = a.full_art(_pick_art(a, aid, prefer_non_overview=True))
    idx = min(int(at), max(0, len(art["steps"]) - 1))
    a.push(talk.Talk, art, idx, mode)


def goto_placement(a: AcademyApp, aid: str = "") -> None:
    art = _pick_art(a, aid, prefer_non_overview=True)
    a.push(PlacementScreen, art)


def goto_build(a: AcademyApp, slug: str = "") -> None:
    import builder
    if not slug:
        bs = a.list_builds()
        slug = bs[0]["slug"] if bs else ""
    if slug:
        a.push(builder.BuildScreen, slug)
