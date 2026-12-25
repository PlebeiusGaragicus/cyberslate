"""
sync.py — Pure-Python Storytime sync against ABVStudio over app.https(..., auth="keys"),
replacing the old root-executed device/storytime-sync.sh.

Protocol (identical to ABVStudio's /storytime endpoints):
  1. Pending cancellations (requests/ID.cancel) -> DELETE /stories/ID or /booklets/ID
  2. Pending requests (requests/ID.req) -> GET /books/SHA (+ PUT /books/SHA with .tgz if 404),
     then POST /stories or POST /booklets -> rename ID.req to ID.sent
  3. GET /stories.tsv -> server.tsv; download finished EPUBs (books/) + covers (covers/ID.jpg)
  4. GET /booklets.tsv -> server-booklets.tsv; download finished booklets (booklets/ID/)
  5. GET /styles.tsv + style sample JPEGs (styles/NAME.jpg) once per day
"""
from __future__ import annotations

import json
import os
import re
import time
from typing import Callable

DEFAULT_URL = "https://api.abvstudio.net/storytime"


def _read_text(path: str) -> str:
    try:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def _write_atomic(path: str, text: str) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = "%s.tmp.%d" % (path, os.getpid())
    with open(tmp, "w", encoding="utf-8") as f:
        f.write(text)
    os.replace(tmp, path)


def _req_dict(path: str) -> dict[str, str]:
    out: dict[str, str] = {}
    for line in _read_text(path).splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            out[k.strip()] = v.strip()
    return out


def _safe_filename(title: str, sid: str) -> str:
    clean = re.sub(r'[/\\:*?"<>|]', "", title or "").strip()[:80]
    return "%s (%s).epub" % (clean or "Story", sid[:6])


def _set_req_error(path: str, msg: str) -> None:
    lines = [l for l in _read_text(path).splitlines() if not l.startswith("error=")]
    if msg:
        lines.append("error=" + msg)
    _write_atomic(path, "\n".join(lines) + "\n")


