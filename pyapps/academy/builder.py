"""
builder.py — Book/dossier lesson compiler & library import UI for the Academy.

Two backends, one interface:
  1. ABVStudio background compiler (default when Studio grant is active): uploads the EPUB/Markdown source once
     to POST /academy/jobs, then Studio compiles Reading Cards -> Course Blueprint -> Lessons sequentially in the
     background via the GPU broker. The user can close Academy or put the CyberSlate to sleep and reopen anytime
     to approve the Blueprint and pull finished lessons + covers incrementally (just like Images).
  2. Local on-device fallback: when no Studio grant/endpoint is reachable (e.g. offline/standalone), drives
     bookmaker.CompilerJob asynchronously via app.llm_turn with full on-disk checkpointing under app.data/builds/.

Screens:
  AddScreen         Combined add menu (`academy:add`): Build from a Kindle book, Send from phone (LocalSend),
                    or Ask Plato anything.
  BookPickScreen    Lists DRM-free .epub/.txt/.md files from app.device_books(); copies only the chosen file into
                    app.data/imports/ via app.import_book() without opening the mount jail.
  StylePickScreen   What to make of the book: lessons at 1/8 or 1/4 of it (each with how long that comes to), a
                    Course, or CliffNotes.
  BuildScreen       Shows live progress for a build (with auto-sync on Studio builds), pauses/resumes cleanly,
                    and displays the approved Course Blueprint with incremental Build Lesson N / Build all actions.
                    A lesson course is made whole without asking; its plan (each chapter's share and why) is shown
                    here, with less or more of a chapter and "Make it again with this plan" (BuildManager.repin).
"""
import json
import os
import re
import time
from typing import Any

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, PALE, RD_FAST, RD_FLASH, RIGHT, SANS,
    SEMI, WHITE, Draw, Ev,
)

W = DW - 2 * MARGIN
DEFAULT_STUDIO_ACADEMY = "https://api.abvstudio.net/academy"
ACTIVE_STATUSES = ("uploading", "queued", "researching", "cards", "blueprint", "building")
SAFE_ID = re.compile(r"^[A-Za-z0-9_][A-Za-z0-9_.-]*$")
_URL_ORIGIN_RE = re.compile(r"^(https?)://([^/?#]+)")

STYLE_COURSE = "course"
STYLE_CLIFFNOTES = "cliffnotes"
STYLE_LESSON = "lesson"               # lessonmaker.py's: a ratio of the book (meta["ratio"]: 8 or 4)
VALID_STYLES = (STYLE_COURSE, STYLE_CLIFFNOTES, STYLE_LESSON)
RATIOS = (8, 4)


def _bm():
    import bookmaker as _mod
    return _mod


def _lm():
    import lessonmaker as _mod
    return _mod


def edition_of(m: dict) -> str:
    """A build's edition, as main.py names a book's (EDITIONS): "lesson8", "lesson4", "course", "cliffnotes"."""
    st = str(m.get("style") or STYLE_COURSE)
    if st != STYLE_LESSON: return st if st == STYLE_CLIFFNOTES else STYLE_COURSE
    return "lesson4" if str(m.get("ratio") or 8) == "4" else "lesson8"


def edition_style(ed: str) -> "tuple[str, int]":
    return (STYLE_LESSON, int(ed[6:])) if ed.startswith("lesson") else (ed, 0)


def style_label(style: str, ratio: int = 0) -> str:
    return "Lessons at 1/%d" % (ratio or 8) if style == STYLE_LESSON else STYLE_LABEL.get(style, style)


def _url_quote(s: str) -> str:
    if SAFE_ID.match(s):
        return s
    import urllib.parse
    return urllib.parse.quote(s, safe="")


def slug(s: str, n: int = 40) -> str:
    t = s or ""
    if not t.isascii():
        import unicodedata
        t = unicodedata.normalize("NFKD", t).encode("ascii", "ignore").decode()
    t = re.sub(r"[^a-z0-9]+", "-", t.lower()).strip("-")
    if len(t) > n:
        t = t[:n + 1].rsplit("-", 1)[0] if "-" in t[:n + 1] else t[:n]
    return t or "book"


HOT_PICK_BOOK = 10
HOT_LOCALSEND = 11
HOT_ASK_PLATO = 12
HOT_STYLE_COURSE = 14
HOT_STYLE_CLIFF = 15
HOT_RATIO0 = 16                       # 16, 17: lessons at RATIOS[0], RATIOS[1]
HOT_BUILD_ONE = 20
HOT_BUILD_ALL = 21
HOT_PAUSE_RUN = 22
HOT_RESUME_RUN = 23
HOT_PREV_P = 24
HOT_NEXT_P = 25
HOT_DEL_BUILD = 26
HOT_REFRESH = 27
HOT_REPIN = 28                        # BuildScreen: make a lesson course again with the reader's pins
HOT_BOOK0 = 100
HOT_PIN0 = 200                        # BuildScreen: 200 + 2 × row: less of this chapter; + 1: more

STYLE_LABEL = {STYLE_COURSE: "Academy Course", STYLE_CLIFFNOTES: "CliffNotes", STYLE_LESSON: "Lessons"}
STYLE_DESC = {
    STYLE_COURSE: "Guided lessons · briefings, active checks & oral exams",
    STYLE_CLIFFNOTES: "Fast chapter-by-chapter 60/40 distillation from the text",
}


