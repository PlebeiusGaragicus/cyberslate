"""
caldav.py — one two-way sync of the To-do's list with a CalDAV collection of VTODOs (the user's Radicale, so the same
list is in iPhone Reminders). The app's own since 2026-11-29 (todo_sync.c until then; the same rules, the same files).

sync(store, url, synced_on) is a generator: it yields each request ({"method", "url", "headers", "body"}) and is sent
back the answer (.status, 0 = none came; .data; .headers; .refused), so the app runs it through app.https (rossini's
TLS, the login added by rossini: the app never holds the password) and a test through anything. It returns the status:
ok, net (no answer: tried again later), auth (401: the login is refused, and rossini sends it no more until it's set
anew: a server may ban an address after a few), server (5xx), error.

1. REPORT (Depth 1, calendar-query VCALENDAR > VTODO, getetag + calendar-data): every item on the server.
2. By uid: only on the server → added here (a tombstone for it → DELETE instead, If-Match; changed on the phone since
   it was deleted here, or a 412 → it stays and comes back here). On both, clean here → the server's copy if its ETag
   changed. Dirty here and the server's ETag still the stored one → PUT with If-Match, only the properties changed here
   edited inside the raw object. The server's ETag changed but nothing the Kindle shows did (iOS adds
   X-APPLE-SORT-ORDER; an upload whose answer was never applied) → the same edit into the server's copy, If-Match its
   ETag (shown_same). Changed on both sides → the server wins (logged). Here with an href but not on the server →
   deleted on the phone: removed here. Here without an href → PUT <collection><uid>.ics, If-None-Match: *. Tombstones
   the server doesn't have → done.
3. What it learned is applied to the list at the end, under the store's lock, on the file as it is then: an item
   changed here while the sync ran keeps its change (each result names the dirty number it saw).
"""
import calendar
import os
import re
import time
import xml.etree.ElementTree as ET

from store import PRI_KEYS, today

REPORT_BODY = ('<?xml version="1.0" encoding="utf-8"?>\n'
               '<C:calendar-query xmlns:D="DAV:" xmlns:C="urn:ietf:params:xml:ns:caldav">\n'
               '<D:prop><D:getetag/><C:calendar-data/></D:prop>\n'
               '<C:filter><C:comp-filter name="VCALENDAR"><C:comp-filter name="VTODO"/></C:comp-filter></C:filter>\n'
               '</C:calendar-query>\n')
PRODID = "-//rossini//todo//EN"


# ---- iCalendar text -------------------------------------------------------------------------------------------------
def unescape(s):
    out, i = [], 0
    while i < len(s):
        c = s[i]
        if c == "\\" and i + 1 < len(s):
            n = s[i + 1]
            out.append("\n" if n in "nN" else n)
            i += 2
        else: out.append(c); i += 1
    return "".join(out)


def escape(s): return s.replace("\\", "\\\\").replace(";", "\\;").replace(",", "\\,").replace("\r", "").replace("\n", "\\n")


def fold(line):
    """One content line, folded: at most 75 octets a line (a continuation's leading space counts), never inside a
    UTF-8 sequence; CRLF."""
    b = line.encode("utf-8")
    if not b: return "\r\n"
    out, i, room = [], 0, 75
    while i < len(b):
        k = min(room, len(b) - i)
        if i + k < len(b):
            while k > 1 and (b[i + k] & 0xC0) == 0x80: k -= 1
        out.append((b" " if i else b"") + b[i:i + k] + b"\r\n")
        i, room = i + k, 74
    return b"".join(out).decode("utf-8")


def logical_lines(raw):
    """The raw text as its logical lines, each with its continuation lines and line break, exactly as they were."""
    lines = raw.splitlines(keepends=True)
    out = []
    for l in lines:
        if out and l[:1] in (" ", "\t"): out[-1] += l
        else: out.append(l)
    return out


def unfold_line(l): return re.sub(r"\r?\n[ \t]", "", l).rstrip("\r\n")


