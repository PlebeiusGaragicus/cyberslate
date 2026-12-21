"""
feeds.py — Calendar's calendars: which ones (calendars.json), their feeds as last fetched (feeds/ID.ics), the events of
a span of days (cyberslate reads the iCalendar files: app.ical), the due to-dos and the events saved here that a feed
doesn't have yet among them, and the sync that fetches them.

A calendar's address is a secret (whoever has a Google "secret address in iCal format" reads the calendar): the app
hands it to cyberslate once (app.secret_url_set("cal-ID", url)) and never sees it again; a fetch names it
(app.https(secret_url="cal-ID")). So calendars.json holds only {"id", "name", "hidden"}; the order is the calendars'
(their marks go by it).

New and changed events (via the Google Apps Script web app, google/add-event.gs: it adds to one calendar and changes
only its own, "Basil", events) are kept in added-events.jsonl until a feed shows them as saved, or two days pass; the
script's list of the Basil events' UIDs (only those get Edit) is basil-events.txt.
"""
import json
import os
import time

from slate import log

MAXCAL = 8
EXTRA_CAL = 10          # the "calendar" of what isn't from a feed (a due to-do): a square mark
KEEP_SECS = 2 * 86400   # a saved event the feed still doesn't show as saved: forgotten after this
GONE = -2


def day_start(t, n=0):
    """Local midnight of the day T is in, N days on (mktime settles DST)."""
    tm = time.localtime(t)
    return int(time.mktime((tm.tm_year, tm.tm_mon, tm.tm_mday + n, 0, 0, 0, 0, 0, -1)))


def noon_of(ymd):
    try: y, m, d = (int(x) for x in ymd.split("-"))
    except ValueError: return 0
    return int(time.mktime((y, m, d, 12, 0, 0, 0, 0, -1)))


class Event:
    __slots__ = ("start", "end", "allday", "cal", "title", "loc", "desc", "uid")

    def __init__(self, start, end, allday, cal, title, loc="", desc="", uid=""):
        self.start, self.end, self.allday, self.cal = int(start), int(end), int(allday), cal
        self.title, self.loc, self.desc, self.uid = title, loc, desc, uid


def no_emoji(s, empty):
    """IBM Plex has no emoji or pictographs: dropped (with their joiners and variation selectors); a title that was
    only emoji gets EMPTY."""
    out, dropped, any_ = [], False, False
    for ch in s:
        cp = ord(ch)
        if cp >= 0x1F000 or 0x2600 <= cp <= 0x27BF or cp == 0x200D or 0xFE00 <= cp <= 0xFE0F or 0x2B00 <= cp <= 0x2BFF:
            dropped = True
            continue
        if not (ch == " " or "\t" <= ch <= "\r"): any_ = True
        out.append(ch)
    s = "".join(out)
    if dropped: s = s.lstrip(" ")   # "🎂 Party" → "Party", not " Party"
    return empty if dropped and not any_ else s


def sort_key(e): return (e.start, -e.allday, e.end, e.title.encode("utf-8", "surrogatepass"))


