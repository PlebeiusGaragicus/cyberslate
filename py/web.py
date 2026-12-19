"""
web.py — the web for an app and for its agent: a search, a page read as text, a file kept.

Part of the shared SDK so any app may call it, and agentkit.web_tools(app) hands web search and fetch to any model as
tools.

    import web
    web.search(app, "tide tables Seattle", got)                    # got(found): found["hits"], each a Hit
    web.search(app, "lighthouse engraving", got, kind="images")    # pictures: where each is, its size, its licence
    web.read(app, "https://example.org/page", got)                 # got(page): page["text"], the page as plain text
    web.read(app, "https://example.org/page", got, html=True)      # … or its HTML, scripts and styles out, an element a line
    web.read(app, url, got, paid="ask")                            # a site that refuses programs: read through Tavily, if the user says yes
    web.keep(app, url, os.path.join(app.data, "x.jpg"), got, box=(600, 800))   # a picture (made grey, shrunk) or a text file

Who answers a search:
  kind "web"     the slate's search service, if it has a key (the system's file search.env, TAVILY_API_KEY: rossini
                 sends the key, no app reads it). With no key: Wikipedia alone, and the result's note says so.
  kind "images"  Wikimedia Commons and Openverse (openly licensed pictures; no key). Each hit says its licence.

A site that refuses programs (403 "Access Denied" from Akamai, Cloudflare's "Just a moment"): read(paid="ask") asks the
user once for that site, over the screen, whether to read it through the search service's extract (Tavily: it reads the
page from its own servers and gives it as Markdown; it costs the user's search credits, about one for five pages). The
answer is kept per site in the app's data (.web-paid). paid="yes": no question (the user already said so); "never":
the refusal comes back as it is.

Everything here fetches with app.https(public=True): https only, and only the public internet, at every redirect.
An address in a search result or on a page was not chosen by the user: it never reaches the Kindle itself or a
machine of the home network. What comes back is text for a model to read, or a file: it is never run.
A picture is kept only after rossini decoded it in a process of its own and wrote it again (app.image_shrink): the
bytes a server sent are not what the slate draws.

Nothing blocks: each call returns at once and its callback comes later, on the app's loop.
"""
import json
import os
import re
import urllib.parse
from html.parser import HTMLParser
from typing import Callable, Literal, TypedDict

from slate import App, Response, Shrunk, log

SEARCH_URL: str = os.environ.get("CYBERSLATE_SEARCH_URL", "https://api.tavily.com/search")      # (the key goes to rossini's own host for it, whatever this says)
EXTRACT_URL: str = os.environ.get("CYBERSLATE_EXTRACT_URL", "https://api.tavily.com/extract")   # read(paid=…): a page a site refuses us, read by the search service
WIKI_URL: str = os.environ.get("CYBERSLATE_WIKI_URL", "https://en.wikipedia.org/w/api.php")
COMMONS_URL: str = os.environ.get("CYBERSLATE_COMMONS_URL", "https://commons.wikimedia.org/w/api.php")
OPENVERSE_URL: str = os.environ.get("CYBERSLATE_OPENVERSE_URL", "https://api.openverse.org/v1/images/")

PAGE_MAX: int = 3 << 20          # read(): a page's bytes at most
HTML_MAX: int = 1500 * 1024      # … and of an HTML page, what is turned into text (Python reads ~0.5 MB a second on the Kindle)
TEXT_FILE_MAX: int = 2 << 20     # keep(): a text or data file's bytes at most
PICTURE_MAX: int = 32 << 20      # keep(): a picture's bytes at most, as the server sends it
WAITS: tuple[float, ...] = tuple(float(x) for x in os.environ.get("CYBERSLATE_WEB_WAITS", "3 6 12 20").split())   # keep(): seconds waited before each new try
                                 # after "too many requests" (429) or "busy" (503), unless the server says how long (Retry-After, 30 s at most)
THUMB_W: int = 500               # an image hit's smaller version: about this wide


class Hit(TypedDict, total=False):
    """One search result. A web hit has title, url, text; a picture hit has all the rest too."""
    title: str
    url: str         # the page; for a picture: the picture's own file, full size
    text: str        # a few lines of what the page says about the query ("" for a picture)
    source: str      # who listed it: "tavily", "wikipedia", "commons", "openverse:flickr" …
    thumb: str       # a picture: a smaller version of it (about 500 wide), quicker to fetch
    width: int       # … its full size in pixels (0 not known)
    height: int
    licence: str     # … "Public domain", "CC BY-SA 4.0", "by-nc 2.0" …: as its catalogue says ("" not said)
    by: str          # … who made it ("" not said)
    page: str        # … the page that describes it
    date: str        # when published, if the search service reported it ("YYYY-MM-DD")


class Found(TypedDict):
    """What search() brings."""
    ok: bool             # False: nothing could be asked (note says why)
    hits: list[Hit]
    note: str            # what a reader must know about these results: who answered, what failed ("" nothing)


class Page(TypedDict):
    """What read() brings."""
    ok: bool
    url: str             # where it ended (after redirects)
    kind: str            # "text" (a page, JSON, plain text: in `text`) | "picture" | "other" (what `type` says: not read)
    type: str            # the server's Content-Type
    title: str           # an HTML page's title ("" none)
    text: str            # the page as text: an HTML page's words, its links as [words](address), its pictures as ![alt](address)
    bytes: int           # what the server sent
    error: str           # why not, when not ok
    via: str             # "" fetched from the site itself; "tavily": read through the search service (paid=…): Markdown, never HTML
    refused: bool        # the site refuses programs (not ok; read(paid="ask") would offer the paid way)


class Kept(TypedDict, total=False):
    """What keep() brings."""
    ok: bool
    error: str           # why not, when not ok
    kind: str            # "picture" (a grey JPEG now, shrunk to the box) | "text" (kept as it came)
    url: str
    bytes: int           # the kept file's size
    w: int               # a picture: its size as kept, and as it came
    h: int
    from_w: int
    from_h: int


# ---- search ----
def _strip(s: str) -> str:
    """A catalogue's HTML snippet as plain words."""
    s = re.sub(r"<[^>]*>", "", s or "")
    for a, b in (("&quot;", '"'), ("&#039;", "'"), ("&#39;", "'"), ("&lt;", "<"), ("&gt;", ">"), ("&nbsp;", " "), ("&amp;", "&")): s = s.replace(a, b)
    return " ".join(s.split())


def _why(r: Response) -> str:
    return r.error or "HTTP %d" % r.status


_TIME_RANGES = {"day", "week", "month", "year"}


def search(app: App, query: str, done: Callable[[Found], None], kind: Literal["web", "images"] = "web", count: int = 8,
           time_range: str = "") -> None:
    """Search the web for QUERY; DONE(found) comes later. KIND "web": pages (title, url, a few lines of text); "images":
    pictures (the file's url, a smaller thumb, size, licence, who made it). COUNT: how many, 1 to 20.
    TIME_RANGE: optional recency filter for Tavily web search ("day" | "week" | "month" | "year")."""
    query, count = " ".join(str(query).split())[:400], max(1, min(int(count), 20))
    tr = str(time_range or "").strip().lower()
    if tr not in _TIME_RANGES: tr = ""
    if not query: done({"ok": False, "hits": [], "note": "Nothing to search for"}); return
    if kind == "images": _images(app, query, done, count)
    elif app.search_key(): _tavily(app, query, done, count, tr)
    else: _wikipedia(app, query, done, count, "No web search key is set on this slate, so only Wikipedia was searched.")


def _tavily(app: App, query: str, done: Callable[[Found], None], count: int, time_range: str = "") -> None:
    def got(r: Response) -> None:
        if not r.ok:
            why = ("the search key was refused (it is not tried again until it is changed)" if r.refused or r.status == 401
                   else "the search plan's limit is used up" if r.status in (432, 433) else "too many searches just now" if r.status == 429 else _why(r))
            log("web: search failed: %s" % why)
            _wikipedia(app, query, done, count, "The web search failed (%s), so only Wikipedia was searched." % why)
            return
        try: rows = r.json().get("results") or []
        except (ValueError, AttributeError): rows = []
        hits: list[Hit] = []
        for x in rows:
            if not (isinstance(x, dict) and x.get("url")): continue
            h: Hit = {"title": str(x.get("title") or ""), "url": str(x.get("url") or ""), "text": " ".join(str(x.get("content") or "").split())[:700],
                      "source": "tavily"}
            pub = str(x.get("published_date") or "").strip()
            if pub: h["date"] = pub[:10]
            hits.append(h)
        done({"ok": True, "hits": hits[:count], "note": ""})
    body: dict = {"query": query, "max_results": count, "search_depth": "basic"}
    if time_range: body["time_range"] = time_range
    app.https(SEARCH_URL, got, method="POST", body=body, auth="search", timeout=40, public=True)


