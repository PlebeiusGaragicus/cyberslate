"""
booklook.py — the book a lesson was made from, for the teacher (talk.py) and the player: its paragraphs under the
compiler's own ids (bookmaker.BookIndex's "c9.p011": what a lesson's `from` and `para_id` hold), kept per book, and
three tools over them with the names and the output shape of the Agent's book chat (src/apps/books/booktools.c): ls,
read, grep, search. A chapter is `ch/09-no-small-amazement.md`, a paragraph is a line of it: `ch/09-….md:11` is
c9.p011.

The book is the file the lesson was compiled from, in the app's own imports/ (builder.py copies it there). It is
read once, off the loop (BookText.open), and kept as JSON in app.data/index/; an artifact made from another text
(`made.paras` differs) keeps the tools and loses the paragraph ids.
"""
import json
import math
import os
import re
import threading
from typing import Any, Callable

READ_LINES, READ_BYTES = 60, 16000     # a `read`'s most, for a spoken answer's context
GREP_LIMIT, LINE_CUT = 20, 500
SOURCE_WORDS = 900                    # the most of a step's own paragraphs put in the teacher's prompt
PID_RE = re.compile(r"^c(\d+)\.p(\d+)$")
WORD_RE = re.compile(r"[a-z0-9]+(?:['’][a-z]+)?")
STOP = frozenset("a an and are as at be but by for from had has have he her his in is it its not of on or she that the their they this to was were which who with".split())


def _slug(s: str, n: int = 40) -> str:
    t = re.sub(r"[^a-z0-9]+", "-", (s or "").lower()).strip("-")
    return t[:n].rstrip("-") or "book"


def source_file(app: Any, art: dict) -> str:
    """The path of the file ART was compiled from, in the app's imports/ ("" if it isn't on the slate). A book in
    the Kindle's library under the same file name is copied in (app.import_book: the one way to it)."""
    name = os.path.basename(str((art.get("made") or {}).get("from") or ""))
    if not name: return ""
    p = os.path.join(app.data, "imports", name)
    if os.path.isfile(p): return p
    try:
        for rel, _ in app.device_books():
            if os.path.basename(rel).lower() == name.lower():
                got = app.import_book(rel)
                return os.path.join(app.data, got) if got else ""
    except Exception:
        pass
    return ""


