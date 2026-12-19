"""
OCR (app id: ocr, Experiments folder) — Receive PDFs & photos via LocalSend or browse scans dropped on ABVStudio,
read the two-stage GLM-OCR Markdown on e-ink, inspect original pages, and tap Ask to chat about any document in
Blank Slate (voice or typed).

Screens:
  OcrHome          + Receive (LocalSend) button, live upload/OCR queue status, synced document list (cached offline)
  DocReader        Paged e-ink Markdown reader (d.rich + rich_cuts), Pages viewer toggle, Ask -> Blank Slate, Delete
  PageImageScreen  Original scan pages toned for e-ink (GET /ocr/docs/{id}/pages/{n}.jpg)

Data (app.data): docs.json, md/<id>.md, pages/<id>_pNNN.jpg, outbox/<files waiting upload>, places.json.
"""
from __future__ import annotations

import json
import os
import shutil
import time
from typing import Any

import kit
import slate
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, HOT_NEXT, HOT_PREV, LEFT, LIGHT,
                   MARGIN, PALE, PG_POP, RD_FAST, RD_FULL, RD_QUIET, RIGHT, SANS, SEMI, WHITE, Draw, Ev, Screen, log)

from net import OcrNet, is_ocr_file

HOT_REFRESH = 10
HOT_RECEIVE = 11
HOT_ASK = 20
HOT_PAGES = 21
HOT_RETRY = 22
HOT_DEL = 23
HOT_ROW0 = 100

ROWS_PER_PAGE = 6
ROW_H = 112.0
LIST_TOP = HEADER_H + 124.0
PAGER_Y = DH - 74.0

READ_TOP = HEADER_H + 18.0
READ_BOT = DH - 96.0
READ_PT = 11.0
POLL_EVERY_S = 4.0

PREVIEW_DOCS = [
    {
        "id": "demo-bench-01",
        "title": "Quarterly Inference & Document Parsing Benchmark",
        "filename": "benchmark_q4.pdf",
        "ext": "pdf",
        "size": 418200,
        "mode": "two_stage",
        "state": "done",
        "page_count": 2,
        "pages_done": 2,
        "word_count": 312,
        "char_count": 2140,
        "source": "web",
        "created_at": 1766000000.0,
        "updated_at": 1766000010.0,
    },
    {
        "id": "demo-inv-02",
        "title": "Pacific Components Invoice #0419",
        "filename": "IMG_4821.jpg",
        "ext": "jpg",
        "size": 1924000,
        "mode": "two_stage",
        "state": "done",
        "page_count": 1,
        "pages_done": 1,
        "word_count": 94,
        "char_count": 612,
        "source": "kindle",
        "created_at": 1765995000.0,
        "updated_at": 1765995005.0,
    },
    {
        "id": "demo-scan-03",
        "title": "Field Notes — Architecture Sketchbook",
        "filename": "sketchbook.pdf",
        "ext": "pdf",
        "size": 8420000,
        "mode": "two_stage",
        "state": "running",
        "page_count": 12,
        "pages_done": 5,
        "word_count": 0,
        "char_count": 0,
        "source": "kindle",
        "created_at": 1766001000.0,
        "updated_at": 1766001012.0,
    },
]

PREVIEW_MD = (
    "# Quarterly Inference & Document Parsing Benchmark\n\n"
    "ABVStudio Engineering Report — December 2026\n\n"
    "## 1. Executive Summary\n\n"
    "Modern optical character recognition has shifted from brittle heuristics to compact "
    "vision-language models. At 0.9B parameters, **GLM-OCR** reaches 94.62 on OmniDocBench v1.5 "
    "while consuming ~2.5 GB of unified memory on Apple Silicon.\n\n"
    "- Fast region-level batching across multi-column PDFs\n"
    "- Clean GFM tables converted automatically for e-ink reading\n"
    "- One-tap Ask opens Blank Slate over any extracted document\n\n"
    "## 2. Model Comparison\n\n"
    "| Model | Params | Score | Memory |\n"
    "| --- | --- | --- | --- |\n"
    "| GLM-OCR | 0.9B | 94.62 | 2.5 GB |\n"
    "| PaddleOCR-VL-1.5 | 0.9B | 94.50 | 2.7 GB |\n"
    "| Tesseract 5.4 | N/A | 61.40 | 0.1 GB |\n\n"
    "## 3. Notes\n\n"
    "Stage 1 (`PP-DocLayoutV3`) runs on CPU in 0.29 s per page with zero Metal contention, "
    "while Stage 2 runs GLM-OCR Q8_0 across 4 parallel slots on the Mac Studio.\n"
)


