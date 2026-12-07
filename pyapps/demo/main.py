"""
Demo — the CyberSlate shows itself (the user, 2026-12-05: "It sells itself"; docs/demo-reel). A card for each tour;
a tap plays it: a recording of the slate in use, frame after frame, with a voice (Micah v1) telling what happens.
Prerecorded, never live: a tour runs no app, so nothing a tour shows can change or break under it.

A tour is a folder in the app's own assets/tours/ID/, made on the Mac by tools/make-tour.py from its tape
(docs/demo-reel/tour-N/tape.json): tour.json (title, line, secs, thumb, frames [[ms, file, "fast"|"full"]]), the
frames (the panel's size, 16 greys) and audio.mp3. The sound plays through a Bluetooth speaker or headphones; with
neither, the tour plays silently (the player says why: nothing is shown). A tap, a swipe, or anything that takes the
screen (the power button's menu, a sleep) stops it and comes back to the cards.

Data (app.data): ID.mp3, the tour's sound copied there (the player plays only what is in the app's data).
"""
import json
import os
import shutil
import time

import kit
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, RD_FAST, RD_FULL, SANS, SEMI,
                   WHITE, Draw, Ev, Screen, log)

HOT_TOUR0: int = 10          # a tour's card is HOT_TOUR0 + its number
HOT_SCREEN: int = 1          # the whole screen while a tour plays
CARD_H: float = 236.0
THUMB_W, THUMB_H = 150.0, 203.0

# the tours planned (docs/demo-reel/README.md), shown as "coming" until their folders exist
PLANNED: "list[str]" = ["Made on demand", "The Agent", "Read Along", "Listening", "Talk and Debate", "Journal",
                        "Your day", "Messages", "The slate itself"]


