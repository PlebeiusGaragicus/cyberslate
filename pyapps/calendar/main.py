"""
Calendar — the CyberSlate's calendar, its To-do and its Today page (exported as the sleep screen), in one app.

  views.py    Day, Week, Month, an event's details             todo.py    the To-do's list, an item (Calendar's first tab)
  events.py   New event, Edit event (the Google script)        store.py, caldav.py   the To-do's file and its sync
  feeds.py    the calendars, their feeds, the events            today.py   Today: the sleep screen's face, and a page
  settings.py the calendars and the To-do's sync

Everything it keeps is in its data folder: todo.jsonl and caldav/ (the To-do), calendars.json and feeds/ (the
calendars as last fetched), view (the tab last shown), added-events.jsonl, basil-events.txt. Its secrets are cyberslate's:
the To-do's login (app.secret_set), each calendar's private address (app.secret_url_set), the Google script's token
(a granted key). cyberslate reads the iCalendar files for it (app.ical).

Opened by name: calendar (the tab last shown), calendar:todo, calendar:day, calendar:tomorrow, calendar:today,
calendar:item:N (a to-do), calendar:event:UID (an event's details), calendar:settings.
"""
import os
import time

import feeds
import kit
import slate
import today
import todo
import views
from feeds import day_start
from views import V_DAY, V_MONTH, V_TODO, V_WEEK, VIEWS


class CalApp(kit.App, todo.TodoMixin):
    id = "calendar"
    home = views.Cal
    sleep = today.Face                                  # Today: the sleep screen's face
    sync = lambda a, done: run_sync(a, done)            # (the To-do's CalDAV sync and the calendars' feeds: below)
    inbox = lambda a: file_inbox(a)                     # (a to-do or an event handed by another app: below)

    def setup(self):
        self.todo_init()
        self.F = feeds.Feeds(self)
        self.evs, self.day0, self.loaded, self.stale_cal = [], 0, (0, 0), False
        self.view, self.anchor = V_MONTH, 0
        self.viewed = False

    # ---- the tab shown (data/view), the day it is on ----
    def view_load(self):
        if self.viewed: return
        self.viewed = True
        try: b = open(os.path.join(self.data, "view")).read()
        except OSError: b = ""
        v = os.environ.get("CYBERSLATE_VIEW") if self.preview and os.environ.get("CYBERSLATE_VIEW") else b
        self.view = V_MONTH
        for i, name in enumerate(VIEWS):
            if i and v.startswith(name): self.view = i
        self.anchor = day_start(time.time())
        d = os.environ.get("CYBERSLATE_DATE", "") if self.preview else ""   # previews: YYYY-MM-DD
        if feeds.noon_of(d): self.anchor = day_start(feeds.noon_of(d))

    def view_save(self):
        with open(os.path.join(self.data, "view"), "w") as f: f.write(VIEWS[self.view] + "\n")

    def view_range(self):
        if self.view == V_WEEK: f = day_start(self.anchor); return f, day_start(f, views.WEEK_DAYS)
        if self.view == V_DAY: return day_start(self.anchor), day_start(self.anchor, 1)
        f = views.week_start(self.anchor)
        return f, day_start(f, 7 * views.ROLL_ROWS)

    def show_view(self, v):
        """A tab tapped: the To-do's list, or the calendar on Day, Week or Month."""
        top = self.top()
        if v == V_TODO:
            if not isinstance(top, todo.List): self.replace_top(todo.List)
            return
        if isinstance(top, views.Cal) and v == self.view: return
        self.view_load()
        self.view = v
        self.view_save()
        if isinstance(top, views.Cal):
            self.ensure_loaded()
            self.redraw(slate.RD_FAST)
        else: self.replace_top(views.Cal)   # (from the To-do: read afresh, its due dates may have changed)

    # ---- the events shown ----
    def cal_load(self):
        now = time.time()
        t0 = time.monotonic()
        self.day0 = day_start(now)
        f, t = self.day0, day_start(now, views.WINDOW_DAYS)
        vf, vt = self.view_range()
        f, t = min(f, vf) - 86400, max(t, vt)   # from the day before: what started then may still be running
        self.loaded = (f, t)
        if not self.store or not self.st().stamp_seen: self.load()   # (the To-do's list: its due items are on the calendar)
        self.evs = self.F.events(f, t, self.feed["days"])
        self.stale_cal = False
        slate.log("calendar: %d events in %d calendars, %.0f ms" % (len(self.evs), len(self.F.cals), (time.monotonic() - t0) * 1000))

    def ensure_loaded(self):   # the events must cover what's shown
        vf, vt = self.view_range()
        if vf - 86400 < self.loaded[0] or vt > self.loaded[1]: self.cal_load()

    def events_changed(self, day):
        """An event was saved or deleted here: read again (and show DAY, unless 0)."""
        if day:
            vf, vt = self.view_range()
            if day < vf or day >= vt: self.anchor = day_start(day)
        self.stale_cal = True

    def sync_only(self, which):
        """One of its two syncs ("todo": the To-do's server, as its list opens or changes; "feeds": the calendars, when
        they're an hour old or one was added). The arrows' tap and the system's asks (run_sync) run both."""
        self._only = which
        self.run_sync()

    def arrows(self):
        """The sync arrows' look: 1 ✓, 0 !, -1 something waits (both syncs: the To-do's and the calendars')."""
        st = self.sync_status().get("status")
        t = ({"ok": 1, "net": -1, None: 2}.get(st, 0)) if todo.sync_url(self) else 2
        if self.F.sync_failed or t == 0: return 0
        return -1 if t == -1 else 1

    # ---- events made and changed ----
    def can_edit(self, e):
        import events
        return events.can_edit(self, e)

    def edit_event(self, e):
        import events
        self.push(events.Edit, e)

    def new_event(self, day):
        import events
        self.push(events.Edit, None, events.ymd_at(day))

    def new_event_at(self, t, allday):
        import events
        self.push(events.Edit, None, events.ymd_at(t), 9 * 60 if allday else events.minute_of(t), allday)