def split_prop(u):
    """NAME;PARAMS:VALUE → (NAME upper-cased, PARAMS or None, VALUE); a colon inside a quoted parameter is skipped."""
    q, i = False, 0
    while i < len(u):
        c = u[i]
        if c == '"': q = not q
        elif c == ":" and not q: break
        i += 1
    if i >= len(u): return None, None, None
    head, value = u[:i], u[i + 1:]
    name, _, params = head.partition(";")
    return name.upper(), (params if _ else None), value


def set_prop(raw, comp, name, params, value, keep_params=False, if_missing=False):
    """RAW with property NAME of the first component COMP (not inside its VALARMs) set to NAME;PARAMS:VALUE (VALUE
    escaped already): the first one replaced in place, any more removed, added before END:COMP if there is none.
    VALUE None: removed. Every other byte stays as it was."""
    out, inside, done, depth, put = [], False, False, 0, False
    comp, name = comp.upper(), name.upper()
    for l in logical_lines(raw):
        nm, up, uv = split_prop(unfold_line(l))
        keep = True
        if nm == "BEGIN" and uv is not None:
            if not inside and not done and uv.upper() == comp: inside, depth = True, 0
            elif inside: depth += 1
        elif nm == "END" and uv is not None and inside:
            if depth: depth -= 1
            elif uv.upper() == comp:
                if not put and value is not None: out.append(fold("%s%s:%s" % (name, ";" + params if params else "", value)))
                inside, done = False, True
        elif inside and not depth and nm == name:
            if put or value is None: keep = False
            elif if_missing: put = True
            else:
                pp = up if keep_params and up else params
                out.append(fold("%s%s:%s" % (name, ";" + pp if pp else "", value)))
                put, keep = True, False
        if keep: out.append(l)
    return "".join(out)


def local_ymd(params, v):
    """A DUE/COMPLETED/CREATED value as the local date it falls on: a DATE as it is; UTC (…Z): the local day of that
    moment; a TZID or floating: its own wall date."""
    v = v.strip()
    if len(v) < 8 or not v[:8].isdigit(): return ""
    if v.endswith("Z") and len(v) >= 15:
        try:
            t = calendar.timegm(time.strptime(v[:15], "%Y%m%dT%H%M%S"))
            return time.strftime("%Y-%m-%d", time.localtime(t))
        except ValueError: return ""
    return "%s-%s-%s" % (v[:4], v[4:6], v[6:8])


def read_todo(raw):
    """The first VTODO's fields ({uid, summary, desc, due, completed, created, dtstamp, priority, done}) or None."""
    got, inside, depth, f = False, False, 0, {}
    for l in logical_lines(raw):
        nm, params, v = split_prop(unfold_line(l))
        if nm is None: continue
        if nm == "BEGIN":
            if inside: depth += 1
            elif not got and v.upper() == "VTODO": inside = True
        elif nm == "END":
            if depth: depth -= 1
            elif inside and v.upper() == "VTODO": inside, got = False, True
        elif inside and not depth and nm not in f: f[nm] = (params, v)
    if not got: return None
    g = lambda k: f[k][1] if k in f else None
    status, completed = g("STATUS"), f.get("COMPLETED")
    prio = g("PRIORITY")
    return {"uid": g("UID") or "", "summary": unescape(g("SUMMARY") or ""), "desc": unescape(g("DESCRIPTION") or ""),
            "due": local_ymd(*f["DUE"]) if "DUE" in f else "",
            "completed": local_ymd(*completed) if completed else "",
            "created": local_ymd(*f["CREATED"]) if "CREATED" in f else "",
            "dtstamp": local_ymd(*f["DTSTAMP"]) if "DTSTAMP" in f else "",
            "priority": int(prio) if prio and prio.strip().isdigit() else -1,
            "done": status.upper() in ("COMPLETED", "CANCELLED") if status else completed is not None}


