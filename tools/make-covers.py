#!/usr/bin/env python3
"""Draw the Library covers of the Kindle Basic 2024's apps, and write their scriptlets.

Chat: a dark book with the title, a small neural network (every node joined to the next layer, the
lines in the greys of their weights) and a matrix multiplication A × B = C as bracketed grids of
grey cells, with one row of A, one column of B and the cell of C they make outlined.
Calendar: the same kind of book with five weeks from this one (its row outlined, today a disc, a
month beginning, a few event bars) and a short to-do list (circles, a tick, ≡ handles).
SSH: the whole cover a terminal, with a login (a big SSH banner) and a few commands (2026-10-30; was a small
terminal and a key).
8-bit grey, 560x800 like the launcher's cover; drawn at 4x and scaled down for smooth e-ink edges.

The Basic 2024's jailbreak reads a scriptlet's cover from its header as a data URI
(`# Icon: data:image/png;base64,…`; its sh_integration_extractor decodes it into the item's
.sdr/icon.png), so the scriptlet carries the picture.

    PY=<python with Pillow> tools/make-covers.py [chat|calendar|ssh …]
    writes rossini/icons/<app>.png and scriptlets/<app>.sh (all three, or the ones named). Only ssh.sh is
    deployed (documents/ssh.sh); Chat's and Calendar's are kept in the repo (the user, 2026-10-30: the Library
    items caused trouble; the two-finger hold opens the apps now).
"""
import base64
import io
import os
import random
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONTS = os.path.join(ROOT, "rossini", "fonts")
W, H = 560, 800
S = 4

INK = 24        # the cover
FRAME = 78
TITLE = 242
SUB = 168
NODE = 236
CELL_LO, CELL_HI = 70, 215


def u(v):
    return int(round(v * S))


def font(name, px):
    return ImageFont.truetype(os.path.join(FONTS, name), u(px))


def network(d, rnd, x0, x1, y0, y1):
    layers = [4, 6, 6, 3]
    xs = [x0 + (x1 - x0) * i / (len(layers) - 1) for i in range(len(layers))]
    pts = []
    for x, n in zip(xs, layers):
        gap = (y1 - y0) / max(n, 6)
        top = (y0 + y1) / 2 - gap * (n - 1) / 2
        pts.append([(x, top + gap * k) for k in range(n)])
    for a, b in zip(pts, pts[1:]):   # the weights: darker = weaker
        for p in a:
            for q in b:
                g = rnd.choice([58, 70, 85, 105, 130, 160, 200])
                w = 1.4 if g < 110 else 2.2
                d.line((u(p[0]), u(p[1]), u(q[0]), u(q[1])), fill=g, width=u(w))
    r = 12
    for li, layer in enumerate(pts):
        for (x, y) in layer:
            d.ellipse((u(x - r - 3), u(y - r - 3), u(x + r + 3), u(y + r + 3)), fill=INK)
            if li in (0, len(pts) - 1):
                d.ellipse((u(x - r), u(y - r), u(x + r), u(y + r)), fill=NODE)
            else:
                d.ellipse((u(x - r), u(y - r), u(x + r), u(y + r)), outline=NODE, width=u(3.2))


def brackets(d, x, y, w, h, color):
    t, lip = 3.2, 9
    for side in (0, 1):
        bx = x - 8 if side == 0 else x + w + 8
        dx = lip if side == 0 else -lip
        d.line((u(bx), u(y - 6), u(bx), u(y + h + 6)), fill=color, width=u(t))
        for yy in (y - 6, y + h + 6):
            d.line((u(bx), u(yy), u(bx + dx), u(yy)), fill=color, width=u(t))


