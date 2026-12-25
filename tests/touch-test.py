#!/usr/bin/env python3
"""
tests/touch-test.py — a finger and the panel (docs/device-contract.md, "Touch" and "The screen"): cyberslate-host under
touches, what it sends to the panel read from the touch recorder (a file `touchlog` in the home: logs/touch.txt lists
each refresh, its waveform and its place), what is in colour read from shots of a colour panel (CYBERSLATE_COLOR).

  1  a press inverts exactly the control drawn; the screen changes once; the clean-up refresh
  2  a tap made before the panel has shown the new screen is dropped; the Settings switch takes it at once
     (CYBERSLATE_HOST_PANEL: a panel that takes a waveform's time to show a refresh)
  3  landscape, the buttons at the bottom; text and controls black and white, a picture and the battery in colour
  4  the full flash on entering and on leaving an app, and after the count of screens Settings sets
  5  no swipe goes back; a swipe turns a page; a swipe down opens the control center, or goes Home: from the top edge,
     over any app however it was started; a swipe that starts lower, a short one and one up from the foot are the app's

Usage: python3 -I tests/touch-test.py [BUILD_DIR/cyberslate-host]
"""
import os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
sys.argv = [sys.argv[0], HOST]
sys.path.insert(0, os.path.join(ROOT, "tests"))
from drive import Slate, png_rows, HOT_BACK, PANEL_W, PANEL_H, SCALE, TOP
from powerd_fixture import check, ok

if not os.path.exists(HOST):
    print("no cyberslate-host: not run")
    sys.exit(0)
HOT_CENTER = 9003   # the header's control center (src/toolkit/ui.h: HOT_HEADER_EXTRA)
UPD = re.compile(r" upd #\d+ (\w+)( flash)? (\d+),(\d+) (\d+)x(\d+) ")


def slate(app="apps", **env):
    s = Slate(app, host=HOST, powerd="real", wait=0.5, env=env, files={"touchlog": "", "config/startup.conf": "start=apps\n"})
    s.wait_log("loaded ", 6.0)
    return s


def tlog(s):   # (the touch recorder's file so far)
    try: return open(f"{s.home}/logs/touch.txt", errors="replace").read()
    except OSError: return ""


def upds(s, n=0):
    """Each refresh sent to the panel, from N characters into the recorder on: (waveform, flashed, (x, y, w, h)) in pixels"""
    return [(m[1], bool(m[2]), tuple(int(v) for v in m.group(3, 4, 5, 6))) for m in UPD.finditer(tlog(s)[n:])]


def shown(s):
    """Waits until the panel has shown every refresh sent to it (the recorder's "ink #N … done" for each "upd #N")"""
    def done(): t = tlog(s); return set(re.findall(r" upd #(\d+)", t)) <= set(re.findall(r" ink #(\d+)", t))
    return s.wait_for(done, 6.0)


def control(s, words):
    """The control WORDS name, as (x, y, w, h) in design units: the one drawn round them, or else the one on their row"""
    v = s.seen()
    x, y = v.where(words)
    row = [h[1:5] for h in v.hots if h[2] <= y <= h[2] + h[4]]
    return ([h for h in row if h[0] <= x <= h[0] + h[2]] or row)[-1]


# a refresh of the whole panel; a rectangle's middle; it in the panel's pixels; whether it lies inside another
def whole(u): return u[2] == (0, 0, PANEL_W, PANEL_H)
def mid(r): return r[0] + r[2] / 2, r[1] + r[3] / 2
def pixels(r): return r[0] * SCALE, r[1] * SCALE + TOP, r[2] * SCALE, r[3] * SCALE
def inside(r, o, slack=2): return r[0] >= o[0] - slack and r[1] >= o[1] - slack and r[0] + r[2] <= o[0] + o[2] + slack and r[1] + r[3] <= o[1] + o[3] + slack


