"""
bookmaker.py — Compiler-pipeline lesson & CliffNotes builder for the Academy.

The Academy's own kind of lesson (`style="lesson"`: a ratio of the book, bottom lines first) is lessonmaker.py's; it
uses this file's index (Stage 0), Reading Cards (Stage 1), checks of spoken text and quotations, and CompilerJob.

Turns any DRM-free source document (.epub, .txt, .md) of ANY length (short essay to 500k-word classic) into either:
  1. Academy Course (`style="course"`, `compiler-v3`): Two-level Marine Corps briefing architecture ("Tell 'em what
     you're going to tell 'em -> Tell 'em -> Tell 'em what you told 'em"):
       - `00 · Book Overview`: abstract of the whole text, course-wide learning objectives, lesson roadmap, tensions.
       - Lessons `01..N`: Part 1 Lesson Overview (`brief`) -> Part 2 Distilled/Verbatim Real Opening of the Text
         (`opening` + natural `predict` pause) -> Middle Parts (`teach`, author's text & examples first, verbatim
         quotes, STEM worked examples & diagrams, diagnostic checks) -> Final Part Lesson Recap (`recap`).
  2. CliffNotes (`style="cliffnotes"`, `cliffnotes-v1`): Fast, chapter-by-chapter study guide in the classic ~60/40
     blend (tight faithful condensation + verbatim `para_id`-locked key passages) using the same two-level Marine
     Corps spine (`00 · Book Overview` + `Chapter Brief -> Distilled Text -> Chapter Recap`), zero Thinking Pauses.

Pipeline (pure Python stdlib — runs identically on the Mac driver, ABVStudio, and the Kindle via app.llm_turn):

  Stage 0  index_book(book)        Deterministic parse into chapter -> section -> paragraph with stable para_ids
                                   (c1.p003) and balanced chunks (~3,800 words max). Word-exact quote snapping.
  Course:
    Stage 1  extract_chunk() [MAP] One chunk (~4k–6k tokens) -> compact ReadingCard.
    Stage 2  blueprint()  [REDUCE] ReadingCards -> Backward-Design Course Blueprint (objectives, DAG, scope fences).
    Unit 00  compile_overview()    Book Overview (`order=0`, `kind="overview"`): abstract + course objectives + roadmap.
    Stage 3A outline_unit()        Scoped text -> Marine Corps arc (brief -> real opening + predict -> teach -> recap).
    Stage 3B write_narration()     Approved outline + maker.md -> spoken text-first narration + surgical repair.
    Stage 3C write_assessments()   Fed ONLY finished narration -> typed pauses, 4 Socrates questions, FSRS cards.
    Stage 4  audit_unit()          Scoped fidelity + Marine Corps alignment + blind-learner audit + surgical patch.
  CliffNotes:
    Plan     cliffnotes_plan()     Deterministic zero-LLM chapter/chunk plan in exact reading order.
    Unit 00  compile_cliffnotes_overview()  Book at a Glance (`order=0`, `kind="overview"`): abstract, themes, roadmap.
    Chapter  compile_cliffnotes_unit()      1-pass scoped 60/40 distillation + deterministic word-exact quote verify.
"""
import json
import os
import posixpath
import re
import sys
import unicodedata
import urllib.parse
import zipfile
from html.parser import HTMLParser
from typing import Any, Callable, TypedDict
from xml.etree import ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
import visuals
EXAMPLE = os.path.join(HERE, "artifacts", "smith-invisible-hand.json")
VOICE = "mine:0ccfdfea1671"           # Micah v1 (voiceover.VOICE)

SAY_MAX, QUOTE_MAX = 260, 85          # rich flowing lecture paragraphs (player paginates + underlines live); concise quotes
THINK_MAX, HINT_MAX = 38, 32          # crisp 1-breath spoken Thinking Pause questions & hints (never multi-part exams)
MIN_WORDS, MAX_WORDS = 750, 2700      # spoken narration length bounds (target 1,200-2,000 words)
CHUNK_MAX_WORDS = 3800                # ~5k tokens per chunk: fast & KV-friendly on modest local servers
MAX_QUOTES_PER_PART = 2

STYLE_COURSE = "course"
STYLE_CLIFFNOTES = "cliffnotes"
STYLE_LESSON = "lesson"               # lessonmaker.py's: a ratio of the book, bottom lines first
VALID_STYLES = (STYLE_COURSE, STYLE_CLIFFNOTES, STYLE_LESSON)

BLOOM_LEVELS = ("remember", "understand", "apply", "analyze", "evaluate", "create")
PAUSE_KINDS = ("predict", "check", "apply", "faded")

STEM_HINT_RE = re.compile(
    r"\b(?:proposition\s+[0-9ivxlcdm]+|theorem|postulate|common\s+notion|lemma|corollary|proof|"
    r"equilateral|isosceles|triangle|radius|radii|circle|diameter|angle|hypotenuse|"
    r"equation|derivative|integral|compound\s+interest|principal|exponential|formula|solve\s+for)\b",
    re.I,
)


def is_stem_text(text: str) -> bool:
    """Detect deductive, geometric, mathematical, or quantitative source material suitable for worked examples & scenes."""
    hits = STEM_HINT_RE.findall(text or "")
    return len(set(h.lower() for h in hits)) >= 3 or len(hits) >= 5

AI_WORDS = (
    "picture this", "imagine this", "picture yourself", "imagine walking into", "imagine you're sitting",
    "let's paint a picture", "paint a picture",
    "let's dive", "dive in", "delve", "tapestry", "in this lesson we will delve", "it's important to note",
    "it is important to note", "in conclusion", "great question", "fascinating", "testament to",
    "navigate the", "embark", "in today's world", "buckle up", "unpack",
)
AI_HOOK_RE = re.compile(
    r"(?:^|[.!?]\s+)(?:picture\s+(?:a|an|two|three|your|the)\s+|it(?:'s|\s+is)\s+\d{1,2}:\d{2}\s+on\s+a\s+)",
    re.I,
)
LESSON_REF_BAD = re.compile(r"\b(?:next|previous|earlier|last)\s+(?:section|chapter)\b", re.I)
WRITTEN_LEAK = re.compile(
    r"\b(?:write\s+(?:a\s+guess|down|the\s+one\s+sentence|one\s+sentence|your\s+(?:guess|answer|response))"
    r"|you\s+will\s+be\s+asked(?:\s+about)?|guessing\s+wrong\s+(?:here\s+)?is"
    r"|answer\s+(?:two|three)\s+probes|in\s+one\s+sentence\s*:)\b",
    re.I,
)
SKIP = re.compile(
    r"^(cover|title|title page|half ?title|copyright|copyright page|contents|table of contents|index|dedication"
    r"|the full project gutenberg.*|project gutenberg.*license.*)$",
    re.I,
)
SEC_HEAD = re.compile(r"^(?:section\s+)?(\d{1,4}|[IVXLCDM]{1,7})\.?$", re.I)

# Sensible per-stage output budgets: generous for reasoning models, bounded to prevent 45-min runaway loops
CARD_TOKENS = 12000
BLUEPRINT_TOKENS = 20000
OVERVIEW_TOKENS = 12000
OUTLINE_TOKENS = 16000
NARRATION_TOKENS = 20000
REPAIR_TOKENS = 12000
ASSESS_TOKENS = 16000
AUDIT_TOKENS = 16000
PATCH_TOKENS = 14000
CLIFFNOTES_TOKENS = 14000


class Chapter(TypedDict):
    title: str
    text: str


class Book(TypedDict):
    title: str
    by: str
    year: int                         # first published (0: unknown)
    file: str                         # basename
    chapters: "list[Chapter]"


class Para(TypedDict):
    id: str                           # e.g. "c1.p003"
    chapter: int                      # 1-based chapter index
    chapter_title: str
    section: str                      # section number/label if detected, else ""
    text: str


class Chunk(TypedDict):
    id: str                           # e.g. "ch1a"
    chapter: int
    title: str
    sections: str                     # e.g. "sections 1-11" or ""
    para_ids: "list[str]"
    words: int


class Objective(TypedDict):
    id: str                           # "o1", "o2", ...
    bloom: str                        # BLOOM_LEVELS
    statement: str


class UnitPlan(TypedDict):
    id: str                           # short slug
    title: str
    question: str
    why_it_matters: str
    enduring_understanding: str
    objectives: "list[Objective]"
    prerequisites: "list[str]"        # earlier unit ids (DAG)
    chunks: "list[str]"               # chunk ids in scope
    covers: str                       # human-readable span
    misconceptions: "list[str]"
    do_not_introduce: "list[str]"     # later-unit concepts forbidden here
    sketch: str


class Blueprint(TypedDict):
    series: str
    short: str
    year: int
    units: "list[UnitPlan]"


class Ask(TypedDict, total=False):
    label: str
    system: str
    messages: list
    max_tokens: int
    effort: str                       # how hard to think on this pass, when the job says (else the driver's own)


class Answer(TypedDict, total=False):
    text: str
    message: dict
    done: str
    err: str
    usage: dict
    s: float


class NotABook(Exception):
    pass


# ---- Stage 0: source reading (.epub, .txt, .md) & deterministic paragraph index ----

class _Text(HTMLParser):
    """An XHTML document's text: one paragraph per line, scripts/styles excluded."""
    BLOCK = {"p", "div", "h1", "h2", "h3", "h4", "h5", "h6", "li", "blockquote", "br", "tr", "section", "pre", "dt", "dd", "figcaption"}

    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.out: "list[str]" = []
        self.skip = 0

    def handle_starttag(self, tag, attrs):
        if tag in ("script", "style", "head"): self.skip += 1
        elif tag in self.BLOCK: self.out.append("\n")

    def handle_endtag(self, tag):
        if tag in ("script", "style", "head"): self.skip = max(0, self.skip - 1)
        elif tag in self.BLOCK: self.out.append("\n")

    def handle_data(self, data):
        if not self.skip: self.out.append(data.replace("\r", " ").replace("\n", " "))

    def text(self) -> str:
        lines = (re.sub(r"[ \t\r\f\v\u00a0]+", " ", l).strip() for l in "".join(self.out).split("\n"))
        return "\n".join(l for l in lines if l)


def _tag(e) -> str:
    return e.tag.rsplit("}", 1)[-1]


def _toc(z: zipfile.ZipFile, nav: str, ncx: str) -> "dict[str, str]":
    out: "dict[str, str]" = {}

    def add(base: str, src: str, label: str) -> None:
        href = posixpath.normpath(posixpath.join(posixpath.dirname(base), src.split("#", 1)[0]))
        label = re.sub(r"\s+", " ", label).strip()
        if label and (href not in out or (SKIP.match(out[href]) and not SKIP.match(label))):
            out[href] = label

    try:
        if nav:
            for e in ET.fromstring(z.read(nav)).iter():
                if _tag(e) == "a" and e.get("href"): add(nav, e.get("href"), "".join(e.itertext()))
        elif ncx:
            for e in ET.fromstring(z.read(ncx)).iter():
                if _tag(e) == "navPoint":
                    lab = next((("".join(x.itertext())) for x in e.iter() if _tag(x) == "text"), "")
                    src = next((x.get("src") for x in e.iter() if _tag(x) == "content"), "")
                    if src: add(ncx, src, lab)
    except (KeyError, ET.ParseError):
        pass
    return out


def _sniff_img_ext(data: bytes) -> str:
    if len(data) >= 3 and data[:3] == b"\xff\xd8\xff": return ".jpg"
    if len(data) >= 4 and data[:4] == b"\x89PNG": return ".png"
    if len(data) >= 4 and data[:4] == b"GIF8": return ".gif"
    if len(data) >= 2 and data[:2] == b"BM": return ".bmp"
    return ""


def extract_epub_cover(epub_path: str, out_dir: str, stem: str) -> str:
    """Extract an EPUB's embedded raster cover image to OUT_DIR/STEM.<ext>. Returns written path or ''."""
    if not epub_path or not epub_path.lower().endswith(".epub") or not os.path.isfile(epub_path):
        return ""
    try:
        z = zipfile.ZipFile(epub_path)
    except (OSError, zipfile.BadZipFile):
        return ""
    with z:
        names = set(z.namelist())
        low_map = {n.lower(): n for n in names}

        def zfind(p: str) -> str:
            for cand in (p, urllib.parse.unquote(p)):
                cand = posixpath.normpath(cand).lstrip("/")
                if cand in names: return cand
                if cand.lower() in low_map: return low_map[cand.lower()]
            return ""

        opf_path = ""
        try:
            cont = ET.fromstring(z.read("META-INF/container.xml"))
            opf_path = next((e.get("full-path") or "" for e in cont.iter() if _tag(e) == "rootfile"), "")
        except (KeyError, ET.ParseError):
            pass
        if not opf_path:
            opf_path = next((n for n in names if n.lower().endswith(".opf")), "")
        opf_path = zfind(opf_path)
        if not opf_path: return ""
        try:
            opf = ET.fromstring(z.read(opf_path))
        except (KeyError, ET.ParseError):
            return ""
        base = posixpath.dirname(opf_path)
        raster = {"image/jpeg", "image/jpg", "image/png", "image/gif", "image/bmp"}
        items = []
        for e in opf.iter():
            if _tag(e) == "item":
                href = e.get("href") or ""
                full = posixpath.normpath(posixpath.join(base, href.split("#", 1)[0])) if href else ""
                items.append({
                    "id": e.get("id") or "",
                    "href": full,
                    "media": (e.get("media-type") or "").lower(),
                    "props": (e.get("properties") or "").lower().split(),
                })

        cov_href = ""
        # 1. EPUB 3: properties="cover-image"
        for it in items:
            if it["media"] in raster and "cover-image" in it["props"]:
                cov_href = it["href"]; break
        # 2. EPUB 2: <meta name="cover" content="id-or-href"/>
        if not cov_href:
            cov_id = ""
            for e in opf.iter():
                if _tag(e) == "meta" and (e.get("name") or "").lower() == "cover" and e.get("content"):
                    cov_id = e.get("content").strip(); break
            if cov_id:
                for it in items:
                    if it["media"] in raster and it["id"] == cov_id:
                        cov_href = it["href"]; break
                if not cov_href:
                    alt = posixpath.normpath(posixpath.join(base, cov_id))
                    for it in items:
                        if it["media"] in raster and it["href"].lower() == alt.lower():
                            cov_href = it["href"]; break
        # 3. Cover XHTML (<guide type="cover"> or HTML item containing "cover" and not "back")
        if not cov_href:
            xhtml = ""
            for e in opf.iter():
                if _tag(e) == "reference" and (e.get("type") or "").lower() == "cover" and e.get("href"):
                    xhtml = posixpath.normpath(posixpath.join(base, e.get("href").split("#", 1)[0])); break
            if not xhtml:
                for it in items:
                    if ("html" in it["media"]) and ("cover" in it["id"].lower() or "cover" in it["href"].lower()) \
                            and "back" not in it["id"].lower() and "back" not in it["href"].lower():
                        xhtml = it["href"]; break
            xf = zfind(xhtml) if xhtml else ""
            if xf:
                try:
                    raw = z.read(xf).decode("utf-8", "replace")
                    m = re.search(r'<img\b[^>]*\bsrc=["\']([^"\']+)["\']', raw, re.I) or \
                        re.search(r'<image\b[^>]*\b(?:xlink:)?href=["\']([^"\']+)["\']', raw, re.I)
                    if m:
                        cov_href = posixpath.normpath(posixpath.join(posixpath.dirname(xf), m.group(1).split("#", 1)[0]))
                except KeyError:
                    pass
        # 4. Filename/ID heuristic
        if not cov_href:
            for it in items:
                if it["media"] in raster and ("cover" in it["id"].lower() or "cover" in it["href"].lower()) \
                        and "back" not in it["id"].lower() and "back" not in it["href"].lower():
                    cov_href = it["href"]; break

        cf = zfind(cov_href) if cov_href else ""
        if not cf: return ""
        try:
            info = z.getinfo(cf)
            if info.file_size > (8 << 20): return ""
            data = z.read(cf)
        except KeyError:
            return ""
        ext = _sniff_img_ext(data)
        if not ext: return ""
        os.makedirs(out_dir, exist_ok=True)
        dst = os.path.join(out_dir, stem + ext)
        tmp = dst + ".tmp"
        with open(tmp, "wb") as f:
            f.write(data)
        os.replace(tmp, dst)
        return dst


