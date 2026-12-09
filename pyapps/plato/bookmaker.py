"""
bookmaker.py — a lesson series out of any DRM-free book (2026-12-09). The user: "I wonder if we can turn **any**
book on device (DRM free, of course) into a book report or lesson series like our 'Wealth of Nations' book"; then
"get the lessons to build on device with our studio server (or any provider model)".

Pure logic, no slate: the same code makes a series on the Kindle (the Academy, through app.llm_turn) and on the Mac
(tools/academy-book.py, its requests sent by the Kindle with its keys). It's a harness for the Studio's own model
(the user: "improve the ability for our default model to make these lessons … a pipeline where it checks its work,
double checks book quotes … and has enough token budget to work"), so a lesson is made in steps, each checked:

  1. read_epub(PATH): the book's chapters as text (refused if its text is encrypted: DRM).
  2. Job.plan(): system(book) + plan_message() → the series (each lesson's title, question, what it covers).
  3. Job.lesson(plan, k), each request with the same system text (a model's cache reads the book once):
     a. the draft (maker.md says how; a finished lesson is the example);
     b. the program's checks (check_lesson: the shape, a passage over one screen, an AI's phrases, every quotation
        looked for word for word in the book; repair() first makes a near-miss quotation the book's exact passage),
        faults sent back up to ROUNDS times;
     c. the editor's review: the model, in a fresh conversation, reads the draft against the book (maker.md's "The
        editor's check"), listing the claims it makes with the author's words that support each; the program looks
        for every one in the book (review_issues: a claim without evidence is an issue);
     d. the revision, in the draft's conversation, checked as in b; c and d up to REVIEWS times.
  4. finish(): the artifact's id, series, order, its book and sources, the voice.

Budgets are generous (PLAN_TOKENS …): a model that thinks at length must still have room to write.
"""
import json
import os
import posixpath
import re
import unicodedata
import zipfile
from html.parser import HTMLParser
from typing import TypedDict
from xml.etree import ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
EXAMPLE = os.path.join(HERE, "artifacts", "smith-invisible-hand.json")
VOICE = "mine:0ccfdfea1671"           # Micah v1 (voiceover.VOICE)
SAY_MAX, QUOTE_MAX = 90, 85           # words: one screen; a brief quotation (maker.md says 80 to both)
AI_WORDS = ("let's dive", "dive in", "delve", "tapestry", "in this lesson", "it's important to note", "it is important to note",
            "in conclusion", "great question", "fascinating", "testament to", "navigate the", "embark", "in today's world",
            "buckle up", "unpack", "\u2014")   # (the last: an em dash)
SKIP = re.compile(r"^(cover|title|title page|half ?title|copyright|copyright page|contents|table of contents|index|dedication)$", re.I)


class Chapter(TypedDict):
    title: str
    text: str


class Book(TypedDict):
    title: str
    by: str
    year: int                         # first published, as the book says (0: not said)
    file: str                         # the file's name
    chapters: "list[Chapter]"


class Lesson(TypedDict):              # one lesson of a plan
    title: str
    question: str
    covers: str                       # which chapters (and sections) it's drawn from
    sketch: str                       # what it teaches, in two or three sentences


class Plan(TypedDict):
    series: str                       # "Reading Carse"
    short: str                        # the book's short title, for the shelf
    year: int
    lessons: "list[Lesson]"


class NotABook(Exception): pass


# ---- the book ----

class _Text(HTMLParser):
    """An XHTML document's text: a paragraph a line, headings and breaks kept as lines; scripts and styles left out."""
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
        if not self.skip: self.out.append(data)

    def text(self) -> str:
        lines = (re.sub(r"[ \t\r\f\v\u00a0]+", " ", l).strip() for l in "".join(self.out).split("\n"))
        return "\n".join(l for l in lines if l)


def _tag(e) -> str: return e.tag.rsplit("}", 1)[-1]


