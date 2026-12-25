"""
pyapps/chat — Assistant front page: Personal Assistant, Assistant Files, Blank Slate,
and Blank Slate's recent kept chats with All / Pending / Working filters.
"""
import time
from datetime import datetime

from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, LEFT, CENTRE, BLACK, DARK, GRAY, LIGHT, WHITE,
    DW, DH, MARGIN, HEADER_H, PAGE_TOP, HOT_BACK, RD_FAST,
)

H_ROW_H = 106.0
HM_ROWS = 5
HOT_ALL = 2
HOT_SLATE = 3
HOT_ASSIST = 4
HOT_FILES = 5
HOT_F0 = 20
HOT_ROW0 = 100

HOT_OPEN = 10
HOT_SET_MODEL = 11
HOT_SET_CHAT = 12


def _past_when(ts: int) -> str:
    if not ts:
        return ""
    a = datetime.fromtimestamp(ts)
    b = datetime.now()
    days = (b.date() - a.date()).days
    if days == 0:
        day = "Today"
    elif days == 1:
        day = "Yesterday"
    elif a.year == b.year:
        day = a.strftime("%b %e").replace("  ", " ")
    else:
        day = a.strftime("%b %e, %Y").replace("  ", " ")
    hr = a.strftime("%I:%M %p").lstrip("0")
    return "%s %s" % (day, hr)


def _icon_agent(d: Draw, cx: float, cy: float, s: float, g: int) -> None:
    """Speech bubble with large and small four-pointed sparks (matching toolkit icon_agent)."""
    k = s / 100.0
    ox, oy = cx - s / 2.0, cy - s / 2.0
    ink = BLACK if g == WHITE else WHITE
    d.round_rect(ox + 8 * k, oy + 12 * k, 84 * k, 62 * k, 20 * k, g)
    d.polygon([ox + 24 * k, oy + 68 * k, ox + 46 * k, oy + 68 * k, ox + 20 * k, oy + 92 * k], g)
    big = [44, 19, 49.5, 37.5, 68, 43, 49.5, 48.5, 44, 67, 38.5, 48.5, 20, 43, 38.5, 37.5]
    small = [72, 22, 74.6, 29.4, 82, 32, 74.6, 34.6, 72, 42, 69.4, 34.6, 62, 32, 69.4, 29.4]
    d.polygon([ox + v * k if i % 2 == 0 else oy + v * k for i, v in enumerate(big)], ink)
    d.polygon([ox + v * k if i % 2 == 0 else oy + v * k for i, v in enumerate(small)], ink)


def _icon_book(d: Draw, cx: float, cy: float, s: float, g: int) -> None:
    """Small open book glyph for chats about a book/paper/recording."""
    k = s / 100.0
    ox, oy = cx - s / 2.0, cy - s / 2.0
    ink = BLACK if g == WHITE else WHITE
    lp = [16, 30, 47, 37, 47, 77, 16, 70]
    rp = [53, 37, 84, 30, 84, 70, 53, 77]
    d.polygon([ox + v * k if i % 2 == 0 else oy + v * k for i, v in enumerate(lp)], g)
    d.polygon([ox + v * k if i % 2 == 0 else oy + v * k for i, v in enumerate(rp)], g)
    for x0, y0, x1, y1 in ((22, 44, 41, 48), (22, 54, 41, 58), (59, 48, 78, 44), (59, 58, 78, 54)):
        d.line(ox + x0 * k, oy + y0 * k, ox + x1 * k, oy + y1 * k, max(1.2, 3 * k), ink)


def _icon_folder(d: Draw, cx: float, cy: float, s: float, g: int) -> None:
    w, h = s * 0.92, s * 0.68
    x, y = cx - w / 2.0, cy - h / 2.0 + s * 0.05
    d.round_frame(x, y, w, h, 8, 2.5, g)
    d.round_rect(x, y - s * 0.14, w * 0.44, s * 0.18, 5, g)
    d.line(x + 10, y + h * 0.42, x + w - 10, y + h * 0.42, 2, g)


def _icon_voice_bars(d: Draw, cx: float, cy: float, s: float, g: int) -> None:
    heights = (0.3, 0.62, 0.92, 0.62, 0.3)
    for i, frac in enumerate(heights):
        d.round_rect(cx - s * 0.5 + i * s * 0.22, cy - frac * s / 2.0, s * 0.13, frac * s, s * 0.065, g)


