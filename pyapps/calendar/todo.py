"""
todo.py — the To-do, Calendar's first tab (docs/guide/todo.md): its list, an item, its sync's settings. Its own app
(pyapps/todo) from 2026-11-29 to 2026-11-30, when Calendar became a Python app and took it in (the user: "it really is
one app with two icons"). Screen for screen what app_todo.c was (git history has it), all of it the app's own:
- its list on disk (store.py: todo.jsonl, the same file as before);
- its sync (caldav.py: two-way with a CalDAV collection, the same as iPhone Reminders), through app.https: the login
  is a secret rossini keeps for the app (app.secret_set) and puts on the requests itself, so the app never holds it;
  run while it's open (as it opens, 4 s after a change, as it closes if something waits, a minute after no network)
  and by the system with no screen (App(sync=): the sleep's wakes, Calendar's sync arrows);
- what Today and the calendar show of it (store.feed: its open items, starred, due): the same app's now;
- its settings (the server, the login: Calendar's Settings).
Another provider would be another caldav.py; nothing in C knows this one.

List (the user, 2026-10-29): it sorts itself. Every item has one of three priorities, ASAP, Priority, Soon, and each
priority is a list under a small centred heading: its open items, the earliest due date first, then those without a
date, in the order they were made; then its done items, ticked and struck through, the last one done at the bottom.
One continuous list that scrolls (rossini's scroll view, in pops). Tap an item's circle to mark it done: it is ticked
at once and moves to the bottom of its list once you pause (tap again to undo). At the end, "Clear N done" (two taps)
takes the done items away. The star (the user, 2026-11-07: "I'll do this today"): this Kindle's alone, lapsed the
next day; Today, the sleep screen, shows today's starred ones. Tap an item to open it: its title, its priority (three
buttons), a due date (tap: a month pops up), its notes and Delete (two taps). Coming back, the list shows the item
you made or changed. Calendar's tabs along the top go to its Day, Week and Month (views.py).
"""
import math
import os
import time

import caldav
import kit
import slate
import store as storemod
import views
from slate import (BLACK, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, RD_FAST, RD_QUIET, SANS,
                   SEMI, WHITE, Screen, log)

PRI_NAME = ("ASAP", "Priority", "Soon")
P_DEFAULT = 2

TAB_Y, TAB_H, FOOT_H = HEADER_H + 12, 50.0, 58.0
HOT_NEW, HOT_CLEAR, HOT_TAB0, HOT_CHECK0, HOT_ROW0, HOT_STAR0 = 1, 2, 10, 100, 700, 2000
LIST_Y = TAB_Y + TAB_H + 6
HEAD_H, ITEM1_H, ITEM2_H, CLEAR_H = 44.0, 64.0, 84.0, 92.0
CHECK_X, TEXT_X = MARGIN + 22, MARGIN + 58
STAR_X, STAR_HOT = DW - MARGIN - 26, 76.0
RESORT_S = 2.0


# ---- dates (local time; noon keeps day arithmetic clear of DST) ----------------------------------------------------
def today(): return time.strftime("%Y-%m-%d")


def noon_of(ymd):
    try: y, m, d = (int(x) for x in ymd.split("-"))
    except ValueError: return 0
    return time.mktime((y, m, d, 12, 0, 0, 0, 0, -1))


def days_from(a, b): return int(round((noon_of(b) - noon_of(a)) / 86400.0))


def due_label(ymd):   # days until it's due (the user, 2026-10-29): "Due 1 day", "Overdue 2 days"; and if it's late
    n = days_from(today(), ymd)
    if not n: return "Due today", False
    return "%s %d day%s" % ("Overdue" if n < 0 else "Due", abs(n), "" if abs(n) == 1 else "s"), n < 0


def one_spaced(s):   # a title: one line, single spaces, trimmed
    return " ".join(w for w in s.translate({10: 32, 9: 32, 13: 32}).split(" ") if w)


def time12(hm):   # "19:00" → "7:00 PM"
    try: h, m = (int(x) for x in hm.split(":"))
    except ValueError: return hm
    return "%d:%02d %s" % (h % 12 or 12, m, "AM" if h < 12 else "PM")


def first_line(s): return s.split("\n")[0].replace("\t", " ").replace("\r", " ")[:159]


