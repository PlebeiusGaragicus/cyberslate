"""
events.py — New event and Edit event: the + in Day, Week and Month, a hold on Week's grid, and Edit on the details of a
Basil event. A title, the day (the month picker), All day or a start and an end time (the time picker; an end before the
start is on the next day), and notes.

Save sends it to the configured Google Apps Script web app (google/add-event.gs) as JSON. The script takes a secret
token in that JSON: the app never has it. It writes {{KEY}} where the token goes and asks cyberslate to send the request
with the key this app is granted (app.https(auth="keys", key_in="body"); the grant, root's: add-event.env's TOKEN, to
script.google.com only). The web app's address is add-event.env's URL (app.secret_env).
The script adds events to one calendar, Basil, and changes only Basil events so other events on a shared calendar can't
be changed from here. A change sends only what changed ({"id", "set": {…}}).
Delete: two taps, {"id", "action": "delete"}.

The feed has a new or changed event only from a later sync, so each one saved is kept (feeds.py's added-events.jsonl)
and shown at once. After each sync the script is asked which events are Basil ({"action": "basil"}): only those get
Edit.
"""
import json
import time

import kit
import slate
from feeds import EXTRA_CAL, day_start
from slate import (BLACK, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, RD_FAST, SANS, SEMI, WHITE, Screen, log)

ROW_H = 58.0
F_TITLE, F_NOTES = kit.F_TITLE, kit.F_NOTES
HOT_SAVE, HOT_DATE, HOT_ALLDAY, HOT_START, HOT_END, HOT_DELETE = 1, 2, 3, 4, 5, 6
KEY_FILE = "add-event.env"


def one_spaced(s): return " ".join(w for w in s.translate({10: 32, 9: 32, 13: 32}).split(" ") if w)
def ymd_at(t): return time.strftime("%Y-%m-%d", time.localtime(t))
def minute_of(t): tm = time.localtime(t); return tm.tm_hour * 60 + tm.tm_min


