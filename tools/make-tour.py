#!/usr/bin/env python3
"""
tools/make-tour.py TAPE.json [--preview OUT.mp4] — a tour of the Demo app made from its tape (the demo reel,
2026-12-05; docs/demo-reel).

TAPE (docs/demo-reel/tour-N/tape.json) is a list of beats; each has pictures and sound, and lasts as long as the
longer of the two (sound + its pause, 0.6 s by default; "secs": at least that). Paths are from docs/demo-reel.
  pictures ("frames", one after another; the last one stays to the beat's end):
    {"still": PNG [, "caption": TEXT]}         a screen, a caption in a black band at its foot
    {"card": [TITLE, LINE]}                     a title card
    {"rec": DIR, "from": MS, "to": MS [, "hold": S] [, "fit": S]}   a recording's frames (tools/krecord.py,
                                                tools/vibe-replay.py) in that span, at their times; HOLD: no frame
                                                stays longer; FIT: the span squeezed or stretched to S seconds
    {"checks": [PNG…], "title": T, "step": S, "hold": S}   the pictures a Vibe code check took, two by two, one
                                                added each STEP
  sound: "say" (Micah v1's line, an MP3), "sound" (a clip), both from the beat's start ("say_at": seconds later);
  {"sting": true}: tools/make-sting.py's ending, its frames and its sounds.
Writes rossini/pyapps/demo/assets/tours/ID/: tour.json (title, line, secs, thumb, frames [[ms, file, "fast"|"full"]]),
the frames (16 greys, 4-bit PNG, the same picture kept once) and audio.mp3 (everything mixed, mono). Built
(and kept in git: they ship). --preview: the tour as a video, to watch on the Mac. Needs Pillow, ffmpeg, sox.
"""
import hashlib, importlib.util, json, os, shutil, subprocess, sys, tempfile
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = f"{ROOT}/docs/demo-reel"
W, H = 1072, 1448
F = f"{ROOT}/device/fonts"


def secs_of(path):
    return float(subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", path],
                                capture_output=True, text=True, check=True).stdout.strip())


def grey(path): return Image.open(path).convert("L").resize((W, H), Image.LANCZOS) if Image.open(path).size != (W, H) else Image.open(path).convert("L")


def caption(img, text):
    img = img.copy()
    d = ImageDraw.Draw(img)
    f = ImageFont.truetype(f"{F}/IBMPlexSerif-Italic.ttf", 46)
    words, lines, cur = text.split(), [], ""
    for w in words:
        t = (cur + " " + w).strip()
        if d.textlength(t, font=f) > W - 120 and cur: lines.append(cur); cur = w
        else: cur = t
    lines.append(cur)
    h = 60 + 62 * len(lines)
    d.rectangle((0, H - h, W, H), fill=0)
    for i, l in enumerate(lines):
        d.text(((W - d.textlength(l, font=f)) / 2, H - h + 28 + 62 * i), l, font=f, fill=255)
    return img


def card(title, line):
    img = Image.new("L", (W, H), 255)
    d = ImageDraw.Draw(img)
    for x in range(-200, W + 200, 56):   # the sting's hazard band, top and foot
        for y0 in (90, H - 160):
            d.polygon([(x, y0 + 70), (x + 28, y0 + 70), (x + 98, y0), (x + 70, y0)], fill=0)
    ft, fl = ImageFont.truetype(f"{F}/IBMPlexSans-Bold.ttf", 110), ImageFont.truetype(f"{F}/IBMPlexMono-Bold.ttf", 40)
    d.text(((W - d.textlength(title, font=ft)) / 2, 560), title, font=ft, fill=0)
    d.rectangle(((W - d.textlength(line, font=fl)) / 2 - 20, 740, (W + d.textlength(line, font=fl)) / 2 + 20, 810), fill=0)
    d.text(((W - d.textlength(line, font=fl)) / 2, 750), line.upper(), font=fl, fill=255)
    return img


