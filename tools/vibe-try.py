#!/usr/bin/env python3
"""
tools/vibe-try.py — the Vibe code app writing an app, on the Mac, by the real models (2026-11-30,
docs/proposal-vibe-apps.md step 6: "the same request run by Qwen Flash-Next and by Opus 5.5 … each kept with its turns,
tokens and time").

    python3 -I tools/vibe-try.py OUT_DIR MODEL NAME "what it should do" ["its icon"] [--host BUILD_DIR/rossini-host] [--shots N]
                                 [--effort auto|none|low|medium|high]     (the Vibe code app's setting Thinking; auto)

The Mac build's Vibe code app is driven by taps as a user would (New app, the name, the description, Build), in a
home and a KAPPS_DIR of its own (a copy of rossini/vibe: nothing is written into the repo). Each of the agent's
requests is sent by the Kindle with its own keys (tools/llm-via-kindle.sh over SSH: the keys never leave it; what its web tools fetch, the Mac
fetches itself, and a web search has no key here: Wikipedia and the picture catalogues), to MODEL
(an id of the Kindle's cache/models.txt: "default" is the endpoint's, "claude-opus-5-5" …). Kept in OUT_DIR:
    app/                 the app as written (main.py, app.json, icon.svg)
    build.json           the build's state: its steps, rounds, tokens, time, how it ended
    chat.jsonl           the whole conversation (every tool call and result)
    build.png            the Vibe code app's screen at the end        apps.png: the home screen with the new tile
    open-1.png …         the app opened N times (--shots, 3)          sleep-1.png …: its sleep face, if it offers one
    log.txt              the Vibe code app's log
Exit 0 if the build ended "done".
"""
import json, os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT

a = sys.argv[1:]
host, shots = f"{ROOT}/.build/rossini/rossini-host", 3
if "--host" in a: i = a.index("--host"); host = a[i + 1]; del a[i:i + 2]
if "--shots" in a: i = a.index("--shots"); shots = int(a[i + 1]); del a[i:i + 2]
effort = "auto"
if "--effort" in a: i = a.index("--effort"); effort = a[i + 1]; del a[i:i + 2]
if len(a) < 4: sys.exit(__doc__)
out, model, name, about, icon = os.path.abspath(a[0]), a[1], a[2], a[3], a[4] if len(a) > 4 else ""
def _host():   # VIBE_HOST, else the Kindle tools/kssh would reach (ssh/host: cyberslate-XXXX.local), else cyberslate.local
    try: h = open(f"{ROOT}/ssh/host").read().strip()
    except OSError: h = ""
    return os.environ.get("VIBE_HOST") or h or "cyberslate.local"
kindle = _host()

work = tempfile.mkdtemp(prefix="vibetry-")
KD, seed = f"{work}/kd", f"{work}/seed"
os.makedirs(KD)
for d in ("fonts", "dict", "skills", "icons", "py", "pyapps", "examples"):
    p = f"{ROOT}/{d}" if os.path.exists(f"{ROOT}/{d}") else f"{ROOT}/device/{d}"
    if os.path.exists(p): os.symlink(p, f"{KD}/{d}")
shutil.copytree(f"{ROOT}/vibe", f"{KD}/vibe", ignore=shutil.ignore_patterns("__pycache__", "cache"))
shutil.copytree(f"{ROOT}/tools/shots-seed", seed)
r = subprocess.run([f"{ROOT}/tools/kssh", kindle, "cat /mnt/us/rossini/cache/models.txt"], capture_output=True, text=True, timeout=40)
if r.returncode or model not in [l.split("\t")[0] for l in r.stdout.splitlines()]: sys.exit(f"vibe-try: {kindle} lists no model {model!r}:\n{r.stdout}{r.stderr}")
os.makedirs(f"{seed}/cache", exist_ok=True)
open(f"{seed}/cache/models.txt", "w").write(r.stdout)
os.makedirs(f"{seed}/vibecoder", exist_ok=True)   # (the app's data folder, marked as the system marks it; its setting: the model)
open(f"{seed}/vibecoder/.pyapp", "w").close()
open(f"{seed}/vibecoder/settings.conf", "w").write(f"model={model}\neffort={effort}\n")