def matrix(d, rnd, x, y, rows, cols, cell, gap, hl_row=None, hl_col=None, hl_cell=None):
    w, h = cols * cell + (cols - 1) * gap, rows * cell + (rows - 1) * gap
    for r in range(rows):
        for c in range(cols):
            cx, cy = x + c * (cell + gap), y + r * (cell + gap)
            g = rnd.randint(CELL_LO, CELL_HI)
            if hl_cell == (r, c):
                g = 245
            d.rectangle((u(cx), u(cy), u(cx + cell), u(cy + cell)), fill=g)
    lw = 2.6
    if hl_row is not None:
        d.rectangle((u(x - 3), u(y + hl_row * (cell + gap) - 3), u(x + w + 3), u(y + hl_row * (cell + gap) + cell + 3)),
                    outline=255, width=u(lw))
    if hl_col is not None:
        d.rectangle((u(x + hl_col * (cell + gap) - 3), u(y - 3), u(x + hl_col * (cell + gap) + cell + 3), u(y + h + 3)),
                    outline=255, width=u(lw))
    if hl_cell is not None:
        r, c = hl_cell
        cx, cy = x + c * (cell + gap), y + r * (cell + gap)
        d.rectangle((u(cx - 3), u(cy - 3), u(cx + cell + 3), u(cy + cell + 3)), outline=255, width=u(lw))
    brackets(d, x, y, w, h, NODE)
    return w, h


def draw_chat():
    rnd = random.Random(1729)
    im = Image.new("L", (u(W), u(H)), INK)
    d = ImageDraw.Draw(im)
    d.rectangle((u(18), u(18), u(W - 18), u(H - 18)), outline=FRAME, width=u(2))

    d.text((u(46), u(52)), "Chat", font=font("IBMPlexSans-Bold.ttf", 118), fill=TITLE)
    d.text((u(50), u(196)), "a conversation with a model", font=font("IBMPlexSans-Regular.ttf", 25), fill=SUB)

    network(d, rnd, 92, 468, 268, 520)

    # A (3x4) × B (4x2) = C (3x2), centred: a row of A and a column of B make a cell of C
    cell, gap, y, sp = 22, 6, 598, 76
    span = lambda n: n * cell + (n - 1) * gap
    x = (W - (span(4) + sp + span(2) + sp + span(2))) / 2
    aw, ah = matrix(d, rnd, x, y, 3, 4, cell, gap, hl_row=1)
    op = font("IBMPlexSans-Regular.ttf", 36)
    d.text((u(x + aw + sp / 2 - 11), u(y + ah / 2 - 26)), "×", font=op, fill=NODE)
    bx = x + aw + sp
    bw, bh = matrix(d, rnd, bx, y - (span(4) - ah) / 2, 4, 2, cell, gap, hl_col=0)
    d.text((u(bx + bw + sp / 2 - 11), u(y + ah / 2 - 26)), "=", font=op, fill=NODE)
    matrix(d, rnd, bx + bw + sp, y, 3, 2, cell, gap, hl_cell=(1, 0))

    d.text((u(56), u(H - 76)), "y = softmax(W·x + b)", font=font("IBMPlexMono-Regular.ttf", 21), fill=SUB)
    return im.resize((W, H), Image.LANCZOS)


