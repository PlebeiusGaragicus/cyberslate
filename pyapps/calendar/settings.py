"""
settings.py — Calendar's page in Apps (hold its tile; calendar:settings): the page itself, drawn by the app because its
settings are more than switches. Under the page's top row (the system's: d.app_head) one list that scrolls: the
To-do's sync (the CalDAV server and login) and the calendars: a name and a secret iCal address each (Google Calendar:
Settings › the calendar › "Secret address in iCal format"), shown or hidden, eight at most. Nothing here opens another
settings screen: a row opens only the line it is typed on, and a calendar opens its own name, address and Remove.

An address is typed here once and handed to cyberslate (app.secret_url_set): after that the app, and this screen, know
only its host.
"""
import os
import time

import kit

import todo
from feeds import MAXCAL
from slate import (BLACK, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, PAGE_TOP, RD_FAST, RIGHT, SANS, SEMI, WHITE, Screen)

HOT_OPEN, HOT_ADD, HOT_SRV, HOT_USER, HOT_PASS, HOT_CAL0, HOT_SHOW0 = 1, 2, 3, 4, 5, 10, 30
HOT_NAME, HOT_LINK, HOT_REMOVE = 1, 2, 3
ROW_H = 68.0
TODO, CALS = "TO-DO'S SYNC WITH REMINDERS (CALDAV)", "CALENDARS (SECRET ICAL LINKS)"
ADD_HINT = ("A name, a space, then the calendar's secret iCal address (Google: Settings › the calendar › Secret address in iCal "
            "format). The address shows while you type it; after that only its host.")


def setting_row(d, a, y, hot, k, v, plain=False):   # (toolkit/settings.c's: a name, a value, ›; PLAIN: in a list's row)
    d.text_box(SEMI, 10.2, MARGIN, y, 220, ROW_H - 2, LEFT, BLACK, k)
    d.text_box(SANS, 9.8, MARGIN + 220, y, DW - 2 * MARGIN - 250, ROW_H - 2, RIGHT, DARK if v and v != "Not set" else GRAY,
               a.fit_text(v[:199], SANS, 9.8, DW - 2 * MARGIN - 260))
    d.text_box(SEMI, 12, DW - MARGIN - 26, y, 26, ROW_H - 2, RIGHT, BLACK, "›")
    if plain: d.hot_plain(hot, MARGIN - 12, y + 3, DW - 2 * MARGIN + 24, ROW_H - 8)
    else: d.hot(hot, MARGIN - 12, y + 3, DW - 2 * MARGIN + 24, ROW_H - 8, 14)
    d.hline(MARGIN, DW - MARGIN, y + ROW_H - 2, 1.5, LIGHT)
    return y + ROW_H


def host(a, c): return a.secret_info("cal-" + c["id"]).get("url_host", "")


def changed(a):
    """The calendars changed: written, the calendar read again when it's next in front, fetched now."""
    a.F.write()
    a.stale_cal = True
    if not a.preview: a.sync_only("feeds")


def add_cal(a, line):
    name, _, url = line.strip().partition(" ")
    url = url.strip()
    if name.startswith("http") and not url: name, url = "Calendar %d" % (len(a.F.cals) + 1), name   # (just an address)
    if not name or not url.startswith(("https://", "http://")) or len(a.F.cals) >= MAXCAL:
        a.toast("A name, a space, then the address (https://…)")
        return
    c = {"id": a.F.new_id(), "name": name[:31]}
    a.secret_url_set("cal-" + c["id"], url)
    a.F.cals.append(c)
    a.logm("calendar: %s added (%d calendars)" % (c["name"], len(a.F.cals)))
    changed(a)


