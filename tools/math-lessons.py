#!/usr/bin/env python3
"""
tools/math-lessons.py [APP] — the lesson cards of the Math app (or of APP, another py/study.py app: logic): each
lessons/NAME.py run here (cyberslate-texd: tools/build-texd.sh .build/cyberslate), its last frame kept as the card's picture
and its length, in lessons/NAME.json (kept in the repo: the Kindle doesn't make them). Run after changing a lesson.
"""
import json, os, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = sys.argv[1] if len(sys.argv) > 1 else "math"
sys.path[:0] = [f"{ROOT}/py", f"{ROOT}/pyapps/{APP}"]
import scene  # noqa: E402

ld = f"{ROOT}/pyapps/{APP}/lessons"
CAP_H, HEADER_H = 170.0, 88.0
aspect = (1024 - HEADER_H - 4 - CAP_H) / 758   # (main.py's BOX_CAP)
for f in sorted(os.listdir(ld)):
    if not f.endswith(".py") or f.startswith("."): continue
    sc = scene.Scene(aspect=aspect).run(open(os.path.join(ld, f)).read())
    if sc.errors: sys.exit("%s: %s" % (f, sc.errors[:3]))
    j = {"thumb": scene.frame_json(sc.frames[-1], 2), "secs": round(sum(1.0 / scene.FPS + x.hold for x in sc.frames))}
    with open(os.path.join(ld, f[:-3] + ".json"), "w") as o: json.dump(j, o, separators=(",", ":"))
    print("%-16s %3d frames, %3d s, card %d KB" % (f, len(sc.frames), j["secs"], os.path.getsize(os.path.join(ld, f[:-3] + ".json")) // 1024))
