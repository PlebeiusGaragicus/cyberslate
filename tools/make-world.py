#!/usr/bin/env python3
"""make-world.py — the world map Night Shift's location picker draws (rossini/icons/world.png), 2026-11-13.

    VENV/bin/python -I tools/make-world.py LAND.geojson rossini/icons/world.png

LAND.geojson: Natural Earth's 1:110m land (public domain), ne_110m_land.geojson from
github.com/nvkelso/natural-earth-vector (geojson/). Needs Pillow (a venv in the session scratchpad).
Equirectangular, longitude -180..180 across, latitude 75 N .. 58 S down (app_nightshift.c's MAP_N, MAP_S):
987 x 365 px (698 design units on the Kindle Basic's 1072-px panel). Land grey (0xB0), sea white; drawn 4x and
shrunk, so the coasts are smooth before the app dithers it to the panel's 16 greys.
"""
import json, sys
from PIL import Image, ImageDraw

N, S, W_PX, SS = 75.0, -58.0, 987, 4
H_PX = round(W_PX * (N - S) / 360)
src, out = sys.argv[1], sys.argv[2]
w, h = W_PX * SS, H_PX * SS
im = Image.new("L", (w, h), 255)
d = ImageDraw.Draw(im)
xy = lambda lon, lat: ((lon + 180) / 360 * w, (N - lat) / (N - S) * h)
for f in json.load(open(src))["features"]:
    g = f["geometry"]
    polys = g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]]
    for poly in polys:
        d.polygon([xy(*p[:2]) for p in poly[0]], fill=0xB0)
        for hole in poly[1:]:
            d.polygon([xy(*p[:2]) for p in hole], fill=255)
im.resize((W_PX, H_PX), Image.LANCZOS).save(out, optimize=True)
print(f"{out}: {W_PX} x {H_PX}")
