#!/usr/bin/env python3
"""
tools/make-photos-icon.py — candidates for Photos' tile (docs/proposal-debate.md part 4; the user, 2026-11-30:
"Perhaps Hokusai's Great Wave but as a large, tilted poleroid photo? So we get that it's a photos app, and there's
artwork"): a white polaroid card (the thick bottom margin), large, tilted, its print the wave in greys, on the tile's
black. 124 px grey, as icons/socrates.png (the tile on the Basic's panel); the print's greys stretched 1–99.5 %.

  python make-photos-icon.py WAVE.jpg OUT_DIR      (Pillow: a venv in the scratchpad, not the system's Python)
WAVE.jpg: Hokusai, Under the Wave off Kanagawa, the Met's Open Access photo (CC0, JP1847) from Wikimedia Commons:
  https://upload.wikimedia.org/wikipedia/commons/thumb/0/0a/The_Great_Wave_off_Kanagawa.jpg/1280px-The_Great_Wave_off_Kanagawa.jpg
  (1280x883, sha256 82a97a09f95ce3f20ed56e2e98cea620583fb11f4b821a08c3e198dacd7fbb14)
Writes OUT_DIR/photos-A.png … (each a candidate; the user picks one, which becomes rossini/icons/photos.png) and
OUT_DIR/photos-sheet.png (all of them, 3× and at the tile's size, on white, to look at).
"""
import sys
from PIL import Image, ImageDraw, ImageFont, ImageOps

src, out = sys.argv[1], sys.argv[2]
wave = Image.open(src).convert("L")
S, K = 124, 4                       # the tile, and the supersampling
CRESTS = {"crest": (60, 40, 720, 700), "fuji": (230, 150, 960, 880), "whole": (0, 0, 1280, 883)}

def card(crop, tilt, w=0.80, behind=False):
    T = S * K
    tile = Image.new("L", (T, T), 0)
    def one(angle, shade=255):
        cw = int(T * w); ch = int(cw * 1.2)
        c = Image.new("L", (cw, ch), shade)
        m = int(cw * 0.07)
        pw, ph = cw - 2 * m, int(ch - m - cw * 0.26)
        p = ImageOps.fit(wave.crop(CRESTS[crop]), (pw, ph), Image.LANCZOS)
        p = ImageOps.autocontrast(p, cutoff=(1, 0.5))
        c.paste(p, (m, m))
        ImageDraw.Draw(c).rectangle([m, m, m + pw - 1, m + ph - 1], outline=90, width=K)
        mask = Image.new("L", c.size, 255)
        return c.rotate(angle, expand=True, resample=Image.BICUBIC), mask.rotate(angle, expand=True, resample=Image.BICUBIC)
    if behind:
        c, m = one(tilt + 16, 200)
        tile.paste(c, ((T - c.width) // 2 + T // 14, (T - c.height) // 2 - T // 30), m)
    c, m = one(tilt)
    tile.paste(c, ((T - c.width) // 2, (T - c.height) // 2), m)
    return tile.resize((S, S), Image.LANCZOS)

CANDS = [("A", "crest", -6, 0.80, False), ("B", "crest", -10, 0.78, False), ("C", "fuji", -10, 0.78, False),
         ("D", "fuji", -14, 0.76, False), ("E", "crest", -8, 0.72, True), ("F", "whole", -8, 0.80, False)]
imgs = []
for name, crop, tilt, w, behind in CANDS:
    im = card(crop, tilt, w, behind)
    im.save(f"{out}/photos-{name}.png")
    imgs.append((name, im))
# the sheet: each at 3× with its rounded tile corners, and at the tile's own size under it
Z, pad = 3, 24
sheet = Image.new("L", (pad + len(imgs) * (S * Z + pad), pad + S * Z + pad + S + pad + 30), 255)
d = ImageDraw.Draw(sheet)
def rounded(im, r):
    m = Image.new("L", im.size, 0)
    ImageDraw.Draw(m).rounded_rectangle([0, 0, im.width - 1, im.height - 1], r, fill=255)
    return m
for i, (name, im) in enumerate(imgs):
    x = pad + i * (S * Z + pad)
    big = im.resize((S * Z, S * Z), Image.NEAREST)
    sheet.paste(big, (x, pad), rounded(big, int(S * Z * 0.24)))
    sheet.paste(im, (x + (S * Z - S) // 2, pad + S * Z + pad), rounded(im, int(S * 0.24)))
    d.text((x + S * Z // 2 - 4, pad + S * Z + pad + S + 8), name, fill=0)
sheet.save(f"{out}/photos-sheet.png")
print("wrote", ", ".join(f"photos-{n}.png" for n, _ in imgs), "and photos-sheet.png in", out)
