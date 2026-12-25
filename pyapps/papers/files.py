"""
files.py — Papers › Files tab (sandboxed Python port of src/apps/papers_files.c):
  - ABVStudio /ocr/docs list & sync over app.https(..., auth="keys") (replaces root `ocr-req` subcommand)
  - LocalSend + Receive upload (direct multipart for <= 12 MB, chunked /ocr/uploads for larger files)
  - Paged Markdown document reader (d.rich + app.rich_cuts) with persistent reading page (places.json)
  - Original scan page viewer (GET /ocr/docs/{id}/pages/{n}.jpg)
  - Blank Slate handoff (app.chat_about) and safe two-step blurred Delete (kit.Confirm + DELETE /ocr/docs/{id})
"""
from __future__ import annotations

import json
import os
import time
import urllib.parse
from datetime import datetime
from typing import Any

import kit
from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, LEFT, CENTRE, RIGHT,
    BLACK, DARK, GRAY, LIGHT, WHITE,
    DW, DH, MARGIN, HEADER_H, HOT_BACK, HOT_PREV, HOT_NEXT,
    RD_FAST, RD_FULL, PG_POP, pager_event,
)

DEFAULT_STUDIO = "https://api.abvstudio.net"
ROWS_PER_PAGE = 5
DIRECT_MAX = 12 * 1024 * 1024
CHUNK_BYTES = 8 * 1024 * 1024
READ_TOP = HEADER_H + 18.0
READ_BOT = DH - 90.0
READ_PT = 10.5

PREVIEW_DOCS = [
    {"id": "demo-bench-01", "title": "Quarterly Inference & Document Parsing Benchmark", "filename": "benchmark_q4.pdf",
     "ext": "pdf", "mode": "two_stage", "state": "done", "source": "web", "error": "", "size": 418200,
     "page_count": 2, "pages_done": 2, "word_count": 312, "created_at": 1766000000.0},
    {"id": "demo-inv-02", "title": "Pacific Components Invoice #0419", "filename": "IMG_4821.jpg",
     "ext": "jpg", "mode": "two_stage", "state": "done", "source": "kindle", "error": "", "size": 1924000,
     "page_count": 1, "pages_done": 1, "word_count": 94, "created_at": 1765995000.0},
    {"id": "demo-scan-03", "title": "Field Notes \u2014 Architecture Sketchbook", "filename": "sketchbook.pdf",
     "ext": "pdf", "mode": "two_stage", "state": "running", "source": "kindle", "error": "", "size": 8420000,
     "page_count": 12, "pages_done": 5, "word_count": 0, "created_at": 1766001000.0},
]


def _fmt_when(ts: float) -> str:
    if not ts or ts <= 0:
        return ""
    dt = datetime.fromtimestamp(ts)
    now = datetime.now()
    if dt.date() == now.date():
        return dt.strftime("%I:%M %p").lstrip("0")
    return dt.strftime("%b %e").replace("  ", " ")


def _icon_trash(d: Draw, cx: float, cy: float, s: float, g: int) -> None:
    w, h = s * 0.54, s * 0.62
    x, y = cx - w / 2, cy - h / 2 + s * 0.06
    d.hline(cx - w * 0.65, cx + w * 0.65, y - 4, 2.2, g)
    d.round_frame(cx - w * 0.25, y - 9, w * 0.5, 6, 2, 1.8, g)
    d.round_frame(x, y, w, h, 4, 2.2, g)
    for k in (-0.22, 0.0, 0.22):
        d.line(cx + k * w, y + 5, cx + k * w, y + h - 5, 1.8, g)