def read_epub(path: str) -> Book:
    """Read a DRM-free EPUB into ordered chapters. Raises NotABook on DRM or unreadable package."""
    try: z = zipfile.ZipFile(path)
    except (OSError, zipfile.BadZipFile) as e: raise NotABook("not an EPUB: %s" % e)
    names = set(z.namelist())
    if "META-INF/rights.xml" in names: raise NotABook("it has DRM (rights.xml)")
    if "META-INF/encryption.xml" in names:
        enc = z.read("META-INF/encryption.xml").decode("utf-8", "replace")
        for uri in re.findall(r'URI="([^"]+)"', enc):
            if not re.search(r"\.(otf|ttf|woff2?)$", uri, re.I):
                raise NotABook("it has DRM (its text is encrypted)")
    try:
        cont = ET.fromstring(z.read("META-INF/container.xml"))
        opf_path = next(e.get("full-path") for e in cont.iter() if _tag(e) == "rootfile")
        opf = ET.fromstring(z.read(opf_path))
    except (KeyError, StopIteration, ET.ParseError) as e:
        raise NotABook("its package can't be read: %s" % e)
    base = posixpath.dirname(opf_path)
    meta = {}
    for e in opf.iter():
        t = _tag(e)
        if t in ("title", "creator", "date") and t not in meta and (e.text or "").strip():
            meta[t] = e.text.strip()
    items, spine, ncx, nav = {}, [], "", ""
    for e in opf.iter():
        t = _tag(e)
        if t == "item":
            href = posixpath.normpath(posixpath.join(base, e.get("href", "")))
            items[e.get("id")] = href
            if e.get("media-type") == "application/x-dtbncx+xml": ncx = href
            if "nav" in (e.get("properties") or "").split(): nav = href
        elif t == "itemref" and e.get("linear") != "no":
            spine.append(e.get("idref"))
        elif t == "spine" and e.get("toc"):
            ncx = ncx or items.get(e.get("toc"), "")
    labels = _toc(z, nav, ncx)
    chapters: "list[Chapter]" = []
    for idref in spine:
        href = items.get(idref)
        if not href or href not in names: continue
        p = _Text()
        p.feed(z.read(href).decode("utf-8", "replace"))
        text = p.text()
        if href in labels or not chapters: chapters.append({"title": labels.get(href, ""), "text": text})
        else: chapters[-1]["text"] += "\n" + text
    chapters = [
        c for c in chapters
        if len(c["text"].split()) >= 60
        and not (SKIP.match(c["title"].strip()) and (len(c["text"].split()) < 1200 or "project gutenberg" in c["title"].lower()))
    ]
    if not chapters: raise NotABook("no text in it")
    for k, c in enumerate(chapters):
        c["text"] = c["text"].strip()
        if not c["title"]: c["title"] = c["text"].split("\n", 1)[0][:80] or "Part %d" % (k + 1)
    m = re.search(r"\d{4}", meta.get("date", ""))
    return {
        "title": meta.get("title", os.path.basename(path)),
        "by": meta.get("creator", ""),
        "year": int(m.group()) if m else 0,
        "file": os.path.basename(path),
        "chapters": chapters,
    }


def read_text_doc(path: str) -> Book:
    """Read a plain text or Markdown document into chapters (splits on # / ## or 'Chapter ...' headings)."""
    try:
        with open(path, encoding="utf-8", errors="replace") as f: raw = f.read()
    except OSError as e:
        raise NotABook("can't read %s: %s" % (path, e))
    base = os.path.splitext(os.path.basename(path))[0].replace("_", " ").replace("-", " ").strip()
    title, by, year = base or "Document", "", 0
    chapters: "list[Chapter]" = []
    cur_title, buf = "", []

    def flush() -> None:
        nonlocal buf
        paras = [re.sub(r"[ \t]+", " ", b.strip()) for b in re.split(r"\n\s*\n", "\n".join(buf)) if b.strip()]
        text = "\n".join(paras)
        if len(text.split()) >= 40:
            chapters.append({"title": cur_title or ("Part %d" % (len(chapters) + 1)), "text": text})
        buf = []

    has_md_h2 = bool(re.search(r"^##\s+", raw, re.M))
    for line in raw.splitlines():
        s = line.strip()
        m_md = re.match(r"^(#{1,2})\s+(.+)$", s)
        m_ch = None if has_md_h2 else re.match(r"^(?:CHAPTER|BOOK|PART)\s+[0-9IVXLCDM]+(?:[:.\s-].*)?$", s, re.I)
        if not chapters and not buf and not cur_title:
            if s.lower().startswith("author:"): by = s.split(":", 1)[1].strip(); continue
            if s.lower().startswith("year:"):
                ym = re.search(r"\d{4}", s)
                if ym: year = int(ym.group())
                continue
        if m_md:
            if m_md.group(1) == "#" and not chapters and not buf:
                title = m_md.group(2).strip()
                continue
            flush()
            cur_title = m_md.group(2).strip()
        elif m_ch and len(s) < 100:
            flush()
            cur_title = s
        else:
            buf.append(line)
    flush()
    if not chapters:
        text = "\n".join(l.strip() for l in raw.splitlines() if l.strip())
        if len(text.split()) < 20: raise NotABook("no text in %s" % path)
        chapters = [{"title": title, "text": text}]
    return {"title": title, "by": by, "year": year, "file": os.path.basename(path), "chapters": chapters}


def read_source(path: str) -> Book:
    """Read an EPUB, Markdown, or plain-text source document."""
    if path.lower().endswith(".epub"): return read_epub(path)
    return read_text_doc(path)


def words(book: Book) -> int:
    return sum(len(c["text"].split()) for c in book["chapters"])


def book_text(book: Book) -> str:
    """Whole book with chapter headings (kept for academy-judge.py compatibility)."""
    head = "%s\nby %s%s\n" % (book["title"], book["by"] or "an unknown author", " (%d)" % book["year"] if book["year"] else "")
    return head + "".join("\n\n=== %s ===\n\n%s" % (c["title"], c["text"]) for c in book["chapters"])


# ---- Text normalization & word-exact quote verification ----

_TR = str.maketrans({
    "\u2018": "'", "\u2019": "'", "\u201a": "'", "\u201b": "'", "\u2032": "'",
    "\u201c": '"', "\u201d": '"', "\u201e": '"', "\u2033": '"',
    "\u2013": "-", "\u2014": "-", "\u2012": "-", "\u2010": "-", "\u2011": "-",
    "\u00ad": None, "\u2026": "...",
})


def norm(s: str) -> str:
    s = unicodedata.normalize("NFKC", s).translate(_TR).lower()
    s = re.sub(r"\s*-+\s*", "-", s)
    s = re.sub(r"[\"']", "", s)
    return re.sub(r"\s+", " ", s).strip()


def _word_spans(text: str) -> "list[tuple[str, int, int]]":
    """Return [(normalized_word, start_idx, end_idx)] in original TEXT for safe word-exact substring snapping."""
    out = []
    for m in re.finditer(r"[A-Za-z0-9]+(?:['\u2019-][A-Za-z0-9]+)*", text):
        w = unicodedata.normalize("NFKC", m.group(0)).translate(_TR).lower().replace("'", "")
        if w: out.append((w, m.start(), m.end()))
    return out


def snap_exact_words(quote: str, source: str) -> "str | None":
    """If QUOTE's exact word sequence appears verbatim in SOURCE (differing only in punctuation, dashes, quotes, or
    casing), return the exact substring from SOURCE (including trailing sentence punctuation if present). Never alters
    a single word — returns None if any word differs."""
    q_words = [w for w, _, _ in _word_spans(quote)]
    if len(q_words) < 3: return None
    spans = _word_spans(source)
    n = len(q_words)
    for i in range(len(spans) - n + 1):
        if all(spans[i + j][0] == q_words[j] for j in range(n)):
            a, b = spans[i][1], spans[i + n - 1][2]
            while b < len(source) and source[b] in ".!?": b += 1
            return source[a:b].strip()
    return None


class Quotes:
    """Legacy whole-book quote checker (kept for compatibility with check_lesson / external tools)."""

    def __init__(self, book: Book) -> None:
        self.text = norm(" ".join(c["text"] for c in book["chapters"]))

    def missing(self, quote: str) -> "list[str]":
        out = []
        for piece in re.split(r"\.\.\.|\u2026|\[[^\]]*\]", quote):
            p = norm(piece).strip(" ,;:.!?-")
            if len(p.split()) >= 3 and p not in self.text: out.append(piece.strip())
        return out


class BookIndex:
    """Deterministic paragraph-anchored index of a Book (Stage 0). Enables O(1) para_id lookup, scoped rendering,
    accurate automatic citations, and 100%-safe word-exact quote verification without semantic drift."""

    def __init__(self, book: Book, max_chunk_words: int = CHUNK_MAX_WORDS) -> None:
        self.book = book
        self.paras: "dict[str, Para]" = {}
        self.para_order: "list[str]" = []
        self.chunks: "list[Chunk]" = []
        self.chunk_map: "dict[str, Chunk]" = {}
        self.para_to_chunk: "dict[str, str]" = {}

        for ch_idx, ch in enumerate(book["chapters"], 1):
            lines = [l.strip() for l in ch["text"].split("\n") if l.strip()]
            ch_paras: "list[Para]" = []
            cur_sec = ""
            pnum = 0
            for line in lines:
                m = SEC_HEAD.match(line)
                if m and len(line) <= 16:
                    cur_sec = m.group(1)
                    continue
                pnum += 1
                pid = "c%d.p%03d" % (ch_idx, pnum)
                p: Para = {
                    "id": pid,
                    "chapter": ch_idx,
                    "chapter_title": ch["title"],
                    "section": cur_sec,
                    "text": line,
                }
                ch_paras.append(p)
                self.paras[pid] = p
                self.para_order.append(pid)

            # Group chapter paragraphs into balanced chunks, preferring section boundaries
            groups: "list[list[Para]]" = []
            cur: "list[Para]" = []
            cur_w = 0
            for i, p in enumerate(ch_paras):
                pw = len(p["text"].split())
                prev_sec = ch_paras[i - 1]["section"] if i else p["section"]
                at_sec_boundary = bool(cur and p["section"] and p["section"] != prev_sec)
                if cur and (cur_w + pw > max_chunk_words or (at_sec_boundary and cur_w >= int(max_chunk_words * 0.7))):
                    groups.append(cur)
                    cur, cur_w = [], 0
                cur.append(p)
                cur_w += pw
            if cur: groups.append(cur)

            # Merge tiny trailing chunk (<600 words) into previous chunk if it stays modest
            if len(groups) >= 2:
                last_w = sum(len(p["text"].split()) for p in groups[-1])
                prev_w = sum(len(p["text"].split()) for p in groups[-2])
                if last_w < 600 and prev_w + last_w <= int(max_chunk_words * 1.25):
                    groups[-2].extend(groups.pop())

            for g_idx, g in enumerate(groups):
                cid = "ch%d" % ch_idx if len(groups) == 1 else "ch%d%s" % (ch_idx, chr(ord("a") + g_idx))
                secs = [p["section"] for p in g if p["section"]]
                sec_span = ""
                if secs:
                    sec_span = "section %s" % secs[0] if secs[0] == secs[-1] else "sections %s-%s" % (secs[0], secs[-1])
                chunk: Chunk = {
                    "id": cid,
                    "chapter": ch_idx,
                    "title": ch["title"],
                    "sections": sec_span,
                    "para_ids": [p["id"] for p in g],
                    "words": sum(len(p["text"].split()) for p in g),
                }
                self.chunks.append(chunk)
                self.chunk_map[cid] = chunk
                for pid in chunk["para_ids"]:
                    self.para_to_chunk[pid] = cid

    def cite_for(self, para_id: str) -> str:
        p = self.paras.get(para_id)
        if not p: return ""
        short_ch = p["chapter_title"].split(":", 1)[0].strip()
        return "%s, section %s" % (short_ch, p["section"]) if p["section"] else short_ch

    def render_chunk(self, chunk_id: str) -> str:
        c = self.chunk_map[chunk_id]
        head = "=== %s (%s%s) ===" % (c["title"], c["id"], ", " + c["sections"] if c["sections"] else "")
        out = [head]
        last_sec = None
        for pid in c["para_ids"]:
            p = self.paras[pid]
            if p["section"] and p["section"] != last_sec:
                out.append("-- Section %s --" % p["section"])
                last_sec = p["section"]
            out.append("[%s] %s" % (pid, p["text"]))
        return "\n".join(out)

    def render_chunks(self, chunk_ids: "list[str]") -> str:
        return "\n\n".join(self.render_chunk(cid) for cid in chunk_ids if cid in self.chunk_map)

    def render_opening(self, max_words: int = 650) -> str:
        """Render the opening paragraphs of the book tagged with [para_id] for Book Overview compilation."""
        out: "list[str]" = []
        used = 0
        last_ch = -1
        for pid in self.para_order:
            p = self.paras[pid]
            pw = len(p["text"].split())
            if used and used + pw > max_words:
                break
            if p["chapter"] != last_ch:
                out.append("=== %s ===" % p["chapter_title"])
                last_ch = p["chapter"]
            out.append("[%s] %s" % (pid, p["text"]))
            used += pw
        return "\n".join(out)

    def render_chapter_openings(self, max_per_chunk: int = 120, max_total: int = 2400) -> str:
        """Compact deterministic map of every chunk's title + opening lines for CliffNotes Book Overview."""
        out: "list[str]" = []
        total = 0
        for c in self.chunks:
            if total >= max_total:
                break
            head = "=== %s (%s%s, %d words) ===" % (c["title"], c["id"], ", " + c["sections"] if c["sections"] else "", c["words"])
            out.append(head)
            used = 0
            for pid in c["para_ids"]:
                p = self.paras[pid]
                pw = len(p["text"].split())
                if used and used + pw > max_per_chunk:
                    break
                out.append("[%s] %s" % (pid, p["text"]))
                used += pw
                total += pw
        return "\n".join(out)

    def verify_quote(
        self,
        para_id: str,
        quote: str,
        allowed_chunks: "set[str] | None" = None,
    ) -> "tuple[bool, str, str]":
        """Verify QUOTE against PARA_ID (and adjacent paragraph if multi-paragraph).
        Returns (ok, verbatim_quote, error_message). Word-exact snaps punctuation/casing safely; never alters words."""
        if para_id not in self.paras:
            return False, quote, "para_id %r does not exist" % para_id
        if allowed_chunks is not None and self.para_to_chunk.get(para_id) not in allowed_chunks:
            return False, quote, "para_id %r is outside this unit's chunks (%s)" % (para_id, sorted(allowed_chunks))
        idx = self.para_order.index(para_id)
        p_text = self.paras[para_id]["text"]
        window = p_text
        if idx + 1 < len(self.para_order):
            nxt = self.para_order[idx + 1]
            if allowed_chunks is None or self.para_to_chunk.get(nxt) in allowed_chunks:
                window = p_text + " " + self.paras[nxt]["text"]

        if re.search(r"\.\.\.|\u2026|\[[^\]]+\]", quote):
            pieces = [x.strip() for x in re.split(r"\.\.\.|\u2026|\[[^\]]*\]", quote) if len(norm(x).split()) >= 3]
            if pieces and all(snap_exact_words(pc, window) is not None for pc in pieces):
                return True, quote.strip(), ""
            return False, quote, "spliced quote not found verbatim in [%s]. Exact paragraph: %r" % (para_id, p_text[:320])

        snapped = snap_exact_words(quote, p_text) or snap_exact_words(quote, window)
        if snapped:
            return True, snapped, ""
        # Fallback: check if quote actually lives in another paragraph of the allowed chunks (wrong para_id)
        if allowed_chunks is not None:
            for cid in allowed_chunks:
                for pid in self.chunk_map[cid]["para_ids"]:
                    s2 = snap_exact_words(quote, self.paras[pid]["text"])
                    if s2:
                        return False, quote, "quote was found in [%s], not [%s]; update para_id to %r" % (pid, para_id, pid)
        return False, quote, "quote not found word-for-word in [%s]. Exact paragraph: %r" % (para_id, p_text[:320])


# ---- Deterministic spoken-text normalization & JSON parsing ----

def normalize_spoken(text: str) -> str:
    """Clean trivial typography (em/en dashes, double spaces) deterministically so formatting slips cost 0 retries."""
    t = text.replace("\u2014", ", ").replace("\u2013", ", ")
    t = re.sub(r"\s+,", ",", t)
    t = re.sub(r",\s*,+", ",", t)
    return re.sub(r"[ \t]+", " ", t).strip()


def parse_json(text: str) -> Any:
    """Extract JSON from a ```json block or outermost {...}."""
    m = re.search(r"```(?:json)?\s*\n(.*?)\n```", text, re.S)
    s = m.group(1) if m else text[text.find("{"):text.rfind("}") + 1]
    return json.loads(s)


def _wc(s: str) -> int:
    return len(s.split())


def _guide_text() -> str:
    with open(os.path.join(HERE, "maker.md"), encoding="utf-8") as f:
        return f.read().strip()


def system(book: Book) -> str:
    """Legacy whole-book system text (kept for academy-judge.py compatibility)."""
    ex_path = EXAMPLE
    if not os.path.isfile(ex_path):
        adir = os.path.join(HERE, "artifacts")
        if os.path.isdir(adir):
            cands = sorted(
                os.path.join(adir, n) for n in os.listdir(adir)
                if n.endswith(".json") and "-00-" not in n
            )
            if cands:
                ex_path = cands[0]
    with open(ex_path, encoding="utf-8") as f: ex = json.load(f)
    for k in ("id", "series", "order", "book", "pin", "sources", "voice"): ex.pop(k, None)
    return (
        "%s\n\n## An example: a finished lesson\n\n"
        "```json\n%s\n```\n\n## The book\n\n<book>\n%s\n</book>\n"
        % (_guide_text(), json.dumps(ex, ensure_ascii=False, indent=1), book_text(book))
    )


# ---- Stage 1 (Map): Chapter/Chunk Reading Cards ----

STAGE1_SYS = (
    "You are a careful scholarly extractor building structured Reading Cards from one chunk of a source document. "
    "Every paragraph is tagged with [para_id], e.g. [c1.p004]. Only extract what is genuinely in this chunk. "
    "Never invent outside biography or facts. Copy candidate quotes CHARACTER FOR CHARACTER from the tagged paragraph. "
    "Respond with JSON only, inside one ```json block."
)


