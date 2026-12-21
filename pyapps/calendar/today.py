"""
today.py — Today: the sleep screen's face (App(sleep=Face): drawn once
as the Kindle goes to sleep and at its wakes) and the same page in the app's window (calendar:today; a swipe up
closes it).

The top: the day, and the date on the right (no time: it doesn't tick while asleep). Two columns:
  NEXT 24 HOURS  from the start of this hour to the same hour tomorrow. All-day events, all of them, in a band on top
                 ("Tomorrow" on tomorrow's); 10 PM – 7 AM a black "Sleep" block, an hour of it a fifth of an awake
                 hour's height, except an hour a timed event falls in. Events are boxes on their times (side by side
                 when they overlap), ended ones grey; a black line is now. Today's starred to-dos: cards stacked up
                 from the top of the Sleep block in the hours' free space, or one card "TODO  title · title…  ×N".
  DO TODAY       the open ASAP to-dos in the list's order: a square (a star if it's one of today's), the title and
                 its due label, as fit.
The look: a HUD. A frame with cut corners (the battery on its bottom edge), the day in capitals
over a rule that ends in hatching, centred headings between bracketed rules, 24-hour times in mono.
"""
import math
import time

from feeds import EXTRA_CAL, day_start, noon_of
from slate import BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, LEFT, LIGHT, MONO, MONO_BOLD, RIGHT, SANS, SEMI, WHITE, Screen

FR, FR_T = 8.0, 3.0
L, R = 24.0, DW - 24.0
TOP_Y, TOP_H = 14.0, 58.0
RULE_Y = TOP_Y + TOP_H + 2
COLS_Y, HEAD_H = RULE_Y + 12, 30.0
GAP = 24.0
CAL_W = (R - L - GAP) * 0.56
TD_X = L + CAL_W + GAP
TD_W = R - TD_X
BOTTOM = DH - 26
GUTTER, HOUR_PT = 50.0, 8.5
SLEEP_FROM, SLEEP_TO, SLEEP_W = 22, 7, 0.2
ALLDAY_H, EV_PT = 34.0, 8.3
CARD_H, CARD_GAP = 36.0, 5.0
TITLE_PT, ITEM_GAP, ITEM_LINES, TD_IND = 10.2, 10.0, 3, 34.0


def hm(t): return time.strftime("%H:%M", time.localtime(t))
def hour_label(t): return "%02d" % time.localtime(t).tm_hour


def star_icon(d, cx, cy, r, filled, g):
    p = []
    for k in range(10):
        a, rr = -math.pi / 2 + k * math.pi / 5, r * 0.45 if k % 2 else r
        p += [cx + math.cos(a) * rr, cy + math.sin(a) * rr]
    if filled: d.polygon(p, g); return
    for k in range(10): d.line(p[2 * k], p[2 * k + 1], p[(2 * k + 2) % 20], p[(2 * k + 3) % 20], r * 0.16, g)


def cut_box(d, x, y, w, h, c, g):   # a box with its top-right and bottom-left corners cut by C
    d.polygon([x, y, x + w - c, y, x + w, y + c, x + w, y + h, x + c, y + h, x, y + h - c], g)


def cut_frame(d, x, y, w, h, c, t, ink, fill):   # its outline: the box in INK, then the inside in FILL
    cut_box(d, x, y, w, h, c, ink)
    cut_box(d, x + t, y + t, w - 2 * t, h - 2 * t, max(0, c - t * 0.6), fill)


def hatch(d, x, y, w, h, step, t, g):   # diagonal hatching in a rect
    with d.clip(x, y, w, h):
        k = -h
        while k < w:
            d.line(x + k, y + h, x + k + h, y, t, g)
            k += step


def tasks_of(a):
    """The To-do's open items as Today shows them: title, label ("Due today", "Overdue 2 days", else its tag),
    urgent, do_today, star (today's)."""
    td, out = time.strftime("%Y-%m-%d"), []
    for t in a.feed["tasks"][:60]:
        label, urgent = t.get("tag", ""), bool(t.get("urgent"))
        due = t.get("due", "")
        if due and noon_of(due):
            n = int(round((noon_of(due) - noon_of(td)) / 86400.0))
            label = "Due today" if not n else "%s %d day%s" % ("Overdue" if n < 0 else "Due", abs(n), "" if abs(n) == 1 else "s")
            urgent = urgent or n <= 0
        out.append({"title": t.get("title") or "Untitled", "label": label, "urgent": urgent, "do_today": bool(t.get("do_today")),
                    "star": t.get("star_day", "") == td})
    return out


