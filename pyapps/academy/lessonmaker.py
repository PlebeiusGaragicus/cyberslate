"""
lessonmaker.py — the Academy's lessons (`style="lesson"`, pipeline `lesson-v1`): a book condensed to one of three
sizes, the time spent where the book hangs. 1/4 and 1/8 of its length are courses of lessons, each one sitting; the
third size is the whole book in one sitting of thirty minutes (`ratio` 0: QUICK), heard straight through with no
pauses, most of the book passed over in a sentence and the stretches it hangs on told.

A lesson plays in this order (assemble_lesson): what the last lesson ended on · the bottom lines, spoiled up front ·
the cast (who and what is new, who is back) · the body in the author's order, each stretch saying which bottom line it
lands · the bottom lines again. Every narrated step records the paragraphs it condenses (`from`), every bottom line
says whether the book reports it or the author argues it (`stance`), and a quotation is kept on merit, never to fill
a share. Pauses are written last, from the finished narration alone, each with the answer to speak when the
listener only listens.

Pipeline (LessonJob: generators that yield an Ask and are sent an Answer, as bookmaker.CompilerJob's):

  matter()            code   which chapters are the book: back matter, a timeline, captions and part-title pages are not
  extract_chunk()     model  bookmaker's Reading Card for each chunk of the body (claims, quotations, names)
  cast()              model  the book's cast: one spelling, a role that can stand in for the name
  plan()              model  a weight for every chunk, why, and what is passed over; then code: the size's words shared
                             out by weight (allocate), lessons cut at the author's breaks (cut_lessons)
  compile_overview()  model  unit 00: the book's bottom lines, cast, where the time goes, the book's own timeline
  compile_lesson()    model  the brief (bottom lines, cast) · the narration, a stretch at a time · the pauses · an audit
  compile_review()    code   the last unit: every lesson's bottom lines

The thirty-minute size has neither unit 00 nor the last unit (has_overview): its one lesson is the whole of it.
"""
import bisect
import hashlib
import json
import re
import unicodedata
from typing import Any

try:                                  # (where the compiler is kept in a package)
    from . import bookmaker as bm
except ImportError:
    import bookmaker as bm

STYLE_LESSON = "lesson"
PIPELINE = "lesson-v1"
RATIOS = (8, 4)                       # 1/8, 1/4 of the book's body
QUICK = 0                             # the `ratio` of the third size: the whole book in QUICK_MIN minutes, one sitting
SIZES = (QUICK,) + RATIOS
QUICK_MIN = 30
QUICK_CHUNK_WORDS = 350               # about what a stretch must get to be told at all in the quick size
QUICK_OFFER_MIN = 40                  # a book whose 1/8 already runs this short is not offered the quick size
WPM = 175                             # the voice, words a minute (main.py's minutes())
LESSON_MIN, LESSON_WORDS, LESSON_MAX = 1750, 2600, 3500   # one sitting: 10, 15, 20 minutes of narration
OPENING_WORDS = 300                   # bottom lines, cast and recap: said on top of the size's words
QUICK_WORDS = QUICK_MIN * WPM - OPENING_WORDS
GROUP_SRC_MAX = 6000                  # source words read in full by one narration pass
GROUP_WORDS = 1000                    # … and the most it is asked to write (more, and a pass thinks its tokens away)
NARRATION_TOKENS = 24000
MENTION_WORDS = 30
SCRAP_WORDS = 350
KINDS = ("argument", "history", "fiction")
CAST_KINDS = ("person", "place", "group", "work", "term")
STANCES = ("reports", "argues")
SCORE = {0: 0.0, 1: 0.3, 2: 1.0, 3: 2.0, 4: 3.2, 5: 4.5}   # a weight's share of the words, per word of source
PIN_UP, PIN_DOWN = 1.8, 0.3
MAX_NEW_NAMES = 6
LINE_MAX = 34                         # a bottom line's most words: one plain sentence, to be held in the head

BRIEF_TOKENS = 12000
CAST_TOKENS = 16000
PLAN_TOKENS = 24000
PAUSE_TOKENS = 14000
AUDIT_TOKENS = 24000        # (a lesson and all its source go in; the findings are short)
AUDIT_SRC_MAX = 18000       # source words one audit is given: a lesson with more is audited a stretch at a time

BACK_RE = re.compile(
    r"^(?:acknowledge?ments?|bibliograph\w*.*|notes?|endnotes|references|works cited|sources|further reading|index"
    r"|about the (?:author|publisher|type|book).*|also by.*|other books.*|photo(?:graph)?s?(?: section| credits| insert)?"
    r"|credits|illustrations?(?: credits)?|list of (?:illustrations|maps|figures|plates|tables).*|maps?|permissions"
    r"|glossary|appendi(?:x|ces).*|colophon|praise for.*|a note on (?:the )?(?:text|type|sources|translation|spelling).*"
    r"|reading group.*|discussion questions.*|excerpt from.*|newsletter.*|abbreviations)$",
    re.I,
)
CARD_RE = re.compile(r"^(?:a |the )?(?:time ?line|chronology)(?: of .*)?$", re.I)
UNTITLED_RE = re.compile(r"^(?:\d{1,4}|[ivxlcdm]{1,8}|part\s+[ivxlcdm0-9]+|book\s+[ivxlcdm0-9]+)$", re.I)
WHEN_RE = re.compile(r"^(?=.*\d)[\dA-Za-z\s.,/()–—-]{1,28}$")

KIND_RULES = {
    "argument": {
        "lines": "the author's claims, and the reasoning that links one to the next",
        "cast": "the author's own terms, and the few people or works the argument turns on",
        "quotes": "Old or dense prose is hard to follow by ear: quote rarely, and only a sentence that is clear aloud.",
        "stance": "A claim of the author's is said as the author's (\"%s argues\", \"%s's point is\") and is `argues`: in "
                  "a book that makes a case, that is most of it. `reports` is only for what the book gives as plain fact.",
    },
    "history": {
        "lines": "what happened, then what the author argues about it",
        "cast": "people, places and groups",
        "quotes": "Quote a source, or the author, when the wording itself is the evidence or the line is famous.",
        "stance": "What the book reports as having happened is stated plainly. The author's reading of it is said as "
                  "the author's (\"%s argues\", \"in %s's account\").",
    },
    "fiction": {
        "lines": "what happens, and what it shows",
        "cast": "characters, places, and the world's own words",
        "quotes": "Quotations carry the voice: use the author's own sentences where the voice is the point.",
        "stance": "What happens in the story is told plainly. What it shows is said as a reading (\"%s is showing\", "
                  "\"the scene suggests\"), never as something the story states. (%s)",
    },
}

ARGUES_WORDS = (
    "argues", "argue", "claims", "claim", "contends", "holds", "thinks", "believes", "according to", "in his view",
    "in her view", "in their view", "the author", "suggests", "maintains", "insists", "concludes", "account", "reading",
    "interprets", "sees", "shows", "showing", "proposes", "the point", "case", "thesis", "judges", "finds", "says",
)
ALLOWED_CAPS = {
    "i", "lesson", "chapter", "part", "book", "prologue", "epilogue", "preface", "introduction", "conclusion", "god",
    "january", "february", "march", "april", "may", "june", "july", "august", "september", "october", "november",
    "december", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday", "mr", "mrs", "dr", "st",
}


# ---- which chapters are the book ----

def matter(index: bm.BookIndex) -> "dict[int, str]":
    """Each chapter (1-based, as BookIndex numbers them) as "body" · "scrap" (a caption, an epigraph or a part-title
    page: read with the chapter it leads into) · "card" (the book's own timeline) · "back" (notes, credits, index)."""
    chs = index.book["chapters"]
    out: "dict[int, str]" = {}
    for i, ch in enumerate(chs, 1):
        t = " ".join(ch["title"].split()).strip(" .:")
        w = len(ch["text"].split())
        if CARD_RE.match(t): out[i] = "card"
        elif BACK_RE.match(t): out[i] = "back"
        elif (UNTITLED_RE.match(t) and w < SCRAP_WORDS) or w < 120: out[i] = "scrap"
        else: out[i] = "body"
    titled_body = [i for i in out if out[i] == "body" and not UNTITLED_RE.match(chs[i - 1]["title"].strip(" .:"))]
    last = max(titled_body) if titled_body else 0
    if last and any(out[i] == "back" for i in out if i > last):   # (what follows the back matter, untitled: an index)
        for i in out:
            if i > last and out[i] != "card": out[i] = "back"
    return out


def body_chunks(index: bm.BookIndex, mat: "dict[int, str]") -> "list[bm.Chunk]":
    return [c for c in index.chunks if mat.get(c["chapter"]) == "body"]


def scraps_before(index: bm.BookIndex, mat: "dict[int, str]") -> "dict[str, list[str]]":
    """{a body chunk's id: the scrap chunks that lead into its chapter} (a scrap after the last chapter is dropped)."""
    out: "dict[str, list[str]]" = {}
    held: "list[str]" = []
    for c in index.chunks:
        m = mat.get(c["chapter"])
        if m == "scrap": held.append(c["id"])
        elif m == "body":
            if held: out[c["id"]] = held
            held = []
        elif m == "back": held = []
    return out


def timeline(index: bm.BookIndex, mat: "dict[int, str]") -> "list[dict]":
    """The book's own timeline as [{"when", "what"}], or [] when it has none."""
    out: "list[dict]" = []
    for ch in sorted(i for i in mat if mat[i] == "card"):
        when, last_sec = "", ""
        for pid in index.para_order:
            p = index.paras[pid]
            if p["chapter"] != ch: continue
            t = p["text"].strip()
            if p["section"] and p["section"] != last_sec:
                last_sec, when = p["section"], p["section"]
            if CARD_RE.match(t): continue
            if WHEN_RE.match(t) and len(t.split()) <= 5:
                when = t
                continue
            out.append({"when": when, "what": t})
            when = ""
    return out


def size_of(v: Any) -> int:
    """V (a number or its text, from a job or a query) as one of SIZES; anything else is 1/8."""
    try: r = int(v)
    except (TypeError, ValueError): return RATIOS[0]
    return r if r in SIZES else RATIOS[0]


def size_label(ratio: int) -> str:
    return "%d min" % QUICK_MIN if ratio == QUICK else "1/%d" % ratio


def size_tag(ratio: int) -> str:
    """A size as it stands in an artifact's id and a build's folder."""
    return "q%d" % QUICK_MIN if ratio == QUICK else "l%d" % ratio


def budget(total: int, ratio: int) -> float:
    """The words of narration a size gives a body of TOTAL words (the quick size is never more than 1/8)."""
    return min(float(QUICK_WORDS), total / float(RATIOS[0])) if ratio == QUICK else total / float(ratio)


def has_overview(plan: dict) -> bool:
    """Whether a plan's course opens on a Book Overview and ends on a review: the quick size is its one lesson."""
    return plan.get("ratio", RATIOS[0]) != QUICK


def estimate(book: bm.Book, index: "bm.BookIndex | None" = None) -> "dict[int, dict]":
    """Before any model is asked: {ratio: {"words", "minutes", "lessons"}} for the screen that offers the sizes, in
    SIZES' order. The quick size is left out of a book whose 1/8 is already about as short."""
    ix = index or bm.BookIndex(book)
    body = sum(c["words"] for c in body_chunks(ix, matter(ix)))
    out = {}
    for r in RATIOS:
        w = body / r
        n = max(1, round(w / LESSON_WORDS))
        out[r] = {"words": int(w), "lessons": n, "minutes": max(1, round((w + n * OPENING_WORDS) / WPM))}
    if out[RATIOS[0]]["minutes"] > QUICK_OFFER_MIN:
        w = budget(body, QUICK)
        quick = {QUICK: {"words": int(w), "lessons": 1, "minutes": max(1, round((w + OPENING_WORDS) / WPM))}}
        quick.update(out)
        out = quick
    return out


