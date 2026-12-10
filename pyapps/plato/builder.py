"""
builder.py — Book/dossier lesson compiler & '+' library import UI for the Academy (2026-12-09).

Two backends, one interface:
  1. ABVStudio background compiler (default when Studio grant is active): uploads the EPUB/Markdown source once
     to POST /academy/jobs, then Studio compiles Reading Cards -> Course Blueprint -> Lessons sequentially in the
     background via the GPU broker. The user can close Academy or put the CyberSlate to sleep and reopen anytime
     to approve the Blueprint and pull finished lessons + covers incrementally (just like Images).
  2. Local on-device fallback: when no Studio grant/endpoint is reachable (e.g. offline/standalone), drives
     bookmaker.CompilerJob asynchronously via app.llm_turn with full on-disk checkpointing under app.data/builds/.

Screens:
  AddScreen         Opened by '+' in the Bookshelf header: Build from a Kindle book, Send from phone (LocalSend),
                    or Ask Plato anything.
  BookPickScreen    Lists DRM-free .epub/.txt/.md files from app.device_books(); copies only the chosen file into
                    app.data/imports/ via app.import_book() without opening the mount jail.
  BuildScreen       Shows live progress for a build (with auto-sync on Studio builds), pauses/resumes cleanly,
                    and displays the approved Course Blueprint with incremental Build Lesson N / Build all actions.
"""
import json
import os
import re
import secrets
import shutil
import time
import urllib.parse
from typing import Any

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, PALE, RD_FAST, RD_FLASH, RIGHT, SANS,
    SEMI, WHITE, Draw, Ev,
)

import bookmaker as bm

W = DW - 2 * MARGIN
DEFAULT_STUDIO_ACADEMY = "https://api.abvstudio.net/academy"
ACTIVE_STATUSES = ("uploading", "queued", "researching", "cards", "blueprint", "building")
SAFE_ID = re.compile(r"^[A-Za-z0-9_][A-Za-z0-9_.-]*$")

HOT_PICK_BOOK = 10
HOT_LOCALSEND = 11
HOT_ASK_PLATO = 12
HOT_BUILD_ONE = 20
HOT_BUILD_ALL = 21
HOT_PAUSE_RUN = 22
HOT_RESUME_RUN = 23
HOT_PREV_P = 24
HOT_NEXT_P = 25
HOT_DEL_BUILD = 26
HOT_REFRESH = 27
HOT_BOOK0 = 100


def done_unit_set(m: dict) -> "set[int]":
    """Return the set of completed 0-based unit indices from a build meta dict (supports list[int] or legacy int)."""
    du = m.get("done_units")
    if isinstance(du, list):
        return {int(x) for x in du if isinstance(x, int) and x >= 0}
    if isinstance(du, int) and du > 0:
        return set(range(du))
    return set()


def _http_err(r) -> str:
    if getattr(r, "refused", False) or getattr(r, "status", 0) in (401, 403):
        return "ABVStudio refused the key"
    st = getattr(r, "status", 0)
    if st:
        msg = ""
        try:
            j = r.json()
            if isinstance(j, dict):
                msg = str(j.get("error") or j.get("detail") or "")
                if isinstance(j.get("error"), dict):
                    msg = str(j["error"].get("message") or "")
        except Exception:
            pass
        return msg or ("Studio error %d" % st)
    err = str(getattr(r, "error", "") or "")
    if err.startswith("No key") or "aren't for" in err:
        return "No Studio key"
    return "Can't reach ABVStudio"