def draw_calendar():
    rnd = random.Random(31)
    im = Image.new("L", (u(W), u(H)), INK)
    d = ImageDraw.Draw(im)
    d.rectangle((u(18), u(18), u(W - 18), u(H - 18)), outline=FRAME, width=u(2))
    d.text((u(46), u(52)), "Calendar", font=font("IBMPlexSans-Bold.ttf", 98), fill=TITLE)
    d.text((u(50), u(176)), "the weeks ahead, and what to do", font=font("IBMPlexSans-Regular.ttf", 25), fill=SUB)

    # five weeks from this one: this week's row outlined, its past days dim, today a disc
    gx, gy, cw, rh, today_col = 52, 250, 65.1, 58, 4
    small, num = font("IBMPlexSans-Regular.ttf", 15), font("IBMPlexSans-Bold.ttf", 17)
    for c, wd in enumerate("SMTWTFS"):
        d.text((u(gx + c * cw + cw / 2 - 5), u(gy - 26)), wd, font=small, fill=SUB)
    day = 25
    for r in range(5):
        for c in range(7):
            x, y = gx + c * cw, gy + r * rh
            if r == 0 and c < today_col:
                d.rectangle((u(x), u(y), u(x + cw), u(y + rh)), fill=40)
            d.rectangle((u(x), u(y), u(x + cw), u(y + rh)), outline=62, width=u(1.2))
            label = "Nov 1" if day == 32 else str(day if day <= 31 else day - 31)
            if r == 0 and c == today_col:
                d.ellipse((u(x + 4), u(y + 4), u(x + 30), u(y + 30)), fill=NODE)
                d.text((u(x + 8), u(y + 7)), label, font=num, fill=INK)
            else:
                d.text((u(x + 6), u(y + 6)), label, font=num, fill=TITLE if day == 32 else (120 if r == 0 and c < today_col else NODE))
            day += 1
    d.rectangle((u(gx - 3), u(gy - 3), u(gx + 7 * cw + 3), u(gy + rh + 3)), outline=255, width=u(3))
    for (r, c0, c1, g) in ((0, 5, 6, 200), (1, 1, 3, 150), (2, 4, 4, 185), (3, 0, 1, 130), (4, 2, 5, 170)):
        x0, x1, y = gx + c0 * cw + 5, gx + (c1 + 1) * cw - 5, gy + r * rh + 36
        d.rounded_rectangle((u(x0), u(y), u(x1), u(y + 13)), radius=u(5), fill=g)

    # a short to-do list
    ty = 580
    for i, (done, w) in enumerate(((False, 300), (True, 250), (False, 330))):
        y = ty + i * 52
        cx, cy = 74, y + 18
        if done:
            d.ellipse((u(cx - 15), u(cy - 15), u(cx + 15), u(cy + 15)), fill=NODE)
            d.line((u(cx - 8), u(cy + 1), u(cx - 2), u(cy + 7)), fill=INK, width=u(3.4))
            d.line((u(cx - 2), u(cy + 7), u(cx + 9), u(cy - 6)), fill=INK, width=u(3.4))
        else:
            d.ellipse((u(cx - 14), u(cy - 14), u(cx + 14), u(cy + 14)), outline=NODE, width=u(3))
        bar = 110 if done else 205
        d.rounded_rectangle((u(108), u(cy - 6), u(108 + w), u(cy + 6)), radius=u(6), fill=bar)
        if done:
            d.line((u(100), u(cy), u(116 + w), u(cy)), fill=SUB, width=u(2.4))
        for k in (-1, 0, 1):
            d.line((u(468), u(cy + k * 8), u(498), u(cy + k * 8)), fill=SUB, width=u(2.6))
    return im.resize((W, H), Image.LANCZOS)


def draw_ssh():
    """the whole cover is a terminal: its window bar, a session in it (a login with a big SSH banner, then a few
    commands and what they print), the cursor at the end"""
    im = Image.new("L", (u(W), u(H)), 14)
    d = ImageDraw.Draw(im)
    d.rectangle((0, 0, u(W), u(52)), fill=36)   # the window bar
    d.line((0, u(52), u(W), u(52)), fill=FRAME, width=u(2))
    for i in range(3):
        cx = 26 + i * 24
        d.ellipse((u(cx - 7), u(19), u(cx + 7), u(33)), outline=NODE, width=u(2.4))
    bar = font("IBMPlexMono-Regular.ttf", 19)
    t = "root@cyberslate: ~"
    d.text((u(W / 2) - d.textlength(t, font=bar) / 2, u(14)), t, font=bar, fill=SUB)

    mono = font("IBMPlexMono-Regular.ttf", 20)
    bold = font("IBMPlexMono-Bold.ttf", 20)
    x, y, lh = 26, 74, 31

    def cmd(p, t):   # a prompt and what was typed
        nonlocal y
        d.text((u(x), u(y)), p, font=bold, fill=NODE)
        d.text((u(x + 26), u(y)), t, font=mono, fill=TITLE)
        y += lh

    def out(t):   # what it printed
        nonlocal y
        d.text((u(x), u(y)), t, font=mono, fill=SUB)
        y += lh

    cmd("$", "ssh -p 2222 root@cyberslate.local")
    d.text((u(x - 6), u(y - 10)), "SSH", font=font("IBMPlexMono-Bold.ttf", 150), fill=TITLE)   # the login banner
    y += 168
    out("Kindle Basic 2024 \u00b7 5.19.6 \u00b7 armv7l")
    cmd("#", "uptime")
    out(" 11:05:12 up 12:20,  load 0.24")
    cmd("#", "df -h /mnt/us | tail -1")
    out("fsp   6.6G  1.4G  5.2G  21% /mnt/us")
    cmd("#", "ls /mnt/us/rossini")
    out("bin  cache  chats  config  logs")
    cmd("#", "cat /proc/loadavg")
    out("0.24 0.31 0.27 1/249 3112")
    cmd("#", "tail -1 logs/watch.txt")
    out("watch: two fingers held: the apps")
    cmd("#", "date")
    out("Fri Oct 30 11:05:31 PDT 2026")
    cmd("#", "whoami")
    out("root")
    d.text((u(x), u(y)), "#", font=bold, fill=NODE)
    d.rectangle((u(x + 26), u(y + 3), u(x + 38), u(y + 25)), fill=NODE)   # the cursor
    return im.resize((W, H), Image.LANCZOS)