def star_icon(d, cx, cy, r, filled, g):   # a five-pointed star: filled, or its outline (todo_tile.c's, point for point)
    p = []
    for k in range(10):
        a, rr = -math.pi / 2 + k * math.pi / 5, r * 0.45 if k % 2 else r
        p += [cx + math.cos(a) * rr, cy + math.sin(a) * rr]
    if filled: d.polygon(p, g); return
    for k in range(10): d.line(p[2 * k], p[2 * k + 1], p[(2 * k + 2) % 20], p[(2 * k + 3) % 20], r * 0.16, g)


def check_mark(d, cx, cy, g):
    d.line(cx - 10, cy + 1, cx - 3, cy + 8, 4, g)
    d.line(cx - 3, cy + 8, cx + 11, cy - 7, 4, g)


def sort_key(t):   # priority; open (by due date, none last, then as made) before done (in the order done)
    if t["done"]: return (t["pri"], 1, t["done"], t["i"])
    return (t["pri"], 0, 0 if t["due"] else 1, t["due"], t["created"], t["i"])


def has_sub(t): return not t["done"] and bool(t["due"] or t["notes"])


# ---- the list ---------------------------------------------------------------------------------------------------------
class List(kit.ListScreen):
    """The To-do's list (kit.ListScreen: the scroll view, the priorities' headings, a row brought into view are the
    base's): each row has a circle (done), its words (open it) and a star, each its own touch area, changed in place."""
    name, ticks, sync_arrows = "todo", True, True
    swipe_back, row_hot, list_y, head_h = False, False, LIST_Y, HEAD_H

    def enter(self):
        kit.ListScreen.enter(self)
        self.ents, self.content_h, self.resort_at, self.frozen = [], 0.0, 0.0, False
        self.touched = 0.0
        a = self.app
        a.load()
        st = a.sync_status().get("status")
        a.sync_state(False, a.arrows())   # (the arrows, as it last went)
        if sync_url(a) and not a.preview: a.sync_only("todo")   # (as it opens: what the phone changed)

    def resume(self): self.app.load()

    def leave(self):   # (closed, or another tab): what waits goes now (the app stays up until it's done)
        a = self.app
        if a.sync_at and not a.preview: a.sync_at = 0.0; a.sync_only("todo")

    def view_bottom(self): return DH - FOOT_H if self.app.auth else DH

    def build(self):
        if self.frozen:   # (a tick just given: the rows stay where they are until the list sorts itself again)
            for e in self.ents:
                if e[0] == "row": e[1] = self.app.by_uid.get(e[1]["uid"], e[1])
            return
        kit.ListScreen.build(self)   # (rows may have moved: a done one is shorter)

    def items(self): return sorted(self.app.items, key=sort_key)
    def section(self, t): return t["pri"]
    def section_label(self, pri): return PRI_NAME[pri]
    def row_h(self, t): return ITEM2_H if has_sub(t) else ITEM1_H
    def tail(self): return [("clear", CLEAR_H)] if any(t["done"] for t in self.app.items) else []
    def same(self, t, uid): return t["uid"] == uid   # (show(uid): the item just made or changed)

    def draw_header(self, d):
        d.header_n("To-do", [("+", HOT_NEW)])   # ([+] [sync] [Wi-Fi]: the same on every tab of Calendar)
        views.draw_tabs(d, self.app, 0, HOT_TAB0)

    def draw_row(self, d, t, y, h):
        a, k = self.app, self.drawing
        d.fill_rect(0, y, DW, h, WHITE)
        cy = y + h / 2
        done = bool(t["done"])
        if done: d.disc(CHECK_X, cy, 20, BLACK); check_mark(d, CHECK_X, cy, WHITE)
        else: d.ring(CHECK_X, cy, 18.5, 3, BLACK)
        sub, overdue = due_label(t["due"]) if t["due"] else ("", False)
        overdue = overdue and not done
        nl = first_line(t["notes"])
        right = DW - MARGIN if done else STAR_X - 36
        tw = right - TEXT_X
        if not done: star_icon(d, STAR_X, cy, 17, t["star"], BLACK if t["star"] else GRAY)
        ty = y + 6 if h > ITEM1_H else y + (h - 44) / 2
        title = t["title"] or "Untitled"
        d.text_box(SANS, 11.5, TEXT_X, ty, tw, 44, LEFT, GRAY if done else BLACK, title)
        if done:
            w = a.text_w(SANS, 11.5, title)
            d.hline(TEXT_X, TEXT_X + min(w, tw), ty + 24, 2, GRAY)
        if h > ITEM1_H:   # (a done one keeps this line only until the list sorts itself again)
            sx = TEXT_X
            if sub:
                f = SEMI if overdue else SANS
                d.text_box(f, 9, sx, y + 44, tw, 32, LEFT, BLACK if overdue else GRAY if done else DARK, sub)
                sx += a.text_w(f, 9, sub) + 18
            if nl and sx < right - 40: d.text_box(SANS, 9, sx, y + 44, right - sx, 32, LEFT, GRAY, nl)
        # (no press feedback: a touch here may be a scroll; rossini cuts them to the band)
        d.hot_plain(HOT_CHECK0 + k, 0, y + 2, TEXT_X - 8, h - 4)
        d.hot_plain(HOT_ROW0 + k, TEXT_X - 8, y + 2, (DW if done else STAR_X - STAR_HOT / 2) - TEXT_X + 8, h - 4)
        if not done: d.hot_plain(HOT_STAR0 + k, STAR_X - STAR_HOT / 2, y + 2, DW - STAR_X + STAR_HOT / 2, h - 4)

    def draw_tail(self, d, key, y, h):
        n = sum(1 for t in self.app.items if t["done"])
        w = 380.0
        x = (DW - w) / 2
        d.small_button(-1, x, y + 20, w, h - 34, "Clear %d done" % n, 0)
        d.hot_plain(HOT_CLEAR, x, y + 14, w, h - 22)

    def draw_empty(self, d):
        d.text_box(SEMI, 15, MARGIN, 330, DW - 2 * MARGIN, 60, CENTRE, BLACK, "Nothing to do")
        d.text_wrap(SANS, 11, MARGIN + 40, 410, DW - 2 * MARGIN - 80, 0, 0, CENTRE, DARK,
                    "Tap + to add one. The list sorts itself: by priority, then by due date. Tap an item's circle when it's done.")

    def draw_over(self, d):
        if self.app.auth:   # only for a wrong password
            y = DH - FOOT_H
            d.fill_rect(0, y, DW, FOOT_H, WHITE)
            d.hline(0, DW, y, 1.5, LIGHT)
            d.text_box(SEMI, 9, MARGIN, y + 2, DW - 2 * MARGIN, FOOT_H - 2, CENTRE, BLACK,
                       "Wrong CalDAV password: not syncing until it's changed")

    def in_place(self, k, x, w):   # row K drawn again as it is now, only its box refreshed (GL16)
        e = self.ents[k]
        y = LIST_Y + e[2] - self.off
        self.app.redraw(RD_QUIET)
        self.app.update(x, y, w, e[3], "GL16")

    def event(self, e):
        a = self.app
        if e.type in ("down", "move", "up", "scroll", "tap", "hold"): self.touched = time.monotonic()
        if e.type in ("tap", "hold") and a.stale():   # (the rows drawn aren't the list any more: this tap is dropped)
            self.frozen = False
            a.redraw(RD_FAST)
            return
        kit.ListScreen.event(self, e)

    def back(self): self.app.close()   # (a tab of Calendar: ✕ leaves the app)

    def _do_clear(self):
        self.app.op("clear_done")
        self.frozen = False
        self.app.redraw(RD_FAST)

    def tap(self, hot, e):
        a = self.app
        if hot == HOT_NEW: a.push(Item, None); return
        if HOT_TAB0 < hot < HOT_TAB0 + len(views.TAB_VIEW): a.show_view(views.TAB_VIEW[hot - HOT_TAB0]); return
        if hot == HOT_CLEAR:
            n = sum(1 for t in a.items if t["done"])
            kit.Confirm.ask(a, e, "Clear %d done?" % n, "Completed items move to done history.", self._do_clear, yes="Clear")
            return
        for base, what in ((HOT_STAR0, "star"), (HOT_ROW0, "row"), (HOT_CHECK0, "check")):
            k = hot - base
            if 0 <= k < len(self.ents) and self.ents[k][0] == "row": break
        else: return
        t = self.ents[k][1]
        if what == "row": a.push(Item, t); return
        if what == "star":   # saved, not synced (nothing for the server), drawn again in place
            a.op("star", t["uid"], 0 if t["star"] else 1)   # (nothing moves for a star)
            self.build()
            self.in_place(k, STAR_X - STAR_HOT / 2, DW - STAR_X + STAR_HOT / 2)
            return
        # its circle: done ↔ not done; ticked in place, at its old height, until the list sorts itself again
        a.op("done", t["uid"], 0 if t["done"] else 1)
        self.frozen = True
        self.in_place(k, 0, DW)
        self.resort_at = time.monotonic() + RESORT_S

    def tick(self):
        a = self.app
        now = time.monotonic()
        if a.sync_at and now >= a.sync_at and not a._syncing and not a.preview: a.sync_at = 0.0; a.sync_only("todo")
        if a.stale(): self.frozen = False; a.redraw(RD_FAST); return   # (a sync changed the file)
        if self.resort_at and now > self.resort_at and now - self.touched > 1.5:
            self.resort_at, self.frozen = 0.0, False
            a.redraw(RD_FAST)