class FilesStore:
    HOT_RECEIVE = 40
    HOT_PROVIDERS = 41
    HOT_ROW0 = 500

    def __init__(self, app: App):
        self.app = app
        self.docs: list[dict[str, Any]] = []
        self.places: dict[str, int] = {}
        self.page = 0
        self.syncing = False
        self.uploading = ""
        self.outbox: list[str] = []
        self.status_err = ""
        self.need_key = False
        self.preview = False
        self._poll_gen = 0

    def root(self, *parts: str) -> str:
        return os.path.join(self.app.data, "ocr", *parts)

    def ensure_dirs(self) -> None:
        for d in ("", "md", "pages", "outbox"):
            os.makedirs(self.root(d) if d else self.root(), exist_ok=True)

    def base_url(self) -> str:
        u = (self.app.secret_env("llm.env", "STUDIO_URL") or "").strip().rstrip("/")
        return u or DEFAULT_STUDIO

    def md_path(self, did: str) -> str:
        return self.root("md", did + ".md")

    def page_path(self, did: str, pnum: int) -> str:
        return self.root("pages", "%s_p%03d.jpg" % (did, pnum))

    def load_cached(self) -> None:
        self.ensure_dirs()
        self.docs = []
        try:
            with open(self.root("docs.json"), encoding="utf-8") as f:
                data = json.load(f)
            if isinstance(data, dict) and isinstance(data.get("docs"), list):
                self.docs = data["docs"]
            elif isinstance(data, list):
                self.docs = data
        except (OSError, ValueError):
            pass
        self.places = {}
        try:
            with open(self.root("places.json"), encoding="utf-8") as f:
                d = json.load(f)
            if isinstance(d, dict):
                self.places = {str(k): int(v) for k, v in d.items() if isinstance(v, (int, float))}
        except (OSError, ValueError):
            pass
        self._scan_outbox()

    def _save_docs(self) -> None:
        self.ensure_dirs()
        tmp = self.root("docs.json.tmp")
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump({"docs": self.docs}, f)
        os.replace(tmp, self.root("docs.json"))

    def save_place(self, did: str, page: int) -> None:
        self.places[did] = max(0, int(page))
        self.ensure_dirs()
        tmp = self.root("places.json.tmp")
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(self.places, f)
        os.replace(tmp, self.root("places.json"))

    def _scan_outbox(self) -> None:
        od = self.root("outbox")
        self.outbox = sorted(os.path.join(od, fn) for fn in os.listdir(od) if not fn.startswith(".")) if os.path.isdir(od) else []

    def enter(self) -> None:
        self.page = 0
        self.status_err = ""
        self.need_key = False
        self.load_cached()
        self.preview = (os.environ.get("CYBERSLATE_PREVIEW") is not None and not self.docs)
        if self.preview:
            self.docs = [dict(x) for x in PREVIEW_DOCS]
            return
        self.refresh()
        self._arm_poll()

    def _arm_poll(self) -> None:
        self._poll_gen += 1
        gen = self._poll_gen
        def tick():
            if gen != self._poll_gen or not self.app.visible:
                return
            active = any(d.get("state") in ("running", "queued") for d in self.docs)
            if active and not self.syncing and not self.uploading and self.app.is_online():
                self.refresh()
            self._arm_poll()
        self.app.after(4.0, tick)

    def refresh(self) -> None:
        if self.preview or self.syncing:
            return
        if not self.app.is_online():
            self.status_err = "Offline \u00b7 showing cached files"
            return
        self.syncing = True
        self.status_err = ""

        def got(r):
            self.syncing = False
            if r.ok:
                self.need_key = False
                try:
                    data = r.json()
                    if isinstance(data, dict) and isinstance(data.get("docs"), list):
                        self.docs = data["docs"]
                        self._save_docs()
                except ValueError:
                    self.status_err = "Bad response from ABVStudio"
            elif r.refused or r.status in (401, 403):
                self.need_key = True
                self.status_err = "ABVStudio refused the API key"
            elif r.status == 0:
                err = (r.error or "").lower()
                if "no key" in err or "not granted" in err or "aren't for" in err:
                    self.need_key = True
                    self.status_err = "ABVStudio API key not set"
                else:
                    self.status_err = "Couldn't reach ABVStudio \u00b7 showing cached"
            else:
                self.status_err = "ABVStudio returned HTTP %d" % r.status
            if self.outbox and not self.uploading and not self.need_key:
                self._upload_next()
            if self.app.visible:
                self.app.redraw(RD_FAST)

        self.app.https(self.base_url() + "/ocr/docs", got, timeout=20, auth="keys")

    def on_localsend(self, files: list[str]) -> None:
        self.ensure_dirs()
        for src in files:
            if not os.path.isfile(src):
                continue
            dst = self.root("outbox", "%d_%s" % (int(time.time()), os.path.basename(src)))
            try:
                os.replace(src, dst)
            except OSError:
                with open(src, "rb") as fi, open(dst, "wb") as fo:
                    fo.write(fi.read())
                try: os.unlink(src)
                except OSError: pass
        self._scan_outbox()
        if self.outbox and not self.uploading:
            self._upload_next()
        self.app.redraw(RD_FAST)

    def _upload_next(self) -> None:
        self._scan_outbox()
        if not self.outbox or self.uploading or not self.app.is_online():
            return
        path = self.outbox[0]
        bn = os.path.basename(path)
        name = bn.split("_", 1)[1] if "_" in bn else bn
        self.uploading = name
        try:
            with open(path, "rb") as f:
                raw = f.read()
        except OSError:
            self.uploading = ""
            return
        if len(raw) <= DIRECT_MAX:
            boundary = "----CyberSlateOCR%d" % int(time.time() * 1000)
            hdr = (
                "--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"%s\"\r\n"
                "Content-Type: application/octet-stream\r\n\r\n" % (boundary, name.replace('"', ""))
            ).encode("utf-8")
            tail = (
                "\r\n--%s\r\nContent-Disposition: form-data; name=\"source\"\r\n\r\nkindle\r\n--%s--\r\n"
                % (boundary, boundary)
            ).encode("utf-8")
            body = hdr + raw + tail
            def done(r):
                self.uploading = ""
                if r.ok:
                    try: os.unlink(path)
                    except OSError: pass
                    self._scan_outbox()
                    self.refresh()
                else:
                    self.status_err = "Upload failed (%s)" % (r.error or r.status)
                    if self.app.visible:
                        self.app.redraw(RD_FAST)
            self.app.https(
                self.base_url() + "/ocr/docs", done, method="POST",
                headers={"Content-Type": "multipart/form-data; boundary=" + boundary},
                body=body, timeout=120, auth="keys",
            )
        else:
            # Chunked upload for large PDFs
            self._upload_chunked(path, name, raw)

    def _upload_chunked(self, path: str, name: str, raw: bytes) -> None:
        base = self.base_url()
        def init_done(r):
            if not r.ok:
                self.uploading = ""
                self.status_err = "Upload init failed"
                self.app.redraw(RD_FAST)
                return
            try: uid = r.json().get("upload_id", "")
            except ValueError: uid = ""
            if not uid:
                self.uploading = ""
                return
            off = [0]
            def send_part():
                if off[0] >= len(raw):
                    def fin_done(rf):
                        self.uploading = ""
                        if rf.ok:
                            try: os.unlink(path)
                            except OSError: pass
                            self._scan_outbox()
                            self.refresh()
                        else:
                            self.status_err = "Upload finish failed"
                            self.app.redraw(RD_FAST)
                    self.app.https("%s/ocr/uploads/%s/complete" % (base, uid), fin_done, method="POST",
                                   headers={"Content-Type": "application/json"}, body={"source": "kindle"}, timeout=60, auth="keys")
                    return
                chunk = raw[off[0]:off[0] + CHUNK_BYTES]
                start = off[0]
                off[0] += len(chunk)
                def part_done(rp):
                    if rp.ok:
                        send_part()
                    else:
                        self.uploading = ""
                        self.status_err = "Chunk upload failed"
                        self.app.redraw(RD_FAST)
                self.app.https("%s/ocr/uploads/%s?offset=%d" % (base, uid, start), part_done, method="PUT",
                               headers={"Content-Type": "application/octet-stream"}, body=chunk, timeout=120, auth="keys")
            send_part()
        self.app.https(base + "/ocr/uploads", init_done, method="POST",
                       headers={"Content-Type": "application/json"},
                       body={"filename": name, "size": len(raw), "source": "kindle"}, timeout=30, auth="keys")

    def npages(self) -> int:
        return max(1, (len(self.docs) + ROWS_PER_PAGE - 1) // ROWS_PER_PAGE)

    def draw_status(self, d: Draw, y: float, h: float) -> None:
        if self.uploading:
            txt = "Uploading %s\u2026" % self.uploading
        elif self.syncing:
            txt = "Syncing with ABVStudio\u2026"
        elif self.status_err:
            txt = self.status_err
        elif self.docs:
            txt = "%d file%s" % (len(self.docs), "" if len(self.docs) == 1 else "s")
        else:
            txt = ""
        d.text_box(SANS, 8.8, MARGIN, y, DW - 2 * MARGIN - 160, h, LEFT, DARK, txt)
        # + Receive button on right of status strip
        rw = 148.0
        d.round_frame(DW - MARGIN - rw, y + 3, rw, h - 6, (h - 6) / 2.0, 1.8, BLACK)
        d.text_box(SEMI, 8.8, DW - MARGIN - rw, y + 3, rw, h - 6, CENTRE, BLACK, "+ Receive")
        d.hot_shape(self.HOT_RECEIVE, DW - MARGIN - rw - 6, y - 4, rw + 12, h + 8,
                    DW - MARGIN - rw, y + 3, rw, h - 6, (h - 6) / 2.0)

    def draw_body(self, d: Draw, list_y: float, pager_y: float) -> None:
        if not self.docs:
            mid = list_y + 70.0
            if self.need_key:
                d.text_box(SEMI, 13.0, MARGIN + 20, mid, DW - 2 * MARGIN - 40, 40, CENTRE, BLACK, "ABVStudio API key needed")
                d.text_wrap(SANS, 10.0, MARGIN + 80, mid + 46, DW - 2 * MARGIN - 160, 3, 0, CENTRE, DARK,
                            "Open Providers to LocalSend your ABVStudio API key from your phone or computer.")
                d.button(self.HOT_PROVIDERS, DW / 2.0 - 170.0, mid + 132.0, 340.0, 66.0, "Set up in Providers", 1)
                return
            d.text_box(SEMI, 13.0, MARGIN + 20, mid + 20, DW - 2 * MARGIN - 40, 40, CENTRE, BLACK,
                       "Checking ABVStudio\u2026" if self.syncing else "No OCR files yet")
            d.text_wrap(SANS, 10.0, MARGIN + 90, mid + 68, DW - 2 * MARGIN - 180, 3, 0, CENTRE, DARK,
                        "Tap + Receive above to send a PDF or photo from your phone with LocalSend, or drop files in ABVStudio's OCR tab.")
            return

        np = self.npages()
        if self.page >= np:
            self.page = np - 1
        i0 = self.page * ROWS_PER_PAGE
        row_h = (pager_y - list_y) / ROWS_PER_PAGE
        row_w = DW - 2 * MARGIN

        for k in range(ROWS_PER_PAGE):
            if i0 + k >= len(self.docs):
                break
            doc = self.docs[i0 + k]
            ry = list_y + k * row_h
            ttl = doc.get("title") or doc.get("filename") or "Untitled"
            cached = self.preview or os.path.isfile(self.md_path(doc["id"]))
            src_tag = "Slate" if doc.get("source") == "kindle" else "Web"
            when = _fmt_when(float(doc.get("created_at") or 0))
            d.text_box(SEMI, 11.0, MARGIN, ry + 10.0, row_w - 44.0, 34.0, LEFT, BLACK,
                       self.app.fit_text(ttl, SEMI, 11.0, row_w - 44.0))
            d.text_box(SANS, 12.5, DW - MARGIN - 28.0, ry + 14.0, 24.0, 34.0, RIGHT, GRAY, "\u203a")
            state = doc.get("state", "done")
            if state == "running":
                pc, pd = int(doc.get("page_count") or 0), int(doc.get("pages_done") or 0)
                sub = ("OCR'ing page %d of %d\u2026" % (pd, pc)) if pc > 0 else "Detecting layout\u2026"
                d.text_box(SANS, 9.0, MARGIN, ry + 44.0, row_w - 280.0, 24.0, LEFT, DARK, sub)
                frac = max(0.06, min(1.0, pd / pc)) if pc > 0 else 0.12
                d.progress_bar(DW - MARGIN - 250.0, ry + 48.0, 210.0, 14.0, frac)
            elif state == "queued":
                d.text_box(SANS, 9.0, MARGIN, ry + 44.0, row_w - 48.0, 26.0, LEFT, GRAY, "Queued on ABVStudio \u00b7 %s" % src_tag)
            elif state == "failed":
                sub = self.app.fit_text("Failed: " + (doc.get("error") or "OCR failed"), SANS, 9.0, row_w - 48.0)
                d.text_box(SANS, 9.0, MARGIN, ry + 44.0, row_w - 48.0, 26.0, LEFT, DARK, sub)
            else:
                pc = max(1, int(doc.get("page_count") or 1))
                wc = int(doc.get("word_count") or 0)
                sub = "%d %s \u00b7 %d words \u00b7 %s%s" % (
                    pc, "page" if pc == 1 else "pages", wc, "Cached" if cached else src_tag,
                    (" \u00b7 " + when) if when else "",
                )
                d.text_box(SANS, 9.0, MARGIN, ry + 44.0, row_w - 48.0, 26.0, LEFT, GRAY, sub)
            if k + 1 < ROWS_PER_PAGE and i0 + k + 1 < len(self.docs):
                d.hline(MARGIN, DW - MARGIN, ry + row_h - 2.0, 1.0, LIGHT)
            d.hot(self.HOT_ROW0 + k, MARGIN - 8.0, ry + 2.0, row_w + 16.0, row_h - 6.0, 10.0)
        d.pager(pager_y, self.page, np)
        d.dock_pages(self.page, np)

    def event(self, e: Ev) -> bool:
        res = pager_event(e, self.page, self.npages(), PG_POP)
        if res is not None:
            if res == -1:
                self.app.pop()
            else:
                self.page = res
                self.app.redraw(RD_FAST)
            return True
        if e.type == "localsend":
            self.on_localsend(e.data.files if hasattr(e.data, "files") else [])
            return True
        if e.type != "tap":
            return False
        if e.hot == self.HOT_RECEIVE:
            self.app.localsend("any")
            return True
        if e.hot == self.HOT_PROVIDERS:
            self.app.open_providers()
            return True
        if self.HOT_ROW0 <= e.hot < self.HOT_ROW0 + ROWS_PER_PAGE:
            idx = self.page * ROWS_PER_PAGE + (e.hot - self.HOT_ROW0)
            if 0 <= idx < len(self.docs):
                self.app.push(FileReaderScreen, self.docs[idx])
            return True
        return False


class FileReaderScreen(Screen):
    name = "papers_file"
    HOT_PAGES, HOT_CHAT, HOT_DEL = 10, 11, 12

    def __init__(self, app: App, doc: dict[str, Any]):
        super().__init__(app)
        self.doc = dict(doc)
        self.md = ""
        self.cuts: list[float] = [0.0, 1e7]
        self.page = 0
        self.loading = False
        self.err = ""

    def enter(self) -> None:
        fs: FilesStore = self.app.files_store
        self.page = fs.places.get(self.doc["id"], 0)
        mdp = fs.md_path(self.doc["id"])
        if os.path.isfile(mdp):
            try:
                with open(mdp, encoding="utf-8", errors="replace") as f:
                    self._set_md(f.read())
                return
            except OSError:
                pass
        if fs.preview:
            self._set_md("# %s\n\nPreview OCR document text.\n" % (self.doc.get("title") or "Document"))
            return
        self._fetch_md()

    def _set_md(self, text: str) -> None:
        self.md = text or ""
        step = READ_BOT - READ_TOP
        cuts = self.app.rich_cuts(DW - 2 * MARGIN, self.md, READ_PT, step, 0) if self.md else [0.0]
        if not cuts:
            cuts = [0.0]
        self.cuts = list(cuts) + [1e7]
        if self.page >= len(self.cuts) - 1:
            self.page = max(0, len(self.cuts) - 2)

    def _fetch_md(self) -> None:
        fs: FilesStore = self.app.files_store
        if not self.app.is_online():
            self.err = "Offline \u00b7 Markdown not cached yet"
            return
        self.loading = True
        self.err = ""
        did = self.doc["id"]
        def got(r):
            self.loading = False
            if r.ok:
                fs.ensure_dirs()
                tmp = fs.md_path(did) + ".tmp"
                with open(tmp, "wb") as f:
                    f.write(r.data)
                os.replace(tmp, fs.md_path(did))
                self._set_md(r.text)
            else:
                self.err = "Couldn't load Markdown (%s)" % (r.error or r.status)
            if self.app.visible:
                self.app.redraw(RD_FAST)
        self.app.https("%s/ocr/docs/%s/markdown" % (fs.base_url(), urllib.parse.quote(did)), got, timeout=30, auth="keys")

    def _npages(self) -> int:
        return max(1, len(self.cuts) - 1)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        ttl = self.doc.get("title") or self.doc.get("filename") or "Document"
        d.header(self.app.fit_text(ttl, BOLD, 13, DW - 360))
        if self.loading and not self.md:
            d.text_box(SANS, 11.5, MARGIN, HEADER_H + 140, DW - 2 * MARGIN, 50, CENTRE, DARK, "Loading Markdown\u2026")
        elif self.err and not self.md:
            d.text_box(SANS, 11.0, MARGIN, HEADER_H + 140, DW - 2 * MARGIN, 50, CENTRE, DARK, self.err)
        elif self.md:
            y0, y1 = self.cuts[self.page], self.cuts[self.page + 1]
            d.rich(MARGIN, READ_TOP, DW - 2 * MARGIN, self.md, READ_PT, y0, y1, 0)

        # Footer bar: Pages (N) | page indicator | Chat | Trash
        fy, fh = DH - 70.0, 54.0
        d.hline(MARGIN, DW - MARGIN, fy - 10, 1.2, LIGHT)
        pc = max(1, int(self.doc.get("page_count") or 1))
        pw = 154.0
        d.round_frame(MARGIN, fy, pw, fh, fh / 2.0, 2.0, BLACK)
        d.text_box(SEMI, 9.5, MARGIN, fy, pw, fh, CENTRE, BLACK, "Pages (%d)" % pc)
        d.hot(self.HOT_PAGES, MARGIN, fy, pw, fh, fh / 2.0)

        np = self._npages()
        d.text_box(SANS, 9.5, MARGIN + pw + 10, fy, DW - 2 * MARGIN - pw - 210, fh, CENTRE, DARK,
                   "%d / %d" % (self.page + 1, np))

        tw = 56.0
        tx = DW - MARGIN - tw
        d.round_frame(tx, fy, tw, fh, fh / 2.0, 2.0, BLACK)
        _icon_trash(d, tx + tw / 2.0, fy + fh / 2.0, 32.0, BLACK)
        d.hot(self.HOT_DEL, tx, fy, tw, fh, fh / 2.0)

        cw = 116.0
        cx = tx - cw - 14.0
        d.round_frame(cx, fy, cw, fh, fh / 2.0, 2.0, BLACK)
        d.text_box(SEMI, 9.5, cx, fy, cw, fh, CENTRE, BLACK, "Chat")
        d.hot(self.HOT_CHAT, cx, fy, cw, fh, fh / 2.0)

    def _delete_confirmed(self) -> None:
        fs: FilesStore = self.app.files_store
        did = self.doc["id"]
        def done(r):
            fs.docs = [x for x in fs.docs if x.get("id") != did]
            fs._save_docs()
            try: os.unlink(fs.md_path(did))
            except OSError: pass
            self.app.toast("Deleted")
            self.app.pop()
        if fs.preview:
            done(None)
            return
        self.app.https("%s/ocr/docs/%s" % (fs.base_url(), urllib.parse.quote(did)), done, method="DELETE", timeout=20, auth="keys")

    def event(self, e: Ev) -> None:
        fs: FilesStore = self.app.files_store
        res = pager_event(e, self.page, self._npages(), PG_POP)
        if res is not None:
            if res == -1:
                self.app.pop()
            else:
                self.page = res
                fs.save_place(self.doc["id"], self.page)
                self.app.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
        elif e.hot == self.HOT_PAGES:
            self.app.push(FilePagesScreen, self.doc)
        elif e.hot == self.HOT_CHAT and self.md:
            ttl = self.doc.get("title") or self.doc.get("filename") or "Document"
            self.app.chat_about(ttl, self.md, key="ocr-" + self.doc["id"])
        elif e.hot == self.HOT_DEL:
            kit.Confirm.ask(self.app, e, "Delete this document?",
                            "Removed from ABVStudio and this slate.", self._delete_confirmed, yes="Delete")


class FilePagesScreen(Screen):
    name = "papers_file_pages"

    def __init__(self, app: App, doc: dict[str, Any]):
        super().__init__(app)
        self.doc = dict(doc)
        self.idx = 0
        self.loading = False
        self.err = ""

    def _count(self) -> int:
        return max(1, int(self.doc.get("page_count") or 1))

    def enter(self) -> None:
        self.idx = 0
        self._ensure_page()

    def _ensure_page(self) -> None:
        fs: FilesStore = self.app.files_store
        pnum = self.idx + 1
        dst = fs.page_path(self.doc["id"], pnum)
        if os.path.isfile(dst) or fs.preview:
            self.loading = False
            self.err = ""
            return
        if not self.app.is_online():
            self.err = "Offline \u00b7 page not cached"
            return
        self.loading = True
        self.err = ""
        fs.ensure_dirs()
        def got(r):
            self.loading = False
            if not r.ok:
                self.err = "Couldn't load page %d (%s)" % (pnum, r.error or r.status)
            if self.app.visible:
                self.app.redraw(RD_FULL)
        self.app.https("%s/ocr/docs/%s/pages/%d.jpg" % (fs.base_url(), urllib.parse.quote(self.doc["id"]), pnum),
                       got, save=dst, timeout=30, auth="keys")

    def draw(self, d: Draw) -> None:
        fs: FilesStore = self.app.files_store
        d.clear(WHITE)
        d.header("Page %d of %d" % (self.idx + 1, self._count()))
        dst = fs.page_path(self.doc["id"], self.idx + 1)
        if os.path.isfile(dst):
            d.image(dst, MARGIN, HEADER_H + 10, DW - 2 * MARGIN, DH - HEADER_H - 86, mode=0)
        elif self.loading:
            d.text_box(SANS, 11.5, MARGIN, DH / 2 - 30, DW - 2 * MARGIN, 50, CENTRE, DARK, "Loading scan page\u2026")
        elif self.err:
            d.text_box(SANS, 11.0, MARGIN, DH / 2 - 30, DW - 2 * MARGIN, 50, CENTRE, DARK, self.err)
        else:
            d.text_box(SANS, 11.0, MARGIN, DH / 2 - 30, DW - 2 * MARGIN, 50, CENTRE, DARK, "Preview scan page")
        d.pager(DH - 70.0, self.idx, self._count())
        d.dock_pages(self.idx, self._count())

    def event(self, e: Ev) -> None:
        res = pager_event(e, self.idx, self._count(), PG_POP)
        if res is not None:
            if res == -1:
                self.app.pop()
            else:
                self.idx = res
                self._ensure_page()
                self.app.redraw(RD_FULL)
            return
        if e.type == "tap" and e.hot == HOT_BACK:
            self.app.pop()