class HomeScreen(Screen):
    name = "assistant_home"

    def __init__(self, app: App):
        super().__init__(app)
        self.flt = 0
        self.status = ""
        self.online = 0
        self.mtime = 0
        self.all_chats = []
        self.shown = []
        self.note = ""
        self._poll_gen = 0

    def _scan(self, refresh: bool = False) -> None:
        snap = self.app.chat_home(refresh=refresh)
        self.status = snap.get("status", "") or ""
        self.online = 1 if snap.get("online") else 0
        self.mtime = int(snap.get("mtime") or 0)
        self.all_chats = snap.get("chats") or []
        self._apply_filter()

    def _apply_filter(self) -> None:
        out = []
        for c in self.all_chats:
            if self.flt == 0 or (self.flt == 1 and c.get("pending", 0) > 0) or (self.flt == 2 and c.get("live", 0)):
                out.append(c)
                if len(out) >= HM_ROWS:
                    break
        self.shown = out

    def _arm_poll(self) -> None:
        self._poll_gen += 1
        gen = self._poll_gen

        def tick():
            if gen != self._poll_gen or not self.app.visible or self.app.top() is not self:
                return
            snap = self.app.chat_home(refresh=False)
            mt = int(snap.get("mtime") or 0)
            st = snap.get("status", "") or ""
            on = 1 if snap.get("online") else 0
            if mt != self.mtime or st != self.status or on != self.online:
                self.mtime, self.status, self.online = mt, st, on
                self.all_chats = snap.get("chats") or []
                self._apply_filter()
                self.app.redraw(RD_FAST)
            self._arm_poll()

        self.app.after(3.0, tick)

    def enter(self) -> None:
        self.note = ""
        self._scan(refresh=True)
        self._arm_poll()

    def resume(self) -> None:
        self.note = ""
        self._scan(refresh=False)
        self._arm_poll()

    def leave(self) -> None:
        self._poll_gen += 1

    def _draw_filters(self, d: Draw, x: float, y: float, w: float, h: float, n_pend: int, n_work: int) -> None:
        labels = ("All", "Pending %d" % n_pend if n_pend else "Pending", "Working %d" % n_work if n_work else "Working")
        fracs = (0.22, 0.39, 0.39)
        sx = x
        d.round_rect(x, y, w, h, h / 2.0, WHITE)
        d.round_frame(x, y, w, h, h / 2.0, 1.5, BLACK)
        for i in range(3):
            sw = w * fracs[i]
            if i == self.flt:
                d.round_rect(sx + 2, y + 2, sw - 4, h - 4, (h - 4) / 2.0, BLACK)
            elif i > 0 and i - 1 != self.flt:
                d.line(sx, y + 8, sx, y + h - 8, 1.0, LIGHT)
            d.text_box(SEMI, 7.8, sx + 3, y, sw - 6, h, CENTRE, WHITE if i == self.flt else BLACK, labels[i])
            d.hot_shape(HOT_F0 + i, sx, y - 8, sw, h + 16, sx + 2, y + 2, sw - 4, h - 4, (h - 4) / 2.0)
            sx += sw

    def _draw_row(self, d: Draw, hid: int, rx: float, rw: float, y: float, c: dict) -> None:
        about = c.get("about", "") or ""
        tx = rx + (42.0 if about else 0.0)
        if c.get("live"):
            sub = "Answering\u2026"
        elif c.get("pending", 0) > 0:
            sub = "Pending \u00b7 ready when opened" if self.online else "Pending \u00b7 waiting for Wi-Fi"
        else:
            sub = _past_when(int(c.get("when") or 0))
        if about:
            sub = (sub + " \u00b7 " + about) if sub else about
            _icon_book(d, rx + 16, y + H_ROW_H / 2.0 - 2, 48, DARK)
        title = c.get("title", "") or "(no question yet)"
        d.text_box(SEMI, 10.8, tx, y + 10, rx + rw - tx, 42, LEFT, BLACK, title)
        d.text_box(SANS, 8.8, tx, y + 54, rx + rw - tx, 34, LEFT, DARK, sub)
        d.hline(rx, rx + rw, y + H_ROW_H - 2, 1.5, LIGHT)
        d.hot(hid, rx - 10, y + 2, rw + 20, H_ROW_H - 6, 14)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Assistant")

        lx, lw = MARGIN, 434.0
        rx = lx + lw + 40.0
        rw = DW - MARGIN - rx
        y1, h1 = HEADER_H + 20.0, 196.0
        yf, hf = y1 + h1 + 16.0, 114.0
        y2, h2 = yf + hf + 16.0, 196.0

        # Left column: Personal Assistant, Assistant Files, Blank Slate
        d.round_rect(lx, y1, lw, h1, 22, BLACK)
        _icon_agent(d, lx + 50, y1 + 64, 62, WHITE)
        d.text_box(SEMI, 12.6, lx + 96, y1 + 26, lw - 110, 44, LEFT, WHITE, "Personal Assistant")
        d.text_wrap(SANS, 8.9, lx + 96, y1 + 78, lw - 110, 3, 0, LEFT, LIGHT,
                    self.status or "Knows you \u00b7 Local Studio only \u00b7 Schedule, notes & voice")
        d.hot(HOT_ASSIST, lx, y1, lw, h1, 22)

        d.round_rect(lx, yf, lw, hf, 20, WHITE)
        d.round_frame(lx, yf, lw, hf, 20, 2.5, BLACK)
        _icon_folder(d, lx + 50, yf + hf / 2.0, 46, BLACK)
        d.text_box(SEMI, 11.5, lx + 96, yf + 18, lw - 110, 38, LEFT, BLACK, "Assistant Files \u203a")
        d.text_box(SANS, 8.5, lx + 96, yf + 58, lw - 110, 34, LEFT, DARK, "Cabinet notes & archived sessions")
        d.hot(HOT_FILES, lx, yf, lw, hf, 20)

        d.round_rect(lx, y2, lw, h2, 22, WHITE)
        d.round_frame(lx, y2, lw, h2, 22, 3.0, BLACK)
        _icon_voice_bars(d, lx + 50, y2 + 64, 48, BLACK)
        d.text_box(SEMI, 13.0, lx + 96, y2 + 26, lw - 110, 44, LEFT, BLACK, "Blank Slate")
        d.text_wrap(SANS, 8.9, lx + 96, y2 + 78, lw - 110, 3, 0, LEFT, DARK,
                    "Fresh chat \u00b7 No personal memory \u00b7 Books, papers & web")
        d.hot(HOT_SLATE, lx, y2, lw, h2, 22)

        d.fill_rect(lx + lw + 19.5, HEADER_H + 18, 1.5, DH - HEADER_H - 36, LIGHT)

        # Right column: Blank Slate Recent chats + filter
        ry = HEADER_H + 16.0
        if self.note:
            d.text_wrap(SANS, 9.0, rx, ry + 4, rw, 2, 0, LEFT, BLACK, self.note)
        else:
            n_pend = sum(1 for c in self.all_chats if c.get("pending", 0) > 0)
            n_work = sum(1 for c in self.all_chats if c.get("live"))
            fw = 248.0
            d.text_box(SEMI, 10.6, rx, ry, rw - fw - 6, 48, LEFT, BLACK, "Recent chats \u203a")
            d.hot(HOT_ALL, rx - 8, ry - 2, rw - fw, 52, 12)
            self._draw_filters(d, rx + rw - fw, ry + 4, fw, 40, n_pend, n_work)
        ry += 56.0
        d.hline(rx, rx + rw, ry - 2, 2.0, BLACK)
        for i, c in enumerate(self.shown):
            self._draw_row(d, HOT_ROW0 + i, rx, rw, ry, c)
            ry += H_ROW_H
        if not self.shown:
            empty = ("Nothing pending right now." if self.flt == 1
                     else "Nothing running right now." if self.flt == 2
                     else "No chats yet. Every Blank Slate chat is kept here.")
            d.text_wrap(SANS, 10.0, rx + 20, ry + 70, rw - 40, 0, 0, CENTRE, DARK, empty)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        self.note = ""
        if HOT_F0 <= e.hot < HOT_F0 + 3:
            self.flt = e.hot - HOT_F0
            self._apply_filter()
            self.app.redraw(RD_FAST)
            return
        if e.hot in (HOT_ASSIST, HOT_FILES):
            self.app.open_app("assistant", "!files" if e.hot == HOT_FILES else "!session")
            return
        if e.hot == HOT_SLATE:
            self.app.chat_open()
            return
        if e.hot == HOT_ALL:
            self.app.open_app("blankslate", "!kept")
            return
        k = e.hot - HOT_ROW0
        if 0 <= k < len(self.shown):
            self.app.chat_open(self.shown[k]["id"])