def extract_chunk_prompt(book: Book, index: BookIndex, chunk_id: str) -> str:
    c = index.chunk_map[chunk_id]
    return (
        "Book: \"%s\" by %s.\n"
        "Extract a compact Reading Card for chunk %s (%s%s).\n\n"
        "Source text:\n<chunk>\n%s\n</chunk>\n\n"
        "Return JSON only:\n"
        "{\n"
        '  "chunk_id": "%s",\n'
        '  "summary": "2-3 crisp sentences of what the author argues in this chunk",\n'
        '  "concepts": [{"term": "...", "definition": "author\'s exact sense", "para_id": "..."}],\n'
        '  "claims": [{"claim": "core claim or argument step", "para_id": "..."}],\n'
        '  "examples": [{"example": "author\'s own concrete example or analogy", "para_id": "..."}],\n'
        '  "quotes": [{"para_id": "...", "text": "verbatim 1-3 whole sentences, <=80 words", "why": "why it matters"}],\n'
        '  "misconceptions": [{"wrong_idea": "what an adult reader commonly misunderstands", "correction": "what the author actually says", "para_id": "..."}],\n'
        '  "names": [{"name": "as the book spells it", "kind": "person|place|group|work|term", "role": "who or what this is, in a few plain words", "para_id": "..."}],\n'
        '  "dates": [{"when": "1519", "what": "what happened then", "para_id": "..."}]\n'
        "}\n"
        "Aim for 3-6 concepts, 4-8 claims, 2-5 examples, 3-6 verbatim quotes, and 2-4 misconceptions. `names`: every "
        "person, place, group or work this chunk's story or argument turns on (at most 12). `dates`: at most 6, [] if none."
        % (book["title"], book["by"] or "unknown author", chunk_id, c["title"],
           ", " + c["sections"] if c["sections"] else "", index.render_chunk(chunk_id), chunk_id)
    )


def check_card(card: Any, index: BookIndex, chunk_id: str) -> "list[str]":
    if not isinstance(card, dict): return ["Reading Card must be a JSON object"]
    allowed = {chunk_id}
    valid_pids = set(index.chunk_map[chunk_id]["para_ids"])
    faults: "list[str]" = []
    if not isinstance(card.get("summary"), str) or len(card["summary"].split()) < 10:
        faults.append("summary must be 2-3 clear sentences")
    for field in ("concepts", "claims", "quotes", "misconceptions"):
        if not isinstance(card.get(field), list) or not card[field]:
            faults.append("%s must be a non-empty list" % field)
    for field in ("concepts", "claims", "examples", "misconceptions"):
        for item in card.get(field) or []:
            if not isinstance(item, dict): faults.append("an item in %s is not an object" % field); continue
            pid = str(item.get("para_id", "")).strip()
            if "," in pid:   # (normalize multi-id strings like "c5.p001, c5.p011" to first valid id)
                cand = next((x.strip() for x in pid.split(",") if x.strip() in valid_pids), "")
                if cand: pid = cand; item["para_id"] = cand
            if pid not in valid_pids:
                faults.append("%s references invalid para_id %r (must be in %s)" % (field, pid, chunk_id))
    for q in card.get("quotes") or []:
        if not isinstance(q, dict) or not isinstance(q.get("text"), str) or not isinstance(q.get("para_id"), str):
            faults.append("a quote item lacks para_id or text"); continue
        if _wc(q["text"]) > QUOTE_MAX:
            faults.append("quote in [%s] is %d words (max %d)" % (q["para_id"], _wc(q["text"]), QUOTE_MAX))
            continue
        ok, snapped, err = index.verify_quote(q["para_id"], q["text"], allowed)
        if ok: q["text"] = snapped
        else: faults.append("quote check failed: %s" % err)
    for field, need in (("names", ("name", "role")), ("dates", ("when", "what"))):   # (kept when well formed, never a fault)
        kept = []
        for item in card.get(field) if isinstance(card.get(field), list) else []:
            if not isinstance(item, dict) or not all(isinstance(item.get(k), str) and item[k].strip() for k in need): continue
            if str(item.get("para_id", "")).strip() not in valid_pids: item["para_id"] = ""
            kept.append(item)
        card[field] = kept
    card["chunk_id"] = chunk_id
    return faults


# ---- Stage 2 (Reduce): Backward-Design Course Blueprint ----

STAGE2_SYS = (
    "You are a curriculum architect using Backward Design (Wiggins & McTighe), Bloom's Taxonomy (revised), and "
    "Andragogy (Knowles). Given compact Reading Cards for every chunk of a book, design an ordered sequence of "
    "focused lessons with explicit learning objectives, an acyclic prerequisite graph, common misconceptions, and "
    "strict chunk scope boundaries so no lesson leaks concepts from later lessons. "
    "Respond with JSON only, inside one ```json block."
)


def _fix_series_case(s: str) -> str:
    """Fix ALL-CAPS surname artifacts like 'Reading CARSE' -> 'Reading Carse'."""
    parts = s.split()
    return " ".join(p.title() if len(p) >= 3 and p.isupper() else p for p in parts)


def blueprint_prompt(book: Book, index: BookIndex, cards: "list[dict]") -> str:
    n = words(book)
    want = "3 to 5" if n < 15000 else "5 to 8" if n < 60000 else "8 to 12" if n < 200000 else "10 to 16"
    compact = []
    for c in index.chunks:
        card = next((x for x in cards if x.get("chunk_id") == c["id"]), {})
        terms = [x.get("term", "") for x in card.get("concepts", [])[:8] if isinstance(x, dict)]
        claims = [x.get("claim", "") for x in card.get("claims", [])[:6] if isinstance(x, dict)]
        mis = [x.get("wrong_idea", "") for x in card.get("misconceptions", [])[:4] if isinstance(x, dict)]
        compact.append({
            "chunk_id": c["id"], "chapter": c["title"], "sections": c["sections"], "words": c["words"],
            "summary": card.get("summary", ""), "concepts": terms, "claims": claims, "misconceptions": mis,
        })
    return (
        "Book: \"%s\" by %s (%s). Total words: %d.\n"
        "Design a Backward-Design Course Blueprint of %s units in reading order covering ALL chunks without gaps or "
        "jumping backward. Each unit covers 1 or 2 adjacent chunks.\n\n"
        "Reading Cards:\n```json\n%s\n```\n\n"
        "Return JSON only:\n"
        "{\n"
        '  "series": "Reading Surname (Title Case, e.g. Reading Carse)",\n'
        '  "short": "Short book title",\n'
        '  "year": %d,\n'
        '  "abstract": "2-4 crisp sentences summarizing the whole book: its thesis, scope, and central arc",\n'
        '  "units": [\n'
        "    {\n"
        '      "id": "short-slug",\n'
        '      "title": "Short engaging title",\n'
        '      "question": "One real question a curious adult would ask",\n'
        '      "why_it_matters": "1-2 sentences: why an adult cares in real life",\n'
        '      "enduring_understanding": "The lasting transferable insight",\n'
        '      "objectives": [\n'
        '        {"id": "o1", "bloom": "understand|apply|analyze|evaluate", "statement": "Measurable verb-first objective"}\n'
        "      ],\n"
        '      "prerequisites": ["earlier-unit-id"],\n'
        '      "chunks": ["ch1a"],\n'
        '      "covers": "Chapter One, sections 1-11",\n'
        '      "misconceptions": ["Specific wrong assumption adults bring or form"],\n'
        '      "do_not_introduce": ["Key concepts belonging strictly to LATER units"],\n'
        '      "sketch": "2-3 sentences of what this unit teaches"\n'
        "    }\n"
        "  ]\n"
        "}\n"
        "Rules:\n"
        "- 2 to 3 focused objectives per unit (keep each lesson deep and breathable, never crammed) using valid Bloom levels (%s).\n"
        "- prerequisites may only reference EARLIER unit ids (valid DAG, no forward references).\n"
        "- Every chunk_id must be assigned to a unit in order; do not skip chunks.\n"
        "- do_not_introduce: list 3-6 specific terms from LATER chunks that this unit must NOT leak early."
        % (book["title"], book["by"] or "unknown author", book["year"] or "year unknown", n, want,
           json.dumps(compact, ensure_ascii=False, indent=1), book["year"], ", ".join(BLOOM_LEVELS))
    )


def check_blueprint(bp: Any, index: BookIndex) -> "list[str]":
    if not isinstance(bp, dict): return ["blueprint must be a JSON object"]
    faults: "list[str]" = []
    for k in ("series", "short"):
        if not isinstance(bp.get(k), str) or not bp[k].strip(): faults.append("blueprint lacks %s" % k)
    if isinstance(bp.get("series"), str):
        bp["series"] = _fix_series_case(bp["series"])
    units = bp.get("units")
    if not isinstance(units, list) or len(units) < 2:
        return faults + ["blueprint must have at least 2 units"]

    seen_ids: "set[str]" = set()
    covered_chunks: "set[str]" = set()
    valid_chunks = set(index.chunk_map.keys())
    for i, u in enumerate(units):
        where = "unit %d" % (i + 1)
        if not isinstance(u, dict): faults.append("%s is not an object" % where); continue
        uid = u.get("id")
        if not isinstance(uid, str) or not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", uid):
            faults.append("%s id %r must be a lowercase slug" % (where, uid))
        elif uid in seen_ids:
            faults.append("duplicate unit id %r" % uid)
        for k in ("title", "question", "why_it_matters", "enduring_understanding", "covers", "sketch"):
            if not isinstance(u.get(k), str) or not u[k].strip():
                faults.append("%s lacks %s" % (where, k))
        objs = u.get("objectives")
        if not isinstance(objs, list) or len(objs) < 2 or len(objs) > 4:
            faults.append("%s must have 2 to 4 objectives" % where)
        else:
            oids = set()
            for o in objs:
                if not isinstance(o, dict) or not isinstance(o.get("id"), str) or not isinstance(o.get("statement"), str):
                    faults.append("%s has a malformed objective" % where); continue
                if o.get("bloom") not in BLOOM_LEVELS:
                    faults.append("%s objective %r has invalid bloom %r" % (where, o["id"], o.get("bloom")))
                if o["id"] in oids: faults.append("%s duplicate objective id %r" % (where, o["id"]))
                oids.add(o["id"])
        prereqs = u.get("prerequisites")
        if not isinstance(prereqs, list):
            faults.append("%s prerequisites must be a list" % where)
        else:
            bad_p = [p for p in prereqs if p not in seen_ids]
            if bad_p: faults.append("%s prerequisites %s must refer only to earlier units" % (where, bad_p))
        chs = u.get("chunks")
        if not isinstance(chs, list) or not chs:
            faults.append("%s must name at least one chunk id" % where)
        else:
            bad_c = [c for c in chs if c not in valid_chunks]
            if bad_c: faults.append("%s has unknown chunk ids: %s" % (where, bad_c))
            else: covered_chunks.update(chs)
        if not isinstance(u.get("misconceptions"), list) or not u["misconceptions"]:
            faults.append("%s must list at least one target misconception" % where)
        if not isinstance(u.get("do_not_introduce"), list):
            u["do_not_introduce"] = []
        if isinstance(uid, str): seen_ids.add(uid)

    missing_chunks = [c["id"] for c in index.chunks if c["id"] not in covered_chunks]
    if missing_chunks:
        faults.append("these chunks were not assigned to any unit: %s" % ", ".join(missing_chunks))
    return faults


# ---- Stage 3A: Scoped Lesson Architecture & Verbatim Quote Binding (Marine Corps 3-beat + Text-First) ----

STAGE3A_SYS = (
    "You are an instructional designer planning ONE spoken lesson from scoped source paragraphs using the "
    "Marine Corps briefing structure ('Tell them what you are going to say -> Say it -> Tell them what you said'). "
    "Part 1 is always a brief Lesson Overview announcing the source span, abstract, and learning objectives. "
    "Part 2 opens straight from a distilled or verbatim version of the REAL opening of the assigned text — NEVER "
    "invent a cliché AI hook ('Picture this...', 'Imagine walking into...', 'It is 9:47 on a Tuesday...'). "
    "Every learning objective must be taught AND checked. Every quotation MUST be copied CHARACTER FOR CHARACTER "
    "from one of the tagged [para_id] paragraphs provided — never paraphrase or splice a quote. "
    "Never introduce concepts listed in do_not_introduce. Respond with JSON only, inside one ```json block."
)


def _series_map(bp: Blueprint) -> str:
    return "\n".join(
        "%d. [%s] %s — %s (%s)" % (i + 1, u["id"], u["title"], u["question"], u["covers"])
        for i, u in enumerate(bp["units"])
    )


def outline_prompt(bp: Blueprint, k: int, index: BookIndex, cards: "list[dict]") -> str:
    u = bp["units"][k]
    scoped_txt = index.render_chunks(u["chunks"])
    stem = is_stem_text(scoped_txt)
    prereq_recap = [
        "- %s: %s" % (p["title"], p["enduring_understanding"])
        for p in bp["units"][:k] if p["id"] in u.get("prerequisites", [])
    ]
    cands = []
    for cid in u["chunks"]:
        card = next((x for x in cards if x.get("chunk_id") == cid), {})
        cands.extend(card.get("quotes", []))
    stem_rules = (
        "\n- STEM / DEDUCTIVE MATERIAL DETECTED: set `\"has_worked_example\": true` on 1 to 2 teaching parts "
        "(first a complete worked derivation/construction, then optionally a faded worked example paired with a "
        "`kind: \"faded\"` pause where the learner completes the final step), and `\"has_scene\": true` on 1 to 2 parts "
        "where a geometric figure, graph, or formula diagram makes the idea click visually."
        if stem else ""
    )
    return (
        "Series: %s\n%s\n\n"
        "You are designing Lesson %d: \"%s\" (covers: %s)\n"
        "Question: %s\n"
        "Why it matters: %s\n"
        "Enduring understanding: %s\n"
        "Objectives:\n%s\n"
        "Target misconceptions to address:\n%s\n"
        "DO NOT INTRODUCE (belongs to later lessons): %s\n"
        "%s\n"
        "Pre-verified candidate quotes from Stage 1 (you may use these or pick other exact sentences from the text):\n%s\n\n"
        "Scoped source text (ONLY draw from these paragraphs):\n<source>\n%s\n</source>\n\n"
        "Design a 6-to-8-part lesson outline as JSON:\n"
        "{\n"
        '  "title": "%s",\n'
        '  "question": "%s",\n'
        '  "opening_anchor": "How Part 2 opens directly from the author\'s real opening lines/example in the scoped text",\n'
        '  "parts": [\n'
        "    {\n"
        '      "id": "short-slug",\n'
        '      "title": "Short part title",\n'
        '      "role": "brief|opening|teach|recap",\n'
        '      "objectives": ["o1"],\n'
        '      "goal": "1-2 sentences of what this part covers (grounded in the author\'s actual text and examples)",\n'
        '      "has_worked_example": false,\n'
        '      "has_scene": false,\n'
        '      "quotes": [{"para_id": "c1.p003", "quote": "exact verbatim sentence(s), <=80 words"}],\n'
        '      "pause": {"kind": "predict|check|apply|faded", "objective": "o1", "target": "what this pause asks the learner to predict, verify, complete, or apply"} // or null\n'
        "    }\n"
        "  ]\n"
        "}\n"
        "Rules:\n"
        "- 6 to 8 parts total following the Marine Corps 3-beat spine:\n"
        "  1. Part 1: role=\"brief\", id=\"overview\", title=\"Lesson Overview\", quotes=[], pause=null. Goal: state which book, lesson, and section span this covers, give a 1-2 sentence abstract of this section of the text, and preview all learning objectives clearly aloud.%s\n"
        "  2. Part 2: role=\"opening\", opens directly with a quicker/distilled or verbatim version of the REAL opening of this scoped text (reusing the author's own phrasing, framing, and opening quote when strong — NEVER invent a fictional 'Picture this...' vignette!), and ends with a pause of kind=\"predict\" grounded directly in the real question or tension that opening text raises.\n"
        "  3. Middle parts (Parts 3 to N-1): role=\"teach\", author's text, arguments, and real examples FIRST. Use %s verified verbatim quotes across Parts 2..N-1 (up to 2 short quotes per part when natural).\n"
        "  4. Last part: role=\"recap\", id=\"recap\", title=\"Lesson Recap\", quotes=[], pause=null. Directly mirrors Part 1's objectives ('tell them what you told them'), summarizes the enduring takeaways in the author's terms, and answers the essential question.\n"
        "- Place 3 to 5 total pauses across the lesson (Part 2 predict + 2 to 4 check/apply/faded pauses at the ENDS of teaching parts). Every pause sits at the END of its part after all narration and quotes.\n"
        "- Every unit objective (%s) MUST be covered by >=1 opening/teach part AND >=1 check, faded, or apply pause.\n"
        "- At least two pauses must be kind=\"check\" or \"faded\" (diagnostic checks).%s"
        % (
            bp["series"], _series_map(bp), k + 1, u["title"], u["covers"], u["question"], u["why_it_matters"],
            u["enduring_understanding"],
            "\n".join("- %s (%s): %s" % (o["id"], o["bloom"], o["statement"]) for o in u["objectives"]),
            "\n".join("- %s" % m for m in u["misconceptions"]),
            ", ".join(u.get("do_not_introduce") or []) or "(none)",
            ("Prerequisite units already learned:\n" + "\n".join(prereq_recap) + "\n") if prereq_recap else "",
            json.dumps(cands[:12], ensure_ascii=False, indent=1),
            scoped_txt,
            u["title"], u["question"],
            " Because this is Lesson 1, Part 1 also briefly introduces the author and what kind of book this is in 1 natural sentence." if k == 0 else "",
            "2 to 6" if stem else "4 to 7",
            ", ".join(o["id"] for o in u["objectives"]),
            stem_rules,
        )
    )