# ---- the Kindle's fields ↔ a VTODO ----------------------------------------------------------------------------------
def pri_from(p): return 0 if 1 <= p <= 4 else 1 if p == 5 else 2   # (0, 6–9, none: Soon)
def pri_to(i): return ("1", "5", "9")[i]


def done_of(r): return (r["completed"] or r["dtstamp"] or today()) if r["done"] else ""


def utc_stamp(t=None): return time.strftime("%Y%m%dT%H%M%SZ", time.gmtime(time.time() if t is None else t))


def noon_of(ymd):
    y, m, d = (int(x) for x in ymd.split("-"))
    return time.mktime((y, m, d, 12, 0, 0, 0, 0, -1))


def stamp_of_day(ymd):   # today: now; another day: its noon (the Kindle keeps dates)
    return utc_stamp(None if not ymd or ymd == today() else noon_of(ymd))


def compact(ymd): return ymd.replace("-", "")


def remind_utc(t):
    """An item's due day and remind time (local) as a UTC stamp (20261130T190000Z), or "" when it has no time."""
    import time as _t
    r = t.get("remind", "")
    if not t.get("due") or len(r) != 5: return ""
    try: at = _t.mktime(_t.strptime(t["due"] + " " + r, "%Y-%m-%d %H:%M"))
    except ValueError: return ""
    return _t.strftime("%Y%m%dT%H%M%SZ", _t.gmtime(at))


def minimal(t):
    """An item made on the Kindle (or one whose object was lost): a minimal VTODO."""
    now = utc_stamp()
    L = ["BEGIN:VCALENDAR", "VERSION:2.0", "PRODID:" + PRODID, "BEGIN:VTODO", "UID:" + escape(t["uid"]), "DTSTAMP:" + now,
         "CREATED:" + stamp_of_day(t.get("created", "")), "LAST-MODIFIED:" + now, "SUMMARY:" + escape(t.get("title", ""))]
    if t.get("notes"): L.append("DESCRIPTION:" + escape(t["notes"]))
    L.append("PRIORITY:" + pri_to(PRI_KEYS.index(t.get("priority", "soon"))))
    at = remind_utc(t)
    if at: L.append("DUE:" + at)   # (a time: the phone alerts then, as with Reminders' own "Remind me")
    elif t.get("due"): L.append("DUE;VALUE=DATE:" + compact(t["due"]))
    if t.get("done"): L += ["STATUS:COMPLETED", "COMPLETED:" + stamp_of_day(t["done"]), "PERCENT-COMPLETE:100"]
    else: L.append("STATUS:NEEDS-ACTION")
    if at and not t.get("done"): L += ["BEGIN:VALARM", "ACTION:DISPLAY", "DESCRIPTION:Reminder", "TRIGGER;VALUE=DATE-TIME:" + at, "END:VALARM"]
    L += ["END:VTODO", "END:VCALENDAR"]
    return "".join(fold(l) for l in L)


def patched(raw, t):
    """The raw object with what changed on the Kindle (and only that) written into it; (text, how many fields)."""
    r = read_todo(raw)
    if r is None: return None, 0
    n = 0
    if t.get("title", "") != r["summary"]:
        raw = set_prop(raw, "VTODO", "SUMMARY", None, escape(t.get("title", "")), keep_params=True); n += 1
    if t.get("notes", "") != r["desc"]:
        raw = set_prop(raw, "VTODO", "DESCRIPTION", None, escape(t["notes"]) if t.get("notes") else None, keep_params=True); n += 1
    if t.get("due", "") != r["due"]:   # (an all-day date now; a DTSTART meant the old one: it goes)
        raw = set_prop(raw, "VTODO", "DUE", "VALUE=DATE" if t.get("due") else None, compact(t["due"]) if t.get("due") else None)
        raw = set_prop(raw, "VTODO", "DTSTART", None, None); n += 1
    if t.get("done", "") != done_of(r):
        if t.get("done"):
            raw = set_prop(raw, "VTODO", "STATUS", None, "COMPLETED")
            raw = set_prop(raw, "VTODO", "COMPLETED", None, stamp_of_day(t["done"]))
            raw = set_prop(raw, "VTODO", "PERCENT-COMPLETE", None, "100")
        else:
            raw = set_prop(raw, "VTODO", "STATUS", None, "NEEDS-ACTION")
            raw = set_prop(raw, "VTODO", "COMPLETED", None, None)
            raw = set_prop(raw, "VTODO", "PERCENT-COMPLETE", None, None)
        n += 1
    p = PRI_KEYS.index(t.get("priority", "soon"))
    if p != pri_from(r["priority"]): raw = set_prop(raw, "VTODO", "PRIORITY", None, pri_to(p)); n += 1
    if n:
        s = utc_stamp()
        raw = set_prop(raw, "VTODO", "DTSTAMP", None, s)
        raw = set_prop(raw, "VTODO", "LAST-MODIFIED", None, s)
        raw = set_prop(raw, "VCALENDAR", "VERSION", None, "2.0", if_missing=True)
        raw = set_prop(raw, "VCALENDAR", "PRODID", None, PRODID, if_missing=True)
    return raw, n