class BuildManager:
    """Manages ABVStudio background builds (mirrored in app.data/builds/srv-<id>/) and local fallback builds."""

    def __init__(self, app) -> None:
        self.app = app
        self.root = os.path.join(app.data, "builds")
        os.makedirs(self.root, exist_ok=True)
        self.active_slug = ""
        self.job_id: "int | None" = None
        self._gen = 0
        self._syncing = False
        self._downloading: "set[str]" = set()
        self._cover_dl: "set[str]" = set()
        self.remote_supported: "bool | None" = None   # None=unknown, True=ABVStudio /academy live, False=local fallback
        self.last_sync_err = ""

    def remote_base(self) -> str:
        """ABVStudio /academy endpoint URL, or '' in preview/shot mode or when Studio /academy is unsupported."""
        if getattr(self.app, "preview", False) or self.remote_supported is False:
            return ""
        for fn, key in (
            ("voice.env", "ACADEMY_URL"),
            ("llm.env", "ACADEMY_URL"),
            ("llm.env", "LLM_URL"),
            ("llm.env", "URL"),
            ("voice.env", "VOICE_URL"),
        ):
            try:
                u = (self.app.secret_env(fn, key) or "").strip()
            except Exception:
                u = ""
            if not u:
                continue
            if key == "ACADEMY_URL":
                return u.rstrip("/")
            p = urllib.parse.urlsplit(u)
            if p.scheme in ("http", "https") and p.netloc:
                return "%s://%s/academy" % (p.scheme, p.netloc)
        return DEFAULT_STUDIO_ACADEMY

    def _is_unsupported_resp(self, r) -> bool:
        err = str(getattr(r, "error", "") or "")
        return getattr(r, "status", 0) == 404 or err.startswith("No key") or "aren't for" in err

    def bdir(self, slug: str) -> str:
        return os.path.join(self.root, slug)

    def load_meta(self, slug: str) -> "dict | None":
        p = os.path.join(self.bdir(slug), "meta.json")
        try:
            with open(p, encoding="utf-8") as f: return json.load(f)
        except (OSError, ValueError):
            return None

    def save_meta(self, slug: str, meta: dict) -> None:
        d = self.bdir(slug)
        os.makedirs(d, exist_ok=True)
        p = os.path.join(d, "meta.json")
        with open(p + ".tmp", "w", encoding="utf-8") as f:
            json.dump(meta, f, ensure_ascii=False, indent=1)
        os.replace(p + ".tmp", p)

    def load_stage(self, slug: str, key: str):
        p = os.path.join(self.bdir(slug), key + ".json")
        if not os.path.exists(p): return None
        try:
            with open(p, encoding="utf-8") as f: return json.load(f)
        except (OSError, ValueError):
            return None

    def save_stage(self, slug: str, key: str, val: Any) -> None:
        p = os.path.join(self.bdir(slug), key + ".json")
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p + ".tmp", "w", encoding="utf-8") as f:
            json.dump(val, f, ensure_ascii=False, indent=1)
        os.replace(p + ".tmp", p)

    def list_builds(self) -> "list[dict]":
        """All incomplete or plan-ready builds (finished ones appear as books on the shelf directly)."""
        out = []
        if not os.path.isdir(self.root): return out
        for name in sorted(os.listdir(self.root)):
            if name.startswith("."): continue
            m = self.load_meta(name)
            if m and m.get("status") != "done":
                out.append(m)
        out.sort(key=lambda x: -float(x.get("updated", 0)))
        return out

    # ---- ABVStudio remote sync, upload & artifact pulling ----

    def _apply_remote_job(self, j: dict, base: str) -> bool:
        """Mirror one server job dict into app.data/builds/srv-<jid>/ and queue any missing lessons or cover."""
        jid = str(j.get("id") or "").strip()
        if not jid or not SAFE_ID.match(jid):
            return False
        slug = "srv-" + jid
        prev = self.load_meta(slug) or {}
        bp = j.get("blueprint") if isinstance(j.get("blueprint"), dict) else None
        if bp:
            self.save_stage(slug, "blueprint", bp)
        cov_slug = bm.slug((bp.get("short") if bp else "") or j.get("title") or j.get("slug") or jid, 28)
        cov_ext = str(j.get("cover_ext") or ".jpg")
        cov_local = os.path.join(self.app.data, "covers", cov_slug + cov_ext)
        meta = {
            "slug": slug,
            "remote": True,
            "remote_id": jid,
            "book_slug": str(j.get("slug") or cov_slug),
            "title": str(j.get("title") or "New course"),
            "by": str(j.get("author") or ""),
            "cover": cov_local if os.path.isfile(cov_local) else str(prev.get("cover") or ""),
            "has_cover": bool(j.get("has_cover")),
            "cover_ext": cov_ext,
            "kind": str(j.get("kind") or "book"),
            "mode": str(j.get("mode") or "understand"),
            "status": str(j.get("status") or "queued"),
            "total_cards": int(j.get("total_cards") or 0),
            "done_cards": int(j.get("done_cards") or 0),
            "total_units": int(j.get("total_units") or 0),
            "done_units": list(j.get("done_units") or []),
            "target_units": list(j.get("target_units") or []),
            "artifacts": list(j.get("artifacts") or []),
            "note": str(j.get("note") or ""),
            "error": str(j.get("error") or ""),
            "updated": float(j.get("updated") or time.time()),
        }
        changed = (
            prev.get("status") != meta["status"]
            or prev.get("note") != meta["note"]
            or prev.get("done_cards") != meta["done_cards"]
            or prev.get("done_units") != meta["done_units"]
            or prev.get("total_units") != meta["total_units"]
            or len(prev.get("artifacts") or []) != len(meta["artifacts"])
        )
        self.save_meta(slug, meta)

        # Pull book cover if Studio extracted one from the EPUB and we don't have it yet
        if meta["has_cover"] and not os.path.isfile(cov_local) and jid not in self._cover_dl:
            self._download_cover(base, jid, cov_slug, cov_ext, str(j.get("slug") or ""))

        # Pull any newly finished lesson artifacts incrementally (even for 'done' jobs!)
        art_dir = os.path.join(self.app.data, "artifacts")
        os.makedirs(art_dir, exist_ok=True)
        for a in meta["artifacts"]:
            if not isinstance(a, dict): continue
            aid = str(a.get("id") or "").strip()
            fname = str(a.get("file") or (aid + ".json")).strip()
            if not aid or not SAFE_ID.match(aid) or not fname.endswith(".json"):
                continue
            dst = os.path.join(art_dir, fname)
            if not os.path.isfile(dst) and aid not in self._downloading:
                self._download_artifact(base, jid, aid, fname, str(a.get("title") or aid), cov_local)
        return changed

    def _copy_cover_aliases(self, src_cov: str, names: "list[str]") -> None:
        if not src_cov or not os.path.isfile(src_cov):
            return
        ext = os.path.splitext(src_cov)[1] or ".jpg"
        cdir = os.path.join(self.app.data, "covers")
        os.makedirs(cdir, exist_ok=True)
        for nm in names:
            s = bm.slug(nm or "", 28)
            if not s: continue
            dst = os.path.join(cdir, s + ext)
            if os.path.abspath(dst) != os.path.abspath(src_cov) and not os.path.isfile(dst):
                try: shutil.copy2(src_cov, dst)
                except OSError: pass

    def _download_cover(self, base: str, jid: str, cov_slug: str, cov_ext: str, alt_slug: str) -> None:
        self._cover_dl.add(jid)
        cdir = os.path.join(self.app.data, "covers")
        os.makedirs(cdir, exist_ok=True)
        tmp = os.path.join(cdir, ".cov-%s.tmp" % jid)
        dst = os.path.join(cdir, cov_slug + (cov_ext or ".jpg"))

        def got(r):
            self._cover_dl.discard(jid)
            if not r.ok or not os.path.isfile(tmp) or os.path.getsize(tmp) < 64:
                try: os.unlink(tmp)
                except OSError: pass
                return
            try:
                os.replace(tmp, dst)
                self._copy_cover_aliases(dst, [alt_slug])
                m = self.load_meta("srv-" + jid)
                if m:
                    m["cover"] = dst
                    self.save_meta("srv-" + jid, m)
                self._notify()
            except OSError:
                pass

        self.app.https("%s/jobs/%s/cover" % (base, urllib.parse.quote(jid, safe="")), got,
                       method="GET", save=tmp, auth="keys", timeout=30)

    def _download_artifact(self, base: str, jid: str, aid: str, fname: str, title: str, cov_local: str) -> None:
        self._downloading.add(aid)
        art_dir = os.path.join(self.app.data, "artifacts")
        os.makedirs(art_dir, exist_ok=True)
        tmp = os.path.join(art_dir, ".dl-%s.tmp" % aid)
        dst = os.path.join(art_dir, fname)

        def got(r):
            self._downloading.discard(aid)
            if not r.ok or not os.path.isfile(tmp):
                try: os.unlink(tmp)
                except OSError: pass
                return
            try:
                with open(tmp, encoding="utf-8") as f:
                    art = json.load(f)
                if not isinstance(art, dict) or not art.get("id") or not art.get("parts"):
                    raise ValueError("incomplete lesson json")
                os.replace(tmp, dst)
            except (OSError, ValueError) as e:
                self.app.logm("academy pull %s failed: %s" % (aid, e))
                try: os.unlink(tmp)
                except OSError: pass
                return
            # Ensure book cover matches the finished lesson's shelf title/short too
            src_book = (art.get("sources") or {}).get(art.get("book", ""), {})
            self._copy_cover_aliases(cov_local, [
                str(src_book.get("short") or ""),
                str(src_book.get("title") or ""),
            ])
            self.app.reload_arts()
            self.app.toast("Ready: %s" % (art.get("title") or title))
            self.app.logm("academy: pulled lesson %s from Studio" % aid)
            self._notify()

        self.app.https("%s/jobs/%s/artifacts/%s" % (base, urllib.parse.quote(jid, safe=""), urllib.parse.quote(aid, safe="")),
                       got, method="GET", save=tmp, auth="keys", timeout=45)

    def sync_remote(self, on_done=None, quiet: bool = True) -> None:
        """Pull all ABVStudio Academy jobs, refresh local shadow build state, and download newly ready lessons."""
        base = self.remote_base()
        if not base or self._syncing:
            if on_done: on_done(False)
            return
        self._syncing = True

        def got(r):
            self._syncing = False
            if not r.ok:
                if self._is_unsupported_resp(r):
                    self.remote_supported = False
                else:
                    self.last_sync_err = _http_err(r)
                    if not quiet:
                        self.app.toast(self.last_sync_err)
                if on_done: on_done(False)
                return
            try:
                data = r.json()
                jobs = data.get("jobs") if isinstance(data, dict) else None
                if not isinstance(jobs, list):
                    raise ValueError("missing jobs list")
            except Exception as e:
                self.last_sync_err = "bad studio response: %s" % e
                if on_done: on_done(False)
                return

            self.remote_supported = True
            self.last_sync_err = ""
            live_slugs = set()
            changed = False
            for j in jobs:
                if isinstance(j, dict) and j.get("id"):
                    live_slugs.add("srv-" + str(j["id"]))
                    if self._apply_remote_job(j, base):
                        changed = True

            # Remove local shadow dirs for jobs deleted on Studio
            if os.path.isdir(self.root):
                for name in list(os.listdir(self.root)):
                    if name.startswith("srv-") and name not in live_slugs:
                        try:
                            shutil.rmtree(os.path.join(self.root, name))
                            changed = True
                        except OSError:
                            pass
            if changed:
                self._notify()
            if on_done: on_done(True)

        self.app.https("%s/jobs" % base, got, method="GET", auth="keys", timeout=20)

    def _retarget_build_screen(self, old_slug: str, new_slug: str) -> None:
        top = self.app.top()
        if isinstance(top, BuildScreen) and top.slug == old_slug:
            top.slug = new_slug
            top.start_poll()

    def start_ask(self, brief: dict, on_done) -> None:
        """Try handing an Ask Plato Curiosity Brief to ABVStudio POST /academy/jobs/ask (fire-and-forget).
        Calls on_done(True, srv_slug) on 202, or on_done(False, '') when Studio isn't configured/reachable
        so ask.py transparently falls back to on-device web research + compilation."""
        base = self.remote_base()
        if not base:
            on_done(False, "")
            return
        payload = {"brief": brief, "model": self.app.settings.model or ""}

        def got(r):
            if r.ok:
                try:
                    j = r.json()
                    jid = str(j.get("id") or "").strip()
                    if not jid:
                        raise ValueError("missing job id")
                except Exception:
                    on_done(False, "")
                    return
                self.remote_supported = True
                self._apply_remote_job(j, base)
                self.app.logm("academy: ask brief -> Studio job %s" % jid)
                self._notify()
                on_done(True, "srv-" + jid)
                return
            if self._is_unsupported_resp(r):
                # Only disable remote_supported on missing key/grant; 404 may just mean older Studio without /jobs/ask
                err = str(getattr(r, "error", "") or "")
                if err.startswith("No key") or "aren't for" in err:
                    self.remote_supported = False
            on_done(False, "")

        self.app.https("%s/jobs/ask" % base, got, method="POST", body=payload, auth="keys", timeout=20)

    def start_source(self, src_path: str, title: str = "", kind: str = "book", mode: str = "understand",
                     auto_build_first: bool = False) -> "tuple[str, str]":
        """Validate SRC_PATH, then upload to ABVStudio /academy/jobs (or fall back locally if Studio is unavailable)."""
        try:
            book = bm.read_source(src_path)
        except bm.NotABook as e:
            return "", str(e)
        if title: book["title"] = title
        base = self.remote_base()
        if base:
            return self._start_remote_upload(base, src_path, book, kind=kind, mode=mode,
                                             auto_build_first=auto_build_first)
        return self._start_local_source(src_path, book, kind=kind, mode=mode, auto_build_first=auto_build_first)

    def _start_remote_upload(self, base: str, src_path: str, book: bm.Book, *, kind: str, mode: str,
                             auto_build_first: bool) -> "tuple[str, str]":
        try:
            with open(src_path, "rb") as f:
                raw = f.read()
        except OSError as e:
            return "", "Could not read source: %s" % e

        up_slug = "up-" + secrets.token_hex(4)
        book_slug = bm.slug(book["title"], 28)
        cov_path = bm.extract_epub_cover(src_path, os.path.join(self.app.data, "covers"), book_slug)
        meta = {
            "slug": up_slug,
            "remote": True,
            "remote_id": "",
            "book_slug": book_slug,
            "title": book["title"],
            "by": book.get("by", ""),
            "source_path": src_path,
            "cover": cov_path,
            "kind": kind,
            "mode": mode,
            "auto_build_first": bool(auto_build_first),
            "status": "uploading",
            "total_cards": 1,
            "done_cards": 0,
            "total_units": 0,
            "done_units": [],
            "target_units": [],
            "note": "Uploading to ABVStudio (%.1f MB)…" % (len(raw) / 1e6) if len(raw) >= 100000 else "Uploading to ABVStudio…",
            "error": "",
            "updated": time.time(),
        }
        self.save_meta(up_slug, meta)
        self._send_upload(base, up_slug, raw, meta)
        return up_slug, ""

    def _send_upload(self, base: str, up_slug: str, raw: bytes, meta: dict) -> None:
        qs = urllib.parse.urlencode({
            "filename": os.path.basename(meta.get("source_path") or "source.md"),
            "title": meta.get("title") or "",
            "kind": meta.get("kind") or "book",
            "mode": meta.get("mode") or "understand",
            "model": self.app.settings.model or "",
            "auto_build": "1" if meta.get("auto_build_first") else "0",
        })
        url = "%s/jobs?%s" % (base, qs)

        def got(r):
            if r.ok:
                try:
                    j = r.json()
                    jid = str(j.get("id") or "").strip()
                    if not jid:
                        raise ValueError("missing job id")
                except Exception as e:
                    self._fail(up_slug, "Studio reply invalid: %s" % e)
                    return
                self.remote_supported = True
                srv_slug = "srv-" + jid
                self._apply_remote_job(j, base)
                if meta.get("cover"):
                    m2 = self.load_meta(srv_slug)
                    if m2 and not m2.get("cover"):
                        m2["cover"] = meta["cover"]
                        self.save_meta(srv_slug, m2)
                try: shutil.rmtree(self.bdir(up_slug))
                except OSError: pass
                self._retarget_build_screen(up_slug, srv_slug)
                self.app.logm("academy: uploaded %s -> Studio job %s" % (meta.get("title"), jid))
                self._notify()
                return

            if self._is_unsupported_resp(r):
                # Server doesn't have /academy or no Studio grant -> seamless local on-device fallback
                self.remote_supported = False
                src = meta.get("source_path") or ""
                try: shutil.rmtree(self.bdir(up_slug))
                except OSError: pass
                try:
                    book = bm.read_source(src)
                    if meta.get("title"): book["title"] = meta["title"]
                    loc_slug, err = self._start_local_source(
                        src, book, kind=meta.get("kind", "book"), mode=meta.get("mode", "understand"),
                        auto_build_first=bool(meta.get("auto_build_first")),
                    )
                    if loc_slug:
                        self._retarget_build_screen(up_slug, loc_slug)
                        self._notify()
                        return
                    self.app.toast(err or "Local build failed")
                except Exception as e:
                    self.app.toast(str(e))
                return

            self._fail(up_slug, "Upload failed (%s) — tap Retry" % _http_err(r))

        self.app.https(url, got, method="POST", body=raw, auth="keys", timeout=120)

    def _start_local_source(self, src_path: str, book: bm.Book, *, kind: str, mode: str,
                            auto_build_first: bool) -> "tuple[str, str]":
        index = bm.BookIndex(book)
        slug = bm.slug(book["title"], 28)
        cov_path = bm.extract_epub_cover(src_path, os.path.join(self.app.data, "covers"), slug)
        meta = {
            "slug": slug,
            "remote": False,
            "title": book["title"],
            "by": book.get("by", ""),
            "source_path": src_path,
            "cover": cov_path,
            "kind": kind,
            "mode": mode,
            "status": "cards",
            "total_cards": len(index.chunks),
            "done_cards": 0,
            "total_units": 0,
            "done_units": [],
            "target_units": [0] if auto_build_first else [],
            "note": "Indexed into %d chunks (%d words)" % (len(index.chunks), bm.words(book)),
            "error": "",
            "updated": time.time(),
        }
        self.save_meta(slug, meta)
        self.save_stage(slug, "index", {
            "title": book["title"], "by": book["by"], "year": book["year"], "file": book["file"],
            "chunks": index.chunks,
        })
        self.resume(slug)
        return slug, ""

    def pause_build(self, slug: str) -> None:
        m = self.load_meta(slug)
        if m and m.get("remote_id"):
            base = self.remote_base()
            if not base: return
            jid = m["remote_id"]
            m["status"] = "paused"
            m["note"] = "Pausing on Studio…"
            m["updated"] = time.time()
            self.save_meta(slug, m); self._notify()

            def got(r):
                if r.ok:
                    try: self._apply_remote_job(r.json(), base)
                    except Exception: pass
                else:
                    self.app.toast(_http_err(r))
                self._notify()

            self.app.https("%s/jobs/%s/pause" % (base, urllib.parse.quote(jid, safe="")), got,
                           method="POST", auth="keys", timeout=20)
            return
        if self.active_slug == slug or not slug:
            self.stop_active()

    def stop_active(self) -> None:
        self._gen += 1
        if self.job_id is not None:
            try: self.app.cancel(self.job_id)
            except Exception: pass
            self.job_id = None
        if self.active_slug:
            m = self.load_meta(self.active_slug)
            if m and m.get("status") in ("cards", "blueprint", "building"):
                m["status"] = "paused"
                m["note"] = "Paused — tap Resume to continue"
                m["updated"] = time.time()
                self.save_meta(self.active_slug, m)
        self.active_slug = ""
        self._notify()

    def delete_build(self, slug: str) -> None:
        m = self.load_meta(slug)
        if m and m.get("remote_id"):
            base = self.remote_base()
            jid = m["remote_id"]
            if base:
                self.app.https("%s/jobs/%s" % (base, urllib.parse.quote(jid, safe="")), lambda _r: None,
                               method="DELETE", auth="keys", timeout=20)
        if self.active_slug == slug:
            self.stop_active()
        d = self.bdir(slug)
        if os.path.isdir(d):
            try: shutil.rmtree(d)
            except OSError: pass
        self._notify()

    def build_units(self, slug: str, indices: "list[int]", build_all: bool = False) -> None:
        m = self.load_meta(slug)
        if not m: return
        if m.get("remote_id"):
            base = self.remote_base()
            if not base:
                self.app.toast("Can't reach ABVStudio"); return
            jid = m["remote_id"]
            m["status"] = "building"
            m["error"] = ""
            m["note"] = "Starting on Studio…"
            m["updated"] = time.time()
            self.save_meta(slug, m); self._notify()
            payload = {"all": True} if build_all else {"units": list(dict.fromkeys(indices))}

            def got(r):
                if r.ok:
                    try: self._apply_remote_job(r.json(), base)
                    except Exception: pass
                else:
                    self.app.toast(_http_err(r))
                    self.sync_remote()
                self._notify()

            self.app.https("%s/jobs/%s/build" % (base, urllib.parse.quote(jid, safe="")), got,
                           method="POST", body=payload, auth="keys", timeout=25)
            return

        m["target_units"] = list(dict.fromkeys(indices))
        m["status"] = "building"
        m["error"] = ""
        m["updated"] = time.time()
        self.save_meta(slug, m)
        self.resume(slug)

    def resume(self, slug: str) -> None:
        m = self.load_meta(slug)
        if not m: return
        # Retry a failed Studio upload
        if slug.startswith("up-") and m.get("source_path"):
            base = self.remote_base()
            if base:
                try:
                    with open(m["source_path"], "rb") as f: raw = f.read()
                except OSError as e:
                    self._fail(slug, str(e)); return
                m["status"], m["error"], m["note"] = "uploading", "", "Retrying upload to ABVStudio…"
                m["updated"] = time.time()
                self.save_meta(slug, m); self._notify()
                self._send_upload(base, slug, raw, m)
                return
        # Resume a remote Studio job
        if m.get("remote_id"):
            base = self.remote_base()
            if not base:
                self.app.toast("Can't reach ABVStudio"); return
            jid = m["remote_id"]
            m["status"] = "queued"
            m["error"] = ""
            m["note"] = "Resuming on Studio…"
            m["updated"] = time.time()
            self.save_meta(slug, m); self._notify()

            def got(r):
                if r.ok:
                    try: self._apply_remote_job(r.json(), base)
                    except Exception: pass
                else:
                    self.app.toast(_http_err(r))
                    self.sync_remote()
                self._notify()

            self.app.https("%s/jobs/%s/resume" % (base, urllib.parse.quote(jid, safe="")), got,
                           method="POST", auth="keys", timeout=20)
            return

        if self.active_slug and self.active_slug != slug:
            self.stop_active()
        try:
            book = bm.read_source(m["source_path"])
            if m.get("title"): book["title"] = m["title"]
            index = bm.BookIndex(book)
        except bm.NotABook as e:
            m["status"], m["error"] = "error", str(e)
            self.save_meta(slug, m); self._notify(); return

        self._gen += 1
        gen = self._gen
        self.active_slug = slug
        m["error"] = ""
        self.save_meta(slug, m)
        self._run_next(gen, slug, book, index)

    def _notify(self) -> None:
        try: self.app.redraw(RD_FAST)
        except Exception: pass

    def _run_next(self, gen: int, slug: str, book: bm.Book, index: bm.BookIndex) -> None:
        if gen != self._gen: return
        m = self.load_meta(slug)
        if not m: return

        # Stage 1: Check which Reading Cards remain
        cards = []
        missing_cid = ""
        for c in index.chunks:
            card = self.load_stage(slug, "cards/%s" % c["id"])
            if card is None:
                if not missing_cid: missing_cid = c["id"]
            else:
                cards.append(card)
        m["done_cards"], m["total_cards"] = len(cards), len(index.chunks)

        model = self.app.settings.model or ""
        job = bm.CompilerJob(
            book, index, rounds=2, reviews=1,
            note=lambda msg: self._note(slug, msg),
            load=lambda k: self.load_stage(slug, k),
            save=lambda k, v: self.save_stage(slug, k, v),
            model=model or "default",
        )

        if missing_cid:
            m["status"] = "cards"
            m["note"] = "Reading chunk %d of %d (%s)…" % (len(cards) + 1, len(index.chunks), missing_cid)
            m["updated"] = time.time()
            self.save_meta(slug, m); self._notify()
            self._drive(gen, slug, job.extract_chunk(missing_cid),
                        lambda res: self._after_step(gen, slug, book, index, res is not None, "card " + missing_cid))
            return

        # Stage 2: Course Blueprint
        bp = self.load_stage(slug, "blueprint")
        if bp is None:
            m["status"] = "blueprint"
            m["note"] = "Designing course blueprint & objectives…"
            m["updated"] = time.time()
            self.save_meta(slug, m); self._notify()
            self._drive(gen, slug, job.blueprint(cards),
                        lambda res: self._after_step(gen, slug, book, index, res is not None, "blueprint"))
            return

        m["total_units"] = len(bp["units"])
        targets = m.get("target_units") or []
        if not targets:
            m["status"] = "plan_ready"
            m["note"] = "Course plan ready (%d lessons) — tap to approve" % len(bp["units"])
            m["updated"] = time.time()
            self.active_slug = ""
            self.save_meta(slug, m); self._notify()
            return

        # Stage 3 & 4: Compile next pending target unit
        art_dir = os.path.join(self.app.data, "artifacts")
        os.makedirs(art_dir, exist_ok=True)
        done_list: "list[int]" = []
        next_k = None
        for k in range(len(bp["units"])):
            marker = self.load_stage(slug, "unit-%02d/artifact_id" % (k + 1))
            if marker and os.path.exists(os.path.join(art_dir, marker["id"] + ".json")):
                done_list.append(k)
        for k in targets:
            if 0 <= k < len(bp["units"]) and k not in done_list:
                next_k = k
                break
        m["done_units"] = done_list

        if next_k is None:
            m["status"] = "done" if len(done_list) >= len(bp["units"]) else "plan_ready"
            m["target_units"] = []
            m["note"] = "%d of %d lessons ready on your bookshelf" % (len(done_list), len(bp["units"]))
            m["updated"] = time.time()
            self.active_slug = ""
            self.save_meta(slug, m)
            self.app.reload_arts()
            self._notify()
            return

        u = bp["units"][next_k]
        m["status"] = "building"
        m["note"] = "Building Lesson %d: %s…" % (next_k + 1, u["title"])
        m["updated"] = time.time()
        self.save_meta(slug, m); self._notify()

        def on_unit(art):
            if gen != self._gen: return
            if art is None:
                self._fail(slug, "Could not compile Lesson %d" % (next_k + 1))
                return
            out_path = os.path.join(art_dir, art["id"] + ".json")
            with open(out_path + ".tmp", "w", encoding="utf-8") as f:
                json.dump(art, f, ensure_ascii=False, indent=1)
            os.replace(out_path + ".tmp", out_path)
            cov = m.get("cover") or ""
            ser = (art.get("series") or "").strip()
            if cov and ser and os.path.isfile(cov):
                ext = os.path.splitext(cov)[1]
                scov = os.path.join(self.app.data, "covers", ser + ext)
                if os.path.abspath(cov) != os.path.abspath(scov):
                    try:
                        os.makedirs(os.path.dirname(scov), exist_ok=True)
                        shutil.copy2(cov, scov)
                    except OSError:
                        pass
            self.save_stage(slug, "unit-%02d/artifact_id" % (next_k + 1), {"id": art["id"]})
            self.app.reload_arts()
            self.app.toast("Ready: %s" % art["title"])
            self._run_next(gen, slug, book, index)

        self._drive(gen, slug, job.compile_unit(bp, next_k, cards), on_unit)

    def _after_step(self, gen: int, slug: str, book: bm.Book, index: bm.BookIndex, ok: bool, label: str) -> None:
        if gen != self._gen: return
        if not ok:
            self._fail(slug, "Failed during %s (tap Resume to retry)" % label)
            return
        self._run_next(gen, slug, book, index)

    def _fail(self, slug: str, msg: str) -> None:
        self.active_slug = ""
        m = self.load_meta(slug)
        if m:
            m["status"], m["error"], m["note"] = "error", msg, msg
            m["updated"] = time.time()
            self.save_meta(slug, m)
        self._notify()

    def _note(self, slug: str, msg: str) -> None:
        self.app.logm("build %s: %s" % (slug, msg))
        m = self.load_meta(slug)
        if m:
            m["note"] = msg[:120]
            m["updated"] = time.time()
            self.save_meta(slug, m)
            self._notify()

    def _drive(self, gen: int, slug: str, gen_obj, done_cb) -> None:
        """Pump a CompilerJob generator asynchronously using app.llm_turn."""
        def step(send_val=None, first=False):
            if gen != self._gen: return
            try:
                q = next(gen_obj) if first else gen_obj.send(send_val)
            except StopIteration as e:
                done_cb(e.value)
                return

            buf: "list[str]" = []
            meta_ans: "dict[str, Any]" = {"s": 0.0}
            t0 = time.monotonic()

            def on(what, v):
                if gen != self._gen: return
                if what == "text": buf.append(str(v or ""))
                elif what in ("message", "usage", "done", "err"): meta_ans[what] = v
                if what in ("done", "err", "stopped"):
                    self.job_id = None
                    meta_ans["text"] = "".join(buf)
                    meta_ans["s"] = round(time.monotonic() - t0, 1)
                    if what == "stopped": meta_ans["err"] = "stopped"
                    step(meta_ans, first=False)

            req = {
                "model": self.app.settings.model or "",
                "system": q["system"],
                "messages": q["messages"],
                "max_tokens": q["max_tokens"],
                "effort": "medium",
                "think": True,
                "cache": True,
            }
            self.job_id = self.app.llm_turn(req, on)

        step(first=True)