def check_outline(ol: Any, unit: UnitPlan, index: BookIndex) -> "list[str]":
    if not isinstance(ol, dict): return ["outline must be a JSON object"]
    faults: "list[str]" = []
    parts = ol.get("parts")
    if not isinstance(parts, list) or len(parts) < 6 or len(parts) > 9:
        return ["outline must have 6 to 8 parts (brief -> opening -> teach parts -> recap)"]

    allowed = set(unit["chunks"])
    obj_ids = {o["id"] for o in unit["objectives"]}
    taught_objs: "set[str]" = set()
    checked_objs: "set[str]" = set()
    seen_pids: "set[str]" = set()
    quote_count = 0
    check_count = 0

    for i, p in enumerate(parts):
        where = "part %d" % (i + 1)
        if not isinstance(p, dict): faults.append("%s is not an object" % where); continue
        pid = p.get("id")
        if not isinstance(pid, str) or not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", pid):
            faults.append("%s id %r must be a lowercase slug" % (where, pid))
        elif pid in seen_pids:
            faults.append("duplicate part id %r" % pid)
        else:
            seen_pids.add(pid); where = "part %r" % pid
        if not isinstance(p.get("title"), str) or not p["title"].strip():
            faults.append("%s lacks title" % where)
        if not isinstance(p.get("goal"), str) or not p["goal"].strip():
            faults.append("%s lacks goal" % where)
        p_objs = [o for o in (p.get("objectives") or []) if o in obj_ids]
        if p.get("role") in ("opening", "teach"): taught_objs.update(p_objs)

        qs = p.get("quotes") or []
        if not isinstance(qs, list): faults.append("%s quotes must be a list" % where); qs = []
        if len(qs) > MAX_QUOTES_PER_PART:
            faults.append("%s has %d quotes (at most %d per part)" % (where, len(qs), MAX_QUOTES_PER_PART))
        for q in qs:
            if not isinstance(q, dict) or not isinstance(q.get("para_id"), str) or not isinstance(q.get("quote"), str):
                faults.append("%s has malformed quote" % where); continue
            if _wc(q["quote"]) > QUOTE_MAX:
                faults.append("%s quote is %d words (max %d)" % (where, _wc(q["quote"]), QUOTE_MAX)); continue
            ok, snapped, err = index.verify_quote(q["para_id"], q["quote"], allowed)
            if ok:
                q["quote"] = snapped
                q["cite"] = index.cite_for(q["para_id"])
                quote_count += 1
            else:
                faults.append("%s quote invalid: %s" % (where, err))

        pause = p.get("pause")
        if isinstance(pause, dict):
            kind = pause.get("kind")
            if kind not in PAUSE_KINDS:
                faults.append("%s pause kind %r must be one of %s" % (where, kind, PAUSE_KINDS))
            if kind in ("check", "apply", "faded"):
                if kind in ("check", "faded"): check_count += 1
                po = pause.get("objective")
                if po in obj_ids: checked_objs.add(po)
                else: faults.append("%s %s pause must tag a valid objective id (%s)" % (where, kind, sorted(obj_ids)))

    has_we = any(isinstance(p, dict) and p.get("has_worked_example") for p in parts)
    min_q = 2 if has_we else 3
    if parts[0].get("role") != "brief":
        faults.append("part 1 must have role='brief' (Lesson Overview: source span, abstract, and learning objectives)")
    if parts[0].get("pause") is not None:
        faults.append("part 1 (brief) must have pause=null")
    if parts[0].get("quotes"):
        faults.append("part 1 (brief) must have quotes=[]")
    if parts[1].get("role") != "opening":
        faults.append("part 2 must have role='opening' (distilled/verbatim real opening of the assigned text)")
    if not isinstance(parts[1].get("pause"), dict) or parts[1]["pause"].get("kind") != "predict":
        faults.append("part 2 (opening) must have a pause with kind='predict' grounded in the text's real opening")
    if parts[-1].get("role") != "recap":
        faults.append("last part must have role='recap' (Lesson Recap summarizing Part 1's objectives)")
    if parts[-1].get("pause") is not None:
        faults.append("last part (recap) must have pause=null")
    if quote_count < min_q or quote_count > 8:
        faults.append("lesson has %d verified quotes (need %d to 7)" % (quote_count, min_q))
    if check_count < 2:
        faults.append("lesson needs at least 2 diagnostic 'check' or 'faded' pauses (has %d)" % check_count)
    untaught = sorted(obj_ids - taught_objs)
    if untaught: faults.append("objectives not covered by any opening/teach part: %s" % untaught)
    unchecked = sorted(obj_ids - checked_objs)
    if unchecked: faults.append("objectives not covered by any check/apply pause: %s" % unchecked)
    return faults


# ---- Stage 3B: Spoken Voice Narration & Surgical Part-Level Repair ----

def narration_system() -> str:
    return (
        _guide_text()
        + "\n\n## Your current task: Spoken Narration ONLY\n"
        "You are writing ONLY the spoken narration (`say` steps) and each quotation's `plain` translation for a "
        "pre-approved outline whose verbatim quotes are ALREADY locked in. Do NOT rewrite or re-type quotes: place "
        "each quote using its exact marker `{\"quote_idx\": 0, \"plain\": \"Said another way: ...\"}`. "
        "Do NOT write Thinking Pause questions or Socrates questions yet (a separate pass handles assessments). "
        "Focus 100% on a warm, natural, Grant-Sanderson spoken human voice. Respond with JSON only in one ```json block."
    )


def narration_prompt(bp: Blueprint, k: int, ol: dict, index: BookIndex) -> str:
    u = bp["units"][k]
    want_we = any(isinstance(p, dict) and p.get("has_worked_example") for p in ol.get("parts") or [])
    want_sc = any(isinstance(p, dict) and p.get("has_scene") for p in ol.get("parts") or [])
    extra_schema = ""
    extra_rules = ""
    if want_we:
        extra_schema += (
            ',\n        {"worked_example": {"title": "Short title", "problem": "Concrete problem statement", '
            '"steps": [{"label": "Step 1", "math": "Concrete step or formula", "why": "Plain-English reason"}], '
            '"faded_from": 3}, "say": "Warm spoken walkthrough of the revealed steps (never spoil a faded step!)"}'
        )
        extra_rules += (
            "\n- For any part with `has_worked_example: true`, include a `worked_example` step with 2 to 5 clear numbered "
            "`steps` (each having `label`, `math`, and `why`) plus a concise spoken `say` intro. If that part's pause has "
            "`kind: \"faded\"`, set `faded_from` to the 1-based step number the learner must complete (and do NOT reveal that step in `say`)."
        )
    if want_sc:
        extra_schema += (
            ',\n        {"say": "Narration referring to the diagram", "scene": "A = Dot([-1.2, -0.5, 0])\\n...", '
            '"scene_caption": "One-sentence caption naming what to notice in the figure"}'
        )
        extra_rules += (
            "\n- For any part with `has_scene: true`, attach a short ManimCE `scene` script (using `self.add(...)`, "
            "colors `BLACK`/`DARK_GREY`/`GREY`/`LIGHT_GREY`, points inside x in [-3.4, 3.4] and y in [-1.5, 1.5], non-overlapping "
            "labels) and a 1-sentence `scene_caption` to a `say` or `worked_example` step in that part."
        )
    return (
        "Series map (only refer to other lessons by what this map says, and always call them 'lessons'):\n%s\n\n"
        "Lesson %d: \"%s\" — %s\n"
        "DO NOT MENTION these later-lesson concepts: %s\n\n"
        "Approved Outline (with locked verbatim quotes):\n```json\n%s\n```\n\n"
        "Scoped source text (for exact fidelity while narrating):\n<source>\n%s\n</source>\n\n"
        "Write the spoken narration as JSON:\n"
        "{\n"
        '  "parts": [\n'
        "    {\n"
        '      "id": "exact-part-id-from-outline",\n'
        '      "steps": [\n'
        '        {"say": "A rich, flowing spoken lecture paragraph (3-8 sentences, up to ~200 words — the player paginates automatically)"},\n'
        '        {"quote_idx": 0, "plain": "Said another way: ... (only if this part has quote 0 in outline)"}%s\n'
        "      ]\n"
        "    }\n"
        "  ]\n"
        "}\n"
        "Rules:\n"
        "- Match every part id in order. Write 1,200 to 2,000 words total across all `say` steps (1 to 3 rich paragraphs per part).\n"
        "- Let each `say` step flow naturally as a full thought (up to ~220 words — the player paginates and underlines each sentence aloud).\n"
        "- Every part that has quotes in the outline MUST include `{\"quote_idx\": i, \"plain\": \"Said another way: ...\"}` for each quote index 0..N-1.\n"
        "- Every `plain` must start with \"Said another way: \" and restate ONLY what that quote says (no extra examples or claims).\n"
        "- Part 1 (role=\"brief\", Lesson Overview): 60 to 120 words in natural spoken prose — tell the listener plainly which book, lesson, and section span this is from, give a 1-2 sentence abstract of this section of the text, and preview all learning objectives clearly aloud.\n"
        "- Part 2 (role=\"opening\"): open straight from a distilled or verbatim version of the REAL opening of the scoped source text, reusing the author's phrasing and opening example/quote as much as possible. NEVER write 'Picture this...', 'Imagine walking into...', 'Picture your...', or 'It is 9:47 on a Tuesday...'.\n"
        "- Middle parts (role=\"teach\"): lead with the author's own text, examples, and arguments before ever reaching for an outside comparison.\n"
        "- Final part (role=\"recap\", Lesson Recap): 70 to 155 words — mirror Part 1's objectives ('tell them what you told them'), pull together the lasting takeaways in the author's terms, and answer the essential question.\n"
        "- No em dashes, no markdown, no bullet lists, no banned AI phrases or hook tropes, no double negatives.%s"
        % (_series_map(bp), k + 1, u["title"], u["question"],
           ", ".join(u.get("do_not_introduce") or []) or "(none)",
           json.dumps(ol, ensure_ascii=False, indent=1),
           index.render_chunks(u["chunks"]),
           extra_schema,
           extra_rules)
    )


def _check_spoken_text(text: str, where: str, forbidden: "list[str]", allow_chapter_ref: bool = False) -> "list[str]":
    faults: "list[str]" = []
    low = text.lower()
    for w in AI_WORDS:
        if w in low: faults.append("%s uses banned phrase %r" % (where, w))
    m_hk = AI_HOOK_RE.search(text)
    if m_hk:
        faults.append("%s uses cliché AI hook %r (open from the real source text instead)" % (where, m_hk.group(0).strip()))
    if re.search(r"(^|\n)\s*([-*\u2022]|\d+\.)\s|\*\*|#", text):
        faults.append("%s contains markdown or a list" % where)
    if not allow_chapter_ref:
        m_ref = LESSON_REF_BAD.search(text)
        if m_ref:
            faults.append("%s says %r (call other lessons 'lessons', not sections/chapters)" % (where, m_ref.group(0)))
    m_wr = WRITTEN_LEAK.search(text)
    if m_wr:
        faults.append("%s says %r (this is a spoken voice lesson — never say 'write' or break the fourth wall about pedagogy/quizzes)" % (where, m_wr.group(0)))
    for term in forbidden:
        t = term.strip()
        if len(t) >= 4 and re.search(r"\b" + re.escape(t.lower()) + r"\b", low):
            faults.append("%s leaks out-of-scope later-lesson concept %r" % (where, t))
    return faults


def check_narration(nar: Any, ol: dict, unit: UnitPlan) -> "tuple[list[str], set[str]]":
    """Validate narration; normalize trivial typography in-place. Returns (faults, bad_part_ids)."""
    if not isinstance(nar, dict) or not isinstance(nar.get("parts"), list):
        return ["narration must be {\"parts\": [...]}"], set()
    ol_parts = {p["id"]: p for p in ol["parts"]}
    expected_ids = [p["id"] for p in ol["parts"]]
    got_ids = [p.get("id") for p in nar["parts"] if isinstance(p, dict)]
    if got_ids != expected_ids:
        return ["part ids %s do not match outline %s" % (got_ids, expected_ids)], set()

    faults: "list[str]" = []
    bad_parts: "set[str]" = set()
    forbidden = [x for x in (unit.get("do_not_introduce") or []) if isinstance(x, str)]
    total_words = 0

    for p in nar["parts"]:
        pid = p["id"]
        op = ol_parts[pid]
        steps = p.get("steps") if isinstance(p.get("steps"), list) else p.get("flow")
        if isinstance(steps, list):
            steps = [st for st in steps if not (isinstance(st, dict) and not st)]
            p["steps"] = steps
        if not isinstance(steps, list) or not steps:
            faults.append("part %r has no steps (use {\"id\": ..., \"steps\": [...]})" % pid); bad_parts.add(pid); continue
        want_q = len(op.get("quotes") or [])
        got_q: "set[int]" = set()
        say_count = 0
        for st in steps:
            if not isinstance(st, dict):
                faults.append("part %r has a non-object step" % pid); bad_parts.add(pid); continue
            if "say" not in st and isinstance(st.get("text"), str) and st["text"].strip():
                st["say"] = st.pop("text")
            if "quote_idx" not in st and isinstance(st.get("quote"), str) and want_q == 1:
                st["quote_idx"] = 0
            if isinstance(st.get("worked_example"), dict):
                we = st["worked_example"]
                we_f = visuals.check_worked_example(we, "part %r worked_example" % pid)
                if we_f:
                    faults.extend(we_f); bad_parts.add(pid)
                else:
                    say_count += 1
                    if isinstance(st.get("say"), str) and st["say"].strip():
                        st["say"] = normalize_spoken(st["say"])
                        total_words += _wc(st["say"])
                        pf = _check_spoken_text(st["say"], "part %r worked_example say" % pid, forbidden)
                        if pf: faults.extend(pf); bad_parts.add(pid)
                    else:
                        total_words += _wc(visuals.worked_example_speech(we))
            elif isinstance(st.get("say"), str):
                st["say"] = normalize_spoken(st["say"])
                say_count += 1
                w = _wc(st["say"])
                total_words += w
                if w > SAY_MAX:
                    faults.append("part %r has a say step of %d words (max %d): %r…" % (pid, w, SAY_MAX, st["say"][:60]))
                    bad_parts.add(pid)
                pf = _check_spoken_text(st["say"], "part %r" % pid, forbidden)
                if pf: faults.extend(pf); bad_parts.add(pid)
            elif "quote_idx" in st:
                qi = st.get("quote_idx")
                if not isinstance(qi, int) or qi < 0 or qi >= want_q:
                    faults.append("part %r has invalid quote_idx %r" % (pid, qi)); bad_parts.add(pid); continue
                got_q.add(qi)
                pl = st.get("plain")
                if not isinstance(pl, str) or not pl.strip():
                    faults.append("part %r quote %d lacks plain" % (pid, qi)); bad_parts.add(pid)
                else:
                    st["plain"] = normalize_spoken(pl)
                    if not st["plain"].startswith("Said another way: "):
                        st["plain"] = "Said another way: " + re.sub(r"^said another way[:,\s-]+", "", st["plain"], flags=re.I)
                    pf = _check_spoken_text(st["plain"], "part %r plain" % pid, forbidden)
                    if pf: faults.extend(pf); bad_parts.add(pid)
            else:
                faults.append("part %r has a step with neither say, worked_example, nor quote_idx" % pid); bad_parts.add(pid)
            if isinstance(st.get("scene"), str) and st["scene"].strip():
                aspect = 0.38 if isinstance(st.get("worked_example"), dict) else 0.42
                ok_sc, sc_errs, sc_fr = visuals.validate_scene(st["scene"], aspect=aspect)
                if not ok_sc:
                    faults.append("part %r scene invalid: %s" % (pid, "; ".join(sc_errs[:2])))
                    bad_parts.add(pid)
                elif sc_fr is not None:
                    fj = visuals.frame_to_json(sc_fr)
                    if fj: st["scene_frame"] = fj
                if isinstance(st.get("scene_caption"), str):
                    st["scene_caption"] = normalize_spoken(st["scene_caption"])
        if say_count == 0:
            faults.append("part %r needs at least one say step" % pid); bad_parts.add(pid)
        if len(got_q) != want_q:
            faults.append("part %r must include quote_idx 0..%d" % (pid, want_q - 1)); bad_parts.add(pid)

    if total_words < MIN_WORDS:
        faults.append("total spoken narration is only %d words (target 1,200-2,000)" % total_words)
    elif total_words > MAX_WORDS:
        faults.append("total spoken narration is %d words (target 1,200-2,000; trim repetition)" % total_words)
    return faults, bad_parts


def repair_parts_prompt(ol: dict, nar: dict, bad_ids: "set[str]", faults: "list[str]") -> str:
    """Surgical repair: regenerate ONLY the failing parts instead of the entire 1,200-word lesson."""
    ol_sub = [p for p in ol["parts"] if p["id"] in bad_ids]
    nar_sub = [p for p in nar["parts"] if p["id"] in bad_ids]
    return (
        "Fix ONLY these failing parts of the lesson (do not rewrite other parts):\n"
        "- %s\n\n"
        "Outline for those parts:\n```json\n%s\n```\n\n"
        "Current drafts of those parts:\n```json\n%s\n```\n\n"
        "Return JSON only with the fixed parts:\n"
        '{"parts": [{"id": "...", "steps": [...]}]}'
        % ("\n- ".join(faults), json.dumps(ol_sub, ensure_ascii=False, indent=1),
           json.dumps(nar_sub, ensure_ascii=False, indent=1))
    )