def file_inbox(a):
    """To-dos the Assistant added (Voice mode in Assistant mode: {"kind":"todo_add","title","notes","due","remind"}), into
    the list now; the sync that follows sends them (a time: the phone's Reminders alerts then). A to-do or event handed
    to look at first ("todo", "event") stays for goto_handed."""
    n = 0
    for path, it in a.inbox_items():
        kind = it.get("kind")
        if kind in ("todo_edit", "todo_done", "todo_delete"):   # (an app's change, after confirmation)
            uid = str(it.get("uid", ""))
            with a.st() as S:
                t = S.by_uid(uid) if uid else None
                if t is None and kind == "todo_delete" and it.get("title"):
                    want = todo.first_line(str(it["title"])).strip().lower()
                    added_at = str(it.get("added_at") or "").strip()
                    if added_at:
                        t = next(
                            (x for x in reversed(S.items)
                             if str(x.get("added_at", "")).strip() == added_at
                             and str(x.get("title", "")).strip().lower() == want
                             and not x.get("done")),
                            None,
                        )
                    else:
                        t = next((x for x in reversed(S.items) if str(x.get("title", "")).strip().lower() == want and not x.get("done")), None)
                    if t is not None: uid = str(t.get("uid", ""))
            if t is not None:
                if kind == "todo_done": a.op("done", uid, True)
                elif kind == "todo_delete": a.op("delete", uid)
                else:
                    due = str(it.get("due", ""))[:10]
                    pri = todo.storemod.PRI_KEYS.index(t["priority"]) if t.get("priority") in todo.storemod.PRI_KEYS else todo.P_DEFAULT
                    a.op("save", uid, todo.first_line(str(it.get("title", ""))).strip() or t.get("title", ""), str(it.get("notes", "")), due, pri,
                         *([str(it["remind"])[:5]] if due and it.get("remind") else []))
                a.logm('todo: "%s" %s by the Agent' % (str(t.get("title", ""))[:80], kind[5:]))
                n += 1
            try: os.unlink(path)
            except OSError: pass
            continue
        if kind != "todo_add": continue
        title = todo.first_line(str(it.get("title", ""))).strip()
        if title:
            due = str(it.get("due", ""))[:10]
            a.op("save", "", title, str(it.get("notes", "")), due, todo.P_DEFAULT, str(it.get("remind", ""))[:5] if due else "", str(it.get("added_at", "")).strip())
            a.logm('todo: "%s" added by the Assistant%s' % (title[:80], " (due %s %s)" % (due, it.get("remind", "")) if due else ""))
            n += 1
        try: os.unlink(path)
        except OSError: pass
    return n