def norm_book_key(title: str) -> str:
    s = re.sub(r"[^a-z0-9]+", " ", (title or "").lower()).strip()
    if s.startswith("the ") and len(s) > 6:
        s = s[4:].strip()
    return s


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
        self._remote_base_cache: "str | None" = None
        self._builds_cache: "list[dict] | None" = None

    def remote_base(self) -> str:
        """ABVStudio /academy endpoint URL, or '' in preview/shot mode or when Studio /academy is unsupported."""
        if getattr(self.app, "preview", False) or self.remote_supported is False:
            return ""
        if self._remote_base_cache is not None:
            return self._remote_base_cache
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
                self._remote_base_cache = u.rstrip("/")
                return self._remote_base_cache
            m = _URL_ORIGIN_RE.match(u)
            if m:
                self._remote_base_cache = "%s://%s/academy" % (m.group(1), m.group(2))
                return self._remote_base_cache
        self._remote_base_cache = DEFAULT_STUDIO_ACADEMY
        return self._remote_base_cache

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

    def save_meta(self, slug_id: str, meta: dict) -> None:
        d = self.bdir(slug_id)
        os.makedirs(d, exist_ok=True)
        p = os.path.join(d, "meta.json")
        with open(p + ".tmp", "w", encoding="utf-8") as f:
            json.dump(meta, f, ensure_ascii=False, indent=1)
        os.replace(p + ".tmp", p)
        self._builds_cache = None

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

    def all_builds(self) -> "list[dict]":
        """All tracked builds including finished Studio jobs (used to find remote source jobs for on-demand editions)."""
        if self._builds_cache is not None:
            return self._builds_cache
        out = []
        if not os.path.isdir(self.root):
            self._builds_cache = out
            return out
        for name in sorted(os.listdir(self.root)):
            if name.startswith("."): continue
            m = self.load_meta(name)
            if m:
                out.append(m)
        out.sort(key=lambda x: -float(x.get("updated", 0)))
        self._builds_cache = out
        return out

    def list_builds(self) -> "list[dict]":
        """All incomplete or plan-ready builds (finished ones appear as books on the shelf directly)."""
        return [m for m in self.all_builds() if m.get("status") != "done"]

    def find_active_build(self, title: str, style: str) -> "dict | None":
        """The unfinished build of book TITLE's edition STYLE ("lesson8", "lesson4", "course", "cliffnotes")."""
        key = norm_book_key(title)
        for m in self.list_builds():
            if edition_of(m) != style: continue
            if norm_book_key(m.get("short") or m.get("title") or "") == key or norm_book_key(m.get("title") or "") == key:
                return m
        return None

    def find_builds_for_book(self, title: str, style: str = "") -> "list[dict]":
        """All tracked builds (active or finished) matching book TITLE (and optional STYLE)."""
        key = norm_book_key(title)
        if not key: return []
        out = []
        for m in self.all_builds():
            if style and edition_of(m) != style: continue
            if norm_book_key(m.get("short") or "") == key or norm_book_key(m.get("title") or "") == key:
                out.append(m)
        return out

    def find_remote_for_book(self, title: str, filename: str = "") -> "dict | None":
        key = norm_book_key(title)
        fn = os.path.basename(filename or "").lower()
        for m in self.all_builds():
            if not m.get("remote_id"): continue
            if fn and os.path.basename(str(m.get("filename") or "")).lower() == fn:
                return m
            if key and (norm_book_key(m.get("short") or "") == key or norm_book_key(m.get("title") or "") == key):
                return m
        return None

    def start_edition(self, shelf: dict, edition: str, on_open=None) -> "tuple[str, str]":
        """Make another edition of a book on the shelf (EDITION: "lesson8", "lesson4", "course", "cliffnotes")."""
        style, ratio = edition_style(edition)
        title = str(shelf.get("title") or "").strip()
        if hasattr(self.app, "clear_deleted_for_book"):
            self.app.clear_deleted_for_book(title)
        arts = shelf.get("arts") or []
        src_file = ""
        for a in arts:
            f = (a.get("made") or {}).get("from") or ""
            if f: src_file = str(f); break
        # 1. Reuse already-uploaded Studio job (zero re-upload!)
        base = self.remote_base()
        rem = self.find_remote_for_book(title, src_file) if base else None
        if base and rem and rem.get("remote_id"):
            jid = rem["remote_id"]
            payload = {"style": style, "short": title, "auto_build": "all" if style == STYLE_LESSON else "0"}
            if ratio: payload["ratio"] = ratio

            def got(r):
                if r.ok:
                    try:
                        j = r.json()
                        njid = str(j.get("id") or "").strip()
                        if not njid: raise ValueError("missing job id")
                    except Exception as e:
                        self.app.toast("Studio error: %s" % e); return
                    self.remote_supported = True
                    self._apply_remote_job(j, base)
                    self._notify()
                    if on_open: on_open("srv-" + njid)
                    return
                if style == STYLE_LESSON and getattr(r, "status", 0) == 400:   # (a Studio that doesn't make lessons yet)
                    self.app.toast("The Studio can't make lessons yet")
                    return
                self.app.toast(_http_err(r))

            self.app.https("%s/jobs/%s/edition" % (base, _url_quote(jid)), got,
                           method="POST", body=payload, auth="keys", timeout=30)
            self.app.toast("Starting %s on Studio…" % style_label(style, ratio))
            return "pending", ""

        # 2. Fall back to local imported file if present
        if src_file:
            imp = os.path.join(self.app.data, "imports", os.path.basename(src_file))
            if os.path.isfile(imp):
                slug, err = self.start_source(imp, title=title, style=style, short=title, ratio=ratio)
                if slug and on_open: on_open(slug)
                return slug, err
        return "", "No source copy found for this book — pick it from your Kindle library via +"

    # ---- ABVStudio remote sync, upload & artifact pulling ----

    def _apply_remote_job(self, j: dict, base: str) -> bool:
        """Mirror one server job dict into app.data/builds/srv-<jid>/ and queue any missing lessons or cover."""
        jid = str(j.get("id") or "").strip()
        if not jid or not SAFE_ID.match(jid):
            return False
        slug_id = "srv-" + jid
        prev = self.load_meta(slug_id) or {}
        bp = j.get("blueprint") if isinstance(j.get("blueprint"), dict) else None
        if bp:
            self.save_stage(slug_id, "blueprint", bp)
        cov_slug = slug((bp.get("short") if bp else "") or j.get("title") or j.get("slug") or jid, 28)
        cov_ext = str(j.get("cover_ext") or ".jpg")
        cov_local = os.path.join(self.app.data, "covers", cov_slug + cov_ext)
        meta = {
            "slug": slug_id,
            "remote": True,
            "remote_id": jid,
            "book_slug": str(j.get("slug") or cov_slug),
            "title": str(j.get("title") or "New course"),
            "short": str((bp.get("short") if bp else "") or j.get("short") or j.get("title") or ""),
            "by": str(j.get("author") or ""),
            "filename": str(j.get("filename") or ""),
            "cover": cov_local if os.path.isfile(cov_local) else str(prev.get("cover") or ""),
            "has_cover": bool(j.get("has_cover")),
            "cover_ext": cov_ext,
            "kind": str(j.get("kind") or "book"),
            "style": str(j.get("style") or STYLE_COURSE),
            "ratio": int(j.get("ratio") or 0),
            "pins": dict(j.get("pins") or {}) if isinstance(j.get("pins"), dict) else {},
            "mode": str(j.get("mode") or "understand"),
            "status": str(j.get("status") or "queued"),
            "total_cards": int(j.get("total_cards") or 0),
            "done_cards": int(j.get("done_cards") or 0),
            "total_units": int(j.get("total_units") or 0),
            "done_units": list(j.get("done_units") or []),
            "overview_done": bool(j.get("overview_done")),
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
        self.save_meta(slug_id, meta)

        # Pull book cover if Studio extracted one from the EPUB and we don't have it yet
        if meta["has_cover"] and not os.path.isfile(cov_local) and jid not in self._cover_dl:
            self._download_cover(base, jid, cov_slug, cov_ext, str(j.get("slug") or ""))

        # Pull any newly finished lesson artifacts incrementally (even for 'done' jobs!), skipping user-deleted IDs
        del_ids = self.app.deleted_ids() if hasattr(self.app, "deleted_ids") else set()
        art_dir = os.path.join(self.app.data, "artifacts")
        os.makedirs(art_dir, exist_ok=True)
        for a in meta["artifacts"]:
            if not isinstance(a, dict): continue
            aid = str(a.get("id") or "").strip()
            fname = str(a.get("file") or (aid + ".json")).strip()
            if not aid or not SAFE_ID.match(aid) or not fname.endswith(".json"):
                continue
            if aid in del_ids:
                continue
            dst = os.path.join(art_dir, fname)
            if not os.path.isfile(dst) and aid not in self._downloading:
                self._download_artifact(base, jid, aid, fname, str(a.get("title") or aid), cov_local)
        return changed

    def _copy_cover_aliases(self, src_cov: str, names: "list[str]") -> None:
        if not src_cov or not os.path.isfile(src_cov):
            return
        import shutil
        ext = os.path.splitext(src_cov)[1] or ".jpg"
        cdir = os.path.join(self.app.data, "covers")
        os.makedirs(cdir, exist_ok=True)
        for nm in names:
            s = slug(nm or "", 28)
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
                if hasattr(self.app, "invalidate_covers"):
                    self.app.invalidate_covers()
                m = self.load_meta("srv-" + jid)
                if m:
                    m["cover"] = dst
                    self.save_meta("srv-" + jid, m)
                self._notify()
            except OSError:
                pass

        self.app.https("%s/jobs/%s/cover" % (base, _url_quote(jid)), got,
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

        self.app.https("%s/jobs/%s/artifacts/%s" % (base, _url_quote(jid), _url_quote(aid)),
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
                stale = [n for n in os.listdir(self.root) if n.startswith("srv-") and n not in live_slugs]
                if stale:
                    import shutil
                    for name in stale:
                        try:
                            shutil.rmtree(os.path.join(self.root, name))
                            changed = True
                        except OSError:
                            pass
                    self._builds_cache = None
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
                     auto_build_first: bool = False, style: str = STYLE_COURSE, short: str = "", ratio: int = 0) -> "tuple[str, str]":
        """Validate SRC_PATH, then upload to ABVStudio /academy/jobs (or fall back locally if Studio is unavailable)."""
        bm = _bm()
        try:
            book = bm.read_source(src_path)
        except bm.NotABook as e:
            return "", str(e)
        if title: book["title"] = title
        if hasattr(self.app, "clear_deleted_for_book"):
            self.app.clear_deleted_for_book(short or book.get("title") or title)
        st = style if style in VALID_STYLES else STYLE_COURSE
        rt = (ratio if ratio in RATIOS else RATIOS[0]) if st == STYLE_LESSON else 0
        base = self.remote_base()
        if base:
            return self._start_remote_upload(base, src_path, book, kind=kind, mode=mode, style=st, short=short,
                                             auto_build_first=auto_build_first, ratio=rt)
        return self._start_local_source(src_path, book, kind=kind, mode=mode, style=st, short=short,
                                        auto_build_first=auto_build_first, ratio=rt)

    def _start_remote_upload(self, base: str, src_path: str, book: Any, *, kind: str, mode: str,
                             style: str, short: str, auto_build_first: bool, ratio: int = 0) -> "tuple[str, str]":
        import secrets
        bm = _bm()
        try:
            with open(src_path, "rb") as f:
                raw = f.read()
        except OSError as e:
            return "", "Could not read source: %s" % e

        up_slug = "up-" + secrets.token_hex(4)
        book_slug = slug(short or book["title"], 28)
        cov_path = bm.extract_epub_cover(src_path, os.path.join(self.app.data, "covers"), book_slug)
        meta = {
            "slug": up_slug,
            "remote": True,
            "remote_id": "",
            "book_slug": book_slug,
            "title": book["title"],
            "short": short or bm._clean_short_title(book["title"]),
            "by": book.get("by", ""),
            "filename": os.path.basename(src_path),
            "source_path": src_path,
            "cover": cov_path,
            "kind": kind,
            "style": style,
            "ratio": ratio,
            "mode": mode,
            "auto_build_first": bool(auto_build_first),
            "status": "uploading",
            "total_cards": 1,
            "done_cards": 0,
            "total_units": 0,
            "done_units": [],
            "overview_done": False,
            "target_units": [],
            "note": "Uploading to ABVStudio (%.1f MB)…" % (len(raw) / 1e6) if len(raw) >= 100000 else "Uploading to ABVStudio…",
            "error": "",
            "updated": time.time(),
        }
        self.save_meta(up_slug, meta)
        self._send_upload(base, up_slug, raw, meta)
        return up_slug, ""

    def _send_upload(self, base: str, up_slug: str, raw: bytes, meta: dict) -> None:
        import urllib.parse
        qs = urllib.parse.urlencode({
            "filename": os.path.basename(meta.get("source_path") or "source.md"),
            "title": meta.get("title") or "",
            "short": meta.get("short") or "",
            "kind": meta.get("kind") or "book",
            "style": meta.get("style") or STYLE_COURSE,
            "mode": meta.get("mode") or "understand",
            "model": self.app.settings.model or "",
            # (a lesson course is made whole: its plan is shown, not waited on)
            "auto_build": "all" if meta.get("style") == STYLE_LESSON else ("1" if meta.get("auto_build_first") else "0"),
            "ratio": str(meta.get("ratio") or ""),
        })
        url = "%s/jobs?%s" % (base, qs)

        def got(r):
            if r.ok:
                import shutil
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
                self._builds_cache = None
                self._retarget_build_screen(up_slug, srv_slug)
                self.app.logm("academy: uploaded %s (%s) -> Studio job %s" % (meta.get("title"), meta.get("style"), jid))
                self._notify()
                return

            no_lessons = meta.get("style") == STYLE_LESSON and getattr(r, "status", 0) == 400   # (a Studio that doesn't make lessons yet)
            if self._is_unsupported_resp(r) or no_lessons:
                # Server doesn't have /academy or no Studio grant -> seamless local on-device fallback
                import shutil
                bm = _bm()
                if not no_lessons: self.remote_supported = False
                src = meta.get("source_path") or ""
                try: shutil.rmtree(self.bdir(up_slug))
                except OSError: pass
                self._builds_cache = None
                try:
                    book = bm.read_source(src)
                    if meta.get("title"): book["title"] = meta["title"]
                    loc_slug, err = self._start_local_source(
                        src, book, kind=meta.get("kind", "book"), mode=meta.get("mode", "understand"),
                        style=meta.get("style", STYLE_COURSE), short=meta.get("short", ""),
                        auto_build_first=bool(meta.get("auto_build_first")), ratio=int(meta.get("ratio") or 0),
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

        self.app.https(url, got, method="POST",
                       headers={"Content-Type": "application/octet-stream"},
                       body=raw, auth="keys", timeout=120)

    def _start_local_source(self, src_path: str, book: Any, *, kind: str, mode: str,
                            style: str, short: str, auto_build_first: bool, ratio: int = 0) -> "tuple[str, str]":
        bm = _bm()
        index = bm.BookIndex(book)
        base_slug = slug(short or book["title"], 24)
        slug_id = ("%s-cn" % base_slug) if style == STYLE_CLIFFNOTES else ("%s-l%d" % (base_slug, ratio)) if style == STYLE_LESSON else base_slug
        cov_path = bm.extract_epub_cover(src_path, os.path.join(self.app.data, "covers"), base_slug)
        meta = {
            "slug": slug_id,
            "remote": False,
            "title": book["title"],
            "short": short or bm._clean_short_title(book["title"]),
            "by": book.get("by", ""),
            "filename": os.path.basename(src_path),
            "source_path": src_path,
            "cover": cov_path,
            "kind": kind,
            "style": style,
            "ratio": ratio,
            "pins": {},
            "mode": mode,
            "status": "plan_ready" if style == STYLE_CLIFFNOTES else "cards",
            "total_cards": len(index.chunks),
            "done_cards": len(index.chunks) if style == STYLE_CLIFFNOTES else 0,
            "total_units": 0,
            "done_units": [],
            "overview_done": False,
            "target_units": [0] if auto_build_first else [],
            "note": "Indexed into %d chunks (%d words)" % (len(index.chunks), bm.words(book)),
            "error": "",
            "updated": time.time(),
        }
        self.save_meta(slug_id, meta)
        self.save_stage(slug_id, "index", {
            "title": book["title"], "by": book["by"], "year": book["year"], "file": book["file"],
            "style": style, "chunks": index.chunks,
        })
        self.resume(slug_id)
        return slug_id, ""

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

            self.app.https("%s/jobs/%s/pause" % (base, _url_quote(jid)), got,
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

    def delete_build(self, slug_id: str) -> None:
        m = self.load_meta(slug_id)
        if m and m.get("remote_id"):
            base = self.remote_base()
            jid = m["remote_id"]
            if base:
                self.app.https("%s/jobs/%s" % (base, _url_quote(jid)), lambda _r: None,
                               method="DELETE", auth="keys", timeout=20)
        if self.active_slug == slug_id:
            self.stop_active()
        d = self.bdir(slug_id)
        if os.path.isdir(d):
            import shutil
            try: shutil.rmtree(d)
            except OSError: pass
        self._builds_cache = None
        self._notify()

    def repin(self, slug_id: str, pins: "dict[str, int]") -> None:
        """Make a lesson course again with the reader's PINS ({chapter number as text: 1 more | -1 less}): the words are
        shared out again by code, the lessons that change are written again, and they replace the ones on the slate."""
        m = self.load_meta(slug_id)
        if not m: return
        pins = {str(k): int(v) for k, v in pins.items() if v}

        def forget(aids: "list[str]") -> None:
            for aid in aids:
                if not aid: continue
                self.app._unlink_artifact_file(aid)
                self.app.progress.pop(aid, None)
                self.app.model.remove_artifact(aid)
                self.app.deck.remove_artifact(aid)
            try:
                with open(os.path.join(self.app.data, "progress.json.tmp"), "w", encoding="utf-8") as f: json.dump(self.app.progress, f)
                os.replace(os.path.join(self.app.data, "progress.json.tmp"), os.path.join(self.app.data, "progress.json"))
            except OSError:
                pass
            self.app.reload_arts()

        if m.get("remote_id"):
            base = self.remote_base()
            if not base:
                self.app.toast("Can't reach ABVStudio"); return
            jid = m["remote_id"]
            old = [str(a.get("id") or "") for a in (m.get("artifacts") or []) if isinstance(a, dict)]

            def got(r):
                if r.ok:
                    forget(old)
                    try: self._apply_remote_job(r.json(), base)
                    except Exception: pass
                elif getattr(r, "status", 0) in (404, 405):
                    self.app.toast("The Studio can't change a plan yet")
                else:
                    self.app.toast(_http_err(r))
                self._notify()

            self.app.https("%s/jobs/%s/pins" % (base, _url_quote(jid)), got,
                           method="POST", body={"pins": pins}, auth="keys", timeout=25)
            return

        if self.active_slug == slug_id: self.stop_active()
        d = self.bdir(slug_id)
        old = []
        for name in sorted(os.listdir(d)) if os.path.isdir(d) else []:
            if not name.startswith("unit-"): continue
            mark = self.load_stage(slug_id, "%s/artifact_id" % name)
            if isinstance(mark, dict): old.append(str(mark.get("id") or ""))
            try: os.unlink(os.path.join(d, name, "artifact_id.json"))
            except OSError: pass
        forget(old)
        m = self.load_meta(slug_id) or m
        m.update(pins=pins, done_units=[], overview_done=False, target_units=[], status="building", error="",
                 note="Sharing the time out again…", updated=time.time())
        self.save_meta(slug_id, m)
        self.app.logm("academy: %s made again with pins %s" % (slug_id, pins))
        self.resume(slug_id)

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

            self.app.https("%s/jobs/%s/build" % (base, _url_quote(jid)), got,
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

            self.app.https("%s/jobs/%s/resume" % (base, _url_quote(jid)), got,
                           method="POST", auth="keys", timeout=20)
            return

        if self.active_slug and self.active_slug != slug:
            self.stop_active()
        bm = _bm()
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

    def _save_local_art(self, slug: str, m: dict, art: dict, stage_key: str) -> None:
        art_dir = os.path.join(self.app.data, "artifacts")
        os.makedirs(art_dir, exist_ok=True)
        out_path = os.path.join(art_dir, art["id"] + ".json")
        with open(out_path + ".tmp", "w", encoding="utf-8") as f:
            json.dump(art, f, ensure_ascii=False, indent=1)
        os.replace(out_path + ".tmp", out_path)
        src_book = (art.get("sources") or {}).get(art.get("book", ""), {})
        self._copy_cover_aliases(m.get("cover") or "", [
            str(src_book.get("short") or ""),
            str(src_book.get("title") or ""),
            str(art.get("series") or ""),
        ])
        self.save_stage(slug, stage_key, {"id": art["id"]})
        self.app.reload_arts()
        self.app.toast("Ready: %s" % art["title"])

    def _run_next(self, gen: int, slug_id: str, book: Any, index: Any) -> None:
        if gen != self._gen: return
        m = self.load_meta(slug_id)
        if not m: return

        bm = _bm()
        style = str(m.get("style") or STYLE_COURSE)
        is_cn = (style == STYLE_CLIFFNOTES)
        is_lesson = (style == STYLE_LESSON)
        item_word = "chapter" if is_cn else "lesson"
        model = self.app.settings.model or ""
        kw = dict(
            rounds=2, reviews=1,
            note=lambda msg: self._note(slug_id, msg),
            load=lambda k: self.load_stage(slug_id, k),
            save=lambda k, v: self.save_stage(slug_id, k, v),
            model=model or "default",
        )
        if is_lesson:
            job = _lm().LessonJob(book, index, ratio=int(m.get("ratio") or 8), pins=m.get("pins") or {},
                                  short=str(m.get("short") or ""), **kw)
        else:
            job = bm.CompilerJob(book, index, **kw)

        cards: "list[dict]" = []
        cast: "list[dict]" = []
        if is_lesson:
            # Reading Cards for the body, the cast, then the plan (the model's weights once; the words and the lessons by code)
            ids = job.card_chunks()
            missing_cid = ""
            for cid in ids:
                card = self.load_stage(slug_id, "cards/%s" % cid)
                if card is None:
                    if not missing_cid: missing_cid = cid
                else:
                    cards.append(card)
            m["done_cards"], m["total_cards"] = len(cards), len(ids)
            if missing_cid:
                m["status"] = "cards"
                m["note"] = "Reading part %d of %d…" % (len(cards) + 1, len(ids))
                m["updated"] = time.time()
                self.save_meta(slug_id, m); self._notify()
                self._drive(gen, slug_id, job.extract_chunk(missing_cid),
                            lambda res: self._after_step(gen, slug_id, book, index, res is not None, "card " + missing_cid))
                return
            cast_kept = self.load_stage(slug_id, "lesson/cast")
            if cast_kept is None:
                m["status"], m["note"], m["updated"] = "blueprint", "Finding the book's cast…", time.time()
                self.save_meta(slug_id, m); self._notify()
                self._drive(gen, slug_id, job.cast(cards),
                            lambda res: self._after_step(gen, slug_id, book, index, res is not None, "the cast"))
                return
            cast = cast_kept
            weights = self.load_stage(slug_id, "lesson/weights")
            if weights is None:
                m["status"], m["note"], m["updated"] = "blueprint", "Deciding where the time goes…", time.time()
                self.save_meta(slug_id, m); self._notify()
                self._drive(gen, slug_id, job.plan(cards, cast),
                            lambda res: self._after_step(gen, slug_id, book, index, res is not None, "the plan"))
                return
            bp = _lm().build_plan(book, index, weights, job.ratio, job.pins, job.short)
            self.save_stage(slug_id, "blueprint", bp)
            if not m.get("target_units"):   # (made whole: the plan is shown, not waited on)
                m["target_units"] = list(range(len(bp["units"])))
        elif is_cn:
            bp = job.cliffnotes_blueprint(short_override=str(m.get("short") or ""))
            m["done_cards"], m["total_cards"] = len(index.chunks), len(index.chunks)
        else:
            # Stage 1: Check which Reading Cards remain
            missing_cid = ""
            for c in index.chunks:
                card = self.load_stage(slug_id, "cards/%s" % c["id"])
                if card is None:
                    if not missing_cid: missing_cid = c["id"]
                else:
                    cards.append(card)
            m["done_cards"], m["total_cards"] = len(cards), len(index.chunks)

            if missing_cid:
                m["status"] = "cards"
                m["note"] = "Reading chunk %d of %d (%s)…" % (len(cards) + 1, len(index.chunks), missing_cid)
                m["updated"] = time.time()
                self.save_meta(slug_id, m); self._notify()
                self._drive(gen, slug_id, job.extract_chunk(missing_cid),
                            lambda res: self._after_step(gen, slug_id, book, index, res is not None, "card " + missing_cid))
                return

            # Stage 2: Course Blueprint
            bp = self.load_stage(slug_id, "blueprint")
            if bp is None:
                m["status"] = "blueprint"
                m["note"] = "Designing course blueprint & objectives…"
                m["updated"] = time.time()
                self.save_meta(slug_id, m); self._notify()
                self._drive(gen, slug_id, job.blueprint(cards),
                            lambda res: self._after_step(gen, slug_id, book, index, res is not None, "blueprint"))
                return
            if m.get("short") and not bp.get("short"):
                bp["short"] = m["short"]

        m["total_units"] = len(bp["units"])
        targets = m.get("target_units") or []
        if not targets:
            m["status"] = "plan_ready"
            m["note"] = "%s plan ready (%d %ss) — tap to approve" % (
                "CliffNotes" if is_cn else "Course", len(bp["units"]), item_word
            )   # (never a lesson course: its targets are every unit)
            m["updated"] = time.time()
            self.active_slug = ""
            self.save_meta(slug_id, m); self._notify()
            return

        # Unit 00: Book Overview (built automatically before substantive units)
        art_dir = os.path.join(self.app.data, "artifacts")
        os.makedirs(art_dir, exist_ok=True)
        ov_mark = self.load_stage(slug_id, "unit-00/artifact_id")
        ov_done = bool(ov_mark and os.path.exists(os.path.join(art_dir, ov_mark["id"] + ".json")))
        m["overview_done"] = ov_done
        if not ov_done:
            m["status"] = "building"
            m["note"] = "Writing Book Overview (00)…"
            m["updated"] = time.time()
            self.save_meta(slug_id, m); self._notify()

            def on_ov(art):
                if gen != self._gen: return
                if art is None:
                    self._fail(slug_id, "Could not compile Book Overview")
                    return
                self._save_local_art(slug_id, m, art, "unit-00/artifact_id")
                self._run_next(gen, slug_id, book, index)

            if is_lesson: ov_gen = job.compile_overview(bp, cast)
            else: ov_gen = job.compile_cliffnotes_overview(bp) if is_cn else job.compile_overview(bp)
            self._drive(gen, slug_id, ov_gen, on_ov)
            return

        # Substantive Units 1..N
        done_list: "list[int]" = []
        next_k = None
        for k in range(len(bp["units"])):
            marker = self.load_stage(slug_id, "unit-%02d/artifact_id" % (k + 1))
            if marker and os.path.exists(os.path.join(art_dir, marker["id"] + ".json")):
                done_list.append(k)
        for k in targets:
            if 0 <= k < len(bp["units"]) and k not in done_list:
                next_k = k
                break
        m["done_units"] = done_list

        if next_k is None and is_lesson and len(done_list) >= len(bp["units"]):
            # The last unit: every lesson's bottom lines (no model is asked: the briefs are kept)
            rv_mark = self.load_stage(slug_id, "unit-review/artifact_id")
            if not (rv_mark and os.path.exists(os.path.join(art_dir, rv_mark["id"] + ".json"))):
                def on_rv(art):
                    if gen != self._gen: return
                    if art is None:
                        self._fail(slug_id, "Could not put the review together")
                        return
                    self._save_local_art(slug_id, m, art, "unit-review/artifact_id")
                    self._run_next(gen, slug_id, book, index)
                self._drive(gen, slug_id, job.compile_review(bp, cards, cast), on_rv)
                return
        if next_k is None:
            m["status"] = "done" if len(done_list) >= len(bp["units"]) else "plan_ready"
            m["target_units"] = []
            m["note"] = "%d of %d %ss ready on your bookshelf" % (len(done_list), len(bp["units"]), item_word)
            m["updated"] = time.time()
            self.active_slug = ""
            self.save_meta(slug_id, m)
            self.app.reload_arts()
            self._notify()
            return

        u = bp["units"][next_k]
        m["status"] = "building"
        m["note"] = "Building %s %d: %s…" % (item_word.title(), next_k + 1, u["title"])
        m["updated"] = time.time()
        self.save_meta(slug_id, m); self._notify()

        def on_unit(art):
            if gen != self._gen: return
            if art is None:
                self._fail(slug_id, "Could not compile %s %d" % (item_word.title(), next_k + 1))
                return
            self._save_local_art(slug_id, m, art, "unit-%02d/artifact_id" % (next_k + 1))
            self._run_next(gen, slug_id, book, index)

        if is_lesson: u_gen = job.compile_lesson(bp, next_k, cards, cast)
        else: u_gen = job.compile_cliffnotes_unit(bp, next_k) if is_cn else job.compile_unit(bp, next_k, cards)
        self._drive(gen, slug_id, u_gen, on_unit)

    def _after_step(self, gen: int, slug_id: str, book: Any, index: Any, ok: bool, label: str) -> None:
        if gen != self._gen: return
        if not ok:
            self._fail(slug_id, "Failed during %s (tap Resume to retry)" % label)
            return
        self._run_next(gen, slug_id, book, index)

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
                "effort": q.get("effort") or "medium",
                "think": True,
                "cache": True,
            }
            self.job_id = self.app.llm_turn(req, on)

        step(first=True)


# ---- UI: '+' Add Screen, Kindle Book Picker, and Live Build / Blueprint Approval Screen ----

def _draw_style_bar(d: Draw, y: float, style: str) -> float:
    """2-segment build style selector (Academy Course | CliffNotes) with 1-line description. Returns next Y."""
    sh = 48.0
    sw = W / 2.0
    d.round_frame(MARGIN, y, W, sh, 24, 2.5, BLACK)
    for i, (st, hot) in enumerate(((STYLE_COURSE, HOT_STYLE_COURSE), (STYLE_CLIFFNOTES, HOT_STYLE_CLIFF))):
        sx = MARGIN + i * sw
        active = (style == st)
        if active:
            d.round_rect(sx + 3, y + 3, sw - 6, sh - 6, 21, BLACK)
        elif i > 0:
            d.line(sx, y + 10, sx, y + sh - 10, 1.5, LIGHT)
        d.text_box(SEMI if active else SANS, 10, sx, y, sw, sh, CENTRE, WHITE if active else BLACK, STYLE_LABEL[st])
        d.hot_shape(hot, sx, y - 6, sw, sh + 12, sx + 3, y + 3, sw - 6, sh - 6, 21)
    y += sh + 6.0
    d.text_box(SANS, 8.5, MARGIN, y, W, 24, CENTRE, DARK, STYLE_DESC.get(style, ""))
    return y + 32.0


class AddScreen(kit.KitScreen):
    """Combined add menu (`academy:add`): build from a Kindle book, send from phone, or Ask Plato anything."""
    name = "academy_add"

    def __init__(self, app, style: str = STYLE_COURSE) -> None:
        super().__init__(app)
        self.style = style if style in VALID_STYLES else STYLE_COURSE

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Add to Academy")
        y = HEADER_H + 18
        y = _draw_style_bar(d, y, self.style)
        n_later = len(getattr(self.app, "later", None) or [])
        ask_desc = (
            ("Saved for later: %d question%s · " % (n_later, "" if n_later == 1 else "s") if n_later else "")
            + "Talk out loud with Plato to align on your curiosity, then ground a tailored lesson in open academic sources."
        )
        cards = [
            (HOT_PICK_BOOK, "Build from a Kindle book",
             "Pick any DRM-free EPUB, Markdown, or text file on your CyberSlate and compile it as %s." % STYLE_LABEL[self.style]),
            (HOT_LOCALSEND, "Send a book from your phone",
             "Send an EPUB over Wi-Fi with LocalSend. It is also added to your CyberSlate library for Read Along."),
            (HOT_ASK_PLATO, "Ask Plato anything", ask_desc),
        ]
        for hot, title, desc in cards:
            h = 192.0
            d.round_rect(MARGIN, y, W, h, 24, WHITE)
            d.round_frame(MARGIN, y, W, h, 24, 3, BLACK)
            d.text_box(BOLD, 13.5, MARGIN + 26, y + 22, W - 52, 40, LEFT, BLACK, title)
            d.text_wrap(SANS, 9.8, MARGIN + 26, y + 70, W - 52, 3, 0, LEFT, DARK, desc)
            d.hot_shape(hot, MARGIN, y, W, h, MARGIN, y, W, h, 24)
            y += h + 20

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_STYLE_COURSE:
            self.style = STYLE_COURSE; self.app.redraw(RD_FAST); return
        if hot == HOT_STYLE_CLIFF:
            self.style = STYLE_CLIFFNOTES; self.app.redraw(RD_FAST); return
        if hot == HOT_PICK_BOOK:
            self.app.push(BookPickScreen, self.style); return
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
            import shutil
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
            slug, err = self.app.builder.start_source(src, style=self.style)
            if err: self.app.toast(err)
            else:
                self.app.pop()
                self.app.push(BuildScreen, slug)


class StylePickScreen(kit.KitScreen):
    """After a book is picked or received: what to make of it. Lessons at a ratio of the book (1/8 or 1/4, each
    with how long that comes to), or one of the two older kinds, a Course or CliffNotes."""
    name = "academy_pick_style"

    def __init__(self, app, src_path: str, book: Any) -> None:
        super().__init__(app)
        self.src_path = src_path
        self.book = book
        try: self.est = _lm().estimate(book)
        except Exception: self.est = {}

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Choose what to make")
        y = HEADER_H + 18
        # Selected book summary strip
        d.round_rect(MARGIN, y, W, 104, 20, PALE)
        d.round_frame(MARGIN, y, W, 104, 20, 1.8, GRAY)
        d.text_box(BOLD, 12.5, MARGIN + 22, y + 14, W - 44, 38, LEFT, BLACK, self.book.get("title") or "Untitled")
        nch = len(self.book.get("chapters") or [])
        wc = sum(len((c.get("text") or "").split()) for c in (self.book.get("chapters") or []))
        meta = " · ".join(x for x in [
            self.book.get("by") or "",
            "~%dk words" % max(1, round(wc / 1000)) if wc >= 1000 else ("%d words" % wc if wc else ""),
            "about %s read aloud" % _lm().minutes_label(max(1, round(wc / 175))) if wc >= 1000 else "",
        ] if x)
        d.text_box(SANS, 8.8, MARGIN + 22, y + 58, W - 44, 24, LEFT, DARK, meta or self.book.get("file", ""))
        y += 122

        # Lessons: one card, a button for each ratio with what it comes to
        lh = 320.0
        d.round_rect(MARGIN, y, W, lh, 24, WHITE)
        d.round_frame(MARGIN, y, W, lh, 24, 3, BLACK)
        d.text_box(BOLD, 14.5, MARGIN + 26, y + 20, W - 52, 42, LEFT, BLACK, "Lessons")
        d.text_wrap(SANS, 9.6, MARGIN + 26, y + 66, W - 52, 2, 0, LEFT, DARK,
                    "The bottom lines first, then the book in the author's order. Pick how much of it to keep.")
        bw = (W - 52 - 16) / 2.0
        for k, r in enumerate(RATIOS):
            bx, by, bh = MARGIN + 26 + k * (bw + 16), y + 170, 128.0
            e = self.est.get(r) or {}
            d.round_rect(bx, by, bw, bh, 20, BLACK if k == 0 else WHITE)
            d.round_frame(bx, by, bw, bh, 20, 3, BLACK)
            fg, sub = (WHITE, LIGHT) if k == 0 else (BLACK, DARK)
            d.text_box(BOLD, 16, bx, by + 12, bw, 46, CENTRE, fg, "1/%d" % r)
            if e:
                d.text_box(SEMI, 9.2, bx, by + 60, bw, 28, CENTRE, fg, "about %s" % _lm().minutes_label(e["minutes"]))
                d.text_box(SANS, 8.6, bx, by + 90, bw, 24, CENTRE, sub, "%d lesson%s" % (e["lessons"], "" if e["lessons"] == 1 else "s"))
            d.hot_shape(HOT_RATIO0 + k, bx, by, bw, bh, bx, by, bw, bh, 20)
        y += lh + 16

        choices = [
            (HOT_STYLE_COURSE, "A Course", "Objectives planned first, briefings, Thinking Pauses and Oral Exams."),
            (HOT_STYLE_CLIFF, "CliffNotes", "Chapter by chapter with key passages, played straight through."),
        ]
        for hot, title, desc in choices:
            ch = 134.0
            d.round_rect(MARGIN, y, W, ch, 22, WHITE)
            d.round_frame(MARGIN, y, W, ch, 22, 2.5, BLACK)
            d.text_box(BOLD, 12, MARGIN + 26, y + 12, W - 80, 36, LEFT, BLACK, title)
            d.text_box(BOLD, 14, DW - MARGIN - 54, y, 32, ch, RIGHT, BLACK, "›")
            d.text_wrap(SANS, 9.0, MARGIN + 26, y + 52, W - 90, 2, 0, LEFT, DARK, desc)
            d.hot_shape(hot, MARGIN, y, W, ch, MARGIN, y, W, ch, 22)
            y += ch + 14

    def _start(self, style: str, ratio: int = 0) -> None:
        slug, err = self.app.builder.start_source(self.src_path, style=style, ratio=ratio)
        if err:
            self.app.toast(err); return
        self.app.pop()   # StylePickScreen
        if isinstance(self.app.top(), BookPickScreen):
            self.app.pop()   # BookPickScreen
        if isinstance(self.app.top(), AddScreen):
            self.app.pop()
        self.app.push(BuildScreen, slug)

    def tap(self, hot: int, e: Ev) -> None:
        if HOT_RATIO0 <= hot < HOT_RATIO0 + len(RATIOS):
            self._start(STYLE_LESSON, RATIOS[hot - HOT_RATIO0])
        elif hot == HOT_STYLE_COURSE:
            self._start(STYLE_COURSE)
        elif hot == HOT_STYLE_CLIFF:
            self._start(STYLE_CLIFFNOTES)


class BookPickScreen(kit.KitScreen):
    """Opened by 'Build a lesson' on Home: send a new book with LocalSend or select a book on the CyberSlate,
    then choose Course or CliffNotes on StylePickScreen."""
    name = "academy_pick_book"
    PER_PAGE = 5

    def __init__(self, app, style: str = "") -> None:
        super().__init__(app)
        self.books = app.device_books()
        self.preset_style = style if style in VALID_STYLES else ""
        self.page = 0

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Select a book")
        y = HEADER_H + 18

        # Top action card: Send new book with LocalSend (saved to shared library for Read Along too!)
        lsh = 130.0
        d.round_rect(MARGIN, y, W, lsh, 22, BLACK)
        d.text_box(BOLD, 12.5, MARGIN + 24, y + 18, W - 80, 34, LEFT, WHITE, "Send new book with LocalSend")
        d.text_wrap(SANS, 8.8, MARGIN + 24, y + 56, W - 80, 2, 0, LEFT, LIGHT,
                    "Send an EPUB from your phone — added to your library so Read Along can use it too.")
        d.text_box(BOLD, 15, DW - MARGIN - 48, y, 30, lsh, RIGHT, WHITE, "›")
        d.hot_shape(HOT_LOCALSEND, MARGIN, y, W, lsh, MARGIN, y, W, lsh, 22)
        y += lsh + 18

        d.text_box(SEMI, 8.5, MARGIN, y, W, 24, LEFT, GRAY, "SELECT A BOOK TO USE")
        y += 30

        if not self.books:
            d.text_box(BOLD, 12.5, MARGIN, y + 80, W, 42, CENTRE, BLACK, "No DRM-free books on device yet")
            d.text_wrap(SANS, 9.8, MARGIN + 24, y + 132, W - 48, 0, 0, CENTRE, DARK,
                        "Use LocalSend above or put DRM-free .epub, .md, or .txt files in your books or documents folder.")
            return

        np = max(1, (len(self.books) + self.PER_PAGE - 1) // self.PER_PAGE)
        self.page = max(0, min(self.page, np - 1))
        lo = self.page * self.PER_PAGE
        hi = min(len(self.books), lo + self.PER_PAGE)
        rh = 104.0
        for idx in range(lo, hi):
            rel, sz = self.books[idx]
            name = os.path.basename(rel)
            stem, ext = os.path.splitext(name)
            d.round_rect(MARGIN, y, W, rh - 14, 18, WHITE)
            d.round_frame(MARGIN, y, W, rh - 14, 18, 2.5, BLACK)
            d.text_box(BOLD, 11.5, MARGIN + 20, y + 14, W - 90, 36, LEFT, BLACK, stem)
            mb = "%.1f MB" % (sz / 1e6) if sz >= 100000 else "%d KB" % max(1, sz // 1024)
            d.text_box(SANS, 8.5, MARGIN + 20, y + 52, W - 70, 26, LEFT, GRAY, "%s · %s" % (ext.lstrip(".").upper(), mb))
            d.text_box(BOLD, 13, DW - MARGIN - 44, y, 28, rh - 14, RIGHT, BLACK, "›")
            d.hot_shape(HOT_BOOK0 + idx, MARGIN, y, W, rh - 14, MARGIN, y, W, rh - 14, 18)
            y += rh
        if np > 1:
            py = DH - 74
            d.text_box(SANS, 9.5, MARGIN, py + 8, W, 36, CENTRE, DARK, "Page %d of %d" % (self.page + 1, np))
            if self.page > 0: d.small_button(HOT_PREV_P, MARGIN, py, 120, 52, "‹ Prev")
            if self.page + 1 < np: d.small_button(HOT_NEXT_P, DW - MARGIN - 120, py, 120, 52, "Next ›")

    def _proceed(self, full: str) -> None:
        bm = _bm()
        try:
            book = bm.read_source(full)
        except bm.NotABook as e:
            self.app.toast(str(e)); return
        if self.preset_style:
            slug_id, err = self.app.builder.start_source(full, style=self.preset_style)
            if err:
                self.app.toast(err); return
            self.app.pop()
            self.app.push(BuildScreen, slug_id)
            return
        self.app.push(StylePickScreen, full, book)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_LOCALSEND:
            self.app.localsend(kinds=["book"], max_files=1); return
        if hot == HOT_PREV_P and self.page > 0: self.page -= 1; self.app.redraw(RD_FLASH); return
        if hot == HOT_NEXT_P: self.page += 1; self.app.redraw(RD_FLASH); return
        if hot >= HOT_BOOK0:
            idx = hot - HOT_BOOK0
            if 0 <= idx < len(self.books):
                rel, _ = self.books[idx]
                imported = self.app.import_book(rel)
                if not imported:
                    self.app.toast("Could not copy that book"); return
                self._proceed(os.path.join(self.app.data, imported))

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
            import shutil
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
            self.books = self.app.device_books()
            self._proceed(src)


class BuildScreen(kit.KitScreen):
    """Live progress & Course Blueprint approval screen for an ABVStudio or on-device book/dossier build."""
    name = "academy_build"

    def __init__(self, app, slug: str) -> None:
        super().__init__(app)
        self.slug = slug
        self._poll_gen = 0
        self.pins: "dict[str, int] | None" = None   # a lesson course's plan as the reader would have it (None: as it was made)
        self.page = 0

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
        style = str(m.get("style") or STYLE_COURSE)
        is_cn = (style == STYLE_CLIFFNOTES)
        item_word = "chapter" if is_cn else "lesson"
        item_cap = "Chapter" if is_cn else "Lesson"
        what = "CliffNotes" if is_cn else (style_label(style, int(m.get("ratio") or 0)) if style == STYLE_LESSON else "Course")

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
                "%s (%d of %d ready)" % (what, len(done_u), n_u) if (done_u or style == STYLE_LESSON)
                else "Proposed %s plan (%d %ss)" % (what, n_u, item_word)
            )
            if style == STYLE_LESSON and bp.get("minutes"):
                hdr += " · about %s" % _lm().minutes_label(int(bp["minutes"]))
            d.text_box(SEMI, 9.5, MARGIN, y, W, 28, LEFT, GRAY, hdr)
            y += 32
            bot_lim = DH - 196 if st in ("plan_ready", "paused", "error") and rem else DH - 124
            chapters = bp.get("chapters") if style == STYLE_LESSON and isinstance(bp.get("chapters"), list) else None
            if chapters:
                # A lesson course's plan: each chapter's share and why, and (when nothing is being made) less or more of it
                can_pin = st not in ACTIVE_STATUSES
                made = {str(k): int(v) for k, v in (bp.get("pins") or {}).items() if v}
                pins = made if self.pins is None else self.pins
                tot_w = max(1, int(bp.get("words") or 1))
                rh = 86.0
                y += 6
                per = max(3, int((DH - 124 - 62 - y) // rh))
                np = max(1, (len(chapters) + per - 1) // per)
                self.page = max(0, min(self.page, np - 1))
                for i in range(self.page * per, min(len(chapters), (self.page + 1) * per)):
                    c = chapters[i]
                    pin = int(pins.get(str(c.get("chapter")), 0) or 0)
                    cw = 118.0 if can_pin else 0.0
                    share = "%d%%" % max(1, round(100.0 * int(c.get("words") or 0) / tot_w))
                    sw = self.app.text_w(SEMI, 9.2, share) + 14.0
                    d.text_box(BOLD, 10.0, MARGIN, y, W - cw - sw - 8, 30, LEFT, BLACK, str(c.get("title", "")))
                    d.text_box(SEMI, 9.2, DW - MARGIN - cw - sw, y, sw, 30, RIGHT, DARK, share)
                    note = ("More of it, when made again" if pin > 0 else "Less of it, when made again") if pin != int(made.get(str(c.get("chapter")), 0) or 0) and pin else (
                        ("Passed over: %s" % c["skip"]) if c.get("skip") else str(c.get("why", "")))
                    d.text_wrap(SANS, 8.6, MARGIN, y + 32, W - cw - 12, 1, 0, LEFT, GRAY, note)
                    if can_pin:
                        for k, (lbl, on) in enumerate((("−", pin < 0), ("+", pin > 0))):
                            bx = DW - MARGIN - cw + 8 + k * 56.0
                            d.round_rect(bx, y + 8, 48, 48, 24, BLACK if on else WHITE)
                            d.round_frame(bx, y + 8, 48, 48, 24, 2.2, BLACK)
                            d.text_box(BOLD, 13, bx, y + 6, 48, 48, CENTRE, WHITE if on else BLACK, lbl)
                            d.hot_shape(HOT_PIN0 + 2 * i + k, bx - 4, y + 2, 56, 60, bx, y + 8, 48, 48, 24)
                    d.hline(MARGIN, DW - MARGIN, y + rh - 8, 1.0, LIGHT)
                    y += rh
                if np > 1:
                    py = DH - 124 - 58
                    d.text_box(SANS, 8.8, MARGIN, py + 8, W, 30, CENTRE, DARK, "%d of %d" % (self.page + 1, np))
                    if self.page > 0: d.small_button(HOT_PREV_P, MARGIN, py, 110, 46, "‹")
                    if self.page + 1 < np: d.small_button(HOT_NEXT_P, DW - MARGIN - 110, py, 110, 46, "›")
            for i, u in enumerate([] if chapters else units):
                if y + 92 > bot_lim:
                    more = n_u - i
                    d.text_box(SANS, 8.8, MARGIN + 22, y, W - 22, 24, LEFT, GRAY, "+ %d more %s%s" % (more, item_word, "" if more == 1 else "s"))
                    break
                mark = "✓ " if i in done_u else "%d. " % (i + 1)
                d.text_box(BOLD, 10.2, MARGIN, y, W, 28, LEFT, GRAY if i in done_u else BLACK, mark + str(u.get("title", "")))
                d.text_wrap(SANS, 8.8, MARGIN + 22, y + 30, W - 22, 2, 0, LEFT, DARK, str(u.get("question", "")))
                y += 96
            by = DH - 176
            tw = kit.TRASH_W
            bw = W - tw - 16
            if chapters and self.pins is not None and self.pins != {str(k): int(v) for k, v in (bp.get("pins") or {}).items() if v}:
                d.button(HOT_REPIN, MARGIN, DH - 104, bw, 74, "Make it again with this plan", 1)
                kit.trash_button(d, HOT_DEL_BUILD, DW - MARGIN - tw, DH - 104 + (74 - kit.TRASH_H) / 2.0)
            elif st in ("plan_ready", "paused", "error") and rem:
                nxt = rem[0]
                one_lbl = "Build %s 1 first" % item_cap if not done_u else "Build %s %d next" % (item_cap, nxt + 1)
                all_lbl = "Build all %d %ss" % (n_u, item_word) if not done_u else "Build remaining %d %s%s" % (len(rem), item_word, "" if len(rem) == 1 else "s")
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
            desc = (
                "Researching authoritative sources and compiling your lesson."
                if st == "researching" else
                "Reading the book, finding its cast, and deciding where the time goes. The lessons follow without asking."
                if style == STYLE_LESSON else
                "Reading your source, checking every quote verbatim, and preparing your plan."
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
        if hot in (HOT_PREV_P, HOT_NEXT_P):
            self.page += 1 if hot == HOT_NEXT_P else -1
            self.app.redraw(RD_FLASH); return
        if hot >= HOT_PIN0 and bp and isinstance(bp.get("chapters"), list):
            i, up = divmod(hot - HOT_PIN0, 2)
            if 0 <= i < len(bp["chapters"]):
                if self.pins is None: self.pins = {str(k): int(v) for k, v in (bp.get("pins") or {}).items() if v}
                key, want = str(bp["chapters"][i].get("chapter")), (1 if up else -1)
                if self.pins.get(key) == want: self.pins.pop(key)
                else: self.pins[key] = want
                self.app.redraw(RD_FAST)
            return
        if hot == HOT_REPIN and self.pins is not None:
            pins = dict(self.pins)

            def again() -> None:
                self.pins = None
                bmgr.repin(self.slug, pins)
                if m.get("remote"): self.start_poll()
                self.app.redraw(RD_FAST)
            kit.Confirm.ask(self.app, e, "Make these lessons again?",
                            "The lessons of this course are made again to the new plan and replace the ones here. What you have heard of them starts over.", again)
            return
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