def draw_chit():
    """the credit chit's door on the PW4 (2026-11-12): "Enter the Matrix, Neo" over a slate of a device, its screen
    raining code around a QR-like block of ecash and a balance; drawn, not a picture from anywhere"""
    rnd = random.Random(1999)
    im = Image.new("L", (u(W), u(H)), 10)
    d = ImageDraw.Draw(im)
    title = font("Audiowide-Regular.ttf", 64)
    small = font("Audiowide-Regular.ttf", 30)
    t = "Enter the"
    d.text((u(W / 2) - d.textlength(t, font=small) / 2, u(40)), t, font=small, fill=SUB)
    t = "MATRIX,"
    d.text((u(W / 2) - d.textlength(t, font=title) / 2, u(78)), t, font=title, fill=TITLE)
    t = "Neo"
    d.text((u(W / 2) - d.textlength(t, font=small) / 2, u(160)), t, font=small, fill=SUB)

    # the slate: a body with a bevel, a thick chin, the screen inset
    bx0, by0, bx1, by1 = 120, 225, 440, 720
    d.rounded_rectangle((u(bx0 + 8), u(by0 + 10), u(bx1 + 8), u(by1 + 10)), radius=u(30), fill=4)   # its shadow
    d.rounded_rectangle((u(bx0), u(by0), u(bx1), u(by1)), radius=u(30), fill=58, outline=120, width=u(2.5))
    d.rounded_rectangle((u(bx0 + 7), u(by0 + 7), u(bx1 - 7), u(by1 - 7)), radius=u(24), outline=34, width=u(2))
    sx0, sy0, sx1, sy1 = bx0 + 22, by0 + 24, bx1 - 22, by1 - 64
    d.rectangle((u(sx0), u(sy0), u(sx1), u(sy1)), fill=6)
    # code rain in the screen: columns of characters fading up from a bright head
    mono = font("IBMPlexMono-Bold.ttf", 15)
    chars = "0123456789ABCDEF<>+*=:$#"
    for cx in range(sx0 + 6, sx1 - 10, 15):
        head = rnd.uniform(sy0 + 40, sy1 + 60)
        length = rnd.uniform(90, 300)
        y = sy0 + 4
        while y < sy1 - 16:
            dist = head - y
            if 0 <= dist <= length:
                g = int(230 - 190 * dist / length)
                d.text((u(cx), u(y)), rnd.choice(chars), font=mono, fill=g)
            y += 18
    # a QR-like block of ecash in the middle, on a white plate
    q, cell = 21, 7
    qw = q * cell
    qx, qy = (sx0 + sx1) / 2 - qw / 2, sy0 + 92
    d.rectangle((u(qx - 12), u(qy - 12), u(qx + qw + 12), u(qy + qw + 12)), fill=236)
    def finder(x, y):
        d.rectangle((u(x), u(y), u(x + 7 * cell), u(y + 7 * cell)), fill=10)
        d.rectangle((u(x + cell), u(y + cell), u(x + 6 * cell), u(y + 6 * cell)), fill=236)
        d.rectangle((u(x + 2 * cell), u(y + 2 * cell), u(x + 5 * cell), u(y + 5 * cell)), fill=10)
    for r in range(q):
        for c in range(q):
            if (r < 8 and c < 8) or (r < 8 and c >= q - 8) or (r >= q - 8 and c < 8):
                continue
            if rnd.random() < 0.5:
                d.rectangle((u(qx + c * cell), u(qy + r * cell), u(qx + (c + 1) * cell), u(qy + (r + 1) * cell)), fill=10)
    finder(qx, qy), finder(qx + (q - 7) * cell, qy), finder(qx, qy + (q - 7) * cell)
    bal = font("Audiowide-Regular.ttf", 26)
    t = "21,000 sat"
    tw = d.textlength(t, font=bal)
    yb = qy + qw + 34
    d.rectangle((u((sx0 + sx1) / 2) - tw / 2 - u(10), u(yb - 4), u((sx0 + sx1) / 2) + tw / 2 + u(10), u(yb + 36)), fill=6)
    d.text((u((sx0 + sx1) / 2) - tw / 2, u(yb)), t, font=bal, fill=TITLE)
    # the chin: a home dimple
    cy = (sy1 + by1) / 2
    d.ellipse((u((bx0 + bx1) / 2 - 13), u(cy - 13), u((bx0 + bx1) / 2 + 13), u(cy + 13)), outline=120, width=u(2.5))
    sub = font("IBMPlexMono-Regular.ttf", 19)
    t = "credit chit · ecash"
    d.text((u(W / 2) - d.textlength(t, font=sub) / 2, u(752)), t, font=sub, fill=SUB)
    return im.resize((W, H), Image.LANCZOS)