def minutes_label(m: int) -> str:
    return "%d min" % m if m < 60 else ("%d h" % (m // 60) if m % 60 < 3 else "%d h %02d" % (m // 60, 5 * round((m % 60) / 5)))


# ---- words, names and numbers: what code can check of a condensation ----

def fold(s: str) -> str:
    """Lower case, accents and quotes off: how a name in the narration is matched to the book's spelling."""
    s = unicodedata.normalize("NFKD", s)
    return "".join(c for c in s if not unicodedata.combining(c)).replace("’", "'").lower()


TOKEN_RE = re.compile(r"[^\W\d_][\w'’-]*|\d[\d,.]*\d|\d")


def _stem(t: str) -> str:
    t = fold(t).strip("'-")
    for suf in ("'s", "s'"):
        if t.endswith(suf): t = t[:-2]
    return t


class Words:
    """The book's words, for checking a narrated step against the paragraphs it says it condenses."""

    def __init__(self, index: bm.BookIndex) -> None:
        self.index = index
        self.by_para: "dict[str, set[str]]" = {}
        self.all: "set[str]" = set()
        caps: "dict[str, int]" = {}
        lower: "set[str]" = set()
        for pid in index.para_order:
            ws: "set[str]" = set()
            text = index.paras[pid]["text"]
            for m in TOKEN_RE.finditer(text):
                tok = m.group(0)
                st = _stem(tok).replace(",", "") if tok[0].isdigit() else _stem(tok)
                if not st: continue
                ws.add(st)
                if tok[0].isdigit(): continue
                start = text[:m.start()].rstrip()
                mid = bool(start) and start[-1] not in ".!?:\"“‘("
                if tok[0].isupper() and mid: caps[st] = caps.get(st, 0) + 1
                elif tok[0].islower(): lower.add(st)
            self.by_para[pid] = ws
            self.all |= ws
        self.names = {w for w, n in caps.items() if n >= 2 and w not in lower}   # proper nouns: never seen lower-case
        self.sorted = sorted(self.all)

    def near(self, st: str) -> bool:
        """ST or a close form of it is in the book ("Europeans" when the book says "European")."""
        if st in self.all: return True
        if len(st) < 6: return False
        pre = st[:max(5, len(st) - 2)]
        k = bisect.bisect_left(self.sorted, pre)
        return k < len(self.sorted) and self.sorted[k].startswith(pre)

    def of(self, pids: "list[str]") -> "set[str]":
        out: "set[str]" = set()
        for p in pids: out |= self.by_para.get(p, set())
        return out

    def find(self, st: str, scope: "list[str]", near: "list[str]") -> str:
        """The paragraph of SCOPE that has ST, nearest to the NEAR ones ("" if none has it)."""
        hits = [p for p in scope if st in self.by_para.get(p, ())]
        if not hits: return ""
        if not near: return hits[0]
        order = {p: k for k, p in enumerate(self.index.para_order)}
        at = [order[p] for p in near if p in order] or [0]
        return min(hits, key=lambda p: min(abs(order[p] - a) for a in at))


def claims_of(text: str, words: Words) -> "tuple[list[tuple[str, str]], list[tuple[str, str]]]":
    """What TEXT asserts that code can look up: ([(as written, stem)] names, [(as written, digits)] numbers). A name
    is a capitalised word that isn't just opening a sentence, or one the book never writes in lower case."""
    names: "list[tuple[str, str]]" = []
    nums: "list[tuple[str, str]]" = []
    for m in TOKEN_RE.finditer(text):
        tok = m.group(0)
        if tok[0].isdigit():
            d = tok.replace(",", "").rstrip(".")
            if len(d) >= 2 and d.replace(".", "").isdigit(): nums.append((tok, d))
            continue
        if not tok[0].isupper(): continue
        st = _stem(tok)
        if len(st) < 3 or st in ALLOWED_CAPS: continue
        start = text[:m.start()].rstrip()
        opens = not start or start[-1] in ".!?:\"“‘("
        if opens and st not in words.names: continue
        names.append((tok, st))
    return names, nums


def ground(text: str, frm: "list[str]", scope: "list[str]", words: Words, known: "set[str]", where: str) -> "list[str]":
    """Check TEXT's names and numbers against the paragraphs FRM it cites, adding to FRM (in place) the paragraph of
    SCOPE where one is found. Returns the faults: a name that is nowhere in the book, a number that is nowhere in
    SCOPE. KNOWN: stems that need no paragraph (the author, the cast)."""
    faults: "list[str]" = []
    have = words.of(frm)
    names, nums = claims_of(text, words)
    for tok, st in names:
        if st in known or st in have: continue
        hit = words.find(st, scope, frm)
        if hit:
            frm.append(hit); have |= words.by_para[hit]
        elif not words.near(st):
            faults.append("%s names %r, which is nowhere in the book: say only what the source says" % (where, tok))
    for tok, d in nums:
        if d in have: continue
        hit = words.find(d, scope, frm)
        if hit:
            frm.append(hit); have |= words.by_para[hit]
        else:
            faults.append("%s gives the number %s, which is not in this lesson's source paragraphs" % (where, tok))
    order = {p: k for k, p in enumerate(words.index.para_order)}
    frm.sort(key=lambda p: order.get(p, 0))
    return faults


def spoken_faults(text: str, where: str) -> "list[str]":
    """bookmaker's check of spoken text, for a lesson: a book's chapters may be named, and "embarked" is a voyage."""
    out = []
    for f in bm._check_spoken_text(text, where, [], allow_chapter_ref=True):
        if "'embark'" in f and not re.search(r"\bembark(?:s|ed|ing)? (?:on|upon) (?:a|an|the|this|our) (?:journey|adventure|exploration)", text, re.I):
            continue
        out.append(f)
    return out


def _ids(v: Any, valid: "set[str]") -> "tuple[list[str], list[str]]":
    """A `from` as the model wrote it → (the ids that exist in VALID, the ones that don't). "c9.p004-c9.p007" and
    "c9.p004..p007" are ranges."""
    if isinstance(v, str): v = [x for x in re.split(r"[,\s]+", v) if x]
    good: "list[str]" = []
    bad: "list[str]" = []
    for x in v if isinstance(v, list) else []:
        s = str(x).strip().strip("[]")
        m = re.fullmatch(r"(c\d+)\.p(\d+)\s*(?:-|\.\.|–)\s*(?:c\d+\.)?p?(\d+)", s)
        if m:
            for n in range(int(m.group(2)), min(int(m.group(3)), int(m.group(2)) + 80) + 1):
                pid = "%s.p%03d" % (m.group(1), n)
                if pid in valid and pid not in good: good.append(pid)
            continue
        if s in valid:
            if s not in good: good.append(s)
        elif s: bad.append(s)
    return good, bad


def _sig(*v: Any) -> str:
    return hashlib.sha1(json.dumps(v, sort_keys=True, ensure_ascii=False).encode()).hexdigest()[:8]


def _wc(s: str) -> int:
    return len(s.split())


# ---- the cast ----

def cast_candidates(index: bm.BookIndex, cards: "list[dict]", chunks: "list[bm.Chunk]", limit: int = 110) -> "list[dict]":
    """Names from the Reading Cards, counted in the book: [{"name", "kind", "role", "mentions", "first"}], the most
    mentioned first. (A card without `names` gives its concepts as terms.)"""
    text = fold(" \n".join(index.paras[p]["text"] for c in chunks for p in c["para_ids"]))
    seen: "dict[str, dict]" = {}
    for card in cards:
        items = [x for x in (card.get("names") or []) if isinstance(x, dict)]
        if not items:
            items = [{"name": x.get("term"), "kind": "term", "role": x.get("definition"), "para_id": x.get("para_id")}
                     for x in (card.get("concepts") or []) if isinstance(x, dict)]
        for x in items:
            name = " ".join(str(x.get("name") or "").split())
            key = fold(name)
            if len(key) < 3 or len(name) > 60: continue
            e = seen.get(key)
            if e is None:
                n = len(re.findall(r"(?<![\w])%s(?![\w])" % re.escape(key), text))
                if not n: continue
                kind = str(x.get("kind") or "person").lower()
                e = seen[key] = {"name": name, "kind": kind if kind in CAST_KINDS else "person",
                                 "role": " ".join(str(x.get("role") or "").split())[:120], "mentions": n,
                                 "first": str(x.get("para_id") or ""), "cards": 0}
            e["cards"] += 1
    out = sorted(seen.values(), key=lambda e: (-e["cards"], -e["mentions"], e["name"]))[:limit]
    for e in out: e.pop("cards", None)
    return out


CAST_SYS = (
    "You are preparing the cast list of a book for listeners who will hear it condensed and read aloud. A listener "
    "cannot glance back: a name is only useful if it is spelled one way and comes with a role that could stand in for "
    "it. Use only what is in the list you are given: never add a name or a fact from your own knowledge. "
    "Respond with JSON only, inside one ```json block."
)


def cast_prompt(book: bm.Book, cands: "list[dict]", keep: int) -> str:
    return (
        "Book: \"%s\" by %s.\n\n"
        "Names found while reading it (mentions: how often the book uses that spelling):\n```json\n%s\n```\n\n"
        "Return the book's cast as JSON:\n"
        "{\n"
        '  "cast": [\n'
        '    {"name": "the spelling to use, exactly as one of the names above",\n'
        '     "variants": ["other spellings or forms of the SAME person, place or thing from the list above"],\n'
        '     "kind": "person|place|group|work|term",\n'
        '     "role": "who or what this is, as a short spoken phrase that could replace the name: \'the governor of Cuba\'"}\n'
        "  ]\n"
        "}\n"
        "Rules:\n"
        "- Keep the %d or so entries a listener needs to follow the whole book; leave out the incidental.\n"
        "- One entry for each person, place or thing: fold different spellings, titles and short forms into `variants` "
        "(\"Hernando Cortés\", \"Cortés\" and \"Cortes\" are one entry). Never fold two different people together.\n"
        "- `name` is the form the book uses most. A person's `name` is how the listener will hear them called.\n"
        "- `role`: 2 to 12 plain words, no name in it, true for the whole book, no full stop."
        % (book["title"], book["by"] or "an unknown author",
           json.dumps([{k: e[k] for k in ("name", "kind", "role", "mentions")} for e in cands], ensure_ascii=False, indent=0),
           keep)
    )


def check_cast(got: Any, index: bm.BookIndex, chunks: "list[bm.Chunk]") -> "list[str]":
    """Validate the model's cast and finish it in place: mentions counted, the commonest spelling made the name,
    where it first appears. `got["cast"]` comes out most-mentioned first."""
    if not isinstance(got, dict) or not isinstance(got.get("cast"), list) or not got["cast"]:
        return ['return {"cast": [...]}']
    pids = [p for c in chunks for p in c["para_ids"]]
    folded = [(p, fold(index.paras[p]["text"])) for p in pids]
    text = " \n".join(t for _, t in folded)

    def count(s: str) -> int:
        return len(re.findall(r"(?<![\w])%s(?![\w])" % re.escape(fold(s)), text)) if s.strip() else 0

    faults: "list[str]" = []
    out: "list[dict]" = []
    taken: "set[str]" = set()
    for e in got["cast"]:
        if not isinstance(e, dict) or not isinstance(e.get("name"), str) or not e["name"].strip():
            faults.append("a cast entry has no name"); continue
        forms = [" ".join(e["name"].split())] + [" ".join(str(v).split()) for v in (e.get("variants") or []) if str(v).strip()]
        counts = {f: count(f) for f in dict.fromkeys(forms)}
        forms = [f for f in counts if counts[f] > 0 and fold(f) not in taken]
        if not forms:
            faults.append("%r is not in the book under that spelling: use a name from the list" % e["name"]); continue
        role = bm.normalize_spoken(str(e.get("role") or "")).rstrip(".")
        if not role or _wc(role) > 16:
            faults.append("%r needs a role of 2 to 12 words" % e["name"]); continue
        # (a longer form that contains a shorter one counts the shorter's mentions too: the shorter is what is said)
        name = max(forms, key=lambda f: (counts[f], -len(f)))
        for f in forms: taken.add(fold(f))
        first = ""
        pat = re.compile("|".join(r"(?<![\w])%s(?![\w])" % re.escape(fold(f)) for f in forms))
        for p, t in folded:
            if pat.search(t): first = p; break
        kind = str(e.get("kind") or "person").lower()
        out.append({"name": name, "variants": [f for f in forms if f != name], "kind": kind if kind in CAST_KINDS else "person",
                    "role": role, "mentions": sum(counts[f] for f in forms if f == name or fold(name) not in fold(f)),
                    "first": first, "first_chunk": index.para_to_chunk.get(first, "")})
    if not faults:
        out.sort(key=lambda x: -x["mentions"])
        got["cast"] = out
    return faults


def cast_stems(cast: "list[dict]") -> "set[str]":
    out: "set[str]" = set()
    for e in cast:
        for f in [e["name"]] + list(e.get("variants") or []):
            for m in TOKEN_RE.finditer(f): out.add(_stem(m.group(0)))
    return out


def respell(text: str, cast: "list[dict]") -> str:
    """TEXT with every variant spelling of a cast name replaced by the name (the listener hears one spelling)."""
    for e in cast:
        for v in sorted(e.get("variants") or [], key=len, reverse=True):
            if fold(v) == fold(e["name"]) or fold(e["name"]) in fold(v) or fold(v) in fold(e["name"]): continue   # (a longer or shorter form: fine to hear)
            text = re.sub(r"(?<![\w])%s(?![\w])" % re.escape(v), e["name"], text)
    return text


# ---- the plan: weights (the model's), words and lessons (code's) ----

PLAN_SYS = (
    "You are a teacher who has one short course to give on a whole book. Time is short, so you decide where it goes: "
    "the parts the book hangs on get the time, and the rest is passed over in a sentence. Weigh what the author says "
    "the book is about (the introduction, the conclusion, how chapters open), what later chapters lean on, and claims "
    "over the detail that supports them. What is merely vivid does not earn time. You are given a Reading Card for "
    "every stretch of the book; judge from those alone. Respond with JSON only, inside one ```json block."
)


def plan_prompt(book: bm.Book, index: bm.BookIndex, chunks: "list[bm.Chunk]", cards: "list[dict]", ratio: int) -> str:
    by = {c.get("chunk_id"): c for c in cards}
    rows = []
    for c in chunks:
        card = by.get(c["id"], {})
        rows.append({
            "chunk": c["id"], "chapter": c["title"], "words": c["words"], "summary": card.get("summary", ""),
            "claims": [{"claim": x.get("claim", ""), "para_id": x.get("para_id", "")}
                       for x in (card.get("claims") or [])[:5] if isinstance(x, dict)],
        })
    total = sum(c["words"] for c in chunks)
    ratio = ratio or RATIOS[0]            # (the weights are asked once and serve every size: the quick one reads them as 1/8 does)
    return (
        "Book: \"%s\" by %s (%s). The body is %d words; the course will be 1/%d of that, about %d words read aloud "
        "(%s).\n\n"
        "Reading Cards, in the book's order:\n```json\n%s\n```\n\n"
        "Return the plan as JSON:\n"
        "{\n"
        '  "kind": "argument|history|fiction",\n'
        '  "abstract": "2 to 4 plain sentences: what the book says and how it runs",\n'
        '  "bottom_lines": [\n'
        '    {"text": "One whole spoken sentence that gives away something the book ends up saying",\n'
        '     "stance": "reports|argues", "from": ["para_id of a claim above that carries it"]}\n'
        "  ],\n"
        '  "sections": [\n'
        '    {"chunk": "ch1", "weight": 3, "why": "One sentence: why it gets this much",\n'
        '     "skip": "When the weight is 0, 1 or 2: one sentence naming what is being passed over"}\n'
        "  ]\n"
        "}\n"
        "Rules:\n"
        "- `kind`: argument (a case is made), history (events are told and interpreted), fiction (a story).\n"
        "- `bottom_lines`: 3 to 5, the whole book's, each one sentence of at most %d words. They are the content itself, "
        "spoiled: what happens, what the author concludes, why it matters. Never \"the listener will learn\". "
        "`stance`: reports (the book gives it as fact) or "
        "argues (it is the author's claim or reading; then the sentence says so, naming the author).\n"
        "- `sections`: every chunk above, once, in order. `weight` is how much of that stretch survives:\n"
        "  5 the book hangs on it · 4 a main support · 3 needed to follow · 2 supporting detail, the gist in a few "
        "sentences · 1 passed over in a sentence or two · 0 passed over with its neighbours in one sentence.\n"
        "- Spread the weights: at 1/%d most of the book cannot be a 4 or a 5. A stretch of digression, repetition, "
        "example after example, or scholarly housekeeping is a 0 or a 1, and `skip` says what it was."
        % (book["title"], book["by"] or "an unknown author", book["year"] or "year unknown", total, ratio,
           total // ratio, minutes_label(max(1, round(total / ratio / WPM))),
           json.dumps(rows, ensure_ascii=False, indent=0), LINE_MAX - 6, ratio)
    )


def check_lines(lines: Any, valid: "set[str]", scope: "list[str]", words: Words, known: "set[str]", author: str,
                lo: int = 3, hi: int = 5) -> "list[str]":
    """Bottom lines as the model wrote them, checked and normalised in place."""
    if not isinstance(lines, list) or not (lo <= len(lines) <= hi):
        return ["bottom_lines must be %d to %d" % (lo, hi)]
    faults: "list[str]" = []
    sur = fold(author.split()[-1]) if author.strip() else ""
    for k, b in enumerate(lines, 1):
        where = "bottom line %d" % k
        if not isinstance(b, dict) or not isinstance(b.get("text"), str) or not b["text"].strip():
            faults.append("%s has no text" % where); continue
        b["text"] = bm.normalize_spoken(b["text"])
        if _wc(b["text"]) > LINE_MAX: faults.append("%s is %d words (at most %d: one sentence to remember)" % (where, _wc(b["text"]), LINE_MAX))
        if re.search(r"\b(?:you(?:'ll| will) (?:be able|learn|see|understand|discover)|learners? will|listeners? will|we(?:'ll| will) (?:explore|look|see|cover))\b", b["text"], re.I):
            faults.append("%s promises instead of telling: state the outcome itself" % where)
        faults.extend(spoken_faults(b["text"], where))
        if b.get("stance") not in STANCES:
            faults.append("%s stance must be reports or argues" % where); continue
        low = fold(b["text"])
        if sur and re.search(r"\b%s(?:'s)?\s+(?:\w+\s+){0,2}(?:argu|claim|contend|point|view|case|thesis|reading|account|holds|insist|maintain|suggest|propos|conclu|think|believ)" % re.escape(sur), low):
            b["stance"] = "argues"   # (the sentence says it is the author's: the label follows the sentence)
        if b["stance"] == "argues" and not ((sur and sur in low) or any(w in low for w in ARGUES_WORDS)):
            faults.append("%s is the author's claim (argues): the sentence must say so (\"%s argues…\")" % (where, author.split()[-1] if author.strip() else "The author"))
        good, bad = _ids(b.get("from"), valid)
        if bad or not good:
            faults.append("%s `from` must be para_ids of the source (%s)" % (where, ", ".join(bad[:3]) or "none given")); continue
        b["from"] = good
        faults.extend(ground(b["text"], b["from"], scope, words, known, where))
    return faults


def check_plan(got: Any, index: bm.BookIndex, chunks: "list[bm.Chunk]", words: Words, known: "set[str]", author: str) -> "list[str]":
    if not isinstance(got, dict): return ["the plan must be a JSON object"]
    faults: "list[str]" = []
    if got.get("kind") not in KINDS: faults.append("kind must be one of %s" % ", ".join(KINDS))
    if not isinstance(got.get("abstract"), str) or _wc(got["abstract"]) < 12: faults.append("abstract: 2 to 4 sentences")
    else: got["abstract"] = bm.normalize_spoken(got["abstract"])
    scope = [p for c in chunks for p in c["para_ids"]]
    faults.extend(check_lines(got.get("bottom_lines"), set(scope), scope, words, known, author))
    secs = got.get("sections")
    want = [c["id"] for c in chunks]
    if not isinstance(secs, list):
        return faults + ["sections must list every chunk"]
    by: "dict[str, dict]" = {}
    for s in secs:
        if not isinstance(s, dict) or s.get("chunk") not in want:
            faults.append("sections names an unknown chunk %r" % (s.get("chunk") if isinstance(s, dict) else s)); continue
        w = s.get("weight")
        if isinstance(w, float) and w == int(w): w = int(w)
        if not isinstance(w, int) or isinstance(w, bool) or not 0 <= w <= 5:
            faults.append("%s: weight must be a whole number from 0 to 5" % s["chunk"]); continue
        s["weight"] = w
        s["why"] = bm.normalize_spoken(str(s.get("why") or ""))
        s["skip"] = bm.normalize_spoken(str(s.get("skip") or ""))
        if not s["why"]: faults.append("%s: say why in one sentence" % s["chunk"])
        if w <= 2 and not s["skip"]: faults.append("%s: weight %d needs `skip`, naming what is passed over" % (s["chunk"], w))
        by[s["chunk"]] = s
    missing = [c for c in want if c not in by]
    if missing: faults.append("sections leaves out: %s" % ", ".join(missing[:12]))
    if not faults:
        ws = [by[c]["weight"] for c in want]
        if len(want) >= 4 and len(set(ws)) < 2:
            faults.append("every stretch has the same weight: decide where the time goes")
        elif len(want) >= 8 and sum(1 for w in ws if w >= 4) > 0.6 * len(ws):
            faults.append("most of the book is a 4 or a 5: a short course cannot keep it all, so pass more over")
        got["sections"] = [by[c] for c in want]
    return faults


def _scores(chunks: "list[bm.Chunk]", sections: "list[dict]", pins: "dict[str, int] | None") -> "dict[str, float]":
    """Each chunk's claim on the words: its weight's share for every word of its source, as the reader pinned it."""
    out: "dict[str, float]" = {}
    for c, s in zip(chunks, sections):
        sc = SCORE[int(s["weight"])]
        pin = int((pins or {}).get(str(c["chapter"]), 0) or 0)
        if pin > 0: sc = max(sc, SCORE[3]) * PIN_UP
        elif pin < 0: sc *= PIN_DOWN
        out[c["id"]] = sc * c["words"]
    return out


def allocate(chunks: "list[bm.Chunk]", sections: "list[dict]", ratio: int, pins: "dict[str, int] | None" = None,
             mention: "list[str] | None" = None) -> "dict[str, int]":
    """The size's words shared among the chunks by weight: {chunk id: words}. No chunk gets more than half its
    source; a weight of 0 gets a mention, and so does every chunk in MENTION (the quick size's passed-over ones, so
    that its words go to the stretches it tells). PINS: {chapter number as text: 1 (more) or -1 (less)}, the reader's."""
    n = {c["id"]: c["words"] for c in chunks}
    score = _scores(chunks, sections, pins)
    for cid in mention or []: score[cid] = 0.0
    total = budget(sum(n.values()), ratio)
    out: "dict[str, int]" = {}
    for cid in n:
        if score[cid] <= 0: out[cid] = int(min(MENTION_WORDS, n[cid] // 2))
    rest = max(0.0, total - sum(out.values()))
    live = [cid for cid in n if cid not in out]
    while live:
        tot = sum(score[c] for c in live)
        over = [c for c in live if rest * score[c] / tot > n[c] / 2.0]
        if not over:
            for c in live: out[c] = int(round(rest * score[c] / tot))
            break
        for c in over:
            out[c] = n[c] // 2
            rest -= out[c]
            live.remove(c)
        rest = max(0.0, rest)
    for cid in n:
        if score[cid] > 0: out[cid] = max(out[cid], min(40, n[cid] // 2))
    return out


def passed_over(chunks: "list[bm.Chunk]", sections: "list[dict]", pins: "dict[str, int] | None" = None,
                ratio: int = RATIOS[0]) -> "list[str]":
    """The chunks that are named and not narrated: a weight of 0 or 1 (2, when the reader pinned the chapter down),
    unless the reader pinned the chapter up. The quick size tells fewer still: of the rest, only as many as can each
    have about QUICK_CHUNK_WORDS (the heaviest, then the ones with the largest claim on the words; a chapter pinned
    up is always told, one pinned down never)."""
    pin = {c["id"]: int((pins or {}).get(str(c["chapter"]), 0) or 0) for c in chunks}
    out = [c["id"] for c, s in zip(chunks, sections)
           if pin[c["id"]] <= 0 and int(s["weight"]) <= (2 if pin[c["id"]] < 0 else 1)]
    if ratio != QUICK: return out
    score = _scores(chunks, sections, pins)
    weight = {c["id"]: int(s["weight"]) for c, s in zip(chunks, sections)}
    told = [c["id"] for c in chunks if c["id"] not in out and pin[c["id"]] >= 0]
    told.sort(key=lambda cid: (pin[cid] > 0, weight[cid], score[cid]), reverse=True)
    keep = max(1, int(round(budget(sum(c["words"] for c in chunks), ratio) / QUICK_CHUNK_WORDS)))
    keep = max(keep, sum(1 for cid in told if pin[cid] > 0))
    kept = set(told[:keep])
    return [c["id"] for c in chunks if c["id"] not in kept]


def _span_title(index: bm.BookIndex, cids: "list[str]", split: "dict[int, tuple[int, int]]") -> "tuple[str, str]":
    """(a short title, the full span) of a run of chunks, from the book's own chapter titles."""
    seen: "list[int]" = []
    for cid in cids:
        ch = index.chunk_map[cid]["chapter"]
        if ch not in seen: seen.append(ch)
    names = []
    for ch in seen:
        t = " ".join(index.book["chapters"][ch - 1]["title"].split())
        if ch in split: t += " (part %d of %d)" % split[ch]
        names.append(t)
    heads = [t.split(":", 1)[0].strip() for t in names]
    short = names[0] if len(names) == 1 else "%s to %s" % (heads[0], heads[-1])
    return short[:72], "; ".join(names)


def cut_lessons(index: bm.BookIndex, chunks: "list[bm.Chunk]", alloc: "dict[str, int]") -> "list[list[str]]":
    """Lessons as runs of chunk ids, one sitting each, cut at the author's breaks: a chapter that gets little shares
    a lesson with its neighbours, one that gets a great deal is cut between its sections."""
    chapters: "list[list[str]]" = []
    for c in chunks:
        if chapters and index.chunk_map[chapters[-1][0]]["chapter"] == c["chapter"]: chapters[-1].append(c["id"])
        else: chapters.append([c["id"]])
    pieces: "list[list[str]]" = []
    for ch in chapters:
        w = sum(alloc[c] for c in ch)
        k = 1 if w <= LESSON_MAX else max(2, round(w / float(LESSON_WORDS)))
        if k == 1 or len(ch) < 2:
            pieces.append(ch); continue
        cur: "list[str]" = []
        cur_w, done, made = 0.0, 0.0, 0
        for cid in ch:
            cur.append(cid); cur_w += alloc[cid]
            left = k - made - 1
            if left > 0 and done + cur_w >= w * (made + 1) / k - alloc[cid] / 2.0:
                pieces.append(cur); done += cur_w; made += 1; cur, cur_w = [], 0.0
        if cur: pieces.append(cur)
    lessons: "list[list[str]]" = []
    cur, cur_w = [], 0
    for p in pieces:
        w = sum(alloc[c] for c in p)
        if cur and cur_w + w > LESSON_MAX:
            lessons.append(cur); cur, cur_w = [], 0
        cur = cur + p; cur_w += w
        if cur_w >= LESSON_WORDS:
            lessons.append(cur); cur, cur_w = [], 0
    if cur: lessons.append(cur)
    size = lambda l: sum(alloc[c] for c in l)
    k = 0
    while k < len(lessons) and len(lessons) > 1:   # (a sitting too short to be one joins the shorter neighbour)
        if size(lessons[k]) >= LESSON_MIN * 0.7: k += 1; continue
        near = [j for j in (k - 1, k + 1) if 0 <= j < len(lessons) and size(lessons[j]) + size(lessons[k]) <= LESSON_MAX * 1.15]
        if not near: k += 1; continue
        j = min(near, key=lambda j: size(lessons[j]))
        lo, hi = min(j, k), max(j, k)
        lessons[lo:hi + 1] = [lessons[lo] + lessons[hi]]
        k = lo
    return lessons


def cut_groups(index: bm.BookIndex, cids: "list[str]", alloc: "dict[str, int]", passed: "list[str]") -> "list[list[str]]":
    """A lesson's chunks in runs that one narration pass reads and writes: at most GROUP_SRC_MAX words of source in
    full (a passed-over chunk is read as its card, and costs nothing) and about GROUP_WORDS to write."""
    out: "list[list[str]]" = []
    cur: "list[str]" = []
    src, bud = 0, 0
    for cid in cids:
        c = index.chunk_map[cid]
        full = 0 if cid in passed else c["words"]
        new_ch = bool(cur) and index.chunk_map[cur[-1]]["chapter"] != c["chapter"]
        if cur and full and (src + full > GROUP_SRC_MAX or bud + alloc[cid] > GROUP_WORDS
                             or (new_ch and bud >= 500 and src + full > GROUP_SRC_MAX // 2)):
            out.append(cur); cur, src, bud = [], 0, 0
        cur.append(cid); src += full; bud += alloc[cid]
    if cur: out.append(cur)
    return out


def build_plan(book: bm.Book, index: bm.BookIndex, weights: dict, ratio: int, pins: "dict[str, int] | None" = None,
               short: str = "") -> dict:
    """The plan as the builders keep it (a bookmaker Blueprint with more in it): the model's WEIGHTS turned into
    words and lessons. Code only: changing a pin or the ratio asks no model."""
    mat = matter(index)
    chunks = body_chunks(index, mat)
    quick = ratio == QUICK
    passed = passed_over(chunks, weights["sections"], pins, ratio)
    alloc = allocate(chunks, weights["sections"], ratio, pins, passed if quick else None)
    lessons = [[c["id"] for c in chunks]] if quick else cut_lessons(index, chunks, alloc)
    scr = scraps_before(index, mat)
    where: "dict[int, list[int]]" = {}
    for k, cids in enumerate(lessons):
        for ch in dict.fromkeys(index.chunk_map[c]["chapter"] for c in cids): where.setdefault(ch, []).append(k)
    sec = {s["chunk"]: s for s in weights["sections"]}
    short = (short or "").strip() or bm._clean_short_title(book["title"])
    units = []
    for k, cids in enumerate(lessons):
        split = {ch: (ks.index(k) + 1, len(ks)) for ch, ks in where.items() if len(ks) > 1 and k in ks}
        title, covers = (short[:72], "the whole book, first chapter to last") if quick else _span_title(index, cids, split)
        w = sum(alloc[c] for c in cids)
        top = max(cids, key=lambda c: (sec[c]["weight"], alloc[c]))
        units.append({
            "id": "l%02d" % (k + 1), "title": title, "covers": covers,
            "question": "About %s. %s" % (minutes_label(max(1, round((w + OPENING_WORDS) / WPM))), sec[top]["why"]),
            "why_it_matters": "", "enduring_understanding": "", "objectives": [], "prerequisites": [],
            "misconceptions": [], "do_not_introduce": [], "sketch": "",
            "chunks": cids, "words": w, "groups": cut_groups(index, cids, alloc, passed),
            "sig": _sig(ratio, GROUP_SRC_MAX, GROUP_WORDS, [(c, int(round(alloc[c] / 50.0)), c in passed) for c in cids]),
        })
    by_ch: "list[dict]" = []
    for c in chunks:
        if not by_ch or by_ch[-1]["chapter"] != c["chapter"]:
            by_ch.append({"chapter": c["chapter"], "title": " ".join(c["title"].split()), "source": 0, "words": 0,
                          "why": "", "skip": "", "_w": -1, "pin": int((pins or {}).get(str(c["chapter"]), 0) or 0)})
        row, s = by_ch[-1], sec[c["id"]]
        row["source"] += c["words"]; row["words"] += alloc[c["id"]]
        if s["weight"] > row["_w"]: row["_w"], row["why"] = s["weight"], s["why"]
        if c["id"] in passed and s["skip"] and not row["skip"]: row["skip"] = s["skip"]
    for row in by_ch: row.pop("_w")
    total = sum(alloc.values())
    return {
        "series": "%s (%s)" % (short, size_label(ratio)), "short": short, "year": book["year"], "style": STYLE_LESSON,
        "ratio": ratio, "kind": weights["kind"], "abstract": weights["abstract"], "bottom_lines": weights["bottom_lines"],
        "words": total, "minutes": max(1, round((total + OPENING_WORDS * len(units)) / WPM)),
        "alloc": alloc, "passed": passed, "sections": weights["sections"], "scraps": scr, "chapters": by_ch,
        "timeline": timeline(index, mat), "pins": dict(pins or {}), "units": units,
    }


# ---- one lesson: the brief ----

BRIEF_SYS = (
    "You are a teacher preparing the opening of one spoken lesson on part of a book. The listener wants the outcome "
    "first: before the lesson walks through the text they hear, in a few plain sentences, where it ends up. Those "
    "bottom lines are the content itself, given away: what happens, what the author concludes, why it matters. "
    "They are never a list of topics and never a promise of what the listener will be able to do. Use only the "
    "Reading Cards you are given. Decide quickly and write: a few lines of thought, not pages. "
    "Respond with JSON only, inside one ```json block."
)


def _digest(card: dict, quotes: bool = True, claims: int = 99) -> dict:
    d = {"summary": card.get("summary", ""),
         "claims": [{"claim": x.get("claim", ""), "para_id": x.get("para_id", "")}
                    for x in (card.get("claims") or [])[:claims] if isinstance(x, dict)]}
    if quotes:
        d["quotes"] = [{"para_id": x.get("para_id", ""), "text": x.get("text", ""), "why": x.get("why", "")}
                       for x in (card.get("quotes") or []) if isinstance(x, dict)]
    return d


def brief_prompt(book: bm.Book, plan: dict, k: int, index: bm.BookIndex, cards: "list[dict]", cast: "list[dict]",
                 introduced: "list[str]") -> str:
    u = plan["units"][k]
    by = {c.get("chunk_id"): c for c in cards}
    rules = KIND_RULES[plan["kind"]]
    author = (book["by"] or "The author").split()[-1]
    quick = not has_overview(plan)
    rows = []
    for cid in u["chunks"]:
        w = plan["alloc"][cid]
        over = cid in plan["passed"]
        # (the quick size's brief reads every card of the book: a passed-over stretch gives its summary and one claim)
        rows.append(dict(_digest(by.get(cid, {}), quotes=False, claims=(1 if over else 4) if quick else 99),
                         chunk=cid, chapter=index.chunk_map[cid]["title"],
                         gets="passed over" if over else "about %d words" % w))
    scope_text = fold(" ".join(index.paras[p]["text"] for cid in u["chunks"] for p in index.chunk_map[cid]["para_ids"]))
    here = []
    for e in cast:
        forms = [e["name"]] + list(e.get("variants") or [])
        n = sum(len(re.findall(r"(?<![\w])%s(?![\w])" % re.escape(fold(f)), scope_text)) for f in forms)
        if n: here.append({"name": e["name"], "role": e["role"], "kind": e["kind"], "times": n,
                           "heard_before": e["name"] in introduced})
    here.sort(key=lambda x: -x["times"])
    mins = minutes_label(max(1, round(u["words"] / WPM)))
    if quick:
        this = ("This lesson is the whole book in one sitting, about %d words (%s): the stretches the book hangs on are "
                "told, and every other is passed over in a sentence. The book's bottom lines, as the plan has them "
                "(yours may be these, said for the ear):\n%s"
                % (u["words"], mins, "\n".join("- %s" % b["text"] for b in plan["bottom_lines"])))
        opens = ("One or two spoken sentences that place the listener: that this is the whole of this book, by this "
                 "author, in about %s. Nothing else." % ("half an hour" if 25 <= round(u["words"] / WPM) <= 35 else mins))
    else:
        this = "This is lesson %d of %d, covering: %s. It will run about %d words (%s)." % (
            k + 1, len(plan["units"]), u["covers"], u["words"], mins)
        opens = ("One or two spoken sentences that place the listener: which lesson of which book this is, and "
                 "which stretch of it. Nothing else.")
    return (
        "Book: \"%s\" by %s (%s). The whole book, in short: %s\n"
        "%s\n\n"
        "Reading Cards for this stretch, in order (`gets`: how much of the lesson each has):\n```json\n%s\n```\n\n"
        "The book's cast, as it appears in this stretch (`times`: how often; `heard_before`: an earlier lesson "
        "introduced it):\n```json\n%s\n```\n\n"
        "Return JSON:\n"
        "{\n"
        '  "title": "A short title for this lesson, at most 60 characters, no lesson number",\n'
        '  "question": "One sentence: what this lesson settles",\n'
        '  "opens": "%s",\n'
        '  "bottom_lines": [\n'
        '    {"text": "One whole spoken sentence", "stance": "reports|argues", "from": ["para_ids of the claims it rests on"]}\n'
        "  ],\n"
        '  "cast": ["names from the cast above that this lesson will use"]\n'
        "}\n"
        "Rules:\n"
        "- `bottom_lines`: 3 to 5, in the order the text reaches them. For this book they are %s. Each is one plain "
        "sentence with one idea in it, at most %d words, that stands by itself: something a listener can hold in their "
        "head through the lesson. Draw them from the stretches that get the most words.\n"
        "- `stance`: %s\n"
        "- `cast`: only the names a listener must hold to follow this lesson: at most %d that were not heard before, "
        "plus the heard ones it uses. Everyone else will be called by their role. For this book the cast is %s.\n"
        "- Spoken English: no lists, no markdown, no em dashes, no \"in this lesson we will\"."
        % (book["title"], book["by"] or "an unknown author", book["year"] or "year unknown", plan["abstract"],
           this, json.dumps(rows, ensure_ascii=False, indent=0), json.dumps(here[:40], ensure_ascii=False, indent=0), opens,
           rules["lines"], LINE_MAX - 6, rules["stance"] % (author, author), MAX_NEW_NAMES, rules["cast"])
    )


def check_brief(got: Any, plan: dict, k: int, index: bm.BookIndex, cast: "list[dict]", introduced: "list[str]",
                words: Words, known: "set[str]", author: str) -> "list[str]":
    if not isinstance(got, dict): return ["the brief must be a JSON object"]
    u = plan["units"][k]
    faults: "list[str]" = []
    for key, mx in (("title", 12), ("question", 40), ("opens", 60)):
        if not isinstance(got.get(key), str) or not got[key].strip(): faults.append("the brief lacks %s" % key); continue
        got[key] = bm.normalize_spoken(got[key])
        if _wc(got[key]) > mx: faults.append("%s is %d words (at most %d)" % (key, _wc(got[key]), mx))
        if key != "title": faults.extend(spoken_faults(got[key], key))
    if isinstance(got.get("title"), str):
        got["title"] = re.sub(r"^lesson\s+\d+\s*[:.–-]\s*", "", got["title"], flags=re.I).strip()[:72]
    scope = [p for cid in u["chunks"] for p in index.chunk_map[cid]["para_ids"]]
    faults.extend(check_lines(got.get("bottom_lines"), set(scope), scope, words, known, author))
    names = {e["name"]: e for e in cast}
    by_fold = {fold(n): n for n in names}
    for e in cast:
        for v in e.get("variants") or []: by_fold.setdefault(fold(v), e["name"])
    picks: "list[str]" = []
    for n in got.get("cast") if isinstance(got.get("cast"), list) else []:
        hit = by_fold.get(fold(str(n)))
        if hit and hit not in picks: picks.append(hit)
    new = [n for n in picks if n not in introduced]
    if len(new) > MAX_NEW_NAMES:
        faults.append("the cast has %d names the listener has not heard before (at most %d: the rest go by their role): %s"
                      % (len(new), MAX_NEW_NAMES, ", ".join(new)))
    got["cast"] = picks
    return faults


# ---- one lesson: the narration, a stretch at a time ----

def guide(sections: "tuple[str, ...]" = ("2", "3", "4", "7")) -> str:
    """maker.md's numbered sections SECTIONS (the voice, faithfulness, quotations, lessons)."""
    full = bm._guide_text()
    parts = re.split(r"(?m)^(?=## \d+\.)", full)
    keep = [parts[0].strip()] + [p.strip() for p in parts[1:] if p[3:].split(".", 1)[0].strip() in sections]
    return "\n\n".join(keep)


def narration_system() -> str:
    return (
        guide()
        + "\n\n## Your task: one stretch of a lesson\n"
        "You write the spoken body of one stretch of a lesson, from the source paragraphs you are given and nothing "
        "else. The lesson's opening (its bottom lines and cast) and its closing are already written: begin in the "
        "text, end in the text. A separate pass writes the questions. The plan is already made: do not deliberate at "
        "length, write. Respond with JSON only, in one ```json block."
    )


def _lesson_cast(cast: "list[dict]", names: "list[str]") -> "list[dict]":
    by = {e["name"]: e for e in cast}
    return [by[n] for n in names if n in by]


def group_ctx(plan: dict, k: int, j: int, index: bm.BookIndex, brief: dict, allowed: "list[str]") -> dict:
    """What a narration pass of lesson K's group J is held to (check_narration's CTX)."""
    u = plan["units"][k]
    cids = u["groups"][j]
    alloc = plan["alloc"]
    full = [c for c in cids if c not in plan["passed"]]
    over = [c for c in cids if c in plan["passed"]]
    pids = [p for c in cids for p in index.chunk_map[c]["para_ids"]]
    carried = [n for n, b in enumerate(brief["bottom_lines"], 1) if any(p in pids for p in b["from"])]
    return {"cids": cids, "full": full, "over": over, "budget": sum(alloc[c] for c in cids),
            "scope": [p for c in u["chunks"] for p in index.chunk_map[c]["para_ids"]],
            "group_pids": pids, "carried": carried, "allowed": allowed,
            "scraps": [s for c in cids for s in plan["scraps"].get(c, [])]}


def narration_prompt(book: bm.Book, plan: dict, k: int, j: int, index: bm.BookIndex, cards: "list[dict]",
                     cast: "list[dict]", brief: dict, ctx: dict, before: str) -> str:
    u = plan["units"][k]
    by = {c.get("chunk_id"): c for c in cards}
    sec = {s["chunk"]: s for s in plan["sections"]}
    alloc = plan["alloc"]
    rules = KIND_RULES[plan["kind"]]
    author = (book["by"] or "The author").split()[-1]
    where = []
    for c in ctx["cids"]:
        ch = index.chunk_map[c]
        if c in ctx["over"]:
            where.append("- %s (%s, %d words of source): PASSED OVER in one or two sentences. What is there: %s"
                         % (c, ch["title"], ch["words"], sec[c]["skip"] or by.get(c, {}).get("summary", "")))
        else:
            where.append("- %s (%s, %d words of source): about %d words. %s" % (c, ch["title"], ch["words"], alloc[c], sec[c]["why"]))
    cands = [q for c in ctx["full"] for q in _digest(by.get(c, {}))["quotes"]]
    n_parts = "1 or 2" if ctx["budget"] < 700 else "2 or 3" if ctx["budget"] < 1500 else "3 or 4"
    max_q = max(1, ctx["budget"] // 350)
    lines = "\n".join("%d. %s [%s]" % (n, b["text"], b["stance"]) for n, b in enumerate(brief["bottom_lines"], 1))
    people = "\n".join("- %s: %s" % (e["name"], e["role"]) for e in _lesson_cast(cast, ctx["allowed"])) or "(none: everyone goes by their role)"
    scraps = ""
    if ctx["scraps"]:
        scraps = ("\nCaptions and epigraphs that stand before this chapter in the book (not part of its text; leave them "
                  "out unless the chapter itself turns on one):\n<before>\n%s\n</before>\n" % index.render_chunks(ctx["scraps"]))
    passed = ""
    if ctx["over"]:
        passed = "\nPassed-over stretches, as their Reading Cards (you are not shown their text):\n```json\n%s\n```\n" % json.dumps(
            [dict(_digest(by.get(c, {}), quotes=False), chunk=c) for c in ctx["over"]], ensure_ascii=False, indent=0)
    return (
        "Book: \"%s\" by %s (%s).\n"
        "%s: \"%s\". %s\n\n"
        "The lesson's bottom lines. The listener has just heard them; the body is where each one lands:\n%s\n"
        "This stretch lands: %s.\n\n"
        "The lesson's cast, spelled exactly so. Its people are the only people you may call by name: anyone else is "
        "called by their role (\"the governor of Cuba\"), never by name:\n%s\n\n"
        "What the listener heard just before this stretch: %s\n\n"
        "The words you have: about %d in all, said and quoted together. Where they go (the plan; keep to it):\n%s\n\n"
        "Quotations noticed while reading (candidates only):\n```json\n%s\n```\n%s"
        "\nSource, the only text you may draw on (every paragraph is tagged with its [para_id]):\n<source>\n%s\n</source>\n%s\n"
        "Write this stretch as JSON:\n"
        "{\n"
        '  "parts": [\n'
        "    {\n"
        '      "id": "short-slug",\n'
        '      "title": "A plain title for this part, at most 6 words",\n'
        '      "line": 0,\n'
        '      "steps": [\n'
        '        {"say": "One flowing spoken paragraph", "from": ["c1.p004", "c1.p005"]},\n'
        '        {"para_id": "c1.p006", "quote": "The exact sentence(s)", "plain": "Said another way: ...", "why": "better|known"},\n'
        '        {"say": "One or two sentences naming what the author does next and that we are moving past it", "over": ["chunk id"], "from": []}\n'
        "      ]\n"
        "    }\n"
        "  ]\n"
        "}\n"
        "Rules:\n"
        "- %s parts, in the author's order. Never reorder the book, and never add to it.\n"
        "- `line`: the number of the bottom line this part lands, or 0. A part that lands one opens by saying so in a "
        "natural sentence (\"This is the second point: the account with no surrender in it.\"). A part lands at "
        "most one; when the stretch lands several, give each its own part if you can.\n"
        "- `say`: 40 to 220 words, whole sentences made to be heard. `from`: every paragraph it condenses, in order. "
        "A name, a date or a number you say must be in those paragraphs.\n"
        "- A PASSED OVER stretch gets one `say` step where it falls, with `over` naming its chunk: tell the listener "
        "in a sentence or two what the author does there (\"%s now spends a chapter on…\") and what matters of it "
        "for us. Passed-over stretches that stand next to each other may share one step, `over` naming each of them. "
        "Nothing drops out silently.\n"
        "- %s\n"
        "- A cast name that has not been heard for a while comes back with its role.\n"
        "- Quotations: none are required. Keep one only for one of two reasons, given in `why`: \"better\" (it says the "
        "point better than a paraphrase could) or \"known\" (it is a line people know the book by). At most %d here. "
        "Copy it character for character from its paragraph: 1 to 3 whole sentences, at most 80 words. %s\n"
        "- Do not greet, do not announce the lesson, do not sum up at the end, and ask the listener nothing.\n"
        "- No em dashes, no markdown, no lists, none of the banned phrases."
        % (book["title"], book["by"] or "an unknown author", book["year"] or "year unknown",
           "Lesson %d of %d" % (k + 1, len(plan["units"])) if has_overview(plan)
           else "The whole book in one sitting of about %s, most of it passed over" % minutes_label(max(1, round(u["words"] / WPM))),
           brief["title"], brief["question"], lines,
           ("bottom line%s %s" % ("" if len(ctx["carried"]) == 1 else "s", ", ".join(str(n) for n in ctx["carried"])))
           if ctx["carried"] else "none of them directly; it carries the story or the argument between them",
           people, before, ctx["budget"], "\n".join(where),
           json.dumps(cands[:10], ensure_ascii=False, indent=0), scraps,
           index.render_chunks(ctx["full"]), passed, n_parts, author, rules["stance"] % (author, author), max_q,
           rules["quotes"])
    )


def check_narration(nar: Any, ctx: dict, index: bm.BookIndex, cast: "list[dict]", words: Words, known: "set[str]",
                    tag: str) -> "tuple[list[str], list[str]]":
    """One stretch's narration, checked and normalised in place: (faults, faults of length alone). On no faults,
    nar["_parts"] holds the parts ready for assemble_lesson, their ids prefixed TAG."""
    if not isinstance(nar, dict) or not isinstance(nar.get("parts"), list) or not nar["parts"]:
        return ['return {"parts": [...]}'], []
    faults: "list[str]" = []
    valid = set(ctx["scope"])
    allowed_chunks = {index.para_to_chunk[p] for p in ctx["scope"]}
    allowed = set(ctx["allowed"])
    others = [e for e in cast if e["kind"] == "person" and e["name"][:1].isupper() and e["name"] not in allowed]   # (people: the names a listener loses)
    seen_ids: "set[str]" = set()
    say_w = q_w = n_q = 0
    over_done: "set[str]" = set()
    lines_done: "set[int]" = set()
    clean: "list[dict]" = []
    for i, p in enumerate(nar["parts"]):
        where = "part %d" % (i + 1)
        if not isinstance(p, dict): faults.append("%s is not an object" % where); continue
        pid = bm.slug(str(p.get("id") or p.get("title") or "part"), 28)
        while pid in seen_ids: pid += "-b"
        seen_ids.add(pid)
        title = " ".join(str(p.get("title") or "").split())
        if not title: faults.append("%s has no title" % where); continue
        where = "part %r" % title
        line = p.get("line") if isinstance(p.get("line"), int) and not isinstance(p.get("line"), bool) else 0
        if line and line not in ctx["carried"]: line = 0
        if line: lines_done.add(line)
        steps = p.get("steps") if isinstance(p.get("steps"), list) else p.get("flow")
        if not isinstance(steps, list) or not steps: faults.append("%s has no steps" % where); continue
        flow: "list[dict]" = []
        for st in steps:
            if not isinstance(st, dict): faults.append("%s has a step that is not an object" % where); continue
            if isinstance(st.get("quote"), str) and st["quote"].strip():
                qp = str(st.get("para_id") or "").strip()
                if _wc(st["quote"]) > bm.QUOTE_MAX:
                    faults.append("%s quotation in [%s] is %d words (at most %d)" % (where, qp, _wc(st["quote"]), bm.QUOTE_MAX)); continue
                ok, snapped, err = index.verify_quote(qp, st["quote"].strip(), allowed_chunks)
                if not ok: faults.append("%s quotation: %s" % (where, err)); continue
                pl = bm.normalize_spoken(str(st.get("plain") or ""))
                if not pl: faults.append("%s quotation in [%s] has no `plain`" % (where, qp)); continue
                if not pl.startswith("Said another way: "):
                    pl = "Said another way: " + re.sub(r"^said another way[:,\s-]+", "", pl, flags=re.I)
                pl = respell(pl, cast)
                faults.extend(spoken_faults(pl, "%s plain" % where))
                q_w += _wc(snapped); n_q += 1
                flow.append({"quote": snapped, "source": "book", "cite": index.cite_for(qp), "para_id": qp, "plain": pl,
                             "why": "known" if str(st.get("why") or "").strip().lower().startswith("known") else "better"})
            elif isinstance(st.get("say"), str) and st["say"].strip():
                txt = respell(bm.normalize_spoken(st["say"]), cast)
                w = _wc(txt)
                if w > bm.SAY_MAX: faults.append("%s has a say step of %d words (at most %d): %r…" % (where, w, bm.SAY_MAX, txt[:50]))
                faults.extend(spoken_faults(txt, where))
                for e in others:
                    if re.search(r"(?<![\w])%s(?![\w])" % re.escape(e["name"]), txt):
                        faults.append("%s names %s, who is not in this lesson's cast: say %r instead" % (where, e["name"], e["role"]))
                step: "dict[str, Any]" = {"say": txt}
                ov = [c for c in (st.get("over") if isinstance(st.get("over"), list) else [st.get("over")]) if c in ctx["over"]]
                good, bad = _ids(st.get("from"), valid)
                if ov:
                    over_done.update(ov)
                    ps = [x for c in ov for x in index.chunk_map[c]["para_ids"]]
                    step["over"] = {"from": ps[0], "to": ps[-1], "title": index.chunk_map[ov[0]]["title"],
                                    "words": sum(index.chunk_map[c]["words"] for c in ov)}
                    step["from"] = good
                    for f in ground(txt, list(ps), ctx["scope"], words, known, where):
                        if "nowhere in the book" in f: faults.append(f)
                else:
                    if bad: faults.append("%s cites %s, not paragraphs of this lesson's source" % (where, ", ".join(bad[:4])))
                    if not good:
                        faults.append("%s: the step %r… has no `from` (the para_ids it condenses)" % (where, txt[:40])); continue
                    faults.extend(ground(txt, good, ctx["scope"], words, known, where))
                    step["from"] = good
                say_w += w
                flow.append(step)
            else:
                faults.append("%s has a step that is neither `say` nor `quote`" % where)
        if not any("say" in s for s in flow): faults.append("%s needs at least one say step" % where); continue
        clean.append({"id": "%s-%s" % (tag, pid), "title": title[:60], "objectives": ["b%d" % line] if line else [],
                      "line": line, "flow": flow})
    for c in ctx["over"]:
        if c not in over_done:
            faults.append("the passed-over stretch %s is not named: give it one `say` step with \"over\": [\"%s\"]" % (c, c))
    if ctx["carried"] and not lines_done:
        faults.append("no part has a `line`, though this stretch lands bottom line %s" % " and ".join(str(n) for n in ctx["carried"]))
    total = say_w + q_w
    soft: "list[str]" = []
    b = ctx["budget"]
    if total and q_w > max(bm.QUOTE_MAX, 0.35 * total):
        faults.append("quotations are %d of %d words: they crowd out the narration, keep the best" % (q_w, total))
    if total < 0.7 * b - 25:
        (faults if total < 0.45 * b - 25 else soft).append("this stretch is %d words; the plan gives it about %d: tell more of what the source says" % (total, b))
    elif total > 1.35 * b + 40:
        (faults if total > 1.8 * b + 60 else soft).append("this stretch is %d words; the plan gives it about %d: cut to what the bottom lines need" % (total, b))
    if not faults: nar["_parts"] = clean
    return faults, soft


# ---- one lesson: the pauses, written from the finished narration ----

PAUSE_SYS = (
    "You write the pauses of a finished spoken lesson: the questions that make a listener bring back what they just "
    "heard. You are given only the lesson as it will be spoken. A question, its answer and its rubric may rest only "
    "on what was said BEFORE the pause. Each pause has a spoken answer of one or two sentences, said aloud after two "
    "seconds to a listener who is only listening; `look_for` is the teacher's rubric and is never read out. "
    "Respond with JSON only, inside one ```json block."
)


def lesson_script(parts: "list[dict]") -> str:
    out = []
    for p in parts:
        out.append("[%s] %s%s" % (p["id"], p["title"], " (lands bottom line %d)" % p["line"] if p.get("line") else ""))
        for s in p["flow"]:
            if s.get("quote"): out.append('  QUOTE: "%s"\n  PLAIN: %s' % (s["quote"], s.get("plain", "")))
            elif s.get("say"): out.append("  SAY: %s" % s["say"])
    return "\n".join(out)


def pause_prompt(brief: dict, parts: "list[dict]", found: "list[dict] | None" = None, quiet: bool = False) -> str:
    """FOUND: what an editor found wrong with a first set of pauses, when they are written again. QUIET: a lesson
    heard straight through (the quick size): no pauses, only the questions for after it."""
    again = ""
    if found:
        again = ("\n\nAn editor read a first set of pauses for this lesson and found these defects. Write the pauses again "
                 "without them:\n- " + "\n- ".join("(after %s) %s Fix: %s" % (x.get("where", "?"), x.get("problem", ""), x.get("fix", "")) for x in found))
    return _pause_prompt(brief, parts, quiet) + again


def _pause_prompt(brief: dict, parts: "list[dict]", quiet: bool = False) -> str:
    n = 2 if sum(_wc(s.get("say") or s.get("quote") or "") for p in parts for s in p["flow"]) < 1400 else 3
    if quiet:
        rule = ("- `pauses`: none. This lesson is heard straight through with nothing asked on the way: return "
                "\"pauses\": []. The questions below are for after it, for a listener who wants to find out what stayed.\n")
    else:
        rule = (
            "- %d to %d pauses, each after a different part, spread through the lesson, each on a different bottom line "
            "(`line`: its number). `check` asks for what was just said, in the listener's own words; `apply` asks them to "
            "use it on a case of their own. At least one is a check.\n"
            "- `think`: ONE question, at most 30 words, that can be held in the head and answered aloud. Name the thing "
            "asked about; never \"that idea\". Never \"write\".\n"
            "- `answer`: at most 45 words, plain, in the lesson's own terms. `hint`: at most 25 words.\n" % (n, n + 1))
    return (
        "Lesson: \"%s\". %s\n"
        "Its bottom lines:\n%s\n\n"
        "The lesson as spoken (your only source):\n<lesson>\n%s\n</lesson>\n\n"
        "Return JSON:\n"
        "{\n"
        '  "pauses": [\n'
        '    {"after": "id of the part it follows", "kind": "check|apply", "line": 1,\n'
        '     "think": "One spoken question",\n'
        '     "answer": "The answer, as one or two spoken sentences",\n'
        '     "look_for": "What a good answer has in it (the rubric)",\n'
        '     "misconceptions": ["A wrong idea a listener is likely to have here"],\n'
        '     "hint": "One spoken nudge that does not give the answer away"}\n'
        "  ],\n"
        '  "socrates": [\n'
        '    {"ask": "An oral-exam question", "parts": ["ids of the parts that teach it"], "line": 1,\n'
        '     "look_for": "Grounded in those parts", "misconceptions": ["A common wrong answer"]}\n'
        "  ],\n"
        '  "retrieval": [\n'
        '    {"line": 1, "part": "part id", "prompt": "A short question to ask days later", "answer": "One or two sentences"}\n'
        "  ]\n"
        "}\n"
        "Rules:\n"
        "%s"
        "- `socrates`: exactly 4, harder than the pauses: explain it, apply it, answer someone who has it wrong, "
        "connect two of the bottom lines. Together they cover every bottom line.\n"
        "- `retrieval`: 3 to 5, one for each bottom line first."
        % (brief["title"], brief["question"],
           "\n".join("%d. %s" % (k, b["text"]) for k, b in enumerate(brief["bottom_lines"], 1)),
           lesson_script(parts), rule)
    )


def check_pauses(got: Any, brief: dict, parts: "list[dict]", quiet: bool = False) -> "list[str]":
    """QUIET: a lesson with no pauses (any written are dropped); its oral-exam questions and cards are still wanted."""
    if not isinstance(got, dict): return ["return a JSON object"]
    faults: "list[str]" = []
    ids = [p["id"] for p in parts]
    nl = len(brief["bottom_lines"])

    def line_of(x: dict) -> int:
        v = x.get("line")
        if isinstance(v, str) and v.strip().lstrip("b").isdigit(): v = int(v.strip().lstrip("b"))
        return v if isinstance(v, int) and not isinstance(v, bool) and 1 <= v <= nl else 0

    ps = got.get("pauses")
    if quiet:
        got["pauses"] = []
    elif not isinstance(ps, list) or not 1 <= len(ps) <= 5:
        faults.append("write 2 to 4 pauses")
    else:
        seen: "set[str]" = set()
        for i, p in enumerate(ps, 1):
            where = "pause %d" % i
            if not isinstance(p, dict): faults.append("%s is not an object" % where); continue
            if p.get("after") not in ids: faults.append("%s `after` must be a part id (%s)" % (where, ", ".join(ids))); continue
            if p["after"] in seen: faults.append("two pauses follow part %r: spread them" % p["after"])
            seen.add(p["after"])
            if p.get("kind") not in ("check", "apply"): faults.append("%s kind must be check or apply" % where)
            p["line"] = line_of(p)
            if not p["line"]: faults.append("%s `line` must be a bottom line's number (1 to %d)" % (where, nl))
            for key, mx in (("think", bm.THINK_MAX), ("answer", 55), ("look_for", 90), ("hint", bm.HINT_MAX)):
                if not isinstance(p.get(key), str) or not p[key].strip(): faults.append("%s lacks %s" % (where, key)); continue
                p[key] = bm.normalize_spoken(p[key])
                if _wc(p[key]) > mx: faults.append("%s %s is %d words (at most %d)" % (where, key, _wc(p[key]), mx))
                if key != "look_for": faults.extend(spoken_faults(p[key], "%s %s" % (where, key)))
            if isinstance(p.get("think"), str) and p["think"].count("?") > 2: faults.append("%s asks several questions at once" % where)
            if not isinstance(p.get("misconceptions"), list): p["misconceptions"] = []
            p["misconceptions"] = [bm.normalize_spoken(str(m)) for m in p["misconceptions"] if str(m).strip()][:3]
        if not any(isinstance(p, dict) and p.get("kind") == "check" for p in ps): faults.append("at least one pause is a check")
    soc = got.get("socrates")
    if not isinstance(soc, list) or len(soc) != 4:
        faults.append("write exactly 4 socrates questions")
    else:
        for i, q in enumerate(soc, 1):
            if not isinstance(q, dict) or not isinstance(q.get("ask"), str) or not isinstance(q.get("look_for"), str):
                faults.append("socrates %d lacks ask or look_for" % i); continue
            q["ask"] = re.sub(r"^\s*\(?\d+\)?[.)]?\s+", "", bm.normalize_spoken(q["ask"]))
            q["look_for"] = bm.normalize_spoken(q["look_for"])
            q["parts"] = [x for x in (q.get("parts") or []) if x in ids] or ids[:1]
            n = line_of(q)
            q["objective"] = "b%d" % (n or 1)
            q.pop("line", None)
            if not isinstance(q.get("misconceptions"), list): q["misconceptions"] = []
    ret = got.get("retrieval")
    if not isinstance(ret, list) or len(ret) < 2:
        faults.append("write 3 to 5 retrieval cards")
    else:
        keep = []
        for r in ret:
            if not isinstance(r, dict) or not isinstance(r.get("prompt"), str) or not isinstance(r.get("answer"), str): continue
            keep.append({"objective": "b%d" % (line_of(r) or 1), "part": r.get("part") if r.get("part") in ids else ids[0],
                         "prompt": bm.normalize_spoken(r["prompt"]), "answer": bm.normalize_spoken(r["answer"])})
        if len(keep) < 2: faults.append("retrieval cards need prompt and answer")
        got["retrieval"] = keep[:6]
    return faults


# ---- one lesson: put together ----

NUMBER_WORDS = ("No", "One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine", "Ten", "Eleven", "Twelve")


def _count(n: int, noun: str) -> str:
    return "%s %s%s" % (NUMBER_WORDS[n] if n < len(NUMBER_WORDS) else str(n), noun, "" if n == 1 else "s")


def points_step(lines: "list[dict]", lead: str, ask: str = "") -> dict:
    """Bottom lines as one step of a lesson: shown as a list, each said as its own sentence. `say`: all of it, as
    the voice gets it (ASK, a recap's question, is said first and followed by two seconds of quiet)."""
    pts = [{"text": b["text"], "stance": b["stance"], "from": list(b["from"])} for b in lines]
    said = " ".join(([lead] if lead else []) + [b["text"] if b["text"][-1:] in ".!?" else b["text"] + "." for b in lines])
    st = {"points": pts, "lead": lead, "say": said}
    if ask: st["ask"] = ask
    return st


def cast_step(new: "list[dict]", back: "list[dict]", lead: str = "") -> "dict | None":
    if not new and not back: return None
    rows = [{"name": e["name"], "role": e["role"], "kind": e["kind"], "tag": "new"} for e in new] + \
           [{"name": e["name"], "role": e["role"], "kind": e["kind"], "tag": "back"} for e in back]
    said = []
    if new:
        said.append(lead or ("%s to hold on to." % _count(len(new), "name")))
        said += ["%s, %s." % (e["name"], e["role"]) for e in new]
    if back:
        said.append("And back from earlier." if new else "Back from earlier.")
        said += ["%s, %s." % (e["name"], e["role"]) for e in back]
    return {"cast": rows, "lead": said[0], "say": " ".join(said)}


def lesson_cast_split(brief: dict, cast: "list[dict]", introduced: "list[str]", prev_cast: "list[str]") -> "tuple[list[dict], list[dict]]":
    """(new to the listener, back after a lesson or more away) of the brief's picks, each in the book's order."""
    order = {e["name"]: k for k, e in enumerate(sorted(cast, key=lambda e: e.get("first") or "~"))}
    picks = sorted(_lesson_cast(cast, brief["cast"]), key=lambda e: order.get(e["name"], 0))
    new = [e for e in picks if e["name"] not in introduced]
    back = [e for e in picks if e["name"] in introduced and e["name"] not in prev_cast]
    return new, back


def start_quote(index: bm.BookIndex, cids: "list[str]") -> str:
    for c in cids:
        for p in index.chunk_map[c]["para_ids"]:
            t = " ".join(index.paras[p]["text"].split())
            if len(t) >= 60 and t[-1:] in ".!?\"”": return t[:160]
    return ""


def _wrap(book: bm.Book, plan: dict, index: bm.BookIndex, model: str, order: int, kind: str, slug_tail: str) -> dict:
    year = plan.get("year") or book["year"]
    out: "dict[str, Any]" = {
        "id": "%s-%s-%02d-%s" % (bm.series_id(book, plan), size_tag(plan["ratio"]), order, slug_tail),   # type: ignore[arg-type]
        "order": order, "kind": kind, "style": STYLE_LESSON, "ratio": plan["ratio"], "book_kind": plan["kind"], "book": "book",
    }
    if isinstance(year, int) and year > 0: out["pin"] = {"year": year, "threshold": 8, "label": plan["short"]}
    out["sources"] = {"book": {"title": "%s%s" % (book["title"], " (%d)" % year if year else ""), "by": book["by"],
                               "short": plan["short"], "where": "Your copy: %s" % book["file"]}}
    out["voice"] = bm.VOICE
    out["made"] = {"from": book["file"], "pipeline": PIPELINE, "style": STYLE_LESSON, "ratio": plan["ratio"], "model": model,
                   "paras": len(index.para_order)}
    return out


def assemble_lesson(book: bm.Book, plan: dict, k: int, index: bm.BookIndex, cast: "list[dict]", briefs: "list[dict]",
                    body: "list[dict]", pauses: dict, model: str = "") -> dict:
    """The finished lesson K as an Academy artifact. BRIEFS: lessons 0..K's; BODY: the narrated parts in order."""
    u, brief = plan["units"][k], briefs[k]
    introduced = [n for b in briefs[:k] for n in b["cast"]]
    new, back = lesson_cast_split(brief, cast, introduced, briefs[k - 1]["cast"] if k else [])
    parts: "list[dict]" = []
    if k:
        parts.append({"id": "last-time", "title": "Last time", "objectives": [], "role": "carry",
                      "flow": [points_step(briefs[k - 1]["bottom_lines"], "Last time, in short.")]})
    parts.append({"id": "bottom-line", "title": "The bottom line", "objectives": [], "role": "brief",
                  "flow": [points_step(brief["bottom_lines"], brief["opens"] + " Here is where it ends up.")]})
    cs = cast_step(new, back)
    if cs: parts.append({"id": "cast", "title": "Who and what", "objectives": [], "role": "cast", "flow": [cs]})
    by_after: "dict[str, dict]" = {p["after"]: p for p in pauses["pauses"]}
    for p in body:
        flow = [dict(s) for s in p["flow"]]
        ps = by_after.get(p["id"])
        if ps:
            st = {"kind": ps["kind"], "think": ps["think"], "answer": ps["answer"], "look_for": ps["look_for"],
                  "objective": "b%d" % ps["line"]}
            if ps.get("misconceptions"): st["misconceptions"] = ps["misconceptions"]
            if ps.get("hint"): st["hint"] = ps["hint"]
            flow.append(st)
        parts.append({"id": p["id"], "title": p["title"], "objectives": list(p.get("objectives") or []), "flow": flow})
    parts.append({"id": "recap", "title": "The bottom line, again", "objectives": [], "role": "recap",
                  "flow": [points_step(brief["bottom_lines"], "", ask="What were the bottom lines?")]})
    out = _wrap(book, plan, index, model, k + 1, "lesson", bm.slug(brief["title"], 28))
    out.update({
        "title": brief["title"], "question": brief["question"],
        "series": "%s, lesson %d" % (plan["series"], k + 1) if has_overview(plan) else plan["series"], "unit_id": u["id"],
        "reading_assignment": {
            "book_file": book["file"], "covers": u["covers"], "chapter": index.chunk_map[u["chunks"][0]]["chapter"],
            "chapter_title": index.chunk_map[u["chunks"][0]]["title"], "start_quote": start_quote(index, u["chunks"]),
            "words": sum(index.chunk_map[c]["words"] for c in u["chunks"]),
            "read_min": max(1, round(sum(index.chunk_map[c]["words"] for c in u["chunks"]) / 220)),
        },
        "why_it_matters": brief["question"], "enduring_understanding": brief["bottom_lines"][0]["text"],
        "bottom_lines": [dict(b) for b in brief["bottom_lines"]],
        "takeaways": [b["text"] for b in brief["bottom_lines"]],
        "cast": [{"name": e["name"], "role": e["role"], "kind": e["kind"]} for e in _lesson_cast(cast, brief["cast"])],
        "objectives": [{"id": "b%d" % n, "bloom": "understand", "statement": b["text"]} for n, b in enumerate(brief["bottom_lines"], 1)],
        "prerequisites": [], "misconceptions": [m for p in pauses["pauses"] for m in (p.get("misconceptions") or [])][:6],
        "parts": parts, "socrates": pauses["socrates"], "retrieval": pauses["retrieval"],
    })
    return out


# ---- the audit ----

AUDIT_SYS = (
    "You are a strict editor checking ONE finished spoken lesson against the source paragraphs it was condensed from. "
    "Flag only real defects, never taste: "
    "(1) a statement the source does not support, a wrong name, date or number, or something added from outside the book; "
    "(2) the author's argument stated as plain fact, or a plain fact dressed as the author's argument; "
    "(3) a `plain` that says more or other than its quotation; "
    "(4) a bottom line the body never lands, or lands differently from how it was stated; "
    "(5) a pause, answer, hint or look_for that needs something not said before it; "
    "(6) something hard to follow by ear: a pronoun with no owner, a name with no role, a double negative. "
    "If the lesson is sound, return no issues. Respond with JSON only, in one ```json block."
)


def audit_slices(plan: dict, k: int, index: bm.BookIndex) -> "list[list[int]]":
    """Lesson K's narration groups (their numbers) in the runs one audit reads: at most AUDIT_SRC_MAX words of source
    in full each. A lesson that fits is one run."""
    out: "list[list[int]]" = []
    cur: "list[int]" = []
    src = 0
    for j, cids in enumerate(plan["units"][k]["groups"]):
        w = sum(index.chunk_map[c]["words"] for c in cids if c not in plan["passed"])
        if cur and src + w > AUDIT_SRC_MAX:
            out.append(cur); cur, src = [], 0
        cur.append(j); src += w
    if cur: out.append(cur)
    return out


def audit_prompt(art: dict, index: bm.BookIndex, plan: dict, k: int, groups: "list[int] | None" = None,
                 of: "tuple[int, int]" = (1, 1)) -> str:
    """GROUPS: the narration groups this audit reads (audit_slices; None: the whole lesson), OF: (which run, of how
    many). A part's id says which group wrote it (check_narration's tag, "s3-…")."""
    u = plan["units"][k]
    js = list(range(len(u["groups"]))) if groups is None else groups
    tags = {"s%d" % (j + 1) for j in js}
    full = [c for j in js for c in u["groups"][j] if c not in plan["passed"]]
    body = [{"id": p["id"], "title": p["title"], "flow": p["flow"]} for p in art["parts"]
            if not p.get("role") and p["id"].split("-", 1)[0] in tags]
    one = ""
    if of[1] > 1:
        one = ("This is stretch %d of %d of the lesson. Its opening, its other stretches and their source are not shown: "
               "do not flag a bottom line because it is not landed here, a name whose role may have been given earlier, "
               "or a question that may rest on an earlier stretch.\n\n" % of)
    return (
        "%s"
        "Source paragraphs:\n<source>\n%s\n</source>\n\n"
        "The lesson's bottom lines:\n%s\n\n"
        "The lesson's body:\n```json\n%s\n```\n\n"
        'Return JSON only: {"issues": [{"where": "the part\'s id, exactly as given and nothing more", "what": "say|plain|pause", '
        '"problem": "the defect", "fix": "the smallest fix"}]}\n'
        "`what`: say (the narration), plain (a quotation's restatement), or pause (a question, its answer, hint or "
        "look_for). At most 6, the ones that matter; [] if it is sound."
        % (one, index.render_chunks(full),
           "\n".join("%d. %s [%s]" % (n, b["text"], b["stance"]) for n, b in enumerate(art["bottom_lines"], 1)),
           json.dumps(body, ensure_ascii=False, indent=0))
    )


def patch_prompt(part: dict, issues: "list[dict]") -> str:
    steps = []
    for s in part["flow"]:
        if s.get("quote"): steps.append({"para_id": s["para_id"], "quote": s["quote"], "plain": s["plain"], "why": s.get("why", "better")})
        elif s.get("say") and s.get("over"): steps.append({"say": s["say"], "over": "(keep)", "from": s.get("from", [])})
        elif s.get("say"): steps.append({"say": s["say"], "from": s.get("from", [])})
    return (
        "Apply only these fixes to this part of the lesson, and change nothing else. Keep every quotation and "
        "`para_id` exactly. Keep each `say` step's `from` true to what it now says.\n\n"
        "Fixes:\n- %s\n\n"
        "The part:\n```json\n%s\n```\n\n"
        'Return JSON only: {"steps": [...]} with the same kinds of step, in the same order.'
        % ("\n- ".join("%s Fix: %s" % (x.get("problem", ""), x.get("fix", "")) for x in issues),
           json.dumps({"id": part["id"], "title": part["title"], "steps": steps}, ensure_ascii=False, indent=0))
    )


def apply_patch(part: dict, got: Any, ctx_scope: "list[str]", index: bm.BookIndex, cast: "list[dict]", words: Words,
                known: "set[str]") -> "tuple[dict | None, list[str]]":
    """PART with the editor's patched say and plain texts: its quotations, pauses and passed-over notes are the
    part's own, kept as they were. (None, faults) when the patch does not fit."""
    steps = got.get("steps") if isinstance(got, dict) else None
    old = [s for s in part["flow"] if s.get("say") or s.get("quote")]
    if not isinstance(steps, list) or len(steps) != len(old):
        return None, ["return the same %d steps, in order" % len(old)]
    faults: "list[str]" = []
    new_flow: "list[dict]" = []
    valid = set(ctx_scope)
    k = 0
    for s in part["flow"]:
        if not (s.get("say") or s.get("quote")):
            new_flow.append(s); continue
        n = steps[k]; k += 1
        if not isinstance(n, dict): faults.append("a step is not an object"); continue
        if s.get("quote"):
            pl = bm.normalize_spoken(str(n.get("plain") or s["plain"]))
            if not pl.startswith("Said another way: "): pl = "Said another way: " + re.sub(r"^said another way[:,\s-]+", "", pl, flags=re.I)
            faults.extend(spoken_faults(pl, "plain"))
            new_flow.append(dict(s, plain=respell(pl, cast)))
            continue
        txt = respell(bm.normalize_spoken(str(n.get("say") or "")), cast)
        if not txt: faults.append("a say step came back empty"); continue
        if _wc(txt) > bm.SAY_MAX: faults.append("a say step is %d words (at most %d)" % (_wc(txt), bm.SAY_MAX))
        faults.extend(spoken_faults(txt, "part %r" % part["title"]))
        st = dict(s, say=txt)
        if not s.get("over"):
            good, _ = _ids(n.get("from"), valid)
            good = good or list(s.get("from") or [])
            faults.extend(ground(txt, good, ctx_scope, words, known, "part %r" % part["title"]))
            st["from"] = good
        new_flow.append(st)
    return (None, faults) if faults else (dict(part, flow=new_flow), [])


# ---- unit 00 and the last unit ----

OVERVIEW_SYS = (
    "You write the spoken opening of a short course on a book, for one adult listening. Plain, warm, direct: who "
    "wrote it and when, what kind of book it is, and how this course runs through it. The listener hears it and "
    "holds nothing in their hands. The book's bottom lines are "
    "read out right after you, so do not list them. Spoken English only: no lists, no markdown, no em dashes, no "
    "\"in this course we will\". Use only what you are given. Respond with JSON only, inside one ```json block."
)


def overview_prompt(book: bm.Book, plan: dict) -> str:
    rows = [{"lesson": k + 1, "covers": u["covers"], "minutes": max(1, round((u["words"] + OPENING_WORDS) / WPM))}
            for k, u in enumerate(plan["units"])]
    chs = [{"chapter": c["title"], "share_of_the_course": "%d%%" % round(100.0 * c["words"] / max(1, plan["words"])),
            "why": c["why"], "passed_over": c["skip"]} for c in plan["chapters"]]
    return (
        "Book: \"%s\" by %s (%s). Kind: %s.\n"
        "The book in short: %s\n"
        "The course: the whole book from first chapter to last, condensed to one %s of its length, in %d lessons, "
        "about %s in all.\n"
        "Lessons:\n```json\n%s\n```\n"
        "Where the time goes, chapter by chapter:\n```json\n%s\n```\n\n"
        "Return JSON:\n"
        "{\n"
        '  "question": "One sentence: the question the whole book answers",\n'
        '  "about": "90 to 170 spoken words: the book, its author and year, what kind of book it is, and what it sets out to do",\n'
        '  "roadmap": "80 to 160 spoken words: how the course runs through the book, where most of the time goes and '
        'why, and what is passed over quickly"\n'
        "}"
        % (book["title"], book["by"] or "an unknown author", book["year"] or "year unknown", plan["kind"],
           plan["abstract"], {4: "quarter", 8: "eighth"}.get(plan["ratio"], "1/%d" % plan["ratio"]), len(plan["units"]),
           minutes_label(plan["minutes"]),
           json.dumps(rows, ensure_ascii=False, indent=0), json.dumps(chs, ensure_ascii=False, indent=0))
    )


def check_overview(got: Any) -> "list[str]":
    if not isinstance(got, dict): return ["return a JSON object"]
    faults: "list[str]" = []
    for key, lo, hi in (("question", 5, 40), ("about", 60, 230), ("roadmap", 50, 220)):
        if not isinstance(got.get(key), str) or not got[key].strip(): faults.append("the overview lacks %s" % key); continue
        got[key] = bm.normalize_spoken(got[key])
        if not lo <= _wc(got[key]) <= hi: faults.append("%s is %d words (%d to %d)" % (key, _wc(got[key]), lo, hi))
        faults.extend(spoken_faults(got[key], key))
    return faults


def finish_overview(book: bm.Book, plan: dict, index: bm.BookIndex, cast: "list[dict]", ov: dict, model: str = "") -> dict:
    top = [e for e in cast if e["kind"] != "term" or plan["kind"] == "argument"][:8]
    parts = [
        {"id": "about-this-book", "title": "About this book", "objectives": [], "flow": [{"say": ov["about"]}]},
        {"id": "bottom-line", "title": "The bottom line", "objectives": [], "role": "brief",
         "flow": [points_step(plan["bottom_lines"], "Here is where the whole book ends up.")]},
    ]
    cs = cast_step(top, [], "The names you will hear most.")
    if cs: parts.append({"id": "cast", "title": "Who and what", "objectives": [], "role": "cast", "flow": [cs]})
    parts.append({"id": "roadmap", "title": "How this course runs", "objectives": [], "flow": [{"say": ov["roadmap"]}]})
    out = _wrap(book, plan, index, model, 0, "overview", "overview")
    out.update({
        "title": "Book Overview", "question": ov["question"], "series": "%s, overview" % plan["series"],
        "unit_id": "lesson-overview", "why_it_matters": plan["abstract"], "enduring_understanding": plan["abstract"],
        "bottom_lines": [dict(b) for b in plan["bottom_lines"]], "takeaways": [b["text"] for b in plan["bottom_lines"]],
        "cast": [{"name": e["name"], "role": e["role"], "kind": e["kind"]} for e in cast],
        "plan": {"ratio": plan["ratio"], "words": plan["words"], "minutes": plan["minutes"],
                 "chapters": [dict(c) for c in plan["chapters"]],
                 "lessons": [{"covers": u["covers"], "minutes": max(1, round((u["words"] + OPENING_WORDS) / WPM))} for u in plan["units"]]},
        "timeline": plan.get("timeline") or [],
        "objectives": [], "prerequisites": [], "misconceptions": [], "parts": parts, "socrates": [],
    })
    return out


def finish_review(book: bm.Book, plan: dict, index: bm.BookIndex, briefs: "list[dict]", model: str = "") -> dict:
    parts = [{"id": "lesson-%02d" % (k + 1), "title": b["title"], "objectives": [], "role": "recap",
              "flow": [points_step(b["bottom_lines"], "Lesson %d. %s." % (k + 1, b["title"].rstrip(".")))]}
             for k, b in enumerate(briefs)]
    out = _wrap(book, plan, index, model, len(plan["units"]) + 1, "review", "review")
    out.update({
        "title": "The whole book, in its bottom lines", "question": "Every lesson's bottom lines, to hear again a week on.",
        "series": "%s, review" % plan["series"], "unit_id": "lesson-review", "why_it_matters": plan["abstract"],
        "enduring_understanding": plan["abstract"], "takeaways": [b["text"] for b in plan["bottom_lines"]],
        "objectives": [], "prerequisites": [], "misconceptions": [], "parts": parts, "socrates": [],
    })
    return out


# ---- the job ----

class LessonJob(bm.CompilerJob):
    """bookmaker's CompilerJob for `style="lesson"`. RATIO: one of SIZES (8, 4, or QUICK: the whole book in thirty
    minutes). PINS: {chapter number as text: 1 | -1}, the reader's own weighting, applied by code. SHORT: the
    shelf's title for the book."""

    def __init__(self, book: bm.Book, index: bm.BookIndex, ratio: int = 8, pins: "dict[str, int] | None" = None,
                 short: str = "", **kw: Any) -> None:
        super().__init__(book, index, **kw)
        self.ratio = size_of(ratio)
        self.pins = {str(k): int(v) for k, v in (pins or {}).items() if v}
        self.short = short
        self.mat = matter(index)
        self.chunks = body_chunks(index, self.mat)
        self._words: "Words | None" = None

    @property
    def words(self) -> Words:
        if self._words is None: self._words = Words(self.index)
        return self._words

    def known(self, cast: "list[dict]") -> "set[str]":
        out = cast_stems(cast)
        for m in TOKEN_RE.finditer("%s %s" % (self.book["by"], self.book["title"])): out.add(_stem(m.group(0)))
        return out

    def effort_of(self, label: str) -> str:
        """Writing to a plan that is already made, and checking what was written against its source, want little
        thought (at more, the Studio's model spends a whole pass's tokens deliberating and never answers); reading,
        casting and weighing keep the driver's."""
        return "low" if any(w in label for w in ("brief", "narration", "pauses", "overview", "audit", "patch")) else ""

    def card_chunks(self) -> "list[str]":
        """The chunks that get a Reading Card: the body's."""
        return [c["id"] for c in self.chunks]

    def _ask_soft(self, label: str, system_text: str, prompt: str, max_tokens: int, check):
        """_ask_checked for a CHECK that returns (faults, faults of length alone): when the rounds run out on length
        alone, the last answer is kept (a lesson a little long or short beats no lesson)."""
        last: "dict[str, Any]" = {}

        def chk(x: Any) -> "list[str]":
            hard, soft = check(x)
            last.update(x=x, hard=hard, soft=soft)
            return hard + soft

        got = yield from self._ask_checked(label, system_text, prompt, max_tokens, chk)
        if got is None and last.get("x") is not None and not last["hard"] and last["soft"]:
            self.note("%s: kept (%s)" % (label, last["soft"][0][:120]))
            return last["x"]
        return got

    def cast(self, cards: "list[dict]"):
        cached = self.load("lesson/cast")
        if isinstance(cached, list):
            self.note("cast: cached (%d)" % len(cached))
            return cached
        cands = cast_candidates(self.index, cards, self.chunks)
        if not cands:
            self.save("lesson/cast", [])
            return []
        keep = 20 if len(self.chunks) < 8 else 40 if len(self.chunks) < 40 else 60
        got = yield from self._ask_checked(
            "cast", CAST_SYS, cast_prompt(self.book, cands, keep), CAST_TOKENS,
            lambda x: check_cast(x, self.index, self.chunks),
        )
        if got is None: return None
        self.save("lesson/cast", got["cast"])
        return got["cast"]

    def plan(self, cards: "list[dict]", cast: "list[dict]"):
        """The plan (build_plan's), saved as the build's `blueprint`. The model's weights are asked once and kept:
        a change of size or pins is code's work alone."""
        weights = self.load("lesson/weights")
        if weights is None:
            weights = yield from self._ask_checked(
                "plan", PLAN_SYS, plan_prompt(self.book, self.index, self.chunks, cards, self.ratio), PLAN_TOKENS,
                lambda x: check_plan(x, self.index, self.chunks, self.words, self.known(cast), self.book["by"]),
            )
            if weights is None: return None
            self.save("lesson/weights", weights)
        else:
            self.note("plan: weights cached")
        plan = build_plan(self.book, self.index, weights, self.ratio, self.pins, self.short)
        self.save("blueprint", plan)
        self.note("plan: %s, %s, %d words in %d lesson%s (about %s)"
                  % (plan["kind"], size_label(self.ratio), plan["words"], len(plan["units"]),
                     "" if len(plan["units"]) == 1 else "s", minutes_label(plan["minutes"])))
        return plan

    def _key(self, plan: dict, k: int, what: str) -> str:
        return "lesson/%02d-%s/%s" % (k + 1, plan["units"][k]["sig"], what)

    def brief(self, plan: dict, k: int, cards: "list[dict]", cast: "list[dict]"):
        """Lessons 0..K's briefs, in order (a lesson's cast and what it carries over depend on the ones before)."""
        briefs: "list[dict]" = []
        for i in range(k + 1):
            b = self.load(self._key(plan, i, "brief"))
            if b is None:
                introduced = [n for x in briefs for n in x["cast"]]
                b = yield from self._ask_checked(
                    "lesson %02d brief" % (i + 1), BRIEF_SYS,
                    brief_prompt(self.book, plan, i, self.index, cards, cast, introduced), BRIEF_TOKENS,
                    lambda x, i=i, introduced=introduced: check_brief(
                        x, plan, i, self.index, cast, introduced, self.words, self.known(cast), self.book["by"]),
                )
                if b is None: return None
                self.save(self._key(plan, i, "brief"), b)
            briefs.append(b)
        return briefs

    def compile_overview(self, plan: dict, cast: "list[dict]"):   # type: ignore[override]
        key = "lesson/00-%s/overview" % _sig(plan["ratio"], plan["pins"])
        ov = self.load(key)
        if ov is None or check_overview(ov):
            ov = yield from self._ask_checked("book overview", OVERVIEW_SYS, overview_prompt(self.book, plan),
                                              bm.OVERVIEW_TOKENS, check_overview)
            if ov is None: return None
            self.save(key, ov)
        return finish_overview(self.book, plan, self.index, cast, ov, model=self.model)

    def compile_lesson(self, plan: dict, k: int, cards: "list[dict]", cast: "list[dict]"):
        u = plan["units"][k]
        tag = "lesson %02d" % (k + 1)
        briefs = yield from self.brief(plan, k, cards, cast)
        if briefs is None: return None
        brief = briefs[k]
        known = self.known(cast)
        allowed = list(dict.fromkeys(brief["cast"]))
        body: "list[dict]" = []
        before = "the lesson's opening: its bottom lines and its cast"
        for j in range(len(u["groups"])):
            ctx = group_ctx(plan, k, j, self.index, brief, allowed)
            key = self._key(plan, k, "g%d" % (j + 1))
            nar = self.load(key)
            if nar is None or check_narration(nar, ctx, self.index, cast, self.words, known, "s%d" % (j + 1))[0]:
                nar = yield from self._ask_soft(
                    "%s narration %d of %d" % (tag, j + 1, len(u["groups"])), narration_system(),
                    narration_prompt(self.book, plan, k, j, self.index, cards, cast, brief, ctx, before),
                    NARRATION_TOKENS,
                    lambda x, ctx=ctx, j=j: check_narration(x, ctx, self.index, cast, self.words, known, "s%d" % (j + 1)),
                )
                if nar is None: return None
                check_narration(nar, ctx, self.index, cast, self.words, known, "s%d" % (j + 1))
                self.save(key, {"parts": nar["parts"]})
            else:
                self.note("%s narration %d: cached" % (tag, j + 1))
            body.extend(nar["_parts"])
            last = body[-1]
            tail = next((s["say"] for s in reversed(last["flow"]) if s.get("say")), "")
            before = "the part \"%s\", which ended: \"%s\"" % (last["title"], " ".join(tail.split()[-45:]))
        quiet = not has_overview(plan)        # (the quick size is heard straight through: questions for after it only)
        key = self._key(plan, k, "pauses")
        pauses = self.load(key)
        if pauses is None or check_pauses(pauses, brief, body, quiet):
            pauses = yield from self._ask_checked("%s pauses" % tag, PAUSE_SYS, pause_prompt(brief, body, quiet=quiet), PAUSE_TOKENS,
                                                  lambda x: check_pauses(x, brief, body, quiet))
            if pauses is None: return None
            self.save(key, pauses)
        else:
            self.note("%s pauses: cached" % tag)
        art = assemble_lesson(self.book, plan, k, self.index, cast, briefs, body, pauses, model=self.model)
        scope = [p for c in u["chunks"] for p in self.index.chunk_map[c]["para_ids"]]
        for rv in range(1, self.reviews + 1):
            done = self.load(self._key(plan, k, "patched-%d" % rv))
            if done is not None:
                body = done; art = assemble_lesson(self.book, plan, k, self.index, cast, briefs, body, pauses, model=self.model)
                continue
            slices = audit_slices(plan, k, self.index)
            issues: "list[dict]" = []
            read = 0
            for n, js in enumerate(slices, 1):   # (a lesson with more source than one audit can hold: a stretch at a time)
                label = "%s audit %d" % (tag, rv) if len(slices) == 1 else "%s audit %d, stretch %d of %d" % (tag, rv, n, len(slices))
                aud = yield from self._ask_checked(
                    label, AUDIT_SYS,
                    audit_prompt(art, self.index, plan, k, None if len(slices) == 1 else js, (n, len(slices))),
                    AUDIT_TOKENS, bm.check_audit)
                if not aud: continue
                read += 1
                issues += [x for x in aud["issues"] if isinstance(x, dict) and isinstance(x.get("problem"), str)][:6]
            if not read: break
            ids = sorted((p["id"] for p in body), key=len, reverse=True)
            self.save(self._key(plan, k, "audit-%d" % rv), {"issues": issues})
            self.note("%s audit %d: %d issues" % (tag, rv, len(issues)))
            for iss in issues:
                self.note("    (%s) %s" % (iss.get("where", "?"), iss.get("problem", "")[:180]))
                w = str(iss.get("where", "")).strip()   # (an editor adds to the id it was given: "s2-the-move, flow 4")
                iss["where"] = next((pid for pid in ids if w == pid or w.startswith(pid)), w)
                if iss.get("what") not in ("say", "plain", "pause"):
                    iss["what"] = "pause" if re.search(r"\b(?:pause|check|apply|hint|think|answer|look_for|question)\b", w[len(iss["where"]):], re.I) else "say"
            asked = [] if quiet else [x for x in issues if x["what"] == "pause" and x["where"] in ids]
            todo = [pid for pid in dict.fromkeys(x["where"] for x in issues if x["what"] != "pause") if pid in ids]
            if not todo and not asked: break
            if asked:   # (a pause is not patched: the pauses are written again, told what was wrong)
                again = yield from self._ask_checked("%s pauses again" % tag, PAUSE_SYS, pause_prompt(brief, body, asked), PAUSE_TOKENS,
                                                     lambda x: check_pauses(x, brief, body, quiet))
                if again is not None:
                    pauses = again
                    self.save(self._key(plan, k, "pauses"), pauses)
            for pid in todo:
                at = next(i for i, p in enumerate(body) if p["id"] == pid)
                mine = [x for x in issues if x.get("where") == pid and x["what"] != "pause"]
                got = yield from self._ask_checked(
                    "%s patch %s" % (tag, pid), AUDIT_SYS, patch_prompt(body[at], mine), bm.PATCH_TOKENS,
                    lambda x, at=at: apply_patch(body[at], x, scope, self.index, cast, self.words, known)[1],
                )
                if got is not None:
                    fixed, pf = apply_patch(body[at], got, scope, self.index, cast, self.words, known)
                    if fixed is not None and not pf: body[at] = fixed
            self.save(self._key(plan, k, "patched-%d" % rv), body)
            art = assemble_lesson(self.book, plan, k, self.index, cast, briefs, body, pauses, model=self.model)
        return art

    def compile_review(self, plan: dict, cards: "list[dict]", cast: "list[dict]"):
        briefs = yield from self.brief(plan, len(plan["units"]) - 1, cards, cast)
        if briefs is None: return None
        return finish_review(self.book, plan, self.index, briefs, model=self.model)
