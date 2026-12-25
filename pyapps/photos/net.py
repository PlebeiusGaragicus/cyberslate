"""
net.py — Images' network layer (ABVStudio's /photos + /photos/studio API):
  - Gallery sync (compatible with ABVStudio's /photos): canvases as albums, pictures fetched
    as needed (toned for monochrome or color e-ink), votes & stars queued offline and synced.
  - Studio API (/photos/studio/...): capabilities (engines, styles, templates, queue),
    Qwen4 model-family prompt compilation, batch creation (1-100 attempts, 6-step Draft or full),
    live streaming batch status, cancel / +more, 40-step Finish, SeedVR2 Upscale, starring,
    tagging & asset metadata, rich info + color palette + lineage, and cross-canvas asset search.

Every request goes through app.https(auth="keys"): cyberslate adds the key itself (Bearer:
photos.env's PHOTOS_KEY, else storytime.env's STORY_KEY, else llm.env's API_KEY), only to
ABVStudio's host, and stops after a 401 until a key file changes.
"""
import json
import os
import re

_SAFE_SEG = re.compile(r"^[A-Za-z0-9_.-]+$")


def _url_quote(s):
    s = str(s)
    if _SAFE_SEG.match(s):
        return s
    import urllib.parse
    return urllib.parse.quote(s, safe="")

PARALLEL = 4   # (pictures in flight: each is a process and a TLS handshake, ~0.47 s of CPU on the slate's two cores)
# Thumbnails (grid/): ~THUMB_PX pixels regardless of aspect ratio at JPEG quality THUMB_Q—crisp enough for grid
# previews while keeping decode fast and small (~40 KB vs ~60–230 KB at 600 px); full-screen view fetches full res.
# Already-cached thumbnails stay (cyberslate caches their decodes); newly fetched ones use this size.
THUMB_PX, THUMB_Q, THUMB_W_UNKNOWN = 200_000, 80, 448
THUMBS_PER_REQ = 8   # (GET thumbs: ~40 KB each; a few requests at once still, so the first come early)


def thumb_w(w=0, h=0):
    """The width a thumbnail is asked at: THUMB_PX pixels at its shape (unknown: THUMB_W_UNKNOWN)."""
    if not (w and h and w > 0 and h > 0): return THUMB_W_UNKNOWN
    return max(240, min(720, int(round((THUMB_PX * w / h) ** 0.5 / 8)) * 8))


FILL_CHUNK = 12   # (a background fill's pictures a job: a picture on screen waits for one chunk at most, not an album)
SAFE = re.compile(r"^[A-Za-z0-9_][A-Za-z0-9_.-]*$")