CA = next((p for p in ("/etc/ssl/cert.pem", "/opt/homebrew/etc/ca-certificates/cert.pem") if os.path.exists(p)), "")   # (the Mac's certificates, for the agent's own web tools)
s = Slate("vibecoder", host=host, seed=seed, wait=2.5, env={"KAPPS_DIR": KD, "ROSSINI_LLM_STREAM_CMD": f"{ROOT}/tools/llm-via-kindle.sh", "VIBE_HOST": kindle, "VIBE_WIFI_WAIT": "0",
                                                           **({"KAPPS_CA_FILE": CA} if CA and "KAPPS_CA_FILE" not in os.environ else {})})
os.makedirs(out, exist_ok=True)
t0 = time.time()
try:
    s.tap(200, 157, wait=1.0)                 # New app
    s.type(name); s.key("enter"); s.type(about, wait=0.6)
    if icon:
        s.tap(379, 257, wait=0.8)             # the Icon row
        s.type(icon, wait=0.4); s.tap(507, 44, wait=0.8)   # Done
    s.shot(f"{out}/new.png")
    s.tap(507, 44, wait=2.0)                  # Build
    bd = f"{s.home}/vibecoder/builds"
    st, app_id = None, None
    while time.time() - t0 < 1500:
        time.sleep(3)
        fs = [f for f in os.listdir(bd) if f.endswith(".json")] if os.path.isdir(bd) else []
        if not fs: continue
        app_id = fs[0][:-5]
        try: st = json.load(open(f"{bd}/{fs[0]}"))
        except ValueError: continue
        sys.stderr.write("\r%4.0f s  %-8s %2d rounds  %s" % (time.time() - t0, st["status"], st["rounds"], (st["steps"][-1]["text"] if st["steps"] else "")[:70].ljust(70)))
        if st["status"] != "running": break
    sys.stderr.write("\n")
    if not st: sys.exit("vibe-try: no build was started (see %s/new.png)" % out)
    time.sleep(1.5)
    s.shot(f"{out}/build.png")
    json.dump(st, open(f"{out}/build.json", "w"), indent=1, ensure_ascii=False)
    for f in sorted(os.listdir(f"{bd}/{app_id}")) if os.path.isdir(f"{bd}/{app_id}") else []:
        if f.startswith("chat-"): shutil.copy(f"{bd}/{app_id}/{f}", f"{out}/chat.jsonl")
    shutil.copy(f"{s.home}/logs/pyapp-vibecoder.txt", f"{out}/log.txt")
    shutil.rmtree(f"{out}/app", ignore_errors=True)
    if os.path.isdir(f"{KD}/vibe/{app_id}"): shutil.copytree(f"{KD}/vibe/{app_id}", f"{out}/app", ignore=shutil.ignore_patterns("__pycache__", ".*"))
    made = os.path.isfile(f"{KD}/vibe/{app_id}/main.py")
    env = dict(s.env)
    env.pop("KAPPS_INPUT", None)
    subprocess.run([host, "shot", "apps", f"{out}/apps.png"], env=env, capture_output=True, timeout=60)
    for k in range(1, shots + 1) if made else []:
        subprocess.run([host, "shot", app_id, f"{out}/open-{k}.png"], env=env, capture_output=True, timeout=60)
        if not s.sleep_shot(app_id, f"{out}/sleep-{k}.png") and k == 1: break
    if made and os.path.exists(f"{s.home}/logs/pyapp-{app_id}.txt"): shutil.copy(f"{s.home}/logs/pyapp-{app_id}.txt", f"{out}/app-log.txt")
    print("%s (thinking: %s): %s in %s, %d rounds, %d in + %d out tokens, %d repairs: %s" % (model, effort, st["status"], "%d s" % (st["ended"] - st["started"]), st["rounds"],
                                                                             st["tokens_in"], st["tokens_out"], st["repairs"], st["note"][:300]))
finally:
    s.close()
    shutil.rmtree(work, ignore_errors=True)
sys.exit(0 if st and st["status"] == "done" else 1)