def read_epub(path: str) -> Book:
    """The book at PATH (an EPUB) as chapters of text, in reading order, front and back matter left out. Raises
    NotABook if it isn't an EPUB we can read, or its text is encrypted (DRM; obfuscated fonts are fine)."""
    try: z = zipfile.ZipFile(path)
    except (OSError, zipfile.BadZipFile) as e: raise NotABook("not an EPUB: %s" % e)
    names = set(z.namelist())
    if "META-INF/rights.xml" in names: raise NotABook("it has DRM (rights.xml)")
    if "META-INF/encryption.xml" in names:
        enc = z.read("META-INF/encryption.xml").decode("utf-8", "replace")
        for uri in re.findall(r'URI="([^"]+)"', enc):
            if not re.search(r"\.(otf|ttf|woff2?)$", uri, re.I): raise NotABook("it has DRM (its text is encrypted)")
    try:
        cont = ET.fromstring(z.read("META-INF/container.xml"))
        opf_path = next(e.get("full-path") for e in cont.iter() if _tag(e) == "rootfile")
        opf = ET.fromstring(z.read(opf_path))
    except (KeyError, StopIteration, ET.ParseError) as e: raise NotABook("its package can't be read: %s" % e)
    base = posixpath.dirname(opf_path)
    meta = {}
    for e in opf.iter():
        t = _tag(e)
        if t in ("title", "creator", "date") and t not in meta and (e.text or "").strip(): meta[t] = e.text.strip()
    items, spine, ncx, nav = {}, [], "", ""
    for e in opf.iter():
        t = _tag(e)
        if t == "item":
            href = posixpath.normpath(posixpath.join(base, e.get("href", "")))
            items[e.get("id")] = href
            if e.get("media-type") == "application/x-dtbncx+xml": ncx = href
            if "nav" in (e.get("properties") or "").split(): nav = href
        elif t == "itemref" and e.get("linear") != "no": spine.append(e.get("idref"))
        elif t == "spine" and e.get("toc"): ncx = ncx or items.get(e.get("toc"), "")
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
    chapters = [c for c in chapters if len(c["text"].split()) >= 60 and not SKIP.match(c["title"].strip())]
    if not chapters: raise NotABook("no text in it")
    for k, c in enumerate(chapters):   # (an untitled one is named by its first line)
        c["text"] = c["text"].strip()
        if not c["title"]: c["title"] = c["text"].split("\n", 1)[0][:80] or "Part %d" % (k + 1)
    m = re.search(r"\d{4}", meta.get("date", ""))
    return {"title": meta.get("title", os.path.basename(path)), "by": meta.get("creator", ""), "year": int(m.group()) if m else 0,
            "file": os.path.basename(path), "chapters": chapters}


def _toc(z: zipfile.ZipFile, nav: str, ncx: str) -> "dict[str, str]":
    """{a document's path: the first table-of-contents label pointing into it} (nav.xhtml, else toc.ncx)."""
    out: "dict[str, str]" = {}
    def add(base: str, src: str, label: str) -> None:
        href = posixpath.normpath(posixpath.join(posixpath.dirname(base), src.split("#", 1)[0]))
        label = re.sub(r"\s+", " ", label).strip()
        if label and href not in out: out[href] = label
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
    except (KeyError, ET.ParseError): pass
    return out


def words(book: Book) -> int: return sum(len(c["text"].split()) for c in book["chapters"])


def book_text(book: Book) -> str:
    """The whole book as the model reads it: each chapter under a marked heading (what a lesson's cite names)."""
    head = "%s\nby %s%s\n" % (book["title"], book["by"] or "an unknown author", " (%d)" % book["year"] if book["year"] else "")
    return head + "".join("\n\n=== %s ===\n\n%s" % (c["title"], c["text"]) for c in book["chapters"])


# ---- quotations, looked for word for word ----

_TR = str.maketrans({"\u2018": "'", "\u2019": "'", "\u201a": "'", "\u201b": "'", "\u2032": "'", "\u201c": '"', "\u201d": '"',
                     "\u201e": '"', "\u2033": '"', "\u2013": "-", "\u2014": "-", "\u2012": "-", "\u2010": "-", "\u2011": "-",
                     "\u00ad": None, "\u2026": "..."})