class Settings(kit.ListScreen):
    """The page: its rows are ("todo", hot, name, value) × 3, ("cal", i, calendar) for each, ("add",)."""
    name = "calendar_settings"
    title = "Calendar"
    list_y = PAGE_TOP
    head_h = 52.0
    row_hot = False   # (a calendar's row has two touch areas: its name, its switch)

    def enter(self):
        kit.ListScreen.enter(self)
        self.app.F.read()

    def resume(self): self.app.F.read()

    def draw_header(self, d):
        d.header(self.title)
        d.app_head(HOT_OPEN)

    def items(self):
        a = self.app
        url, info = todo.sync_url(a), a.secret_info("caldav")
        rows = [("todo", HOT_SRV, "Server", url or "Not set"), ("todo", HOT_USER, "Username", info.get("login") or "Not set"),
                ("todo", HOT_PASS, "Password", "••••••••" if info.get("password") else "Not set")]
        rows += [("cal", i, c) for i, c in enumerate(a.F.cals)]
        if len(a.F.cals) < MAXCAL: rows.append(("add",))
        return rows

    def section(self, it): return TODO if it[0] == "todo" else CALS
    def row_h(self, it): return ROW_H

    def draw_head(self, d, label, y, h):   # (toolkit/settings.c's section: grey capitals at the left, a rule)
        d.text_box(SEMI, 8.8, MARGIN, y + 12, DW - 2 * MARGIN, 36, LEFT, DARK, label)
        d.hline(MARGIN, DW - MARGIN, y + 50, 1.5, LIGHT)

    def draw_row(self, d, it, y, h):
        a = self.app
        if it[0] == "todo": setting_row(d, a, y, it[1], it[2], it[3], plain=True)
        elif it[0] == "add": setting_row(d, a, y, HOT_ADD, "Add a calendar", "", plain=True)
        else: self.cal_row(d, y, it[1], it[2])

    def cal_row(self, d, y, i, c):   # its name over its address's host (a tap edits it), and a switch: knob right = shown
        a, shown = self.app, not c.get("hidden")
        sw, sh = 92.0, 48.0
        sx, sy, r = DW - MARGIN - sw, y + (ROW_H - sh) / 2, sh / 2
        d.text_box(SEMI, 10.2, MARGIN, y + 2, sx - MARGIN - 20, 36, LEFT, BLACK if shown else GRAY, c["name"])
        hh = ("" if shown else "Hidden · ") + (host(a, c) or "No link")
        d.text_box(SANS, 8.8, MARGIN, y + 34, sx - MARGIN - 20, 30, LEFT, GRAY, a.fit_text(hh, SANS, 8.8, sx - MARGIN - 20))
        d.hot_plain(HOT_CAL0 + i, MARGIN - 12, y + 3, sx - MARGIN - 4, ROW_H - 8)
        if shown: d.round_rect(sx, sy, sw, sh, r, BLACK)
        else: d.round_frame(sx, sy, sw, sh, r, 3, BLACK)
        d.disc(sx + sw - r if shown else sx + r, sy + r, r - 7, WHITE if shown else BLACK)
        d.hot_plain(HOT_SHOW0 + i, sx - 16, y + 3, sw + 28, ROW_H - 8)
        d.hline(MARGIN, DW - MARGIN, y + ROW_H - 2, 1.5, LIGHT)

    def tail(self): return [("note", 150.0)]

    def draw_tail(self, d, key, y, h):
        st = self.app.sync_status()
        say = {"ok": "The To-do last synced " + time.strftime("%b %-d, %-I:%M %p", time.localtime(st.get("at", 0))) + "." if st.get("at") else "",
               "auth": "The To-do's server refused this login: not syncing until it's changed.",
               "net": "The To-do's server wasn't reached the last time (no network).",
               "server": "The To-do's server had a problem the last time.",
               "error": "The To-do's last sync failed (logs/pyapp-calendar.txt says why)."}
        d.text_wrap(SANS, 8.5, MARGIN, y + 12, DW - 2 * MARGIN, 4, 0, LEFT, GRAY,
                    ((say.get(st.get("status"), "") + " ") if st.get("status") else "") +
                    "A calendar's switch shows or hides it in Calendar and on the Today page; a hidden one still syncs. "
                    "Passwords and addresses are kept by the system, readable by root only.")

    def tap(self, h, e):
        a = self.app
        n = len(a.F.cals)
        url, info = todo.sync_url(a), a.secret_info("caldav")
        if h == HOT_OPEN: a.open_home()
        elif h == HOT_SRV:
            a.push(todo.Field, "Server", "The address of the CalDAV list (the collection) to sync with, e.g. "
                   "https://example.org/radicale/me/todo/", url, todo.set_server)
        elif h in (HOT_USER, HOT_PASS):
            if not url: a.toast("Set the server first"); return
            if h == HOT_USER: a.push(todo.Field, "Username", "The CalDAV server's username.", info.get("login", ""), todo.set_user)
            else: a.push(todo.Field, "Password", "The CalDAV server's password. It shows while you type it; after that only as dots.", "", todo.set_pass)
        elif h == HOT_ADD and n < MAXCAL: a.push(todo.Field, "New calendar", ADD_HINT, "", add_cal)
        elif HOT_CAL0 <= h < HOT_CAL0 + n: a.push(CalEdit, a.F.cals[h - HOT_CAL0]["id"])
        elif HOT_SHOW0 <= h < HOT_SHOW0 + n:
            c = a.F.cals[h - HOT_SHOW0]
            if c.get("hidden"): c.pop("hidden")
            else: c["hidden"] = 1
            a.logm("calendar: %s %s" % (c["name"], "hidden" if c.get("hidden") else "shown"))
            a.F.write()
            a.stale_cal = True
            a.redraw(RD_FAST)


