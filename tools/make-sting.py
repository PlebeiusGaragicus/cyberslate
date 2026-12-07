#!/usr/bin/env python3
"""
tools/make-sting.py OUT — the demo reel's ending: CYBERSLATE built up on the screen piece by piece, each piece slammed in
with a bang or a pop (the user, 2026-12-05: "Cyber is bold white with black outline and looks cyberpunk and slate is
more bold black italics with elements that add to the screen one after another and fill it in with a bang and a pop").

Frames for the Kindle's panel (1072 x 1448, grey; drawn at twice the size and shrunk), a few a second as e-ink can show
them: OUT/NNNNNN.png (ms), frames.tsv, sfx.wav (its bangs, pops and a rise, made with sox), reel.mp4 (the frames with
the sound: tools/krecord.py's stitch). Fonts are the repository's own (OFL): Audiowide for CYBER, IBM Plex Sans Bold
slanted for slate, Plex Mono for the small print. Needs Pillow, sox, ffmpeg.
"""
import math, os, random, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from PIL import Image, ImageChops, ImageDraw, ImageFont
import krecord

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
F = f"{ROOT}/device/fonts"
W, H, S = 1072, 1448, 2            # the panel; drawn at S times
BLACK, WHITE, GREY, LIGHT = 0, 255, 120, 200
TAG = "SOFTWARE, MADE ON DEMAND"


def font(name, px): return ImageFont.truetype(f"{F}/{name}", px * S)


def stripes(d, y0, y1, x1):        # hazard band, from the left edge to x1
    d.rectangle((0, y0 * S, x1 * S, y1 * S), fill=BLACK)
    for x in range(-200, x1 + 200, 56):
        d.polygon([((x) * S, y1 * S), ((x + 28) * S, y1 * S), ((x + 28 + (y1 - y0)) * S, y0 * S), ((x + (y1 - y0)) * S, y0 * S)], fill=WHITE)
    d.rectangle((x1 * S, y0 * S, W * S, y1 * S), fill=WHITE)
    d.line((0, y1 * S + 6 * S, x1 * S, y1 * S + 6 * S), fill=BLACK, width=3 * S)


def bracket(d, k, grow=1.0):       # corner k: 0 top left, 1 top right, 2 bottom left, 3 bottom right
    m, L, t = 36, int(150 * grow), 14
    x = m if k in (0, 2) else W - m
    y = 230 if k in (0, 1) else H - m
    sx, sy = (1 if k in (0, 2) else -1), (1 if k in (0, 1) else -1)
    for a, b in (((x, y), (x + sx * L, y)), ((x, y), (x, y + sy * L))):
        d.line((a[0] * S, a[1] * S, b[0] * S, b[1] * S), fill=BLACK, width=t * S)
    d.rectangle(((x + sx * 26 - 7) * S, (y + sy * 26 - 7) * S, (x + sx * 26 + 7) * S, (y + sy * 26 + 7) * S), fill=BLACK)


TRACES = [  # circuit traces: (points, node at the end), drawn in three steps
    [(0, 330), (150, 330), (210, 390), (330, 390)], [(W, 330), (900, 330), (840, 270), (700, 270)],
    [(0, 1010), (110, 1010), (170, 950), (215, 950)], [(W, 1010), (962, 1010), (902, 950), (857, 950)],
    [(80, 1448), (80, 1240), (160, 1160), (260, 1160)], [(W - 80, 1448), (W - 80, 1240), (W - 160, 1160), (W - 260, 1160)],
]


def trace(d, pts, frac):
    segs = list(zip(pts, pts[1:]))
    total = sum(math.dist(a, b) for a, b in segs)
    left = total * frac
    for a, b in segs:
        L = math.dist(a, b)
        if left <= 0: break
        f = min(1, left / L)
        e = (a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f)
        d.line((a[0] * S, a[1] * S, e[0] * S, e[1] * S), fill=BLACK, width=6 * S)
        left -= L
    if frac >= 1:
        x, y = pts[-1]
        d.ellipse(((x - 13) * S, (y - 13) * S, (x + 13) * S, (y + 13) * S), fill=WHITE, outline=BLACK, width=6 * S)


def halftone(d, frac):             # dots growing toward the foot, the rows from the bottom up as FRAC grows
    top, bot = 1180, H
    rows = list(range(bot, top, -26))
    for i, y in enumerate(rows[:int(len(rows) * frac + 0.5)]):
        r = 11 * (y - top) / (bot - top)
        off = 13 if i % 2 else 0
        for x in range(off, W + 26, 26):
            if r > 1: d.ellipse(((x - r) * S, (y - r) * S, (x + r) * S, (y + r) * S), fill=BLACK)


def cyber(img, scale=1.0, dx=0, dy=0, tone=WHITE):
    """CYBER: white letters, a thick black outline, a hard black shadow down and right"""
    f = font("Audiowide-Regular.ttf", int(196 * scale))
    d = ImageDraw.Draw(img)
    tw = d.textlength("CYBER", font=f)
    x, y = (W * S - tw) / 2 + dx * S, (500 + dy) * S - (scale - 1) * 120 * S
    for o in range(16, 0, -2):   # an extrusion down and right, solid black
        d.text((x + o * S, y + o * S), "CYBER", font=f, fill=BLACK, stroke_width=11 * S, stroke_fill=BLACK)
    d.text((x, y), "CYBER", font=f, fill=tone, stroke_width=11 * S, stroke_fill=BLACK)