def render_spoken_script(ol: dict, nar: dict) -> str:
    """Render the complete spoken lesson (with verified quotes spliced in) for Stage 3C."""
    ol_map = {p["id"]: p for p in ol["parts"]}
    out = []
    for p in nar["parts"]:
        op = ol_map[p["id"]]
        out.append("[%s] %s (role=%s, objectives=%s)" % (p["id"], op["title"], op.get("role", "teach"), op.get("objectives", [])))
        for st in p["steps"]:
            if isinstance(st.get("worked_example"), dict):
                we = st["worked_example"]
                out.append("  WORKED_EXAMPLE:\n    " + visuals.worked_example_summary(we, we.get("faded_from")).replace("\n", "\n    "))
                if st.get("say"): out.append("  SAY: %s" % st["say"])
            elif "say" in st:
                out.append("  SAY: %s" % st["say"])
            elif "quote_idx" in st:
                q = op["quotes"][st["quote_idx"]]
                out.append("  QUOTE (%s): \"%s\"" % (q.get("cite", ""), q["quote"]))
                out.append("  PLAIN: %s" % st["plain"])
            if st.get("scene_caption"):
                out.append("  DIAGRAM: %s" % st["scene_caption"])
        if isinstance(op.get("pause"), dict):
            out.append("  >> PAUSE SLOT HERE: kind=%s, objective=%s, target=%s"
                       % (op["pause"].get("kind"), op["pause"].get("objective"), op["pause"].get("target")))
    return "\n".join(out)


# ---- Stage 3C: Mastery, Misconception & Retrieval Pack (fed ONLY finished narration!) ----

STAGE3C_SYS = (
    "You are an assessment and pedagogy specialist designing Thinking Pauses, Socrates oral-exam questions, and "
    "spaced-retrieval cards for a completed spoken lesson. CRITICAL RULE: You are given ONLY the lesson's actual "
    "spoken text — NEVER test or put into look_for any concept, term, or example that was not explicitly taught "
    "BEFORE that point in the lesson. Distinguish pre-instruction 'predict' guesses (never graded wrong) from "
    "post-instruction 'check' mastery items (NEVER say 'any honest answer counts' for a check — specify the exact "
    "reasoning required, 1-2 realistic misconceptions, and a gentle hint). Respond with JSON only in one ```json block."
)


def assessment_prompt(unit: UnitPlan, ol: dict, nar: dict) -> str:
    slots = [
        {"part_id": p["id"], "kind": p["pause"]["kind"], "objective": p["pause"].get("objective", ""),
         "target": p["pause"].get("target", "")}
        for p in ol["parts"] if isinstance(p.get("pause"), dict)
    ]
    return (
        "Unit: \"%s\" — %s\n"
        "Objectives:\n%s\n"
        "Known misconceptions:\n%s\n"
        "DO NOT MENTION: %s\n\n"
        "Finished spoken lesson (your ONLY allowed knowledge base for rubrics):\n<lesson>\n%s\n</lesson>\n\n"
        "Pause slots to fill:\n```json\n%s\n```\n\n"
        "Return JSON only:\n"
        "{\n"
        '  "pauses": [\n'
        "    {\n"
        '      "part_id": "exact part_id",\n'
        '      "kind": "predict|check|apply",\n'
        '      "objective": "o1 or empty for predict",\n'
        '      "think": "One crisp question naming the concept explicitly (never vague \'that\')",\n'
        '      "look_for": "What a strong answer contains, grounded ONLY in steps BEFORE this pause",\n'
        '      "misconceptions": ["Specific wrong mental model to catch (empty list allowed for predict)"],\n'
        '      "hint": "A gentle 1-sentence nudge that guides without giving the answer away"\n'
        "    }\n"
        "  ],\n"
        '  "socrates": [\n'
        "    {\n"
        '      "ask": "Oral-exam question (1: explain in own words; 2: apply to life; 3: counter someone who gets it wrong; 4: connect two ideas)",\n'
        '      "parts": ["part-id-that-teaches-it"],\n'
        '      "objective": "o1",\n'
        '      "look_for": "Grounded strictly in those listed parts",\n'
        '      "misconceptions": ["Common wrong answer"]\n'
        "    }\n"
        "  ],\n"
        '  "retrieval": [\n'
        "    {\n"
        '      "objective": "o1",\n'
        '      "part": "part-id",\n'
        '      "prompt": "Short standalone recall/application question for spaced review days later",\n'
        '      "answer": "Concise 1-2 sentence model answer"\n'
        "    }\n"
        "  ]\n"
        "}\n"
        "Rules:\n"
        "- Fill EVERY pause slot above in order, keeping its exact part_id and kind.\n"
        "- SPOKEN BREVITY (CRITICAL): Every `think` prompt MUST be ONE crisp, natural spoken question (at most 32 words, 1 to 2 short sentences, at most 2 question marks) that a listener can hold in their head and answer aloud. NEVER pack multi-part exam checklists ('first... then answer two probes... and which...') into one pause, and NEVER say 'write' or 'write down'!\n"
        "- Every `hint` MUST be ONE short spoken nudge (<= 25 words) referencing ONLY ideas and examples already spoken BEFORE that pause slot.\n"
        "- For kind=\"predict\": welcome spoken guesses naturally (never lecture about why guessing wrong is useful).\n"
        "- For kind=\"check\": NEVER write 'any honest answer counts' — give concrete diagnostic criteria, >=1 misconception, and a hint.\n"
        "- Write exactly 4 socrates questions covering ALL unit objectives (%s), each naming ONLY parts that actually teach its look_for.\n"
        "- Write 3 to 5 retrieval cards."
        % (
            unit["title"], unit["question"],
            "\n".join("- %s (%s): %s" % (o["id"], o["bloom"], o["statement"]) for o in unit["objectives"]),
            "\n".join("- %s" % m for m in unit["misconceptions"]),
            ", ".join(unit.get("do_not_introduce") or []) or "(none)",
            render_spoken_script(ol, nar),
            json.dumps(slots, ensure_ascii=False, indent=1),
            ", ".join(o["id"] for o in unit["objectives"]),
        )
    )


def check_assessments(ass: Any, unit: UnitPlan, ol: dict) -> "list[str]":
    if not isinstance(ass, dict): return ["assessments must be a JSON object"]
    faults: "list[str]" = []
    valid_parts = {p["id"] for p in ol["parts"]}
    obj_ids = {o["id"] for o in unit["objectives"]}
    forbidden = [x for x in (unit.get("do_not_introduce") or []) if isinstance(x, str)]
    want_slots = [(p["id"], p["pause"]["kind"]) for p in ol["parts"] if isinstance(p.get("pause"), dict)]

    pauses = ass.get("pauses")
    if not isinstance(pauses, list) or len(pauses) != len(want_slots):
        faults.append("need exactly %d pauses matching outline slots (got %s)" % (len(want_slots), len(pauses) if isinstance(pauses, list) else "none"))
    else:
        for (wpid, wkind), ps in zip(want_slots, pauses):
            if not isinstance(ps, dict): faults.append("pause for %r is not an object" % wpid); continue
            if ps.get("part_id") != wpid: faults.append("expected pause for part %r, got %r" % (wpid, ps.get("part_id")))
            if ps.get("kind") != wkind: faults.append("pause %r kind must be %r" % (wpid, wkind))
            for k in ("think", "look_for"):
                if not isinstance(ps.get(k), str) or not ps[k].strip():
                    faults.append("pause %r lacks %s" % (wpid, k))
                else:
                    ps[k] = normalize_spoken(ps[k])
                    faults.extend(_check_spoken_text(ps[k], "pause %r %s" % (wpid, k), forbidden))
            th = ps.get("think") or ""
            if _wc(th) > THINK_MAX:
                faults.append("pause %r think is %d words (max %d — keep it ONE crisp spoken question, never a multi-part exam)" % (wpid, _wc(th), THINK_MAX))
            if th.count("?") > 2:
                faults.append("pause %r think asks %d questions at once (max 2 — ask one focused spoken question)" % (wpid, th.count("?")))
            if isinstance(ps.get("hint"), str) and ps["hint"].strip():
                ps["hint"] = normalize_spoken(ps["hint"])
                faults.extend(_check_spoken_text(ps["hint"], "pause %r hint" % wpid, forbidden))
                if _wc(ps["hint"]) > HINT_MAX:
                    faults.append("pause %r hint is %d words (max %d — keep it one short spoken nudge)" % (wpid, _wc(ps["hint"]), HINT_MAX))
            if wkind in ("check", "faded"):
                if "any honest" in (ps.get("look_for") or "").lower():
                    faults.append("diagnostic %r pause %r must NOT say 'any honest answer counts'" % (wkind, wpid))
                if not isinstance(ps.get("misconceptions"), list) or not ps["misconceptions"]:
                    faults.append("%s pause %r needs at least one misconception" % (wkind, wpid))
                if not isinstance(ps.get("hint"), str) or not ps["hint"].strip():
                    faults.append("%s pause %r needs a non-empty hint" % (wkind, wpid))

    soc = ass.get("socrates")
    covered_objs: "set[str]" = set()
    if not isinstance(soc, list) or len(soc) != 4:
        faults.append("need exactly 4 socrates questions")
    else:
        for i, q in enumerate(soc, 1):
            if not isinstance(q, dict) or not isinstance(q.get("ask"), str) or not isinstance(q.get("look_for"), str):
                faults.append("socrates %d lacks ask or look_for" % i); continue
            q["ask"] = re.sub(r"^\s*\(?\d+\)?[.)]?\s+", "", normalize_spoken(q["ask"]))
            q["look_for"] = normalize_spoken(q["look_for"])
            bad = [x for x in (q.get("parts") or []) if x not in valid_parts]
            if not q.get("parts") or bad:
                faults.append("socrates %d names invalid parts: %s" % (i, bad or "none"))
            if q.get("objective") in obj_ids: covered_objs.add(q["objective"])
            faults.extend(_check_spoken_text(q["ask"] + " " + q["look_for"], "socrates %d" % i, forbidden))
    if obj_ids - covered_objs:
        faults.append("socrates questions do not cover all objectives; missing: %s" % sorted(obj_ids - covered_objs))

    ret = ass.get("retrieval")
    if not isinstance(ret, list) or len(ret) < 3:
        faults.append("need 3 to 5 retrieval cards")
    else:
        for i, r in enumerate(ret, 1):
            if not isinstance(r, dict) or not isinstance(r.get("prompt"), str) or not isinstance(r.get("answer"), str):
                faults.append("retrieval %d lacks prompt or answer" % i)
            elif r.get("part") not in valid_parts:
                faults.append("retrieval %d names invalid part %r" % (i, r.get("part")))
    return faults


# ---- Assembly (Outline + Narration + Assessments -> Lesson dict) ----

def assemble_lesson(ol: dict, nar: dict, ass: dict) -> dict:
    """Deterministically splice locked verbatim quotes, spoken narration, and end-of-part typed pauses.
    Every Thinking Pause is placed as its own standalone step at the END of its part (after ALL say and quote steps
    in that part), guaranteeing causal consistency with Stage 3C and clean quote-to-explanation flow."""
    ol_map = {p["id"]: p for p in ol["parts"]}
    pause_map = {p["part_id"]: p for p in ass["pauses"]}
    parts_out = []
    for np in nar["parts"]:
        pid = np["id"]
        op = ol_map[pid]
        ps = pause_map.get(pid)
        flow = []
        for st in np["steps"]:
            if isinstance(st.get("worked_example"), dict):
                step_out: "dict[str, Any]" = {"worked_example": st["worked_example"]}
                if st.get("say"): step_out["say"] = st["say"]
                for sk in ("scene", "scene_caption", "scene_frame"):
                    if st.get(sk): step_out[sk] = st[sk]
                flow.append(step_out)
            elif "say" in st:
                step_out = {"say": st["say"]}
                for sk in ("scene", "scene_caption", "scene_frame"):
                    if st.get(sk): step_out[sk] = st[sk]
                flow.append(step_out)
            elif "quote_idx" in st:
                q = op["quotes"][st["quote_idx"]]
                q_out: "dict[str, Any]" = {
                    "quote": q["quote"],
                    "source": "book",
                    "cite": q.get("cite", ""),
                    "para_id": q["para_id"],
                    "plain": st["plain"],
                }
                for sk in ("scene", "scene_caption", "scene_frame"):
                    if st.get(sk): q_out[sk] = st[sk]
                flow.append(q_out)
        if ps:
            step = {
                "kind": ps["kind"],
                "think": ps["think"],
                "look_for": ps["look_for"],
            }
            if ps.get("objective"): step["objective"] = ps["objective"]
            if ps.get("misconceptions"): step["misconceptions"] = ps["misconceptions"]
            if ps.get("hint"): step["hint"] = ps["hint"]
            flow.append(step)
        parts_out.append({
            "id": pid,
            "title": op["title"],
            "objectives": op.get("objectives") or [],
            "flow": flow,
        })
    return {
        "title": ol["title"],
        "question": ol["question"],
        "parts": parts_out,
        "socrates": ass["socrates"],
        "retrieval": ass["retrieval"],
    }


# ---- Stage 4: Scoped Fidelity & Blind-Learner Audit + Targeted Patch ----

STAGE4_SYS = (
    "You are a strict pedagogy and fidelity editor checking ONE finished lesson ONLY against its scoped source "
    "paragraphs. Do not nitpick style or taste. Flag ONLY real defects: "
    "(1) factual error, invented biography, or flattened edge vs the scoped source; "
    "(2) a 'plain' that contradicts or adds claims beyond its quote; "
    "(3) spoken-audio traps (double negatives, ambiguous pronouns, aphorism stacking, or cliché fabricated AI hooks like 'Picture this...' instead of opening from the real source text); "
    "(4) a pause, hint, or socrates look_for that expects something NOT taught earlier in the lesson; "
    "(5) broken Marine Corps alignment: Part 1 (Lesson Overview) fails to preview the real scope/objectives, Part 2 ignores the real opening of the source text, or the final Lesson Recap fails to summarize what was actually taught; "
    "(6) written-worksheet phrasing ('write a guess'), pedagogy meta-talk ('you will be asked'), or multi-part exam questions (>35 words) inside a spoken Thinking Pause; "
    "(7) cross-part continuity contradictions in a running example (flag EVERY part whose narration or look_for repeats the contradicted detail). "
    "If the lesson is solid, return an empty issues list. Respond with JSON only in one ```json block."
)


def audit_prompt(bp: Blueprint, k: int, draft: dict, index: BookIndex) -> str:
    u = bp["units"][k]
    return (
        "Series map:\n%s\n\n"
        "Scoped source paragraphs for Lesson %d (\"%s\"):\n<source>\n%s\n</source>\n\n"
        "Draft lesson:\n```json\n%s\n```\n\n"
        "Return JSON only:\n"
        '{"issues": [{"where": "part-id or socrates", "problem": "specific defect", "fix": "concrete minimal fix"}]}\n'
        "Return at most 6 genuinely important issues (or [] if clean)."
        % (_series_map(bp), k + 1, u["title"], index.render_chunks(u["chunks"]),
           json.dumps(draft, ensure_ascii=False, indent=1))
    )


def check_audit(r: Any) -> "list[str]":
    if not isinstance(r, dict) or not isinstance(r.get("issues"), list):
        return ['audit must be {"issues": [...]}']
    return []


def patch_prompt(draft: dict, issues: "list[dict]", bad_parts: "set[str]", fix_socrates: bool) -> str:
    sub_parts = [p for p in draft["parts"] if p["id"] in bad_parts]
    payload: "dict[str, Any]" = {}
    if sub_parts: payload["parts"] = sub_parts
    if fix_socrates: payload["socrates"] = draft["socrates"]
    return (
        "Apply ONLY these editor fixes to the listed parts/socrates below. Keep all verbatim `quote`, `cite`, and "
        "`para_id` fields EXACTLY unchanged! Keep every `say` <= 240 words and preserve `plain`, `kind`, `think`, "
        "`look_for`, `misconceptions`, and `hint`.\n\n"
        "Issues to fix:\n- %s\n\n"
        "Current JSON to patch:\n```json\n%s\n```\n\n"
        "Return JSON only with the patched keys (%s)."
        % (
            "\n- ".join("(%s) %s Fix: %s" % (x.get("where", "?"), x.get("problem", ""), x.get("fix", "")) for x in issues),
            json.dumps(payload, ensure_ascii=False, indent=1),
            ", ".join(payload.keys()),
        )
    )


def apply_patch(draft: dict, patched: Any, bad_parts: "set[str]", fix_socrates: bool, unit: UnitPlan, index: BookIndex) -> "tuple[dict | None, list[str]]":
    if not isinstance(patched, dict): return None, ["patch must be a JSON object"]
    out = json.loads(json.dumps(draft))
    allowed = set(unit["chunks"])
    forbidden = [x for x in (unit.get("do_not_introduce") or []) if isinstance(x, str)]
    faults: "list[str]" = []

    if bad_parts:
        pp = patched.get("parts")
        if not isinstance(pp, list): return None, ["patch lacks 'parts' list"]
        by_id = {p["id"]: p for p in pp if isinstance(p, dict) and isinstance(p.get("id"), str)}
        for i, orig in enumerate(out["parts"]):
            pid = orig["id"]
            if pid not in bad_parts: continue
            if pid not in by_id: faults.append("patched parts missing %r" % pid); continue
            cand = by_id[pid]
            if not isinstance(cand.get("flow"), list) or not cand["flow"]:
                faults.append("patched part %r has empty flow" % pid); continue
            # Lock verbatim quotes from original if model kept para_id, or verify strictly
            orig_quotes = {s.get("para_id"): s for s in orig["flow"] if isinstance(s, dict) and "quote" in s}
            for s in cand["flow"]:
                if not isinstance(s, dict): faults.append("patched part %r has non-object step" % pid); continue
                if isinstance(s.get("say"), str):
                    s["say"] = normalize_spoken(s["say"])
                    if _wc(s["say"]) > SAY_MAX:
                        faults.append("patched part %r say is %d words (max %d)" % (pid, _wc(s["say"]), SAY_MAX))
                    faults.extend(_check_spoken_text(s["say"], "patched %r" % pid, forbidden))
                if isinstance(s.get("quote"), str):
                    qid = s.get("para_id", "")
                    if qid in orig_quotes:
                        s["quote"] = orig_quotes[qid]["quote"]
                        s["cite"] = orig_quotes[qid]["cite"]
                    else:
                        ok, snapped, err = index.verify_quote(qid, s["quote"], allowed)
                        if ok: s["quote"] = snapped
                        else: faults.append("patched part %r quote error: %s" % (pid, err))
                    if isinstance(s.get("plain"), str):
                        s["plain"] = normalize_spoken(s["plain"])
                        if not s["plain"].startswith("Said another way: "):
                            s["plain"] = "Said another way: " + re.sub(r"^said another way[:,\s-]+", "", s["plain"], flags=re.I)
                        faults.extend(_check_spoken_text(s["plain"], "patched %r plain" % pid, forbidden))
                for k in ("think", "look_for", "hint"):
                    if isinstance(s.get(k), str): s[k] = normalize_spoken(s[k])
            cand["title"] = cand.get("title") or orig["title"]
            cand["objectives"] = orig.get("objectives") or []
            out["parts"][i] = cand

    if fix_socrates:
        sc = patched.get("socrates")
        valid_ids = {p["id"] for p in out["parts"]}
        if not isinstance(sc, list) or len(sc) != 4:
            faults.append("patched socrates must have 4 questions")
        else:
            for q in sc:
                if not isinstance(q, dict) or not isinstance(q.get("ask"), str) or not isinstance(q.get("look_for"), str):
                    faults.append("patched socrates item invalid"); continue
                if not q.get("parts") or any(x not in valid_ids for x in q["parts"]):
                    faults.append("patched socrates references invalid parts")
                q["ask"] = re.sub(r"^\s*\(?\d+\)?[.)]?\s+", "", normalize_spoken(q["ask"]))
                q["look_for"] = normalize_spoken(q["look_for"])
            out["socrates"] = sc

    return (None, faults) if faults else (out, [])


