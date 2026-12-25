"""
views.py — Calendar's Day, Week and Month, and an event's details.

Week: today and the next four days (‹ › move five). All-day events, and timed ones of 24 h or more, are bars across the
top in lanes ("+N more" opens that day); timed ones are boxes by their times, side by side where they overlap, the
hours fitted to what is shown (7 AM – 10 PM at least); one running past midnight goes on in the next column. Day: one
day, every all-day item listed. Month: five weeks from the current one, bars across the days, timed ones as their
titles on their start day, "+N" when a day has more; a tap on a day opens its week. A hold on Week's or Day's grid:
a new event at that half hour (on a day's head or all-day band: all day).
"""
import time

import slate
from feeds import EXTRA_CAL, day_start
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, PALE, RD_FAST, RD_QUIET,
                   RIGHT, SANS, SEMI, WHITE, Screen)

V_TODO, V_WEEK, V_MONTH, V_DAY = 0, 1, 2, 3   # indices into VIEWS (persisted in data/view)
VIEWS = ("list", "week", "month", "day")
TAB_VIEW = (V_TODO, V_DAY, V_WEEK, V_MONTH)   # the tabs, left to right
TAB_NAME = ("To-do", "Day", "Week", "Month")
WINDOW_DAYS, ROLL_ROWS, WEEK_DAYS = 28, 5, 5

TAB_Y, TAB_H = HEADER_H + 8, 44.0
PERIOD_Y, PERIOD_H = TAB_Y + TAB_H + 8, 48.0
HOT_ADD, HOT_TAB0, HOT_PERIOD_PREV, HOT_PERIOD_NEXT, HOT_TODAY, HOT_EV0, HOT_DAY0, HOT_MORE0 = 2, 10, 20, 21, 22, 100, 9100, 9200
MONTH_GX, MONTH_CW = MARGIN, (DW - 2 * MARGIN) / 7
WDAY_Y, WDAY_H = PERIOD_Y + PERIOD_H + 2, 28.0
MONTH_Y = WDAY_Y + WDAY_H
CAL_B = DH - 48   # (the views end over the front buttons' marks)
CHIP_PT, LANE_H = 8.0, 24.0
GUTTER = 54.0
WEEK_GX = MARGIN + GUTTER
WHEAD_H, WLANE_H, WLANES, DLANES = 54.0, 26.0, 3, 5
WD = ("Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat")


def lt(t): return time.localtime(t)
def wday(t): return (lt(t).tm_wday + 1) % 7   # Sunday 0, as C's tm_wday
def fmt(f, t): return time.strftime(f, lt(t))


def fmt_time(t):   # 8:00 AM
    b = fmt("%I:%M %p", t)
    return b[1:] if b[0] == "0" else b


def strip0(s):   # "Oct 05" → "Oct 5" (the last number)
    p = s.rfind(" ")
    if p >= 0 and s[p + 1:p + 2] == "0" and s[p + 2:p + 3].isdigit(): return s[:p + 1] + s[p + 2:]
    return s


def short_time(t):   # "8a", "10:30a", "12p"
    tm = lt(t)
    h = tm.tm_hour % 12 or 12
    return ("%d:%02d%s" if tm.tm_min else "%d%.0s%s") % (h, tm.tm_min, "a" if tm.tm_hour < 12 else "p")


def one_line(s): return (s or "").replace("\n", " ").replace("\t", " ")
def is_long(e): return e.allday or e.end - e.start >= 24 * 3600
def week_start(t): d = day_start(t); return day_start(d, -wday(d))   # the Sunday of t's week


def day_index(t, day0):   # days from today (local), for a time
    a, b = lt(day0), lt(t)
    import datetime
    return (datetime.date(b.tm_year, b.tm_mon, b.tm_mday) - datetime.date(a.tm_year, a.tm_mon, a.tm_mday)).days


def cal_mark(d, cx, cy, cal, g):   # tells the calendars apart
    k = cal % 4
    if k == 0: d.disc(cx, cy, 8, g)
    elif k == 1: d.ring(cx, cy, 6.5, 3, g)
    elif k == 2: d.round_rect(cx - 7, cy - 7, 14, 14, 2, g)
    else: d.round_frame(cx - 7, cy - 7, 14, 14, 2, 3, g)