def norm(s: str) -> str:
    """For finding a quotation: the same letters, words and punctuation; quotes, dashes, case and spaces don't count."""
    s = unicodedata.normalize("NFKC", s).translate(_TR).lower()
    s = re.sub(r"\s*-+\s*", "-", s)
    s = re.sub(r"[\"']", "", s)   # (a quotation's own marks, and an apostrophe's kind, aren't the author's words)
    return re.sub(r"\s+", " ", s).strip()


class Quotes:
    """The book, made ready for finding quotations in it: the whole text for an exact search, and its sentences for
    the nearest passage when a quotation isn't exact (a model's near-miss: a word changed, a comma moved)."""

    def __init__(self, book: Book) -> None:
        self.text = norm(" ".join(c["text"] for c in book["chapters"]))
        self.sents: "list[str]" = []
        for c in book["chapters"]:
            self.sents += [x.strip() for x in re.split(r"(?<=[.!?])[\"'\u201d\u2019)]?\s+|\n+", c["text"]) if x.strip()]
        self.nsents = [norm(x) for x in self.sents]
        self.words = [set(re.findall(r"[a-z0-9']+", x)) for x in self.nsents]

    def missing(self, quote: str) -> "list[str]":
        """The pieces of QUOTE not found in the book (none: it's the author's words). An ellipsis or [an insertion]
        splits it; each piece of three words or more is looked for."""
        out = []
        for piece in re.split(r"\.\.\.|\u2026|\[[^\]]*\]", quote):
            p = norm(piece).strip(" ,;:.!?-")
            if len(p.split()) >= 3 and p not in self.text: out.append(piece.strip())
        return out

    def nearest(self, piece: str) -> "tuple[float, str]":
        """The book's passage (one to three whole sentences) most like PIECE, and how alike (0 to 1)."""
        import difflib
        q = norm(piece)
        qw = set(re.findall(r"[a-z0-9']+", q))
        if not qw: return 0.0, ""
        cands = []
        for i in range(len(self.sents)):
            for n in (1, 2, 3):
                if i + n > len(self.sents): break
                w = set().union(*self.words[i:i + n])
                cands.append((len(qw & w) / len(qw | w), i, n))
        cands.sort(reverse=True)
        best = (0.0, "")
        for _, i, n in cands[:25]:
            r = difflib.SequenceMatcher(None, q, " ".join(self.nsents[i:i + n]), autojunk=False).ratio()
            if r > best[0]: best = (r, " ".join(self.sents[i:i + n]))
        return best

    def found(self, text: str) -> bool:
        """TEXT is the book's words: exactly, or as one of its passages but for a few characters."""
        return not self.missing(text) or self.nearest(text)[0] >= REPAIR


REPAIR = 0.93                         # a quotation this like one of the book's passages is made that passage


def repair(a: dict, quotes: Quotes) -> "list[str]":
    """A quotation of lesson A that is nearly one of the book's passages (a word or a mark off, no ellipsis) is made
    exactly that passage: the program's own double check, so a model's slip costs no round. Says what it changed."""
    out = []
    for p in a.get("parts") or []:
        for s in (p.get("flow") or []) if isinstance(p, dict) else []:
            q = s.get("quote") if isinstance(s, dict) else None
            if not isinstance(q, str) or not quotes.missing(q) or re.search(r"\.\.\.|\u2026|\[", q): continue
            r, best = quotes.nearest(q)
            if r >= REPAIR and abs(len(best) - len(q)) <= 0.15 * len(q):
                s["quote"] = best
                out.append("%r → %r" % (q, best))
    return out


# ---- the requests ----

def system(book: Book) -> str:
    """The system text of every request for one book: how to write (maker.md), a finished lesson as the example, and
    the book. The same for the plan and every lesson, so a model's cache reads the book once."""
    with open(os.path.join(HERE, "maker.md"), encoding="utf-8") as f: guide = f.read()
    with open(EXAMPLE, encoding="utf-8") as f: ex = json.load(f)
    for k in ("id", "series", "order", "book", "pin", "sources", "voice"): ex.pop(k, None)
    return ("%s\n\n## An example: a finished lesson from another series (Adam Smith's The Wealth of Nations)\n\n"
            "Its quality is the bar: the voice, the length of a passage, the pauses. Its subject is not yours.\n\n"
            "```json\n%s\n```\n\n## The book\n\n<book>\n%s\n</book>\n"
            % (guide.strip(), json.dumps(ex, ensure_ascii=False, indent=1), book_text(book)))