# ---- Legacy check_lesson (compatibility) & final artifact builder ----

def check_lesson(a: Any, quotes: Quotes) -> "list[str]":
    """Validate a finished Academy lesson dict (including older artifacts without objectives/retrieval)."""
    if not isinstance(a, dict): return ["lesson isn't a JSON object"]
    out = ["it has no %s" % k for k in ("title", "question") if not isinstance(a.get(k), str) or not a[k].strip()]
    parts = a.get("parts")
    if not isinstance(parts, list) or len(parts) < 3: return out + ["it needs at least three parts"]
    ids, said = set(), []
    for i, p in enumerate(parts):
        where = "part %d" % (i + 1)
        if not isinstance(p, dict): out.append("%s isn't an object" % where); continue
        pid = p.get("id")
        if not isinstance(pid, str) or not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", pid):
            out.append("%s's id should be a short lowercase word" % where)
        elif pid in ids: out.append("two parts are called %r" % pid)
        else: ids.add(pid); where = "part %r" % pid
        if not isinstance(p.get("title"), str) or not p["title"].strip(): out.append("%s has no title" % where)
        flow = p.get("flow")
        if not isinstance(flow, list) or not flow: out.append("%s has no flow" % where); continue
        for s in flow:
            if not isinstance(s, dict): out.append("a step of %s isn't an object" % where); continue
            if isinstance(s.get("worked_example"), dict):
                out.extend(visuals.check_worked_example(s["worked_example"], where))
                said.append(s.get("say") or visuals.worked_example_speech(s["worked_example"]))
            elif isinstance(s.get("say"), str):
                said.append(s["say"])
                if _wc(s["say"]) > SAY_MAX: out.append("a say step of %s is %d words (max %d)" % (where, _wc(s["say"]), SAY_MAX))
            elif isinstance(s.get("quote"), str):
                q = s["quote"]
                for k in ("cite", "plain"):
                    if not isinstance(s.get(k), str) or not s[k].strip(): out.append("quote in %s has no %s" % (where, k))
                if isinstance(s.get("think"), str) and (not isinstance(s.get("look_for"), str) or not s["look_for"].strip()):
                    out.append("quote in %s has no look_for" % where)
                if isinstance(s.get("plain"), str) and not s["plain"].startswith("Said another way: "):
                    out.append("plain in %s must start 'Said another way: '" % where)
                if _wc(q) > QUOTE_MAX: out.append("quote in %s is %d words (max %d)" % (where, _wc(q), QUOTE_MAX))
                for m in quotes.missing(q): out.append("NOT IN THE BOOK (%s): %r" % (where, m))
                said += [x for x in (s.get("plain"), s.get("think")) if isinstance(x, str)]
            elif isinstance(s.get("think"), str):
                if not isinstance(s.get("look_for"), str): out.append("think step in %s has no look_for" % where)
                said.append(s["think"])
            else: out.append("a step of %s is none of say, quote, think" % where)
    soc = a.get("socrates")
    if not isinstance(soc, list) or len(soc) < 2: out.append("it needs four socrates questions")
    else:
        for q in soc:
            if not isinstance(q, dict) or not isinstance(q.get("ask"), str) or not isinstance(q.get("look_for"), str):
                out.append("a socrates question lacks ask or look_for"); continue
            bad = [x for x in (q.get("parts") or []) if x not in ids]
            if not q.get("parts") or bad: out.append("socrates question names invalid parts: %s" % (bad or "none"))
    low = " ".join(said).lower()
    for w in AI_WORDS:
        if w in low: out.append("it says %r" % w)
    if re.search(r"(^|\n)\s*([-*\u2022]|\d+\.)\s|\*\*|#", " \n".join(said)):
        out.append("it has a list or markdown in what's said")
    n = sum(_wc(s) for s in said)
    if n < 700: out.append("it's only %d words said" % n)
    return out


def slug(s: str, n: int = 40) -> str:
    s = unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode().lower()
    s = re.sub(r"[^a-z0-9]+", "-", s).strip("-")
    if len(s) > n: s = s[:n + 1].rsplit("-", 1)[0] if "-" in s[:n + 1] else s[:n]
    return s or "book"


def series_id(book: Book, bp: Blueprint) -> str:
    return slug(bp.get("short") or book["title"], 24)


def _reading_assignment(book: Book, unit: UnitPlan, index: "BookIndex | None") -> dict:
    """Deterministic reading assignment metadata linking a lesson/chapter back to its exact pages in Read Along."""
    ch_objs = [index.chunk_map[cid] for cid in (unit.get("chunks") or []) if index and cid in index.chunk_map]
    wc = sum(c["words"] for c in ch_objs)
    first_para = ""
    ch_num = ch_objs[0]["chapter"] if ch_objs else 1
    ch_title = ch_objs[0]["title"] if ch_objs else ""
    for c in ch_objs:
        for p in c.get("paras") or []:
            t = " ".join((p.get("text") or "").split()).strip()
            if len(t) >= 35:
                first_para = t[:160]
                break
        if first_para:
            break
    return {
        "book_file": book["file"],
        "covers": str(unit.get("covers") or ch_title or "").strip(),
        "chapter": ch_num,
        "chapter_title": ch_title,
        "start_quote": first_para,
        "words": wc,
        "read_min": max(1, round(wc / 220)) if wc else 0,
    }


def finish(lesson: dict, book: Book, bp: Blueprint, k: int, model: str = "", index: "BookIndex | None" = None) -> dict:
    """Wrap assembled lesson into Academy's artifact JSON."""
    u = bp["units"][k]
    year = bp.get("year") or book["year"]
    out: "dict[str, Any]" = {
        "id": "%s-%02d-%s" % (series_id(book, bp), k + 1, slug(lesson["title"], 30)),
        "title": lesson["title"],
        "question": lesson["question"],
        "series": "%s, lesson %d" % (bp["series"], k + 1),
        "order": k + 1,
        "kind": "lesson",
        "style": STYLE_COURSE,
        "book": "book",
    }
    if isinstance(year, int) and year > 0:
        out["pin"] = {"year": year, "threshold": 8, "label": bp["short"]}
    out["sources"] = {
        "book": {
            "title": "%s%s" % (book["title"], " (%d)" % year if year else ""),
            "by": book["by"],
            "short": bp["short"],
            "where": "Your copy: %s" % book["file"],
        }
    }
    out["voice"] = VOICE
    out["made"] = {"from": book["file"], "pipeline": "compiler-v3", "style": STYLE_COURSE, "model": model}
    out["reading_assignment"] = _reading_assignment(book, u, index)
    out["why_it_matters"] = u["why_it_matters"]
    out["enduring_understanding"] = u["enduring_understanding"]
    out["objectives"] = u["objectives"]
    out["unit_id"] = u["id"]
    out["prerequisites"] = u.get("prerequisites") or []
    out["misconceptions"] = u.get("misconceptions") or []
    out["parts"] = lesson["parts"]
    out["socrates"] = lesson["socrates"]
    if lesson.get("retrieval"): out["retrieval"] = lesson["retrieval"]
    return out


# ---- Unit 00: Book Overview (Course-wide Marine Corps Briefing & Text Abstract) ----

OVERVIEW_SYS = (
    "You write the opening 'Book Overview' (Lesson 00) for an Academy course on an e-ink audio slate. "
    "Follow the Marine Corps briefing rule: tell the listener clearly what the whole book is about (abstract of the "
    "original text), who wrote it and when, what the course covers lesson by lesson, what big learning objectives "
    "they will master, and the key tensions or misconceptions to watch for. "
    "Spoken English only: warm, plain, direct, zero cliché AI hooks ('Picture this...'), zero markdown or bullet lists, "
    "zero em dashes. Any quote MUST be copied CHARACTER FOR CHARACTER from a tagged [para_id] paragraph. "
    "Respond with JSON only inside one ```json block."
)


def overview_prompt(book: Book, bp: Blueprint, index: BookIndex) -> str:
    unit_briefs = [
        {
            "lesson": i + 1,
            "title": u["title"],
            "covers": u["covers"],
            "question": u["question"],
            "enduring_understanding": u["enduring_understanding"],
            "objectives": [o["statement"] for o in (u.get("objectives") or [])],
            "misconceptions": (u.get("misconceptions") or [])[:2],
        }
        for i, u in enumerate(bp["units"])
    ]
    return (
        "Book: \"%s\" by %s (%s).\n"
        "Blueprint abstract: %s\n\n"
        "Course lessons:\n```json\n%s\n```\n\n"
        "Opening paragraphs of the actual book (for exact grounding and optional opening quote):\n<opening>\n%s\n</opening>\n\n"
        "Write Lesson 00 (Book Overview) as JSON:\n"
        "{\n"
        '  "question": "One sharp overarching question the entire book investigates",\n'
        '  "abstract": "2-3 crisp sentences summarizing the text itself (thesis, scope, arc) for the overview card",\n'
        '  "parts": [\n'
        "    {\n"
        '      "id": "about-this-book",\n'
        '      "title": "About This Book",\n'
        '      "steps": [\n'
        '        {"say": "100-180 words introducing the book, author, year, what kind of work it is, and an abstract of its core argument or arc"},\n'
        '        {"para_id": "c1.p001", "quote": "optional exact verbatim 1-2 sentence opening/thesis quote from <opening>", "plain": "Said another way: ..."}\n'
        "      ]\n"
        "    },\n"
        "    {\n"
        '      "id": "course-roadmap",\n'
        '      "title": "What You\'ll Learn",\n'
        '      "steps": [\n'
        '        {"say": "110-190 words walking through the course learning objectives and the lesson-by-lesson roadmap in natural spoken prose"}\n'
        "      ]\n"
        "    },\n"
        "    {\n"
        '      "id": "what-to-watch-for",\n'
        '      "title": "What to Watch For",\n'
        '      "steps": [\n'
        '        {"say": "80-150 words naming 2-3 recurring tensions or common misconceptions across the book and pointing cleanly into Lesson 1"}\n'
        "      ]\n"
        "    }\n"
        "  ]\n"
        "}\n"
        "Rules:\n"
        "- Exactly 3 parts with ids: about-this-book, course-roadmap, what-to-watch-for.\n"
        "- Total spoken prose 260 to 700 words. Pure natural spoken prose (zero bullet lists, zero markdown, zero em dashes, zero AI clichés or 'Picture this').\n"
        "- If you include a quote step, copy `quote` CHARACTER FOR CHARACTER from `<opening>` with its exact `para_id` and `plain` starting with 'Said another way: '."
        % (
            book["title"], book["by"] or "unknown author", book["year"] or "year unknown",
            bp.get("abstract") or "(derive from the lessons and opening text below)",
            json.dumps(unit_briefs, ensure_ascii=False, indent=1),
            index.render_opening(650),
        )
    )


def _validate_inline_steps(steps: Any, where: str, index: BookIndex, allowed_chunks: "set[str] | None",
                           allow_chapter_ref: bool = True) -> "tuple[list[dict], list[str], int, int]":
    """Validate and normalize inline say/quote steps (used by Overview and CliffNotes).
    Returns (flow_steps, faults, say_words, quote_words)."""
    if not isinstance(steps, list) or not steps:
        return [], ["%s must have a non-empty steps list" % where], 0, 0
    flow: "list[dict[str, Any]]" = []
    faults: "list[str]" = []
    say_w, q_w = 0, 0
    for st in steps:
        if not isinstance(st, dict):
            faults.append("%s has a non-object step" % where); continue
        if isinstance(st.get("quote"), str) and st["quote"].strip():
            pid = str(st.get("para_id") or "").strip()
            qtxt = st["quote"].strip()
            if _wc(qtxt) > QUOTE_MAX:
                faults.append("%s quote in [%s] is %d words (max %d)" % (where, pid, _wc(qtxt), QUOTE_MAX)); continue
            ok, snapped, err = index.verify_quote(pid, qtxt, allowed_chunks)
            if not ok:
                faults.append("%s quote invalid: %s" % (where, err)); continue
            pl = str(st.get("plain") or "").strip()
            if not pl:
                faults.append("%s quote in [%s] lacks 'plain' restatement" % (where, pid)); continue
            pl = normalize_spoken(pl)
            if not pl.startswith("Said another way: "):
                pl = "Said another way: " + re.sub(r"^said another way[:,\s-]+", "", pl, flags=re.I)
            faults.extend(_check_spoken_text(pl, "%s plain" % where, [], allow_chapter_ref=allow_chapter_ref))
            q_w += _wc(snapped)
            flow.append({
                "quote": snapped,
                "source": "book",
                "cite": index.cite_for(pid),
                "para_id": pid,
                "plain": pl,
            })
        elif isinstance(st.get("say"), str) and st["say"].strip():
            txt = normalize_spoken(st["say"])
            w = _wc(txt)
            if w > SAY_MAX:
                faults.append("%s say step is %d words (max %d)" % (where, w, SAY_MAX))
            faults.extend(_check_spoken_text(txt, where, [], allow_chapter_ref=allow_chapter_ref))
            say_w += w
            flow.append({"say": txt})
        else:
            faults.append("%s step must have 'say' or 'quote'" % where)
    return flow, faults, say_w, q_w


def check_overview(ov: Any, index: BookIndex) -> "list[str]":
    if not isinstance(ov, dict): return ["overview must be a JSON object"]
    faults: "list[str]" = []
    for k in ("question", "abstract"):
        if not isinstance(ov.get(k), str) or not ov[k].strip():
            faults.append("overview lacks %s" % k)
        else:
            ov[k] = normalize_spoken(ov[k])
    parts = ov.get("parts")
    if not isinstance(parts, list) or len(parts) != 3:
        return faults + ["overview must have exactly 3 parts"]
    total_say = 0
    seen: "set[str]" = set()
    clean_parts: "list[dict]" = []
    for i, p in enumerate(parts):
        where = "overview part %d" % (i + 1)
        if not isinstance(p, dict): faults.append("%s is not an object" % where); continue
        pid = str(p.get("id") or "").strip()
        if not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", pid) or pid in seen:
            faults.append("%s invalid/duplicate id %r" % (where, pid)); continue
        seen.add(pid)
        tit = str(p.get("title") or "").strip()
        if not tit: faults.append("%s lacks title" % where); continue
        flow, pf, sw, _ = _validate_inline_steps(p.get("steps"), "part %r" % pid, index, None, allow_chapter_ref=False)
        faults.extend(pf)
        total_say += sw
        if not any("say" in s for s in flow):
            faults.append("part %r needs at least one say step" % pid)
        clean_parts.append({"id": pid, "title": tit, "objectives": [], "flow": flow})
    if total_say < 180:
        faults.append("overview is only %d spoken words (need 240-700)" % total_say)
    elif total_say > 900:
        faults.append("overview is %d spoken words (trim to <=700)" % total_say)
    if not faults:
        ov["_clean_parts"] = clean_parts
    return faults


def finish_overview(ov: dict, book: Book, bp: Blueprint, model: str = "") -> dict:
    """Wrap validated Course Book Overview (00) into Academy artifact JSON."""
    year = bp.get("year") or book["year"]
    course_objs: "list[dict]" = []
    for i, u in enumerate(bp["units"]):
        for o in (u.get("objectives") or [])[:1]:
            if isinstance(o, dict) and o.get("statement"):
                course_objs.append({
                    "id": "c%d" % (i + 1),
                    "bloom": o.get("bloom") or "understand",
                    "statement": "Lesson %d: %s" % (i + 1, o["statement"]),
                })
    out: "dict[str, Any]" = {
        "id": "%s-00-overview" % series_id(book, bp),
        "unit_id": "book-overview",
        "title": "Book Overview",
        "question": ov["question"],
        "series": "%s, overview" % bp["series"],
        "order": 0,
        "kind": "overview",
        "style": STYLE_COURSE,
        "book": "book",
    }
    if isinstance(year, int) and year > 0:
        out["pin"] = {"year": year, "threshold": 8, "label": bp["short"]}
    out["sources"] = {
        "book": {
            "title": "%s%s" % (book["title"], " (%d)" % year if year else ""),
            "by": book["by"],
            "short": bp["short"],
            "where": "Your copy: %s" % book["file"],
        }
    }
    out["voice"] = VOICE
    out["made"] = {"from": book["file"], "pipeline": "compiler-v3", "style": STYLE_COURSE, "model": model}
    out["why_it_matters"] = ov["abstract"]
    out["enduring_understanding"] = ov["abstract"]
    out["objectives"] = course_objs[:6]
    out["prerequisites"] = []
    out["misconceptions"] = []
    out["parts"] = ov.get("_clean_parts") or []
    out["socrates"] = []
    return out


