"""Life left — a block for every month of the life expected; the months lived are filled in. Also a sleep face."""
import datetime
import math

import kit
from slate import BLACK, BOLD, CENTRE, DH, DW, GRAY, HEADER_H, MARGIN, RD_FAST, SANS, SERIF, WHITE, DARK, Draw, Ev, Screen


class LifeSettings(kit.Settings):
    born: str = kit.Date("My birthday", default="", heading="My life")
    years: int = kit.Number("Years I expect to live", 90, 50, 110, step=1)

    def changed(self, key: str, value) -> None:
        self.app.redraw(RD_FAST)


def months_lived(born: datetime.date, today: datetime.date) -> int:
    n = (today.year - born.year) * 12 + (today.month - born.month)
    if today.day < born.day:
        n -= 1
    return max(0, n)


def k_for(years: int, w: float, gh: float) -> int:
    """How many years per row make the biggest square blocks."""
    best = (0.0, 1)
    for k in range(1, 7):
        s = min(w / (12 * k), gh / math.ceil(years / k))
        if s > best[0]:
            best = (s, k)
    return best[1]


def picture(d: Draw, app: "Life", top: float, bottom: float) -> None:
    """Stats lines and the grid between top and bottom."""
    years = int(app.settings.years)
    total = years * 12
    born = None
    if app.settings.born:
        try:
            born = datetime.date.fromisoformat(app.settings.born)
        except ValueError:
            born = None
    lived = min(total, months_lived(born, datetime.date.today())) if born else 0

    w = DW - 2 * MARGIN
    if born:
        left = total - lived
        d.text_box(BOLD, 17, MARGIN, top, w, 44, CENTRE, BLACK,
                   "%d months lived · %d to go" % (lived, left))
        d.text_box(SANS, 11, MARGIN, top + 50, w, 34, CENTRE, GRAY,
                   "%d%% of %d years · each row is %d years" % (round(100 * lived / total), years, k_for(years, w, bottom - top - 100)))
    else:
        d.text_box(BOLD, 17, MARGIN, top, w, 44, CENTRE, BLACK, "Set your birthday")
        d.text_box(SANS, 11, MARGIN, top + 50, w, 34, CENTRE, GRAY,
                   "Hold this app's tile on the home screen")

    gtop = top + 100
    gh = bottom - gtop
    k = k_for(years, w, gh)
    s = min(w / (12 * k), gh / math.ceil(years / k))
    cols, rows = 12 * k, math.ceil(years / k)
    gw, ght = cols * s, rows * s
    x0 = (DW - gw) / 2
    y0 = gtop + (gh - ght) / 2
    gap = max(1.5, s * 0.18)
    bs = s - gap
    for i in range(total):
        r, c = divmod(i, cols)
        x = x0 + c * s + gap / 2
        y = y0 + r * s + gap / 2
        if i < lived:
            d.fill_rect(x, y, bs, bs, BLACK)
        elif i == lived and born:
            d.fill_rect(x, y, bs, bs, GRAY)
        else:
            d.round_frame(x, y, bs, bs, 0, 1.5, DARK)


class Home(kit.KitScreen):
    name = "life"
    app: "Life"
    ticks = True

    def enter(self) -> None:
        self.day = datetime.date.today()

    def draw(self, d: Draw) -> None:
        self.day = datetime.date.today()
        d.clear(WHITE)
        d.header("Life left")
        picture(d, self.app, HEADER_H + 16, DH - 70)
        d.text_box(SANS, 10, MARGIN, DH - 56, DW - 2 * MARGIN, 30, CENTRE, GRAY,
                   "Sleep screen: Settings › Screensaver")

    def tick(self) -> None:
        if datetime.date.today() != self.day:
            self.app.redraw(RD_FAST)

    def tap(self, hot: int, e: Ev) -> None:
        pass


class Face(Screen):
    name = "life_face"

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.text_box(SERIF, 26, MARGIN, 30, DW - 2 * MARGIN, 50, CENTRE, BLACK, "Life left")
        picture(d, self.app, 100, DH - 40)


class Life(kit.App):
    id = "life-left"
    home = Home
    sleep = Face
    settings = LifeSettings

    def setup(self) -> None:
        pass


app = Life()