def at_time(ymd, minute, plus=0):   # YMD at MINUTE past midnight, PLUS days later (local; mktime settles DST)
    try: y, m, d = (int(x) for x in ymd.split("-"))
    except ValueError: return 0
    return int(time.mktime((y, m, d + plus, minute // 60, minute % 60, 0, 0, 0, -1)))


def time_label(m):   # "9:30 AM"
    h = m // 60 % 24
    return "%d:%02d %s" % (h % 12 or 12, m % 60, "AM" if h < 12 else "PM")


def script_url(a): return a.secret_env(KEY_FILE, "URL")


def can_edit(a, e):
    return e.cal != EXTRA_CAL and bool(e.uid) and e.uid in a.F.basil() and bool(script_url(a))


def online(a): return a.wifi()[0] >= 2


def fetch_basil(a):
    """After a sync: which events are Basil (the feed doesn't say)."""
    url = script_url(a)
    if not url or getattr(a, "_basil", False) or not online(a): return
    a._basil = True

    def got(r):
        a._basil = False
        try: ids = r.json().get("ids") if r.ok else None
        except (ValueError, AttributeError): ids = None
        if not isinstance(ids, list):
            log("event: no Basil list (%s)" % (r.error or "no ids"))
            return
        ids = [i for i in ids if isinstance(i, str)]
        with open(a.F.path("basil-events.txt"), "w", encoding="utf-8") as f: f.write("".join(i + "\n" for i in ids))
        a.logm("event: %d Basil events" % len(ids))
    a.https(url, got, method="POST", body='{"token":"{{KEY}}","action":"basil"}', auth="keys", key_in="body", timeout=60)


class Edit(kit.FormScreen):
    """A new event (E None: on DATE, at PRESET minutes or all day) or a Basil event changed. A kit.FormScreen: its
    title and notes; the date, All day and the times are its rows; Save in the header, Delete at the foot."""
    name, ed_name = "event", "event"

    def __init__(self, app, e=None, date="", preset=-1, preset_allday=0, pre=None):
        kit.FormScreen.__init__(self, app)
        self.e, self.date, self.preset, self.preset_allday = e, date, preset, preset_allday
        self.pre = pre   # (a new one filled in, {"title", "notes", "mins"}: handed by Journal)

    def enter(self):
        e = self.e
        self.saving = self.deleting = False
        self.msg = ""
        if e:   # the event as it is; the keyboard comes with a tap on a field
            self.orig = {"title": one_spaced(e.title or ""), "notes": (e.desc or "").rstrip(" \t\n\r\v\f"), "date": ymd_at(e.start),
                         "allday": e.allday, "start_min": 9 * 60 if e.allday else minute_of(e.start),
                         "end_min": 10 * 60 if e.allday else minute_of(e.end),
                         "days": max(1, int(round((e.end - e.start) / 86400.0))) if e.allday else 1, "start": e.start, "end": e.end}
            o = self.orig
            self.f = [o["title"], o["notes"]]
            self.date, self.allday, self.start_min, self.end_min, self.days = o["date"], o["allday"], o["start_min"], o["end_min"], o["days"]
        else:   # today: from the next full hour; another day: 9 AM. An hour long
            self.f = ["", ""]
            tm = time.localtime(time.time())
            self.allday, self.days = 0, 1
            self.start_min = (tm.tm_hour + 1 if tm.tm_hour < 23 else 23) * 60 if ymd_at(time.time()) == self.date else 9 * 60
            if self.preset >= 0: self.start_min, self.allday = self.preset, self.preset_allday
            self.end_min = (self.start_min + 60) % 1440
            p = self.pre or {}
            if p:
                self.f = [one_spaced(str(p.get("title", ""))), str(p.get("notes", ""))]
                m = p.get("mins")
                if isinstance(m, int) and 5 <= m <= 24 * 60: self.end_min = (self.start_min + m) % 1440
        self.open_field(F_TITLE, kb=not e and not self.pre)

    def rows_h(self): return (1 if self.allday else 2) * ROW_H   # (Date + All day on row 1; Starts + Ends on row 2)
    def notes_limit(self): return DH - 104

    def cell(self, d, x, w, y, k, v, id):
        d.text_box(SEMI, 9.8, x, y, 120, ROW_H, LEFT, DARK, k)
        if v is not None: d.text_box(SEMI, 10.5, x + 124, y, w - 128, ROW_H, LEFT, BLACK, v)
        d.hot(id, x - 4, y + 4, w + 8, ROW_H - 8, 12)

    def draw_header(self, d):
        d.header("Edit event" if self.e else "New event", ("Deleting…" if self.deleting else "Saving…") if self.saving else "Save", HOT_SAVE)

    def draw_rows(self, d, y):   # when (two columns across landscape canvas)
        a = self.app
        gap = 36.0
        cw = (DW - 2 * MARGIN - gap) / 2.0
        lx, rx = MARGIN, MARGIN + cw + gap
        d.hline(MARGIN, DW - MARGIN, y - 4, 1.5, LIGHT)
        dl = a.date_label(self.date)
        self.cell(d, lx, cw, y, "Date", "%s · %d days" % (dl, self.days) if self.allday and self.days > 1 else dl, HOT_DATE)
        self.cell(d, rx, cw, y, "All day", None, HOT_ALLDAY)
        tw, th = 88.0, 44.0
        tx, ty = rx + cw - tw, y + (ROW_H - th) / 2
        if self.allday: d.round_rect(tx, ty, tw, th, th / 2, BLACK)
        else: d.round_frame(tx, ty, tw, th, th / 2, 3, BLACK)
        d.disc(tx + tw - th / 2 if self.allday else tx + th / 2, ty + th / 2, th / 2 - 7, WHITE if self.allday else BLACK)
        d.hline(MARGIN, DW - MARGIN, y + ROW_H, 1.5, LIGHT)
        if not self.allday:
            y += ROW_H
            self.cell(d, lx, cw, y, "Starts", time_label(self.start_min), HOT_START)
            self.cell(d, rx, cw, y, "Ends", time_label(self.end_min) + (", next day" if self.end_min <= self.start_min else ""), HOT_END)
            d.hline(MARGIN, DW - MARGIN, y + ROW_H, 1.5, LIGHT)
        with d.when("kb_off"):
            where = a.F.conf().get("calendar") or "Google"
            s = ("Save changes it in your Google calendar “%s”." if self.e else "Save adds it to your Google calendar “%s”.") % where
            nw = DW - 2 * MARGIN - (kit.TRASH_W + 24.0 if self.e else 0.0)
            d.text_wrap(SEMI if self.msg else SANS, 9.2, MARGIN, DH - 78, nw, 2, 0, LEFT, BLACK if self.msg else DARK, self.msg or s)
            if self.e:
                kit.trash_button(d, -1 if self.saving else HOT_DELETE, DW - MARGIN - kit.TRASH_W, DH - 84)

    # ---- sending ----
    def send(self, body, sv):
        a = self.app
        self.saving, self.deleting = True, bool(sv.get("deleting"))
        a.keyboard(False)
        a.redraw(RD_FAST)
        a.https(script_url(a), lambda r: self.saved(r, sv), method="POST", body=body, auth="keys", key_in="body", timeout=45)

    def saved(self, r, sv):
        a = self.app
        self.saving = False
        ok = deleted = False
        err = eid = ""
        if r.ok:
            try: j = json.loads(r.text[r.text.index("{"):])
            except ValueError: j = None
            if isinstance(j, dict):
                ok, deleted = j.get("ok") is True, j.get("deleted") is True
                err = j["error"] if isinstance(j.get("error"), str) else ""
                eid = j["id"] if isinstance(j.get("id"), str) else ""
        editing = bool(sv["id"])
        too_old = ok and sv["deleting"] and not deleted   # (a script that can't delete)
        if ok and not too_old:
            a.logm('event: %s "%s"' % ("deleted" if sv["deleting"] else "changed" if editing else "added", sv["title"]))
            if not editing and eid: a.F.add_basil(eid)
            x = {"title": sv["title"], "start": sv["start"], "end": sv["end"], "allday": sv["allday"], "added": int(time.time())}
            if sv["id"] or eid: x["id"] = sv["id"] or eid
            if sv["notes"]: x["notes"] = sv["notes"]
            if sv["deleting"]: x["deleted"] = 1
            a.F.store_local(x)
            a.events_changed(0 if sv["deleting"] else day_start(sv["start"]))
            if a.top() is self:
                a.pop()
                if editing and a.depth() > 1 and a.top().name == "calendar_event": a.pop()   # (the details show the old version)
            return
        if not r.ok and not r.status: self.msg = "Couldn't reach Google: %s" % (r.error or "no answer")
        elif too_old: self.msg = "The Google script can't delete events yet: it needs the new add-event.gs."
        elif editing and err == "no title" and sv["title"]: self.msg = "The Google script can't change events yet: it needs the new add-event.gs."
        elif err: self.msg = "Google said: %s" % err
        elif "<html" in r.text or "<HTML" in r.text or "<!DOCTYPE" in r.text:
            self.msg = "Google sent back a web page. Is the web app deployed with access for Anyone?"
        else: self.msg = "Google's answer wasn't understood. Nothing was saved."
        a.logm("event: not saved: %s" % self.msg)
        if a.top() is self: a.redraw(RD_FAST)

    def ready(self, again):   # "" when a request can go; else why not
        a = self.app
        if not script_url(a): return "Adding events to Google isn't set up yet (add-event.env, over SSH)." if again == "Save" else \
            "Google isn't set up (add-event.env, over SSH)."
        if not online(a):
            return a.wifi_off_say("No Wi-Fi. Open the control center (the box at the top right), turn Wi-Fi on, then %s again."
                                  % ("Save" if again == "Save" else "delete"))
        return ""

    def save(self):
        a, o = self.app, getattr(self, "orig", None)
        self.take_field()
        title, notes = one_spaced(self.f[F_TITLE]), self.f[F_NOTES].rstrip(" \t\n\r\v\f")
        self.f[F_NOTES] = notes
        editing = bool(self.e)
        t_ch = not editing or title != o["title"]   # what changed (everything, for a new event)
        n_ch = not editing or notes != o["notes"]
        w_ch = not editing or self.date != o["date"] or self.allday != o["allday"] or \
            (not self.allday and (self.start_min != o["start_min"] or self.end_min != o["end_min"]))
        self.msg = ""
        if not title: self.msg = "Give it a title first."
        elif editing and not t_ch and not n_ch and not w_ch: a.pop(); return   # nothing to send
        else: self.msg = self.ready("Save")
        if self.msg:
            a.keyboard(False)
            a.redraw(RD_FAST)
            return
        sv = {"id": self.e.uid if editing else "", "title": title, "notes": notes, "allday": self.allday, "deleting": 0}
        if not w_ch: sv["start"], sv["end"] = o["start"], o["end"]
        elif self.allday: sv["start"], sv["end"] = at_time(self.date, 0), at_time(self.date, 0, self.days)
        else: sv["start"], sv["end"] = at_time(self.date, self.start_min), at_time(self.date, self.end_min, 1 if self.end_min <= self.start_min else 0)
        w = {}
        if t_ch: w["title"] = title
        if n_ch: w["notes"] = notes
        if w_ch and self.allday:
            w.update(allday=True, date=self.date, end_date=ymd_at(at_time(self.date, 12 * 60, self.days)))   # (exclusive: the day after the last)
        elif w_ch: w.update(start=sv["start"], end=sv["end"])
        body = {"token": "{{KEY}}"}
        if editing: body.update(id=self.e.uid, set=w)
        else: body.update(w)
        self.send(json.dumps(body, ensure_ascii=False, separators=(",", ":")), sv)

    def delete(self):   # (the second tap) the event as it was, sent as {"id", "action": "delete"}
        a, o = self.app, self.orig
        self.msg = self.ready("delete")
        if self.msg: a.redraw(RD_FAST); return
        sv = {"id": self.e.uid, "title": o["title"], "notes": o["notes"], "start": o["start"], "end": o["end"], "allday": o["allday"], "deleting": 1}
        self.send(json.dumps({"token": "{{KEY}}", "id": self.e.uid, "action": "delete"}, separators=(",", ":")), sv)

    def other(self, e):
        a = self.app
        if e.type == "date": self.date = e.data.get("ymd") or self.date; a.redraw(RD_FAST); return
        if e.type == "time":
            m = int(e.data.get("min", 0))
            if e.data.get("id") == "end": self.end_min = m
            else:   # the start moves the end with it: the same length
                ln = self.end_min - self.start_min
                if ln <= 0: ln += 1440
                self.start_min, self.end_min = m, (m + ln) % 1440
            a.redraw(RD_FAST)

    def tap(self, hot, e):   # (‹ and a swipe right leave it as it was: the base's back())
        a = self.app
        if hot == HOT_DELETE and self.e and not self.saving:
            self.msg = ""
            kit.Confirm.ask(a, e, "Delete this event?", "It will be removed from Google Calendar.", self.delete)
            return
        if hot == HOT_SAVE:
            if not self.saving: self.save()
            return
        if hot == HOT_DATE: self.take_field(); a.datepick(self.date); return
        if hot == HOT_ALLDAY:
            self.allday = 0 if self.allday else 1
            self.move_to(self.af, bool(e.kb))   # (the notes moved)
            return
        if hot in (HOT_START, HOT_END):
            self.take_field()
            end = hot == HOT_END
            a.timepick(self.end_min if end else self.start_min, "Ends" if end else "Starts", "end" if end else "start")
