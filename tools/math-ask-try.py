#!/usr/bin/env python3
"""
tools/math-ask-try.py OUT_DIR MODEL "question" [APP] — Math's Ask (or APP's: logic), by a real model, on the Mac: pyapps/APP/ask.py's prompt
sent by the Kindle with its own keys (tools/llm-via-kindle.sh; VIBE_HOST: the Kindle), the scene run here
(cyberslate-texd), its errors sent back once as the app does. OUT_DIR gets explainer.py (what would be kept), and the
errors left. Render it with lab/scene/try.py.
"""
import json, os, subprocess, sys, tempfile, time
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = sys.argv[4] if len(sys.argv) > 4 else "math"
sys.path[:0] = [f"{ROOT}/py", f"{ROOT}/pyapps/{APP}"]
import ask, scene, study  # noqa: E402

out, model, q = os.path.abspath(sys.argv[1]), sys.argv[2], sys.argv[3]
os.makedirs(out, exist_ok=True)
conv = [{"role": "user", "content": "Make an explainer for: " + q}]


def turn():
    req = {"model": model, "system": ask.system(), "messages": conv, "max_tokens": 8000, "effort": "none"}
    with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as f: json.dump(req, f); path = f.name
    t = time.monotonic()
    p = subprocess.run([f"{ROOT}/tools/llm-via-kindle.sh", path], capture_output=True, text=True, timeout=900)
    os.remove(path)
    text, msg, kinds = "", None, {}
    for line in p.stdout.splitlines():
        try: ev = json.loads(line)
        except ValueError: continue
        kinds[ev.get("e")] = kinds.get(ev.get("e"), 0) + 1
        if ev.get("e") == "done": print("done:", ev.get("v"))
        if ev.get("e") == "text": text += ev["v"]
        elif ev.get("e") == "message": msg = ev["v"]
        elif ev.get("e") == "err": print("err:", ev["v"])
    if msg: conv.append(msg)
    print("[%.0f s] %d chars, events %s %s" % (time.monotonic() - t, len(text), kinds, p.stderr[-300:]))
    return text


for rnd in range(2):
    code = study.code_of(turn())
    sc = scene.Scene(aspect=1.0).run(code)
    bad = sc.errors[:12] + ["(layout) " + w for w in sc.warnings[:8]]
    long = [c for c in dict.fromkeys(f.caption for f in sc.frames if f.caption) if len(c) > study.CAPTION_MAX]   # (as study.explain)
    bad += ['(caption) %d characters, cut on the screen after about %d: make it two beats: "%s…"' % (len(c), study.CAPTION_MAX, c[:50]) for c in long[:6]]
    print("round %d: %d plays, %d frames, %d errors, %d layout, %d captions too long" % (rnd, sc.n_play, len(sc.frames), len(sc.errors), len(sc.warnings), len(long)))
    for e in bad[:10]: print("   ", e)
    open(f"{out}/explainer{'-first' if rnd == 0 and bad else ''}.py", "w").write(code)
    if not bad: break
    conv.append({"role": "user", "content": study.FIX.replace("{errors}", "\n".join(bad))})