# ---- CliffNotes Compiler (cliffnotes-v1: Classic 60/40 Blend, Marine Corps 3-Beat, Deterministic Plan) ----

def _clean_short_title(title: str) -> str:
    t = " ".join((title or "").split()).strip()
    if len(t) > 32 and ":" in t:
        head = t.split(":", 1)[0].strip()
        if len(head) >= 8:
            t = head
    return t or "Untitled Book"


CLIFF_CHAPTER_MAX_WORDS = 9500


def _split_part_title(base_t: str, ch: int, part_idx: int, part_tot: int) -> str:
    """Format a split multi-part chapter title with the part tag UP FRONT so e-ink cards never truncate it identically."""
    rest = base_t
    if ":" in base_t:
        head, tail = base_t.split(":", 1)
        if re.match(r"^(chapter|ch\.?|book|part|section)\b", head.strip(), re.I):
            rest = tail.strip()
    return ("Ch. %d (%d/%d): %s" % (ch, part_idx, part_tot, rest))[:72] if rest else ("Ch. %d (%d/%d)" % (ch, part_idx, part_tot))


def cliffnotes_plan(book: Book, index: BookIndex, short_override: str = "") -> Blueprint:
    """Deterministic, zero-LLM CliffNotes chapter plan in exact reading order (1 real chapter = 1 entry up to 9.5k words;
    only genuinely huge chapters split cleanly into 'Ch. N (1/2): ...' parts)."""
    short = (short_override or "").strip() or _clean_short_title(book["title"])
    # 1. Group consecutive chunks of the SAME chapter together up to CLIFF_CHAPTER_MAX_WORDS
    by_ch_groups: "list[list[Chunk]]" = []
    for c in index.chunks:
        if by_ch_groups and by_ch_groups[-1][0]["chapter"] == c["chapter"]:
            tot = sum(x["words"] for x in by_ch_groups[-1]) + c["words"]
            if tot <= CLIFF_CHAPTER_MAX_WORDS:
                by_ch_groups[-1].append(c)
                continue
        by_ch_groups.append([c])

    # 2. Merge tiny adjacent chapters (<650w) only when combined stays <= CHUNK_MAX_WORDS
    groups: "list[list[Chunk]]" = []
    for g in by_ch_groups:
        gw = sum(x["words"] for x in g)
        if groups and (sum(x["words"] for x in groups[-1]) < 650 or gw < 650):
            tot = sum(x["words"] for x in groups[-1]) + gw
            if tot <= CHUNK_MAX_WORDS and len({x["chapter"] for x in groups[-1] + g}) <= 3:
                groups[-1].extend(g)
                continue
        groups.append(list(g))

    # 3. Detect chapters that still had to split into >1 part so part numbers go UP FRONT
    ch_counts: "dict[int, int]" = {}
    for g in groups:
        if len({x["chapter"] for x in g}) == 1:
            ch = g[0]["chapter"]
            ch_counts[ch] = ch_counts.get(ch, 0) + 1
    ch_seen: "dict[int, int]" = {}

    units: "list[UnitPlan]" = []
    used_ids: "set[str]" = set()
    for i, g in enumerate(groups):
        c0 = g[0]
        if len({x["chapter"] for x in g}) == 1:
            ch = c0["chapter"]
            ch_seen[ch] = ch_seen.get(ch, 0) + 1
            base_t = c0["title"].strip() or ("Chapter %d" % ch)
            if ch_counts.get(ch, 1) > 1:
                utitle = _split_part_title(base_t, ch, ch_seen[ch], ch_counts[ch])
                secs = [x["sections"] for x in g if x.get("sections")]
                covers = "%s, %s" % (base_t, " to ".join([secs[0], secs[-1]]) if len(secs) > 1 else secs[0]) if secs else ("%s (Part %d of %d)" % (base_t, ch_seen[ch], ch_counts[ch]))
            else:
                utitle = base_t
                covers = base_t
        else:
            first_t = g[0]["title"].split(":", 1)[0].strip()
            last_t = g[-1]["title"].split(":", 1)[0].strip()
            utitle = "%s – %s" % (first_t, last_t) if first_t != last_t else first_t
            covers = ", ".join(dict.fromkeys(x["title"].split(":", 1)[0].strip() for x in g))
        uid_base = slug(utitle, 28) or ("ch-%02d" % (i + 1))
        uid = uid_base
        n_suf = 2
        while uid in used_ids:
            uid = "%s-%d" % (uid_base, n_suf)
            n_suf += 1
        used_ids.add(uid)
        units.append({
            "id": uid,
            "title": utitle[:72],
            "question": "Condensed summary, key passages, and takeaways for %s." % covers,
            "why_it_matters": "",
            "enduring_understanding": "",
            "objectives": [],
            "prerequisites": [],
            "chunks": [x["id"] for x in g],
            "covers": covers,
            "misconceptions": [],
            "do_not_introduce": [],
            "sketch": "",
        })
    bp: "dict[str, Any]" = {
        "series": "%s (CliffNotes)" % short,
        "short": short,
        "year": book["year"],
        "style": STYLE_CLIFFNOTES,
        "units": units,
    }
    return bp  # type: ignore[return-value]


CLIFFNOTES_SYS = (
    "You write crisp, faithful CliffNotes chapter guides for an adult listening on an e-ink audio slate. "
    "Use the classic CliffsNotes 60/40 blend: roughly 60% tight, lucid condensation following the author's exact "
    "sequence, interwoven with roughly 40% exact verbatim quotations copied CHARACTER FOR CHARACTER from the "
    "tagged [para_id] paragraphs. Follow the Marine Corps 3-beat spine: Chapter Brief -> Distilled Text -> Chapter Recap. "
    "Zero teacher theatrics, zero Thinking Pauses, zero invented analogies or cliché AI hooks ('Picture this...'), "
    "zero markdown or bullet lists in spoken prose, zero em dashes. Respond with JSON only inside one ```json block."
)


def cliffnotes_overview_prompt(book: Book, bp: Blueprint, index: BookIndex) -> str:
    ch_list = [{"chapter": i + 1, "title": u["title"], "covers": u["covers"]} for i, u in enumerate(bp["units"])]
    return (
        "Book: \"%s\" by %s (%s).\n"
        "Chapters in this CliffNotes guide:\n```json\n%s\n```\n\n"
        "Chapter openings from the actual book (tagged with [para_id]):\n<openings>\n%s\n</openings>\n\n"
        "Write Unit 00 (CliffNotes Book Overview / At a Glance) as JSON:\n"
        "{\n"
        '  "question": "1-sentence core thesis or central premise of the whole book",\n'
        '  "abstract": "2-4 crisp sentences summarizing the entire book for the overview screen",\n'
        '  "genre": "nonfiction|narrative",\n'
        '  "takeaways": ["3 to 5 crisp book-wide takeaways"],\n'
        '  "terms": [{"term": "Key concept or major character", "meaning": "1-sentence definition or role from the text"}],\n'
        '  "parts": [\n'
        "    {\n"
        '      "id": "at-a-glance",\n'
        '      "title": "Book at a Glance",\n'
        '      "steps": [\n'
        '        {"say": "90-170 words introducing title, author, year, genre, and the whole book\'s core thesis or plot arc"},\n'
        '        {"para_id": "c1.p001", "quote": "exact verbatim 1-2 sentence opening or thesis quote from <openings>", "plain": "Said another way: ..."}\n'
        "      ]\n"
        "    },\n"
        "    {\n"
        '      "id": "core-arc",\n'
        '      "title": "Main Themes and Arc",\n'
        '      "steps": [\n'
        '        {"say": "100-180 words laying out the major themes, key figures/concepts, and overarching movement of the work"}\n'
        "      ]\n"
        "    },\n"
        "    {\n"
        '      "id": "chapter-roadmap",\n'
        '      "title": "Chapter Roadmap",\n'
        '      "steps": [\n'
        '        {"say": "80-160 words previewing the chapters ahead in order so the listener knows the whole map before Chapter 1"}\n'
        "      ]\n"
        "    }\n"
        "  ]\n"
        "}\n"
        "Rules:\n"
        "- Exactly 3 parts: at-a-glance, core-arc, chapter-roadmap.\n"
        "- Total spoken words (say + quote) 260 to 720 words. Pure spoken prose (no markdown, no lists, no em dashes, no AI clichés).\n"
        "- Include 1 verbatim quote copied CHARACTER FOR CHARACTER from <openings> with exact para_id and plain starting with 'Said another way: '."
        % (
            book["title"], book["by"] or "unknown author", book["year"] or "year unknown",
            json.dumps(ch_list, ensure_ascii=False, indent=1),
            index.render_chapter_openings(),
        )
    )


def check_cliffnotes_overview(ov: Any, index: BookIndex) -> "list[str]":
    if not isinstance(ov, dict): return ["cliffnotes overview must be a JSON object"]
    faults: "list[str]" = []
    for k in ("question", "abstract"):
        if not isinstance(ov.get(k), str) or not ov[k].strip():
            faults.append("overview lacks %s" % k)
        else:
            ov[k] = normalize_spoken(ov[k])
    tks = ov.get("takeaways")
    if not isinstance(tks, list) or len(tks) < 2:
        faults.append("overview needs 3 to 5 takeaways")
    else:
        ov["takeaways"] = [normalize_spoken(str(x)) for x in tks if str(x).strip()][:6]
    terms = ov.get("terms") or []
    if not isinstance(terms, list):
        faults.append("terms must be a list")
    else:
        ov["terms"] = [
            {"term": normalize_spoken(str(x.get("term", ""))), "meaning": normalize_spoken(str(x.get("meaning", "")))}
            for x in terms if isinstance(x, dict) and x.get("term") and x.get("meaning")
        ][:10]
    parts = ov.get("parts")
    if not isinstance(parts, list) or len(parts) != 3:
        return faults + ["cliffnotes overview must have exactly 3 parts"]
    total_w = 0
    seen: "set[str]" = set()
    clean_parts: "list[dict]" = []
    for i, p in enumerate(parts):
        where = "overview part %d" % (i + 1)
        if not isinstance(p, dict): faults.append("%s is not an object" % where); continue
        pid = str(p.get("id") or "").strip()
        if not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", pid) or pid in seen:
            faults.append("%s invalid/duplicate id %r" % (where, pid)); continue
        seen.add(pid)
        tit = str(p.get("title") or "").strip()
        if not tit: faults.append("%s lacks title" % where); continue
        flow, pf, sw, qw = _validate_inline_steps(p.get("steps"), "part %r" % pid, index, None, allow_chapter_ref=True)
        faults.extend(pf)
        total_w += sw + qw
        if not any("say" in s for s in flow):
            faults.append("part %r needs at least one say step" % pid)
        clean_parts.append({"id": pid, "title": tit, "objectives": [], "flow": flow})
    if total_w < 160:
        faults.append("cliffnotes overview is only %d words (need 220-720)" % total_w)
    elif total_w > 950:
        faults.append("cliffnotes overview is %d words (trim to <=720)" % total_w)
    if not faults:
        ov["_clean_parts"] = clean_parts
    return faults


def finish_cliffnotes_overview(ov: dict, book: Book, bp: Blueprint, model: str = "") -> dict:
    year = bp.get("year") or book["year"]
    out: "dict[str, Any]" = {
        "id": "%s-cn-00-overview" % series_id(book, bp),
        "unit_id": "cliffnotes-overview",
        "title": "Book Overview",
        "question": ov["question"],
        "series": "%s, overview" % bp["series"],
        "order": 0,
        "kind": "overview",
        "style": STYLE_CLIFFNOTES,
        "genre": str(ov.get("genre") or "nonfiction"),
        "book": "book",
    }
    if isinstance(year, int) and year > 0:
        out["pin"] = {"year": year, "threshold": 8, "label": bp["short"]}
    out["sources"] = {
        "book": {
            "title": "%s%s" % (book["title"], " (%d)" % year if year else ""),
            "by": book["by"],
            "short": bp["short"],
            "where": "Your copy: %s" % book["file"],
        }
    }
    out["voice"] = VOICE
    out["made"] = {"from": book["file"], "pipeline": "cliffnotes-v1", "style": STYLE_CLIFFNOTES, "model": model}
    out["why_it_matters"] = ov["abstract"]
    out["enduring_understanding"] = ov["abstract"]
    out["takeaways"] = ov.get("takeaways") or []
    out["terms"] = ov.get("terms") or []
    out["objectives"] = []
    out["prerequisites"] = []
    out["misconceptions"] = []
    out["parts"] = ov.get("_clean_parts") or []
    out["socrates"] = []
    return out


def cliffnotes_unit_prompt(book: Book, bp: Blueprint, k: int, index: BookIndex) -> str:
    u = bp["units"][k]
    prev_t = bp["units"][k - 1]["title"] if k > 0 else "(start of book)"
    next_t = bp["units"][k + 1]["title"] if k + 1 < len(bp["units"]) else "(end of book)"
    scoped = index.render_chunks(u["chunks"])
    src_w = sum(index.chunk_map[cid]["words"] for cid in u["chunks"] if cid in index.chunk_map)
    target_w = "350 to 650" if src_w < 1200 else ("750 to 1200" if src_w > 5000 else "550 to 950")
    return (
        "Book: \"%s\" by %s (%s).\n"
        "Section %d of %d: \"%s\" (%s)\n"
        "Previous section: %s | Next section: %s\n\n"
        "Original source text (ONLY draw from these tagged paragraphs):\n<source>\n%s\n</source>\n\n"
        "Write a Classic CliffNotes guide (~60%% crisp condensation, ~40%% exact verbatim quotes) as JSON:\n"
        "{\n"
        '  "title": "Concise chapter title (<=48 chars; if this is a split part like Ch. 1 (1/2), keep the Ch. N (p/n) prefix and write a unique topic subtitle for THIS part)",\n'
        '  "question": "1-sentence core thesis or what happens in this section",\n'
        '  "genre": "nonfiction|narrative",\n'
        '  "takeaways": ["Crisp takeaway 1", "Crisp takeaway 2", "Crisp takeaway 3"],\n'
        '  "terms": [{"term": "Key concept or character", "meaning": "1-sentence definition or role strictly from this text"}],\n'
        '  "parts": [\n'
        "    {\n"
        '      "id": "brief",\n'
        '      "title": "Chapter Brief",\n'
        '      "steps": [{"say": "35-70 words: Tell them what you are going to say — state which section of the book this is, its core thesis or what happens, and the 2-3 main beats covered"}]\n'
        "    },\n"
        "    {\n"
        '      "id": "short-slug",\n'
        '      "title": "Descriptive beat title",\n'
        '      "steps": [\n'
        '        {"say": "Tight, faithful condensation closely following the author\'s sequence (50-160 words)"},\n'
        '        {"para_id": "c1.p002", "quote": "Exact verbatim 1-3 sentences copied character for character, <=80 words", "plain": "Said another way: ..."}\n'
        "      ]\n"
        "    },\n"
        "    {\n"
        '      "id": "recap",\n'
        '      "title": "Chapter Recap",\n'
        '      "steps": [{"say": "40-75 words: Tell them what you said — crisp bottom-line takeaway carrying into the next section"}]\n'
        "    }\n"
        "  ]\n"
        "}\n"
        "Rules:\n"
        "- 4 to 6 parts total: Part 1 id=\"brief\" (Chapter Brief), 2 to 4 distilled body parts in original reading order, Final part id=\"recap\" (Chapter Recap).\n"
        "- Target %s total words across all `say` + `quote` steps, with 3 to 6 verified verbatim quotes making up roughly 30%% to 45%% of the words (reuse the original text heavily!).\n"
        "- Every `quote` MUST be copied CHARACTER FOR CHARACTER from its tagged [para_id] in <source>, with `plain` starting 'Said another way: '.\n"
        "- Adapt naturally to genre: for nonfiction cover thesis, claims, definitions, author's own examples; for narrative/fiction cover plot beats, characters, motifs, and turning points.\n"
        "- Zero Thinking Pauses, zero invented anecdotes, zero cliché AI hooks ('Picture this...'), zero markdown/lists, zero em dashes."
        % (
            book["title"], book["by"] or "unknown author", book["year"] or "year unknown",
            k + 1, len(bp["units"]), u["title"], u["covers"], prev_t, next_t, scoped, target_w,
        )
    )