def plan_message(book: Book) -> str:
    n = words(book)
    want = "5 to 8" if n < 60000 else "8 to 12" if n < 200000 else "10 to 16"
    return ("Plan a series of %s lessons that together teach this book's central ideas, in an order a newcomer can "
            "follow (usually the book's own). Each lesson answers one real question a curious reader would ask, and "
            "is drawn from a stretch of the book you name. No two lessons teach the same idea.\n\n"
            "Answer with JSON only, in one ```json block:\n"
            '{"series": "Reading AUTHOR\'S SURNAME", "short": "the book\'s short title", "year": YEAR FIRST PUBLISHED '
            '(0 if you don\'t know), "lessons": [{"title": "a few words", "question": "the question it answers, as '
            'the listener would ask it", "covers": "which chapters (and sections)", "sketch": "what it teaches, two '
            'or three sentences"}]}' % want)


def lesson_message(plan: Plan, k: int) -> str:
    lines = ["%d. %s: %s (%s) %s" % (i + 1, l["title"], l["question"], l["covers"], l["sketch"]) for i, l in enumerate(plan["lessons"])]
    l = plan["lessons"][k]
    return ("The series, %s:\n%s\n\nWrite lesson %d, \"%s\".\nIts question: %s\nIt covers: %s\nWhat it teaches: %s\n\n"
            "Draw it from those pages: an idea from pages outside them belongs to the lesson that covers it. You may "
            "point briefly back to what an earlier lesson taught, or ahead to a later one, by what the plan above says it "
            "teaches. "
            "Answer with the lesson as JSON only, in one ```json block, in the example's shape: "
            '{"title", "question", "parts": [{"id", "title", "flow": [...]}], "socrates": [...]}; '
            'every quotation\'s "source" is "book".'
            % (plan["series"], "\n".join(lines), k + 1, l["title"], l["question"], l["covers"], l["sketch"]))


def fix_message(faults: "list[str]") -> str:
    return ("Your lesson has these problems:\n- %s\n\nFix them all and send the whole lesson again as JSON only, in one "
            "```json block. A quotation not found in the book: find the author's exact words in the book text and copy "
            "them character for character, or choose another passage." % "\n- ".join(faults))


def review_message(plan: Plan, k: int, draft: dict) -> str:
    l = plan["lessons"][k]
    lines = ["%d. %s: %s (%s) %s" % (i + 1, x["title"], x["question"], x["covers"], x["sketch"]) for i, x in enumerate(plan["lessons"])]
    return ("You are the editor now (see \"The editor's check\"). The series, %s:\n%s\n\nThe draft of lesson %d, \"%s\" "
            "(it covers %s):\n```json\n%s\n```\n\n"
            "First list the claims the narration makes about what the author says or argues (the ten that matter most), "
            "each with the author's words from the book that support it, copied character for character (a sentence or "
            "two; \"\" if you can't find any). A program looks for each in the book. Then list the problems.\n\n"
            "Answer with JSON only, in one ```json block:\n"
            '{"claims": [{"where": PART ID, "claim": "…", "evidence": "the author\'s exact words"}], '
            '"issues": [{"where": PART ID, "problem": "…", "fix": "…"}]}'
            % (plan["series"], "\n".join(lines), k + 1, l["title"], l["covers"], json.dumps(draft, ensure_ascii=False, indent=1)))


def check_review(r) -> "list[str]":
    if not isinstance(r, dict) or not isinstance(r.get("claims"), list) or not isinstance(r.get("issues"), list):
        return ['the review must be {"claims": [...], "issues": [...]}']
    return []


