"""
net.py — Images' network layer (ABVStudio's /photos + /photos/studio API):
  - Gallery sync (compatible with ABVStudio's /photos): canvases as albums, pictures fetched
    as needed (toned for monochrome or color e-ink), votes & stars queued offline and synced.
  - Studio API (/photos/studio/...): capabilities (engines, styles, templates, queue),
    Qwen4 model-family prompt compilation, batch creation (1-100 attempts, 6-step Draft or full),
    live streaming batch status, cancel / +more, 40-step Finish, SeedVR2 Upscale, starring,
    tagging & asset metadata, rich info + color palette + lineage, and cross-canvas asset search.

Every request goes through app.https(auth="keys"): rossini adds the key itself (Bearer:
photos.env's PHOTOS_KEY, else storytime.env's STORY_KEY, else llm.env's API_KEY), only to
ABVStudio's host, and stops after a 401 until a key file changes.
"""
import json
import os
import re
import urllib.parse

PARALLEL = 4   # (pictures in flight: each request is its own TLS handshake, ~0.5 s on the Kindle)
SAFE = re.compile(r"^[A-Za-z0-9_][A-Za-z0-9_.-]*$")


class Net:
    def __init__(self, app):
        self.app = app
        self.P = app.data
        for d in ("albums", "grid", "full", "votes", "stars", "styles", "studio", ".get"):
            os.makedirs(os.path.join(self.P, d), exist_ok=True)
        self.tone = "color" if app.hello.get("color") else "eink"

    def base(self):
        u = self.app.secret_env("photos.env", "PHOTOS_URL")
        if not u:
            s = self.app.secret_env("storytime.env", "STORY_URL")
            if s: u = s[:-len("/storytime")] + "/photos" if s.endswith("/storytime") else s.rstrip("/") + "/photos"
        return (u or "https://api.abvstudio.net/photos").rstrip("/")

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
        self.api_json("GET", "/studio/batches/%s" % urllib.parse.quote(bid, safe=""), lambda ok, d, e, _: cb(ok, d, e), timeout=25)

    def studio_compile(self, payload, cb):
        self.api_json("POST", "/studio/compile", lambda ok, d, e, _: cb(ok, d, e), body=payload, timeout=110)

    def studio_create_sketch(self, payload, cb):
        self.api_json("POST", "/studio/sketches", lambda ok, d, e, _: cb(ok, d, e), body=payload, timeout=45)

    def studio_create_batch(self, payload, cb):
        self.api_json("POST", "/studio/batches", lambda ok, d, e, _: cb(ok, d, e), body=payload, timeout=60)

    def studio_cancel_batch(self, bid, include_running, cb):
        self.api_json("POST", "/studio/batches/%s/cancel" % urllib.parse.quote(bid, safe=""),
                      lambda ok, d, e, _: cb(ok, d, e), body={"include_running": bool(include_running)}, timeout=30)

    def studio_more_batch(self, bid, count, cb):
        self.api_json("POST", "/studio/batches/%s/more" % urllib.parse.quote(bid, safe=""),
                      lambda ok, d, e, _: cb(ok, d, e), body={"count": int(count)}, timeout=45)

    def studio_finish(self, tid, payload, cb):
        self.api_json("POST", "/studio/takes/%s/finish" % urllib.parse.quote(tid, safe=""),
                      lambda ok, d, e, _: cb(ok, d, e), body=payload or {}, timeout=45)

    def studio_upscale(self, tid, payload, cb):
        self.api_json("POST", "/studio/takes/%s/upscale" % urllib.parse.quote(tid, safe=""),
                      lambda ok, d, e, _: cb(ok, d, e), body=payload or {}, timeout=45)

    def studio_star(self, tid, starred, cb):
        self.api_json("POST", "/studio/takes/%s/star" % urllib.parse.quote(tid, safe=""),
                      lambda ok, d, e, _: cb(ok, d, e), body={"starred": bool(starred)}, timeout=20)

    def studio_patch_meta(self, tid, payload, cb):
        self.api_json("PATCH", "/studio/takes/%s/meta" % urllib.parse.quote(tid, safe=""),
                      lambda ok, d, e, _: cb(ok, d, e), body=payload, timeout=25)

    def studio_info(self, tid, cb):
        self.api_json("GET", "/studio/takes/%s/info" % urllib.parse.quote(tid, safe=""),
                      lambda ok, d, e, _: cb(ok, d, e), timeout=25)

    def studio_assets(self, params, cb):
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
        self.url, self.fail, self.n, self.done_cb = self.base(), "", 0, done

    def end(self):
        line = self.fail or "ok %d" % self.n
        if self.fail: self.app.logm("photos: %s" % line)
        self.done_cb(True, line)

    # ---- the gallery sync jobs ----
    def run(self, args, done):
        self.start(done)
        if not args: self.sync()
        elif args[0] == "album":
            if not SAFE.match(args[1]): self.fail = "server bad-id"; self.end(); return
            self.photos_tsv(args[1], lambda upd: self.end())
        elif args[0] == "get":
            w = int(args[1]) if args[1].isdigit() else 1072
            self.fetch(w, "grid" if w <= 800 else "full", args[2:], self.end)
        elif args[0] == "fill":
            aid, kind = args[1], args[2] if len(args) > 2 else "grid"
            if not SAFE.match(aid): self.fail = "server bad-id"; self.end(); return

            def listed(upd):
                if self.fail: self.end(); return
                ids = []
                try: ids = [l.split("\t")[0] for l in open(os.path.join(self.P, "albums", aid, "photos.tsv")) if l.strip()]
                except OSError: pass

                def fetched():
                    if not self.fail:
                        with open(os.path.join(self.P, "albums", aid, "filled." + kind), "w") as f: f.write(upd + "\n")
                    self.end()
                self.fetch(1072 if kind == "full" else 600, kind, ids, fetched)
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

    def fetch(self, w, d, ids, then):   # those not here yet, PARALLEL at a time
        todo = [i for i in dict.fromkeys(ids) if SAFE.match(i) and not os.path.exists(os.path.join(self.P, d, i + ".jpg"))]
        st = {"next": 0, "inflight": 0, "ended": False}
        tone_q = "" if self.tone == "eink" else "&tone=" + self.tone

        def pump():
            while st["inflight"] < PARALLEL and st["next"] < len(todo) and not self.fail:
                pid = todo[st["next"]]
                st["next"] += 1
                st["inflight"] += 1
                tmp = os.path.join(self.P, ".get", pid + ".jpg")

                def got(r, pid=pid, tmp=tmp):
                    if r.ok: os.replace(tmp, os.path.join(self.P, d, pid + ".jpg")); self.n += 1
                    elif r.status == 404: open(os.path.join(self.P, d, pid + ".jpg"), "w").close()   # (gone there: not asked again)
                    else: self.bad(r)
                    st["inflight"] -= 1
                    pump()
                self.req("GET", "/%s.jpg?w=%d%s" % (pid, w, tone_q), got, save=tmp, timeout=120)
            if not st["inflight"] and not st["ended"] and (st["next"] >= len(todo) or self.fail):
                st["ended"] = True
                if d == "full": self.trim()
                then()
        pump()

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
