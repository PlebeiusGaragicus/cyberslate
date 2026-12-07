"""
store.py — the To-do's list on disk, the app's own (2026-11-29; todo_store.c until then, the same files):
todo.jsonl in FOLDER (the app's data folder: /mnt/us/rossini/todo/ on the Kindle), one item a line, in the order they were made (a done one moves to the
end): {"title", "notes", "priority": asap|priority|soon, "due", "done", "created", "star", "uid", "href", "etag",
"dirty"} (dates YYYY-MM-DD, empty ones left out; uid always; href and etag once the server has it; dirty, a number,
while it's changed here and not yet on the server; star, this Kindle's alone, never synced). Clear appends the done
items to done.jsonl. The sync's files are in caldav/ beside it: <uid>.ics (each item's object as last fetched or
sent), tombstones.jsonl (deleted here, not yet on the server).

More than one process may write it (this app; its sync run with no screen at a sleep's wake while the app stays open
under the sleep screen), so every change is made under a lock (an flock on .lock), on the file as it is then (read
again if another process wrote it), and written whole (a temp file renamed).
"""
import fcntl
import json
import os
import time
import uuid

PRI_KEYS = ("asap", "priority", "soon")
P_DEFAULT = 2


def today(): return time.strftime("%Y-%m-%d")


def is_ymd(s):
    return isinstance(s, str) and len(s) == 10 and s[4] == "-" and s[7] == "-" and (s[:4] + s[5:7] + s[8:]).isdigit()


def new_uid(): return str(uuid.uuid4()).upper()


def pri(t): return PRI_KEYS.index(t["priority"]) if t.get("priority") in PRI_KEYS else P_DEFAULT


def starred(t): return not t.get("done") and t.get("star") == today()


def feed(items):
    """What Today and Calendar show of the list (app.publish; system/pyfeed.c reads it): the open items in the list's
    order (priority, then due date, none last, then as made), the ASAP ones Today's DO TODAY, a star today's; and those
    with a due date as all-day "Due:" items. (tools/shots-seed-gen.py makes the seed's with this too.)"""
    open_ = [(i, t) for i, t in enumerate(items) if not t.get("done")]
    open_.sort(key=lambda it: (pri(it[1]), 0 if it[1].get("due") else 1, it[1].get("due", ""), it[1].get("created", ""), it[0]))
    tasks, days = [], []
    for _, t in open_:
        p = pri(t)
        tasks.append({"title": t.get("title") or "Untitled", "due": t.get("due", ""), "tag": "Priority" if p == 1 else "",
                      "urgent": 1 if p == 0 else 0, "do_today": 1 if p == 0 else 0, "star_day": t.get("star", "")})
        if t.get("due"): days.append({"day": t["due"], "title": "Due: " + (t.get("title") or "Untitled"), "notes": t.get("notes", "")})
    return {"tasks": tasks, "days": days}


def _write(p, text):
    with open(p + ".tmp", "w", encoding="utf-8") as f: f.write(text)
    os.replace(p + ".tmp", p)