def review_issues(r: dict, quotes: "Quotes") -> "list[str]":
    """The editor's problems, and each claim whose evidence isn't in the book (the program's double check)."""
    out = []
    for c in r["claims"]:
        if not isinstance(c, dict) or not isinstance(c.get("claim"), str): continue
        ev = c.get("evidence") if isinstance(c.get("evidence"), str) else ""
        if not ev.strip() or not quotes.found(ev):
            out.append("(%s) UNSUPPORTED: %s. No passage of the book says it%s. Find what the author actually says and "
                       "follow it, or present it plainly as your own reading, or drop it."
                       % (c.get("where", "?"), c["claim"].rstrip(". "), " (the evidence given isn't in the book)" if ev.strip() else ""))
    for i in r["issues"]:
        if isinstance(i, dict) and isinstance(i.get("problem"), str):
            out.append("(%s) %s%s" % (i.get("where", "?"), i["problem"], " Fix: %s" % i["fix"] if isinstance(i.get("fix"), str) and i["fix"] else ""))
    return out


def revise_message(issues: "list[str]") -> str:
    return ("An editor read your lesson against the book and found these problems:\n- %s\n\nRevise the lesson to fix "
            "every one; keep everything that works. Send the whole lesson again as JSON only, in one ```json block."
            % "\n- ".join(issues))


def parse_json(text: str):
    """The JSON a model answered with: its ```json block, else the first {…} in it. Raises ValueError."""
    m = re.search(r"```(?:json)?\s*\n(.*?)\n```", text, re.S)
    s = m.group(1) if m else text[text.find("{"):text.rfind("}") + 1]
    return json.loads(s)


# ---- the checks ----

def check_plan(p) -> "list[str]":
    if not isinstance(p, dict): return ["the plan isn't a JSON object"]
    out = ["the plan has no %s" % k for k in ("series", "short") if not isinstance(p.get(k), str) or not p[k].strip()]
    ls = p.get("lessons")
    if not isinstance(ls, list) or len(ls) < 2: return out + ["the plan has fewer than two lessons"]
    for i, l in enumerate(ls):
        if not isinstance(l, dict) or any(not isinstance(l.get(k), str) or not l[k].strip() for k in ("title", "question", "covers", "sketch")):
            out.append("lesson %d lacks a title, question, covers or sketch" % (i + 1))
    return out


def _wc(s: str) -> int: return len(s.split())


def check_lesson(a, quotes: Quotes) -> "list[str]":
    """What's wrong with lesson A (empty: nothing): its shape, the length of a passage or a quotation, a phrase an AI
    would use, and every quotation that isn't the book's own words."""
    if not isinstance(a, dict): return ["the lesson isn't a JSON object"]
    out = ["it has no %s" % k for k in ("title", "question") if not isinstance(a.get(k), str) or not a[k].strip()]
    parts = a.get("parts")
    if not isinstance(parts, list) or len(parts) < 3: return out + ["it needs at least three parts"]
    ids, said = set(), []
    for i, p in enumerate(parts):
        where = "part %d" % (i + 1)
        if not isinstance(p, dict): out.append("%s isn't an object" % where); continue
        pid = p.get("id")
        if not isinstance(pid, str) or not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", pid): out.append("%s's id should be a short lowercase word" % where)
        elif pid in ids: out.append("two parts are called %r" % pid)
        else: ids.add(pid); where = "part %r" % pid
        if not isinstance(p.get("title"), str) or not p["title"].strip(): out.append("%s has no title" % where)
        flow = p.get("flow")
        if not isinstance(flow, list) or not flow: out.append("%s has no flow" % where); continue
        for s in flow:
            if not isinstance(s, dict): out.append("a step of %s isn't an object" % where); continue
            if isinstance(s.get("say"), str):
                said.append(s["say"])
                if _wc(s["say"]) > SAY_MAX: out.append("a say step of %s is %d words (at most 80: one screen): %r…" % (where, _wc(s["say"]), s["say"][:60]))
            elif isinstance(s.get("quote"), str):
                q = s["quote"]
                for k in ("cite", "plain", "think", "look_for"):
                    if not isinstance(s.get(k), str) or not s[k].strip(): out.append("the quotation %r… in %s has no %s" % (q[:50], where, k))
                if isinstance(s.get("plain"), str) and not s["plain"].startswith("Said another way: "): out.append("the plain of %r… must begin \"Said another way: \"" % q[:50])
                if _wc(q) > QUOTE_MAX: out.append("the quotation %r… is %d words (at most 80)" % (q[:50], _wc(q)))
                for m in quotes.missing(q):
                    r, best = quotes.nearest(m)
                    out.append("NOT IN THE BOOK word for word (%s): %r%s" % (where, m, "; the nearest passage in the book is: %r" % best if r >= 0.6 else ""))
                said += [x for x in (s.get("plain"), s.get("think")) if isinstance(x, str)]
            elif isinstance(s.get("think"), str):
                if not isinstance(s.get("look_for"), str): out.append("the think step %r… in %s has no look_for" % (s["think"][:50], where))
                said.append(s["think"])
            else: out.append("a step of %s is none of say, quote, think" % where)
    soc = a.get("socrates")
    if not isinstance(soc, list) or len(soc) < 2: out.append("it needs four socrates questions")
    else:
        for q in soc:
            if not isinstance(q, dict) or not isinstance(q.get("ask"), str) or not isinstance(q.get("look_for"), str):
                out.append("a socrates question lacks ask or look_for"); continue
            bad = [x for x in (q.get("parts") or []) if x not in ids]
            if not q.get("parts") or bad: out.append("the socrates question %r… names parts that aren't there: %s" % (q["ask"][:50], bad or "none"))
    low = " ".join(said).lower()
    for w in AI_WORDS:
        if w in low: out.append("it says %r: never (see the voice)" % ("an em dash" if w == "\u2014" else w))
    if re.search(r"(^|\n)\s*([-*\u2022]|\d+\.)\s|\*\*|#", " \n".join(said)): out.append("it has a list or markdown in what's said")
    n = sum(_wc(s) for s in said)
    if n < 700: out.append("it's only %d words said: write 1,000 to 1,400" % n)
    return out