APPS = [
    ("chat", "Chat", draw_chat, "the same as ;bot in the search bar"),
    ("calendar", "Calendar", draw_calendar, "with its To-do and Journal tabs; the same as ;cal in the search bar"),
    ("ssh", "SSH", draw_ssh, "SSH on and off; turning it on turns Wi-Fi on too"),
    ("chit", "Enter the Matrix, Neo", draw_chit, "the credit chit, on the PW4, PW2 and Oasis 3"),
]


def main():
    only = sys.argv[1:]   # (names: just those; the kept covers stay byte for byte)
    for app, name, draw, what in APPS:
        if only and app not in only:
            continue
        im = draw()
        png = os.path.join(ROOT, "rossini", "icons", app + ".png")
        os.makedirs(os.path.dirname(png), exist_ok=True)
        im.save(png, optimize=True)
        buf = io.BytesIO()
        im.save(buf, format="PNG", optimize=True)
        data = base64.b64encode(buf.getvalue()).decode()
        sh = os.path.join(ROOT, "scriptlets", app + ".sh")
        with open(sh, "w") as f:
            f.write("#!/bin/sh\n# Name: %s\n# Author: kindle-hacking\n" % name)
            f.write("# Icon: data:image/png;base64," + data + "\n")
            f.write("# DontUseFBInk\n#\n")
            if app == "chit":   # (the other Kindles: their own launcher, docs/plan-credit-chit.md)
                f.write("# The credit chit, from the Library (%s).\n" % what)
                f.write("# Generated by tools/make-covers.py (the cover is rossini/icons/chit.png, embedded above).\n")
                f.write("# Deployed as /mnt/us/documents/chit.sh. Detached: the chit starts at once and shows itself once\n")
                f.write("# the Library is back in front, over it.\n\n")
                f.write("setsid sh /mnt/us/chit/launch.sh chit library > /dev/null 2>&1 < /dev/null &\n")
                print(png, os.path.getsize(png), "bytes;", sh, os.path.getsize(sh), "bytes")
                continue
            f.write("# The Kindle Basic 2024's %s, from the Library (%s).\n" % (name, what))
            f.write("# Generated by tools/make-covers.py (the cover is rossini/icons/%s.png, embedded above).\n" % app)
            f.write("# Deployed as /mnt/us/documents/%s.sh. Detached: the app starts at once and shows itself once\n" % app)
            f.write("# the Library is back in front (it is as the jailbreak's launcher quits), over it.\n\n")
            f.write("setsid sh /mnt/us/rossini/launch.sh %s library > /dev/null 2>&1 < /dev/null &\n" % app)
        print(png, os.path.getsize(png), "bytes;", sh, os.path.getsize(sh), "bytes")


if __name__ == "__main__":
    main()
