#!/usr/bin/env python3
"""
tools/guide.py — the user's guide, a page an app, written by a script that drives the CyberSlate on the Mac
(cyberslate-host on tools/shots-seed's invented home, a fixed clock: no Kindle, no one's own data, the same pictures every
run).

    python3 -I tools/guide.py [--host BIN] [--check] APP…       APP: a file docs/guide/src/APP.md

docs/guide/src/APP.md is the page as it reads, with lines that start "> " run instead of printed:
    > app NAME [VAR=value…]      start the app (a deep link works: todo:item:3) in a fresh home; first, and again for a fresh start.
                                 seed=FOLDER: that folder laid over the home (tools/guide-seeds/; drive.py's overlay)
                                 A value with spaces in quotes ("60 80 1 6"); $ROOT is the repository (tests/fake-mic.sh)
    > tap X Y | hold X Y [S] | swipe X Y X2 Y2 | type TEXT | key NAME | wait S      (design units, 758 x 1024)
    > shot NAME [NAME…]          the screen now → docs/guide/img/APP-NAME.png (536 px wide), and here in the page as a
                                 picture 268 wide; several NAMEs on one line (each a `shot`, or `=NAME` for one taken
                                 earlier) sit side by side
    > press X Y NAME             … with a finger down at X, Y (a press's highlight), lifted off to the side after
    > sleep MODE NAME            the sleep screen MODE (today, blockclock, an app's face…) as it would sleep → NAME
Everything else is copied to docs/guide/APP.md. --check: the pictures go to a temp folder and are compared with the
ones kept: prints which differ (the screens a change altered), writes nothing.
"""
import filecmp, os, shlex, subprocess, sys, tempfile
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tests"))
from drive import Slate, ROOT

G = f"{ROOT}/docs/guide"


def build(app, host, check):
    src = f"{G}/src/{app}.md"
    if not os.path.exists(src): sys.exit(f"guide.py: no {src}")
    imgdir = tempfile.mkdtemp(prefix="guide-") if check else f"{G}/img"
    os.makedirs(imgdir, exist_ok=True)
    out, s, made = [], None, []

    def grab(name, press=None, sleep=None):
        full = f"{imgdir}/.{app}-{name}.full.png"
        ok = s.sleep_shot(sleep, full) if sleep else s.press_shot(press[0], press[1], full) if press else s.shot(full)
        if not ok: sys.exit(f"guide.py: {app}: no picture for {name}")
        dst = f"{imgdir}/{app}-{name}.png"
        subprocess.run(["sips", "--resampleWidth", "536", full, "--out", dst], capture_output=True)   # (536 x 724)
        os.remove(full)
        made.append(f"{app}-{name}.png")

    for raw in open(src):
        line = raw.rstrip("\n")
        if not line.startswith("> "):
            out.append(line)
            continue
        a = line[2:].split()
        c, a = a[0], a[1:]
        if c == "app": a = shlex.split(line[2:])[1:]   # (only here: a typed text may have an apostrophe)
        if c == "app":
            if s: s.close()
            env = {k: v.replace("$ROOT", ROOT) for k, v in (x.split("=", 1) for x in a[1:])}
            seed = env.pop("seed", None)   # (laid over the world's home: drive.py's overlay)
            s = Slate(a[0], host=host, env=env, seed=seed, world=True)
        elif not s: sys.exit(f"guide.py: {app}: '{line}' before '> app'")
        elif c == "tap": s.tap(float(a[0]), float(a[1]))
        elif c == "hold": s.hold(float(a[0]), float(a[1]), float(a[2]) if len(a) > 2 else 1.0)
        elif c == "swipe": s.swipe(*[float(x) for x in a[:4]])
        elif c == "type": s.type(line[2:].split(None, 1)[1])
        elif c == "key": s.key(a[0])
        elif c == "wait": s.wait(float(a[0]))
        elif c == "press":
            grab(a[2], press=(float(a[0]), float(a[1])))
            out.append(f'<img src="img/{app}-{a[2]}.png" width="268">')
        elif c == "sleep":
            grab(a[1], sleep=a[0])
            out.append(f'<img src="img/{app}-{a[1]}.png" width="268">')
        elif c == "shot":
            tags = []
            for n in a:
                if n.startswith("="): n = n[1:]
                else: grab(n)
                tags.append(f'<img src="img/{app}-{n}.png" width="268">')
            out.append(" ".join(tags))
        else: sys.exit(f"guide.py: {app}: no action '{c}'")
    if s: s.close()
    if check:
        diff = [m for m in made if not os.path.exists(f"{G}/img/{m}") or not filecmp.cmp(f"{imgdir}/{m}", f"{G}/img/{m}", shallow=False)]
        print(f"{app}: {len(made)} pictures, {len(diff)} differ" + ("".join(f"\n  {d}  (new: {imgdir}/{d})" for d in diff)))
        return len(diff)
    open(f"{G}/{app}.md", "w").write("\n".join(out).rstrip("\n") + "\n")
    print(f"{app}: docs/guide/{app}.md, {len(made)} pictures")
    return 0


def main(a):
    host, check = None, False
    while a and a[0].startswith("--"):
        if a[0] == "--host": host, a = a[1], a[2:]
        elif a[0] == "--check": check, a = True, a[1:]
        else: sys.exit(__doc__)
    if not a: sys.exit(__doc__)
    sys.exit(1 if sum(build(x, host, check) for x in a) and check else 0)


if __name__ == "__main__":
    main(sys.argv[1:])