def _wikipedia(app: App, query: str, done: Callable[[Found], None], count: int, note: str) -> None:
    def got(r: Response) -> None:
        if not r.ok: done({"ok": False, "hits": [], "note": "%s And Wikipedia did not answer (%s)." % (note, _why(r))}); return
        try: rows = r.json()["query"]["search"]
        except (ValueError, KeyError, TypeError): rows = []
        base = WIKI_URL.rsplit("/w/", 1)[0]
        hits: list[Hit] = [{"title": str(x.get("title", "")), "url": "%s/wiki/%s" % (base, urllib.parse.quote(str(x.get("title", "")).replace(" ", "_"))),
                            "text": _strip(x.get("snippet", "")), "source": "wikipedia"} for x in rows if isinstance(x, dict)]
        done({"ok": True, "hits": hits, "note": note})
    q = urllib.parse.urlencode({"action": "query", "list": "search", "srsearch": query, "srlimit": count, "srprop": "snippet", "format": "json"})
    app.https(WIKI_URL + "?" + q, got, timeout=25, public=True)


def commons_hits(data: object) -> list[Hit]:
    """Wikimedia Commons' answer (action=query with prop=imageinfo: a search, a category's members) as Hits, in its
    order. For an agent that asks Commons' API itself through read(), too."""
    try: pages = list(data["query"]["pages"].values())   # type: ignore[index]
    except (KeyError, TypeError, AttributeError): return []
    out: list[Hit] = []
    for p in sorted(pages, key=lambda p: p.get("index", 0) if isinstance(p, dict) else 0):
        ii = (p.get("imageinfo") or [{}])[0] if isinstance(p, dict) else {}
        if not ii.get("url") or not str(ii.get("mime", "")).startswith("image/"): continue
        meta = ii.get("extmetadata") or {}
        out.append({"title": str(p.get("title", "")).removeprefix("File:"), "url": ii["url"], "text": "", "source": "commons",
                    "thumb": ii.get("thumburl") or ii["url"], "width": int(ii.get("width") or 0), "height": int(ii.get("height") or 0),
                    "licence": _strip((meta.get("LicenseShortName") or {}).get("value", "")), "by": _strip((meta.get("Artist") or {}).get("value", ""))[:80],
                    "page": ii.get("descriptionurl", "")})
    return out


def commons_query(**params: object) -> str:
    """Commons' API address for PARAMS, with what commons_hits needs asked for (each file's address, size, type,
    licence and maker, and a thumb THUMB_W wide). commons_query(generator="search", gsrsearch="…", gsrnamespace=6,
    gsrlimit=8) is a search; commons_query(generator="categorymembers", gcmtitle="Category:…", gcmtype="file",
    gcmlimit=100) lists a category's files."""
    q = {"action": "query", "prop": "imageinfo", "iiprop": "url|size|mime|extmetadata", "iiextmetadatafilter": "LicenseShortName|Artist",
         "iiurlwidth": THUMB_W, "format": "json"}
    q.update(params)
    return COMMONS_URL + "?" + urllib.parse.urlencode(q)


def _images(app: App, query: str, done: Callable[[Found], None], count: int) -> None:
    got: dict[str, "list[Hit] | None"] = {}
    why: list[str] = []

    def both() -> None:
        if len(got) < 2: return
        a, b = got["commons"] or [], got["openverse"] or []
        hits: list[Hit] = []
        for i in range(max(len(a), len(b))):   # (one of each in turn: Commons first)
            hits += a[i:i + 1] + b[i:i + 1]
        note = "" if not why else "Not every catalogue answered (%s)." % "; ".join(why)
        done({"ok": bool(hits) or not (got["commons"] is None and got["openverse"] is None), "hits": hits[:count], "note": note})

    def commons(r: Response) -> None:
        try: got["commons"] = commons_hits(r.json()) if r.ok else None
        except ValueError: got["commons"] = None
        if got["commons"] is None: why.append("Wikimedia Commons: " + _why(r))
        both()

    def openverse(r: Response) -> None:
        rows = None
        if r.ok:
            try: rows = r.json().get("results") or []
            except (ValueError, AttributeError): rows = None
        if rows is None: why.append("Openverse: " + _why(r)); got["openverse"] = None
        else:
            got["openverse"] = [{"title": str(x.get("title") or ""), "url": str(x.get("url") or ""), "text": "", "source": "openverse:%s" % (x.get("source") or ""),
                                 "thumb": str(x.get("thumbnail") or x.get("url") or ""), "width": int(x.get("width") or 0), "height": int(x.get("height") or 0),
                                 "licence": ("%s %s" % (x.get("license") or "", x.get("license_version") or "")).strip(), "by": str(x.get("creator") or "")[:80],
                                 "page": str(x.get("foreign_landing_url") or "")} for x in rows if isinstance(x, dict) and x.get("url")]
        both()
    app.https(commons_query(generator="search", gsrsearch=query, gsrnamespace=6, gsrlimit=count), commons, timeout=25, public=True)
    app.https(OPENVERSE_URL + "?" + urllib.parse.urlencode({"q": query, "page_size": count}), openverse, timeout=25, public=True)


# ---- a page, as text ----
_SKIP = {"script", "style", "noscript", "svg", "template", "iframe"}   # (what holds no words of the page)
_BLOCK = {"p", "div", "section", "article", "main", "header", "footer", "br", "tr", "table", "ul", "ol", "dl", "dd", "dt", "blockquote", "pre", "figure", "figcaption", "hr"}


class _Text(HTMLParser):
    """An HTML page as words: its text, a line a block; headings "# …", list items "- …", links as [words](address),
    pictures as ![alt](address). Scripts, styles and forms are left out."""

    def __init__(self, base: str) -> None:
        super().__init__(convert_charrefs=True)
        self.base, self.out, self.skip, self.title, self.in_title, self.link = base, [], 0, "", False, []

    def absolute(self, u: str) -> str:
        try: u = urllib.parse.urljoin(self.base, u.strip())
        except ValueError: return ""
        return u if u.startswith(("https://", "http://")) else ""

    def handle_starttag(self, tag: str, attrs: list) -> None:
        if tag in _SKIP: self.skip += 1; return
        if self.skip: return
        a = dict(attrs)
        if tag == "title": self.in_title = True
        elif tag in ("h1", "h2", "h3", "h4"): self.out.append("\n\n" + "#" * int(tag[1]) + " ")
        elif tag == "li": self.out.append("\n- ")
        elif tag in ("td", "th"): self.out.append(" | ")
        elif tag in _BLOCK: self.out.append("\n")
        elif tag == "a":
            self.link.append((len(self.out), self.absolute(a.get("href") or "")))
            self.out.append("")
        elif tag == "img":
            src = self.absolute(a.get("src") or a.get("data-src") or "")
            if src: self.out.append(" ![%s](%s) " % (" ".join((a.get("alt") or "").split())[:80], src))

    def handle_endtag(self, tag: str) -> None:
        if tag in _SKIP: self.skip = max(0, self.skip - 1); return
        if self.skip: return
        if tag == "title": self.in_title = False
        elif tag == "a" and self.link:
            i, href = self.link.pop()
            words = " ".join("".join(self.out[i:]).split())
            del self.out[i:]
            self.out.append("[%s](%s)" % (words, href) if href and words and not words.startswith("![") else words + (" (%s)" % href if href and words else ""))
        elif tag in ("h1", "h2", "h3", "h4", "p", "div", "tr", "ul", "ol", "table", "section", "article"): self.out.append("\n")

    def handle_data(self, data: str) -> None:
        if self.in_title: self.title += data
        elif not self.skip: self.out.append(data)

    def text(self) -> str:
        lines = [" ".join(l.split()) for l in "".join(self.out).split("\n")]
        out, blank = [], False
        for l in lines:
            if l in ("", "|"):
                blank = True
                continue
            if blank and out: out.append("")
            out.append(l); blank = False
        return "\n".join(out)


def page_text(html_text: str, base: str) -> tuple[str, str]:
    """(an HTML page's title, the page as text): see _Text. BASE: the page's own address, for its relative links."""
    p = _Text(base)
    try: p.feed(html_text); p.close()
    except Exception as e: log("web: a page that doesn't parse (%s): what came before is kept" % e)
    return " ".join(p.title.split()), p.text()


