"""
pyapps/papers — Papers: arXiv paper browser (followed topics, Atom feed, saved list, full HTML papers in Books via
paper-ingest, Blank Slate chats about papers) + Files tab (LocalSend PDF/photo upload & ABVStudio GLM-OCR reader).
Sandboxed Python port replacing src/apps/app_papers.c, papers_files.c, and papers_topics.c.
"""
from __future__ import annotations

import os
import re
import time
import urllib.parse
import xml.etree.ElementTree as ET
from datetime import datetime
from typing import Any

from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, LEFT, CENTRE, RIGHT,
    BLACK, DARK, GRAY, LIGHT, WHITE,
    DW, DH, MARGIN, HEADER_H, HOT_BACK, HOT_PREV, HOT_NEXT,
    RD_FAST, RD_FULL, PG_POP, pager_event,
)
from topics import TopicsStore, ChooseTopicsScreen, SettingsScreen, cat_name
from files import FilesStore

PER_FETCH = 40
STALE_S = 20 * 60
UA = "CyberSlatePapers/1.0 (personal e-reader)"
BAR_H = 58.0
STATUS_H = 40.0
LIST_Y = HEADER_H + BAR_H + STATUS_H
PAGER_Y = DH - 70.0
GUT = 22.0
T_PT = 10.5
A_PT = 8.5
M_PT = 8.0
ROW_W = DW - 2 * MARGIN - GUT

ATOM_NS = "{http://www.w3.org/2005/Atom}"
ARXIV_NS = "{http://arxiv.org/schemas/atom}"
OS_NS = "{http://a9.com/-/spec/opensearch/1.1/}"


def _clean_ws(s: str) -> str:
    return re.sub(r"\s+", " ", (s or "").strip())


_TEX_SYM = {
    "alpha": "\u03b1", "beta": "\u03b2", "gamma": "\u03b3", "delta": "\u03b4", "epsilon": "\u03b5",
    "theta": "\u03b8", "lambda": "\u03bb", "mu": "\u03bc", "pi": "\u03c0", "sigma": "\u03c3",
    "omega": "\u03c9", "Delta": "\u0394", "Sigma": "\u03a3", "Omega": "\u03a9", "times": "\u00d7",
    "cdot": "\u00b7", "pm": "\u00b1", "le": "\u2264", "leq": "\u2264", "ge": "\u2265", "geq": "\u2265",
    "neq": "\u2260", "approx": "\u2248", "infty": "\u221e", "to": "\u2192", "rightarrow": "\u2192",
}


def _plain_tex(s: str) -> str:
    s = _clean_ws(s).replace("$", "")
    s = re.sub(r"\\([A-Za-z]+)", lambda m: _TEX_SYM.get(m.group(1), m.group(1)), s)
    return s.replace("{", "").replace("}", "")


def _parse_iso(s: str) -> int:
    if not s:
        return 0
    try:
        return int(datetime.strptime(s[:19], "%Y-%m-%dT%H:%M:%S").timestamp())
    except ValueError:
        return 0