# ---- UI: '+' Add Screen, Kindle Book Picker, and Live Build / Blueprint Approval Screen ----

class AddScreen(kit.KitScreen):
    """Opened by '+' in the Bookshelf header: build from a Kindle book, send from phone, or Ask Plato anything."""
    name = "plato_add"

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Add to Academy")
        y = HEADER_H + 28
        cards = [
            (HOT_PICK_BOOK, "Build from a Kindle book",
             "Pick any DRM-free EPUB, Markdown, or text file already on your CyberSlate and turn it into a lesson series."),
            (HOT_LOCALSEND, "Send a book from your phone",
             "Send an EPUB over Wi-Fi with LocalSend. It is also added to your CyberSlate book library for Read Along."),
            (HOT_ASK_PLATO, "Ask Plato anything",
             "Talk out loud with Plato to align on your curiosity, then ground a tailored lesson in open academic sources."),
        ]
        for hot, title, desc in cards:
            h = 204.0
            d.round_rect(MARGIN, y, W, h, 24, WHITE)
            d.round_frame(MARGIN, y, W, h, 24, 3, BLACK)
            d.text_box(BOLD, 14, MARGIN + 26, y + 24, W - 52, 42, LEFT, BLACK, title)
            d.text_wrap(SANS, 10, MARGIN + 26, y + 76, W - 52, 3, 0, LEFT, DARK, desc)
            d.hot_shape(hot, MARGIN, y, W, h, MARGIN, y, W, h, 24)
            y += h + 22

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_PICK_BOOK:
            self.app.push(BookPickScreen); return
        if hot == HOT_LOCALSEND:
            self.app.localsend(kinds=["book"], max_files=1); return
        if hot == HOT_ASK_PLATO:
            import ask
            self.app.push(ask.AskScreen); return

    def other(self, e: Ev) -> None:
        if e.type != "localsend": return
        res = getattr(e, "data", None) or {}
        if res.get("why") != "done": return
        files = res.get("files") or []
        texts = res.get("texts") or []
        imp = os.path.join(self.app.data, "imports")
        os.makedirs(imp, exist_ok=True)
        src = ""
        if files:
            orig = os.path.join(self.app.inbox_dir(), "localsend", files[0])
            dst = os.path.join(imp, files[0])
            try:
                shutil.move(orig, dst)
                src = dst
            except OSError:
                self.app.toast("Could not save received file"); return
        elif texts:
            dst = os.path.join(imp, "note-%d.md" % int(time.time()))
            with open(dst, "w", encoding="utf-8") as f: f.write("\n\n".join(texts))
            src = dst
        if src:
            slug, err = self.app.builder.start_source(src)
            if err: self.app.toast(err)
            else:
                self.app.pop()
                self.app.push(BuildScreen, slug)