class Store:
    FIELDS = ("title", "notes", "priority", "due", "remind", "done", "created", "star", "uid", "href", "etag")   # (remind:
    # "HH:MM" on the due day, local: an alert on the phone then, as Reminders' "Remind me": a voice memo's, 2026-11-30)

    def __init__(self, folder, on_save=None):
        self.dir = folder
        self.path = os.path.join(self.dir, "todo.jsonl")
        self.cal = os.path.join(self.dir, "caldav")
        self.items, self.gen, self.stamp_seen, self.on_save = [], 0, None, on_save
        self._lock_fd = None

    # ---- the lock and the file's identity ----
    def __enter__(self):
        os.makedirs(self.dir, exist_ok=True)
        self._lock_fd = os.open(os.path.join(self.dir, ".lock"), os.O_RDWR | os.O_CREAT, 0o666)
        fcntl.flock(self._lock_fd, fcntl.LOCK_EX)
        if self.stale(): self.load()
        return self

    def __exit__(self, *a):
        fcntl.flock(self._lock_fd, fcntl.LOCK_UN)
        os.close(self._lock_fd)
        self._lock_fd = None

    def stamp(self):
        try:
            st = os.stat(self.path)
            return (st.st_ino, st.st_size, st.st_mtime_ns)
        except OSError: return None

    def stale(self): return self.stamp_seen is None or self.stamp() != self.stamp_seen

    # ---- reading and writing ----
    def load(self):
        items, gen = [], 0
        try:
            with open(self.path, encoding="utf-8", errors="replace") as f:
                for line in f:
                    try: d = json.loads(line)
                    except ValueError: continue
                    if not isinstance(d, dict): continue
                    t = {k: d[k] for k in self.FIELDS if isinstance(d.get(k), str)}
                    t.setdefault("title", "")
                    t.setdefault("notes", "")
                    if t.get("priority") not in PRI_KEYS: t["priority"] = PRI_KEYS[P_DEFAULT]
                    for k in ("due", "done", "created", "star"):
                        if k in t and not is_ymd(t[k]): del t[k]
                    if not (t.get("due") and len(t.get("remind", "")) == 5 and t["remind"][2] == ":"): t.pop("remind", None)
                    t["dirty"] = d["dirty"] if isinstance(d.get("dirty"), int) else 0
                    gen = max(gen, t["dirty"])
                    items.append(t)
        except OSError: pass
        self.items, self.gen = items, gen
        fresh = 0
        for t in items:   # (from before the sync: a uid each; never uploaded: always to be)
            if not t.get("uid"): t["uid"], t["href"] = new_uid(), ""
            if not t.get("href") and not t["dirty"]: self.touch(t); fresh += 1
        self.stamp_seen = self.stamp()
        if fresh: self.save()
        return self.items

    def save(self):
        os.makedirs(self.dir, exist_ok=True)
        lines = []
        for t in self.items:
            d = {"title": t.get("title", "")}
            if t.get("notes"): d["notes"] = t["notes"]
            d["priority"] = t.get("priority", PRI_KEYS[P_DEFAULT])
            for k in ("due", "remind", "done", "created", "star", "uid", "href", "etag"):
                if t.get(k): d[k] = t[k]
            if t.get("dirty"): d["dirty"] = t["dirty"]
            lines.append(json.dumps(d, ensure_ascii=False, separators=(",", ":")) + "\n")
        _write(self.path, "".join(lines))
        self.stamp_seen = self.stamp()
        if self.on_save: self.on_save(self)

    # ---- items ----
    def by_uid(self, uid): return next((t for t in self.items if t.get("uid") == uid), None)

    def touch(self, t):
        self.gen += 1
        t["dirty"] = self.gen

    def add(self):
        t = {"title": "", "notes": "", "priority": PRI_KEYS[P_DEFAULT], "created": today(), "uid": new_uid(), "dirty": 0}
        self.touch(t)
        self.items.append(t)
        return t

    def remove(self, t):
        if t in self.items: self.items.remove(t)

    def delete(self, t, synced=True):
        """Deleted here: a tombstone, so the next sync deletes it on the server too (if it may be there)."""
        if t.get("href") or synced:
            tombs = [b for b in self.tombs() if b.get("uid") != t["uid"]][-499:]
            tombs.append({k: t[k] for k in ("uid", "href", "etag") if t.get(k)})
            self.tombs_save(tombs)
        self.remove(t)

    def clear_done(self, synced=True):
        """Clear: the done items to done.jsonl (no sync fields), and from the server."""
        done = [t for t in self.items if t.get("done")]
        with open(os.path.join(self.dir, "done.jsonl"), "a", encoding="utf-8") as f:
            for t in reversed(done):
                d = {"title": t.get("title", "")}
                if t.get("notes"): d["notes"] = t["notes"]
                d["priority"], d["done"] = t.get("priority", "soon"), t["done"]
                f.write(json.dumps(d, ensure_ascii=False, separators=(",", ":")) + "\n")
        for t in reversed(done): self.delete(t, synced)

    # ---- tombstones ----
    def tombs(self):
        out = []
        try:
            with open(os.path.join(self.cal, "tombstones.jsonl"), encoding="utf-8") as f:
                for line in f:
                    try: d = json.loads(line)
                    except ValueError: continue
                    if isinstance(d, dict) and (d.get("uid") or d.get("href")): out.append(d)
        except OSError: pass
        return out

    def tombs_save(self, tombs):
        os.makedirs(self.cal, exist_ok=True)
        p = os.path.join(self.cal, "tombstones.jsonl")
        if not tombs:
            try: os.unlink(p)
            except OSError: pass
            return
        _write(p, "".join(json.dumps(b, separators=(",", ":")) + "\n" for b in tombs))