def _ago(ts: int) -> str:
    if ts <= 0:
        return ""
    d = max(0, int(time.time()) - ts)
    if d < 3600:
        return "%dm ago" % max(1, d // 60)
    if d < 86400:
        return "%dh ago" % (d // 3600)
    if d < 14 * 86400:
        return "%dd ago" % (d // 86400)
    return datetime.fromtimestamp(ts).strftime("%b %e").replace("  ", " ")


def _past_when(ts: int) -> str:
    if ts <= 0:
        return ""
    a, b = datetime.fromtimestamp(ts), datetime.now()
    days = (b.date() - a.date()).days
    hr = a.strftime("%I:%M %p").lstrip("0")
    if days == 0: return "Today %s" % hr
    if days == 1: return "Yesterday %s" % hr
    return a.strftime("%b %e").replace("  ", " ")


def _parse_atom(xml_text: str) -> tuple[int, list[dict[str, Any]]]:
    try:
        root = ET.fromstring(xml_text)
    except ET.ParseError:
        return 0, []
    tot_el = root.find(OS_NS + "totalResults")
    total = int(tot_el.text) if (tot_el is not None and tot_el.text and tot_el.text.strip().isdigit()) else 0
    out: list[dict[str, Any]] = []
    for ent in root.findall(ATOM_NS + "entry"):
        raw_id = (ent.findtext(ATOM_NS + "id") or "").strip()
        aid = raw_id.rsplit("/abs/", 1)[-1] if "/abs/" in raw_id else raw_id.rsplit("/", 1)[-1]
        if not aid:
            continue
        title = _clean_ws(ent.findtext(ATOM_NS + "title") or "")
        abstract = _clean_ws(ent.findtext(ATOM_NS + "summary") or "")
        pub = (ent.findtext(ATOM_NS + "published") or "").strip()
        upd = (ent.findtext(ATOM_NS + "updated") or "").strip()
        when = _parse_iso(pub or upd)
        authors = [a.findtext(ATOM_NS + "name") or "" for a in ent.findall(ATOM_NS + "author")]
        authors = [_clean_ws(x) for x in authors if _clean_ws(x)]
        if len(authors) > 4:
            auth_s = ", ".join(authors[:3]) + " et al."
        else:
            auth_s = ", ".join(authors)
        cats = []
        for c in ent.findall(ATOM_NS + "category"):
            term = (c.attrib.get("term") or "").strip()
            if term and term not in cats:
                cats.append(term)
        pc = ent.find(ARXIV_NS + "primary_category")
        primary = (pc.attrib.get("term") if pc is not None else "") or (cats[0] if cats else "")
        comment = _clean_ws(ent.findtext(ARXIV_NS + "comment") or "")
        out.append({
            "id": aid, "title": title, "ptitle": _plain_tex(title), "authors": auth_s,
            "abstract": abstract, "comment": comment, "primary": primary,
            "cats": " ".join(cats), "pub": pub[:10], "when": when,
            "saved": False, "isnew": False,
        })
    return total, out


class PapersApp(App):
    def __init__(self):
        super().__init__("papers", PapersScreen)
        self.topics_store = TopicsStore(self)
        self.files_store = FilesStore(self)
        self.tab = 0              # 0 = arXiv, 1 = Files
        self.topics: list[tuple[str, str, str]] = []   # [(key, name, query), ...]
        self.topics_rev = -1
        self.topic_i = 0
        self.papers: list[dict[str, Any]] = []
        self.total = 0
        self.pages_cached = 0
        self.list_time = 0.0
        self.fetching = 0
        self.fetch_failed = False
        self.saved_ids: set[str] = set()
        self.seen_before: dict[str, int] = {}
        self.html_known: dict[str, int] = {}
        self.info_cache: dict[str, dict[str, Any]] = {}
        self.busy_id = ""
        self.busy_what = ""

    def p(self, *parts: str) -> str:
        return os.path.join(self.data, *parts)

    def is_online(self) -> bool:
        st, on, _ = self.wifi()
        return bool(on or st == 2)

    def arxiv_base(self) -> str:
        return (os.environ.get("CYBERSLATE_ARXIV_URL") or "https://export.arxiv.org").rstrip("/")

    def arxiv_html_base(self) -> str:
        return (os.environ.get("CYBERSLATE_ARXIV_HTML_URL") or "https://arxiv.org/html").rstrip("/")

    def build_topics(self) -> None:
        fol = self.topics_store.followed()
        all_q = "+OR+".join("cat:" + c for c in fol)
        self.topics = [("all", "All my topics", all_q)]
        for c in fol:
            self.topics.append((c, cat_name(c), "cat:" + c))
        self.topics.append(("saved", "Saved", ""))
        self.topics_rev = self.topics_store.rev
        if self.topic_i >= len(self.topics):
            self.topic_i = 0

    def cur_topic(self) -> tuple[str, str, str]:
        if self.topics_rev != self.topics_store.rev or not self.topics:
            self.build_topics()
        return self.topics[self.topic_i]

    def load_html_known(self) -> None:
        self.html_known = {}
        for p in (self.p("cache", "html.tsv"),):
            try:
                with open(p, encoding="utf-8") as f:
                    for line in f:
                        parts = line.strip().split("\t")
                        if len(parts) >= 2 and parts[1] in ("0", "1"):
                            self.html_known[parts[0]] = int(parts[1])
            except OSError:
                pass

    def save_html_known(self) -> None:
        os.makedirs(self.p("cache"), exist_ok=True)
        tmp = self.p("cache", "html.tsv.tmp")
        with open(tmp, "w", encoding="utf-8") as f:
            for k, v in self.html_known.items():
                f.write("%s\t%d\n" % (k, v))
        os.replace(tmp, self.p("cache", "html.tsv"))

    def load_saved(self) -> list[dict[str, Any]]:
        rows: list[dict[str, Any]] = []
        self.saved_ids = set()
        try:
            with open(self.p("saved.tsv"), encoding="utf-8") as f:
                for line in f:
                    c = line.rstrip("\n").split("\t")
                    if len(c) < 9 or not c[0]:
                        continue
                    self.saved_ids.add(c[0])
                    rows.append({
                        "id": c[0], "when": int(c[1]) if c[1].isdigit() else 0, "pub": c[2],
                        "primary": c[3], "cats": c[4], "title": c[5], "ptitle": _plain_tex(c[5]),
                        "authors": c[6], "comment": c[7], "abstract": c[8],
                        "saved": True, "isnew": False,
                    })
        except OSError:
            pass
        return rows

    def toggle_save(self, paper: dict[str, Any]) -> None:
        rows = self.load_saved()
        pid = paper["id"]
        if pid in self.saved_ids:
            rows = [r for r in rows if r["id"] != pid]
            paper["saved"] = False
        else:
            entry = dict(paper)
            entry["when"] = int(time.time())
            entry["saved"] = True
            rows.insert(0, entry)
            paper["saved"] = True
        tmp = self.p("saved.tsv.tmp")
        with open(tmp, "w", encoding="utf-8") as f:
            for r in rows:
                cols = [r["id"], str(r.get("when", 0)), r.get("pub", ""), r.get("primary", ""),
                        r.get("cats", ""), r.get("title", ""), r.get("authors", ""),
                        r.get("comment", ""), r.get("abstract", "")]
                f.write("\t".join(x.replace("\t", " ").replace("\n", " ") for x in cols) + "\n")
        os.replace(tmp, self.p("saved.tsv"))
        self.saved_ids = {r["id"] for r in rows}
        for p in self.papers:
            if p["id"] == pid:
                p["saved"] = paper["saved"]

    def load_seen(self) -> None:
        self.seen_before = {}
        try:
            with open(self.p("seen"), encoding="utf-8") as f:
                for line in f:
                    parts = line.strip().split()
                    if len(parts) == 2 and parts[1].isdigit():
                        self.seen_before[parts[0]] = int(parts[1])
        except OSError:
            pass

    def save_seen(self, key: str, ts: int) -> None:
        if ts <= self.seen_before.get(key, 0):
            return
        self.seen_before[key] = ts
        tmp = self.p("seen.tmp")
        with open(tmp, "w", encoding="utf-8") as f:
            for k, v in self.seen_before.items():
                f.write("%s %d\n" % (k, v))
        os.replace(tmp, self.p("seen"))

    def load_topic(self) -> None:
        key, _, _ = self.cur_topic()
        self.load_html_known()
        saved_rows = self.load_saved()
        self.load_seen()
        if key == "saved":
            self.papers = saved_rows
            self.total = len(saved_rows)
            self.pages_cached = 1
            self.list_time = time.time()
            self._refresh_info_for(self.papers[:40])
            return
        cdir = self.p("cache")
        os.makedirs(cdir, exist_ok=True)
        self.papers = []
        self.pages_cached = 0
        self.total = 0
        self.list_time = 0.0
        seen_ids: set[str] = set()
        prev_seen = self.seen_before.get(key, 0)
        for pg in range(100):
            fp = os.path.join(cdir, "%s.%d.xml" % (key, pg))
            if not os.path.isfile(fp):
                break
            if pg == 0:
                self.list_time = os.path.getmtime(fp)
            try:
                with open(fp, encoding="utf-8", errors="replace") as f:
                    tot, ents = _parse_atom(f.read())
            except OSError:
                break
            if tot > self.total:
                self.total = tot
            for e in ents:
                if e["id"] in seen_ids:
                    continue
                seen_ids.add(e["id"])
                e["saved"] = e["id"] in self.saved_ids
                e["isnew"] = bool(prev_seen and e["when"] > prev_seen)
                self.papers.append(e)
            self.pages_cached = pg + 1
        if self.papers and self.papers[0]["when"] > 0:
            self.save_seen(key, self.papers[0]["when"])
        self._refresh_info_for(self.papers[:40])

    def _refresh_info_for(self, items: list[dict[str, Any]]) -> None:
        ids = [p["id"] for p in items if p.get("id")]
        if not ids:
            return
        info = self.paper_info(ids)
        for k, v in info.items():
            self.info_cache[k] = v

    def paper_html_state(self, pid: str) -> int:
        ic = self.info_cache.get(pid)
        if ic and ic.get("html", -1) >= 0:
            return int(ic["html"])
        return self.html_known.get(pid, -1)

    def paper_opened(self, pid: str) -> bool:
        ic = self.info_cache.get(pid)
        return bool(ic and ic.get("opened"))

    def fetch_page(self, pg: int, force: bool = False) -> None:
        key, _, query = self.cur_topic()
        if not query or self.fetching or not self.is_online():
            return
        if pg == 0 and not force and self.list_time and (time.time() - self.list_time) < STALE_S:
            return
        self.fetching = pg + 1
        self.fetch_failed = False
        url = "%s/api/query?search_query=%s&sortBy=submittedDate&sortOrder=descending&start=%d&max_results=%d" % (
            self.arxiv_base(), query, pg * PER_FETCH, PER_FETCH,
        )
        cdir = self.p("cache")
        os.makedirs(cdir, exist_ok=True)
        dst = os.path.join(cdir, "%s.%d.xml" % (key, pg))
        req_rev = self.topics_rev

        def got(r):
            self.fetching = 0
            if req_rev != self.topics_rev and key == "all":
                return
            if r.ok and "<entry" in r.text:
                tmp = dst + ".tmp"
                with open(tmp, "wb") as f:
                    f.write(r.data)
                os.replace(tmp, dst)
                if pg == 0:
                    # drop stale subsequent pages when page 0 refreshes
                    for k in range(1, 100):
                        op = os.path.join(cdir, "%s.%d.xml" % (key, k))
                        if os.path.exists(op):
                            try: os.unlink(op)
                            except OSError: pass
                        else:
                            break
                self.wifi_do("note_online")
                self.load_topic()
            else:
                self.fetch_failed = True
                if r.status == 0:
                    self.wifi_do("check_soon")
            if self.visible:
                self.redraw(RD_FAST)

        self.https(url, got, headers={"User-Agent": UA}, timeout=30)


class PapersScreen(Screen):
    name = "papers"
    HOT_REFRESH = 1
    HOT_BAR = 2
    HOT_PTAB0 = 20
    HOT_ROW0 = 100

    def __init__(self, app: PapersApp):
        super().__init__(app)
        self.page = 0
        self.pstarts: list[int] = [0]

    def enter(self) -> None:
        a = self.app
        env_tab = os.environ.get("CYBERSLATE_PAPERS_TAB")
        if env_tab in ("0", "1"):
            a.tab = int(env_tab)
        a.build_topics()
        saved_t = ""
        try: saved_t = open(a.p("topic"), encoding="utf-8").read().strip()
        except OSError: pass
        if saved_t:
            for i, (k, _, _) in enumerate(a.topics):
                if k == saved_t:
                    a.topic_i = i
                    break
        a.load_topic()
        self.page = 0
        a.fetch_page(0, force=False)
        a.files_store.enter()

    def resume(self) -> None:
        a = self.app
        if a.topics_rev != a.topics_store.rev:
            old_key = a.topics[a.topic_i][0] if a.topic_i < len(a.topics) else "all"
            a.build_topics()
            a.topic_i = next((i for i, (k, _, _) in enumerate(a.topics) if k == old_key), 0)
            a.load_topic()
            self.page = 0
            a.fetch_page(0, force=True)
        else:
            a.load_topic()

    def _row_h(self, p: dict[str, Any]) -> float:
        a = self.app
        tl = min(2, max(1, a.text_lines(SEMI, T_PT, ROW_W, p["ptitle"])))
        return 10.0 + tl * a.line_h(SEMI, T_PT) + 4.0 + a.line_h(SANS, A_PT) + 2.0 + a.line_h(SANS, M_PT) + 12.0

    def _paginate(self) -> None:
        self.pstarts = [0]
        if not self.app.papers:
            return
        y = LIST_Y
        for i, p in enumerate(self.app.papers):
            h = self._row_h(p)
            if y > LIST_Y and y + h > PAGER_Y - 4.0:
                self.pstarts.append(i)
                y = LIST_Y
            y += h

    def _total_pages(self) -> int:
        npg = len(self.pstarts) if self.app.papers else 1
        key, _, _ = self.app.cur_topic()
        more = (key != "saved" and self.app.papers and
                (self.app.total == 0 or len(self.app.papers) < self.app.total))
        return npg + (1 if more else 0)

    def _draw_bar(self, d: Draw) -> None:
        a = self.app
        by = HEADER_H + 8.0
        bh = BAR_H - 14.0
        # Segmented arXiv | Files pill on left
        sw = 228.0
        d.round_rect(MARGIN, by, sw, bh, bh / 2.0, WHITE)
        d.round_frame(MARGIN, by, sw, bh, bh / 2.0, 2.0, BLACK)
        for k, lbl in enumerate(("arXiv", "Files")):
            sx = MARGIN + k * (sw / 2.0)
            if k == a.tab:
                d.round_rect(sx + 3, by + 3, sw / 2.0 - 6, bh - 6, (bh - 6) / 2.0, BLACK)
            d.text_box(SEMI, 9.8, sx, by, sw / 2.0, bh, CENTRE, WHITE if k == a.tab else BLACK, lbl)
            d.hot_shape(self.HOT_PTAB0 + k, sx, by - 4, sw / 2.0, bh + 8,
                        sx + 3, by + 3, sw / 2.0 - 6, bh - 6, (bh - 6) / 2.0)

        if a.tab == 0:
            _, tname, _ = a.cur_topic()
            lbl = tname + " \u25be"
            bx = MARGIN + sw + 18.0
            bw = DW - MARGIN - bx
            tw = min(bw, a.text_w(SEMI, 10.5, lbl) + 34.0)
            px = DW - MARGIN - tw
            d.round_frame(px, by + 2, tw, bh - 4, (bh - 4) / 2.0, 1.8, BLACK)
            d.text_box(SEMI, 10.5, px, by + 2, tw, bh - 4, CENTRE, BLACK, a.fit_text(lbl, SEMI, 10.5, tw - 16))
            d.hot_shape(self.HOT_BAR, px - 6, by - 4, tw + 12, bh + 8, px, by + 2, tw, bh - 4, (bh - 4) / 2.0)
        d.hline(0, DW, HEADER_H + BAR_H, 1.2, LIGHT)

    def _draw_status(self, d: Draw) -> None:
        a = self.app
        key, _, _ = a.cur_topic()
        if key == "saved":
            txt = "%d saved paper%s" % (len(a.papers), "" if len(a.papers) == 1 else "s")
        elif a.fetching:
            txt = "Fetching from arXiv\u2026"
        elif a.fetch_failed and not a.papers:
            txt = "Couldn't reach arXiv"
        elif a.papers:
            txt = "%d papers" % len(a.papers)
            if a.list_time:
                txt += " \u00b7 updated " + _ago(int(a.list_time))
        else:
            txt = "Waiting for Wi-Fi" if not a.is_online() else ""
        d.text_box(SANS, 8.6, MARGIN, HEADER_H + BAR_H, DW - 2 * MARGIN, STATUS_H, LEFT, DARK, txt)

    def _draw_row(self, d: Draw, p: dict[str, Any], y: float, h: float, hid: int) -> None:
        a = self.app
        x = MARGIN + GUT
        if p.get("isnew"):
            d.disc(MARGIN + 8.0, y + 22.0, 5.0, BLACK)
        opened = a.paper_opened(p["id"])
        tf = SANS if opened else SEMI
        ty = d.text_wrap(tf, T_PT, x, y + 10.0, ROW_W, 2, 0, LEFT, BLACK, p["ptitle"]) + 4.0
        d.text_box(SANS, A_PT, x, ty, ROW_W, a.line_h(SANS, A_PT) + 2, LEFT, DARK,
                   a.fit_text(p["authors"], SANS, A_PT, ROW_W))
        ty += a.line_h(SANS, A_PT) + 2.0
        hs = a.paper_html_state(p["id"])
        parts = [p["primary"]]
        if hs >= 0:
            parts.append("HTML" if hs else "PDF")
        ag = _ago(p["when"])
        if ag:
            parts.append(ag)
        d.text_box(SANS, M_PT, x, ty, ROW_W - 40, a.line_h(SANS, M_PT) + 2, LEFT, GRAY, " \u00b7 ".join(parts))
        key, _, _ = a.cur_topic()
        if p.get("saved") and key != "saved":
            d.text_box(SANS, 11, x + ROW_W - 40, ty - 4, 40, a.line_h(SANS, M_PT) + 6, RIGHT, BLACK, "\u2605")
        d.hline(MARGIN, DW - MARGIN, y + h - 1.0, 1.0, LIGHT)
        d.hot(hid, MARGIN - 10, y + 4, DW - 2 * MARGIN + 20, h - 8, 10)

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        if a.tab == 1:
            d.header("Papers", "Syncing\u2026" if a.files_store.syncing else "Refresh", self.HOT_REFRESH)
            self._draw_bar(d)
            a.files_store.draw_status(d, HEADER_H + BAR_H, STATUS_H)
            a.files_store.draw_body(d, LIST_Y, PAGER_Y)
            return
        key, _, _ = a.cur_topic()
        d.header("Papers", None if key == "saved" else "Refresh", self.HOT_REFRESH)
        self._draw_bar(d)
        self._draw_status(d)
        self._paginate()
        npg = len(self.pstarts) if a.papers else 0
        tp = self._total_pages()
        if self.page >= tp:
            self.page = max(0, tp - 1)
        if self.page < npg and a.papers:
            y = LIST_Y
            i0 = self.pstarts[self.page]
            i1 = self.pstarts[self.page + 1] if self.page + 1 < npg else len(a.papers)
            for idx in range(i0, i1):
                h = self._row_h(a.papers[idx])
                self._draw_row(d, a.papers[idx], y, h, self.HOT_ROW0 + idx - i0)
                y += h
        elif self.page >= npg and a.papers:
            d.text_box(SANS, 11, MARGIN, 400, DW - 2 * MARGIN, 60, CENTRE, DARK,
                       "Loading more\u2026" if a.fetching else "Couldn't reach arXiv." if a.fetch_failed else "More papers load when Wi-Fi is connected.")
        else:
            hd = ("No saved papers yet" if key == "saved"
                  else "Getting the newest papers\u2026" if a.fetching else "No papers yet")
            bd = ("Open a paper and tap Save: it's kept here, and its chat with the Agent too." if key == "saved"
                  else "From arXiv, a few seconds." if a.fetching else "They come from arXiv as soon as Wi-Fi is connected.")
            d.text_box(SEMI, 13, MARGIN, 340, DW - 2 * MARGIN, 60, CENTRE, BLACK, hd)
            d.text_wrap(SANS, 10, MARGIN + 50, 410, DW - 2 * MARGIN - 100, 0, 0, CENTRE, DARK, bd)
        d.pager(PAGER_Y, self.page, tp)
        d.dock_pages(self.page, tp)

    def _go_page(self, delta: int) -> None:
        a = self.app
        tp = self._total_pages()
        np = max(0, min(tp - 1, self.page + delta))
        if np == self.page and not (np >= len(self.pstarts) and not a.fetching):
            return
        self.page = np
        if self.page >= len(self.pstarts):
            a.fetch_page(a.pages_cached, force=True)
        a.redraw(RD_FAST)

    def event(self, e: Ev) -> None:
        a = self.app
        if e.type == "tap" and e.hot in (self.HOT_PTAB0, self.HOT_PTAB0 + 1):
            nt = e.hot - self.HOT_PTAB0
            if nt != a.tab:
                a.tab = nt
                if nt == 1:
                    a.files_store.refresh()
                a.redraw(RD_FAST)
            return
        if a.tab == 1:
            if e.type == "tap" and e.hot == HOT_BACK:
                a.pop()
                return
            if e.type == "tap" and e.hot == self.HOT_REFRESH:
                a.files_store.refresh()
                a.redraw(RD_FAST)
                return
            a.files_store.event(e)
            return
        if e.type == "swipe":
            self._go_page(1 if e.dir in ("l", "u") else -1)
            return
        if e.type == "key":
            self._go_page(-1 if e.key == "pageup" else 1)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            a.pop()
        elif e.hot == self.HOT_REFRESH:
            a.fetch_failed = False
            a.fetch_page(0, force=True)
            a.redraw(RD_FAST)
        elif e.hot == self.HOT_BAR:
            a.backdrop()
            a.push(TopicsMenuScreen)
        elif e.hot in (HOT_PREV, HOT_NEXT):
            self._go_page(-1 if e.hot == HOT_PREV else 1)
        elif e.hot >= self.HOT_ROW0 and self.page < len(self.pstarts):
            idx = self.pstarts[self.page] + (e.hot - self.HOT_ROW0)
            if 0 <= idx < len(a.papers):
                a.push(PaperScreen, dict(a.papers[idx]))


class TopicsMenuScreen(Screen):
    name = "papers_topics"
    HOT_T0 = 200
    HOT_CHOOSE = 299

    def draw(self, d: Draw) -> None:
        a = self.app
        d.backdrop()
        n = len(a.topics) + 1
        row_h = min(56.0, max(36.0, (DH - HEADER_H - 120.0) / max(1, n)))
        w = 460.0
        h = n * row_h + 24.0
        x = DW - MARGIN - w
        y = HEADER_H + BAR_H + 6.0
        d.round_rect(x, y, w, h, 20, WHITE)
        d.round_frame(x, y, w, h, 20, 2.5, BLACK)
        ry = y + 12.0
        for i, (_, tname, _) in enumerate(a.topics):
            on = (i == a.topic_i)
            d.text_box(BOLD if on else SANS, 10.0 if row_h >= 46 else 8.8, x + 22, ry, w - 64, row_h, LEFT, BLACK,
                       a.fit_text(tname, BOLD if on else SANS, 10.0 if row_h >= 46 else 8.8, w - 64))
            if on:
                d.disc(x + w - 28, ry + row_h / 2.0, 6.0, BLACK)
            d.hline(x + 16, x + w - 16, ry + row_h - 1, 1.0, LIGHT)
            d.hot(self.HOT_T0 + i, x + 4, ry, w - 8, row_h, 8)
            ry += row_h
        d.text_box(SEMI, 10.0, x + 22, ry, w - 44, row_h, LEFT, DARK, "Choose topics \u203a")
        d.hot(self.HOT_CHOOSE, x + 4, ry, w - 8, row_h, 8)

    def event(self, e: Ev) -> None:
        a = self.app
        if e.type != "tap":
            return
        if e.hot == self.HOT_CHOOSE:
            a.pop()
            a.push(ChooseTopicsScreen)
            return
        i = e.hot - self.HOT_T0
        if 0 <= i < len(a.topics):
            a.topic_i = i
            key = a.topics[i][0]
            try:
                with open(a.p("topic"), "w", encoding="utf-8") as f:
                    f.write(key + "\n")
            except OSError:
                pass
            a.load_topic()
            a.fetch_page(0, force=False)
            a.pop()
            a.redraw(RD_FAST)
            return
        a.pop()


class PaperScreen(Screen):
    name = "paper"
    HOT_SAVE, HOT_READ, HOT_CHAT, HOT_HISTORY = 1, 2, 3, 4

    def __init__(self, app: PapersApp, paper: dict[str, Any]):
        super().__init__(app)
        self.p = paper
        self.apage = 0
        self.cuts: list[float] = [0.0, 1e7]
        self.chats: list[dict[str, Any]] = []
        self.msg = ""
        self.abs_top = HEADER_H + 170.0

    def enter(self) -> None:
        self.apage = 0
        self.msg = "Downloading the paper from arXiv\u2026" if self.app.busy_id == self.p["id"] else ""
        self._load_chats()
        self._layout()

    def resume(self) -> None:
        self.msg = ""
        self._load_chats()
        self._layout()

    def _load_chats(self) -> None:
        info = self.app.paper_info([self.p["id"]]).get(self.p["id"], {})
        if info:
            self.app.info_cache[self.p["id"]] = info
        self.chats = list(info.get("chats") or [])

    def _layout(self) -> None:
        a = self.app
        y = HEADER_H + 16.0
        tl = min(3, max(1, a.text_lines(BOLD, 13.0, DW - 2 * MARGIN, self.p["ptitle"])))
        y += tl * a.line_h(BOLD, 13.0) + 8.0
        al = min(2, max(1, a.text_lines(SANS, 9.5, DW - 2 * MARGIN, self.p["authors"])))
        y += al * a.line_h(SANS, 9.5) + 6.0
        y += a.line_h(SANS, 8.5) + 14.0
        self.abs_top = y
        abs_bot = DH - 142.0
        step = max(80.0, abs_bot - self.abs_top)
        md = self.p.get("abstract") or "(No abstract)"
        cuts = a.rich_cuts(DW - 2 * MARGIN, md, 10.5, step, 0)
        self.cuts = (list(cuts) if cuts else [0.0]) + [1e7]
        if self.apage >= len(self.cuts) - 1:
            self.apage = max(0, len(self.cuts) - 2)

    def _npages(self) -> int:
        return max(1, len(self.cuts) - 1)

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Paper", "\u2605 Saved" if self.p.get("saved") else "\u2606 Save", self.HOT_SAVE)
        y = HEADER_H + 16.0
        if self.apage == 0:
            y = d.text_wrap(BOLD, 13.0, MARGIN, y, DW - 2 * MARGIN, 3, 0, LEFT, BLACK, self.p["ptitle"]) + 8.0
            y = d.text_wrap(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK, self.p["authors"]) + 6.0
            meta = [self.p["id"], self.p["cats"] or self.p["primary"], self.p.get("pub", "")]
            if self.p.get("comment"):
                meta.append(self.p["comment"])
            d.text_box(SANS, 8.5, MARGIN, y, DW - 2 * MARGIN, a.line_h(SANS, 8.5) + 4, LEFT, GRAY,
                       a.fit_text(" \u00b7 ".join(x for x in meta if x), SANS, 8.5, DW - 2 * MARGIN))
            d.hline(MARGIN, DW - MARGIN, self.abs_top - 6.0, 1.2, LIGHT)
        md = self.p.get("abstract") or "(No abstract)"
        d.rich(MARGIN, self.abs_top if self.apage == 0 else HEADER_H + 18.0, DW - 2 * MARGIN, md, 10.5,
               self.cuts[self.apage], self.cuts[self.apage + 1], 0)

        if self._npages() > 1:
            d.pager(DH - 178.0, self.apage, self._npages())
        if self.msg:
            d.text_wrap(SANS, 8.5, MARGIN, DH - 138.0, DW - 2 * MARGIN, 2, 0, CENTRE, DARK, self.msg)

        btn_y, btn_h = DH - 102.0, 78.0
        gap = 16.0
        bw = (DW - 2 * MARGIN - 2 * gap) / 3.0
        busy_here = (a.busy_id == self.p["id"])
        for i, (lbl, hid) in enumerate((("Read", self.HOT_READ), ("Chat", self.HOT_CHAT), ("History", self.HOT_HISTORY))):
            bx = MARGIN + i * (bw + gap)
            off = busy_here or (hid == self.HOT_HISTORY and not self.chats)
            if off:
                d.round_frame(bx, btn_y, bw, btn_h, 18, 2.5, BLACK if (busy_here and a.busy_what == lbl) else LIGHT)
                d.text_box(SEMI, 11, bx, btn_y, bw, btn_h, CENTRE, BLACK if (busy_here and a.busy_what == lbl) else GRAY, lbl)
            else:
                d.button(hid, bx, btn_y, bw, btn_h, lbl, 1 if i == 0 else 0)

    def _act(self, mode: str) -> None:
        a = self.app
        if a.busy_id:
            if a.busy_id != self.p["id"]:
                self.msg = "Another paper is downloading: a moment."
                a.redraw(RD_FAST)
            return
        pid = self.p["id"]
        hs = a.paper_html_state(pid)
        opened = a.paper_opened(pid)
        if opened and (hs == 1 or mode != "read" or not a.is_online()):
            a.paper_open(pid, self.p["ptitle"], mode=mode)
            return
        if not a.is_online():
            self.msg = a.wifi_off_say("No Wi-Fi yet: the paper downloads once it's connected.")
            a.redraw(RD_FAST)
            return

        # Write info file inside app.data/dl/, fetch HTML via app.https, then call app.paper_ingest
        dl = a.p("dl")
        os.makedirs(dl, exist_ok=True)
        info_rel = "dl/%s.info" % pid
        html_rel = "dl/%s.html" % pid
        with open(a.p(info_rel), "w", encoding="utf-8") as f:
            for k, v in (
                ("id", pid), ("title", self.p["title"]), ("authors", self.p["authors"]),
                ("published", self.p.get("pub", "")), ("primary", self.p.get("primary", "")),
                ("cats", self.p.get("cats", "")), ("comment", self.p.get("comment", "")),
                ("abstract", self.p.get("abstract", "")),
            ):
                f.write("%s=%s\n" % (k, (v or "").replace("\n", " ")))

        a.busy_id = pid
        a.busy_what = "Read" if mode == "read" else "Chat"
        self.msg = "Downloading the paper from arXiv\u2026"
        a.logm("papers: downloading %s" % pid)
        a.redraw(RD_FAST)

        def on_ingest(ok: bool, out: str) -> None:
            mine = (a.busy_id == pid)
            a.busy_id = ""
            a.busy_what = ""
            a.logm("papers: %s %s (%d)" % (pid, "ready" if ok else "failed", 0 if ok else 1))
            if ok:
                a.info_cache.pop(pid, None)
                if mine and a.top() is self:
                    self.msg = ""
                    a.paper_open(pid, self.p["ptitle"], mode=mode)
                    return
            elif mine and a.top() is self:
                self.msg = "Couldn't make a book of this paper."
                a.redraw(RD_FAST)

        def got_html(r) -> None:
            if r.ok:
                a.html_known[pid] = 1
                a.save_html_known()
                a.paper_ingest(pid, info_rel, html_rel, on_ingest)
            elif r.status == 404:
                a.html_known[pid] = 0
                a.save_html_known()
                try: os.unlink(a.p(html_rel))
                except OSError: pass
                a.paper_ingest(pid, info_rel, "", on_ingest)
            else:
                a.busy_id = ""
                a.busy_what = ""
                if r.status == 0:
                    a.wifi_do("check_soon")
                if a.top() is self:
                    self.msg = "Couldn't reach arXiv (%s)." % (r.error or r.status)
                    a.redraw(RD_FAST)

        a.https("%s/%s" % (a.arxiv_html_base(), pid), got_html,
                headers={"User-Agent": UA}, save=a.p(html_rel), timeout=90)

    def event(self, e: Ev) -> None:
        res = pager_event(e, self.apage, self._npages(), PG_POP)
        if res is not None:
            if res == -1:
                self.app.pop()
            else:
                self.apage = res
                self.app.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
        elif e.hot == self.HOT_SAVE:
            self.app.toggle_save(self.p)
            self.app.redraw(RD_FAST)
        elif e.hot == self.HOT_READ:
            self._act("read")
        elif e.hot == self.HOT_CHAT:
            self._act("chat")
        elif e.hot == self.HOT_HISTORY and self.chats and self.app.busy_id != self.p["id"]:
            self.app.push(PaperChatsScreen, self.p, self.chats)


class PaperChatsScreen(Screen):
    name = "paper_chats"
    HOT_C0 = 300
    ROW = 96.0

    def __init__(self, app: PapersApp, paper: dict[str, Any], chats: list[dict[str, Any]]):
        super().__init__(app)
        self.p = paper
        self.chats = chats
        self.page = 0

    def _per(self) -> int:
        return max(1, int((DH - 74.0 - (HEADER_H + 8.0)) / self.ROW))

    def _npages(self) -> int:
        return max(1, (len(self.chats) + self._per() - 1) // self._per())

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Chats about this paper")
        per = self._per()
        i0 = self.page * per
        y = HEADER_H + 8.0
        for k in range(per):
            if i0 + k >= len(self.chats):
                break
            c = self.chats[i0 + k]
            d.text_box(SEMI, 10.8, MARGIN, y + 10, DW - 2 * MARGIN, 38, LEFT, BLACK, c.get("title") or "(no question yet)")
            d.text_box(SANS, 8.8, MARGIN, y + 50, DW - 2 * MARGIN, 32, LEFT, DARK, _past_when(int(c.get("when") or 0)))
            d.hline(MARGIN, DW - MARGIN, y + self.ROW - 2, 1.2, LIGHT)
            d.hot(self.HOT_C0 + k, MARGIN - 8, y + 2, DW - 2 * MARGIN + 16, self.ROW - 6, 12)
            y += self.ROW
        d.pager(DH - 74.0, self.page, self._npages())
        d.dock_pages(self.page, self._npages())

    def event(self, e: Ev) -> None:
        res = pager_event(e, self.page, self._npages(), PG_POP)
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
        elif self.HOT_C0 <= e.hot < self.HOT_C0 + self._per():
            idx = self.page * self._per() + (e.hot - self.HOT_C0)
            if 0 <= idx < len(self.chats):
                self.app.paper_open(mode="take", sid=self.chats[idx]["id"])


app = PapersApp()


def goto_files(a: PapersApp) -> None:
    a.tab = 1
    if not a.stack:
        a.push(PapersScreen)
    else:
        a.files_store.refresh()
        a.redraw(RD_FAST)


def goto_arxiv(a: PapersApp) -> None:
    a.tab = 0
    if not a.stack:
        a.push(PapersScreen)
    else:
        a.redraw(RD_FAST)


def goto_settings(a: PapersApp) -> None:
    a.push(SettingsScreen)


def goto_papers_choose(a: PapersApp) -> None:
    a.push(ChooseTopicsScreen)


def goto_papers_topics(a: PapersApp) -> None:
    a.backdrop()
    a.push(TopicsMenuScreen)