def check_cliffnotes_unit(cn: Any, unit: UnitPlan, index: BookIndex) -> "list[str]":
    if not isinstance(cn, dict): return ["cliffnotes unit must be a JSON object"]
    faults: "list[str]" = []
    for k in ("title", "question"):
        if not isinstance(cn.get(k), str) or not cn[k].strip():
            faults.append("cliffnotes unit lacks %s" % k)
        else:
            cn[k] = normalize_spoken(cn[k])
    tks = cn.get("takeaways")
    if not isinstance(tks, list) or len(tks) < 2:
        faults.append("need 3 to 4 takeaways")
    else:
        cn["takeaways"] = [normalize_spoken(str(x)) for x in tks if str(x).strip()][:5]
    terms = cn.get("terms") or []
    if not isinstance(terms, list):
        faults.append("terms must be a list")
    else:
        cn["terms"] = [
            {"term": normalize_spoken(str(x.get("term", ""))), "meaning": normalize_spoken(str(x.get("meaning", "")))}
            for x in terms if isinstance(x, dict) and x.get("term") and x.get("meaning")
        ][:8]

    parts = cn.get("parts")
    if not isinstance(parts, list) or len(parts) < 4 or len(parts) > 7:
        return faults + ["cliffnotes unit must have 4 to 6 parts (brief -> 2-4 body parts -> recap)"]

    allowed = set(unit["chunks"])
    seen: "set[str]" = set()
    clean_parts: "list[dict]" = []
    total_say, total_q, q_count = 0, 0, 0

    for i, p in enumerate(parts):
        where = "part %d" % (i + 1)
        if not isinstance(p, dict): faults.append("%s is not an object" % where); continue
        pid = str(p.get("id") or "").strip()
        if not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", pid) or pid in seen:
            faults.append("%s invalid/duplicate id %r" % (where, pid)); continue
        seen.add(pid)
        tit = str(p.get("title") or "").strip()
        if not tit: faults.append("%s lacks title" % where); continue
        flow, pf, sw, qw = _validate_inline_steps(p.get("steps"), "part %r" % pid, index, allowed, allow_chapter_ref=True)
        faults.extend(pf)
        total_say += sw
        total_q += qw
        q_count += sum(1 for s in flow if "quote" in s)
        if not any("say" in s for s in flow):
            faults.append("part %r needs at least one say step" % pid)
        clean_parts.append({"id": pid, "title": tit, "objectives": [], "flow": flow})

    if clean_parts and clean_parts[0]["id"] != "brief":
        faults.append("part 1 must have id='brief' (Chapter Brief)")
    if clean_parts and clean_parts[-1]["id"] != "recap":
        faults.append("last part must have id='recap' (Chapter Recap)")

    src_w = sum(index.chunk_map[cid]["words"] for cid in unit["chunks"] if cid in index.chunk_map)
    min_total = 220 if src_w < 800 else 320
    max_total = 1750 if src_w > 5000 else 1450
    total_all = total_say + total_q
    if total_all < min_total:
        faults.append("cliffnotes section is only %d words (need at least %d)" % (total_all, min_total))
    elif total_all > max_total:
        faults.append("cliffnotes section is %d words (trim to stay crisp <= %d words)" % (total_all, max_total - 200))
    if q_count < 2:
        faults.append("cliffnotes section needs at least 2 verified verbatim quotes (target 3-6, classic 60/40 blend)")
    elif total_all > 0 and (total_q / total_all) < 0.14:
        faults.append("verbatim quotes are only %d%% of words (target ~30-45%% classic CliffsNotes blend; reuse more original text)" % int(100 * total_q / total_all))
    if not faults:
        cn["_clean_parts"] = clean_parts
    return faults


def finish_cliffnotes_unit(cn: dict, book: Book, bp: Blueprint, k: int, model: str = "", index: "BookIndex | None" = None) -> dict:
    u = bp["units"][k]
    year = bp.get("year") or book["year"]
    out: "dict[str, Any]" = {
        "id": "%s-cn-%02d-%s" % (series_id(book, bp), k + 1, slug(cn["title"], 26)),
        "unit_id": u["id"],
        "title": cn["title"],
        "question": cn["question"],
        "series": "%s, chapter %d" % (bp["series"], k + 1),
        "order": k + 1,
        "kind": "chapter",
        "style": STYLE_CLIFFNOTES,
        "genre": str(cn.get("genre") or "nonfiction"),
        "book": "book",
    }
    if isinstance(year, int) and year > 0:
        out["pin"] = {"year": year, "threshold": 8, "label": bp["short"]}
    out["sources"] = {
        "book": {
            "title": "%s%s" % (book["title"], " (%d)" % year if year else ""),
            "by": book["by"],
            "short": bp["short"],
            "where": "Your copy: %s" % book["file"],
        }
    }
    out["voice"] = VOICE
    out["made"] = {"from": book["file"], "pipeline": "cliffnotes-v1", "style": STYLE_CLIFFNOTES, "model": model}
    out["reading_assignment"] = _reading_assignment(book, u, index)
    out["why_it_matters"] = cn["question"]
    out["enduring_understanding"] = (cn.get("takeaways") or [""])[0]
    out["takeaways"] = cn.get("takeaways") or []
    out["terms"] = cn.get("terms") or []
    out["objectives"] = []
    out["prerequisites"] = []
    out["misconceptions"] = []
    out["parts"] = cn.get("_clean_parts") or []
    out["socrates"] = []
    return out


# ---- Resumable Compiler Job (generator-based: runs on Mac driver AND Kindle app.llm_turn) ----

def fix_message(faults: "list[str]") -> str:
    return (
        "Fix these problems and return ONLY the corrected JSON inside one ```json block:\n- %s"
        % "\n- ".join(faults)
    )


class CompilerJob:
    """Staged compiler pipeline as Python generators. Yields Ask dicts and receives Answer dicts.
    Each stage runs on a small scoped context (~4k–10k tokens) for modest local open-source servers,
    supports on-disk resumability via optional load/save callbacks, and uses surgical part-level repair."""

    def __init__(
        self,
        book: Book,
        index: BookIndex,
        rounds: int = 2,
        reviews: int = 1,
        note: "Callable[[str], None] | None" = None,
        load: "Callable[[str], Any] | None" = None,
        save: "Callable[[str, Any], None] | None" = None,
        model: str = "",
    ) -> None:
        self.book, self.index = book, index
        self.rounds, self.reviews, self.model = rounds, reviews, model
        self.note = note or (lambda m: None)
        self.load = load or (lambda key: None)
        self.save = save or (lambda key, val: None)
        self.log: "list[dict]" = []

    def effort_of(self, label: str) -> str:
        """How hard the model should think on the pass LABEL ("": as the driver says)."""
        return ""

    def _ask_checked(self, label: str, system_text: str, first_user: str, max_tokens: int, check):
        conv: "list[dict]" = [{"role": "user", "content": first_user}]
        eff = self.effort_of(label)
        for rnd in range(self.rounds + 1):
            a: Answer = yield {"label": label, "system": system_text, "messages": conv, "max_tokens": max_tokens,
                               **({"effort": eff} if eff else {})}
            entry: "dict[str, Any]" = {
                "step": label, "round": rnd + 1, "s": a.get("s"), "usage": a.get("usage"), "done": a.get("done"),
            }
            self.log.append(entry)
            if a.get("err") or not a.get("message"):
                entry["err"] = a.get("err") or "no answer"
                self.note("%s: failed (%s)" % (label, entry["err"]))
                return None
            conv.append(a["message"])
            try:
                got = parse_json(a.get("text", ""))
                faults = check(got)
            except ValueError as e:
                got = None
                faults = (
                    ["cut off at length limit before JSON ended: think more concisely and write JSON promptly"]
                    if a.get("done") == "max_tokens"
                    else ["invalid JSON (%s)" % e]
                )
            entry["faults"] = faults
            self.note("%s, r%d: %ss, %s, %d faults" % (label, rnd + 1, a.get("s"), a.get("usage"), len(faults)))
            for f in faults[:8]: self.note("    " + f[:220])
            if not faults: return got
            if rnd < self.rounds: conv.append({"role": "user", "content": fix_message(faults)})
        return None

    def extract_chunk(self, chunk_id: str):
        key = "cards/%s" % chunk_id
        cached = self.load(key)
        if cached is not None:
            self.note("card %s: cached" % chunk_id)
            return cached
        card = yield from self._ask_checked(
            "card %s" % chunk_id, STAGE1_SYS, extract_chunk_prompt(self.book, self.index, chunk_id),
            CARD_TOKENS, lambda x: check_card(x, self.index, chunk_id),
        )
        if card is not None: self.save(key, card)
        return card

    def blueprint(self, cards: "list[dict]"):
        cached = self.load("blueprint")
        if cached is not None:
            self.note("blueprint: cached (%d units)" % len(cached.get("units", [])))
            return cached
        bp = yield from self._ask_checked(
            "blueprint", STAGE2_SYS, blueprint_prompt(self.book, self.index, cards),
            BLUEPRINT_TOKENS, lambda x: check_blueprint(x, self.index),
        )
        if bp is not None: self.save("blueprint", bp)
        return bp

    def compile_unit(self, bp: Blueprint, k: int, cards: "list[dict]"):
        u = bp["units"][k]
        tag = "unit-%02d" % (k + 1)

        # Stage 3A: Scoped Outline + Verified Quotes
        ol = self.load("%s/outline" % tag)
        if ol is None:
            ol = yield from self._ask_checked(
                "%s outline" % tag, STAGE3A_SYS, outline_prompt(bp, k, self.index, cards),
                OUTLINE_TOKENS, lambda x: check_outline(x, u, self.index),
            )
            if ol is None: return None
            self.save("%s/outline" % tag, ol)
        else:
            self.note("%s outline: cached" % tag)

        # Stage 3B: Spoken Voice Narration + Surgical Part-Level Repair
        nar = self.load("%s/narration" % tag)
        if nar is None:
            nar_sys = narration_system()
            conv: "list[dict]" = [{"role": "user", "content": narration_prompt(bp, k, ol, self.index)}]
            # First turn
            a: Answer = yield {"label": "%s narration" % tag, "system": nar_sys, "messages": conv, "max_tokens": NARRATION_TOKENS}
            entry: "dict[str, Any]" = {"step": "%s narration" % tag, "round": 1, "s": a.get("s"), "usage": a.get("usage"), "done": a.get("done")}
            self.log.append(entry)
            if a.get("err") or not a.get("message"):
                entry["err"] = a.get("err") or "no answer"
                self.note("%s narration: failed (%s)" % (tag, entry["err"]))
                return None
            try:
                nar = parse_json(a.get("text", ""))
                faults, bad_parts = check_narration(nar, ol, u)
            except ValueError as e:
                nar, faults, bad_parts = None, ["invalid JSON (%s)" % e], set()
            entry["faults"] = faults
            self.note("%s narration, r1: %ss, %s, %d faults (%d bad parts)" % (tag, a.get("s"), a.get("usage"), len(faults), len(bad_parts)))
            for f in faults[:8]: self.note("    " + f[:220])

            # Surgical part-level repair when structure & global word count are valid & only specific parts failed
            for rnd in range(self.rounds):
                if not faults: break
                global_len = any("total spoken narration" in f for f in faults)
                if nar is not None and bad_parts and not global_len and len(bad_parts) < len(ol["parts"]):
                    patched = yield from self._ask_checked(
                        "%s repair-parts %d" % (tag, rnd + 1), nar_sys,
                        repair_parts_prompt(ol, nar, bad_parts, faults), REPAIR_TOKENS,
                        lambda x: [] if isinstance(x, dict) and isinstance(x.get("parts"), list) else ['return {"parts": [...]}'],
                    )
                    if patched:
                        pmap = {p["id"]: p for p in patched["parts"] if isinstance(p, dict) and "id" in p}
                        for i, oldp in enumerate(nar["parts"]):
                            if oldp["id"] in pmap: nar["parts"][i] = pmap[oldp["id"]]
                        faults, bad_parts = check_narration(nar, ol, u)
                        self.note("%s after surgical repair: %d faults" % (tag, len(faults)))
                        continue
                # Fallback full narration retry if JSON or whole-length failed
                conv.append(a["message"])
                conv.append({"role": "user", "content": fix_message(faults)})
                a = yield {"label": "%s narration r%d" % (tag, rnd + 2), "system": nar_sys, "messages": conv, "max_tokens": NARRATION_TOKENS}
                self.log.append({"step": "%s narration" % tag, "round": rnd + 2, "s": a.get("s"), "usage": a.get("usage"), "done": a.get("done")})
                if a.get("err") or not a.get("message"): return None
                try:
                    nar = parse_json(a.get("text", ""))
                    faults, bad_parts = check_narration(nar, ol, u)
                except ValueError as e:
                    nar, faults, bad_parts = None, ["invalid JSON (%s)" % e], set()
                self.log[-1]["faults"] = faults
                self.note("%s narration, r%d: %ss, %d faults" % (tag, rnd + 2, a.get("s"), len(faults)))
            if faults or nar is None: return None
            self.save("%s/narration" % tag, nar)
        else:
            self.note("%s narration: cached" % tag)

        # Stage 3C: Mastery, Misconception & Retrieval Pack (fed ONLY finished narration)
        ass = self.load("%s/assessments" % tag)
        if ass is None:
            ass = yield from self._ask_checked(
                "%s assessments" % tag, STAGE3C_SYS, assessment_prompt(u, ol, nar),
                ASSESS_TOKENS, lambda x: check_assessments(x, u, ol),
            )
            if ass is None: return None
            self.save("%s/assessments" % tag, ass)
        else:
            self.note("%s assessments: cached" % tag)

        draft = assemble_lesson(ol, nar, ass)

        # Stage 4: Scoped Fidelity & Blind-Learner Audit + Targeted Patch
        for rv in range(1, self.reviews + 1):
            aud = yield from self._ask_checked(
                "%s audit %d" % (tag, rv), STAGE4_SYS, audit_prompt(bp, k, draft, self.index),
                AUDIT_TOKENS, check_audit,
            )
            if not aud: break
            issues = [x for x in aud["issues"] if isinstance(x, dict) and isinstance(x.get("problem"), str)][:6]
            self.save("%s/audit-%d" % (tag, rv), aud)
            self.note("%s audit %d: %d issues" % (tag, rv, len(issues)))
            for iss in issues: self.note("    (%s) %s" % (iss.get("where", "?"), iss.get("problem", "")[:180]))
            if not issues: break
            valid_pids = {p["id"] for p in draft["parts"]}
            bad_p = {iss["where"] for iss in issues if iss.get("where") in valid_pids}
            fix_soc = any(str(iss.get("where", "")).startswith("socrates") for iss in issues)
            if not bad_p and not fix_soc: break
            patched = yield from self._ask_checked(
                "%s patch %d" % (tag, rv), STAGE4_SYS,
                patch_prompt(draft, issues, bad_p, fix_soc), PATCH_TOKENS,
                lambda x: apply_patch(draft, x, bad_p, fix_soc, u, self.index)[1],
            )
            if patched is not None:
                merged, pf = apply_patch(draft, patched, bad_p, fix_soc, u, self.index)
                if merged is not None and not pf:
                    draft = merged
                    self.save("%s/draft-patched-%d" % (tag, rv), draft)

        return finish(draft, self.book, bp, k, model=self.model, index=self.index)

    def compile_overview(self, bp: Blueprint):
        """Compile Unit 00 (Book Overview) for a Course from its Blueprint and opening book text."""
        cached = self.load("overview/draft")
        if cached is not None and not check_overview(cached, self.index):
            self.note("overview: cached")
            return finish_overview(cached, self.book, bp, model=self.model)
        ov = yield from self._ask_checked(
            "book overview", OVERVIEW_SYS, overview_prompt(self.book, bp, self.index),
            OVERVIEW_TOKENS, lambda x: check_overview(x, self.index),
        )
        if ov is None:
            return None
        self.save("overview/draft", ov)
        return finish_overview(ov, self.book, bp, model=self.model)

    def cliffnotes_blueprint(self, short_override: str = "") -> Blueprint:
        """Deterministic zero-LLM chapter plan for CliffNotes mode (cached as blueprint.json)."""
        cached = self.load("blueprint")
        if isinstance(cached, dict) and cached.get("style") == STYLE_CLIFFNOTES and cached.get("units"):
            self.note("cliffnotes plan: cached (%d chapters)" % len(cached["units"]))
            return cached  # type: ignore[return-value]
        bp = cliffnotes_plan(self.book, self.index, short_override=short_override)
        self.save("blueprint", bp)
        self.note("cliffnotes plan: %d chapters" % len(bp["units"]))
        return bp

    def compile_cliffnotes_overview(self, bp: Blueprint):
        """Compile Unit 00 (Book at a Glance) for CliffNotes mode."""
        cached = self.load("cn-overview/draft")
        if cached is not None and not check_cliffnotes_overview(cached, self.index):
            self.note("cliffnotes overview: cached")
            return finish_cliffnotes_overview(cached, self.book, bp, model=self.model)
        ov = yield from self._ask_checked(
            "cliffnotes overview", CLIFFNOTES_SYS, cliffnotes_overview_prompt(self.book, bp, self.index),
            OVERVIEW_TOKENS, lambda x: check_cliffnotes_overview(x, self.index),
        )
        if ov is None:
            return None
        self.save("cn-overview/draft", ov)
        return finish_cliffnotes_overview(ov, self.book, bp, model=self.model)

    def compile_cliffnotes_unit(self, bp: Blueprint, k: int):
        """Compile one CliffNotes chapter (classic 60/40 blend, 1 scoped LLM pass + deterministic quote check)."""
        u = bp["units"][k]
        tag = "cn-%02d" % (k + 1)
        cached = self.load("%s/draft" % tag)
        if cached is not None and not check_cliffnotes_unit(cached, u, self.index):
            self.note("%s: cached" % tag)
            return finish_cliffnotes_unit(cached, self.book, bp, k, model=self.model, index=self.index)
        cn = yield from self._ask_checked(
            "%s cliffnotes" % tag, CLIFFNOTES_SYS, cliffnotes_unit_prompt(self.book, bp, k, self.index),
            CLIFFNOTES_TOKENS, lambda x: check_cliffnotes_unit(x, u, self.index),
        )
        if cn is None:
            return None
        self.save("%s/draft" % tag, cn)
        return finish_cliffnotes_unit(cn, self.book, bp, k, model=self.model, index=self.index)