# ---- an item: title, priority, due date, notes ------------------------------------------------------------------------
F_TITLE, F_NOTES = kit.F_TITLE, kit.F_NOTES
PRI_H, DUE_H = 72.0, 70.0
HOT_DONE, HOT_DUE, HOT_NODUE, HOT_DEL, HOT_PRI0 = 1, 2, 3, 4, 10
_eds = [0]


class Item(kit.FormScreen):
    """A to-do (kit.FormScreen: its title and notes, the editor between them): the priority and the due date are its
    rows, Delete its foot."""
    name, ed_name, retap = "todo_item", "todo", False

    def __init__(self, app, t=None, pre=None):
        kit.FormScreen.__init__(self, app)
        self.t, self.pre = t, pre   # (PRE: a new one filled in, {"title", "notes", "due"}: handed by Journal)

    def enter(self):
        t, p = self.t, self.pre or {}
        self.skip = self.saved = False
        self.f = [t["title"], t["notes"]] if t else [first_line(str(p.get("title", ""))), str(p.get("notes", ""))]
        self.due, self.pri = (t["due"], t["pri"]) if t else (str(p.get("due", ""))[:10], P_DEFAULT)
        self.remind = (t.get("remind", "") if t else str(p.get("remind", ""))[:5]) if self.due else ""
        self.open_field(F_TITLE, kb=not t and not p)   # (a new one: straight to typing its title; a handed one: to look at)

    def rows_h(self): return PRI_H + DUE_H   # (the priority, the due date)
    def pri_top(self): return self.rows_top()
    def due_top(self): return self.pri_top() + PRI_H
    def notes_limit(self): return DH - (150 if self.t else 30)
    def notes_edit_limit(self): return DH - 150

    def draw_priority(self, d, y):   # three buttons in a row, each as wide as its name needs plus an equal share of the rest
        a = self.app
        gap, pt = 10.0, 10.0
        w = DW - 2 * MARGIN - (len(PRI_NAME) - 1) * gap
        need = sum(a.text_w(SEMI, pt, n) for n in PRI_NAME)
        extra, x, h = (w - need) / len(PRI_NAME), MARGIN, PRI_H - 20
        for p, n in enumerate(PRI_NAME):
            bw = a.text_w(SEMI, pt, n) + extra
            if p == self.pri: d.round_rect(x, y + 10, bw, h, h / 2, BLACK)
            else: d.round_frame(x, y + 10, bw, h, h / 2, 2.5, BLACK)
            d.text_box(SEMI, pt, x, y + 10, bw, h, CENTRE, WHITE if p == self.pri else BLACK, n)
            d.hot(HOT_PRI0 + p, x, y + 6, bw, h + 8, h / 2)
            x += bw + gap

    def draw_header(self, d): d.header("New to-do" if not self.t else "To-do", "Done", HOT_DONE)

    def draw_rows(self, d, y):
        a = self.app
        d.hline(MARGIN, DW - MARGIN, self.pri_top() - 4, 1.5, LIGHT)
        self.draw_priority(d, self.pri_top())
        y = self.due_top()   # the due date: tap for the month
        d.hline(MARGIN, DW - MARGIN, y - 4, 1.5, LIGHT)
        d.text_box(SEMI, 10, MARGIN, y, 200, DUE_H, LEFT, DARK, "Due date")
        cw = 120.0 if self.due else 0.0
        d.text_box(SEMI if self.due else SANS, 11, MARGIN + 170, y, DW - 2 * MARGIN - 170 - cw - 10, DUE_H, LEFT,
                   BLACK if self.due else GRAY, (a.date_label(self.due) + (" · " + time12(self.remind) if self.remind else "")) if self.due else "None")
        d.hot(HOT_DUE, MARGIN, y + 4, DW - 2 * MARGIN - cw - 10, DUE_H - 8, 14)
        if self.due: d.small_button(HOT_NODUE, DW - MARGIN - cw, y + 12, cw, DUE_H - 24, "Clear", 0)
        d.hline(MARGIN, DW - MARGIN, y + DUE_H + 4, 1.5, LIGHT)

    def draw_foot(self, d):
        if self.t:
            with d.when("kb_off"):
                d.button(HOT_DEL, MARGIN, DH - 124, DW - 2 * MARGIN, 90, "Delete this to-do", 0)

    def commit(self):
        """What was typed, kept: a new item made (or nothing, if empty), an item emptied deleted."""
        a = self.app
        self.take_field()
        title, notes = one_spaced(self.f[F_TITLE]), self.f[F_NOTES].rstrip(" \t\n\r\v\f")
        if not self.t and not title and not notes: return
        rm = self.remind if self.due else ""
        if self.t and (title, notes, self.due, self.pri, rm) == (self.t["title"], self.t["notes"], self.t["due"], self.t["pri"], self.t.get("remind", "")):
            return   # (opened and closed: nothing to save or send)
        r = a.op("save", self.t["uid"] if self.t else "", title, notes, self.due, self.pri, rm)
        if r.get("changed") and r.get("uid"):
            self.saved = True
            lst = a.stack[0] if a.stack and isinstance(a.stack[0], List) else None
            if lst: lst.reveal, lst.frozen = r["uid"], False   # (the list scrolls to it)

    def close(self):   # "Saved in To-do" when it wrote anything (ticket #67)
        self.commit()
        self.skip = True
        saved = self.saved
        if saved and self.pre and sync_url(self.app) and not self.app.preview:   # (handed over: to the phone now, not in 4 s
            self.app.sync_at = 0.0; self.app.sync_only("todo")                  # with the app perhaps gone by then)
        self.app.pop()
        if saved: self.app.toast("Saved in To-do")

    def other(self, e):
        if e.type == "date": self.due = e.data.get("ymd", self.due); self.app.redraw(RD_FAST)

    def back(self): self.close()   # (‹, a swipe right: what was typed is kept)

    def _do_delete(self):
        if not self.t: return
        self.app.op("delete", self.t["uid"])
        self.skip = True
        self.app.pop()

    def tap(self, hot, e):
        a = self.app
        if hot == HOT_DONE: self.close(); return
        if HOT_PRI0 <= hot < HOT_PRI0 + len(PRI_NAME): self.pri = hot - HOT_PRI0; a.redraw(RD_FAST); return
        if hot == HOT_DUE: self.take_field(); a.datepick(self.due, allow_none=True); return
        if hot == HOT_NODUE: self.due = self.remind = ""; a.redraw(RD_FAST); return
        if hot == HOT_DEL and self.t:
            kit.Confirm.ask(a, e, "Delete this to-do?", "This removes it from your list.", self._do_delete)

    def leave(self):
        if not self.skip: self.commit()   # (closed some other way: Apps opened, the Kindle asleep)