def slate(img, scale=1.0, dx=0, trail=False):
    """slate: heavy black italic (Plex Sans Bold, slanted), a white keyline so it sits on anything"""
    f = font("IBMPlexSans-Bold.ttf", int(250 * scale))
    tmp = Image.new("L", (W * S, 400 * S), 0)
    td = ImageDraw.Draw(tmp)
    tw = td.textlength("slate", font=f)
    x = (W * S - tw) / 2 + dx * S + 30 * S
    td.text((x, 20 * S), "slate", font=f, fill=255, stroke_width=10 * S, stroke_fill=128)
    tmp = tmp.transform(tmp.size, Image.AFFINE, (1, 0.24, -0.24 * 200 * S, 0, 1, 0), resample=Image.BICUBIC)
    ink = tmp.point(lambda v: 255 if v > 192 else 0)          # the letters
    key = tmp.point(lambda v: 255 if 64 < v <= 192 else 0)    # the white keyline around them
    y0 = 700 * S
    if trail:   # speed lines out to the right
        d = ImageDraw.Draw(img)
        for i, yy in enumerate((90, 150, 210, 270)):
            d.line(((W - 40 - i * 60) * S, y0 + yy * S, (W - 300 - i * 90) * S, y0 + yy * S), fill=BLACK, width=(10 - i * 2) * S)
    img.paste(WHITE, (0, y0), key)
    img.paste(BLACK, (0, y0), ink)


def sparks(d, n):                  # spikes bursting out around the wordmark
    cx, cy = W / 2, 690
    for k in range(n):
        if k == 6: continue   # (straight down would cut the tagline)
        a = -math.pi / 2 + k * 2 * math.pi / 12
        r0, r1 = (470, 530) if k % 2 else (480, 560)
        rx, ry = 1.0, 0.62
        d.line(((cx + math.cos(a) * r0 * rx) * S, (cy + math.sin(a) * r0 * ry) * S, (cx + math.cos(a) * r1 * rx) * S, (cy + math.sin(a) * r1 * ry) * S),
               fill=BLACK, width=(10 if k % 2 == 0 else 6) * S)


def tagline(d, n, cursor):
    f = font("IBMPlexMono-Bold.ttf", 40)
    t = TAG[:n]
    tw = d.textlength(TAG, font=f)
    x, y = (W * S - tw) / 2, 1030 * S
    d.rectangle((x - 18 * S, y - 12 * S, x + tw + 18 * S, y + 58 * S), fill=BLACK)
    d.text((x, y), t, font=f, fill=WHITE)
    if cursor:
        cx = x + d.textlength(t, font=f) + 4 * S
        d.rectangle((cx, y + 4 * S, cx + 22 * S, y + 50 * S), fill=WHITE)


def serial(d):
    f = font("IBMPlexMono-Bold.ttf", 26)
    d.text((60 * S, 190 * S), "CS-01 // EINK.OS", font=f, fill=BLACK)
    t = "REV.2026"
    d.text(((W - 90) * S - d.textlength(t, font=f), 190 * S), t, font=f, fill=BLACK)
    d.rectangle(((W - 78) * S, 196 * S, (W - 60) * S, 222 * S), fill=BLACK)   # a block cursor
    random.seed(7)
    x = 330
    while x < 742:   # a barcode between them
        w = random.choice((3, 5, 8))
        d.rectangle((x * S, 192 * S, (x + w) * S, 218 * S), fill=BLACK)
        x += w + random.choice((4, 6, 9))


def glitch(img, seed):
    """slices of the screen shifted sideways, one inverted: a frame of a bad signal"""
    random.seed(seed)
    out = img.copy()
    for _ in range(9):
        y = random.randrange(0, H * S - 80 * S)
        h = random.randrange(10, 70) * S
        dx = random.choice((-1, 1)) * random.randrange(20, 90) * S
        band = img.crop((0, y, W * S, y + h))
        if random.random() < 0.3: band = ImageChops.invert(band)
        out.paste(band, (dx, y))
    return out


