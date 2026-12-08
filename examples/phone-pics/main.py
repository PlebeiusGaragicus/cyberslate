"""Phone Pics — a gallery of pictures sent from the phone with the LocalSend app. A big button asks for
pictures; each picture that arrives is kept in the app's folder and shown in a grid, newest first. Tap one
to see it full screen."""
import json
import os
import time

import kit
from slate import (BLACK, CENTRE, DH, DW, GRAY, LIGHT, MARGIN, RD_FAST, SANS, SEMI, WHITE, Draw, Ev)

HOT_ASK = 1
GRID_TOP = 100
CELL = 234
GAP = 8
COLS = 3


def load_index(app):
    try:
        with open(os.path.join(app.data, "index.json")) as f:
            names = json.load(f)
        if not isinstance(names, list):
            return []
        keep = sorted({n for n in names if isinstance(n, str) and os.path.exists(os.path.join(app.data, n))},
                      reverse=True)
        return keep
    except (OSError, ValueError, TypeError):
        return []


class Gallery(kit.KitScreen):
    name = "gallery"
    app: "PhonePics"
    waiting = False

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Phone Pics")
        if a.waiting:
            d.text_box(SEMI, 14, MARGIN, GRID_TOP, DW - 2 * MARGIN, 60, CENTRE, BLACK, "Waiting for your phone…")
        names = a.names
        if not names:
            if not a.waiting:
                d.text_wrap(SANS, 12, MARGIN, GRID_TOP + 30, DW - 2 * MARGIN, 4, 0, CENTRE, GRAY,
                            "No pictures yet. Tap “Ask for pictures”, then send pictures from your phone "
                            "with the LocalSend app.")
        else:
            for i, n in enumerate(names):
                row, col = divmod(i, COLS)
                x = MARGIN + col * (CELL + GAP)
                y = GRID_TOP + row * (CELL + GAP)
                if y + CELL > DH - 130:
                    break
                d.image(os.path.join(a.data, n), x, y, CELL, CELL)
                d.hot(1000 + i, x, y, CELL, CELL)
        d.button(HOT_ASK, MARGIN, DH - 124, DW - 2 * MARGIN, 90,
                 "Waiting…" if a.waiting else "Ask for pictures", primary=True)

    def tap(self, hot: int, e: Ev) -> None:
        a = self.app
        if hot == HOT_ASK and not a.waiting:
            a.waiting = True
            a.localsend(kinds="image", max_files=30)
            self.app.redraw(RD_FAST)
        elif hot >= 1000:
            i = hot - 1000
            if i < len(a.names):
                a.push(Viewer, a.names[i])

    def other(self, e: Ev) -> None:
        if e.type == "localsend":
            self.app.waiting = False
            got = self.app.keep_incoming(e.data)
            self.app.redraw(RD_FAST)
            if got:
                self.app.toast("Saved %d picture%s" % (got, "" if got == 1 else "s"))


class Viewer(kit.KitScreen):
    name = "viewer"
    app: "PhonePics"

    def __init__(self, app, name: str):
        kit.KitScreen.__init__(self, app)
        self.pic = name

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.image(os.path.join(self.app.data, self.pic), MARGIN, MARGIN, DW - 2 * MARGIN, DH - 2 * MARGIN)
        d.hot_plain(1, 0, 0, DW, DH)   # any tap goes back

    def tap(self, hot: int, e: Ev) -> None:
        self.app.pop()


class PhonePics(kit.App):
    id = "phone-pics"
    home = Gallery
    names: list
    waiting: bool = False

    def setup(self) -> None:
        self.names = load_index(self)

    def keep_incoming(self, data) -> int:
        """Move the pictures that arrived into the app's own folder, newest first. How many were kept."""
        kept = 0
        inbox = os.path.join(self.inbox_dir(), "localsend")
        have = set(self.names)
        for src in sorted(data.get("files") or []):
            base = os.path.basename(src)
            if not os.path.exists(src) or base in have:
                try: os.unlink(src)
                except OSError: pass
                continue
            name = "%013d-%s" % (int(time.time() * 1000) % 10**13, base)
            dst = os.path.join(self.data, name)
            try:
                os.replace(src, dst)
                have.add(name)
                self.names.insert(0, name)
                kept += 1
            except OSError:
                try: os.unlink(src)
                except OSError: pass
        if kept:
            self.names.sort(reverse=True)
            with open(os.path.join(self.data, "index.json"), "w") as f:
                json.dump(self.names, f)
        return kept


app = PhonePics()