def fmt_when(ts: float) -> str:
    if not ts:
        return ""
    lt = time.localtime(ts)
    now = time.localtime()
    if (lt.tm_year, lt.tm_yday) == (now.tm_year, now.tm_yday):
        return time.strftime("%H:%M", lt)
    return time.strftime("%b %d", lt).replace(" 0", " ")


def fmt_size(n: int) -> str:
    if n < 1024:
        return "%d B" % n
    if n < 1024 * 1024:
        return "%d KB" % (n // 1024)
    return "%.1f MB" % (n / (1024.0 * 1024.0))


def page_slices(app, w: float, md: str, pt: float, body_h: float) -> list[tuple[float, float]]:
    """Cut rendered Markdown into clean page slices (y0, y1) that never split a line."""
    cuts = app.rich_cuts(w, md, pt, 1.0)
    if not cuts:
        return [(0.0, body_h)]
    total = float(cuts[0])
    tops = [0.0] + [float(y) for y in cuts[1:] if float(y) > 0.0]
    if total <= body_h or len(tops) <= 1:
        return [(0.0, max(total, 1.0))]
    slices: list[tuple[float, float]] = []
    start = 0.0
    i = 1
    while i < len(tops):
        if tops[i] - start > body_h:
            end = tops[i - 1] if tops[i - 1] > start else tops[i]
            slices.append((start, end))
            start = end
            if tops[i] <= start:
                i += 1
        else:
            i += 1
    if total > start:
        slices.append((start, total))
    return slices or [(0.0, max(total, 1.0))]


class OcrApp(kit.App):
    net: OcrNet
    docs: list[dict[str, Any]]
    syncing: bool
    status_err: str
    uploading: str
    upload_pct: float
    outbox: list[str]
    places: dict[str, int]
    last_poll: float

    def setup(self) -> None:
        self.net = OcrNet(self)
        self.docs = []
        self.syncing = False
        self.status_err = ""
        self.uploading = ""
        self.upload_pct = 0.0
        self.outbox = []
        self.places = {}
        self.last_poll = 0.0
        if self.preview:
            self.docs = [dict(d) for d in PREVIEW_DOCS]
            return
        self.docs = self.net.load_cached_docs()
        self._load_places()
        self._scan_outbox()

    def _places_path(self) -> str:
        return os.path.join(self.data, "places.json")

    def _load_places(self) -> None:
        try:
            d = json.load(open(self._places_path(), encoding="utf-8"))
            if isinstance(d, dict):
                self.places = {str(k): int(v) for k, v in d.items()}
        except Exception:
            self.places = {}

    def set_place(self, doc_id: str, page: int) -> None:
        if self.preview:
            return
        self.places[doc_id] = int(page)
        p = self._places_path()
        try:
            tmp = p + ".tmp"
            with open(tmp, "w", encoding="utf-8") as f:
                json.dump(self.places, f)
            os.replace(tmp, p)
        except OSError:
            pass

    def _scan_outbox(self) -> None:
        odir = os.path.join(self.data, "outbox")
        if not os.path.isdir(odir):
            return
        for fn in sorted(os.listdir(odir)):
            full = os.path.join(odir, fn)
            if os.path.isfile(full) and is_ocr_file(full) and full not in self.outbox:
                self.outbox.append(full)

    def has_active_jobs(self) -> bool:
        return any(d.get("state") in ("queued", "running") for d in self.docs)

    def refresh_docs(self, quiet: bool = False) -> None:
        if self.preview or self.syncing:
            return
        self.syncing = True
        self.last_poll = time.monotonic()
        if not quiet:
            self.redraw(RD_QUIET)

        def done(ok, docs, _raw, err):
            self.syncing = False
            if ok and docs is not None:
                self.docs = docs
                self.status_err = ""
            elif err:
                self.status_err = err
            self.redraw(RD_FAST)

        self.net.list_docs(done)

    def queue_received(self, paths: list[str]) -> None:
        odir = os.path.join(self.data, "outbox")
        os.makedirs(odir, exist_ok=True)
        added = 0
        skipped = 0
        for src in paths:
            if not src or not os.path.isfile(src):
                continue
            if not is_ocr_file(src):
                skipped += 1
                try:
                    os.remove(src)
                except OSError:
                    pass
                continue
            base = os.path.basename(src)
            dst = os.path.join(odir, base)
            if os.path.exists(dst):
                stem, ext = os.path.splitext(base)
                dst = os.path.join(odir, "%s-%d%s" % (stem, int(time.time()), ext))
            try:
                shutil.move(src, dst)
                self.outbox.append(dst)
                added += 1
            except OSError as exc:
                log("ocr: move %s failed: %s" % (src, exc))
        if added:
            self.toast("Uploading %d %s for OCR…" % (added, "file" if added == 1 else "files"))
            self.pump_outbox()
        elif skipped:
            self.toast("Only PDFs and images can be OCR'd")

    def pump_outbox(self) -> None:
        if self.preview or self.uploading or not self.outbox:
            return
        path = self.outbox[0]
        if not os.path.isfile(path):
            self.outbox.pop(0)
            self.pump_outbox()
            return
        self.uploading = os.path.basename(path)
        self.upload_pct = 0.0
        self.status_err = ""
        self.redraw(RD_FAST)

        def on_prog(sent: int, total: int) -> None:
            self.upload_pct = float(sent) / float(total) if total else 0.0
            self.redraw(RD_QUIET)

        def done(ok, doc, err) -> None:
            self.uploading = ""
            self.upload_pct = 0.0
            if ok and isinstance(doc, dict):
                if self.outbox and self.outbox[0] == path:
                    self.outbox.pop(0)
                try:
                    os.remove(path)
                except OSError:
                    pass
                self.docs = [doc] + [d for d in self.docs if d.get("id") != doc.get("id")]
                self.net.save_cached_docs(self.docs)
                self.toast("Queued %s for OCR" % (doc.get("title") or "document"))
                self.redraw(RD_FAST)
                self.pump_outbox()
            else:
                self.status_err = err or "Upload failed"
                # Drop to back so user can retry via Refresh without looping forever
                self.redraw(RD_FAST)

        self.net.upload_file(path, done, on_progress=on_prog)


class OcrHome(Screen):
    name = "ocr_home"
    ticks = True

    def enter(self) -> None:
        self.page = 0
        self.app.after_frame(self._on_first_frame)

    def _on_first_frame(self) -> None:
        if self.app.preview:
            return
        self.app.refresh_docs()
        self.app.pump_outbox()

    def resume(self) -> None:
        if not self.app.preview and (self.app.has_active_jobs() or self.app.outbox):
            self.app.refresh_docs(quiet=True)
            self.app.pump_outbox()

    def tick(self) -> None:
        if self.app.preview or self.app.syncing or self.app.uploading:
            return
        if self.app.has_active_jobs() and time.monotonic() - self.app.last_poll >= POLL_EVERY_S:
            self.app.refresh_docs(quiet=True)

    def _npages(self) -> int:
        return max(1, (len(self.app.docs) + ROWS_PER_PAGE - 1) // ROWS_PER_PAGE)

    def draw(self, d: Draw) -> None:
        a: OcrApp = self.app
        d.clear(WHITE)
        d.header("OCR", "Syncing…" if a.syncing else "Refresh", HOT_REFRESH)

        # Top action bar: prominent [+ Receive] (LocalSend) + summary status on right
        y = HEADER_H + 14.0
        btn_w = 270.0
        d.button(HOT_RECEIVE, MARGIN, y, btn_w, 72.0, "+ Receive", 1)

        info_x = MARGIN + btn_w + 20.0
        info_w = DW - MARGIN - info_x
        if a.uploading:
            d.text_box(SEMI, 10.5, info_x, y + 6, info_w, 28, LEFT, BLACK, "Uploading %s" % a.uploading)
            if a.upload_pct > 0:
                d.progress_bar(info_x, y + 40, info_w, 18, a.upload_pct)
            else:
                d.text_box(SANS, 9.5, info_x, y + 36, info_w, 24, LEFT, GRAY, "Sending to ABVStudio…")
        elif a.status_err:
            d.text_box(SEMI, 10.0, info_x, y + 6, info_w, 26, LEFT, DARK, a.status_err)
            sub = "%d cached · tap Refresh to retry" % len(a.docs) if a.docs else "Tap Refresh to retry"
            d.text_box(SANS, 9.5, info_x, y + 34, info_w, 26, LEFT, GRAY, sub)
        else:
            n = len(a.docs)
            active = sum(1 for doc in a.docs if doc.get("state") in ("queued", "running"))
            top_line = "%d %s" % (n, "document" if n == 1 else "documents")
            if active:
                top_line += " · %d processing" % active
            d.text_box(SEMI, 10.5, info_x, y + 8, info_w, 28, LEFT, BLACK, top_line)
            d.text_box(SANS, 9.5, info_x, y + 38, info_w, 24, LEFT, GRAY, "LocalSend PDFs or photos")

        d.hline(MARGIN, DW - MARGIN, HEADER_H + 104.0, 1.5, LIGHT)

        if not a.docs:
            mid = (LIST_TOP + PAGER_Y) / 2.0 - 60.0
            if a.status_err and "key" in a.status_err.lower():
                d.text_box(SEMI, 13.0, MARGIN + 20, mid, DW - 2 * MARGIN - 40, 36, CENTRE, BLACK, "ABVStudio API key needed")
                d.text_wrap(
                    SANS, 10.5, MARGIN + 40, mid + 46, DW - 2 * MARGIN - 80, 4, 32.0, CENTRE, DARK,
                    "Tap below to open Providers and LocalSend your ABVStudio API key from your phone or computer.",
                )
                d.button(99, MARGIN + 100, mid + 150, DW - 2 * MARGIN - 200, 68, "Set up in Providers", 1)
                return
            d.text_box(SEMI, 13.0, MARGIN + 20, mid, DW - 2 * MARGIN - 40, 36, CENTRE, BLACK, "No OCR documents yet")
            d.text_wrap(
                SANS, 10.5, MARGIN + 40, mid + 46, DW - 2 * MARGIN - 80, 5, 32.0, CENTRE, DARK,
                "Tap + Receive above to LocalSend a PDF or photo from your phone, or drop files in ABVStudio's OCR tab.",
            )
            return

        npages = self._npages()
        if self.page >= npages:
            self.page = npages - 1
        start = self.page * ROWS_PER_PAGE
        chunk = a.docs[start : start + ROWS_PER_PAGE]
        row_w = DW - 2 * MARGIN

        for idx, doc in enumerate(chunk):
            ry = LIST_TOP + idx * ROW_H
            hot = HOT_ROW0 + idx
            state = doc.get("state") or "done"
            title = str(doc.get("title") or doc.get("filename") or "Untitled")
            src_tag = "Kindle" if doc.get("source") == "kindle" else "Web"
            when = fmt_when(float(doc.get("created_at") or 0))
            cached = a.preview or os.path.isfile(a.net.md_path(str(doc.get("id") or "")))

            d.hot(hot, MARGIN, ry, row_w, ROW_H - 6.0, 8)
            d.text_box(SEMI, 12.0, MARGIN + 6, ry + 10, row_w - 48, 32, LEFT, BLACK, title)
            d.text_box(SANS, 13.0, DW - MARGIN - 30, ry + 18, 24, 32, RIGHT, GRAY, "›")

            if state == "running":
                pc = int(doc.get("page_count") or 0)
                pd = int(doc.get("pages_done") or 0)
                sub = "OCR'ing page %d of %d…" % (pd, pc) if pc > 0 else "Detecting layout…"
                d.text_box(SANS, 9.8, MARGIN + 6, ry + 46, row_w - 50, 24, LEFT, DARK, sub)
                frac = max(0.06, float(pd) / float(pc)) if pc > 0 else 0.12
                d.progress_bar(MARGIN + 6, ry + 76, row_w - 56, 18, frac)
            elif state == "queued":
                d.text_box(SANS, 9.8, MARGIN + 6, ry + 46, row_w - 50, 26, LEFT, GRAY, "Queued on ABVStudio · %s" % src_tag)
            elif state == "failed":
                err = str(doc.get("error") or "OCR failed")[:60]
                d.text_box(SANS, 9.8, MARGIN + 6, ry + 46, row_w - 50, 26, LEFT, DARK, "Failed: %s" % err)
            else:
                pc = int(doc.get("page_count") or 1)
                wc = int(doc.get("word_count") or 0)
                parts = [
                    "%d %s" % (pc, "page" if pc == 1 else "pages"),
                    "%d words" % wc,
                    "Cached" if cached else src_tag,
                ]
                if when:
                    parts.append(when)
                d.text_box(SANS, 9.8, MARGIN + 6, ry + 46, row_w - 50, 26, LEFT, GRAY, " · ".join(parts))

            if idx + 1 < len(chunk):
                d.hline(MARGIN + 4, DW - MARGIN - 4, ry + ROW_H - 4.0, 1.0, LIGHT)

        if npages > 1:
            d.pager(PAGER_Y, self.page, npages)

    def event(self, e: Ev) -> None:
        a: OcrApp = self.app
        if e.type == "localsend":
            data = e.data or {}
            files = data.get("files") if isinstance(data, dict) else getattr(data, "files", [])
            if files:
                a.queue_received(list(files))
            return
        npages = self._npages()
        moved = slate.pager_event(e, self.page, npages, PG_POP)
        if moved is not None:
            if moved != self.page:
                self.page = moved
                a.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            a.pop()
        elif e.hot == HOT_REFRESH:
            a.refresh_docs()
            a.pump_outbox()
        elif e.hot == HOT_RECEIVE:
            a.localsend(kinds="any")
        elif e.hot == 99:
            a.open_providers()
        elif e.hot >= HOT_ROW0:
            idx = self.page * ROWS_PER_PAGE + (e.hot - HOT_ROW0)
            if 0 <= idx < len(a.docs):
                a.push(DocReader, a.docs[idx])


class DocReader(Screen):
    name = "ocr_reader"
    ticks = True

    def __init__(self, app: OcrApp, doc: dict[str, Any]) -> None:
        super().__init__(app)
        self.doc = dict(doc)
        self.md: str | None = None
        self.loading = False
        self.err = ""
        self.slices: list[tuple[float, float]] = []
        self.page = 0
        self.last_poll = 0.0

    def enter(self) -> None:
        a: OcrApp = self.app
        doc_id = str(self.doc.get("id") or "")
        self.page = max(0, a.places.get(doc_id, 0))
        if a.preview:
            self.md = PREVIEW_MD
            self._paginate()
            return
        if self.doc.get("state") == "done":
            cached = a.net.load_cached_md(doc_id)
            if cached is not None:
                self.md = cached
                self._paginate()
            else:
                self.loading = True
                a.after_frame(self._fetch_md)
        else:
            a.after_frame(self._poll_status)

    def _paginate(self) -> None:
        if self.md is None:
            self.slices = []
            return
        w = DW - 2 * MARGIN
        body_h = READ_BOT - READ_TOP
        self.slices = page_slices(self.app, w, self.md, READ_PT, body_h)
        if self.page >= len(self.slices):
            self.page = max(0, len(self.slices) - 1)

    def _fetch_md(self) -> None:
        doc_id = str(self.doc.get("id") or "")
        self.loading = True
        self.err = ""
        self.app.redraw(RD_QUIET)

        def done(ok, md, err) -> None:
            self.loading = False
            if ok and md is not None:
                self.md = md
                self._paginate()
            else:
                self.err = err or "Could not fetch Markdown"
            self.app.redraw(RD_FAST)

        self.app.net.fetch_markdown(doc_id, done)

    def _poll_status(self) -> None:
        if self.app.preview:
            return
        doc_id = str(self.doc.get("id") or "")
        self.last_poll = time.monotonic()

        def done(ok, doc, err) -> None:
            if ok and isinstance(doc, dict):
                self.doc = doc
                # Update list copy too
                self.app.docs = [doc if d.get("id") == doc_id else d for d in self.app.docs]
                if doc.get("state") == "done":
                    self._fetch_md()
                    return
            elif err:
                self.err = err
            self.app.redraw(RD_FAST)

        self.app.net.get_doc(doc_id, done)

    def tick(self) -> None:
        if self.app.preview or self.loading:
            return
        if self.doc.get("state") in ("queued", "running") and time.monotonic() - self.last_poll >= POLL_EVERY_S:
            self._poll_status()

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        title = str(self.doc.get("title") or "Document")
        can_ask = self.doc.get("state") == "done" and bool((self.md or "").strip())
        d.header(title, "Ask" if can_ask else None, HOT_ASK if can_ask else 0)

        state = self.doc.get("state") or "done"
        body_w = DW - 2 * MARGIN

        if state in ("queued", "running"):
            pc = int(self.doc.get("page_count") or 0)
            pd = int(self.doc.get("pages_done") or 0)
            mid = (READ_TOP + READ_BOT) / 2.0 - 50.0
            msg = "Waiting in OCR queue…" if state == "queued" else (
                "OCR'ing page %d of %d…" % (pd, pc) if pc > 0 else "Detecting layout…"
            )
            d.text_box(SEMI, 13.0, MARGIN, mid, body_w, 36, CENTRE, BLACK, msg)
            frac = max(0.06, float(pd) / float(pc)) if pc > 0 else 0.1
            d.progress_bar(MARGIN + 60, mid + 54, body_w - 120, 20, frac)
            d.text_box(SANS, 10.0, MARGIN, mid + 86, body_w, 28, CENTRE, GRAY, "Two-stage GLM-OCR on ABVStudio")
        elif state == "failed":
            mid = (READ_TOP + READ_BOT) / 2.0 - 70.0
            d.text_box(SEMI, 13.0, MARGIN, mid, body_w, 34, CENTRE, BLACK, "OCR failed")
            d.text_wrap(SANS, 10.5, MARGIN + 20, mid + 46, body_w - 40, 4, 32.0, CENTRE, DARK, str(self.doc.get("error") or "Unknown error"))
            d.button(HOT_RETRY, DW / 2 - 120, mid + 140, 240, 72, "Retry OCR", 1)
        elif self.loading:
            d.text_box(SANS, 12.0, MARGIN, (READ_TOP + READ_BOT) / 2 - 20, body_w, 36, CENTRE, GRAY, "Loading Markdown…")
        elif self.err:
            d.text_box(SEMI, 12.0, MARGIN, (READ_TOP + READ_BOT) / 2 - 40, body_w, 34, CENTRE, DARK, self.err)
            d.button(HOT_RETRY, DW / 2 - 120, (READ_TOP + READ_BOT) / 2 + 12, 240, 72, "Retry", 1)
        elif self.md is not None:
            if not self.md.strip():
                d.text_box(SANS, 12.0, MARGIN, (READ_TOP + READ_BOT) / 2 - 20, body_w, 36, CENTRE, GRAY, "No text detected.")
            else:
                if not self.slices:
                    self._paginate()
                y0, y1 = self.slices[min(self.page, len(self.slices) - 1)]
                with d.clip(MARGIN, READ_TOP, body_w, READ_BOT - READ_TOP):
                    d.rich(MARGIN, READ_TOP, body_w, self.md, READ_PT, y0, y1)

        # Bottom bar: [Pages] | compact ‹ 1 / N › | [Trash] (never collides with full-width d.pager)
        d.hline(MARGIN, DW - MARGIN, READ_BOT + 8.0, 1.0, LIGHT)
        foot_y = DH - 72.0
        pc = int(self.doc.get("page_count") or 0)
        if state == "done" and pc > 0:
            d.small_button(HOT_PAGES, MARGIN, foot_y, 146, 56, "Pages (%d)" % pc)
        if len(self.slices) > 1 and state == "done":
            cx = DW / 2.0
            d.small_button(HOT_PREV, cx - 128, foot_y, 68, 56, "‹")
            d.text_box(SEMI, 10.5, cx - 54, foot_y, 108, 56, CENTRE, DARK, "%d / %d" % (self.page + 1, len(self.slices)))
            d.small_button(HOT_NEXT, cx + 60, foot_y, 68, 56, "›")
        kit.trash_button(d, HOT_DEL, DW - MARGIN - kit.TRASH_W, foot_y)

    def _do_delete(self) -> None:
        a: OcrApp = self.app
        doc_id = str(self.doc.get("id") or "")
        if a.preview:
            a.docs = [d for d in a.docs if d.get("id") != doc_id]
            a.pop()
            return

        def done(ok, err) -> None:
            if ok:
                a.docs = [d for d in a.docs if d.get("id") != doc_id]
                a.net.save_cached_docs(a.docs)
                a.toast("Deleted")
                a.pop()
            else:
                a.toast(err or "Could not delete")
                a.redraw(RD_FAST)

        a.net.delete_doc(doc_id, done)

    def event(self, e: Ev) -> None:
        a: OcrApp = self.app
        npages = max(1, len(self.slices))
        moved = slate.pager_event(e, self.page, npages, PG_POP)
        if moved is not None:
            if moved != self.page:
                self.page = moved
                a.set_place(str(self.doc.get("id") or ""), self.page)
                a.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            a.pop()
        elif e.hot == HOT_ASK and (self.md or "").strip():
            doc_id = str(self.doc.get("id") or "")
            a.chat_about(
                str(self.doc.get("title") or "OCR Document"),
                self.md or "",
                key="ocr-%s" % doc_id,
            )
        elif e.hot == HOT_PAGES:
            a.push(PageImageScreen, self.doc)
        elif e.hot == HOT_RETRY:
            if self.doc.get("state") == "failed":
                doc_id = str(self.doc.get("id") or "")

                def retried(ok, doc, err) -> None:
                    if ok and isinstance(doc, dict):
                        self.doc = doc
                        self.err = ""
                        self.md = None
                        a.docs = [doc if d.get("id") == doc_id else d for d in a.docs]
                    else:
                        a.toast(err or "Retry failed")
                    a.redraw(RD_FAST)

                a.net.retry_doc(doc_id, str(self.doc.get("mode") or "two_stage"), retried)
            else:
                self._fetch_md()
        elif e.hot == HOT_DEL:
            kit.Confirm.ask(
                a, e,
                "Delete this OCR document?",
                "Removes it from ABVStudio and this slate.",
                self._do_delete,
            )


class PageImageScreen(Screen):
    name = "ocr_pages"

    def __init__(self, app: OcrApp, doc: dict[str, Any]) -> None:
        super().__init__(app)
        self.doc = dict(doc)
        self.page = 0
        self.total = max(1, int(doc.get("page_count") or 1))
        self.path: str | None = None
        self.loading = False
        self.err = ""

    def enter(self) -> None:
        if not self.app.preview:
            self.app.after_frame(self._load_page)

    def _load_page(self) -> None:
        a: OcrApp = self.app
        doc_id = str(self.doc.get("id") or "")
        pnum = self.page + 1
        self.loading = True
        self.err = ""
        self.path = None
        a.redraw(RD_QUIET)

        def done(ok, path, err) -> None:
            if self.page + 1 != pnum:
                return
            self.loading = False
            if ok and path:
                self.path = path
            else:
                self.err = err or "Could not load page"
            a.redraw(RD_FAST)

        a.net.fetch_page(doc_id, pnum, done)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Page %d of %d" % (self.page + 1, self.total), "Text", HOT_BACK)
        box_y = HEADER_H + 12.0
        box_h = PAGER_Y - box_y - 12.0
        if self.app.preview:
            d.round_frame(MARGIN + 20, box_y + 10, DW - 2 * MARGIN - 40, box_h - 20, 8, 2.0, GRAY)
            d.text_box(SEMI, 12.0, MARGIN, box_y + box_h / 2 - 20, DW - 2 * MARGIN, 36, CENTRE, DARK,
                       "Original scan · Page %d" % (self.page + 1))
        elif self.loading:
            d.text_box(SANS, 12.0, MARGIN, box_y + box_h / 2 - 20, DW - 2 * MARGIN, 36, CENTRE, GRAY, "Loading page…")
        elif self.err:
            d.text_box(SANS, 11.0, MARGIN, box_y + box_h / 2 - 20, DW - 2 * MARGIN, 36, CENTRE, DARK, self.err)
        elif self.path:
            d.image(self.path, MARGIN, box_y, DW - 2 * MARGIN, box_h, 0, "Page unavailable")
        if self.total > 1:
            d.pager(PAGER_Y, self.page, self.total)

    def event(self, e: Ev) -> None:
        moved = slate.pager_event(e, self.page, self.total, PG_POP)
        if moved is not None:
            if moved != self.page:
                self.page = moved
                if not self.app.preview:
                    self._load_page()
                else:
                    self.app.redraw(RD_FAST)
            return
        if e.type == "tap" and e.hot == HOT_BACK:
            self.app.pop()


OcrApp.id, OcrApp.home = "ocr", OcrHome
app = OcrApp()


def goto_doc(a: OcrApp) -> None:
    if a.docs:
        a.push(DocReader, a.docs[0])


def goto_pages(a: OcrApp) -> None:
    if a.docs:
        a.push(PageImageScreen, a.docs[0])