class BookText:
    """One book's paragraphs. .ready once read (.err says why not); .trusted when the lesson's paragraph ids are
    this text's."""

    def __init__(self, path: str, want_paras: int = 0) -> None:
        self.path = path
        self.want_paras = int(want_paras or 0)
        self.ready = False
        self.err = ""
        self.trusted = False
        self.title = ""
        self.chapters: "list[dict]" = []          # {"n", "title", "path", "lines": [text], "words"}
        self.by_n: "dict[int, dict]" = {}
        self._bm25: "tuple[dict, list, float] | None" = None

    # ---- reading it ----

    def open(self, cache_dir: str, done: "Callable[[], None] | None" = None) -> None:
        """Read the book on a thread of its own (the cache in CACHE_DIR when it is the file's; else the file,
        parsed as the compiler parses it), then call DONE."""
        def work() -> None:
            try: self._read(cache_dir)
            except Exception as e:   # (a book that can't be read: the teacher goes on without it)
                self.err = "%s: %s" % (type(e).__name__, e)
            self.ready = True
            if done: done()
        threading.Thread(target=work, daemon=True).start()

    def _read(self, cache_dir: str) -> None:
        st = os.stat(self.path)
        cp = os.path.join(cache_dir, _slug(os.path.basename(self.path), 60) + ".json")
        raw = None
        try:
            with open(cp, encoding="utf-8") as f: raw = json.load(f)
            if raw.get("size") != st.st_size or raw.get("mtime") != int(st.st_mtime): raw = None
        except (OSError, ValueError, AttributeError):
            raw = None
        if raw is None:
            import bookmaker
            book = bookmaker.read_source(self.path)
            ix = bookmaker.BookIndex(book)
            chs: "list[dict]" = []
            for n, ch in enumerate(book["chapters"], 1):
                chs.append({"n": n, "title": " ".join(ch["title"].split()), "lines": []})
            for pid in ix.para_order:
                p = ix.paras[pid]
                chs[p["chapter"] - 1]["lines"].append(p["text"])
            raw = {"size": st.st_size, "mtime": int(st.st_mtime), "title": book["title"], "chapters": chs}
            try:
                os.makedirs(cache_dir, exist_ok=True)
                with open(cp + ".tmp", "w", encoding="utf-8") as f: json.dump(raw, f, ensure_ascii=False)
                os.replace(cp + ".tmp", cp)
            except OSError:
                pass
        self.title = str(raw.get("title") or "")
        self.chapters = []
        for ch in raw["chapters"]:
            lines = [str(x) for x in ch["lines"]]
            c = {"n": int(ch["n"]), "title": str(ch["title"]), "lines": lines, "words": sum(len(x.split()) for x in lines),
                 "path": "ch/%02d-%s.md" % (int(ch["n"]), _slug(str(ch["title"]), 40))}
            self.chapters.append(c)
            self.by_n[c["n"]] = c
        total = sum(len(c["lines"]) for c in self.chapters)
        self.trusted = (not self.want_paras) or self.want_paras == total

    # ---- a lesson's paragraphs ----

    def text(self, pid: str) -> str:
        m = PID_RE.match(pid or "")
        if not m: return ""
        c = self.by_n.get(int(m.group(1)))
        k = int(m.group(2))
        return c["lines"][k - 1] if c and 1 <= k <= len(c["lines"]) else ""

    def where(self, pid: str) -> str:
        """A paragraph id as the tools show it ("ch/09-….md:11"), "" if there is none."""
        m = PID_RE.match(pid or "")
        c = self.by_n.get(int(m.group(1))) if m else None
        return "%s:%d" % (c["path"], int(m.group(2))) if c and m else ""

    def pid_of(self, ref: str) -> str:
        """"ch/09-….md:11", "09:11" or "c9.p011" → "c9.p011" ("" if it isn't a paragraph of the book)."""
        ref = (ref or "").strip().strip("[]().,;")
        m = PID_RE.match(ref)
        if not m:
            m = re.match(r"^(?:ch/)?0*(\d+)(?:-[^:]*)?(?:\.md)?:(\d+)", ref)
        if not m: return ""
        pid = "c%d.p%03d" % (int(m.group(1)), int(m.group(2)))
        return pid if self.text(pid) else ""

    def chapter_title(self, pid: str) -> str:
        m = PID_RE.match(pid or "")
        c = self.by_n.get(int(m.group(1))) if m else None
        return c["title"] if c else ""

    def span(self, first: str, last: str) -> "list[str]":
        """The paragraph ids from FIRST to LAST (one chapter's)."""
        a, b = PID_RE.match(first or ""), PID_RE.match(last or "")
        if not a or not b or a.group(1) != b.group(1): return [first] if a else []
        return ["c%s.p%03d" % (a.group(1), k) for k in range(int(a.group(2)), int(b.group(2)) + 1)]

    def step_pids(self, step: dict) -> "list[str]":
        """The paragraphs a lesson's step stands on: what it condenses (`from`), quotes (`para_id`), passes over
        (`over`), or, for bottom lines, what they rest on."""
        if not self.trusted: return []
        out: "list[str]" = []
        if isinstance(step.get("over"), dict): out += self.span(str(step["over"].get("from") or ""), str(step["over"].get("to") or ""))
        out += [str(p) for p in (step.get("from") or [])]
        if step.get("para_id"): out.append(str(step["para_id"]))
        for pt in step.get("points") or []: out += [str(p) for p in (pt.get("from") or [])]
        return [p for p in dict.fromkeys(out) if self.text(p)]

    def render(self, pids: "list[str]", max_words: int = SOURCE_WORDS) -> str:
        """Paragraphs as the tools show them, one a line, up to MAX_WORDS (then how many more there are)."""
        out, used = [], 0
        for k, pid in enumerate(pids):
            t = self.text(pid)
            w = len(t.split())
            if out and used + w > max_words:
                out.append("[%d more paragraphs: %s to %s. Use read to see them.]" % (len(pids) - k, self.where(pid), self.where(pids[-1])))
                break
            out.append("%s: %s" % (self.where(pid), t))
            used += w
        return "\n".join(out)

    # ---- the tools ----

    def _chapter(self, path: str) -> "dict | None":
        p = (path or "").strip().lstrip("./")
        for c in self.chapters:
            if c["path"] == p: return c
        m = re.match(r"^(?:ch/)?0*(\d+)", p)
        return self.by_n.get(int(m.group(1))) if m else None

    def _not_found(self, path: str) -> str:
        return "File not found: %s. Run ls to see the book's chapters." % path

    def ls(self, inp: dict) -> str:
        return "toc.md\n" + "".join("%s  %s  (%d words)\n" % (c["path"], c["title"], c["words"]) for c in self.chapters)

    def read(self, inp: dict) -> str:
        path = str(inp.get("path") or "")
        if path.strip().lstrip("./") in ("", "toc.md"):
            return "# %s\n\n%s" % (self.title, self.ls({}))
        c = self._chapter(path)
        if not c: return self._not_found(path)
        n = len(c["lines"])
        off = max(1, int(inp.get("offset") or 1))
        lim = int(inp.get("limit") or READ_LINES)
        lim = READ_LINES if lim < 1 or lim > READ_LINES else lim
        if off > n: return "Offset %d is beyond end of file (%d lines total)" % (off, n)
        out, size, last = [], 0, off - 1
        for i in range(off - 1, min(n, off - 1 + lim)):
            line = "%s:%d: %s\n" % (c["path"], i + 1, c["lines"][i])
            if size + len(line) > READ_BYTES and i > off - 1: break
            out.append(line); size += len(line); last = i + 1
        if last < n: out.append("\n[Showing lines %d-%d of %d. Use offset=%d to continue.]" % (off, last, n, last + 1))
        return "".join(out)

    def grep(self, inp: dict) -> str:
        pat = str(inp.get("pattern") or "")
        path = str(inp.get("path") or "")
        if not pat: return "Give a pattern to search for."
        icase, lit = bool(inp.get("ignoreCase")), bool(inp.get("literal"))
        ctx = max(0, min(3, int(inp.get("context") or 0)))
        lim = int(inp.get("limit") or GREP_LIMIT)
        lim = GREP_LIMIT if lim < 1 else min(100, lim)
        try:
            rx = re.compile(re.escape(pat) if lit else pat, re.I if icase else 0)
        except re.error as e:
            return "Invalid regex pattern: %s. Pass literal=true to search for the exact string." % e
        only = self._chapter(path) if path.strip() else None
        if path.strip() and not only: return self._not_found(path)
        out, found = [], 0
        for c in ([only] if only else self.chapters):
            for k, line in enumerate(c["lines"]):
                if found >= lim: break
                if not rx.search(line): continue
                for j in range(max(0, k - ctx), k): out.append("%s-%d- %s\n" % (c["path"], j + 1, c["lines"][j][:LINE_CUT]))
                out.append("%s:%d: %s\n" % (c["path"], k + 1, line[:LINE_CUT]))
                for j in range(k + 1, min(len(c["lines"]), k + ctx + 1)): out.append("%s-%d- %s\n" % (c["path"], j + 1, c["lines"][j][:LINE_CUT]))
                found += 1
        if not found: return "No matches found"
        if found >= lim: out.append("\n[Truncated: %d matches limit reached. Use limit=%d for more.]" % (lim, lim * 2))
        return "".join(out)

    def _index(self) -> "tuple[dict, list, float]":
        """BM25's counts: ({word: {paragraph number: times}}, [(chapter, line, length)], the mean length)."""
        if self._bm25 is None:
            post: "dict[str, dict[int, int]]" = {}
            docs: "list[tuple[dict, int, int]]" = []
            for c in self.chapters:
                for k, line in enumerate(c["lines"]):
                    ws = [w for w in WORD_RE.findall(line.lower()) if w not in STOP]
                    d = len(docs)
                    docs.append((c, k, len(ws)))
                    for w in ws:
                        e = post.setdefault(w, {})
                        e[d] = e.get(d, 0) + 1
            mean = sum(x[2] for x in docs) / float(max(1, len(docs)))
            self._bm25 = (post, docs, mean)
        return self._bm25

    def search(self, inp: dict) -> str:
        q = str(inp.get("query") or "")
        path = str(inp.get("path") or "")
        lim = max(1, min(15, int(inp.get("limit") or 8)))
        only = self._chapter(path) if path.strip() else None
        if path.strip() and not only: return self._not_found(path)
        terms = [w for w in dict.fromkeys(WORD_RE.findall(q.lower())) if w not in STOP]
        post, docs, mean = self._index()
        none = "No matches found. Try grep for a name or an exact quote, or a shorter query."
        if not terms: return none
        score: "dict[int, float]" = {}
        n = len(docs)
        for t in terms:
            hits = post.get(t)
            if not hits: continue
            idf = math.log(1.0 + (n - len(hits) + 0.5) / (len(hits) + 0.5))
            for d, tf in hits.items():
                if only and docs[d][0] is not only: continue
                ln = docs[d][2] or 1
                score[d] = score.get(d, 0.0) + idf * (tf * 2.2 / (tf + 1.2 * (0.3 + 0.7 * ln / mean)) + 0.5)
        best = sorted(score, key=lambda d: -score[d])[:lim]
        if not best: return none
        out = ["%d results for \"%s\"\n\n" % (len(best), q)]
        for d in best:
            c, k, _ = docs[d]
            out.append("%s:%d: %s\n" % (c["path"], k + 1, c["lines"][k][:LINE_CUT]))
        return "".join(out)

    def tools(self) -> "dict[str, tuple[dict, Callable[[dict], Any]]]":
        """The book as agentkit.run_turn's TOOLS: read-only, pi's names."""
        return {
            "ls": ({"description": "List the book's chapters. Returns paths, titles, and word counts.",
                    "input_schema": {"type": "object", "properties": {}}}, self.ls),
            "read": ({"description": "Read a chapter. Each line is one paragraph, prefixed path:N: so you can refer to it. "
                                     "Output is truncated to %d lines. Use offset/limit for more." % READ_LINES,
                      "input_schema": {"type": "object", "properties": {
                          "path": {"type": "string", "description": "Path of the chapter to read, e.g. ch/09-no-small-amazement.md, or toc.md"},
                          "offset": {"type": "number", "description": "Line number to start reading from (1-indexed)"},
                          "limit": {"type": "number", "description": "Maximum number of lines to read"}}, "required": ["path"]}}, self.read),
            "grep": ({"description": "Search chapter text for a pattern. Returns matching lines with paths and line numbers. "
                                     "Output is truncated to 20 matches. Use it for a name or an exact phrase.",
                      "input_schema": {"type": "object", "properties": {
                          "pattern": {"type": "string", "description": "Search pattern (regex or literal string)"},
                          "path": {"type": "string", "description": "Restrict to a chapter path"},
                          "ignoreCase": {"type": "boolean", "description": "Case-insensitive search (default: false)"},
                          "literal": {"type": "boolean", "description": "Treat pattern as literal string instead of regex (default: false)"},
                          "context": {"type": "number", "description": "Number of lines to show before and after each match (default: 0)"},
                          "limit": {"type": "number", "description": "Maximum number of matches to return (default: 20)"}}, "required": ["pattern"]}}, self.grep),
            "search": ({"description": "Ranked paragraph search across the book (BM25). Use for themes and paraphrase. "
                                       "Use grep for a name or an exact quote.",
                        "input_schema": {"type": "object", "properties": {
                            "query": {"type": "string", "description": "Natural-language or keyword query"},
                            "path": {"type": "string", "description": "Restrict to a chapter path"},
                            "limit": {"type": "number", "description": "Max results, 1-15 (default 8)"}}, "required": ["query"]}}, self.search),
        }


_open: "dict[str, BookText]" = {}


def book_of(app: Any, art: dict, done: "Callable[[], None] | None" = None) -> "BookText | None":
    """ART's book, being read or read (one BookText a file for the app's life), or None when the file isn't on the
    slate. DONE is called once it is ready (at once if it already is)."""
    path = source_file(app, art)
    if not path: return None
    b = _open.get(path)
    if b is None:
        b = _open[path] = BookText(path, int((art.get("made") or {}).get("paras") or 0))
        b.open(os.path.join(app.data, "index"), done)
    elif done:
        if b.ready: done()
        else:
            def wait() -> None:
                if b.ready: done()
                else: app.after(0.2, wait)
            app.after(0.2, wait)
    return b