class Net:
    def __init__(self, app):
        self.app = app
        self.P = app.data
        for d in ("albums", "grid", "full", "votes", "stars", "styles", "studio", ".get"):
            os.makedirs(os.path.join(self.P, d), exist_ok=True)
        self.tone = "color" if app.hello.get("color") else "eink"
        self.on_pic = None   # on_pic(KIND, ID): a picture just came ("grid" or "full"), before its job ends
        self.sizes = {}      # ID: (w, h), what the app knows of a picture's shape (its thumbnail's width: thumb_w)
        self.batch_ok = None # GET thumbs answered (True), or the server hasn't it (False: one picture a request)
        self.more = False
        self._base = None

    def base(self):
        if self._base is not None:
            return self._base
        u = self.app.secret_env("photos.env", "PHOTOS_URL")
        if not u:
            s = self.app.secret_env("storytime.env", "STORY_URL")
            if s: u = s[:-len("/storytime")] + "/photos" if s.endswith("/storytime") else s.rstrip("/") + "/photos"
        self._base = (u or (self.app.studio_origin() + "/photos")).rstrip("/")
        return self._base

    # ---- direct JSON/file Studio calls (independent of album prefetch queue) ----
    def api_json(self, method, path, cb, body=None, timeout=90):
        url = self.base() + path

        def got(r):
            if r.ok:
                try: data = r.json()
                except Exception as exc: cb(False, None, "bad json: %s" % exc, r.status); return
                cb(True, data, "", r.status)
            else:
                if r.refused or r.status in (401, 403): err = "ABVStudio refused the key"
                elif r.status:
                    msg = ""
                    try:
                        j = r.json()
                        if isinstance(j, dict): msg = str(j.get("detail") or (j.get("error") or {}).get("message") or "")
                    except Exception:
                        raw = r.text() if callable(getattr(r, "text", None)) else (getattr(r, "text", "") or "")
                        msg = str(raw).strip()[:120]
                    err = msg or ("ABVStudio error %d" % r.status)
                elif r.error.startswith("No key") or "aren't for" in r.error: err = "No API key configured"
                else: err = "Can't reach ABVStudio"
                cb(False, None, err, r.status)

        self.app.https(url, got, method=method, body=body, auth="keys", timeout=timeout)

    def studio_upload(self, data, name, cb):
        """POST /studio/uploads?name=NAME, the picture's bytes as they are: it becomes a take on ABVStudio's canvas
        "From the slate" ({"take_id", "project_id", "width", "height"}), to be a reference like any other."""
        self.api_json("POST", "/studio/uploads?name=%s" % _url_quote(name[:120]),
                      lambda ok, d, e, _: cb(ok, d, e), body=bytes(data), timeout=120)

    def studio_caps(self, cb):
        def done(ok, data, err, code):
            if ok and isinstance(data, dict):
                self._save_json("studio/capabilities.json", data)
            cb(ok, data, err)
        self.api_json("GET", "/studio/capabilities", done, timeout=20)

    def studio_batches(self, cb, limit=24):
        def done(ok, data, err, code):
            if ok and isinstance(data, dict):
                self._save_json("studio/batches.json", data)
            cb(ok, data, err)
        self.api_json("GET", "/studio/batches?limit=%d" % limit, done, timeout=25)

    def studio_batch(self, bid, cb):
        self.api_json("GET", "/studio/batches/%s" % _url_quote(bid), lambda ok, d, e, _: cb(ok, d, e), timeout=25)

    def studio_compile(self, payload, cb):
        self.api_json("POST", "/studio/compile", lambda ok, d, e, _: cb(ok, d, e), body=payload, timeout=110)

    def studio_create_sketch(self, payload, cb):
        self.api_json("POST", "/studio/sketches", lambda ok, d, e, _: cb(ok, d, e), body=payload, timeout=45)

    def studio_create_batch(self, payload, cb):
        self.api_json("POST", "/studio/batches", lambda ok, d, e, _: cb(ok, d, e), body=payload, timeout=60)

    def studio_submit(self, payload, cb):
        """POST /studio/submit {compile, batch}: ABVStudio keeps it and does the rest (Qwen4's prompts, the batch), so
        the slate may close once it's answered (202: the sending as a batch summary, id "s-…"). cb(ok, data, err, code):
        code 404 from a server without it."""
        self.api_json("POST", "/studio/submit", cb, body=payload, timeout=45)

    def studio_cancel_batch(self, bid, include_running, cb):
        self.api_json("POST", "/studio/batches/%s/cancel" % _url_quote(bid),
                      lambda ok, d, e, _: cb(ok, d, e), body={"include_running": bool(include_running)}, timeout=30)

    def studio_more_batch(self, bid, count, cb):
        self.api_json("POST", "/studio/batches/%s/more" % _url_quote(bid),
                      lambda ok, d, e, _: cb(ok, d, e), body={"count": int(count)}, timeout=45)

    def studio_group_more(self, bid, node_id, count, cb):
        self.api_json("POST", "/studio/batches/%s/groups/%s/more" % (_url_quote(bid), _url_quote(node_id)),
                      lambda ok, d, e, _: cb(ok, d, e), body={"count": int(count)}, timeout=45)

    def studio_add_varieties(self, bid, payload, cb):
        self.api_json("POST", "/studio/batches/%s/varieties" % _url_quote(bid),
                      lambda ok, d, e, _: cb(ok, d, e), body=payload or {}, timeout=120)

    def studio_recent(self, cb, limit=24):
        def done(ok, data, err, code):
            if ok and isinstance(data, dict):
                self._save_json("studio/recent.json", data)
            cb(ok, data, err)
        self.api_json("GET", "/studio/recent?limit=%d" % limit, done, timeout=25)

    def studio_finish(self, tid, payload, cb):
        self.api_json("POST", "/studio/takes/%s/finish" % _url_quote(tid),
                      lambda ok, d, e, _: cb(ok, d, e), body=payload or {}, timeout=45)

    def studio_upscale(self, tid, payload, cb):
        self.api_json("POST", "/studio/takes/%s/upscale" % _url_quote(tid),
                      lambda ok, d, e, _: cb(ok, d, e), body=payload or {}, timeout=45)

    def studio_star(self, tid, starred, cb):
        self.api_json("POST", "/studio/takes/%s/star" % _url_quote(tid),
                      lambda ok, d, e, _: cb(ok, d, e), body={"starred": bool(starred)}, timeout=20)

    def studio_patch_meta(self, tid, payload, cb):
        self.api_json("PATCH", "/studio/takes/%s/meta" % _url_quote(tid),
                      lambda ok, d, e, _: cb(ok, d, e), body=payload, timeout=25)

    def studio_info(self, tid, cb):
        self.api_json("GET", "/studio/takes/%s/info" % _url_quote(tid),
                      lambda ok, d, e, _: cb(ok, d, e), timeout=25)

    def studio_assets(self, params, cb):
        import urllib.parse
        qs = urllib.parse.urlencode({k: v for k, v in (params or {}).items() if v not in ("", None, 0, False)})
        path = "/studio/assets" + ("?" + qs if qs else "")
        def done(ok, data, err, code):
            if ok and isinstance(data, dict) and not (params or {}).get("q") and not (params or {}).get("tag") and not (params or {}).get("kind"):
                key = "studio/assets-starred.json" if (params or {}).get("starred") else "studio/assets-all.json"
                self._save_json(key, data)
            cb(ok, data, err)
        self.api_json("GET", path, done, timeout=30)

    def studio_projects(self, cb):
        self.api_json("GET", "/studio/projects", lambda ok, d, e, _: cb(ok, d, e), timeout=20)

    def studio_style_thumb(self, sid, cb):
        if not SAFE.match(sid): cb(False); return
        dst = os.path.join(self.P, "styles", sid + ".jpg")
        if os.path.exists(dst): cb(os.path.getsize(dst) > 0); return
        tmp = os.path.join(self.P, ".get", "style-" + sid + ".jpg")
        q = "?w=600" + ("" if self.tone == "eink" else "&tone=" + self.tone)
        def got(r):
            if r.ok:
                try: os.replace(tmp, dst)
                except OSError: pass
                cb(True)
            else:
                try: os.unlink(tmp)
                except OSError: pass
                cb(False)
        self.app.https(self.base() + "/studio/styles/%s.jpg%s" % (sid, q), got, save=tmp, auth="keys", timeout=30)

    def _save_json(self, rel, data):
        p = os.path.join(self.P, rel)
        try:
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p + ".tmp", "w") as f: json.dump(data, f)
            os.replace(p + ".tmp", p)
        except OSError:
            pass

    def load_json(self, rel, default=None):
        try:
            with open(os.path.join(self.P, rel)) as f: return json.load(f)
        except (OSError, ValueError):
            return default

    # ---- one request in the serial gallery queue ----
    def req(self, method, path, cb, save=None, body=None, headers=None, timeout=90):
        self.app.https(self.url + path, cb, method=method, save=save, body=body, headers=headers, auth="keys", timeout=timeout)

    def bad(self, r):   # the first thing that went wrong: net, auth, server CODE, config
        if self.fail: return
        if r.refused or r.status in (401, 403): self.fail = "auth"
        elif r.status: self.fail = "server %d" % r.status
        elif r.error.startswith("No key") or "aren't for" in r.error: self.fail = "config"
        else: self.fail = "net"

    def start(self, done):
        self.url, self.fail, self.n, self.done_cb, self.more = self.base(), "", 0, done, False

    def end(self):   # "ok N", "ok N more" (a fill that has pictures left for its next job), or what failed
        line = self.fail or "ok %d%s" % (self.n, " more" if self.more else "")
        if self.fail: self.app.logm("photos: %s" % line)
        self.done_cb(True, line)

    # ---- the gallery sync jobs ----
    def run(self, args, done):
        self.start(done)
        if not args: self.sync()
        elif args[0] == "album":
            if not SAFE.match(args[1]): self.fail = "server bad-id"; self.end(); return
            self.photos_tsv(args[1], lambda upd: self.end())
        elif args[0] == "get":   # get thumb ID… (grid/) | get 1072 ID… (full/)
            if args[1] == "thumb": self.fetch(0, "grid", args[2:], self.end)
            else:
                w = int(args[1]) if args[1].isdigit() else 1072
                self.fetch(w, "grid" if w <= 800 else "full", args[2:], self.end)
        elif args[0] == "fill":
            aid, kind = args[1], args[2] if len(args) > 2 else "grid"
            if not SAFE.match(aid): self.fail = "server bad-id"; self.end(); return

            def listed(upd):
                if self.fail: self.end(); return
                ids = []
                try:
                    for l in open(os.path.join(self.P, "albums", aid, "photos.tsv")):
                        f = l.split("\t")
                        if not l.strip(): continue
                        ids.append(f[0])
                        if len(f) > 2 and f[1].isdigit() and f[2].isdigit(): self.sizes.setdefault(f[0], (int(f[1]), int(f[2])))
                except OSError: pass

                def fetched():
                    if not self.fail and not self.more:
                        with open(os.path.join(self.P, "albums", aid, "filled." + kind), "w") as f: f.write(upd + "\n")
                    self.end()
                self.fetch(1072 if kind == "full" else 0, kind, ids, fetched, FILL_CHUNK)
            self.photos_tsv(aid, listed)
        else: self.fail = "server bad-job"; self.end()

    def updated_of(self, aid):
        try:
            for l in open(os.path.join(self.P, "albums.tsv")):
                f = l.rstrip("\n").split("\t")
                if f[0] == aid and len(f) > 4: return f[4]
        except OSError: pass
        return ""

    def photos_tsv(self, aid, then):   # albums/ID/photos.tsv, fetched only when albums.tsv's "updated" for it moved
        A = os.path.join(self.P, "albums", aid)
        os.makedirs(A, exist_ok=True)
        upd = self.updated_of(aid)
        try: had = open(os.path.join(A, "updated")).read().strip()
        except OSError: had = None
        if os.path.exists(os.path.join(A, "photos.tsv")) and upd and had == upd: then(upd); return

        def got(r):
            if r.ok:
                os.replace(os.path.join(A, "photos.tsv.part"), os.path.join(A, "photos.tsv"))
                with open(os.path.join(A, "updated"), "w") as f: f.write(upd + "\n")
                self.n += 1
            else: self.bad(r)
            then(upd)
        self.req("GET", "/albums/%s/photos.tsv" % aid, got, save=os.path.join(A, "photos.tsv.part"))

    def fetch(self, w, d, ids, then, limit=0):   # those not here yet, PARALLEL at a time (LIMIT: the first so many)
        """W 0: thumbnails (grid/), THUMBS_PER_REQ to a request (GET thumbs: one handshake for several; one at a time
        at thumb_w from a server without it); else each picture W wide."""
        todo = [i for i in dict.fromkeys(ids) if SAFE.match(i) and not os.path.exists(os.path.join(self.P, d, i + ".jpg"))]
        if limit and len(todo) > limit: todo, self.more = todo[:limit], True
        if not w and self.batch_ok is not False:
            todo = [todo[k:k + THUMBS_PER_REQ] for k in range(0, len(todo), THUMBS_PER_REQ)]
        st = {"next": 0, "inflight": 0, "ended": False}
        tone_q = "" if self.tone == "eink" else "&tone=" + self.tone

        def came(pid, tmp):   # (a picture whole in TMP: put in place)
            os.replace(tmp, os.path.join(self.P, d, pid + ".jpg"))
            self.n += 1
            if self.on_pic: self.on_pic(d, pid)

        def gone(pid): open(os.path.join(self.P, d, pid + ".jpg"), "w").close()   # (gone there: not asked again)

        def pump():
            while st["inflight"] < PARALLEL and st["next"] < len(todo) and not self.fail:
                unit = todo[st["next"]]
                st["next"] += 1
                st["inflight"] += 1
                if isinstance(unit, list):
                    tmp = os.path.join(self.P, ".get", "thumbs-%s.bin" % unit[0])

                    def got_many(r, unit=unit, tmp=tmp):
                        if r.ok: self.split_thumbs(tmp, unit, came, gone)
                        elif r.status == 404 and self.batch_ok is not True:   # (a server from before it: one at a time)
                            self.batch_ok = False
                            todo.extend(unit)
                        else: self.bad(r)
                        if r.ok: self.batch_ok = True
                        try: os.unlink(tmp)
                        except OSError: pass
                        st["inflight"] -= 1
                        pump()
                    self.req("GET", "/thumbs?ids=%s&px=%d&q=%d%s" % (",".join(unit), THUMB_PX, THUMB_Q, tone_q), got_many,
                             save=tmp, timeout=120)
                    continue
                pid = unit
                tmp = os.path.join(self.P, ".get", pid + ".jpg")

                def got(r, pid=pid, tmp=tmp):
                    if r.ok: came(pid, tmp)
                    elif r.status == 404: gone(pid)
                    else: self.bad(r)
                    st["inflight"] -= 1
                    pump()
                q = "?w=%d%s" % (w, tone_q) if w else "?w=%d&q=%d%s" % (thumb_w(*self.sizes.get(pid, (0, 0))), THUMB_Q, tone_q)
                self.req("GET", "/%s.jpg%s" % (pid, q), got, save=tmp, timeout=120)
            if not st["inflight"] and not st["ended"] and (st["next"] >= len(todo) or self.fail):
                st["ended"] = True
                if d == "full": self.trim()
                then()
        pump()

    def split_thumbs(self, path, asked, came, gone):
        """GET thumbs' answer: for each id in turn "ID\tLENGTH\n" and LENGTH bytes (0: none such). Only ids asked
        for, only whole JPEGs; anything else ends the reading (what's missing is asked for again later)."""
        try:
            with open(path, "rb") as f: b = f.read()
        except OSError: return
        pos, want = 0, set(asked)
        while pos < len(b):
            nl = b.find(b"\n", pos, pos + 200)
            if nl < 0: return
            try:
                pid, n = b[pos:nl].decode("ascii").split("\t")
                n = int(n)
            except ValueError: return
            pos = nl + 1
            if pid not in want or n < 0 or pos + n > len(b): return
            if n == 0: gone(pid)
            elif b[pos:pos + 2] == b"\xff\xd8":
                tmp = os.path.join(self.P, ".get", pid + ".jpg")
                with open(tmp, "wb") as o: o.write(b[pos:pos + n])
                came(pid, tmp)
            pos += n

    def trim(self):   # the newest 400 full pictures kept (~80 MB)
        F = os.path.join(self.P, "full")
        try: names = sorted(os.listdir(F), key=lambda n: os.path.getmtime(os.path.join(F, n)), reverse=True)
        except OSError: return
        for n in names[400:]:
            try: os.unlink(os.path.join(F, n))
            except OSError: pass

    def sync(self):
        """Send queued votes & stars, then fetch albums.tsv."""
        V = os.path.join(self.P, "votes")
        votes = sorted(os.listdir(V)) if os.path.isdir(V) else []
        S = os.path.join(self.P, "stars")
        stars = sorted(os.listdir(S)) if os.path.isdir(S) else []

        def next_star(j):
            while j < len(stars) and not self.fail:
                pid = stars[j]
                try: val = open(os.path.join(S, pid)).read().strip()
                except OSError: j += 1; continue
                if val not in ("0", "1") or not SAFE.match(pid):
                    try: os.unlink(os.path.join(S, pid))
                    except OSError: pass
                    j += 1; continue

                def sent_s(r, pid=pid, val=val, j=j):
                    if r.ok or r.status == 404:
                        try:
                            if open(os.path.join(S, pid)).read().strip() == val: os.unlink(os.path.join(S, pid))
                        except OSError: pass
                        self.n += 1
                    else: self.bad(r)
                    next_star(j + 1)
                self.req("POST", "/studio/takes/%s/star" % pid, sent_s, body={"starred": val == "1"})
                return
            if self.fail: self.end(); return

            def listed(r):
                if r.ok: os.replace(os.path.join(self.P, "albums.tsv.part"), os.path.join(self.P, "albums.tsv"))
                else: self.bad(r)
                self.end()
            self.req("GET", "/albums.tsv", listed, save=os.path.join(self.P, "albums.tsv.part"))

        def next_vote(i):
            while i < len(votes) and not self.fail:
                pid = votes[i]
                try: val = open(os.path.join(V, pid)).read().strip()
                except OSError: i += 1; continue
                if val not in ("1", "-1", "0") or not SAFE.match(pid):
                    try: os.unlink(os.path.join(V, pid))
                    except OSError: pass
                    i += 1
                    continue

                def sent(r, pid=pid, val=val, i=i):
                    if r.ok or r.status == 404:
                        try:
                            if open(os.path.join(V, pid)).read().strip() == val: os.unlink(os.path.join(V, pid))   # (not if changed meanwhile)
                        except OSError: pass
                        if r.ok: self.patch_vote(pid, val)
                        self.n += 1
                    else: self.bad(r)
                    next_vote(i + 1)
                self.req("POST", "/%s/vote" % pid, sent, body={"vote": int(val)})
                return
            if self.fail: self.end(); return
            next_star(0)
        next_vote(0)

    def patch_vote(self, pid, val):
        A = os.path.join(self.P, "albums")
        for aid in os.listdir(A) if os.path.isdir(A) else []:
            t = os.path.join(A, aid, "photos.tsv")
            try: lines = open(t).read().split("\n")
            except OSError: continue
            ch = False
            for k, l in enumerate(lines):
                f = l.split("\t")
                if f[0] == pid and len(f) > 5: f[5], ch = val, True; lines[k] = "\t".join(f)
            if ch:
                with open(t + ".tmp", "w") as o: o.write("\n".join(lines))
                os.replace(t + ".tmp", t)