class StorySync:
    """Non-blocking sequential state-machine sync running on the Slate app's event loop."""

    def __init__(self, app, on_done: Callable[[str, str, int, int], None]):
        self.a = app
        self.on_done = on_done
        self.running = False
        self.base_url = ""
        self.fail = ""
        self.fail_code = ""
        self.new_count = 0
        self.queue: list[Callable[[], None]] = []

    def _p(self, *parts: str) -> str:
        return os.path.join(self.a.data, *parts)

    def _note_fail(self, r) -> None:
        if self.fail:
            return
        if r.refused or r.status in (401, 403):
            self.fail = "auth"
        elif r.status == 0:
            err = (r.error or "").lower()
            if "no key" in err or "not granted" in err or "aren't for" in err:
                self.fail = "config"
            else:
                self.fail = "net"
        else:
            self.fail = "server"
            self.fail_code = str(r.status)

    def _https(self, path: str, cb, method: str = "GET", headers=None, body=None, save=None, timeout: int = 120):
        self.a.https(self.base_url + path, cb, method=method, headers=headers, body=body, save=save,
                     timeout=timeout, auth="keys")

    def start(self) -> bool:
        if self.running:
            return False
        for d in ("requests", "stories", "covers", "booklets", "styles", "books", "opened", "deleted", "prepared"):
            os.makedirs(self._p(d), exist_ok=True)
        url = (self.a.secret_env("storytime.env", "STORY_URL") or "").strip().rstrip("/")
        self.base_url = url or (self.a.studio_origin() + "/storytime")
        self.running = True
        self.fail = ""
        self.fail_code = ""
        self.new_count = 0
        self.queue = [
            self._step_cancels,
            self._step_requests,
            self._step_stories_list,
            self._step_booklets_list,
            self._step_styles,
        ]
        self._next()
        return True

    def _next(self) -> None:
        if not self.queue:
            self._finish()
            return
        fn = self.queue.pop(0)
        fn()

    def _finish(self) -> None:
        self.running = False
        building = 0
        for name in ("server.tsv", "server-booklets.tsv"):
            for line in _read_text(self._p(name)).splitlines():
                cols = line.split("\t")
                if len(cols) >= 2 and cols[1] not in ("done", "failed", "cancelled", ""):
                    building += 1
        if self.fail:
            self.on_done(self.fail, self.fail_code, building, self.new_count)
        else:
            self.on_done("ok", "", building, self.new_count)

    # ---- Step 1: cancellations ----
    def _step_cancels(self) -> None:
        rdir = self._p("requests")
        cancels = sorted(f for f in os.listdir(rdir) if f.endswith(".cancel"))
        def run_one():
            if not cancels:
                self._next()
                return
            fn = cancels.pop(0)
            sid = fn[:-7]
            is_b = (_req_dict(os.path.join(rdir, sid + ".sent")).get("kind") == "booklet" or
                    _req_dict(os.path.join(rdir, sid + ".req")).get("kind") == "booklet")
            what = "booklets" if is_b else "stories"
            def got(r):
                if r.ok or r.status == 404:
                    for ext in (".cancel", ".req", ".sent"):
                        try: os.unlink(os.path.join(rdir, sid + ext))
                        except OSError: pass
                else:
                    self._note_fail(r)
                run_one()
            self._https("/%s/%s" % (what, sid), got, method="DELETE")
        run_one()

    # ---- Step 2: queued requests ----
    def _step_requests(self) -> None:
        rdir = self._p("requests")
        reqs = sorted(f for f in os.listdir(rdir) if f.endswith(".req"))
        def run_one():
            if not reqs or self.fail:
                self._next()
                return
            fn = reqs.pop(0)
            rpath = os.path.join(rdir, fn)
            sid = fn[:-4]
            rd = _req_dict(rpath)
            book = rd.get("book", "")
            tgz_rel = rd.get("tgz", "")
            if not book:
                run_one()
                return

            def post_req():
                if rd.get("kind") == "booklet":
                    payload = {"id": sid, "book": book, "model": rd.get("model", "")}
                    if rd.get("style"):
                        payload["style"] = rd["style"]
                    def got_b(r):
                        if r.ok:
                            _set_req_error(rpath, "")
                            try: os.replace(rpath, os.path.join(rdir, sid + ".sent"))
                            except OSError: pass
                        elif r.status in (404, 405):
                            _set_req_error(rpath, "ABVStudio can't illustrate books yet: it waits")
                        else:
                            self._note_fail(r)
                        run_one()
                    self._https("/booklets", got_b, method="POST",
                                headers={"Content-Type": "application/json"}, body=payload)
                else:
                    payload = {"id": sid, "book": book, "minutes": int(rd.get("minutes") or 30), "model": rd.get("model", "")}
                    def got_s(r):
                        if r.ok:
                            try: os.replace(rpath, os.path.join(rdir, sid + ".sent"))
                            except OSError: pass
                        else:
                            self._note_fail(r)
                        run_one()
                    self._https("/stories", got_s, method="POST",
                                headers={"Content-Type": "application/json"}, body=payload)

            def checked_book(r):
                if r.ok:
                    post_req()
                elif r.status == 404:
                    tgz_abs = self._p(tgz_rel) if tgz_rel else self._p("prepared", book + ".tgz")
                    if not os.path.isfile(tgz_abs):
                        _set_req_error(rpath, "the book's text is gone — choose the book again")
                        run_one()
                        return
                    try:
                        with open(tgz_abs, "rb") as f:
                            raw = f.read()
                    except OSError:
                        _set_req_error(rpath, "couldn't read prepared book")
                        run_one()
                        return
                    def put_done(r2):
                        if r2.ok:
                            post_req()
                        else:
                            self._note_fail(r2)
                            run_one()
                    self._https("/books/" + book, put_done, method="PUT",
                                headers={"Content-Type": "application/gzip"}, body=raw)
                else:
                    self._note_fail(r)
                    run_one()

            self._https("/books/" + book, checked_book, method="GET")
        run_one()

    # ---- Step 3: stories.tsv + EPUBs + covers ----
    def _step_stories_list(self) -> None:
        if self.fail and not (self.fail == "server" and self.fail_code == "409"):
            self._next()
            return
        def got(r):
            if not r.ok:
                self._note_fail(r)
                self._next()
                return
            tsv = r.text
            _write_atomic(self._p("server.tsv"), tsv)
            rows = [l for l in tsv.splitlines() if l.strip()]
            epubs = []
            covers = []
            for row in rows:
                cols = row.split("\t")
                if len(cols) < 17 or cols[1] != "done":
                    continue
                sid, title, cov, upd = cols[0], cols[9], cols[15], cols[16]
                if os.path.exists(self._p("deleted", sid)):
                    continue
                st_path = self._p("stories", sid + ".tsv")
                need_epub = True
                old_epub = ""
                if os.path.isfile(st_path):
                    lines = _read_text(st_path).splitlines()
                    old_row = lines[0] if lines else ""
                    old_epub = lines[1] if len(lines) > 1 else ""
                    old_cols = old_row.split("\t")
                    if len(old_cols) >= 17 and old_cols[16] == upd and old_epub and os.path.exists(old_epub):
                        need_epub = False
                        if old_row != row:
                            _write_atomic(st_path, row + "\n" + old_epub + "\n")
                if need_epub:
                    epubs.append((sid, title, row, old_epub))
                if cov == "1":
                    covers.append(sid)

            def fetch_covers():
                if not covers or self.fail:
                    self._next()
                    return
                sid = covers.pop(0)
                cpath = self._p("covers", sid + ".jpg")
                if not os.path.isfile(self._p("stories", sid + ".tsv")) or os.path.isfile(cpath):
                    fetch_covers()
                    return
                def got_c(r2):
                    if r2.ok:
                        self.new_count += 1
                    fetch_covers()
                self._https("/stories/%s/cover" % sid, got_c, save=cpath)

            def fetch_epubs():
                if not epubs or self.fail:
                    fetch_covers()
                    return
                sid, title, row, old_epub = epubs.pop(0)
                dst = self._p("books", _safe_filename(title, sid))
                def got_e(r2):
                    if r2.ok:
                        if old_epub and old_epub != dst:
                            try: os.unlink(old_epub)
                            except OSError: pass
                        try: os.unlink(self._p("covers", sid + ".jpg"))
                        except OSError: pass
                        _write_atomic(self._p("stories", sid + ".tsv"), row + "\n" + dst + "\n")
                        for ext in (".sent", ".req"):
                            try: os.unlink(self._p("requests", sid + ext))
                            except OSError: pass
                        self.new_count += 1
                    else:
                        self._note_fail(r2)
                    fetch_epubs()
                self._https("/stories/%s/epub" % sid, got_e, save=dst)

            fetch_epubs()
        self._https("/stories.tsv", got)

    # ---- Step 4: booklets.tsv + pictures ----
    def _step_booklets_list(self) -> None:
        if self.fail:
            self._next()
            return
        def got(r):
            if r.status in (404, 405):
                try: os.unlink(self._p("server-booklets.tsv"))
                except OSError: pass
                self._next()
                return
            if not r.ok:
                self._note_fail(r)
                self._next()
                return
            tsv = r.text
            _write_atomic(self._p("server-booklets.tsv"), tsv)
            todo = []
            for row in tsv.splitlines():
                cols = row.split("\t")
                if len(cols) < 15 or cols[1] != "done":
                    continue
                sid, cov, upd = cols[0], cols[13], cols[14]
                if os.path.exists(self._p("deleted", sid)):
                    continue
                bdir = self._p("booklets", sid)
                btsv = os.path.join(bdir, "booklet.tsv")
                if os.path.isfile(btsv):
                    old_row = _read_text(btsv).splitlines()[0] if _read_text(btsv) else ""
                    oc = old_row.split("\t")
                    if len(oc) >= 15 and oc[14] == upd:
                        if old_row != row:
                            _write_atomic(btsv, row + "\n")
                        continue
                todo.append((sid, cov, row))

            def fetch_one():
                if not todo or self.fail:
                    self._next()
                    return
                sid, cov, row = todo.pop(0)
                tdir = self._p("booklets", "." + sid + ".tmp")
                bdir = self._p("booklets", sid)
                os.makedirs(tdir, exist_ok=True)
                ptsv = os.path.join(tdir, "pictures.tsv")
                def got_ptsv(r2):
                    if not r2.ok:
                        self._note_fail(r2)
                        fetch_one()
                        return
                    nums = [l.split("\t")[0] for l in _read_text(ptsv).splitlines() if l.split("\t")[0].isdigit()]
                    def finish_b():
                        _write_atomic(os.path.join(tdir, "booklet.tsv"), row + "\n")
                        if os.path.isdir(bdir):
                            for fn in os.listdir(bdir):
                                try: os.unlink(os.path.join(bdir, fn))
                                except OSError: pass
                            try: os.rmdir(bdir)
                            except OSError: pass
                        os.replace(tdir, bdir)
                        for ext in (".sent", ".req"):
                            try: os.unlink(self._p("requests", sid + ext))
                            except OSError: pass
                        self.new_count += 1
                        fetch_one()

                    def fetch_cov():
                        if cov == "1":
                            self._https("/booklets/%s/cover" % sid, lambda _: finish_b(),
                                        save=os.path.join(tdir, "cover.jpg"))
                        else:
                            finish_b()

                    def fetch_pic():
                        if not nums:
                            fetch_cov()
                            return
                        n = nums.pop(0)
                        def got_p(r3):
                            if not r3.ok:
                                self._note_fail(r3)
                                fetch_one()
                                return
                            fetch_pic()
                        self._https("/booklets/%s/pictures/%s" % (sid, n), got_p,
                                    save=os.path.join(tdir, "%s.jpg" % n))
                    fetch_pic()
                self._https("/booklets/%s/pictures.tsv" % sid, got_ptsv, save=ptsv)
            fetch_one()
        self._https("/booklets.tsv", got)

    # ---- Step 5: styles.tsv + samples ----
    def _step_styles(self) -> None:
        if self.fail:
            self._next()
            return
        sp = self._p("styles.tsv")
        fresh = os.path.isfile(sp) and (time.time() - os.path.getmtime(sp)) < 86400

        def fetch_samples():
            names = []
            for line in _read_text(sp).splitlines():
                nm = line.split("\t")[0].strip()
                if nm and re.match(r"^[A-Za-z0-9_-]+$", nm) and not os.path.isfile(self._p("styles", nm + ".jpg")):
                    names.append(nm)
            def one():
                if not names:
                    self._next()
                    return
                nm = names.pop(0)
                self._https("/styles/%s.jpg" % nm, lambda _: one(), save=self._p("styles", nm + ".jpg"))
            one()

        if fresh:
            fetch_samples()
            return
        def got_st(r):
            if r.ok:
                _write_atomic(sp, r.text)
            fetch_samples()
        self._https("/styles.tsv", got_st)