class Today:
    """The page, drawn into D for app A (SLEEP: as the sleep screen, with no "swipe up to close")."""

    def __init__(self, a):
        self.a = a
        now = time.time()
        tm = time.localtime(now)
        self.t0 = int(time.mktime((tm.tm_year, tm.tm_mon, tm.tm_mday, tm.tm_hour, 0, 0, 0, 0, -1)))
        self.t1 = self.t0 + 24 * 3600
        a.F.read()
        if not a.store or not a.st().stamp_seen: a.load()
        self.evs = [e for e in a.F.events(day_start(now), self.t1, (), titles_only=True)]
        self.tds = tasks_of(a)
        self.ht, self.hy, self.hsleep = [0] * 25, [0.0] * 25, [False] * 24

    def shown(self, e): return e.cal != EXTRA_CAL
    def timed(self, e): return self.shown(e) and not e.allday and e.end > self.t0 and e.start < self.t1

    def y_of(self, t):
        if t <= self.t0: return self.hy[0]
        if t >= self.t1: return self.hy[24]
        i = min(int((t - self.t0) // 3600), 23)
        return self.hy[i] + (self.hy[i + 1] - self.hy[i]) * float(t - self.ht[i]) / float(self.ht[i + 1] - self.ht[i])

    def hours(self, top, bottom):
        w = 0.0
        for i in range(25): self.ht[i] = self.t0 + i * 3600
        for i in range(24):
            h = time.localtime(self.ht[i]).tm_hour
            asleep = h >= SLEEP_FROM or h < SLEEP_TO
            busy = asleep and any(self.timed(e) and e.start < self.ht[i + 1] and e.end > self.ht[i] for e in self.evs)
            self.hsleep[i] = asleep and not busy
            w += SLEEP_W if self.hsleep[i] else 1
        a = (bottom - top) / w
        self.hy[0] = top
        for i in range(24): self.hy[i + 1] = self.hy[i] + a * (SLEEP_W if self.hsleep[i] else 1)

    def frame(self, d):   # round the screen: cut corners top-left and bottom-right, the battery
        a = self.a
        x, y, w, h, c = FR, FR, DW - 2 * FR, DH - 2 * FR, 26.0
        d.polygon([x + c, y, x + w, y, x + w, y + h - c, x + w - c, y + h, x, y + h, x, y + c], BLACK)
        d.polygon([x + c + 1.2, y + FR_T, x + w - FR_T, y + FR_T, x + w - FR_T, y + h - c - 1.2, x + w - c - 1.2, y + h - FR_T,
                   x + FR_T, y + h - FR_T, x + FR_T, y + c + 1.2], WHITE)
        d.polygon([x, y, x + c - 6, y, x, y + c - 6], BLACK)   # the cut corners, filled in as dark wedges
        d.polygon([x + w, y + h, x + w - c + 6, y + h, x + w, y + h - c + 6], BLACK)
        b = a.battery()
        if b:   # "BATT 87%" on the bottom edge, in a gap of its own
            s = " BATT %d%% " % b[0]
            bw = a.text_w(MONO_BOLD, 7.5, s)
            d.fill_rect(x + w - c - 30 - bw, y + h - 14, bw, 24, WHITE)
            d.text_box(MONO_BOLD, 7.5, x + w - c - 30 - bw, y + h - 14, bw, 24, CENTRE, BLACK, s)

    def top(self, d):   # the day left, the date right
        a = self.a
        tm = time.localtime(time.time())
        wd, date = time.strftime("%A", tm).upper(), time.strftime("%B %d", tm).upper()
        dpt = 17.0
        while dpt > 12 and a.text_w(MONO_BOLD, dpt, date) > (R - L) * 0.45: dpt -= 1
        dw, pt = a.text_w(MONO_BOLD, dpt, date) + 4, 30.0
        while pt > 18 and a.text_w(BOLD, pt, wd) > R - L - dw - 30: pt -= 1
        d.text_box(BOLD, pt, L + 14, TOP_Y, R - L - dw - 14, TOP_H, LEFT, BLACK, wd)
        d.text_box(MONO_BOLD, dpt, R - dw, TOP_Y + 4, dw, TOP_H, RIGHT, DARK, date)
        hx = R - 150   # the rule: a black bar with a cut end, then hatching to the right edge
        d.polygon([L, RULE_Y, hx - 6, RULE_Y, hx - 14, RULE_Y + 8, L, RULE_Y + 8], BLACK)
        hatch(d, hx, RULE_Y, R - hx, 8, 9, 2.4, BLACK)

    def heading(self, d, x, y, w, name):   # centred, between rules that end in small brackets
        tw = self.a.text_w(MONO_BOLD, 8.5, name)
        cy, a, b = y + HEAD_H / 2, x + w / 2 - tw / 2 - 14, x + w / 2 + tw / 2 + 14
        d.text_box(MONO_BOLD, 8.5, x, y, w, HEAD_H, CENTRE, BLACK, name)
        d.hline(x, a, cy, 1.5, GRAY); d.hline(b, x + w, cy, 1.5, GRAY)
        d.fill_rect(x, cy - 6, 2, 12, BLACK); d.fill_rect(x + w - 2, cy - 6, 2, 12, BLACK)
        d.fill_rect(a - 4, cy - 2, 4, 4, BLACK); d.fill_rect(b, cy - 2, 4, 4, BLACK)

    def event_box(self, d, e, x, w, now, next_y=None):
        a = self.a
        lh = a.line_h(SEMI, EV_PT) * 0.90
        y0 = self.y_of(e.start)
        h = max(self.y_of(e.end) - y0, lh + 6)
        if next_y is not None and y0 + h > next_y:
            h = max(lh + 2, next_y - y0)
        if y0 + h > self.hy[24]: y0 = self.hy[24] - h
        past = e.end <= now
        g = GRAY if past else BLACK
        c = min(10, (h - 2) / 3)
        cut_frame(d, x, y0 + 1, w, h - 2, c, 2, LIGHT if past else BLACK, WHITE if past else 0xE4)
        d.fill_rect(x + 2, y0 + 3 + c * 0.4, 5, h - 6 - c * 0.8, LIGHT if past else BLACK)   # (a bar down its left edge)
        tx, tw = x + 12, w - 18
        lines = max(int((h - 8) / lh), 1)
        ta, tb = hm(e.start), hm(e.end)
        nl = a.text_lines(SEMI, EV_PT, tw, e.title)
        if lines >= 2 and nl <= lines - 1:   # the title, then "16:30–18:00"
            n = nl + 1
            ty = y0 + (h - n * lh) / 2
            yb = d.text_wrap(SEMI, EV_PT, tx, ty, tw, n - 1, lh, LEFT, g, e.title)
            d.text(MONO, EV_PT * 0.85, tx, yb, GRAY if past else DARK, a.fit_text("%s–%s" % (ta, tb), MONO, EV_PT * 0.85, tw))
            return
        aw = a.text_w(MONO_BOLD, EV_PT * 0.85, ta) + 8   # one line: "16:30" in mono, then the title
        if lines == 1:
            d.text_box(MONO_BOLD, EV_PT * 0.85, tx, y0, aw, h, LEFT, g, ta)
            d.text_box(SEMI, EV_PT, tx + aw, y0, max(12.0, tw - aw), h, LEFT, g, a.fit_text(e.title, SEMI, EV_PT, max(12.0, tw - aw)))
            return
        n = min(a.text_lines(SEMI, EV_PT, tw - aw, e.title), lines)
        ty = y0 + (h - n * lh) / 2
        d.text_box(MONO_BOLD, EV_PT * 0.85, tx, ty, aw, lh, LEFT, g, ta)
        d.text_wrap(SEMI, EV_PT, tx + aw, ty, tw - aw, lines, lh, LEFT, g, e.title)

    def star_card(self, d, x, y, w, t, more, on_black):   # MORE: "×N"
        a = self.a
        m = "×%d" % more if more > 0 else ""
        mw = a.text_w(MONO_BOLD, EV_PT, m) + 14 if more > 0 else 0
        cut_frame(d, x, y, w, CARD_H, 10, 2, WHITE if on_black else BLACK, WHITE)
        cut_box(d, x + 2, y + 2, 34, CARD_H - 4, 8, BLACK)   # (the star on a black tab)
        star_icon(d, x + 19, y + CARD_H / 2, 11, 1, WHITE)
        d.text_box(SEMI, EV_PT, x + 42, y, w - 50 - mw, CARD_H, LEFT, BLACK, a.fit_text(t[:199], SEMI, EV_PT, w - 50 - mw))
        if more > 0: d.text_box(MONO_BOLD, EV_PT, x + w - 10 - mw, y, mw, CARD_H, RIGHT, DARK, m)

    def stars(self, d, now, ny, bx, bw):
        a = self.a
        st = [t for t in self.tds if t["star"]]
        n = len(st)
        if not n: return
        cur = int((int(now) - self.t0) // 3600)
        cur = min(max(cur, 0), 23)
        sl = cur
        while sl < 24 and not self.hsleep[sl]: sl += 1
        top, bot = ny + 8, self.hy[sl] - 4 if sl < 24 else self.hy[24]
        asleep = sl == cur and self.hsleep[cur]   # (already in the night: under now, on the black)
        if asleep: bot = min(self.hy[24], top + n * (CARD_H + CARD_GAP))
        busy, lh = [], a.line_h(SEMI, EV_PT) * 0.92   # the events' boxes in that band (as event_box sizes them)
        for e in self.evs:
            if len(busy) >= 64: break
            if not self.timed(e): continue
            y0 = self.y_of(e.start)
            h = max(self.y_of(e.end) - y0, lh + 8)
            if y0 + h > self.hy[24]: y0 = self.hy[24] - h
            if y0 + h > top and y0 < bot: busy.append((y0 - CARD_GAP, y0 + h + CARD_GAP))
        slot, y = [], bot   # the slots, from the bottom up: each one as low as it fits
        while len(slot) < n:
            cy, moved = y - CARD_H, True
            while moved:   # (up past any event it would cover)
                moved = False
                for b0, b1 in busy:
                    if cy < b1 and cy + CARD_H > b0: cy, moved = b0 - CARD_H, True
            if cy < top: break
            slot.append(cy)
            y = cy - CARD_GAP
        m = len(slot)
        if m == n:   # all of them fit: top to bottom in the list's order
            for j in range(m): self.star_card(d, bx, slot[m - 1 - j], bw, st[j]["title"], 0, asleep)
        elif m > 0:   # one card nearest Sleep: "TODO" and their titles, cut short, and how many
            self.star_card(d, bx, slot[0], bw, ("TODO  " + " · ".join(t["title"] for t in st))[:599], n, asleep)
        else:   # no room at all between now and Sleep: one line under now
            star_icon(d, bx + 14, ny + 22, 10, 1, WHITE if asleep else BLACK)
            d.text_box(SEMI, EV_PT, bx + 30, ny + 4, bw - 30, 36, LEFT, WHITE if asleep else BLACK, "TODO ×%d" % n)

    def timeline(self, d, top):
        a, now = self.a, time.time()
        x, w = L, CAL_W
        for e in self.evs:   # all day, every one of them
            if not self.shown(e) or not e.allday or e.end <= self.t0 or e.start >= self.t1: continue
            s = ("Tomorrow · " if e.start >= day_start(now, 1) else "") + e.title
            cut_frame(d, x, top + 2, w, ALLDAY_H - 6, 10, 2, BLACK, 0xE4)
            d.text_box(SEMI, EV_PT + 0.5, x + 14, top + 2, w - 28, ALLDAY_H - 6, LEFT, BLACK, a.fit_text(s[:299], SEMI, EV_PT + 0.5, w - 28))
            top += ALLDAY_H
        if top > BOTTOM - 240: top = BOTTOM - 240   # (a long list of all-day ones: the hours keep some room)
        top += 14
        self.hours(top, BOTTOM)
        ht, hy, hs = self.ht, self.hy, self.hsleep
        i = 0
        while i < 24:   # the hours: a line and a label at each awake hour; sleep as a black block
            if hs[i]:
                j = i
                while j < 24 and hs[j]: j += 1
                y0, y1 = hy[i], hy[j]
                bh, sx, sw = y1 - y0, x + GUTTER - 6, w - GUTTER + 6
                cut_box(d, sx, y0 + 1, sw, bh - 2, min(12, (bh - 2) / 2), BLACK)   # (black, hatched in dark grey)
                hatch(d, sx + 4, y0 + 4, sw - 8, bh - 8, 10, 1.6, 0x40)
                if bh >= 30:   # "☾ SLEEP          22–07"
                    lab = "%s–%s" % (hour_label(ht[i]), hour_label(ht[j]))
                    lw, rw = a.text_w(MONO_BOLD, 8.5, "SLEEP") + 18, a.text_w(MONO, 8, lab) + 16
                    d.fill_rect(x + GUTTER + 8, (y0 + y1) / 2 - 15, 30 + lw, 30, BLACK)   # (labels on clear black)
                    d.fill_rect(sx + sw - 14 - rw, (y0 + y1) / 2 - 15, rw, 30, BLACK)
                    mx, my, mr = x + GUTTER + 22, (y0 + y1) / 2, 10.0   # a crescent
                    d.disc(mx, my, mr, WHITE); d.disc(mx + mr * 0.5, my - mr * 0.32, mr * 0.86, BLACK)
                    d.text_box(MONO_BOLD, 8.5, x + GUTTER + 40, y0, lw, bh, LEFT, WHITE, "SLEEP")
                    d.text_box(MONO, 8, sx + sw - 14 - rw, y0, rw, bh, CENTRE, WHITE, lab)
                d.text_box(MONO, HOUR_PT, x, y0 - 14, GUTTER - 4, 28, LEFT, GRAY, hour_label(ht[i]))   # (where it starts)
                i = j
                continue
            d.hline(x + GUTTER - 6, x + w, hy[i], 1, LIGHT)
            if i > 0 or self.y_of(now) - hy[0] > 16: d.text_box(MONO, HOUR_PT, x, hy[i] - 14, GUTTER - 4, 28, LEFT, GRAY, hour_label(ht[i]))
            i += 1
        if not hs[23]: d.hline(x + GUTTER - 6, x + w, hy[24], 1, LIGHT)
        idx = [e for e in self.evs if self.timed(e)][:64]   # the events: side by side where they overlap
        bx, bw = x + GUTTER, w - GUTTER
        k = 0
        while k < len(idx):
            b, ncol, cend, colend, col = k, 0, 0, [0] * 8, {}
            while b < len(idx) and (b == k or idx[b].start < cend):   # the cluster k..b-1
                e, c = idx[b], 0
                while c < ncol and colend[c] > e.start: c += 1
                if c >= 8: c = 7
                if c == ncol and ncol < 8: ncol += 1
                colend[c], col[b] = e.end, c
                if e.end > cend: cend = e.end
                b += 1
            for m in range(k, b):
                nxt_y = None
                for m2 in range(b, len(idx)):
                    if idx[m2].start >= idx[m].end:
                        nxt_y = self.y_of(idx[m2].start)
                        break
                self.event_box(d, idx[m], bx + col[m] * bw / ncol, bw / ncol - 4, now, nxt_y)
            k = b
        if not idx: d.text_box(MONO, 8.5, bx + 8, self.y_of(now) + 6, bw - 8, 32, LEFT, GRAY, "NO EVENTS")   # (under now)
        ny, px = self.y_of(now), x + GUTTER - 4   # now: a pointer at the gutter's end, a line, and a NOW tab on its right end
        d.polygon([px - 12, ny - 9, px, ny, px - 12, ny + 9], BLACK)
        d.line(px, ny, x + w, ny, 3, BLACK)
        nw = a.text_w(MONO_BOLD, 7, "NOW") + 16
        d.polygon([x + w - nw, ny, x + w - nw + 8, ny - 20, x + w, ny - 20, x + w, ny], BLACK)
        d.text_box(MONO_BOLD, 7, x + w - nw + 6, ny - 20, nw - 8, 20, CENTRE, WHITE, "NOW")
        self.stars(d, now, ny, bx, bw)

    def wrap_runs(self, d, runs, x, y, w, lh, maxl):
        """Runs of text (font, grey, keep, text), word-wrapped together from X within W, at most MAXL lines (the last
        ending in "…" when cut); a run with keep is never split. Returns how many lines it takes."""
        a = self.a
        cx, sp, line, gap = x, a.text_w(SANS, TITLE_PT, " "), 0, False
        for f, g, keep, s in runs:
            p = 0
            while p < len(s):
                if s[p] in " \n": gap = True; p += 1; continue
                if keep: n = len(s) - p
                else:
                    n = 0
                    while p + n < len(s) and s[p + n] not in " \n": n += 1
                word = s[p:p + n][:299]
                p += n
                ww = a.text_w(f, TITLE_PT, word)
                if cx > x and cx + (sp if gap else 0) + ww > x + w:   # the next line
                    if line + 1 >= maxl:
                        d.text(f, TITLE_PT, cx, y + line * lh, g, "…")
                        return line + 1
                    line, cx, gap = line + 1, x, False
                if ww > w: word, ww = a.fit_text(word, f, TITLE_PT, w), w
                if gap and cx > x: cx += sp
                d.text(f, TITLE_PT, cx, y + line * lh, g, word)
                cx, gap = cx + ww, False
        return line + 1

    def todos(self, d, y):   # the ASAP ones
        a = self.a
        x, lh = TD_X, a.line_h(SANS, TITLE_PT) * 0.88
        mid, shown = a.ascent(SANS, TITLE_PT) - a.cap_h(SANS, TITLE_PT) / 2, 0
        for b in self.tds:
            if y + lh > BOTTOM: break
            if not b["do_today"]: continue
            shown += 1
            runs = [(SANS, BLACK, False, b["title"])]
            if b["label"]: runs.append((SEMI if b["urgent"] else SANS, BLACK if b["urgent"] else DARK, True, " · " + b["label"]))
            room = int((BOTTOM - y) / lh)
            n = self.wrap_runs(d, runs, x + TD_IND, y, TD_W - TD_IND, lh, min(room, ITEM_LINES))
            if b["star"]: star_icon(d, x + 12, y + mid, 14, 1, BLACK)
            else: d.fill_rect(x + 2, y + mid - 10, 20, 20, BLACK); d.fill_rect(x + 4.5, y + mid - 7.5, 15, 15, WHITE)   # (a box)
            y += n * lh + ITEM_GAP
        if not shown: d.text_box(MONO, 8.5, x, y, TD_W, lh, CENTRE, GRAY, "ALL CLEAR")

    def draw(self, d, sleep):
        a = self.a
        d.clear(WHITE)
        self.frame(d)
        self.top(d)
        self.heading(d, L, COLS_Y, CAL_W, "NEXT 24 HOURS")
        self.heading(d, TD_X, COLS_Y, TD_W, "DO TODAY")
        self.timeline(d, COLS_Y + HEAD_H + 6)
        self.todos(d, COLS_Y + HEAD_H + 14)
        d.dashed_line(TD_X - GAP / 2, COLS_Y + HEAD_H + 6, TD_X - GAP / 2, BOTTOM, 1.5, 6, GRAY)   # between them
        if not sleep:   # in the app's window: how it closes, said (a black tab on the bottom edge)
            t = "SWIPE UP TO CLOSE"
            tw = a.text_w(MONO_BOLD, 8.5, t)
            w = tw + 76
            x, y = (DW - w) / 2, DH - 58
            d.round_rect(x - 6, y - 6, w + 12, 60, 14, WHITE)
            d.round_rect(x, y, w, 48, 10, BLACK)
            d.line(x + 22, y + 29, x + 32, y + 19, 3.5, WHITE); d.line(x + 32, y + 19, x + 42, y + 29, 3.5, WHITE)   # ⌃
            d.text_box(MONO_BOLD, 8.5, x + 54, y, tw + 4, 48, LEFT, WHITE, t)


class Face(Screen):
    """The sleep screen's face: drawn once, nothing on it is tapped."""
    name = "today"

    def draw(self, d): Today(self.app).draw(d, True)


class Page(Screen):
    """Today in the app's window: a swipe up closes it (a tap does nothing, so a stray one doesn't)."""
    name = "today"

    def enter(self): self.t = Today(self.app)
    def draw(self, d): self.t.draw(d, False)

    def event(self, e):
        if e.type == "swipe" and e.dir == "u": self.app.pop()