# ---- the sync's settings: the collection's URL (config/caldav.conf, as before), its login (the app's secret "caldav") --
def conf_path(a): return os.path.join(a.data, "caldav.conf")


def sync_url(a):
    try:
        for line in open(conf_path(a)):
            line = line.strip()
            if line and not line.startswith("#"): return line if line.endswith("/") else line + "/"
    except OSError: pass
    return ""


def host_of(url):
    s = url.split("://", 1)[-1]
    for c in "/:?#": s = s.split(c, 1)[0]
    return s


class TodoMixin:
    """The To-do's part of Calendar's app (main.py's CalApp)."""
    def todo_init(self):
        self.items, self.by_uid, self.auth = [], {}, 0
        self.store = None
        self.sync_at = 0.0   # (a sync due then: 4 s after a change, a minute after no network)
        self.feed = {"tasks": [], "days": []}   # (what Today and the calendar show of the list)

    def st(self):
        if not self.store: self.store = storemod.Store(self.data, on_save=publish)
        return self.store

    def refresh(self):
        """The list as the screens use it: each item with its index in the file, its priority's number, today's star."""
        self.items = []
        for i, t in enumerate(self.st().items):
            self.items.append({"i": i, "uid": t["uid"], "title": t.get("title", ""), "notes": t.get("notes", ""),
                               "pri": storemod.pri(t), "due": t.get("due", ""), "remind": t.get("remind", ""), "done": t.get("done", ""),
                               "created": t.get("created", ""), "star": storemod.starred(t)})
        self.by_uid = {t["uid"]: t for t in self.items}
        self.auth = 1 if self.sync_status().get("status") == "auth" else 0

    def load(self):
        with self.st(): pass   # (read again if another process wrote it)
        if not self.st().stamp_seen: self.st().load()
        publish(self.st())
        self.refresh()

    def stale(self):
        """The file changed since the list was read (a sync, or `rossini sleep-sync` while this stayed open): read again."""
        auth = 1 if self.sync_status().get("status") == "auth" else 0
        if not self.st().stale() and auth == self.auth: return False
        log("todo: the file changed under us (a sync): read again")
        self.load()
        return True

    # ---- changes, each on the file as it is now, by uid ----
    def op(self, what, uid="", *args):
        """done/star (uid, on), save (uid or "", title, notes, due, pri), delete (uid), clear_done: made, saved, the
        sync due; the list refreshed. Returns {"uid", "changed"} for save."""
        r, synced, wrote = {"uid": "", "changed": 0}, bool(sync_url(self)), True
        with self.st() as S:
            t = S.by_uid(uid) if uid else None
            if what == "done" and t:
                on = args[0]
                if bool(t.get("done")) == bool(on): wrote = False
                elif not on: t.pop("done", None); S.touch(t)
                else: t["done"] = storemod.today(); S.items.remove(t); S.items.append(t); S.touch(t)   # (to the end)
            elif what == "star" and t:   # (this Kindle's alone: not dirty, nothing for the server)
                if args[0]: t["star"] = storemod.today()
                else: t.pop("star", None)
                S.save()
                self.refresh()
                return r
            elif what == "delete" and t: self.logm('todo: deleted "%s"' % t.get("title", "")[:80]); S.delete(t, synced)
            elif what == "clear_done": S.clear_done(synced)
            elif what == "save":
                title, notes, due, pri = args[:4]
                remind = args[4] if len(args) > 4 and due else ""
                if not title and not notes:
                    if t: self.logm("todo: emptied, deleted"); S.delete(t, synced); r["changed"] = 1
                    else: wrote = False
                else:
                    new = t is None
                    if new: t = S.add()
                    pk = storemod.PRI_KEYS[pri]
                    if new or (t.get("title"), t.get("notes"), t.get("due", ""), t.get("priority"), t.get("remind", "")) != (title, notes, due, pk, remind):
                        t.update(title=title, notes=notes, priority=pk)
                        if due: t["due"] = due
                        else: t.pop("due", None)
                        if remind: t["remind"] = remind
                        else: t.pop("remind", None)
                        S.touch(t)
                        r["changed"] = 1
                    else: wrote = False
                    r["uid"] = t["uid"]
            else: wrote = False
            if wrote: S.save()
        if wrote: self.sync_soon()
        self.refresh()
        return r

    # ---- the sync ----
    def sync_status(self):
        try:
            import json
            return json.load(open(os.path.join(self.data, "sync.json")))
        except (OSError, ValueError): return {}

    def sync_soon(self):
        if sync_url(self): self.sync_at = time.monotonic() + 4; self.sync_state(False, -1)   # (the arrows: something waits)


