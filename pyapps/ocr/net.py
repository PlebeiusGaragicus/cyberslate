"""
net.py — OCR's network client for ABVStudio's /ocr API (via the GPU broker).

Every request goes through app.https(..., auth="keys"): rossini attaches the granted Bearer key
(SECRETS/grants/ocr -> photos.env / storytime.env / llm.env / voice.env) only to ABVStudio's host.
Small uploads (<= 12 MB) go in one POST /ocr/docs; larger PDFs use chunked /ocr/uploads in 8 MB pieces.
"""
from __future__ import annotations

import json
import os
import re
import urllib.parse

DEFAULT_STUDIO = "https://api.abvstudio.net"
_ORIGIN_RE = re.compile(r"^(https?)://([^/?#]+)")
ALLOWED_EXTS = {".pdf", ".png", ".jpg", ".jpeg", ".webp", ".gif", ".bmp", ".tif", ".tiff", ".heic", ".heif", ".hif"}
DIRECT_MAX = 12 * 1024 * 1024   # single POST; larger PDFs go in CHUNK_BYTES pieces
CHUNK_BYTES = 8 * 1024 * 1024
UPLOAD_MAX = 200 * 1024 * 1024


def _quote(s: str) -> str:
    return urllib.parse.quote(str(s), safe="")


def _origin(url: str) -> str:
    m = _ORIGIN_RE.match((url or "").strip())
    return "%s://%s" % (m.group(1), m.group(2)) if m else ""


def is_ocr_file(path: str) -> bool:
    _, ext = os.path.splitext(path)
    return ext.lower() in ALLOWED_EXTS