def shown_same(base, s):
    """Nothing the Kindle shows differs between BASE (the object as last fetched or sent) and the server's S."""
    b = read_todo(base) if base else None
    if b is None: return False
    return (b["summary"], b["desc"], b["due"], b["done"], b["completed"], pri_from(b["priority"])) == \
           (s["summary"], s["desc"], s["due"], s["done"], s["completed"], pri_from(s["priority"]))


# ---- the multistatus ------------------------------------------------------------------------------------------------
def strip_etag(e):
    e = (e or "").strip()
    if e.startswith("W/"): e = e[2:]
    return e.strip('"').strip()


def parse_multistatus(xml):
    """[(href, etag, raw, fields)] of the responses with calendar data that holds a VTODO."""
    out = []
    try: root = ET.fromstring(xml)
    except ET.ParseError: return None
    local = lambda tag: tag.rsplit("}", 1)[-1]
    for resp in root.iter():
        if local(resp.tag) != "response": continue
        href = etag = data = None
        for el in resp.iter():
            n = local(el.tag)
            if n == "href" and href is None: href = (el.text or "").strip()
            elif n == "getetag": etag = el.text or ""
            elif n == "calendar-data": data = el.text or ""
        if not href or not data: continue
        f = read_todo(data)
        if f is None: continue
        if not f["uid"]: f["uid"] = href   # (no UID: its path)
        out.append((href, strip_etag(etag), data, f))
    return out


# ---- the sync -------------------------------------------------------------------------------------------------------
class Result:
    def __init__(self): self.ops, self.n_down, self.n_up, self.n_del, self.n_gone, self.log = [], 0, 0, 0, 0, []


def raw_path(store, uid):
    f = "".join(c if c.isalnum() or c in "-_.@" else "_" for c in uid)[:200]
    return os.path.join(store.cal, f + ".ics")


def keep_raw(store, uid, raw):
    os.makedirs(store.cal, exist_ok=True)
    p = raw_path(store, uid)
    with open(p + ".tmp", "w", encoding="utf-8", newline="") as f: f.write(raw)
    os.replace(p + ".tmp", p)


def read_raw(store, uid):
    try:
        with open(raw_path(store, uid), encoding="utf-8", newline="") as f: return f.read()
    except OSError: return None


def server_fields(href, etag, f):   # the server's copy, in the Kindle's fields
    t = {"uid": f["uid"], "title": f["summary"], "notes": f["desc"], "priority": PRI_KEYS[pri_from(f["priority"])],
         "created": f["created"] or f["dtstamp"] or today(), "href": href, "etag": etag}
    if f["due"]: t["due"] = f["due"]
    d = done_of(f)
    if d: t["done"] = d
    return t