def length(secs: float) -> str:
    s = int(round(secs))
    return "%d min %d s" % (s // 60, s % 60) if s >= 60 else "%d s" % s


class Home(kit.KitScreen):
    """The cards: the tours there are, then those still to come."""
    name = "demo"
    app: "Demo"

    def enter(self) -> None: self.app.load()

    def resume(self) -> None: self.app.load()

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Demo")
        y = HEADER_H + 26
        y = d.text_wrap(SANS, 10.5, MARGIN, y, DW - 2 * MARGIN, 3, 0, LEFT, DARK,
                        "Tours of the CyberSlate, told by a voice. Tap one to watch it.") + 22
        for i, t in enumerate(a.tours):
            w = DW - 2 * MARGIN
            d.round_frame(MARGIN, y, w, CARD_H, 26, 3, BLACK)
            d.image(os.path.join(t["dir"], t["thumb"]), MARGIN + 18, y + (CARD_H - THUMB_H) / 2, THUMB_W, THUMB_H)
            tx = MARGIN + 18 + THUMB_W + 26
            tw = w - (tx - MARGIN) - 24
            d.text_box(BOLD, 16, tx, y + 26, tw, 60, LEFT, BLACK, t["title"])
            d.text_wrap(SANS, 10.5, tx, y + 92, tw, 3, 0, LEFT, DARK, t["line"])
            d.text_box(SEMI, 9.5, tx, y + CARD_H - 52, tw, 30, LEFT, GRAY, length(t["secs"]) + " · with a voice")
            d.hot(HOT_TOUR0 + i, MARGIN, y, w, CARD_H, 26)
            y += CARD_H + 22
        made = {t["title"] for t in a.tours}
        coming = [p for p in PLANNED if p not in made]
        if coming:
            d.text_box(SEMI, 10, MARGIN, y + 6, DW - 2 * MARGIN, 30, LEFT, GRAY, "COMING")
            y += 44
            x = MARGIN
            for p in coming:   # outlined, grey, not buttons: nothing to tap yet
                pw = a.text_w(SANS, 10, p) + 36
                if x + pw > DW - MARGIN: x, y = MARGIN, y + 60
                d.round_frame(x, y, pw, 48, 24, 2, LIGHT)
                d.text_box(SANS, 10, x, y, pw, 48, CENTRE, GRAY, p)
                x += pw + 12
            y += 60
        d.text_wrap(SANS, 9.5, MARGIN, max(y + 20, DH - 110), DW - 2 * MARGIN, 3, 0, CENTRE, GRAY,
                    "Its sound plays through a Bluetooth speaker or headphones; without one, it plays silently. "
                    "A tap or the power button stops it.")

    def tap(self, hot: int, e: Ev) -> None:
        i = hot - HOT_TOUR0
        if 0 <= i < len(self.app.tours): self.app.push(Play, self.app.tours[i])

    def back(self) -> None: self.app.close()


class Play(Screen):
    """A tour playing: its frames at their times, its sound from the same moment. The sound's position, once a second,
    keeps the frames on it; without sound the clock alone does."""
    name = "demo_play"
    app: "Demo"

    def __init__(self, app: "Demo", tour: dict) -> None:
        Screen.__init__(self, app)
        self.t, self.frames = tour, tour["frames"]
        self.i, self.t0, self.live, self.gen = 0, 0.0, False, 0

    def enter(self) -> None:
        a = self.app
        self.live, self.i, self.gen = True, 0, self.gen + 1
        self.t0 = time.monotonic()
        snd = a.sound_file(self.t)
        if snd: a.play(snd, on=self.sound)
        log("demo: %s (%d frames, %.0f s, %s)" % (self.t["id"], len(self.frames), self.t["secs"], "with its sound" if snd else "no sound file"))
        self.schedule()

    def sound(self, what: str, v: object) -> None:
        if what == "pos" and isinstance(v, (int, float)) and self.live:   # (the sound leads: the frames follow it)
            t0 = time.monotonic() - float(v) / 1000.0
            if abs(t0 - self.t0) > 0.25: self.t0 = t0
        elif what == "err": log("demo: no sound (%s): silent" % v)

    def now_ms(self) -> float: return (time.monotonic() - self.t0) * 1000.0

    def schedule(self) -> None:
        """the frame due now drawn (one that came and went meanwhile isn't), the next one waited for"""
        if not self.live: return
        if not self.app.visible: self.stop(); return
        now, j = self.now_ms(), self.i
        while j + 1 < len(self.frames) and self.frames[j + 1][0] <= now: j += 1
        if j != self.i:
            self.i = j
            self.app.redraw(RD_FULL if self.frames[j][2] == "full" else RD_FAST)
        self.app.preload([(self.path(k), 0, 0, DW, DH) for k in range(j + 1, min(j + 4, len(self.frames)))])
        g = self.gen
        if j + 1 < len(self.frames): wait = (self.frames[j + 1][0] - now) / 1000.0
        elif now < self.t["secs"] * 1000: wait = self.t["secs"] - now / 1000.0
        else: self.stop(); return
        self.app.after(max(0.03, wait), lambda: self.schedule() if g == self.gen else None)

    def path(self, k: int) -> str: return os.path.join(self.t["dir"], self.frames[k][1])

    def stop(self) -> None:
        if not self.live: return
        self.live = False
        self.app.play_stop()
        if self.app.top() is self: self.app.pop(); self.app.redraw(RD_FULL)

    def draw(self, d: Draw) -> None:
        d.image(self.path(self.i), 0, 0, DW, DH, 1)
        d.hot_plain(HOT_SCREEN, 0, 0, DW, DH)

    def event(self, e: Ev) -> None:
        if e.type in ("tap", "swipe", "hold", "key"): self.stop()

    def resume(self) -> None: self.stop()   # (something took the screen meanwhile: the power button's menu, a sleep)

    def leave(self) -> None:
        if self.live: self.live = False; self.app.play_stop()


class Demo(kit.App):
    id = "demo"
    home = Home
    tours: "list[dict]" = []

    def load(self) -> None:
        """the tours in assets/tours/, in their order"""
        root, out = os.path.join(self.folder, "assets", "tours"), []
        for name in sorted(os.listdir(root)) if os.path.isdir(root) else []:
            try:
                with open(os.path.join(root, name, "tour.json"), encoding="utf-8") as f: t = json.load(f)
            except (OSError, ValueError):
                continue
            if t.get("frames"):
                t["dir"] = os.path.join(root, name)
                out.append(t)
        self.tours = sorted(out, key=lambda t: (t.get("order", 9), t["title"]))

    def sound_file(self, t: dict) -> str:
        """the tour's sound, copied into the app's data (where the player may read) when it isn't there or changed"""
        src = os.path.join(t["dir"], t.get("audio", "audio.mp3"))
        if not os.path.isfile(src): return ""
        dst = os.path.join(self.data, t["id"] + ".mp3")
        try:
            if not os.path.isfile(dst) or os.path.getsize(dst) != os.path.getsize(src) or os.path.getmtime(dst) < os.path.getmtime(src):
                shutil.copyfile(src, dst + ".part"); os.replace(dst + ".part", dst)
        except OSError as e:
            log("demo: the sound wasn't copied: %s" % e); return ""
        return dst


app = Demo()


def goto_play(a: Demo, n: str = "0") -> None:   # (`shot demo+play`: a tour's first frame)
    a.load()
    if a.tours: a.push(Play, a.tours[min(int(n) if n.isdigit() else 0, len(a.tours) - 1)])