class OcrNet:
    def __init__(self, app) -> None:
        self.app = app
        self.root = app.data
        for sub in ("md", "pages", "outbox"):
            os.makedirs(os.path.join(self.root, sub), exist_ok=True)
        self.tone = "color" if app.hello.get("color") else "eink"
        self._base: str | None = None

    def base(self) -> str:
        if self._base is not None:
            return self._base
        u = self.app.secret_env("llm.env", "STUDIO_URL")
        if not u:
            u = _origin(self.app.secret_env("photos.env", "PHOTOS_URL"))
        if not u:
            u = _origin(self.app.secret_env("storytime.env", "STORY_URL"))
        self._base = ((u or DEFAULT_STUDIO).rstrip("/")) + "/ocr"
        return self._base

    def _err(self, r) -> str:
        if r.refused or r.status in (401, 403):
            return "ABVStudio refused the key"
        if r.status:
            try:
                j = r.json()
                if isinstance(j, dict):
                    msg = str(j.get("detail") or (j.get("error") or {}).get("message") or "").strip()
                    if msg:
                        return msg[:140]
            except Exception:
                pass
            return "ABVStudio error %d" % r.status
        err = str(getattr(r, "error", "") or "")
        if err.startswith("No key") or "aren't for" in err or "grant" in err.lower():
            return "No API key — tap Set up to LocalSend one"
        return "Can't reach ABVStudio"

    def _json(self, method: str, path: str, cb, body=None, timeout: int = 30) -> None:
        url = self.base() + path

        def got(r):
            if r.ok:
                try:
                    data = r.json()
                except Exception as exc:
                    cb(False, None, "Bad JSON: %s" % exc, r.status)
                    return
                cb(True, data, "", r.status)
            else:
                cb(False, None, self._err(r), r.status)

        self.app.https(url, got, method=method, body=body, auth="keys", timeout=timeout)

    # ---- local cache paths ----
    def docs_cache_path(self) -> str:
        return os.path.join(self.root, "docs.json")

    def md_path(self, doc_id: str) -> str:
        return os.path.join(self.root, "md", "%s.md" % doc_id)

    def page_path(self, doc_id: str, page_num: int) -> str:
        return os.path.join(self.root, "pages", "%s_p%03d.jpg" % (doc_id, page_num))

    def load_cached_docs(self) -> list[dict]:
        p = self.docs_cache_path()
        if not os.path.isfile(p):
            return []
        try:
            data = json.load(open(p, encoding="utf-8"))
            return data if isinstance(data, list) else []
        except Exception:
            return []

    def save_cached_docs(self, docs: list[dict]) -> None:
        p = self.docs_cache_path()
        tmp = p + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(docs, f)
        os.replace(tmp, p)

    def load_cached_md(self, doc_id: str) -> str | None:
        p = self.md_path(doc_id)
        if not os.path.isfile(p):
            return None
        try:
            return open(p, encoding="utf-8").read()
        except OSError:
            return None

    def save_cached_md(self, doc_id: str, md: str) -> None:
        p = self.md_path(doc_id)
        tmp = p + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            f.write(md)
        os.replace(tmp, p)

    def drop_local(self, doc_id: str) -> None:
        try:
            os.remove(self.md_path(doc_id))
        except OSError:
            pass
        pdir = os.path.join(self.root, "pages")
        prefix = "%s_p" % doc_id
        for fn in os.listdir(pdir) if os.path.isdir(pdir) else []:
            if fn.startswith(prefix):
                try:
                    os.remove(os.path.join(pdir, fn))
                except OSError:
                    pass

    # ---- remote calls ----
    def list_docs(self, cb) -> None:
        def done(ok, data, err, _code):
            if ok and isinstance(data, dict) and isinstance(data.get("docs"), list):
                self.save_cached_docs(data["docs"])
                cb(True, data["docs"], data, "")
            else:
                cb(False, None, None, err or "Could not load OCR list")

        self._json("GET", "/docs", done, timeout=25)

    def get_doc(self, doc_id: str, cb) -> None:
        self._json("GET", "/docs/%s" % _quote(doc_id),
                   lambda ok, d, e, _: cb(ok, (d or {}).get("doc") if isinstance(d, dict) else None, e),
                   timeout=20)

    def fetch_markdown(self, doc_id: str, cb) -> None:
        url = self.base() + "/docs/%s/markdown" % _quote(doc_id)

        def got(r):
            if r.ok:
                md = r.text if isinstance(r.text, str) else (r.data or b"").decode("utf-8", "replace")
                self.save_cached_md(doc_id, md)
                cb(True, md, "")
            else:
                cb(False, None, self._err(r))

        self.app.https(url, got, method="GET", auth="keys", timeout=45, max_bytes=8 << 20)

    def fetch_page(self, doc_id: str, page_num: int, cb, w: int = 760) -> None:
        dst = self.page_path(doc_id, page_num)
        if os.path.isfile(dst) and os.path.getsize(dst) > 0:
            cb(True, dst, "")
            return
        url = self.base() + "/docs/%s/pages/%d.jpg?w=%d&tone=%s&q=86" % (_quote(doc_id), page_num, w, self.tone)

        def got(r):
            if r.ok and os.path.isfile(dst) and os.path.getsize(dst) > 0:
                cb(True, dst, "")
            else:
                cb(False, None, self._err(r))

        self.app.https(url, got, method="GET", save=dst, auth="keys", timeout=45, max_bytes=8 << 20)

    def retry_doc(self, doc_id: str, mode: str, cb) -> None:
        self.drop_local(doc_id)
        self._json("POST", "/docs/%s/retry" % _quote(doc_id),
                   lambda ok, d, e, _: cb(ok, d, e), body={"mode": mode}, timeout=25)

    def delete_doc(self, doc_id: str, cb) -> None:
        def done(ok, _d, err, _code):
            if ok:
                self.drop_local(doc_id)
            cb(ok, err)

        self._json("DELETE", "/docs/%s" % _quote(doc_id), done, timeout=25)

    def upload_file(self, path: str, cb, on_progress=None, mode: str = "two_stage") -> None:
        """Upload a local PDF or image to ABVStudio and enqueue OCR. Uses single POST <= 12 MB, else chunked."""
        if not os.path.isfile(path):
            cb(False, None, "File missing")
            return
        size = os.path.getsize(path)
        name = os.path.basename(path)
        if size <= 0:
            cb(False, None, "Empty file")
            return
        if size > UPLOAD_MAX:
            cb(False, None, "File exceeds 200 MB")
            return

        if size <= DIRECT_MAX:
            try:
                data = open(path, "rb").read()
            except OSError as exc:
                cb(False, None, str(exc))
                return
            if on_progress:
                on_progress(0, size)
            self._json(
                "POST",
                "/docs?name=%s&mode=%s" % (_quote(name[:160]), _quote(mode)),
                lambda ok, d, e, _: cb(ok, d, e),
                body=data,
                timeout=120,
            )
            return

        # Chunked upload for large PDFs.
        def started(ok, d, err, _code):
            if not ok or not isinstance(d, dict) or not d.get("id"):
                cb(False, None, err or "Could not start upload")
                return
            up_id = d["id"]
            send_piece(up_id, 0)

        def send_piece(up_id: str, offset: int) -> None:
            if on_progress:
                on_progress(offset, size)
            if offset >= size:
                self._json("POST", "/uploads/%s/commit" % _quote(up_id),
                           lambda ok, d, e, _: cb(ok, d, e), body={}, timeout=60)
                return
            try:
                with open(path, "rb") as f:
                    f.seek(offset)
                    chunk = f.read(CHUNK_BYTES)
            except OSError as exc:
                cb(False, None, str(exc))
                return
            if not chunk:
                self._json("POST", "/uploads/%s/commit" % _quote(up_id),
                           lambda ok, d, e, _: cb(ok, d, e), body={}, timeout=60)
                return

            def sent(ok, d, err, code):
                if ok and isinstance(d, dict):
                    send_piece(up_id, int(d.get("got") or (offset + len(chunk))))
                elif code == 409 and isinstance(d, dict) and "got" in d:
                    send_piece(up_id, int(d["got"]))
                else:
                    cb(False, None, err or "Upload failed")

            self._json("PUT", "/uploads/%s?offset=%d" % (_quote(up_id), offset),
                       sent, body=chunk, timeout=120)

        self._json("POST", "/uploads", started, body={"name": name[:160], "size": size, "mode": mode}, timeout=30)