def sync(store, url, synced_on=True):
    if not url.endswith("/"): url += "/"
    m = re.match(r"^([a-z]+://[^/]+)(/.*)$", url)
    if not m: return "error", Result()
    origin, col_path = m.group(1), m.group(2)
    href_url = lambda h: h if "://" in h else origin + h
    st = {"auth": False, "net": False, "server": False, "other": False}
    R = Result()
    log = R.log.append

    def note(code):
        if code == 0: st["net"] = True
        elif code == 401: st["auth"] = True
        elif code >= 500: st["server"] = True
        else: st["other"] = True

    stop = lambda: st["auth"] or st["net"]
    with store: snap = [dict(t) for t in store.items]   # (the list as it is now; results checked against it at the end)
    tombs = store.tombs()

    r = yield {"method": "REPORT", "url": url, "headers": {"Depth": "1", "Content-Type": "application/xml; charset=utf-8"},
               "body": REPORT_BODY}
    srv = parse_multistatus(r.data) if r.status == 207 else None
    if r.refused: st["auth"] = True
    elif srv is None:
        note(r.status if r.status != 207 else -1)
        log("REPORT %s: %d" % (url, r.status))
    else:
        used, tused = set(), set()

        def put(t, href, etag, text):
            h = {"Content-Type": "text/calendar; charset=utf-8"}
            if etag: h["If-Match"] = '"%s"' % etag
            else: h["If-None-Match"] = "*"
            r = yield {"method": "PUT", "url": href_url(href), "headers": h, "body": text, "want": ["ETag"]}
            if 200 <= r.status < 300:
                R.ops.append(("ack", t["uid"], t.get("dirty", 0), href, strip_etag(r.headers.get("etag", ""))))
                keep_raw(store, t["uid"], text)
                R.n_up += 1
                return
            if r.status == 412: log('"%s" changed on the server meanwhile (412): the next sync takes the server\'s' % t.get("title"))
            else: log('PUT "%s": %d' % (t.get("title"), r.status)); note(r.status)

        def set_from(href, etag, raw, f, ifd):
            R.ops.append(("set", f["uid"], ifd, server_fields(href, etag, f)))
            keep_raw(store, f["uid"], raw)
            R.n_down += 1

        for href, etag, raw, f in srv:
            if stop(): break
            L = next((t for t in snap if t["uid"] == f["uid"]), None) or \
                next((t for t in snap if t.get("href") and t["href"] == href), None)
            k = next((i for i, b in enumerate(tombs) if b.get("uid") == f["uid"] or (b.get("href") and b["href"] == href)), None)
            if L: used.add(L["uid"])
            if k is not None:   # deleted here
                tused.add(k)
                b = tombs[k]
                if not b.get("etag") or b["etag"] == etag:
                    h = {"If-Match": '"%s"' % etag} if etag else {}
                    r = yield {"method": "DELETE", "url": href_url(href), "headers": h, "body": None}
                    if 200 <= r.status < 300 or r.status == 404: R.ops.append(("untomb", b.get("uid", ""))); R.n_del += 1
                    elif r.status == 412:   # (changed on the phone after it was deleted here: it comes back)
                        log("DELETE %s: changed on the server since (412): kept, it comes back" % href)
                        R.ops.append(("untomb", b.get("uid", "")))
                        set_from(href, etag, raw, f, 0)
                    else: log("DELETE %s: %d" % (href, r.status)); note(r.status)
                else:
                    log('"%s" was deleted here but changed on the server since: kept' % f["summary"])
                    R.ops.append(("untomb", b.get("uid", "")))
                    if not L: set_from(href, etag, raw, f, 0)
                continue
            if not L: set_from(href, etag, raw, f, 0); continue   # new on the server
            same = bool(L.get("etag")) and L["etag"] == etag
            if not L.get("dirty"):
                if not same or L.get("href") != href: set_from(href, etag, raw, f, 0)
                elif read_raw(store, L["uid"]) is None: keep_raw(store, L["uid"], raw)
                continue
            # (never acknowledged here but on the server by its uid: our own upload whose answer was lost, so our
            # change goes on top of it; else: did anything the Kindle shows change there?)
            merge = not same and (not L.get("href") or shown_same(read_raw(store, L["uid"]), f))
            if not same and not merge:   # changed on both sides: the server wins
                log('"%s" changed here and on the server: the server\'s copy wins' % L.get("title"))
                set_from(href, etag, raw, f, L["dirty"])
                continue
            if merge: log('"%s": the server\'s copy changed, not in anything the Kindle shows: the change here goes on top' % L.get("title"))
            base = raw if merge else read_raw(store, L["uid"])
            text, n = patched(base, L) if base else (minimal(L), 1)
            if text is None: text, n = minimal(L), 1
            if not n:   # (changed and changed back, or already so on the server: nothing to send)
                R.ops.append(("ack", L["uid"], L["dirty"], href, etag))
                if merge: keep_raw(store, L["uid"], raw)
            else: yield from put(L, href, etag, text)
        for L in snap:   # here, not on the server
            if stop(): break
            if L["uid"] in used: continue
            if L.get("href"):   # deleted on the phone
                log('"%s" was deleted on the server: removed here%s' % (L.get("title"), " (its change here too)" if L.get("dirty") else ""))
                R.ops.append(("gone", L["uid"], L.get("dirty", 0)))
                try: os.unlink(raw_path(store, L["uid"]))
                except OSError: pass
                R.n_gone += 1
                continue
            yield from put(L, col_path + L["uid"] + ".ics", None, minimal(L))
        for k, b in enumerate(tombs):   # tombstones the server doesn't have: done
            if stop(): break
            if k in tused: continue
            R.ops.append(("untomb", b.get("uid", "")))
            try: os.unlink(raw_path(store, b.get("uid", "")))
            except OSError: pass
    status = "auth" if st["auth"] else "net" if st["net"] else "server" if st["server"] else "error" if st["other"] else "ok"
    apply(store, R)
    R.log.append("%s: %d from the server, %d sent, %d deleted there, %d deleted here (%d on the server)" %
                 (status, R.n_down, R.n_up, R.n_del, R.n_gone, len(srv or [])))
    return status, R