app = None   # (main.py's, set as it makes it)


def publish(S):
    """What Today and the calendar show of the list (store.feed), as the list is now."""
    if app is None: return
    app.feed = storemod.feed(S.items)
    app.stale_cal = True   # (a due date may have changed: the calendar reads again when it's back in front)


def run_sync(a, done):
    """One sync with the CalDAV server, its requests through app.https (the login rossini's), then done(result): True
    worked, False failed, None not set up, -1 it waits (no network)."""
    url = sync_url(a)
    info = a.secret_info("caldav") if url else {}
    if not url or not info.get("password"):
        done(None)   # (not set up)
        return
    if not a.wifi()[1]:
        a.sync_at = time.monotonic() + 60
        done(-1)   # (no network: it waits; the list's changes stay to be sent)
        return
    S = a.st()
    with S: pass
    g = caldav.sync(S, url)
    t0 = time.monotonic()

    def finish(v):
        status, R = v
        for line in R.log: log("todo-sync: " + line)
        a.logm("todo: sync %s in %.1f s" % (R.log[-1] if R.log else status, time.monotonic() - t0))
        import json
        with open(os.path.join(a.data, "sync.json"), "w") as f: json.dump({"status": status, "at": int(time.time())}, f)
        publish(S)   # (Today's and Calendar's, whatever changed)
        if status == "ok": a.wifi_do("note_online")
        if status == "net": a.sync_at = time.monotonic() + 60
        elif any(t.get("dirty") for t in S.items) and not a.sync_at: a.sync_at = time.monotonic() + 4   # (changed while it ran)
        a.refresh()
        if a.visible and a.stack and isinstance(a.stack[0], List): a.redraw(RD_FAST)
        done({"ok": True, "net": -1}.get(status, False))

    def step(resp):
        try: q = g.send(resp)
        except StopIteration as e: finish(e.value); return
        a.https(q["url"], step, method=q["method"], headers=q.get("headers"), body=q.get("body"), auth="caldav",
                want=q.get("want"), timeout=40)
    step(None)