def changed(a, b):
    """What differs between two grey shots: its box (x, y, w, h) in pixels, and the share of those pixels that are the
    other shot's inverse (all but the blended rim of a round shape)"""
    ra, rb = png_rows(a), png_rows(b)
    px = [(x, y) for y in range(len(ra)) if ra[y] != rb[y] for x in range(len(ra[y])) if ra[y][x] != rb[y][x]]
    if not px: return None, 0
    x0, y0 = min(p[0] for p in px), min(p[1] for p in px)
    return (x0, y0, max(p[0] for p in px) - x0 + 1, max(p[1] for p in px) - y0 + 1), sum(ra[y][x] + rb[y][x] == 255 for x, y in px) / len(px)


def coloured(s):
    """Where the screen is in colour: the place (design units) of each pixel of a shot that is no grey"""
    path = f"{s.tmp}/colour.png"
    s.shot(path, wait=0.1)
    rows = png_rows(path)
    n = len(rows[0]) // PANEL_W
    return [(x / SCALE, (y - TOP) / SCALE) for y, r in enumerate(rows) if n >= 3 and not r[0::n] == r[1::n] == r[2::n]
            for x in range(PANEL_W) if max(r[x * n:x * n + 3]) - min(r[x * n:x * n + 3]) > 24]


# ---- 1, 2. a press, a tap, and a tap made too soon: a panel that takes its time ----
s = slate(CYBERSLATE_HOST_PANEL="/dev/null")
try:
    tile = control(s, "Settings")   # (Home's tile: its picture is what a press inverts)
    at, a, b = mid(tile), f"{s.tmp}/a.png", f"{s.tmp}/b.png"
    for _ in range(2):   # (once more if the header's clock turned a minute between the two shots)
        shown(s); s.shot(a, wait=0.1); s.mark(); n = len(tlog(s))
        s.press_shot(*at, b); shown(s)
        u, (box, inv) = upds(s, n), changed(a, b)
        if u and box and inside(box, u[0][2], 0): break
    check("1a. a press inverts exactly the control drawn: nothing else on the screen changes",
          u and u[0][0] == "DU" and box and inside(box, u[0][2], 0) and inside(u[0][2], box) and inv > 0.95 and inside(u[0][2], pixels(tile)),
          f"{u} box {box} inverse {inv:.2f} tile {pixels(tile)}")
    check("1b. … then the clean-up refresh: lifted off the control, what was inverted is refreshed, and only that",
          len(u) == 2 and u[1][0] == "GL16" and u[1][2] == u[0][2] and "open " not in s.since(), f"{u} {s.since()[-200:]}")
    s.mark(); n = len(tlog(s))
    s.tap(*at, wait=0)
    opened = s.wait_log("open utilities", since=True); shown(s); u = upds(s, n)
    check("1c. a tap: after the press the screen changes once",
          opened and len(u) == 2 and u[0][0] == "DU" and not whole(u[0]) and whole(u[1]), f"{u} {s.since()[-200:]}")
    back = s.seen().hot(HOT_BACK)

    def early(first, then):
        """FIRST tapped, then THEN as soon as the screen that makes has gone to the panel, before the panel has shown it"""
        shown(s); s.mark(); n = len(tlog(s))
        s.tap(*first, wait=0)
        s.wait_for(lambda: any(whole(u) for u in upds(s, n)), 3.0)
        s.tap(*then, wait=0)
        shown(s)
        return tlog(s)[n:]

    for _ in range(3):   # (a tap this Mac sends late is no early tap: it opens Settings, and is made again)
        t = early(back, at)
        if "down dropped" in t: break
        s.wait_log("open utilities", since=True)
    check("2a. a tap made before the new screen is shown is dropped", "down dropped: the screen is still being shown" in t
          and "open utilities" not in s.since() and s.seen().screen == "apps", f"{t[-300:]} {s.since()[-200:]}")
    s.mark(); s.tap(*at, wait=0)
    check("2b. the same tap once the screen is shown is taken", s.wait_log("open utilities", since=True), s.since()[-200:])
    shown(s); s.press("Display & Sleep", wait=0.2); shown(s); s.press("Display", wait=0); s.wait_log("open display"); shown(s)
    s.mark(); s.tap(*mid(control(s, "Taps wait for the screen")), wait=0)
    off = s.wait_log("display: taps don't wait for the screen", since=True)
    shown(s); s.back(wait=0)
    t = early(back, at)
    check("2c. a Settings switch: off, a tap is taken as soon as the screen is drawn",
          off and "down dropped" not in t and s.wait_log("open utilities", since=True), f"{t[-300:]} {s.since()[-200:]}")