def build():
    """the beats: (milliseconds it stays, the frame), with the sounds' times"""
    st = {"band": 0, "br": 0, "tr": 0.0, "ht": 0.0, "cyber": False, "slate": False, "sp": 0, "tag": -1, "serial": False}
    frames, sfx, t = [], [], [0]

    def base(**over):
        s = dict(st, **over)
        img = Image.new("L", (W * S, H * S), WHITE)
        d = ImageDraw.Draw(img)
        if s["ht"]: halftone(d, s["ht"])
        for p in TRACES:
            if s["tr"]: trace(d, p, s["tr"])
        if s["band"]: stripes(d, 90, 160, s["band"])
        if s["serial"]: serial(d)
        for k in range(s["br"]): bracket(d, k)
        if s["sp"]: sparks(d, s["sp"])
        if s["cyber"]: cyber(img)
        if s["slate"]: slate(img)
        if s["tag"] >= 0: tagline(d, s["tag"], s["tag"] < len(TAG))
        return img

    def show(img, ms, sound=None):
        if sound: sfx.append((t[0], sound))
        frames.append((t[0], img)); t[0] += ms

    show(Image.new("L", (W * S, H * S), BLACK), 260, "thump")                  # the bang: a black screen
    show(base(), 160)
    show(base(band=W // 2), 120, "whoosh"); st["band"] = W; show(base(), 220)  # the hazard band slides in
    for k in range(4): st["br"] = k + 1; show(base(), 150, "pop")             # the corners, one by one
    for f in (0.35, 0.7, 1.0): st["tr"] = f; show(base(), 140, "tick" if f == 1.0 else None)
    for f in (0.34, 0.67, 1.0): st["ht"] = f; show(base(), 110)
    st["serial"] = True; show(base(), 260, "pop")
    show(base(), 200, "rise")
    big = base(); cyber(big, scale=1.45, tone=GREY); show(big, 90)             # CYBER slams in: too big
    show(ImageChops.invert(base(cyber=True)), 110, "boom")                    # … the flash
    st["cyber"] = True; show(glitch(base(), 3), 90); show(glitch(base(), 4), 90); show(base(), 320)
    sl = base(); slate(sl, dx=260, trail=True); show(sl, 110, "whoosh")       # slate shoots in from the right
    sl = base(); slate(sl, scale=1.08); show(sl, 100, "pop")
    st["slate"] = True; show(base(), 300)
    for n in (4, 8, 12): st["sp"] = n; show(base(), 120, "pop" if n == 12 else "tick")
    for n in range(0, len(TAG) + 1, 4): st["tag"] = min(n, len(TAG)); show(base(), 75, "tick" if n % 8 == 0 else None)
    st["tag"] = len(TAG); show(base(), 400)
    show(ImageChops.invert(base()), 120, "boom")                              # the last bang
    show(glitch(base(), 9), 90)
    show(base(), 3000)
    return frames, sfx, t[0]


SOUNDS = {   # sox recipes, 48 kHz mono
    "thump": "synth 0.45 sine 90:28 fade 0 0.45 0.4 gain -2",
    "boom": "synth 0.7 sine 70:25 synth 0.7 brownnoise mix fade 0 0.7 0.65 gain -1",
    "whoosh": "synth 0.28 pinknoise fade q 0.1 0.28 0.18 highpass 900 gain -9",
    "pop": "synth 0.07 sine 1300:420 fade 0 0.07 0.06 gain -7",
    "tick": "synth 0.025 square 2400 fade 0 0.025 0.02 gain -18",
    "rise": "synth 0.5 sine 180:1600 fade q 0.4 0.5 0.06 gain -15",
}


def sound(out, sfx, total_ms):
    tmp = f"{out}/.sfx"
    os.makedirs(tmp, exist_ok=True)
    for k, r in SOUNDS.items():
        subprocess.run(f"sox -n -r 48000 -c 1 {tmp}/{k}.wav {r}", shell=True, check=True)
    parts = []
    for i, (ms, k) in enumerate(sfx):
        p = f"{tmp}/e{i:03d}.wav"
        subprocess.run(["sox", f"{tmp}/{k}.wav", p, "pad", "%.3f" % (ms / 1000), "%.3f" % 0], check=True)
        parts.append(p)
    subprocess.run(["sox", "-m", *parts, f"{tmp}/mix.wav", "norm", "-1"], check=True)
    subprocess.run(["sox", f"{tmp}/mix.wav", f"{out}/sfx.wav", "pad", "0", "%.3f" % 1, "trim", "0", "%.3f" % (total_ms / 1000)], check=True)
    for f in os.listdir(tmp): os.remove(f"{tmp}/{f}")
    os.rmdir(tmp)


def main(out):
    os.makedirs(out, exist_ok=True)
    for f in os.listdir(out):
        if f.endswith(".png") or f in ("frames.tsv", "reel.mp4", "sfx.wav"): os.remove(f"{out}/{f}")
    frames, sfx, total = build()
    rows = []
    for ms, img in frames:
        name = f"{ms:06d}.png"
        img.resize((W, H), Image.LANCZOS).save(f"{out}/{name}")
        rows.append((ms, name))
    with open(f"{out}/frames.tsv", "w") as f:
        f.write("ms\tfile\n" + "".join(f"{ms}\t{n}\n" for ms, n in rows))
    krecord.stitch(out)
    sound(out, sfx, total + 2000)
    v = f"{out}/reel.mp4"
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", v, "-i", f"{out}/sfx.wav", "-c:v", "copy", "-c:a", "aac", "-b:a", "160k",
                    "-shortest", f"{out}/.r.mp4"], check=True)
    os.replace(f"{out}/.r.mp4", v)
    print(f"{v}: {len(rows)} frames, {total / 1000:.1f} s, {len(sfx)} sounds")


if __name__ == "__main__":
    if len(sys.argv) != 2: sys.exit(__doc__)
    main(os.path.abspath(sys.argv[1]))