_NOISE = re.compile(r"(?is)<!--.*?-->|<(script|style|svg|noscript|template)\b[^>]*>.*?</\1\s*>")
_LINE_AT = re.compile(r"(?i)\s*(<(?:(?:p|div|section|article|main|header|footer|nav|aside|h[1-6]|ul|ol|li|dl|dt|dd|"
                      r"blockquote|pre|figure|figcaption|table|thead|tbody|tr|td|th|hr|br|time|sup|title|meta|link|body|head))\b)")


def page_html(html_text: str) -> str:
    """An HTML page as its markup, to be read by a person or a model writing a parser for it: comments and the bodies of
    scripts, styles and SVGs left out (they hold none of the page's words: a Next.js page is mostly script), each
    block-level tag's opening (and <time>, <sup>, <br>) at the start of a line, runs of white space made one space."""
    s = _NOISE.sub(lambda m: "<%s>…</%s>" % (m.group(1).lower(), m.group(1).lower()) if m.group(1) else "", html_text)
    s = " ".join(s.split())
    return _LINE_AT.sub(lambda m: "\n" + m.group(1), s).strip()


def sniff(b: bytes) -> str:
    """What a file's first bytes say it is: "jpeg" "png" "gif" "webp" "pdf" "zip" "svg", "" unknown."""
    if b[:3] == b"\xff\xd8\xff": return "jpeg"
    if b[:8] == b"\x89PNG\r\n\x1a\n": return "png"
    if b[:6] in (b"GIF87a", b"GIF89a"): return "gif"
    if b[:4] == b"RIFF" and b[8:12] == b"WEBP": return "webp"
    if b[:5] == b"%PDF-": return "pdf"
    if b[:4] == b"PK\x03\x04": return "zip"
    if b"<svg" in b[:600].lower(): return "svg"
    return ""


def refuses_programs(r: Response) -> bool:
    """Whether an answer is a site refusing programs rather than a page that isn't there: 401/403/429, a bot
    check's page (Cloudflare's "Just a moment…", Akamai's "Access Denied"), or a JS-only challenge shell with no
    visible text."""
    if r.status in (401, 403, 429): return True
    if r.status not in (200, 503) or len(r.data) >= 60000: return False
    head = r.data[:3000].decode("utf-8", "replace").lower()
    if any(k in head for k in ("<title>just a moment", "<title>access denied", "cf-chl", "errors.edgesuite.net",
                               "bm-verify", "/_sec/cp_challenge", "ddos-guard", "perimeterx", "checking your browser")):
        return True
    if len(r.data) > 200 and ("html" in r.type.lower() or head.lstrip().startswith(("<!doctype html", "<html"))):
        body = r.data.decode("utf-8", "replace")
        if "<script" in body.lower():
            _title, words = page_text(body, r.url or "https://example.invalid/")
            if not words.strip():
                return True
    return False


def _paid_hosts(app: App) -> set[str]:
    try:
        with open(os.path.join(app.data, ".web-paid"), encoding="utf-8") as f: return {l.strip() for l in f if l.strip()}
    except OSError: return set()


def paid_ok(app: App, host: str) -> bool:
    """Whether the user said yes to reading HOST through the search service (read(paid="ask")'s question)."""
    return host.lower() in _paid_hosts(app)


def extract(app: App, url: str, done: Callable[[Page], None], timeout: int = 60) -> None:
    """URL read by the search service (Tavily's extract, the system's key sent by rossini): DONE(page) later, its
    text Markdown ([words](address) links, ![alt](address) pictures), page["via"] "tavily". Costs the user's credits:
    read(paid=…) is the way to it that asks."""
    url = str(url).strip()

    def got(r: Response) -> None:
        p: Page = {"ok": False, "url": url, "kind": "text", "type": "text/markdown", "title": "", "text": "", "bytes": 0, "error": "", "via": "tavily", "refused": False}
        try: d = r.json() if r.ok else {}
        except ValueError: d = {}
        rows = [x for x in (d.get("results") or []) if isinstance(x, dict)] if isinstance(d, dict) else []
        if not rows:
            why = ("the search key was refused" if r.status == 401 else "the search plan's credits are used up" if r.status in (432, 433)
                   else _why(r) if not r.ok else "the search service couldn't read it either")
            p["error"] = "Read through Tavily: %s" % why
            log("web: extract %s failed: %s" % (url, why)); done(p); return
        x = rows[0]
        raw = str(x.get("raw_content") or "")
        if not raw.strip():
            p["error"] = "Read through Tavily: no text extracted"
            log("web: extract %s empty" % url); done(p); return
        p["ok"], p["title"], p["text"] = True, " ".join(str(x.get("title") or "").split()), raw
        p["url"], p["bytes"] = str(x.get("url") or url), len(p["text"].encode())
        done(p)
    if not app.search_key():
        done({"ok": False, "url": url, "kind": "text", "type": "", "title": "", "text": "", "bytes": 0, "via": "tavily", "refused": False,
              "error": "No web search key is set on this slate, so a site that refuses programs can't be read"})
        return
    app.https(EXTRACT_URL, got, method="POST", body={"urls": [url], "format": "markdown", "extract_depth": "basic"}, auth="search", timeout=timeout, public=True)


def read(app: App, url: str, done: Callable[[Page], None], max_bytes: int = PAGE_MAX, html: "bool | Literal['raw']" = False,
         paid: Literal["never", "ask", "yes"] = "never") -> None:
    """Fetch URL and bring it as text: DONE(page) later. An HTML page becomes its words, with its links and pictures'
    addresses kept (HTML: its markup instead, as page_html() makes it, for writing a parser of it; "raw": the markup as
    it came, scripts and all, for html_to_md() and the like: page["title"] is "" then); JSON, XML and plain text
    come as they are. A picture or another kind of file is not read: page["kind"] says which (keep() is for those).
    PAID: what to do when the site refuses programs (page["refused"]): "never" (the refusal comes back), "ask" (a card
    asks the user once for that site whether to read it through the search service, at a cost in credits; the answer
    is kept), "yes" (read it that way without asking: the user said so already). Read that way, page["via"] is
    "tavily" and the text is Markdown (no HTML, whatever HTML says): an app that reads a refusing site parses that."""
    url = str(url).strip()

    def got(r: Response) -> None:
        p: Page = {"ok": False, "url": r.url or url, "kind": "other", "type": r.type, "title": "", "text": "", "bytes": len(r.data), "error": "", "via": "", "refused": False}
        if not r.ok or refuses_programs(r):
            p["error"], p["refused"] = _why(r) if not r.ok else "the site answered with a check for robots", refuses_programs(r)
            host = (urllib.parse.urlsplit(url).hostname or "").lower()
            if p["refused"]: p["error"] = "%s refuses apps (%s)" % (host, p["error"])
            if not p["refused"] or paid == "never" or not app.search_key(): done(p); return
            if paid == "yes" or paid_ok(app, host): extract(app, url, done); return

            def yes() -> None:
                try:
                    with open(os.path.join(app.data, ".web-paid"), "a", encoding="utf-8") as f: f.write(host + "\n")
                except OSError as e: log("web: can't keep the answer for %s: %s" % (host, e))
                extract(app, url, done)
            import kit   # (here: kit draws; web.py draws nothing else)
            kit.Confirm.ask(app, None, "%s refuses apps" % host, "Read it through Tavily, with your search credits? Asked once.", yes, yes="Use credits", on_no=lambda: done(p))
            return
        kind, t = sniff(r.data[:600]), r.type.lower()
        if kind in ("jpeg", "png", "gif", "webp") or t.startswith("image/") and kind != "svg": p["ok"], p["kind"] = True, "picture"
        elif kind in ("pdf", "zip") or b"\0" in r.data[:2000]: p["ok"] = True
        else:
            s = r.data[:HTML_MAX].decode("utf-8", "replace")
            if html != "raw" and ("html" in t or s.lstrip()[:200].lower().startswith(("<!doctype html", "<html"))):
                p["title"], words = page_text(s, p["url"])
                s = page_html(s) if html else words
            p["ok"], p["kind"], p["text"] = True, "text", s
        done(p)
    app.https(url, got, timeout=40, max_bytes=max_bytes, public=True)


# ---- an article: a page's text as Markdown ---------------------------------------------------------------------------
# Generic article extractor for any blog or site (extracts the main body, footnotes, dates, author, and links).
class Article(TypedDict):
    """What article() brings, and html_to_md() makes."""
    ok: bool
    url: str             # where it ended (after redirects)
    title: str           # the article's title (no site name, no footnote number)
    md: str              # its text as Markdown (headings, lists, quotes, tables, **bold**, [links](address)), without the title
    date: str            # when it was published: "2024-10-11" or "2024-10" ("" not found)
    author: str          # who wrote it ("" not found)
    site: str            # the site's name ("" not found)
    words: int           # how long md is
    minutes: int         # … read at 230 words a minute (1 at least)
    error: str           # why not, when not ok
    via: str             # "" read from the site itself; "tavily": through the search service (read(paid=…))