finally:
    s.close()

# ---- 3, 4, 5. the screen, its flashes and the gestures: a colour panel that shows a refresh at once ----
s = slate(CYBERSLATE_COLOR="1")
try:
    ui = re.search(r"ui: .* (\d+)x(\d+) .* rotate (\d)", s.logtext())
    v = s.seen()
    check("3a. landscape, the buttons at the bottom: wider than tall, unturned, the buttons' marks along the bottom edge",
          ui and int(ui[1]) > int(ui[2]) and ui[3] == "0" and all(t[1] > 700 for t in v.texts if t[4] in ("Record", "Page")), s.logtext()[:300])
    art, c = control(s, "Images"), coloured(s)
    check("3c. a picture is in colour (Home's artwork)", sum(inside((x, y, 0, 0), art, 0) for x, y in c) > 200, f"{len(c)} coloured pixels")
    for _ in range(2):   # (once more if the header's clock turned a minute under the swipe)
        s.mark(); n = len(tlog(s)); s.swipe(400, 20, 400, 420, wait=0.2)
        at = s.seen().screen
        if not upds(s, n): break
    check("5e. a swipe down over Home itself does nothing: no screen is left, and nothing is sent to the panel",
          at == "apps" and "home:" not in s.since() and "open " not in s.since() and not upds(s, n), f"{at} {upds(s, n)} {s.since()[-200:]}")
    s.mark(); s.swipe(700, 400, 300, 400, wait=0)
    check("5a. a swipe turns a page where the app allows it (Home's pages)", s.wait_log("apps: page 2 of", since=True), s.since()[-200:])
    s.swipe(300, 400, 700, 400, wait=0); s.wait_log("apps: page 1 of", since=True)
    n = len(tlog(s)); s.press("Settings", wait=0)
    s.wait_log("open utilities"); s.wait_for(lambda: any(whole(u) for u in upds(s, n)), 4.0); shown(s)   # (drawn, then sent: waited for)
    enter = [u for u in upds(s, n) if whole(u)]
    s.press("Display & Sleep", wait=0.2); s.press("Display", wait=0); s.wait_log("open display"); shown(s)
    pill = [h[1:5] for h in s.seen().hots if h[0] == HOT_CENTER][-1]
    c = coloured(s)
    check("3b. text and controls are black and white (Settings › Display: no colour outside the header's battery)",
          s.seen().screen == "display" and all(inside((x, y, 0, 0), pill, 0) for x, y in c), f"{len(c)} coloured: {c[:3]}")

    def turns(count):
        """COUNT changes of screen (Display, and back from it): for each, whether the whole screen flashed"""
        out = []
        for _ in range(count):
            n = len(upds(s))
            s.back(wait=0) if s.seen().screen == "display" else s.press("Display", wait=0)
            s.wait_for(lambda: any(whole(u) for u in upds(s)[n:]), 3.0)
            out += [u[1] for u in upds(s)[n:] if whole(u)]
        return out

    def gap(f): i = f.index(True) if True in f else -1; return f.index(True, i + 1) - i if f.count(True) > 1 else 0

    s.press("4", wait=0); s.wait_log("a full flash every 4 screens"); four = turns(8)
    s.press("6", wait=0); s.wait_log("a full flash every 6 screens"); six = turns(12)
    check("4b. the full flash after a count of redraws that Settings changes: every 4th screen, then every 6th",
          gap(four) == 4 and gap(six) == 6, f"{four} {six}")
    s.mark(); n = len(tlog(s))
    s.swipe(300, 400, 700, 400, wait=0.4); s.swipe(700, 400, 300, 400, wait=0.4)
    stayed = s.seen().screen == "display" and "open " not in s.since() and not upds(s, n)
    s.back(wait=0)
    check("5b. no swipe goes back; Back is a button", stayed and s.wait_for(lambda: s.seen().screen == "utilities"), s.since()[-200:])

    def turned(y, y2, tile):
        """A swipe from Y to Y2 in Settings, whose groups a swipe up and down turns: the group that has TILE came, and
        nothing of the system's did"""
        s.mark(); s.swipe(400, y, 400, y2, wait=0)
        return s.wait_for(lambda: tile in s.seen().words(), 3.0) and s.seen().screen == "utilities" and "home:" not in s.since() and "status:" not in s.since()

    check("5f. a swipe up from the foot of the screen is the app's (Settings: its next group)", turned(740, 300, "Keyboard"), s.since()[-200:])
    check("5g. a swipe down that starts below the top edge is the app's (the group before), not Home", turned(150, 600, "Screensaver"), s.since()[-200:])
    s.mark(); s.swipe(400, 20, 400, 160, wait=0.2)
    at = s.seen().screen
    check("5h. a swipe down from the top edge that is short is not Home", at == "utilities" and "home:" not in s.since(), f"{at} {s.since()[-200:]}")
    s.press("Display & Sleep", wait=0.2)
    s.press("Display", wait=0); s.wait_for(lambda: s.seen().screen == "display")
    s.mark(); x, y = s.seen().hot(HOT_CENTER); n = len(tlog(s))
    s.swipe(x, y, x, y + 300, wait=0)
    check("5c. a swipe down that starts over the control center opens it",
          s.wait_log("status: control center opened", since=True) and "home:" not in s.since() and s.seen().screen == "status", s.since()[-200:])
    s.wait_for(lambda: any(whole(u) for u in upds(s, n)), 3.0); shown(s); s.wait_for(lambda: False, 0.5)
    came = upds(s, n)
    came = came[next((i for i, u in enumerate(came) if whole(u)), 0):]   # (before it: the press on the header's control, undone)
    check("1c2. the control center comes in one change of the screen: its drawer and what is blurred under it together",
          len(came) == 1 and whole(came[0]), came)
    batt, c = control(s, "Battery"), coloured(s)
    check("3d. a control is in colour only where the colour means something: in the control center, the battery alone",
          c and all(inside((x, y, 0, 0), batt, 0) for x, y in c), f"{len(c)} coloured, the battery at {batt}: {c[:3]}")
    s.tap(100, 700, wait=0)   # (below the control center: it closes)
    s.wait_for(lambda: s.seen().screen == "display")
    s.mark(); n = len(tlog(s))
    s.swipe(400, 20, 400, 420, wait=0)
    home = s.wait_log("home: a swipe down from the top edge over display", since=True) and s.wait_for(lambda: s.seen().screen == "apps")
    check("5d. a swipe down goes Home", home, s.since()[-200:])
    leave = [u for u in upds(s, n) if whole(u)]
    check("4a. the full flash on entering and on leaving an app", len(enter) == 1 and enter[0][1] and len(leave) == 1 and leave[0][1], f"{enter} {leave}")