# ---- the finished artifact ----

def slug(s: str, n: int = 40) -> str:
    s = unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode().lower()
    s = re.sub(r"[^a-z0-9]+", "-", s).strip("-")
    if len(s) > n: s = s[:n + 1].rsplit("-", 1)[0] if "-" in s[:n + 1] else s[:n]   # (cut between words)
    return s or "book"


def series_id(book: Book, plan: Plan) -> str:
    return slug(plan.get("short") or book["title"], 24)


def finish(a: dict, book: Book, plan: Plan, k: int) -> dict:
    """The lesson made into an artifact Home files under its book: id, series, order, the book as its source, voice."""
    year = plan.get("year") or book["year"]
    out = {"id": "%s-%02d-%s" % (series_id(book, plan), k + 1, slug(a["title"], 30)), "title": a["title"], "question": a["question"],
           "series": "%s, lesson %d" % (plan["series"], k + 1), "order": k + 1, "book": "book"}
    if isinstance(year, int) and year > 0: out["pin"] = {"year": year, "threshold": 8, "label": plan["short"]}
    out["sources"] = {"book": {"title": "%s%s" % (book["title"], " (%d)" % year if year else ""), "by": book["by"],
                               "short": plan["short"], "where": "Your copy: %s" % book["file"]}}
    out["voice"] = VOICE
    out["made"] = {"from": book["file"]}
    out["parts"], out["socrates"] = a["parts"], a["socrates"]
    return out


# ---- the pipeline: a job a step at a time (the Mac's driver and the Academy run the same steps) ----

PLAN_TOKENS, LESSON_TOKENS, REVIEW_TOKENS = 64000, 96000, 64000   # generous: a model that thinks at length still writes


class Ask(TypedDict):
    label: str                        # "plan", "lesson 3 draft", "lesson 3 review 1" …
    messages: list                    # the conversation so far (its system text: system(book), the same for all)
    max_tokens: int


class Answer(TypedDict, total=False):
    text: str                         # the answer's text
    message: dict                     # the answer as it goes back into the conversation
    done: str                         # why it ended ("end_turn", "max_tokens" …)
    err: str                          # it failed (the driver has already tried again)
    usage: dict
    s: float                          # seconds