class Post(TypedDict):
    """One of a site's articles, as posts() finds it."""
    url: str
    title: str           # as the feed or the link says it ("" not known: the article's own title then)
    date: str            # "2024-10-11" ("" not known)
    summary: str         # a line or two about it ("" none)
    html: str            # the whole article, when the feed carries it (a full-text feed): article() needn't fetch it


class Posts(TypedDict):
    """What posts() brings."""
    ok: bool
    posts: list[Post]    # newest first where dates are known
    how: str             # where they were found: "rss" | "atom" | "sitemap" | "links"
    site: str            # the site's name ("" not known)
    error: str


_A_VOID = {"area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "param", "source", "track", "wbr"}
_A_SKIP = {"script", "style", "noscript", "svg", "template", "iframe", "nav", "aside", "form", "button", "select",
           "textarea", "video", "audio", "picture", "canvas", "object", "dialog", "menu", "head", "title"}
_A_BLOCK = {"address", "article", "aside", "blockquote", "body", "dd", "details", "div", "dl", "dt", "fieldset",
            "figcaption", "figure", "footer", "form", "h1", "h2", "h3", "h4", "h5", "h6", "header", "hgroup", "hr",
            "li", "main", "nav", "ol", "p", "pre", "section", "summary", "table", "tbody", "td", "tfoot", "th", "thead",
            "tr", "ul", "html", "center"}
# a class or id that says the element is the site's, not the article's (sharing, sign-ups, related posts, menus)
_A_CHROME = re.compile(r"(?:^|[\s_-])(?:share|sharing|social|related|newsletter|subscribe|subscription|signup|sign-up|"
                       r"comments?|promo|sidebar|breadcrumbs?|cookie|banner|popup|modal|advert|ads?|sponsor|"
                       r"toc|table-of-contents|skip|sr-only|visually-hidden|screen-reader-text|post-meta-share|"
                       r"backtotop|back-to-top|tooltip|footnote-back|footnote-backref|reversefootnote|"
                       r"post-footer|site-footer|site-header|nav|navbar|menu|paywall|subscribe-widget|button-wrapper)"
                       r"(?:$|[\s_-])", re.I)
_A_DATE_WORDS = re.compile(r"\b(Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Sept|Oct|Nov|Dec)[a-z]*\.?\s+(?:(\d{1,2}),?\s+)?(\d{4})\b")
_A_MONTHS = ["jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"]


class _El:
    """An element of the page, as html_to_md() reads it: its tag, its attributes, its children (elements and strings)."""
    __slots__ = ("tag", "a", "kids", "up")

    def __init__(self, tag: str, a: dict, up: "_El | None") -> None:
        self.tag, self.a, self.kids, self.up = tag, a, [], up

    def text(self) -> str:
        out: list[str] = []

        def walk(e: "_El") -> None:
            for k in e.kids:
                if isinstance(k, str): out.append(k)
                elif k.tag == "br": out.append(" ")
                elif k.tag not in _A_SKIP:
                    if k.tag in _A_BLOCK: out.append(" ")
                    walk(k)
                    if k.tag in _A_BLOCK: out.append(" ")
        walk(self)
        return " ".join("".join(out).split())

    def all(self, tag: str = "") -> "list[_El]":
        out: list[_El] = []

        def walk(e: "_El") -> None:
            for k in e.kids:
                if isinstance(k, _El):
                    if not tag or k.tag == tag: out.append(k)
                    walk(k)
        walk(self)
        return out

    def cls(self) -> str: return "%s %s" % (self.a.get("class") or "", self.a.get("id") or "")


class _Tree(HTMLParser):
    """A page as a tree of _El, forgiving: an end tag with no start is dropped, one that closes others closes them,
    a <p> or <li> left open is closed by the next."""

    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.root = _El("#root", {}, None)
        self.cur = self.root
        self.ld: list[str] = []          # JSON-LD scripts' text
        self.in_ld = False

    def handle_starttag(self, tag: str, attrs: list) -> None:
        a = {k: (v or "") for k, v in attrs}
        if tag in ("p", "li", "dt", "dd", "tr", "td", "th", "option"):
            closes = {"p": ("p",), "li": ("li", "p"), "dt": ("dt", "dd", "p"), "dd": ("dt", "dd", "p"), "tr": ("tr", "td", "th"),
                      "td": ("td", "th"), "th": ("td", "th"), "option": ("option",)}[tag]
            e: "_El | None" = self.cur
            while e is not None and e.tag in closes + ("b", "i", "em", "strong", "span", "a"):
                if e.tag in closes:
                    self.cur = e.up or self.root
                    break
                e = e.up
        elif tag in _A_BLOCK and self.cur.tag == "p": self.cur = self.cur.up or self.root   # (a block in a <p> ends it)
        el = _El(tag, a, self.cur)
        self.cur.kids.append(el)
        if tag == "script" and "ld+json" in a.get("type", ""): self.in_ld = True
        if tag not in _A_VOID: self.cur = el

    def handle_startendtag(self, tag: str, attrs: list) -> None:
        self.cur.kids.append(_El(tag, {k: (v or "") for k, v in attrs}, self.cur))

    def handle_endtag(self, tag: str) -> None:
        if tag == "script": self.in_ld = False
        e: "_El | None" = self.cur
        while e is not None and e.tag != tag: e = e.up
        if e is not None and e.up is not None: self.cur = e.up

    def handle_data(self, s: str) -> None:
        if self.in_ld: self.ld.append(s)
        self.cur.kids.append(s)


def _select(root: _El, sel: str) -> "_El | None":
    """The first element SEL names: "article", ".post-body", "#content", "div.entry-content", "main article" (each
    part inside the one before)."""
    found = [root]
    for part in sel.split():
        m = re.match(r"^([a-z0-9]*)((?:[.#][\w-]+)*)$", part.strip().lower())
        if not m: return None
        tag, rest = m.group(1), re.findall(r"([.#])([\w-]+)", m.group(2))

        def ok(e: _El) -> bool:
            if tag and e.tag != tag: return False
            for kind, name in rest:
                if kind == "." and name not in (e.a.get("class") or "").lower().split(): return False
                if kind == "#" and (e.a.get("id") or "").lower() != name: return False
            return True
        nxt = [e for f in found for e in f.all() if ok(e)]
        if not nxt: return None
        found = nxt
    return found[0] if found and found[0] is not root else None


def _hidden(e: _El) -> bool:
    st = (e.a.get("style") or "").replace(" ", "").lower()
    return "hidden" in e.a or e.a.get("aria-hidden") == "true" or "display:none" in st


def _density_root(root: _El) -> _El:
    """The element that holds the most paragraph text (a <p>'s words count for its parent, half for the one above)."""
    score: dict[int, float] = {}
    els: dict[int, _El] = {}
    for p in root.all("p") + root.all("pre") + root.all("blockquote"):
        n = len(p.text())
        if n < 25: continue
        for k, e in enumerate((p.up, p.up.up if p.up else None)):
            if e is None: break
            score[id(e)] = score.get(id(e), 0) + n / (1 + k)
            els[id(e)] = e
    return els[max(score, key=lambda i: score[i])] if score else root


def _pick_root(root: _El, sel: str) -> _El:
    if sel:
        e = _select(root, sel)
        if e is not None: return e
    best, most = None, 0
    for e in root.all("article"):
        n = sum(len(p.text()) for p in e.all("p"))
        if n > most: best, most = e, n
    if best is not None and most >= 400: return best
    for e in root.all("main") + [x for x in root.all() if x.a.get("role") == "main"]:
        if sum(len(p.text()) for p in e.all("p")) >= 400: return _density_root(e) if len(e.all("p")) > 2 else e
    return _density_root(root)


def _clean_title(t: str) -> str:
    t = " ".join(t.split())
    t = re.sub(r"\s*\[\d+\]$", "", t)
    return re.sub(r"(?<=[A-Za-z.?!:)\"\u201d])\d{1,2}$", "", t).strip()


def _iso(s: str) -> str:
    """A date as "YYYY-MM-DD" (or "YYYY-MM"): ISO, an RSS date, "October 11, 2024", "Oct 2024"; "" if none."""
    s = (s or "").strip()
    m = re.match(r"(\d{4})-(\d{2})(?:-(\d{2}))?", s)
    if m: return m.group(0) if m.group(3) else "%s-%s" % (m.group(1), m.group(2))
    m = re.search(r"\b(\d{1,2})\s+(Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)[a-z]*\.?\s+(\d{4})", s, re.I)
    if m: return "%s-%02d-%02d" % (m.group(3), _A_MONTHS.index(m.group(2)[:3].lower()) + 1, int(m.group(1)))
    m = _A_DATE_WORDS.search(s)
    if m:
        mo = _A_MONTHS.index(m.group(1)[:3].lower()) + 1
        return "%s-%02d-%02d" % (m.group(3), mo, int(m.group(2))) if m.group(2) else "%s-%02d" % (m.group(3), mo)
    return ""


def _esc(s: str) -> str:
    """Text that must read as itself in Markdown: rich's markers escaped."""
    return re.sub(r"([*_`\\])", r"\\\1", s)


class _Md:
    """The article's element as Markdown blocks."""

    def __init__(self, base: str, title: str) -> None:
        self.base, self.title, self.blocks, self.dropped_title = base, title.lower(), [], False

    def href(self, u: str) -> str:
        u = (u or "").strip()
        if not u or u.startswith(("#", "javascript:", "mailto:", "tel:")): return ""
        try: u = urllib.parse.urljoin(self.base, u)
        except ValueError: return ""
        return u if u.startswith(("https://", "http://")) else ""

    def skip(self, e: _El) -> bool:
        if e.tag in _A_SKIP or _hidden(e) or e.a.get("role") in ("navigation", "complementary", "doc-backlink", "button"): return True
        if e.tag == "footer" or (e.tag == "header" and e.up is not None and e.up.tag in ("body", "#root", "html")): return True
        c = e.cls()
        return bool(c.strip() and _A_CHROME.search(c))

    def has_block(self, e: _El) -> bool:
        return any(isinstance(k, _El) and (k.tag in _A_BLOCK or self.has_block(k)) for k in e.kids)

    def inline(self, e: _El) -> str:
        """An element's words with their marks, on one line."""
        out: list[str] = []
        for k in e.kids:
            if isinstance(k, str): out.append(_esc(k))
            elif self.skip(k) or k.tag == "img": continue
            elif k.tag == "br": out.append("\x01")
            elif k.tag == "a":
                words = " ".join(self.inline(k).split())
                u = self.href(k.a.get("href", ""))
                if not words: continue
                if re.fullmatch(r"\[?\d{1,3}\]?|[↩↑]\ufe0e?", words) and not u: out.append("[%s]" % words.strip("[]") if words[0].isdigit() or words[0] == "[" else "")
                else: out.append("[%s](%s)" % (words.replace("[", "(").replace("]", ")"), u) if u else words)
            elif k.tag in ("strong", "b"): out.append(self.mark(self.inline(k), "**"))
            elif k.tag in ("em", "i", "cite", "dfn"): out.append(self.mark(self.inline(k), "*"))
            elif k.tag == "code": out.append("`%s`" % k.text().replace("`", "'") if k.text() else "")
            elif k.tag == "sup":
                t = " ".join(self.inline(k).split())
                out.append(("[%s]" % t.strip("[]") if re.fullmatch(r"\[?\d{1,3}\]?", t) else "^" + t) if t else "")
            elif k.tag == "q": out.append("\u201c%s\u201d" % self.inline(k))
            else: out.append(self.inline(k))
        return "".join(out)

    @staticmethod
    def mark(s: str, m: str) -> str:
        core = s.strip()
        if not core or m in core: return s
        return s[:len(s) - len(s.lstrip())] + m + core + m + s[len(s.rstrip()):]

    def para(self, s: str, prefix: str = "") -> None:
        for part in re.split(r"\x01\s*\x01[\x01\s]*", s):   # (<br><br>: a paragraph ends, as old pages write them)
            part = " ".join(part.replace("\x01", " ").split())
            if re.search(r"\w", part): self.blocks.append(prefix + part)

    def walk(self, e: _El, quote: str = "") -> None:
        """E's children as blocks: runs of inline content make a paragraph, block elements their own."""
        run: list[str] = []

        def flush() -> None:
            if run: self.para("".join(run), quote); run.clear()
        for k in e.kids:
            if isinstance(k, str): run.append(_esc(k)); continue
            if self.skip(k): continue
            if k.tag == "br": run.append("\x01"); continue
            if k.tag not in _A_BLOCK and not self.has_block(k):
                if k.tag == "img": continue
                tmp = _El("#", {}, None); tmp.kids = [k]
                run.append(self.inline(tmp))
                continue
            flush()
            self.block(k, quote)
        flush()

    def block(self, k: _El, quote: str) -> None:
        t = k.tag
        if t in ("h1", "h2", "h3", "h4", "h5", "h6"):
            words = " ".join(self.inline(k).split())
            if not words: return
            if not self.dropped_title and _clean_title(re.sub(r"\[\d+\]", "", words).replace("\\", "")).lower() == self.title:
                self.dropped_title = True
                return
            self.para(words.replace("**", ""), quote + "#" * max(2, min(int(t[1]), 4)) + " ")
        elif t in ("ul", "ol"): self.lists(k, quote, 0)
        elif t == "blockquote":
            n = len(self.blocks)
            self.walk(k, quote + "> ")
            if len(self.blocks) == n: return
        elif t == "pre":
            code = "".join(x if isinstance(x, str) else x.text() if x.tag != "br" else "\n" for x in k.kids).strip("\n")
            if code.strip(): self.blocks.append(quote + "```\n" + code.replace("```", "'''") + "\n```")
        elif t == "hr": self.blocks.append(quote + "---")
        elif t == "table": self.table(k, quote)
        elif t == "figcaption": self.para(self.mark(self.inline(k), "*"), quote)
        elif t == "dt": self.para(self.mark(self.inline(k), "**"), quote)
        else: self.walk(k, quote)

    def lists(self, k: _El, quote: str, depth: int) -> None:
        n = 0
        lines: list[str] = []
        for li in k.kids:
            if not isinstance(li, _El) or li.tag != "li" or self.skip(li): continue
            n += 1
            mark = "%d. " % n if k.tag == "ol" else "- "
            words, subs = [], []
            for x in li.kids:
                if isinstance(x, _El) and x.tag in ("ul", "ol"): subs.append(x)
                elif isinstance(x, str): words.append(_esc(x))
                elif not self.skip(x):
                    tmp = _El("#", {}, None); tmp.kids = [x]
                    words.append(" " + self.inline(tmp) + " " if x.tag in _A_BLOCK else self.inline(tmp))
            w = " ".join("".join(words).replace("\x01", " ").split())
            if k.tag == "ol" and w.startswith("[%d]" % n): w = w[len("[%d]" % n):].lstrip()   # (a footnote's own number, again)
            if w: lines.append(quote + "  " * depth + mark + w)
            for s in subs:
                keep, self.blocks = self.blocks, []
                self.lists(s, quote, depth + 1)
                lines.extend(self.blocks)
                self.blocks = keep
        if lines: self.blocks.append("\n".join(lines))

    def table(self, k: _El, quote: str) -> None:
        trs = k.all("tr")
        if all(len([c for c in tr.kids if isinstance(c, _El) and c.tag in ("td", "th")]) <= 1 for tr in trs) or any(c.tag == "p" for c in k.all()):
            for tr in trs:   # (a table for the layout, as old pages have: its cells read as the text they hold)
                for c in tr.kids:
                    if isinstance(c, _El) and c.tag in ("td", "th"): self.walk(c, quote)
            return
        rows = []
        for tr in trs:
            cells = [" ".join(self.inline(c).replace("\x01", " ").split()).replace("|", "/") for c in tr.kids if isinstance(c, _El) and c.tag in ("td", "th")]
            if any(cells): rows.append(cells)
        if not rows: return
        n = max(len(r) for r in rows)
        lines = ["| " + " | ".join(r + [""] * (n - len(r))) + " |" for r in rows]
        lines.insert(1, "|" + " --- |" * n)
        self.blocks.append("\n".join(quote + l for l in lines))


def _ld(tree: _Tree) -> dict:
    """The page's JSON-LD that describes an article (its headline, date, author), {} none."""
    for s in tree.ld:
        try: d = json.loads(s)
        except ValueError: continue
        items = d if isinstance(d, list) else d.get("@graph", [d]) if isinstance(d, dict) else []
        for x in items:
            if isinstance(x, dict) and re.search(r"Article|Posting|Report|NewsArticle", str(x.get("@type", ""))): return x
    return {}


def _meta(tree: _Tree) -> dict:
    m: dict[str, str] = {}
    for e in tree.root.all("meta"):
        k = (e.a.get("property") or e.a.get("name") or e.a.get("itemprop") or "").lower()
        if k and k not in m and e.a.get("content"): m[k] = " ".join(e.a["content"].split())
    return m


def html_to_md(html_text: str, base: str = "", root: str = "") -> Article:
    """An article's page (HTML as it came) as Markdown: its title, date, author and site's name from what the page says
    of itself (JSON-LD, its <meta>, the <h1>), and its text from the element that holds it: ROOT if given (a simple
    selector: "article", ".post-content", "#main", "div.entry", "main article"), else the page's <article> with the
    most words, else <main>, else the element with the most paragraph text. Menus, sharing buttons, sign-ups, related
    posts and pictures are left out; links are kept as [words](address) with BASE (the page's address) made absolute,
    links within the page (#…) as their words; a footnote's number as [3]. No fetching: article() fetches, then calls
    this. ok is False when no text was found."""
    t = _Tree()
    try: t.feed(html_text[:HTML_MAX]); t.close()
    except Exception as e: log("web: a page that doesn't parse (%s): what came before is kept" % e)
    ld, meta = _ld(t), _meta(t)
    el = _pick_root(t.root, root)
    h1 = next((h for h in el.all("h1") if h.text()), None) or next((h for h in t.root.all("h1") if h.text()), None)
    h1t = ""
    if h1 is not None:
        keep = [k for k in h1.kids if not (isinstance(k, _El) and k.tag == "sup")]
        tmp = _El("h1", {}, None); tmp.kids = keep
        h1t = _clean_title(tmp.text())
    titles = [h1t, str(ld.get("headline") or ""), meta.get("og:title", ""), meta.get("twitter:title", "")]
    page_title = next((x.text() for x in t.root.all("title")), "")
    site = meta.get("og:site_name", "") or (str((ld.get("publisher") or {}).get("name", "")) if isinstance(ld.get("publisher"), dict) else "")
    if page_title and site: page_title = re.sub(r"\s*[|\-\u2013\u2014:]\s*" + re.escape(site) + r"\s*$", "", page_title)
    title = _clean_title(next((x for x in titles + [page_title] if x and x.strip()), ""))
    md = _Md(base, title)
    md.walk(el)
    body = "\n\n".join(md.blocks).strip()
    au = ld.get("author")
    if isinstance(au, list): au = au[0] if au else ""
    author = str(au.get("name", "") if isinstance(au, dict) else au or meta.get("author", "") or meta.get("article:author", ""))
    if author.startswith("http"): author = ""
    date = _iso(str(ld.get("datePublished") or "")) or _iso(meta.get("article:published_time", "")) or _iso(meta.get("date", "")) \
        or _iso(meta.get("pubdate", "")) or _iso(meta.get("publish-date", "")) or _iso(meta.get("dc.date", ""))
    if not date:
        tm = next((x for x in el.all("time") + t.root.all("time") if x.a.get("datetime") or _iso(x.text())), None)
        if tm is not None: date = _iso(tm.a.get("datetime") or "") or _iso(tm.text())
    if not date: date = _iso(el.text()[:600])
    if date:   # (a line near the top that only says the date, "October 2024": the date is the article's, not its text)
        bl = body.split("\n\n")
        for k in range(min(3, len(bl))):
            w = re.sub(r"[*_]", "", bl[k]).strip()
            if len(w) <= 40 and _iso(w) and date.startswith(_iso(w)) and not re.sub(r"(?i)\b(?:%s)[a-z]*\.?|\d+|[,.\s]" % "|".join(_A_MONTHS), "", w):
                body = "\n\n".join(bl[:k] + bl[k + 1:])
                break
    words = len(re.sub(r"\]\([^)]*\)", "]", body).split())
    return {"ok": words > 0, "url": base, "title": title, "md": body, "date": date, "author": " ".join(author.split()), "site": site,
            "words": words, "minutes": max(1, round(words / 230)), "error": "" if words else "no article text found on the page", "via": ""}


def _md_article(p: Page) -> Article:
    """A page the search service read (Markdown already) as an Article."""
    md = p["text"].strip()
    title = _clean_title(p["title"])
    m = re.match(r"#\s+(.+)\n+", md)
    if m and (not title or _clean_title(m.group(1)).lower() == title.lower()): title, md = title or _clean_title(m.group(1)), md[m.end():]
    words = len(md.split())
    return {"ok": words > 0, "url": p["url"], "title": title, "md": md, "date": _iso(md[:600]), "author": "", "site": "", "words": words,
            "minutes": max(1, round(words / 230)), "error": "" if words else "the page had no text", "via": p["via"]}


def article(app: App, url: str, done: Callable[[Article], None], root: str = "", paid: Literal["never", "ask", "yes"] = "never",
            html: str = "") -> None:
    """URL's article as Markdown: DONE(article) later, with its title, date, author, length (html_to_md()). Every site
    app reads its articles with this, so they come out the same: give the Markdown to kit.ArticleScreen. ROOT: where
    the article is in the page, for a site where the guess is wrong (see html_to_md). PAID: as read()'s: a site that
    refuses programs read through the search service, if the user says yes ("ask"). HTML: the page's HTML already
    had (a full-text feed's post: Post["html"]): nothing is fetched."""
    if html:
        a = html_to_md(html, url, root)
        done(a)
        return

    def got(p: Page) -> None:
        if not p["ok"] or p["kind"] != "text":
            done({"ok": False, "url": p["url"], "title": "", "md": "", "date": "", "author": "", "site": "", "words": 0, "minutes": 0,
                  "error": p["error"] or "not a page (%s)" % (p["type"] or "unknown"), "via": p["via"]})
            return
        done(_md_article(p) if p["via"] else html_to_md(p["text"], p["url"], root))
    read(app, url, got, html="raw", paid=paid)


# ---- a site's posts: its feed, else its sitemap, else the links on its page ----
_NOT_POSTS = re.compile(r"/(?:tag|tags|category|categories|author|authors|page|search|feed|rss|about|contact|privacy|"
                        r"privacy-policy|terms|subscribe|archive|archives|login|signin|signup|account|cart|shop|wp-content|"
                        r"wp-json|cdn-cgi)(?:/|$)", re.I)


def _xml_text(s: str) -> str:
    s = re.sub(r"(?s)<!\[CDATA\[(.*?)\]\]>", r"\1", s or "")
    return s


def _tag(block: str, *names: str) -> str:
    for n in names:
        m = re.search(r"(?is)<%s\b[^>]*>(.*?)</%s>" % (re.escape(n), re.escape(n)), block)
        if m: return _xml_text(m.group(1)).strip()
    return ""


def _plain_html(s: str) -> str:
    import html as _h
    return " ".join(_h.unescape(re.sub(r"(?s)<[^>]+>", " ", s)).split())


def parse_feed(xml: str, base: str = "") -> "tuple[str, str, list[Post]]":
    """An RSS or Atom feed: (its kind "rss" | "atom" | "", the site's name, its posts in the feed's order). A post
    whose feed entry holds the whole article (more than 1,500 characters of text) carries it in "html"."""
    kind = "atom" if re.search(r"<feed\b", xml[:3000], re.I) else "rss" if re.search(r"<(rss|rdf:RDF)\b", xml[:3000], re.I) else ""
    if not kind: return "", "", []
    head = re.split(r"(?i)<(?:item|entry)\b", xml, 1)[0]
    import html as _h
    site = _plain_html(_h.unescape(_tag(head, "title")) if "<" in _tag(head, "title") else _tag(head, "title"))
    out: list[Post] = []
    for m in re.finditer(r"(?is)<(item|entry)\b.*?</\1>", xml):
        b = m.group(0)
        if kind == "atom":
            lm = re.search(r"""(?is)<link\b(?=[^>]*rel=["']alternate["'])[^>]*href=["']([^"']+)""", b) or \
                re.search(r"""(?is)<link\b(?![^>]*rel=["'](?:self|edit|replies|enclosure)["'])[^>]*href=["']([^"']+)""", b)
            link = lm.group(1) if lm else ""
        else:
            link = _tag(b, "link") or _tag(b, "guid")
        link = urllib.parse.urljoin(base, _h.unescape(link.strip())) if link else ""
        if not link.startswith(("https://", "http://")): continue
        title = _plain_html(_h.unescape(_tag(b, "title")))
        date = _tag(b, "pubDate", "published", "dc:date", "updated")
        iso = _iso(date)
        if not iso and date:
            try:
                import email.utils
                iso = email.utils.parsedate_to_datetime(date).strftime("%Y-%m-%d")
            except (TypeError, ValueError): iso = ""
        full = _tag(b, "content:encoded", "content")
        summ = _tag(b, "description", "summary")
        if full and "&lt;" in full[:200]: full = _h.unescape(full)
        if summ and "&lt;" in summ[:200]: summ = _h.unescape(summ)
        body = full if len(_plain_html(full)) > 1500 else summ if len(_plain_html(summ)) > 1500 else ""
        out.append({"url": link, "title": title, "date": iso, "summary": _plain_html(summ)[:300], "html": body})
    return kind, site, out


def _slug_title(url: str) -> str:
    last = [x for x in urllib.parse.urlsplit(url).path.split("/") if x]
    s = re.sub(r"\.\w{2,5}$", "", last[-1] if last else "")
    s = " ".join(w for w in re.split(r"[-_]+", s) if w)
    return s[:1].upper() + s[1:]


def parse_sitemap(xml: str, site: str) -> "tuple[list[Post], list[str]]":
    """A sitemap: (the posts it lists: the site's pages that look like articles, newest change first, and the sitemaps
    a sitemap index names). A page looks like an article when its address is deeper than the site's home and isn't a
    tag, category, author, about or sign-up page; at the top level only when its last part is a slug of three words
    or more ("/my-first-post")."""
    host = (urllib.parse.urlsplit(site).hostname or "").lower().removeprefix("www.")
    subs = [_xml_text(x).strip() for x in re.findall(r"(?is)<sitemap\b.*?<loc>(.*?)</loc>", xml)]
    out: list[Post] = []
    seen = set()
    for m in re.finditer(r"(?is)<url\b.*?</url>", xml):
        u = _xml_text(_tag(m.group(0), "loc")).strip()
        sp = urllib.parse.urlsplit(u)
        if (sp.hostname or "").lower().removeprefix("www.") != host or u in seen: continue
        parts = [x for x in sp.path.split("/") if x]
        if not parts or _NOT_POSTS.search(sp.path + "/"): continue
        if len(parts) == 1 and parts[0].count("-") < 2: continue
        seen.add(u)
        out.append({"url": u, "title": _slug_title(u), "date": "", "summary": "", "html": "", "_mod": _iso(_tag(m.group(0), "lastmod"))})  # type: ignore[typeddict-unknown-key]
    out.sort(key=lambda p: p.get("_mod", ""), reverse=True)   # (a page's last change, not when it was published: not its date)
    for p in out: p.pop("_mod", None)  # type: ignore[misc]
    return out, subs


def parse_links(html_text: str, base: str) -> "list[Post]":
    """A page's links that look like its site's articles (a list page, a home page): same site, a slug of three words
    or more, words of their own; the first of each address, in the page's order."""
    host = (urllib.parse.urlsplit(base).hostname or "").lower().removeprefix("www.")
    t = _Tree()
    try: t.feed(html_text[:HTML_MAX]); t.close()
    except Exception: pass
    out: list[Post] = []
    seen: dict[str, Post] = {}
    for a in t.root.all("a"):
        try: u = urllib.parse.urljoin(base, a.a.get("href", "")).split("#")[0]
        except ValueError: continue
        sp = urllib.parse.urlsplit(u)
        if (sp.hostname or "").lower().removeprefix("www.") != host or _NOT_POSTS.search(sp.path + "/"): continue
        parts = [x for x in sp.path.split("/") if x]
        words = _clean_title(" ".join(x.text() if isinstance(x, _El) and x.tag != "sup" else x if isinstance(x, str) else "" for x in a.kids))
        if not parts or parts[-1].count("-") < 2 or len(words.split()) < 2: continue
        if u in seen:   # (the same post linked again: its longest words are its title, not a "Read more" or a time)
            if len(words) > len(seen[u]["title"]): seen[u]["title"] = words[:200]
            continue
        seen[u] = {"url": u, "title": words[:200], "date": "", "summary": "", "html": ""}
        out.append(seen[u])
    return out


def posts(app: App, site: str, done: Callable[[Posts], None], most: int = 60) -> None:
    """SITE's articles (a blog's address: its home page, or its feed's): DONE(posts) later. Found the way most sites
    offer them: the feed the page names (RSS or Atom: titles, dates, and often the whole text), else the sitemap
    (robots.txt's, or /sitemap.xml: the pages that look like articles), else the page's own links to them. MOST: how
    many at most. The way they were found is posts["how"]; a site with a list of its own a parser of its own may do
    better (an app gives kit.Library its own find())."""
    site = str(site).strip()
    res: Posts = {"ok": False, "posts": [], "how": "", "site": "", "error": ""}

    def finish(found: "list[Post]", how: str, name: str = "") -> None:
        res["ok"], res["posts"], res["how"], res["site"] = True, found[:most], how, name
        done(res)

    def got_home(p: Page) -> None:
        if not p["ok"]:
            res["error"] = p["error"] or "the site didn't answer"
            done(res)
            return
        text, base = p["text"], p["url"]
        kind, name, items = parse_feed(text, base)
        if kind:
            finish(items, kind, name)
            return
        feeds = re.findall(r"""(?is)<link\b(?=[^>]*rel=["']?alternate)(?=[^>]*type=["']application/(?:rss|atom)\+xml)[^>]*href=["']([^"']+)""", text)
        feeds = [urllib.parse.urljoin(base, f) for f in feeds if "comments" not in f.lower()]
        title = _plain_html(re.search(r"(?is)<title\b[^>]*>(.*?)</title>", text).group(1)) if re.search(r"(?is)<title\b", text) else ""
        links = parse_links(text, base)

        def by_sitemap() -> None:
            root = "%s://%s" % (urllib.parse.urlsplit(base).scheme or "https", urllib.parse.urlsplit(base).netloc)

            def got_robots(r: Page) -> None:
                maps = re.findall(r"(?im)^\s*sitemap:\s*(\S+)", r["text"]) if r["ok"] else []
                try_maps((maps or [root + "/sitemap.xml"])[:2], 0)

            def try_maps(maps: list, depth: int) -> None:
                if not maps:
                    if links: finish(links, "links", title)
                    else:
                        res["error"] = "no feed, sitemap or list of articles found on %s" % base
                        done(res)
                    return

                def got_map(r: Page) -> None:
                    found, subs = parse_sitemap(r["text"], base) if r["ok"] else ([], [])
                    named = {l["url"].rstrip("/"): l["title"] for l in links}
                    for f in found: f["title"] = named.get(f["url"].rstrip("/"), f["title"])   # (the page's words for it, not its slug)
                    if found: finish(found, "sitemap", title)
                    elif subs and depth < 1:
                        pick = sorted(subs, key=lambda s: 0 if re.search(r"post|blog|article|essay|news", s, re.I) else 1)
                        try_maps(pick[:2], depth + 1)
                    else: try_maps(maps[1:], depth)
                read(app, maps[0], got_map, html="raw")
            read(app, root + "/robots.txt", got_robots)

        def try_feed(i: int) -> None:
            if i >= len(feeds): by_sitemap(); return

            def got_feed(r: Page) -> None:
                k, n, its = parse_feed(r["text"], r["url"]) if r["ok"] else ("", "", [])
                if k and its: finish(its, k, n or title)
                else: try_feed(i + 1)
            read(app, feeds[i], got_feed, html="raw")
        try_feed(0)
    read(app, site, got_home, html="raw")


# ---- Wikimedia's pictures: a thumbnail of a standard size, not the original ----
WIKI_WIDTHS = (330, 500, 960, 1280, 1920, 3840)   # the widths Wikimedia makes thumbnails in (https://w.wiki/GHai); another is refused (400)


def wikimedia_thumb(url: str, width: int) -> str:
    """For a Wikimedia picture's ORIGINAL (upload.wikimedia.org/wikipedia/PROJECT/h/hh/NAME, or
    commons.wikimedia.org/wiki/Special:FilePath/NAME): the address of its thumbnail in the smallest standard width
    that is at least WIDTH pixels; "" for any other address. Wikimedia rate-limits programs that fetch originals in
    numbers ("Too many requests … instead use thumbnail images in sizes listed on https://w.wiki/GHai", refusing
    subsequent originals for up to ten minutes) and serves standard-width thumbnails freely. An SVG's thumbnail is a
    PNG, which is how the slate can show one at all."""
    w = next((x for x in WIKI_WIDTHS if x >= width), WIKI_WIDTHS[-1])
    try: u = urllib.parse.urlsplit(url)
    except ValueError: return ""
    host, parts = u.netloc.lower(), u.path.split("/")
    if host == "upload.wikimedia.org" and len(parts) == 6 and parts[1] == "wikipedia" and len(parts[3]) == 1 and len(parts[4]) == 2 and parts[5]:
        name = parts[5]
        ext = name.rsplit(".", 1)[-1].lower()
        if ext not in ("jpg", "jpeg", "png", "gif", "svg"): return ""
        return "https://upload.wikimedia.org/wikipedia/%s/thumb/%s/%s/%s/%dpx-%s%s" % (parts[2], parts[3], parts[4], name, w, name, ".png" if ext == "svg" else "")
    if host.endswith(".wikimedia.org") or host.endswith(".wikipedia.org"):
        for lead in ("/wiki/Special:FilePath/", "/wiki/Special:Redirect/file/"):
            if u.path.startswith(lead) and u.path[len(lead):] and "/" not in u.path[len(lead):]:
                if u.path.rsplit(".", 1)[-1].lower() not in ("jpg", "jpeg", "png", "gif", "svg"): return ""
                return "https://%s%s?width=%d" % (u.netloc, u.path, w)
    return ""


# ---- a file, kept ----
def keep(app: App, url: str, dst: str, done: Callable[[Kept], None], box: "tuple[int, int] | None" = None, quality: int = 80) -> None:
    """Fetch URL into DST (a path in app.data); DONE(kept) later. A picture (JPEG, PNG, GIF) is decoded by rossini in
    a process of its own, made grey, shrunk to fit BOX (pixels; None: 2048 x 2048) and written as a JPEG, whatever
    DST is called: the server's bytes are not kept. A text or data file (UTF-8: JSON, CSV, plain text, SVG) is kept as
    it came, 2 MB at most. Anything else is refused. A server that answers "too many requests" (429: a catalogue
    asked for many files at once) or "busy" (503) is asked again after a wait, four times at most; one that says to
    wait more than a minute is not waited for. A Wikimedia original is fetched as its thumbnail of a standard size
    (wikimedia_thumb: what Wikimedia asks of programs), the original only if that fails."""
    url, raw = str(url).strip(), dst + ".raw"
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    tries = [0]
    thumb = wikimedia_thumb(url, (box or (2048, 2048))[0])
    asked = [thumb or url]

    def fail(why: str) -> None:
        for p in (raw,):
            try: os.unlink(p)
            except OSError: pass
        done({"ok": False, "error": why, "url": url})

    def ask() -> None:
        app.https(asked[0], got, save=raw, timeout=90, max_bytes=PICTURE_MAX, public=True, want=["Retry-After"])

    def got(r: Response) -> None:
        long_wait = 0.0
        if r.status in (429, 503):
            try: said = float(r.headers.get("retry-after", ""))
            except ValueError: said = 0.0
            if said > 60: long_wait = said   # (ten minutes: not waited for)
            elif tries[0] < len(WAITS):
                wait = max(1.0, said) if said else WAITS[tries[0]]
                tries[0] += 1
                log("web: %s says %d: asked again in %.0f s (try %d)" % (urllib.parse.urlsplit(asked[0]).netloc, r.status, wait, tries[0] + 1))
                app.after(wait, ask)
                return
        if not r.ok and asked[0] != url and r.status in (400, 404):   # (no thumbnail of it in that size: the original, once)
            asked[0] = url
            ask()
            return
        if not r.ok:
            fail(_why(r) + ((" (the server says too many requests%s: fetch fewer at once, or another copy of it)"
                             % (", and to wait %d minutes" % round(long_wait / 60) if long_wait else "")) if r.status == 429 else ""))
            return
        try:
            with open(raw, "rb") as f: head = f.read(2000)
            size = os.path.getsize(raw)
        except OSError as e: fail(str(e)); return
        kind = sniff(head)
        if kind in ("jpeg", "png", "gif"):
            def shrunk(v: "Shrunk | None", err: str) -> None:
                if v is None: fail(err); return
                try: os.unlink(raw)
                except OSError: pass
                done({"ok": True, "kind": "picture", "url": r.url or url, "bytes": v["bytes"], "w": v["w"], "h": v["h"], "from_w": v["from_w"], "from_h": v["from_h"]})
            w, h = box or (2048, 2048)
            app.image_shrink(raw, dst, max(1, min(int(w), 4096)), max(1, min(int(h), 4096)), shrunk, quality)
            return
        if kind == "webp": fail("It is a WebP picture, which the slate can't read: find a JPEG or PNG of it"); return
        if kind in ("pdf", "zip") or b"\0" in head: fail("Not a picture or a text file (%s): not kept" % (kind or r.type or "binary data")); return
        if size > TEXT_FILE_MAX: fail("A text file of %d KB: 2 MB at most is kept" % (size // 1024)); return
        try:
            with open(raw, "rb") as f: f.read().decode("utf-8")
        except (OSError, UnicodeDecodeError): fail("Not a picture, and not text the slate can read (UTF-8): not kept"); return
        os.replace(raw, dst)
        done({"ok": True, "kind": "text", "url": r.url or url, "bytes": size})
    ask()


# ---- several pictures on one sheet (for a model that can see) ----
_DIGITS = {"0": "111101101101111", "1": "010110010010111", "2": "111001111100111", "3": "111001111001111", "4": "101101111001001",
           "5": "111100111001111", "6": "111100111101111", "7": "111001010010010", "8": "111101111101111", "9": "111101111001111"}


def _pgm(path: str) -> "tuple[int, int, bytes] | None":
    """A binary PGM as image_shrink writes it: (w, h, its pixels)."""
    try:
        with open(path, "rb") as f: b = f.read()
        m = re.match(rb"P5\s+(\d+)\s+(\d+)\s+255\s", b)
        if not m: return None
        w, h = int(m.group(1)), int(m.group(2))
        px = b[m.end():m.end() + w * h]
        return (w, h, px) if len(px) == w * h else None
    except OSError: return None


def sheet(app: App, pictures: list[str], dst: str, done: Callable[[str], None], cell: tuple[int, int] = (116, 150), cols: int = 8, first: int = 1) -> None:
    """PICTURES (files in app.data) as one picture, DST (a JPEG in app.data): small copies in rows of COLS, each
    numbered from FIRST in its top left corner, in the order given. DONE(dst) later, or DONE("") if none could be
    read. For showing a model many pictures at the price of one."""
    cw, ch = cell
    tmp, thumbs = dst + ".t%d.pgm", {}
    left = [len(pictures)]

    def compose() -> None:
        gap, n = 8, len(pictures)
        rows = (n + cols - 1) // cols
        W, H = min(n, cols) * (cw + gap) + gap, rows * (ch + gap) + gap
        canvas = bytearray(b"\xff" * (W * H))
        for i in range(n):
            x0, y0 = gap + (i % cols) * (cw + gap), gap + (i // cols) * (ch + gap)
            t = thumbs.get(i)
            if t:
                w, h, px = t
                ox, oy = x0 + (cw - w) // 2, y0 + (ch - h) // 2
                for y in range(h): canvas[(oy + y) * W + ox:(oy + y) * W + ox + w] = px[y * w:(y + 1) * w]
            else:
                for y in range(ch): canvas[(y0 + y) * W + x0:(y0 + y) * W + x0 + cw] = b"\xd0" * cw   # (not read: a grey cell)
            label, s = str(first + i), 3   # (its number: black digits on a white tab, 3 x 5 dots, 3 pixels a dot)
            lw = len(label) * 4 * s + s
            for y in range(7 * s): canvas[(y0 + y) * W + x0:(y0 + y) * W + x0 + lw] = b"\xff" * lw
            for k, c in enumerate(label):
                for j, bit in enumerate(_DIGITS[c]):
                    if bit == "1":
                        gx, gy = x0 + s + k * 4 * s + (j % 3) * s, y0 + s + (j // 3) * s
                        for y in range(s): canvas[(gy + y) * W + gx:(gy + y) * W + gx + s] = b"\x00" * s
        for i in range(n):
            try: os.unlink(tmp % i)
            except OSError: pass
        if not thumbs: done(""); return
        whole = dst + ".pgm"
        with open(whole, "wb") as f: f.write(b"P5\n%d %d\n255\n" % (W, H) + bytes(canvas))

        def made(v: "Shrunk | None", err: str) -> None:
            try: os.unlink(whole)
            except OSError: pass
            if v is None: log("web: sheet: %s" % err)
            done(dst if v else "")
        app.image_shrink(whole, dst, min(W, 4096), min(H, 4096), made, 70)

    def one(i: int) -> None:
        def got(v: "Shrunk | None", err: str) -> None:
            t = _pgm(tmp % i) if v else None
            if t: thumbs[i] = t
            left[0] -= 1
            if i + 3 < len(pictures): one(i + 3)   # (three at a time)
            if left[0] == 0: compose()
        app.image_shrink(pictures[i], tmp % i, cw, ch, got)
    if not pictures: done(""); return
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    for i in range(min(3, len(pictures))): one(i)