class CalEdit(Screen):
    """One calendar: its name, its address (typed anew, never shown), Remove (two taps)."""
    name = "calendar_edit"

    def __init__(self, app, cid):
        Screen.__init__(self, app)
        self.cid = cid

    def cal(self):
        for c in self.app.F.cals:
            if c["id"] == self.cid: return c
        return None

    def resume(self):
        if not self.cal(): self.app.pop()

    def draw(self, d):
        a, c = self.app, self.cal()
        d.clear(WHITE)
        d.header("Calendar")
        if not c: return
        y = HEADER_H + 6
        d.hline(MARGIN, DW - MARGIN, y, 1.5, LIGHT)
        y = setting_row(d, a, y, HOT_NAME, "Name", c["name"])
        y = setting_row(d, a, y, HOT_LINK, "Secret address", host(a, c) or "")
        d.text_wrap(SANS, 9, MARGIN, y + 16, DW - 2 * MARGIN, 0, 0, LEFT, GRAY,
                    "The address is kept by the system, readable by root only. Only its host is shown; type a new one to change it.")
        kit.trash_button(d, HOT_REMOVE, DW - MARGIN - kit.TRASH_W, DH - 84)

    def _do_remove(self):
        a, c = self.app, self.cal()
        if not c: return
        a.secret_url_set("cal-" + c["id"], "")
        a.F.cals.remove(c)
        try: os.unlink(a.F.file(c))
        except OSError: pass
        a.logm("calendar: %s removed" % c["name"])
        a.F.write()
        a.stale_cal = True
        a.pop()

    def event(self, e):
        a, c = self.app, self.cal()
        if e.type != "tap" or not c: return
        if e.hot == HOT_BACK: a.pop()
        elif e.hot == HOT_NAME:
            def set_name(a, name):
                name = " ".join(name.split())[:31].replace(" ", "-")
                if name: c["name"] = name; a.F.write(); a.stale_cal = True
            a.push(todo.Field, "Name", "The calendar's name, as Calendar shows it.", c["name"], set_name)
        elif e.hot == HOT_LINK:
            def set_link(a, url):
                url = url.strip()
                if not url.startswith(("https://", "http://")): a.toast("An address starts with https://"); return
                a.secret_url_set("cal-" + c["id"], url)
                changed(a)
            a.push(todo.Field, "Secret address", "The calendar's secret iCal address. It shows while you type it; after that only its host.",
                   "", set_link)
        elif e.hot == HOT_REMOVE:
            kit.Confirm.ask(a, e, "Remove this calendar?", "Its secret address and cached events are removed.", self._do_remove, yes="Remove")
