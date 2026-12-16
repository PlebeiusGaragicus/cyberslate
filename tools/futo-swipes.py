#!/usr/bin/env python3
"""futo-swipes.py — FUTO's swipe dataset → a `kapps dict-eval` file.

    curl -L -o CACHE/test.jsonl https://huggingface.co/datasets/futo-org/swipe.futo.org/resolve/main/test.jsonl
    python3 -I tools/futo-swipes.py CACHE/test.jsonl OUT.txt N SEED
    CYBERSLATE_DIR=kapps CYBERSLATE_HOME=TMP CYBERSLATE_LOG=/dev/null BUILD/cyberslate-host dict-eval OUT.txt

The dataset (futo-org/swipe.futo.org on Hugging Face, MIT licence, ~1M English QWERTY swipes
volunteers made on phones) has normalised x/y in the letter area plus timestamps. FUTO's QWERTY
staggers its rows like ours (0, ½, 1½ keys), so x maps to 10 key pitches and y to the 3 letter
rows of the PW2 design canvas. N random swipes (SEED) go out as "word<TAB>n x y t …" (t in
centiseconds, like kinput). dict-eval prints top-1/top-3 accuracy and ms per swipe; DICT_SW_*
environment variables override dict.c's swipe weights for tuning.
"""
import json, random, sys
P = (758 - 12) / 10; KB_Y = 1024 - 398; Y0 = KB_Y + 10 + 42; R = 96
rows = open(sys.argv[1]).read().split("\n")
random.seed(int(sys.argv[4])); random.shuffle(rows)
n = 0
with open(sys.argv[2], "w") as f:
    for line in rows:
        if not line: continue
        d = json.loads(line)
        w, pts = d["word"], d["data"]
        if len(pts) < 2 or not w.isascii(): continue
        t0 = pts[0]["t"]
        xs = [6 + p["x"] * 10 * P for p in pts]
        ys = [max(KB_Y, Y0 + (p["y"] * 3 - 0.5) * R) for p in pts]
        ts = [(p["t"] - t0) / 10 for p in pts]   # centiseconds, like kinput
        f.write(w + "\t" + str(len(pts)) + " " + " ".join(f"{x:.1f} {y:.1f} {t:.0f}" for x, y, t in zip(xs, ys, ts)) + "\n")
        n += 1
        if n >= int(sys.argv[3]): break
print(n, "swipes →", sys.argv[2])
