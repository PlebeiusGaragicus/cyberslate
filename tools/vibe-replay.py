#!/usr/bin/env python3
"""
tools/vibe-replay.py BUILD OUT [--speed S] [--host BIN] — a kept build of the Vibe code app played again on the Mac
build and recorded as it goes.

BUILD: a kept build (build.json + chat-1.jsonl, as docs/demo-reel/quotes-build). On the guide's invented home and
fixed clock, Apps goes to its second page, opens Vibe code, New app, types the name and the request a letter at a time,
Build; tests/replay_coder.py answers as the model did, at its pace (S: faster); the tools and the check run for real.
When the build is done, Open. Every change of the screen is a frame: OUT/NNNNNN.png (ms), frames.tsv, reel.mp4
(tools/krecord.py's stitch; --max-hold there cuts waits). Writes nothing in the repository.
"""
import hashlib, json, os, shutil, sys, tempfile, threading, time
sys.path[:0] = [os.path.dirname(os.path.abspath(__file__)), os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tests")]
from drive import Slate, ROOT
import krecord


def main(a):
    if len(a) < 2: sys.exit(__doc__)
    build, out = os.path.abspath(a[0]), os.path.abspath(a[1])
    speed = a[a.index("--speed") + 1] if "--speed" in a else "1"
    host = a[a.index("--host") + 1] if "--host" in a else None
    st = json.load(open(f"{build}/build.json", encoding="utf-8"))
    app_id = st["id"]
    T = tempfile.mkdtemp(prefix="vibereplay-")
    KD = f"{T}/kd"
    import drive as _dr; _dr.make_cs_dir(KD, ROOT, skip=("vibe", "bin"))
    shutil.copytree(f"{ROOT}/vibe", f"{KD}/vibe", ignore=shutil.ignore_patterns("__pycache__"))
    env = {"CYBERSLATE_DIR": KD, "CYBERSLATE_LLM_STREAM_CMD": f"{ROOT}/tests/replay_coder.py", "REPLAY_BUILD": build,
           "REPLAY_SPEED": speed, "VIBE_WIFI_WAIT": "0", "CYBERSLATE_WIFI_IF": "lo0",   # (online: lo0 has an address)
           "SHOT_NOW": "%d@%d" % (st["started"] - 20, time.time() + 1)}   # (the day it was made, a clock that runs: its quote, its minutes)
    os.makedirs(out, exist_ok=True)
    for f in os.listdir(out):
        if f.endswith(".png") or f in ("frames.tsv", "reel.mp4"): os.remove(f"{out}/{f}")

    s = Slate("apps", host=host, env=env, wait=2.5, world=True)
    home = s.env.get("CYBERSLATE_HOME", s.home)
    os.makedirs(f"{home}/cache", exist_ok=True)
    with open(f"{home}/cache/models.txt", "w") as f:   # (the model's name as the Kindle showed it)
        f.write("default\t%s\t524288\tnone,low,medium,high\tmedium\n" % st.get("model_name", "default"))

    lock, rows, t0, last, stop = threading.Lock(), [], time.time(), [None], threading.Event()
    line = s._line
    s._line = lambda x: (lock.acquire(), line(x), lock.release())

    def grab():
        tmp = f"{T}/now.png"
        with lock:
            if os.path.exists(tmp): os.remove(tmp)
            line(f"shot {tmp}")
        t = time.time()
        while not os.path.exists(tmp) and time.time() - t < 5: time.sleep(0.02)
        time.sleep(0.05)
        try: data = open(tmp, "rb").read()
        except OSError: return
        h = hashlib.md5(data).hexdigest()
        if h != last[0]:
            ms = int((t - t0) * 1000)
            name = f"{ms:06d}.png"
            open(f"{out}/{name}", "wb").write(data)
            rows.append((ms, name)); last[0] = h

    def loop():
        while not stop.is_set(): grab(); time.sleep(0.15)
    th = threading.Thread(target=loop, daemon=True); th.start()

    def typed(text):
        for ch in text:
            s._line("type space" if ch == " " else f"type {ch}"); time.sleep(0.18)

    time.sleep(1.5)
    s.swipe(600, 500, 150, 500, wait=1.5)          # Apps' second page: Vibe code first
    s.tap(117, 148, wait=2.0)                      # Vibe code
    s.tap(200, 157, wait=1.2)                      # New app
    typed(st["name"]); s.key("enter", wait=0.6); typed(st["request"]); time.sleep(1.2)
    s.tap(507, 44, wait=1.5)                       # Build
    bj = f"{home}/vibecoder/builds/{app_id}.json"
    t = time.time()
    while time.time() - t < 900:
        try:
            if json.load(open(bj))["status"] != "running": break
        except (OSError, ValueError): pass
        time.sleep(0.5)
    time.sleep(3)
    s.tap(150, 968, wait=4)                        # Open
    stop.set(); th.join(timeout=10)
    res = json.load(open(bj))
    s.close()
    with open(f"{out}/frames.tsv", "w") as f:
        f.write("ms\tfile\n" + "".join(f"{ms}\t{n}\n" for ms, n in rows))
    print(f"vibe-replay: {app_id} {res['status']}: {len(res['steps'])} steps (the kept build: {len(st['steps'])})")
    for x in res["steps"]: print("   ", x["kind"], x["text"][:100])
    krecord.stitch(out)
    shutil.rmtree(T, ignore_errors=True)


if __name__ == "__main__":
    main(sys.argv[1:])