class Feeds:
    def __init__(self, app):
        self.app = app
        self.cals = []          # [{"id", "name", "hidden"}]
        self.syncing = self.sync_failed = False
        self.note = ""

    # ---- the calendars ----
    def path(self, name): return os.path.join(self.app.data, name)
    def dir(self): return self.path("feeds")
    def file(self, c): return os.path.join(self.dir(), c["id"] + ".ics")

    def read(self):
        try: v = json.load(open(self.path("calendars.json"), encoding="utf-8"))
        except (OSError, ValueError): v = []
        self.cals = [c for c in v if isinstance(c, dict) and c.get("id") and c.get("name")][:MAXCAL]
        return self.cals

    def write(self):
        p = self.path("calendars.json")
        tmp = "%s.%d.tmp" % (p, os.getpid())
        with open(tmp, "w", encoding="utf-8") as f: json.dump(self.cals, f, ensure_ascii=False)
        os.replace(tmp, p)

    def index(self, name):
        for i, c in enumerate(self.cals):
            if c["name"] == name: return i
        return -1

    def name(self, cal):
        if cal == EXTRA_CAL: return "To-do"
        return self.cals[cal]["name"] if 0 <= cal < len(self.cals) else "Calendar"

    def new_id(self):
        used = {c["id"] for c in self.cals}
        return next("c%d" % k for k in range(1, 100) if "c%d" % k not in used)

    def have_cache(self): return any(not c.get("hidden") and os.path.exists(self.file(c)) for c in self.cals)

    def synced_at(self):
        try: return int(open(os.path.join(self.dir(), "synced")).read().split()[0])
        except (OSError, ValueError, IndexError): return 0

    # ---- the events of [t0, t1): the feeds', the due to-dos, what was saved here ----
    def events(self, t0, t1, days=(), titles_only=False):
        """DAYS: [{"day", "title", "notes"}] (the To-do's due items). Sorted as ical.c sorts."""
        shown = [(i, c) for i, c in enumerate(self.cals) if not c.get("hidden") and os.path.exists(self.file(c))]
        evs = []
        if shown:
            for s, e, allday, k, title, loc, desc, uid in self.app.ical([self.file(c) for _, c in shown], t0, t1):
                evs.append(Event(s, e, allday, shown[k][0], title, loc, desc, uid))
        for d in days:
            noon = noon_of(d.get("day", ""))
            if not noon: continue
            ds = day_start(noon)
            if ds + 86400 <= t0 or ds >= t1: continue
            evs.append(Event(ds, day_start(ds, 1), 1, EXTRA_CAL, d.get("title", ""), "", d.get("notes", "")))
        self.added(t0, t1, evs)
        for e in evs:
            e.title = no_emoji(e.title, "(emoji)")
            if not titles_only: e.loc = no_emoji(e.loc, "")
        evs.sort(key=sort_key)
        return evs

    # ---- events saved here that the feed doesn't have yet (added-events.jsonl) ----
    def conf(self):
        try: return json.load(open(self.path("add-event.json"), encoding="utf-8"))
        except (OSError, ValueError): return {}

    def local_read(self):
        try: lines = open(self.path("added-events.jsonl"), encoding="utf-8").read().split("\n")
        except OSError: return []
        out = []
        for l in lines:
            if not l.strip(): continue
            try: x = json.loads(l)
            except ValueError: x = None
            ok = isinstance(x, dict) and isinstance(x.get("title"), str) and "start" in x and "end" in x
            out.append(x if ok else None)
        return out

    def local_write(self, xs):
        p = self.path("added-events.jsonl")
        if not xs:
            try: os.unlink(p)
            except OSError: pass
            return
        tmp = "%s.%d.tmp" % (p, os.getpid())
        with open(tmp, "w", encoding="utf-8") as f:
            for x in xs: f.write(json.dumps(x, ensure_ascii=False, separators=(",", ":")) + "\n")
        os.replace(tmp, p)

    def store_local(self, x):
        """X replaces an earlier one with the same id."""
        xs = [y for y in self.local_read() if y is not None and not (x.get("id") and y.get("id") == x["id"])]
        self.local_write(xs + [x])

    def added(self, t0, t1, evs):
        xs = self.local_read()
        if not xs: return
        cal = self.index(self.conf().get("calendar", ""))
        if cal < 0: cal = 0
        feed, keep, dropped, now = list(evs), [], 0, time.time()
        for x in xs:
            if x is None: dropped += 1; continue
            xid, start, end = x.get("id", ""), int(x["start"]), int(x["end"])
            drop = now - int(x.get("added", 0)) > KEEP_SECS
            fe = None
            if not drop:
                for v in feed:
                    if v.cal == EXTRA_CAL: continue
                    if (v.uid == xid) if xid else (v.start == start and v.title == x["title"]): fe = v; break
            if x.get("deleted"): drop = drop or (fe is None and end > t0 and start < t1)   # gone from the feed too
            elif fe is not None and (not xid or (fe.start == start and fe.end == end and fe.title == x["title"] and
                                                 fe.desc == x.get("notes", ""))):
                drop = True   # the feed has it as saved
            if drop: dropped += 1; continue
            keep.append(x)
            if x.get("deleted"):
                if fe is not None: fe.cal = GONE
            elif fe is not None:   # the feed's copy is older: show ours
                fe.title, fe.desc, fe.start, fe.end, fe.allday = x["title"], x.get("notes", ""), start, end, int(x.get("allday", 0))
            elif end > t0 and start < t1:
                evs.append(Event(start, end, int(x.get("allday", 0)), cal, x["title"], "", x.get("notes", ""), xid))
        if dropped: self.local_write(keep)
        evs[:] = [v for v in evs if v.cal != GONE]

    def basil(self):
        try: return set(open(self.path("basil-events.txt"), encoding="utf-8").read().split("\n")) - {""}
        except OSError: return set()

    def add_basil(self, uid):
        with open(self.path("basil-events.txt"), "a", encoding="utf-8") as f: f.write(uid + "\n")

    # ---- the sync: each calendar's feed fetched, kept if it is an iCalendar file ----
    def sync(self, done):
        """DONE(result): True all fetched, False not all, None no calendars, -1 no network."""
        a = self.app
        self.read()
        if not self.cals: done(None); return
        if self.syncing: done(None); return   # (one runs: its own end says how it went)
        if not a.wifi()[1]:
            self.sync_failed, self.note = True, a.wifi_off_say("Couldn't update: no Wi-Fi?")
            done(-1)
            return
        self.syncing, self.note = True, ""
        os.makedirs(self.dir(), exist_ok=True)
        left, ok, bad = [len(self.cals)], [0], [0]
        t0 = time.monotonic()

        def one(c):
            part = "%s.%d.part" % (self.file(c), os.getpid())

            def got(r):
                good = False
                if r.ok:
                    try: good = b"BEGIN:VCALENDAR" in open(part, "rb").read(64)
                    except OSError: pass
                if good: os.replace(part, self.file(c)); ok[0] += 1
                else:
                    bad[0] += 1
                    log("calendar: %s not fetched: %s" % (c["name"], r.error or "not an iCalendar file"))
                    try: os.unlink(part)
                    except OSError: pass
                left[0] -= 1
                if left[0]: return
                self.syncing = False
                self.sync_failed = bad[0] > 0
                if ok[0]:
                    sp = os.path.join(self.dir(), "synced")
                    st = "%s.%d.tmp" % (sp, os.getpid())
                    with open(st, "w") as f: f.write("%d\n" % time.time())
                    os.replace(st, sp)
                self.note = "" if not bad[0] else a.wifi_off_say("Couldn't update: no Wi-Fi?") if not ok[0] else "Some calendars didn't update"
                a.logm("calendar: %d of %d calendars fetched in %.1f s" % (ok[0], ok[0] + bad[0], time.monotonic() - t0))
                done(not bad[0])
            a.https(None, got, secret_url="cal-" + c["id"], save=part, timeout=60, max_bytes=32 << 20)
        for c in list(self.cals): one(c)
