#!/usr/bin/env python3
"""
tools/models-test.py — the AI's models follow the server (llm.c's bookchat-models and conf_load, app_bookchat.c's
bookchat_models_refresh; 2026-11-29: ABVStudio's default became another model), against a local server shaped like
its GET /v1/models:
  1. `rossini bookchat-models` lists the server's models whatever model is chosen (with one of Claude's chosen they
     were never asked for), an alias named as one ("default: NAME").
  2. The server away: Claude's lines and exit 2, so the caller keeps the list it has (it was 0, and the list was wiped).
  3. llm.env without MODEL: the model asked for is the server's own "default".
  4. The Bot opened: the list asked for again by itself and kept (cache/models.txt); not within ten minutes of the last.
  5. … and a chosen model the server no longer lists goes back to the default (config/model removed), said in the log.
  6. A chosen model that is still listed stays.
Usage: python3 -I tools/models-test.py [BUILD_DIR/rossini-host]
"""
import http.server, json, os, shutil, subprocess, sys, tempfile, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT

host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/rossini/rossini-host"
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)))

THINK = {"efforts": ["none", "low", "medium", "high"], "default": "high"}
MODELS = {"object": "list", "data": [
    {"id": "default", "name": "Flash Next", "context": 262144, "thinking": THINK, "alias_of": "flash-next"},
    {"id": "flash-next", "name": "Flash Next", "context": 262144, "thinking": THINK},
    {"id": "big-27b", "name": "Big 27B", "context": 131072, "thinking": THINK},
]}
asked = []   # (the chat requests' models)
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        b = json.dumps(MODELS).encode() if self.path == "/v1/models" else b"{}"
        self.send_response(200 if self.path == "/v1/models" else 404)
        self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(b))); self.end_headers()
        self.wfile.write(b)
    def do_POST(self):
        try: asked.append(json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0)))).get("model"))
        except ValueError: asked.append("?")
        self.send_response(500); self.send_header("Content-Length", "0"); self.end_headers()
    def log_message(self, *a): pass
srv = http.server.HTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
URL = "http://127.0.0.1:%d/v1" % srv.server_port

TMP = tempfile.mkdtemp(prefix="models-test-")
SEC = f"{TMP}/sec"
os.makedirs(SEC, mode=0o700)
def llm_env(url=URL, model=None):
    with open(f"{SEC}/llm.env", "w") as f: f.write("LLM_URL=%s\nAPI_KEY=k-1\n%s" % (url, "MODEL=%s\n" % model if model else ""))
with open(f"{SEC}/claude.env", "w") as f: f.write("ANTHROPIC_API_KEY=not-a-key\n")


def home(chosen=None, name="home"):
    h = f"{TMP}/{name}"
    shutil.rmtree(h, ignore_errors=True)
    shutil.copytree(f"{ROOT}/tools/shots-seed", h)
    os.makedirs(f"{h}/logs", exist_ok=True)
    os.unlink(f"{h}/config/llm.env")   # (the seed's: a secret's name in config/ is moved over the one in SECRETS, cfg.c)
    if chosen:
        with open(f"{h}/config/model", "w") as f: f.write(chosen + "\n")
    old = time.time() - 7 * 3600
    os.utime(f"{h}/cache/models.txt", (old, old))   # (the list kept: 7 h old)
    return h


def run(args, h):
    e = dict(os.environ, KAPPS_HOME=h, KAPPS_DIR=__import__("drive").kapps_dir(ROOT), ROSSINI_SECRETS=SEC)
    return subprocess.run([host] + args, env=e, capture_output=True, text=True, timeout=60)


# ---- 1, 2: the list, with one of Claude's models chosen
llm_env()
r = run(["bookchat-models"], home("claude-opus-5-5"))
ids = [l.split("\t")[0] for l in r.stdout.splitlines()]
check("1 the server's models are listed with a Claude model chosen", r.returncode == 0 and {"default", "flash-next", "big-27b"} <= set(ids) and "claude-opus-5-5" in ids, (r.returncode, ids))
check("1 an alias says so in its name", "default\tdefault: Flash Next\t262144\tnone,low,medium,high\thigh" in r.stdout, r.stdout)
llm_env(url="http://127.0.0.1:1/v1")
r = run(["bookchat-models"], home("claude-opus-5-5"))
check("2 the server away: Claude's lines, exit 2 (not its list)", r.returncode == 2 and r.stdout.startswith("claude-") and "flash-next" not in r.stdout, (r.returncode, r.stdout[:200]))

# ---- 3: no MODEL in llm.env
llm_env()
h = home()
os.makedirs(f"{h}/quizme/.jobs", exist_ok=True)
with open(f"{h}/quizme/.jobs/1.json", "w") as f: json.dump({"system": "s", "user": "u"}, f)
run(["llm-once", f"{h}/quizme/.jobs/1.json"], h)
check("3 llm.env without MODEL: the server's own \"default\" is asked for", asked[:1] == ["default"], asked)
llm_env(model="big-27b")
asked.clear()
run(["llm-once", f"{h}/quizme/.jobs/1.json"], h)
check("3 … and a MODEL there still pins it", asked[:1] == ["big-27b"], asked)


# ---- 4, 5, 6: the Bot opened, the list old
def bot(chosen):
    llm_env()
    s = Slate("chat", host=host, seed=home(chosen, "seed"), env={"ROSSINI_SECRETS": SEC, "KAPPS_FAKE_IP": "192.168.1.9"}, wait=2.5)
    for _ in range(40):
        if "flash-next" in open(f"{s.home}/cache/models.txt").read(): break
        time.sleep(0.25)
    time.sleep(0.5)
    out = (open(f"{s.home}/cache/models.txt").read(), os.path.exists(f"{s.home}/config/model"), s.logtext())
    s.close()
    return out

lst, kept, log = bot("gone-model")
check("4 the Bot opened: the list asked for again, kept", "flash-next\tFlash Next" in lst and "the models list asked for again" in log, lst[:200])
# (since 2026-12-05 every new chat starts on the Studio's default: a pick is the next chat's alone, in memory)
lst, kept, log = bot("claude-opus-5-5")
check("5 a sticky default from before (config/model, here Claude's) is removed: the Studio's default for every chat", not kept, log[-300:])

shutil.rmtree(TMP, ignore_errors=True)
print("%d of %d passed" % (sum(ok), len(ok)))
sys.exit(0 if all(ok) else 1)