class SettingsScreen(Screen):
    name = "chat_settings"

    def __init__(self, app: App):
        super().__init__(app)
        self.model = ""

    def _load(self) -> None:
        snap = self.app.chat_home(refresh=False)
        self.model = snap.get("model", "") or ""

    def enter(self) -> None:
        self._load()

    def resume(self) -> None:
        self._load()

    def _row(self, d: Draw, y: float, hid: int, label: str, sub: str) -> float:
        rh = 84.0
        d.text_box(SEMI, 10.5, MARGIN, y + 6, DW - 2 * MARGIN - 44, 38, LEFT, BLACK, label)
        if sub:
            d.text_box(SANS, 9.0, MARGIN, y + 44, DW - 2 * MARGIN - 44, 32, LEFT, DARK, sub)
        d.text_box(SEMI, 12.0, DW - MARGIN - 36, y, 36, rh, CENTRE, GRAY, "\u203a")
        d.hline(MARGIN, DW - MARGIN, y + rh - 2, 1.5, LIGHT)
        d.hot(hid, MARGIN - 10, y + 2, DW - 2 * MARGIN + 20, rh - 6, 12)
        return y + rh

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Assistant")
        d.app_head(HOT_OPEN)
        y = PAGE_TOP + 10.0
        d.text_box(SEMI, 8.8, MARGIN, y, DW - 2 * MARGIN, 34, LEFT, DARK, "THE MODEL")
        d.hline(MARGIN, DW - MARGIN, y + 36, 1.5, LIGHT)
        y += 40.0
        y = self._row(d, y, HOT_SET_MODEL, "Default model", self.model or "Not set up")
        self._row(d, y, HOT_SET_CHAT, "Blank Slate's chat settings", "Mode, model, thinking, terse")

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
        elif e.hot == HOT_OPEN:
            self.app.open_home()
        elif e.hot == HOT_SET_MODEL:
            self.app.open_model_default()
        elif e.hot == HOT_SET_CHAT:
            self.app.open_app("blankslate", "settings")


def goto_settings(a: App) -> None:
    a.push(SettingsScreen)


app = App("chat", HomeScreen)
