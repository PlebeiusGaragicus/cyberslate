"""
net.py — Photos' network side, the app's own since 2026-11-29 (photos-sync.sh, run as root, until then; the same
files and the same answers): ABVStudio's canvases as albums, their pictures fetched as they're looked at, votes sent.
Every request goes through app.https(auth="keys"): rossini adds the key itself (Bearer: photos.env's PHOTOS_KEY, else
storytime.env's STORY_KEY, else llm.env's API_KEY; the app's row grants those), only to ABVStudio's host or one those
files name, and doesn't send it again after a refusal until a key file changes (abvstudio.net bans an address after
a few refused logins).

A job ends with done(True, last_line), the line as the script printed it: "ok N" (N things fetched or sent), "net",
"auth", "server CODE", "config" (no key):
  sync()                      the votes waiting (photos/votes/PID), then GET /albums.tsv
  album(ID)                   GET /albums/ID/photos.tsv (only when albums.tsv's "updated" for it moved)
  get(W, ids)                 GET /PID.jpg?w=W for those not here yet: W ≤ 800 → grid/, else full/; 4 at a time
  fill(ID, kind)              the prefetch: the album's photos.tsv and all its grid (or full) pictures; then
                              albums/ID/filled.grid|full = its "updated"
Files (KAPPS_HOME/photos/): albums.tsv (id title kind count updated cover_photo_id), albums/ID/photos.tsv (photo_id
width height created caption vote details prompt) and albums/ID/updated, grid/PID.jpg, full/PID.jpg (the newest 400
kept), votes/PID (1, -1 or 0: waiting to be sent). Empty TSV fields are "-".
"""
import json
import os
import re

PARALLEL = 4   # (pictures in flight: each request is its own TLS handshake, ~0.5 s on the Kindle)
SAFE = re.compile(r"^[A-Za-z0-9_][A-Za-z0-9_.-]*$")


class Net:
    def __init__(self, app):
        self.app = app
        self.P = app.data
        for d in ("albums", "grid", "full", "votes", ".get"): os.makedirs(os.path.join(self.P, d), exist_ok=True)

    def base(self):
        u = self.app.secret_env("photos.env", "PHOTOS_URL")
        if not u:
            s = self.app.secret_env("storytime.env", "STORY_URL")
            if s: u = s[:-len("/storytime")] + "/photos" if s.endswith("/storytime") else s.rstrip("/") + "/photos"
        return (u or "https://api.abvstudio.net/photos").rstrip("/")

    # ---- one request, and what its answer means ----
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

    # ---- the jobs ----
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
                self.req("GET", "/%s.jpg?w=%d" % (pid, w), got, save=tmp, timeout=120)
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
        """The votes waiting (last vote wins; sent → gone, the album's photos.tsv patched so it shows before the
        server's list changes), then the albums."""
        V = os.path.join(self.P, "votes")
        votes = sorted(os.listdir(V)) if os.path.isdir(V) else []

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

            def listed(r):
                if r.ok: os.replace(os.path.join(self.P, "albums.tsv.part"), os.path.join(self.P, "albums.tsv"))
                else: self.bad(r)
                self.end()
            self.req("GET", "/albums.tsv", listed, save=os.path.join(self.P, "albums.tsv.part"))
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