class Job:
    """A plan or a lesson, made by a model and checked. plan() and lesson() are generators: each yields an Ask and is
    sent its Answer, and returns the plan or the finished artifact (None: it couldn't be made). The Mac's driver
    (tools/academy-book.py) answers them by the Kindle's keys; the Academy will by app.llm_turn.
    log: every step (its time, tokens, faults, repairs, the editor's issues); convs: every conversation."""

    def __init__(self, book: Book, quotes: Quotes, rounds: int = 2, reviews: int = 1, note=None) -> None:
        self.book, self.quotes, self.rounds, self.reviews = book, quotes, rounds, reviews
        self.note = note or (lambda m: None)
        self.log: "list[dict]" = []
        self.convs: "dict[str, list]" = {}

    def checked(self, label: str, conv: list, max_tokens: int, check):
        """Ask (CONV ends with the user's request), check what came and send its faults back, up to ROUNDS times:
        the parsed answer, or None."""
        self.convs[label] = conv
        for rnd in range(self.rounds + 1):
            a: Answer = yield {"label": label, "messages": conv, "max_tokens": max_tokens}
            e = {"step": label, "round": rnd + 1, "s": a.get("s"), "usage": a.get("usage"), "done": a.get("done")}
            self.log.append(e)
            if a.get("err") or not a.get("message"):
                e["err"] = a.get("err") or "no answer"
                self.note("%s: failed (%s)" % (label, e["err"]))
                return None
            conv.append(a["message"])
            try:
                got = parse_json(a.get("text", ""))
                faults = check(got)
            except ValueError as x:
                got = None
                faults = (["your answer was cut off at the length limit before its JSON ended: think less, write the JSON sooner"]
                          if a.get("done") == "max_tokens" else ["your answer isn't valid JSON (%s)" % x])
            e["faults"] = faults
            if isinstance(got, dict) and "_repaired" in got: e["repaired"] = got.pop("_repaired")
            self.note("%s, round %d: %s s, %s, %d faults%s" % (label, rnd + 1, a.get("s"), a.get("usage"), len(faults),
                                                               ", %d quotations repaired" % len(e["repaired"]) if e.get("repaired") else ""))
            for f in faults[:10]: self.note("    " + f[:240])
            if not faults: return got
            if rnd < self.rounds: conv.append({"role": "user", "content": fix_message(faults)})
        return None

    def check_lesson(self, a) -> "list[str]":
        fixed = repair(a, self.quotes) if isinstance(a, dict) else []
        out = check_lesson(a, self.quotes)
        if fixed: a["_repaired"] = fixed   # (taken off by checked(), into the log)
        return out

    def plan(self):
        return (yield from self.checked("plan", [{"role": "user", "content": plan_message(self.book)}], PLAN_TOKENS, check_plan))

    def lesson(self, plan: Plan, k: int):
        """Draft → the program's checks (faults sent back) → the editor's review against the book (each claim's
        evidence looked for by the program) → a revision → the program's checks again; up to REVIEWS times. A
        revision that doesn't pass leaves the last good draft."""
        name = "lesson %d" % (k + 1)
        conv = [{"role": "user", "content": lesson_message(plan, k)}]
        draft = yield from self.checked(name + " draft", conv, LESSON_TOKENS, self.check_lesson)
        if draft is None: return None
        for n in range(1, self.reviews + 1):
            r = yield from self.checked("%s review %d" % (name, n), [{"role": "user", "content": review_message(plan, k, draft)}],
                                        REVIEW_TOKENS, check_review)
            if r is None: break
            issues = review_issues(r, self.quotes)
            self.log[-1]["issues"], self.log[-1]["claims"] = issues, len(r["claims"])
            self.note("%s review %d: %d claims, %d issues" % (name, n, len(r["claims"]), len(issues)))
            for i in issues: self.note("    " + i[:240])
            if not issues: break
            conv.append({"role": "user", "content": revise_message(issues)})
            better = yield from self.checked("%s revision %d" % (name, n), conv, LESSON_TOKENS, self.check_lesson)
            if better is None: break
            draft = better
        return finish(draft, self.book, plan, k)