def run_sync(a, done):
    """App(sync=): both syncs, the To-do's (its CalDAV server) and the calendars' feeds; done(result) when both are
    through: False if either failed, None if neither is set up."""
    res = {}
    only, a._only = getattr(a, "_only", None), None
    if file_inbox(a): a.sync_at = 0.0   # (what the Assistant added: sent in this sync)

    def fin(which, r):
        res[which] = r
        if which == "feeds" and only != "todo":
            if r is True:
                import events
                events.fetch_basil(a)
            top = a.top()
            if isinstance(top, views.Cal) and a.visible: a.cal_load(); a.redraw(slate.RD_FAST)
            else: a.stale_cal = True
        if len(res) < 2: return
        t, f = res["todo"], res["feeds"]
        r = False if t is False or f is False else None if t is None and f is None else True
        done(False if r and a.arrows() == 0 else r)   # (the one that didn't run now failed the last time: still !)
    if only == "feeds": res["todo"] = None
    else: todo.run_sync(a, lambda r=True: fin("todo", r))
    if only == "todo": fin("feeds", None)
    else: a.F.sync(lambda r: fin("feeds", r))


app = CalApp()
todo.app = app


def _root(a, cls):
    """The app back on its first screen, and that one CLS (a tab)."""
    while len(a.stack) > 1: a.stack.pop().leave()
    if not isinstance(a.top(), cls): a.replace_top(cls)


def goto_todo(a): _root(a, todo.List)


def goto_day(a, plus="0"):   # calendar:day, calendar:day:1 (tomorrow)
    a.viewed = False
    a.view_load()
    a.view, a.anchor = V_DAY, day_start(time.time(), int(plus) if plus.lstrip("-").isdigit() else 0)
    _root(a, views.Cal)
    a.top().fresh = True
    a.redraw(slate.RD_FAST)


def goto_tomorrow(a): goto_day(a, "1")


def goto_item(a, n="0"):   # calendar:item:N: item N of the To-do's file
    goto_todo(a)
    if not a.items: a.load()
    if n.isdigit() and int(n) < len(a.items): a.push(todo.Item, a.items[int(n)])


def goto_event(a, uid=""):   # calendar:event:UID: that event's details (the first of its series in the days loaded)
    a.view_load()
    a.F.read()
    a.cal_load()
    e = next((e for e in a.evs if e.uid == uid), None)
    if e: a.push(views.EventView, e)


def goto_handed(a):
    """Something another app handed over (slate's app.hand: Journal's "Add to To-do", "Add to Calendar"), in the inbox:
    the newest one opened as a new item or event, filled in, for Save (or ‹: nothing added). Older ones go."""
    items = a.inbox_items()
    it = None
    for path, x in items:
        if x.get("kind") in ("todo", "event"): it = x
        try: os.unlink(path)
        except OSError: pass
    if not it: a.logm("calendar: handed: nothing to open"); return
    a.logm("calendar: handed a new %s" % it["kind"])
    push = a.replace_top if a.in_hello and len(a.stack) == 1 and a.over else a.push
    if it["kind"] == "todo":
        if not a.items: a.load()
        push(todo.Item, None, it)
        return
    import events
    ymd = str(it.get("date", ""))[:10] or time.strftime("%Y-%m-%d")
    m = it.get("start_min")
    push(events.Edit, None, ymd, m if isinstance(m, int) and 0 <= m < 1440 else -1, 0, it)


def goto_settings(a):
    import settings
    a.push(settings.Settings)


def goto_todosettings(a): goto_settings(a)   # (the To-do's rows are on Calendar's page now)


def goto_today(a):
    """Today as a page. Opened by name (the control center's Today): it is the app's one screen, and its swipe up
    closes the window; from inside the app, a screen over the one in front."""
    import today
    if a.in_hello: a.replace_top(today.Page)
    else: a.push(today.Page)