# ---- its settings: the server and the login (rows on Calendar's page in Apps: settings.py) -----------------------------
def set_server(a, url):
    url = url.strip()
    os.makedirs(a.data, exist_ok=True)
    with open(conf_path(a), "w") as f: f.write("# the CalDAV collection the To-do syncs with (its Settings)\n%s\n" % url)
    info = a.secret_info("caldav")
    if url and info.get("machine"): a.secret_set("caldav", host_of(url), info.get("login", ""))   # (the login follows the host)
    a.logm("todo: the server is now %s" % url)
    a.sync_only("todo")


def set_user(a, user):
    a.secret_set("caldav", host_of(sync_url(a)), user.strip())
    a.sync_only("todo")


def set_pass(a, pw):
    if not pw: return
    a.secret_set("caldav", host_of(sync_url(a)), a.secret_info("caldav").get("login", ""), pw)
    a.sync_only("todo")


class Field(Screen):
    """One setting typed: its title, a hint, a line to type in (as typed: no corrections), Done."""
    name = "todo_field"

    def __init__(self, app, title, hint, text, done):
        Screen.__init__(self, app)
        self.title, self.hint, self.text0, self.done = title, hint, text, done

    def enter(self):
        _eds[0] += 1
        self.ed, self.app.text = "field-%d" % _eds[0], self.text0

    def draw(self, d):
        d.clear(WHITE)
        d.header(self.title, "Done", HOT_DONE)
        y = d.text_wrap(SANS, 10, MARGIN, HEADER_H + 24, DW - 2 * MARGIN, 0, 0, LEFT, DARK, self.hint) + 24
        d.round_frame(MARGIN - 10, y - 10, DW - 2 * MARGIN + 20, 2 * self.app.line_h(SANS, 12) + 24, 14, 2.5, BLACK)
        d.editor(self.ed, MARGIN, DW - 2 * MARGIN, 12, y, y + 2 * self.app.line_h(SANS, 12), y + 2 * self.app.line_h(SANS, 12),
                 kb=True, text=self.text0, page_keys=0, plain=1, single=1)

    def finish(self, text):
        a = self.app
        a.pop()
        if text.strip() != self.text0.strip() or self.title == "Password": self.done(a, text.strip())

    def event(self, e):
        if e.type == "enter": self.finish((e.text or "").replace("\n", "")); return
        if e.type == "tap" and e.hot == HOT_DONE: self.finish(self.app.text or ""); return
        if e.type == "tap" and e.hot == HOT_BACK: self.app.pop()