def draw_tabs(d, a, sel, hot0):
    """Calendar's tabs (To-do · Day · Week · Month), SEL chosen; tab N's hot is HOT0 + N."""
    n = len(TAB_NAME)
    tw, pt = (DW - 2 * MARGIN - 12 * (n - 1)) / n, 10.0
    for nm in TAB_NAME:
        while pt > 8 and a.text_w(SEMI, pt, nm) > tw - 32: pt -= 0.5   # (smaller, all alike)
    for i, nm in enumerate(TAB_NAME):
        x = MARGIN + i * (tw + 12)
        if i == sel: d.round_rect(x, TAB_Y, tw, TAB_H, TAB_H / 2, BLACK)
        else: d.round_frame(x, TAB_Y, tw, TAB_H, TAB_H / 2, 2.5, BLACK)
        d.text_box(SEMI, pt, x, TAB_Y, tw, TAB_H, CENTRE, WHITE if i == sel else BLACK, nm)
        d.hot(hot0 + i, x, TAB_Y, tw, TAB_H, TAB_H / 2)


def day_col(ds, nd, t):   # which of the nd days t falls on, clamped
    c = 0
    while c < nd - 1 and t >= ds[c + 1]: c += 1
    return c


class Cal(Screen):
    """Day, Week or Month (app.view), on the day app.anchor."""
    name, moves, ticks, sync_arrows = "calendar", True, True, True

    def enter(self):
        self.hold = None       # a hold on the grid: (x, y, w, h, t, allday), outlined until the finger lifts
        self.wk = None
        self.fresh = True      # (read at its first draw: opened by name on another tab, this screen never draws)

    def open(self):
        a = self.app
        self.fresh = False
        a.view_load()
        a.F.read()
        a.cal_load()
        a.sync_state(False, a.arrows())
        if not a.preview and a.F.cals and (not a.F.have_cache() or time.time() - a.F.synced_at() > 3600):
            a.after_frame(lambda: a.sync_only("feeds"))

    def resume(self):
        if self.app.stale_cal and not self.fresh: self.app.cal_load()

    # ---- the period's title with ‹ › and, away from today, a Today button ----
    def chevron(self, d, id, x, y, w, h, dirn):
        d.round_frame(x, y, w, h, h / 2, 2.5, BLACK)
        cx, cy = x + w / 2 + (-2 if dirn < 0 else 2), y + h / 2
        d.line(cx + 6 * dirn * -1, cy - 11, cx + 6 * dirn, cy, 4, BLACK)
        d.line(cx + 6 * dirn, cy, cx + 6 * dirn * -1, cy + 11, 4, BLACK)
        d.hot(id, x, y, w, h, h / 2)

    def period_title(self, d, title, show_today):
        bh, bw = 46.0, 64.0
        by = PERIOD_Y + (PERIOD_H - bh) / 2
        nx = DW - MARGIN - bw
        px = nx - 12 - bw
        self.chevron(d, HOT_PERIOD_PREV, px, by, bw, bh, -1)
        self.chevron(d, HOT_PERIOD_NEXT, nx, by, bw, bh, 1)
        right = px - 14
        if show_today:
            tw = self.app.text_w(SEMI, 10, "Today") + 40
            d.small_button(HOT_TODAY, px - 14 - tw, by, tw, bh, "Today", 0)
            right = px - 28 - tw
        d.text_box(BOLD, 14, MARGIN, PERIOD_Y, right - MARGIN, PERIOD_H, LEFT, BLACK, title)

    # ---- bars: all-day events and timed ones of 24 h or more, across the days of a row, in lanes ----
    def bars_for_row(self, ds, nd, lanes, hidden, used):
        evs, b = self.app.evs, []
        for i, e in enumerate(evs):
            if len(b) >= 64: break
            if not is_long(e) or e.end <= ds[0] or e.start >= ds[nd]: continue
            b.append([i, day_col(ds, nd, e.start), day_col(ds, nd, e.end - 1), -1, e.start < ds[0], e.end > ds[nd]])
        for i in range(1, len(b)):   # earlier first, then longer first: long bars get the top lanes
            k = i
            while k > 0:
                x, y = b[k - 1], b[k]
                if x[1] < y[1] or (x[1] == y[1] and x[2] - x[1] >= y[2] - y[1]): break
                b[k - 1], b[k] = y, x
                k -= 1
        for bar in b:
            for l in range(lanes):
                if bar[3] >= 0: break
                if any(used[l][c] for c in range(bar[1], bar[2] + 1)): continue
                bar[3] = l
                for c in range(bar[1], bar[2] + 1): used[l][c] = 1
            if bar[3] < 0:
                for c in range(bar[1], bar[2] + 1): hidden[c] += 1
        return b

    def draw_bar(self, d, bar, gx, cw, y, h, pt, tappable):
        i, c0, c1, lane, cut0, cut1 = bar
        e = self.app.evs[i]
        x0, x1 = gx + c0 * cw + (0 if cut0 else 3), gx + (c1 + 1) * cw - (0 if cut1 else 3)
        d.round_rect(x0, y, x1 - x0, h, 6, BLACK)
        if cut0: d.fill_rect(x0, y, 8, h, BLACK)   # continues from the week before: a square end
        if cut1: d.fill_rect(x1 - 8, y, 8, h, BLACK)
        tm = short_time(e.start) if not e.allday and not cut0 else ""
        d.text_box(SEMI, pt, x0 + 7, y, x1 - x0 - 12, h, LEFT, WHITE, "%s%s%s" % (tm, " " if tm else "", one_line(e.title)))
        if tappable: d.hot(HOT_EV0 + i, x0, y, x1 - x0, h, 6)

    # ---- month: five weeks from the anchor's ----
    def grid_start(self): return week_start(self.app.anchor)

    def draw_month(self, d):
        a = self.app
        evs, today, rows = a.evs, day_start(time.time()), ROLL_ROWS
        g0 = self.grid_start()
        self.period_title(d, "%s – %s" % (strip0(fmt("%b %d", g0)), strip0(fmt("%b %d", day_start(g0, 7 * rows - 1)))),
                          week_start(today) != g0)
        for c in range(7): d.text_box(SEMI, 9, MONTH_GX + c * MONTH_CW, WDAY_Y, MONTH_CW, WDAY_H, CENTRE, DARK, WD[c])
        rh, cw = (CAL_B - MONTH_Y) / rows, MONTH_CW
        lanes = min(max(int((rh - 34) / LANE_H), 1), 6)
        for r in range(rows):
            y = MONTH_Y + r * rh
            ds = [day_start(g0, r * 7 + c) for c in range(8)]
            for c in range(7):   # the days: past ones on pale grey
                x = MONTH_GX + c * cw
                if ds[c] < today: d.fill_rect(x, y, cw, rh, PALE)
                d.hot_plain(HOT_DAY0 + r * 7 + c, x, y, cw, rh)
            d.hline(MONTH_GX, DW - MARGIN, y, 1.5, LIGHT)
            for c in range(1, 7): d.fill_rect(MONTH_GX + c * cw - 0.75, y, 1.5, rh, LIGHT)
            used, hidden = [[0] * 7 for _ in range(6)], [0] * 7   # all-day bars, then timed events in the free lanes of their start day
            bars = self.bars_for_row(ds, 7, lanes, hidden, used)
            for c in range(7):
                l = 0
                for e in evs:
                    if is_long(e) or e.start < ds[c] or e.start >= ds[c + 1]: continue
                    while l < lanes and used[l][c]: l += 1
                    if l >= lanes: hidden[c] += 1; continue
                    used[l][c] = 2
                    d.text_box(SEMI, CHIP_PT, MONTH_GX + c * cw + 5, y + 32 + l * LANE_H, cw - 8, LANE_H - 2, LEFT, BLACK, one_line(e.title))
                    l += 1
            for bar in bars:
                if bar[3] >= 0: self.draw_bar(d, bar, MONTH_GX, cw, y + 32 + bar[3] * LANE_H + 1, LANE_H - 4, CHIP_PT, False)
            for c in range(7):   # the date numbers (today in a black pill) and "+N"
                x, tm = MONTH_GX + c * cw, lt(ds[c])
                n = "%d" % tm.tm_mday
                out = ds[c] < today
                first = tm.tm_mday == 1 and ds[c] != today   # "Nov 1": a month begins
                if first: n = fmt("%b 1", ds[c])
                if ds[c] == today:
                    d.round_rect(x + 4, y + 3, 44, 28, 14, BLACK)
                    d.text_box(SEMI, 10, x + 4, y + 2, 44, 30, CENTRE, WHITE, n)
                elif first: d.text_box(BOLD, 10, x + 6, y + 2, cw - 10, 30, LEFT, BLACK, n)
                else: d.text_box(SEMI, 10, x + 4, y + 2, 44, 30, CENTRE, GRAY if out else BLACK, n)
                if hidden[c]: d.text_box(SEMI, 9, x + 48, y + 2, cw - 52, 30, RIGHT, DARK, "+%d" % hidden[c])
        d.hline(MONTH_GX, DW - MARGIN, MONTH_Y + rows * rh, 1.5, LIGHT)

    # ---- Week (its days side by side) or Day (one, all its all-day items listed: no day head) ----
    def draw_days(self, d, day):
        a = self.app
        evs, now = a.evs, time.time()
        w0, today = day_start(a.anchor), day_start(now)
        nd, lanes = (1, DLANES) if day else (WEEK_DAYS, WLANES)
        ds = [day_start(w0, c) for c in range(nd + 1)]
        t0, t6 = lt(ds[0]), lt(ds[nd - 1])
        if day: title = strip0(fmt("%A, %B %d", ds[0]))
        elif t0.tm_mon == t6.tm_mon: title = "%s – %d, %d" % (strip0(fmt("%b %d", ds[0])), t6.tm_mday, t6.tm_year)
        else: title = "%s – %s" % (strip0(fmt("%b %d", ds[0])), strip0(fmt("%b %d", ds[nd - 1])))
        self.period_title(d, title, w0 != today)
        hy, cw = PERIOD_Y + PERIOD_H + 4, (DW - MARGIN - WEEK_GX) / nd
        for c in range(nd if not day else 0):   # day heads: weekday over the date (today: in a black pill)
            x, is_today = WEEK_GX + c * cw, ds[c] == today
            if is_today: d.round_rect(x + 6, hy + 2, cw - 12, WHEAD_H - 6, 14, BLACK)
            d.text_box(SEMI, 8.5, x, hy + 4, cw, 26, CENTRE, WHITE if is_today else DARK, WD[wday(ds[c])])
            d.text_box(SEMI, 12, x, hy + 28, cw, 30, CENTRE, WHITE if is_today else BLACK, "%d" % lt(ds[c]).tm_mday)
        y = hy + (0 if day else WHEAD_H + 4)
        used, hidden = [[0] * 7 for _ in range(DLANES)], [0] * 7   # all-day bars
        bars = self.bars_for_row(ds, nd, lanes, hidden, used)
        nl = max([b[3] + 1 for b in bars] + [0])
        if any(hidden[c] > 0 for c in range(nd)): nl = lanes + 1
        for b in bars:
            if b[3] >= 0: self.draw_bar(d, b, WEEK_GX, cw, y + b[3] * WLANE_H, WLANE_H - 4, CHIP_PT, True)
        for c in range(nd):
            if hidden[c]:   # (Week: tap for the day)
                my = y + lanes * WLANE_H
                d.text_box(SEMI, 8, WEEK_GX + c * cw, my, cw, WLANE_H - 4, CENTRE, DARK, "+%d more" % hidden[c])
                if not day: d.hot(HOT_MORE0 + c, WEEK_GX + c * cw + 3, my - 2, cw - 6, WLANE_H, 8)
        if nl: y += nl * WLANE_H + 4
        # timed events: pieces per day (one running past midnight goes on in the next column)
        sg, h0, h1 = [], 7.0, 22.0
        for i, e in enumerate(evs):
            if is_long(e): continue
            end = e.end if e.end > e.start else e.start + 30 * 60
            for c in range(nd):
                if len(sg) >= 96: break
                if end <= ds[c] or e.start >= ds[c + 1]: continue
                s = {"ev": i, "col": 0, "ncol": 1, "s": max(e.start, ds[c]), "e": min(end, ds[c + 1]), "cut0": e.start < ds[c], "cut1": end > ds[c + 1]}
                hs, he = (s["s"] - ds[c]) / 3600.0, (s["e"] - ds[c]) / 3600.0
                if not s["cut0"] and hs < h0: h0 = float(int(hs))
                if not s["cut1"] and he > h1: h1 = float(int(he + 0.999))
                sg.append(s)
        h0, h1 = max(h0, 0.0), min(h1, 24.0)
        gy, gb = y + 6, CAL_B
        ph = (gb - gy) / (h1 - h0)
        self.wk = {"nd": nd, "ds": ds, "hy": hy, "gy": gy, "gb": gb, "h0": h0, "ph": ph, "cw": cw}
        step = 1 if ph >= 25 else 2   # hour lines and labels
        for h in range(int(h0), int(h1) + 1):
            ly = gy + (h - h0) * ph
            d.hline(WEEK_GX, DW - MARGIN, ly, 1, LIGHT)
            if (h - int(h0)) % step or h == int(h1): continue
            d.text_box(SANS, 8, MARGIN - 4, ly - 1, GUTTER - 6, 26, RIGHT, DARK, "%d%s" % (h % 12 or 12, "a" if h < 12 or h == 24 else "p"))
        for c in range(nd + 1): d.fill_rect(WEEK_GX + c * cw - 0.75, gy, 1.5, gb - gy, LIGHT)
        for c in range(nd):   # side by side where they overlap: columns within each cluster of overlapping pieces
            idx = [s for s in sg if ds[c] <= s["s"] < ds[c + 1]]
            for i in range(1, len(idx)):   # by start (insertion sort: equal starts keep their order)
                k = i
                while k > 0 and idx[k - 1]["s"] > idx[k]["s"]: idx[k - 1], idx[k] = idx[k], idx[k - 1]; k -= 1
            start = 0
            while start < len(idx):
                cend, colend, ncol, k = idx[start]["e"], [0] * 8, 0, start
                while k < len(idx) and (k == start or idx[k]["s"] < cend):
                    s, col = idx[k], 0
                    while col < ncol and colend[col] > s["s"]: col += 1
                    if col >= 8: col = 7
                    if col == ncol and ncol < 8: ncol += 1
                    colend[col] = s["e"]
                    s["col"] = col
                    if s["e"] > cend: cend = s["e"]
                    k += 1
                for m in range(start, k): idx[m]["ncol"] = ncol
                start = k
        lh = a.line_h(SEMI, 7.6) * 0.90
        for idx_s, s in enumerate(sg):
            e = evs[s["ev"]]
            c = day_col(ds, nd, s["s"])
            sw = cw / s["ncol"]
            x, w = WEEK_GX + c * cw + s["col"] * sw + 2, sw - 4
            y0, y1 = gy + ((s["s"] - ds[c]) / 3600.0 - h0) * ph, gy + ((s["e"] - ds[c]) / 3600.0 - h0) * ph
            if y1 - y0 < 22:
                nxt_y = gb
                for s2 in sg:
                    if s2 is not s and day_col(ds, nd, s2["s"]) == c and s2["col"] == s["col"] and s2["s"] >= s["e"]:
                        ny2 = gy + ((s2["s"] - ds[c]) / 3600.0 - h0) * ph
                        if ny2 < nxt_y: nxt_y = ny2
                y1 = min(y0 + 22, max(y0 + 18, nxt_y - 1.0))
            if s["cut0"]: y0 -= 12   # continues from the day before: the edge runs off the grid
            if s["cut1"]: y1 += 12
            vy0, vy1 = max(y0, gy), min(y1, gb)
            if vy1 <= gy or vy0 >= gb: continue
            with d.clip(WEEK_GX, gy, DW - MARGIN - WEEK_GX, gb - gy):
                d.round_rect(x, y0, w, y1 - y0, 6, WHITE)
                d.round_frame(x, y0, w, y1 - y0, 6, 2.2, BLACK)
                d.fill_rect(x, y0 + 3, 4.5, max(4.0, y1 - y0 - 6), BLACK)
            ti = one_line(e.title)
            bh = vy1 - vy0
            lines = max(int((bh - 4) / lh), 1)
            show_time = not s["cut0"] and lines >= 3
            if day and not s["cut0"] and not show_time: ti = "%s %s" % (short_time(e.start), ti)   # Day: wide enough for "2p Massage"
            if lines == 1:
                d.text_box(SEMI, 7.4, x + 8, vy0, max(12.0, w - 11), bh, LEFT, BLACK, ti)
            else:
                ty = vy0 + 3.0
                ty = d.text_wrap(SEMI, 7.6, x + 8, ty, max(12.0, w - 11), lines - 1 if show_time else lines, lh, LEFT, BLACK, ti)
                if show_time: d.text_box(SANS, 7.5, x + 8, ty, max(12.0, w - 11), lh, LEFT, DARK, short_time(e.start))
            d.hot(HOT_EV0 + s["ev"], x, vy0, w, vy1 - vy0, 6)
        if ds[0] <= now < ds[nd]:   # now
            c = day_col(ds, nd, now)
            ny = gy + ((now - ds[c]) / 3600.0 - h0) * ph
            if gy <= ny <= gb:
                x = WEEK_GX + c * cw
                d.line(x + 4, ny, x + cw - 2, ny, 3, BLACK)
                d.disc(x + 5, ny, 6, BLACK)
        if self.hold:   # (a hold's slot, outlined until the finger lifts)
            fx, fy, fw, fh = self.hold[:4]
            d.round_frame(fx + 2, fy + 1, fw - 4, fh - 2, 6, 3, BLACK)

    def draw(self, d):
        a = self.app
        if self.fresh: self.open()
        d.clear(WHITE)
        F = a.F
        ready = F.have_cache() or not F.cals
        d.header_n("Calendar", [("+", HOT_ADD)] if ready else [])
        if F.cals and not F.have_cache():
            d.text_box(SEMI, 15, MARGIN, 230, DW - 2 * MARGIN, 56, CENTRE, BLACK, "Downloading…" if F.syncing else "No data yet")
            d.text_wrap(SANS, 11, MARGIN + 40, 300, DW - 2 * MARGIN - 80, 0, 0, CENTRE, DARK,
                        "Fetching your calendars." if F.syncing else "Tap the sync arrows to download your calendars (needs Wi-Fi).")
            return
        draw_tabs(d, a, TAB_VIEW.index(a.view), HOT_TAB0)
        if a.view == V_MONTH: self.draw_month(d)
        else: self.draw_days(d, a.view == V_DAY)
        d.dock_pages(0, 0)   # (the front buttons' marks: a period back, a period on)

    # ---- events ----
    def week_hold(self, x, y):
        wk = self.wk
        if not wk: return
        cw = wk["cw"]
        c = int((x - WEEK_GX) / cw)
        if x < WEEK_GX or c < 0 or c >= wk["nd"] or y < wk["hy"] or y >= wk["gb"]: return
        if y < wk["gy"]:   # the day's head or its all-day band
            t, allday, fy, fh = wk["ds"][c], 1, wk["hy"], wk["gy"] - wk["hy"]
        else:
            m = min(int((wk["h0"] + (y - wk["gy"]) / wk["ph"]) * 2) * 30, 23 * 60 + 30)
            tm = lt(wk["ds"][c])
            t, allday = int(time.mktime((tm.tm_year, tm.tm_mon, tm.tm_mday, m // 60, m % 60, 0, 0, 0, -1))), 0
            fy, fh = wk["gy"] + (m / 60.0 - wk["h0"]) * wk["ph"], wk["ph"] / 2
        fx = WEEK_GX + c * cw
        self.hold = (fx, fy, cw, fh, t, allday)
        self.app.redraw(RD_QUIET)
        self.app.update(fx, fy - 2, cw, fh + 4, "DU")

    def move_period(self, n):
        a = self.app
        if a.view == V_WEEK: a.anchor = day_start(a.anchor, WEEK_DAYS * n)
        elif a.view == V_DAY: a.anchor = day_start(a.anchor, n)
        else: a.anchor = day_start(self.grid_start(), 7 * (ROLL_ROWS - 1) * n)   # (a week overlaps)
        a.ensure_loaded()
        a.redraw(RD_FAST)

    def add_day(self):   # the + starts from today when it is shown, else from the first day shown
        vf, vt = self.app.view_range()
        today = day_start(time.time())
        return today if vf <= today < vt else vf

    def event(self, e):
        a = self.app
        ready = a.F.have_cache() or not a.F.cals
        if e.type == "swipe":
            if ready: self.move_period(1 if e.dir in ("u", "l") else -1)
            return
        if e.type == "key":
            if ready: self.move_period(-1 if e.key == "pageup" else 1)
            return
        if e.type == "hold":
            if ready and a.view in (V_WEEK, V_DAY) and e.hot < 0: self.week_hold(e.x0, e.y0)
            return
        if e.type == "up" and self.hold:
            t, allday = self.hold[4], self.hold[5]
            self.hold = None
            a.new_event_at(t, allday)
            return
        if e.type != "tap": return
        h = e.hot
        if h == HOT_BACK: a.close(); return
        if HOT_TAB0 <= h < HOT_TAB0 + len(TAB_VIEW):
            a.show_view(TAB_VIEW[h - HOT_TAB0])
            return
        if h in (HOT_PERIOD_PREV, HOT_PERIOD_NEXT): self.move_period(-1 if h == HOT_PERIOD_PREV else 1); return
        if h == HOT_TODAY:
            a.anchor = day_start(time.time())
            a.ensure_loaded()
            a.redraw(RD_FAST)
            return
        if self.wk and HOT_MORE0 <= h < HOT_MORE0 + self.wk["nd"]:   # Week's "+N more": that day
            a.anchor = self.wk["ds"][h - HOT_MORE0]
            a.view = V_DAY
            a.view_save()
            a.ensure_loaded()
            a.redraw(RD_FAST)
            return
        if HOT_DAY0 <= h < HOT_DAY0 + 42:   # a day in the month: its week
            a.anchor = day_start(self.grid_start(), h - HOT_DAY0)
            a.view = V_WEEK
            a.ensure_loaded()
            a.redraw(RD_FAST)
            return
        if h == HOT_ADD and ready: a.new_event(self.add_day()); return
        if HOT_EV0 <= h < HOT_EV0 + len(a.evs): a.push(EventView, a.evs[h - HOT_EV0])

    def tick(self):
        a = self.app
        if not self.fresh and day_start(time.time()) != a.day0:   # past midnight: "today" moves on
            if a.anchor == a.day0: a.anchor = day_start(time.time())
            a.cal_load()
            a.redraw(RD_FAST)


# ---- the details of one event -----------------------------------------------------------------------------------------
class EventView(Screen):
    name = "calendar_event"

    def __init__(self, app, e):
        Screen.__init__(self, app)
        self.e = e

    def draw(self, d):
        a, e = self.app, self.e
        d.clear(WHITE)
        d.header("Event", "Edit" if a.can_edit(e) else None, 1)
        x, w = MARGIN, DW - 2 * MARGIN
        y = d.text_wrap(BOLD, 19, x, HEADER_H + 34, w, 3, 0, LEFT, BLACK, e.title) + 26
        d0, d1 = day_index(e.start, a.day0), day_index(e.end - 1 if e.allday else e.end, a.day0)
        top = strip0(fmt("%A, %B %d", e.start))
        if e.allday:
            if d1 > d0:
                top = "%s – %s" % (strip0(fmt("%a, %b %d", e.start)), strip0(fmt("%a, %b %d", e.end - 1)))
                sub = "All day · %d days" % (d1 - d0 + 1)
            else: sub = "All day"
        else:
            t1, t2, mins = fmt_time(e.start), fmt_time(e.end), (e.end - e.start) // 60
            dur = " · %d h" % (mins // 60) if mins >= 60 and mins % 60 == 0 else " · %d h %d min" % (mins // 60, mins % 60) if mins >= 60 \
                else " · %d min" % mins if mins > 0 else ""
            if e.end <= e.start: sub = t1
            elif d1 == d0: sub = "%s – %s%s" % (t1, t2, dur)
            else: sub = "%s – %s %s%s" % (t1, fmt("%a", e.end), t2, dur)
        d.text(SEMI, 12, x, y, BLACK, top)
        y += a.line_h(SEMI, 12) + 4
        d.text(SANS, 12, x, y, BLACK, sub)
        y += a.line_h(SANS, 12) + 26
        cal_mark(d, x + 8, y + a.line_h(SANS, 11) / 2 + 2, e.cal, BLACK)
        d.text(SANS, 11, x + 30, y, DARK, a.F.name(e.cal))
        y += a.line_h(SANS, 11) + 22
        if e.loc:
            d.hline(x, x + w, y, 1.5, LIGHT)
            y += 18
            d.text(SANS, 9, x, y, DARK, "Location")
            y += a.line_h(SANS, 9) + 4
            y = d.text_wrap(SANS, 12, x, y, w, 3, 0, LEFT, BLACK, e.loc) + 22
        if e.desc:
            d.hline(x, x + w, y, 1.5, LIGHT)
            y += 18
            d.text(SANS, 9, x, y, DARK, "Notes")
            y += a.line_h(SANS, 9) + 4
            maxl = int((DH - 40 - y) / a.line_h(SANS, 11))
            if maxl > 0: d.text_wrap(SANS, 11, x, y, w, maxl, 0, LEFT, BLACK, e.desc)

    def event(self, e):
        a = self.app
        if e.type == "tap" and e.hot == HOT_BACK: a.pop()
        elif e.type == "tap" and e.hot == 1 and a.can_edit(self.e): a.edit_event(self.e)