def apply(store, R):
    """What the sync learned, into the list as it is now (under its lock): an item changed here meanwhile keeps its
    change (its dirty number isn't the one the sync saw)."""
    with store:
        tombs, tch, ch = store.tombs(), False, False
        for op in R.ops:
            if op[0] == "set":
                _, uid, want, f = op
                t = store.by_uid(uid)
                if t is not None:
                    if t.get("dirty", 0) != want: continue
                elif any(b.get("uid") == uid for b in tombs): continue   # (deleted here meanwhile: the next sync deletes it)
                else: t = {"uid": uid, "dirty": 0}; store.items.append(t)
                was_done = bool(t.get("done"))
                for k in ("title", "notes", "priority", "created", "href", "etag"): t[k] = f.get(k, "")
                for k in ("due", "done"):
                    if f.get(k): t[k] = f[k]
                    else: t.pop(k, None)
                t["dirty"] = 0
                if t.get("done") and not was_done: store.items.remove(t); store.items.append(t)   # (below those done before)
                ch = True
            elif op[0] == "ack":
                _, uid, want, href, etag = op
                t = store.by_uid(uid)
                if t is not None:
                    t["href"], t["etag"] = href, etag
                    if t.get("dirty", 0) == want: t["dirty"] = 0   # (changed again meanwhile: still to go)
                    ch = True
                else:
                    for b in tombs:   # (deleted here meanwhile: its tombstone now knows where)
                        if b.get("uid") == uid: b["href"], b["etag"], tch = href, etag, True
            elif op[0] == "gone":
                _, uid, want = op
                t = store.by_uid(uid)
                if t is not None and t.get("dirty", 0) == want: store.remove(t); ch = True
            elif op[0] == "untomb":
                n = len(tombs)
                tombs = [b for b in tombs if b.get("uid") != op[1]]
                tch |= len(tombs) != n
        if ch: store.save()
        if tch: store.tombs_save(tombs)