class BookPickScreen(kit.KitScreen):
    """Lists DRM-free .epub / .txt / .md files on the Kindle via app.device_books()."""
    name = "plato_pick_book"
    PER_PAGE = 7

    def __init__(self, app) -> None:
        super().__init__(app)
        self.books = app.device_books()
        self.page = 0

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Pick a book")
        if not self.books:
            d.text_box(BOLD, 13, MARGIN, 360, W, 44, CENTRE, BLACK, "No DRM-free books found")
            d.text_wrap(SANS, 10, MARGIN + 24, 420, W - 48, 0, 0, CENTRE, DARK,
                        "Put DRM-free .epub, .md, or .txt files in your Kindle's documents folder, or use 'Send from your phone'.")
            return
        np = max(1, (len(self.books) + self.PER_PAGE - 1) // self.PER_PAGE)
        self.page = max(0, min(self.page, np - 1))
        lo = self.page * self.PER_PAGE
        hi = min(len(self.books), lo + self.PER_PAGE)
        y = HEADER_H + 20
        rh = 104.0
        for idx in range(lo, hi):
            rel, sz = self.books[idx]
            name = os.path.basename(rel)
            stem, ext = os.path.splitext(name)
            d.round_rect(MARGIN, y, W, rh - 14, 18, WHITE)
            d.round_frame(MARGIN, y, W, rh - 14, 18, 2.5, BLACK)
            d.text_box(BOLD, 11.5, MARGIN + 20, y + 14, W - 110, 36, LEFT, BLACK, stem)
            mb = "%.1f MB" % (sz / 1e6) if sz >= 100000 else "%d KB" % max(1, sz // 1024)
            d.text_box(SANS, 8.5, MARGIN + 20, y + 52, W - 40, 26, LEFT, GRAY, "%s · %s" % (ext.lstrip(".").upper(), mb))
            d.hot_shape(HOT_BOOK0 + idx, MARGIN, y, W, rh - 14, MARGIN, y, W, rh - 14, 18)
            y += rh
        if np > 1:
            py = DH - 74
            d.text_box(SANS, 9.5, MARGIN, py + 8, W, 36, CENTRE, DARK, "Page %d of %d" % (self.page + 1, np))
            if self.page > 0: d.small_button(HOT_PREV_P, MARGIN, py, 120, 52, "‹ Prev")
            if self.page + 1 < np: d.small_button(HOT_NEXT_P, DW - MARGIN - 120, py, 120, 52, "Next ›")

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_PREV_P and self.page > 0: self.page -= 1; self.app.redraw(RD_FLASH); return
        if hot == HOT_NEXT_P: self.page += 1; self.app.redraw(RD_FLASH); return
        if hot >= HOT_BOOK0:
            idx = hot - HOT_BOOK0
            if 0 <= idx < len(self.books):
                rel, _ = self.books[idx]
                imported = self.app.import_book(rel)
                if not imported:
                    self.app.toast("Could not copy that book"); return
                full = os.path.join(self.app.data, imported)
                slug, err = self.app.builder.start_source(full)
                if err:
                    self.app.toast(err); return
                self.app.pop()
                self.app.pop()
                self.app.push(BuildScreen, slug)


class BuildScreen(kit.KitScreen):
    """Live progress & Course Blueprint approval screen for an ABVStudio or on-device book/dossier build."""
    name = "plato_build"

    def __init__(self, app, slug: str) -> None:
        super().__init__(app)
        self.slug = slug
        self._poll_gen = 0

    def enter(self) -> None:
        m = self.app.builder.load_meta(self.slug) or {}
        if m.get("remote"):
            self.app.builder.sync_remote()
            self.start_poll()

    def leave(self) -> None:
        self._poll_gen += 1

    def start_poll(self) -> None:
        """Gently poll Studio every 8 s while BuildScreen stays open on an active remote build."""
        self._poll_gen += 1
        gen = self._poll_gen

        def tick():
            if gen != self._poll_gen or self.app.top() is not self:
                return
            m = self.app.builder.load_meta(self.slug)
            if not m or not m.get("remote"):
                return
            if m.get("status") in ACTIVE_STATUSES:
                self.app.builder.sync_remote()
                self.app.after(8.0, tick)

        self.app.after(8.0, tick)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        bmgr = self.app.builder
        m = bmgr.load_meta(self.slug) or {}
        d.header(m.get("title", "Building course"))
        y = HEADER_H + 18
        st = m.get("status", "paused")
        is_remote = bool(m.get("remote"))

        # Reassuring Studio background pill banner (matches Images' fire-and-close workflow)
        if is_remote:
            bh = 52.0
            d.round_rect(MARGIN, y, W, bh, 14, PALE)
            d.round_frame(MARGIN, y, W, bh, 14, 1.5, GRAY)
            if st in ACTIVE_STATUSES:
                banner = "Running on ABVStudio · safe to close Academy or sleep"
            elif st == "done":
                banner = "Finished on ABVStudio · saved to your bookshelf"
            else:
                banner = "Hosted on ABVStudio · tap to continue anytime"
            d.text_box(SEMI, 8.8, MARGIN + 18, y, W - 36, bh, LEFT, DARK, banner)
            y += bh + 16

        d.text_box(SEMI, 10, MARGIN, y, W, 32, LEFT, BLACK, m.get("note", "Working…"))
        y += 38
        tot = max(1, int(m.get("total_cards") or 1))
        done_c = int(m.get("done_cards") or 0)
        done_u = done_unit_set(m)
        if st in ("uploading", "researching"):
            frac = 0.08
        elif st == "queued":
            frac = 0.05
        elif st == "cards":
            frac = max(0.05, done_c / tot)
        elif st == "blueprint":
            frac = 0.92
        elif st == "building" and m.get("total_units"):
            denom = max(1, len(m.get("target_units") or []) or int(m["total_units"]))
            frac = max(0.08, len(done_u) / denom)
        else:
            frac = 1.0 if st in ("plan_ready", "done") else (done_c / tot)
        d.progress_bar(MARGIN, y, W, 14, min(1.0, frac))
        y += 26

        if m.get("error"):
            d.text_wrap(SANS, 9.5, MARGIN, y, W, 3, 0, LEFT, DARK, "Error: " + m["error"])
            y += 70

        bp = bmgr.load_stage(self.slug, "blueprint")
        if bp and isinstance(bp.get("units"), list):
            units = bp["units"]
            n_u = len(units)
            rem = [i for i in range(n_u) if i not in done_u]
            hdr = (
                "Course plan (%d of %d ready)" % (len(done_u), n_u)
                if done_u else "Proposed course plan (%d lessons)" % n_u
            )
            d.text_box(SEMI, 9.5, MARGIN, y, W, 28, LEFT, GRAY, hdr)
            y += 32
            bot_lim = DH - 196 if st in ("plan_ready", "paused", "error") and rem else DH - 124
            for i, u in enumerate(units):
                if y + 92 > bot_lim:
                    more = n_u - i
                    d.text_box(SANS, 8.8, MARGIN + 22, y, W - 22, 24, LEFT, GRAY, "+ %d more lesson%s" % (more, "" if more == 1 else "s"))
                    break
                mark = "✓ " if i in done_u else "%d. " % (i + 1)
                d.text_box(BOLD, 10.2, MARGIN, y, W, 28, LEFT, GRAY if i in done_u else BLACK, mark + str(u.get("title", "")))
                d.text_wrap(SANS, 8.8, MARGIN + 22, y + 30, W - 22, 2, 0, LEFT, DARK, str(u.get("question", "")))
                y += 96
            by = DH - 176
            tw = kit.TRASH_W
            bw = W - tw - 16
            if st in ("plan_ready", "paused", "error") and rem:
                nxt = rem[0]
                one_lbl = "Build Lesson 1 first" if not done_u else "Build Lesson %d next" % (nxt + 1)
                all_lbl = "Build all %d lessons" % n_u if not done_u else "Build remaining %d lesson%s" % (len(rem), "" if len(rem) == 1 else "s")
                d.button(HOT_BUILD_ONE, MARGIN, by, W, 74, one_lbl, 1)
                d.small_button(HOT_BUILD_ALL, MARGIN, by + 88, bw, 68, all_lbl)
                kit.trash_button(d, HOT_DEL_BUILD, DW - MARGIN - tw, by + 88 + (68 - kit.TRASH_H) / 2.0)
            elif st in ACTIVE_STATUSES:
                if is_remote:
                    rw = 148.0
                    d.small_button(HOT_PAUSE_RUN, MARGIN, DH - 104, bw - rw - 12, 74, "Pause build")
                    d.small_button(HOT_REFRESH, MARGIN + bw - rw, DH - 104, rw, 74, "Refresh")
                else:
                    d.small_button(HOT_PAUSE_RUN, MARGIN, DH - 104, bw, 74, "Pause build")
                kit.trash_button(d, HOT_DEL_BUILD, DW - MARGIN - tw, DH - 104 + (74 - kit.TRASH_H) / 2.0)
            else:
                d.button(HOT_RESUME_RUN, MARGIN, DH - 104, bw, 74, "Back to bookshelf", 1)
                kit.trash_button(d, HOT_DEL_BUILD, DW - MARGIN - tw, DH - 104 + (74 - kit.TRASH_H) / 2.0)
        else:
            if is_remote:
                desc = (
                    "ABVStudio is researching authoritative sources and compiling your lesson in small chunks. "
                    "You can close Academy or put your CyberSlate to sleep — come back anytime to pull finished lessons."
                    if st == "researching" else
                    "ABVStudio is reading your source in small chunks, checking every quote verbatim, and designing "
                    "a structured course plan. You can close Academy or put your CyberSlate to sleep — come back "
                    "anytime to approve the plan and pull finished lessons."
                )
            else:
                desc = (
                    "Your model is reading the source in small chunks so it stays accurate and light on memory. "
                    "Every step is saved on disk — you can leave this screen and come back anytime."
                )
            d.text_wrap(SANS, 10, MARGIN, y + 18, W, 0, 0, LEFT, DARK, desc)
            tw = kit.TRASH_W
            bw = W - tw - 16
            if st in ACTIVE_STATUSES:
                if is_remote and st != "uploading":
                    rw = 148.0
                    d.small_button(HOT_PAUSE_RUN, MARGIN, DH - 104, bw - rw - 12, 74, "Pause build")
                    d.small_button(HOT_REFRESH, MARGIN + bw - rw, DH - 104, rw, 74, "Refresh")
                else:
                    d.small_button(HOT_PAUSE_RUN, MARGIN, DH - 104, bw, 74, "Pause build")
            else:
                lbl = "Retry upload" if self.slug.startswith("up-") else "Resume build"
                d.button(HOT_RESUME_RUN, MARGIN, DH - 104, bw, 74, lbl, 1)
            kit.trash_button(d, HOT_DEL_BUILD, DW - MARGIN - tw, DH - 104 + (74 - kit.TRASH_H) / 2.0)

    def do_delete(self) -> None:
        self.app.builder.delete_build(self.slug)
        self.app.toast("Build removed")
        self.app.pop()

    def tap(self, hot: int, e: Ev) -> None:
        bmgr = self.app.builder
        m = bmgr.load_meta(self.slug) or {}
        bp = bmgr.load_stage(self.slug, "blueprint")
        if hot == HOT_DEL_BUILD:
            sub = (
                "Cancels the Studio build. Finished lessons already on your slate stay."
                if m.get("remote") else "Its unfinished build data will be removed."
            )
            kit.Confirm.ask(self.app, e, "Delete this build?", sub, self.do_delete)
            return
        if hot == HOT_REFRESH:
            bmgr.sync_remote(quiet=False); return
        if hot == HOT_PAUSE_RUN:
            bmgr.pause_build(self.slug); self.app.redraw(RD_FAST); return
        if hot == HOT_RESUME_RUN:
            if m.get("status") == "done":
                self.app.pop(); return
            bmgr.resume(self.slug)
            if m.get("remote"): self.start_poll()
            self.app.redraw(RD_FAST); return
        if hot == HOT_BUILD_ONE and bp:
            done_u = done_unit_set(m)
            rem = [i for i in range(len(bp["units"])) if i not in done_u]
            if rem:
                bmgr.build_units(self.slug, [rem[0]], build_all=False)
                if m.get("remote"): self.start_poll()
                self.app.redraw(RD_FAST)
            return
        if hot == HOT_BUILD_ALL and bp:
            bmgr.build_units(self.slug, list(range(len(bp["units"]))), build_all=True)
            if m.get("remote"): self.start_poll()
            self.app.redraw(RD_FAST); return