finally:
    s.close()

# ---- 5. the system's two swipes over an app started by itself, which draws the control center's place itself (Block Clock:
#         it has no header) ----
SLOT = 3   # vibe/blockclock/main.py's id for that place (HOT_STATUS), which has no words
s = slate("blockclock")
try:
    up = s.wait_log("pyapp blockclock: first frame", 10.0)
    x, y = s.seen().hot(SLOT) or (900, 40)
    s.mark(); s.swipe(x, y, x, y + 300, wait=0)
    check("5i. a swipe down over the control center opens it where an app draws its place itself, too",
          up and s.wait_log("status: control center opened", since=True) and "home:" not in s.since() and s.seen().screen == "status", s.since()[-200:])
    s.tap(100, 700, wait=0)   # (below the control center: it closes)
    s.wait_for(lambda: s.seen().screen == "blockclock")
    s.mark(); s.swipe(400, 20, 400, 420, wait=0)
    home = s.wait_log("home: a swipe down from the top edge over blockclock", since=True) and s.wait_for(lambda: s.seen().screen == "apps")
    if home: s.press("Settings", wait=0)
    check("5j. an app started by itself: a swipe down goes Home all the same, Apps in its place (a tile of it opens)",
          home and "status:" not in s.since() and s.wait_log("open utilities", since=True), s.since()[-300:])
finally:
    s.close()

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