def checks(paths, title, step, hold):
    ims = [Image.open(f"{SRC}/{p}").convert("L") for p in paths]
    f = ImageFont.truetype(f"{F}/IBMPlexSans-Bold.ttf", 44)
    fs = ImageFont.truetype(f"{F}/IBMPlexMono-Bold.ttf", 30)
    out = []
    for n in range(1, len(ims) + 1):
        img = Image.new("L", (W, H), 255)
        d = ImageDraw.Draw(img)
        d.rectangle((0, 0, W, 120), fill=0)
        d.text(((W - d.textlength(title, font=f)) / 2, 34), title, font=f, fill=255)
        cw, ch = 486, 656   # two by two under the title
        for i, im in enumerate(ims[:n]):
            x, y = 40 + (i % 2) * (cw + 20), 150 + (i // 2) * (ch + 24)
            img.paste(im.resize((cw, ch), Image.LANCZOS), (x, y))
            d.rectangle((x - 3, y - 3, x + cw + 3, y + ch + 3), outline=0, width=5)
            tag = "LOOK %d" % (i + 1)
            d.rectangle((x, y + ch - 46, x + 20 + d.textlength(tag, font=fs), y + ch), fill=0)
            d.text((x + 10, y + ch - 42), tag, font=fs, fill=255)
        out.append((img, step if n < len(ims) else hold))
    return out


def rec(dir_, a, b, hold=None, fit=None):
    rows = [l.split("\t") for l in open(f"{SRC}/{dir_}/frames.tsv").read().split("\n")[1:] if l]
    rows = [(int(ms), f) for ms, f in rows]
    inside = [r for r in rows if a <= r[0] < b]   # (only frames in the span: the one before it may be something not to show)
    before = [r for r in rows if r[0] < a]
    span = [(a, r[1]) if k == 0 else r for k, r in enumerate(inside)] or ([(a, before[-1][1])] if before else [])
    out = []
    for k, (ms, f) in enumerate(span):
        nxt = span[k + 1][0] if k + 1 < len(span) else b
        d = max(0.05, (nxt - ms) / 1000)
        if hold: d = min(d, hold)
        out.append([grey(f"{SRC}/{dir_}/{f}"), d])
    if fit and out:
        k = fit / sum(d for _, d in out)
        for o in out: o[1] *= k
    return [tuple(o) for o in out]


def sting():
    spec = importlib.util.spec_from_file_location("make_sting", f"{ROOT}/tools/make-sting.py")
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
    frames, sfx, total = m.build()
    out = []
    for k, (ms, img) in enumerate(frames):
        nxt = frames[k + 1][0] if k + 1 < len(frames) else total
        out.append((img.resize((W, H), Image.LANCZOS), (nxt - ms) / 1000))
    return out, sfx, m.SOUNDS


def main(a):
    if not a: sys.exit(__doc__)
    tape = json.load(open(a[0]))
    preview = a[a.index("--preview") + 1] if "--preview" in a else None
    out = f"{ROOT}/pyapps/demo/assets/tours/{tape['id']}"
    shutil.rmtree(out, ignore_errors=True); os.makedirs(out)
    T = tempfile.mkdtemp(prefix="tour-")
    shown, sounds, t = [], [], 0.0     # shown: (secs at, image); sounds: (secs at, wav/mp3 path)
    for beat in tape["beats"]:
        pics = []
        if beat.get("sting"):
            pics, sfx, recipes = sting()
            for k, r in recipes.items():
                subprocess.run(f"sox -n -r 48000 -c 1 {T}/sfx-{k}.wav {r}", shell=True, check=True)
            for ms, k in sfx: sounds.append((t + ms / 1000, f"{T}/sfx-{k}.wav"))
        for p in beat.get("frames", []):
            if "still" in p:
                im = grey(f"{SRC}/{p['still']}")
                pics.append((caption(im, p["caption"]) if p.get("caption") else im, 0.5))
            elif "card" in p: pics.append((card(*p["card"]), 0.5))
            elif "rec" in p: pics += rec(p["rec"], p["from"], p["to"], p.get("hold"), p.get("fit"))
            elif "checks" in p: pics += checks(p["checks"], p["title"], p["step"], p["hold"])
        snd = 0.0
        for key in ("say", "sound"):
            if key in beat:
                at = t + (beat.get("say_at", 0.3) if key == "say" else 0.2)
                sounds.append((at, f"{SRC}/{beat[key]}"))
                snd = max(snd, at - t + secs_of(f"{SRC}/{beat[key]}") + beat.get("pause", 0.6))
        dur = max(snd, sum(d for _, d in pics), beat.get("secs", 0))
        tt = t
        for img, d in pics: shown.append((tt, img)); tt += d
        t += dur
    total = t + 0.5
    # the frames: 16 greys, each picture once; "full" where most of the screen changes
    frames, seen, prev = [], {}, None
    for at, img in shown:
        q = img.point(lambda v: (v * 15 + 127) // 255)
        key = hashlib.md5(q.tobytes()).hexdigest()
        if key not in seen:
            name = "%03d.png" % len(seen)
            p = Image.frombytes("P", q.size, q.tobytes())
            p.putpalette([v for g in range(16) for v in (g * 17,) * 3] + [0] * (256 - 16) * 3)
            p.save(f"{out}/{name}", bits=4, optimize=True)
            seen[key] = name
        a_, b_ = q.tobytes()[::97], prev.tobytes()[::97] if prev else b""
        changed = 1.0 if prev is None else sum(1 for x, y in zip(a_, b_) if abs(x - y) > 1) / len(a_)
        frames.append([int(at * 1000), seen[key], "full" if changed > 0.4 else "fast"])
        prev = q
    # the sound: everything at its time, one mono track
    inputs, filt = [], []
    for i, (at, p) in enumerate(sounds):
        inputs += ["-i", p]
        filt.append(f"[{i}]aresample=44100,pan=mono|c0=c0,adelay={int(at * 1000)}|{int(at * 1000)}[s{i}]")
    mix = ";".join(filt) + ";" + "".join(f"[s{i}]" for i in range(len(sounds))) + f"amix=inputs={len(sounds)}:normalize=0:dropout_transition=0,apad,atrim=0:{total:.2f}"
    subprocess.run(["ffmpeg", "-v", "error", "-y", *inputs, "-filter_complex", mix, "-ac", "1", "-c:a", "libmp3lame", "-b:a", "96k", f"{out}/audio.mp3"], check=True)
    thumb = frames[-1][1] if tape.get("thumb") == "last" else next((f for ms, f, _ in frames if ms >= 1000), frames[0][1])
    meta = {"id": tape["id"], "order": tape.get("order", 9), "title": tape["title"], "line": tape["line"], "secs": round(total, 1),
            "thumb": thumb, "audio": "audio.mp3", "frames": frames}
    json.dump(meta, open(f"{out}/tour.json", "w"), indent=0)
    size = sum(os.path.getsize(f"{out}/{f}") for f in os.listdir(out))
    print(f"{out}: {len(frames)} frames ({len(seen)} pictures), {total:.1f} s, {len(sounds)} sounds, {size / 1e6:.1f} MB")
    if preview:
        with open(f"{T}/list.txt", "w") as f:
            for k, (ms, name, _) in enumerate(frames):
                nxt = frames[k + 1][0] if k + 1 < len(frames) else int(total * 1000)
                f.write(f"file '{out}/{name}'\nduration {max(0.04, (nxt - ms) / 1000):.3f}\n")
            f.write(f"file '{out}/{frames[-1][1]}'\n")
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "concat", "-safe", "0", "-i", f"{T}/list.txt", "-i", f"{out}/audio.mp3",
                        "-vf", "format=yuv420p", "-r", "30", "-c:v", "libx264", "-crf", "22", "-c:a", "aac", "-b:a", "128k", "-shortest", preview], check=True)
        print(preview)
    shutil.rmtree(T, ignore_errors=True)


if __name__ == "__main__":
    main(sys.argv[1:])
