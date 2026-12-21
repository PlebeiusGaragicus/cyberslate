#!/usr/bin/env python3
"""
tests/sleepface-test.py — Python apps' sleep faces (pyapp.c's pyapp_sleep_*, slate's App(sleep=…, sleep_sync=…)) on
the Mac, with the shots' world (tools/shots.sh --env: the seed, the fixed clock, faked tools):
  1. `cyberslate sleepscreen blockclock --png`: Bitcoin's face drawn by Python, matching tools/shots.sh's
     sleep-blockclock picture, its ops kept (pyapps/blockclock.face), what it offers kept
     (pyapps/blockclock.caps: a face and a sync).
  2. A face that crashes: the kept one is drawn instead (the same pixels), the log says so.
  3. A face that crashes with none kept: Today is drawn.
  4. `cyberslate sleep-sync --force` with Bitcoin chosen: its sync runs (its own requests, through cyberslate, to a local
     server that answers like mempool.space: blockclock/settings.conf's api=), the new height and price are kept, the
     history too; the face drawn after shows them.
  5. An app with no face (Quizme) chosen: Today.
  6. An app given a face (Quizme, in the test's copy only): it says so at its next start, Screensaver offers it (its
     card captured), a tap there chooses it, and it is what the sleep screen draws.
  7. An app made while the CyberSlate runs: a process that read the folders before finds its face (the sleep watcher).
Each in its own CYBERSLATE_DIR (py/ linked, pyapps/ copied: broken on purpose), never the repo's.
Usage: python3 -I tests/sleepface-test.py [BUILD_DIR/cyberslate-host]
"""
import json, os, shutil, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT

host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + why))

TMP = tempfile.mkdtemp(prefix="sleepface-test-")
r = subprocess.run([f"{ROOT}/tools/shots.sh", "--env", f"{TMP}/w"], capture_output=True, text=True,
                   env=dict(os.environ, BUILD_DIR=os.path.dirname(host)))
if r.returncode: sys.exit("shots.sh --env failed: " + r.stderr[-300:])
ENV = dict(os.environ, **dict(l.split("=", 1) for l in r.stdout.splitlines() if "=" in l and not l.startswith("SEED_BOOK")))
HOME0 = ENV["CYBERSLATE_HOME"]
KD = f"{TMP}/dir"
os.makedirs(KD)
for d in ("fonts", "dict", "skills", "icons"): os.symlink(f"{ROOT}/device/{d}", f"{KD}/{d}")
os.symlink(f"{ROOT}/py", f"{KD}/py")
shutil.copytree(f"{ROOT}/pyapps", f"{KD}/pyapps", ignore=shutil.ignore_patterns("__pycache__"))
shutil.copytree(f"{ROOT}/vibe", f"{KD}/vibe", ignore=shutil.ignore_patterns("__pycache__"))   # (the vibe-coded apps: Quizme, Bitcoin)
ENV["CYBERSLATE_DIR"] = KD
FACE = f"{KD}/vibe/blockclock/main.py"
GOOD = open(FACE).read()
n_home = [0]


def home(mode):
    n_home[0] += 1
    h = f"{TMP}/home{n_home[0]}"
    shutil.copytree(HOME0, h, symlinks=True)
    os.makedirs(f"{h}/config", exist_ok=True)
    with open(f"{h}/config/screensaver.conf", "w") as f: f.write("mode=%s\n" % mode)
    return h


def sleepscreen(h, mode, out):
    e = dict(ENV, CYBERSLATE_HOME=h, CYBERSLATE_LOG=f"{h}/logs/sleep.txt")
    subprocess.run([host, "sleepscreen", mode, "--png", out], env=e, capture_output=True, timeout=60)
    return os.path.exists(out)


def read(p):
    try: return open(p, errors="replace").read()
    except OSError: return ""


def same(a, b): return os.path.exists(a) and os.path.exists(b) and open(a, "rb").read() == open(b, "rb").read()


# reference Block Clock and Today pictures from the shots tool (the same world)
REF = f"{TMP}/ref"
subprocess.run([f"{ROOT}/tools/shots.sh", REF, "sleep-blockclock", "sleep-today"], capture_output=True,
               env=dict(os.environ, BUILD_DIR=os.path.dirname(host)))

# 1. drawn by Python, kept
h = home("blockclock")
check("1. the face draws", sleepscreen(h, "blockclock", f"{TMP}/1.png"), read(f"{h}/logs/sleep.txt")[-300:])
check("1. … the same pixels as the shots' (the C face's)", same(f"{TMP}/1.png", f"{REF}/sleep-blockclock.png"))
check("1. its ops kept", os.path.getsize(f"{h}/pyapps/blockclock.face") > 1000 if os.path.exists(f"{h}/pyapps/blockclock.face") else False)
check("1. what it offers kept (a face, a sync)", read(f"{h}/pyapps/blockclock.caps") == "face=1\nsync=1\nbg=0\n", read(f"{h}/pyapps/blockclock.caps"))

# 2. a face that crashes: the kept one
with open(FACE, "w") as f: f.write(GOOD.replace('    name = "blockclock_face"', '    name = "blockclock_face"\n    def draw(self, d): raise RuntimeError("broken face (sleepface-test 2)")'))
os.utime(FACE, (os.path.getmtime(FACE) + 2,) * 2)
check("2. a crashing face: drawn anyway", sleepscreen(h, "blockclock", f"{TMP}/2.png"))
check("2. … the kept one, the same pixels", same(f"{TMP}/2.png", f"{TMP}/1.png"))
log = read(f"{h}/logs/pyapp-blockclock.txt")
check("2. … the log says why", "broken face (sleepface-test 2)" in log and "the kept one drawn" in log, log[-400:])

# 3. a crashing face, none kept: Today
h3 = home("blockclock")
check("3. none kept: drawn anyway", sleepscreen(h3, "blockclock", f"{TMP}/3.png"))
check("3. … Today", same(f"{TMP}/3.png", f"{REF}/sleep-today.png"), read(f"{h3}/logs/sleep.txt")[-300:])
with open(FACE, "w") as f: f.write(GOOD)
os.utime(FACE, (os.path.getmtime(FACE) + 4,) * 2)

# 4. the sleep's wake: Bitcoin's sync (a fake curl as mempool.space), then the face with the new numbers
h4 = home("blockclock")
sleepscreen(h4, "blockclock", f"{TMP}/4a.png")   # (its caps known: a sync is offered)
# (a local mempool: its settings.conf's api=, the app's own requests through cyberslate's https-once)
import http.server, threading
hist = {"prices": [{"time": 1794508200 - 86400 * (400 - i), "USD": 50000 + 100 * i} for i in range(400)]}
class Mempool(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        b = {"/api/blocks/tip/height": b"999999", "/api/v1/prices": b'{"time":1,"USD":101234,"EUR":1}',
             "/api/v1/historical-price?currency=USD": json.dumps(hist).encode()}.get(self.path)
        self.send_response(200 if b else 404)
        self.send_header("Content-Length", str(len(b or b"")))
        self.end_headers()
        self.wfile.write(b or b"")
srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Mempool)
threading.Thread(target=srv.serve_forever, daemon=True).start()
with open(f"{h4}/blockclock/settings.conf", "a") as f: f.write("api=http://127.0.0.1:%d/api\n" % srv.server_address[1])
from mock_daemons import MockDaemons
with MockDaemons(f"{TMP}/s", wifi_radio=1, wifi_state="CONNECTED") as md:
    e = dict(ENV, **md.env(), CYBERSLATE_HOME=h4, CYBERSLATE_LOG=f"{h4}/logs/sleep.txt", CYBERSLATE_FAKE_IP="192.168.1.9")
    subprocess.run([host, "sleep-sync", "--force"], env=e, capture_output=True, timeout=200)
st = read(f"{h4}/blockclock/cache/stats").split()
check("4. the wake's sync: the new height and price kept", st[:2] == ["999999", "101234.00"], str(st) + read(f"{h4}/logs/sleep.txt")[-300:])
check("4. … and the history (prices.txt)", read(f"{h4}/blockclock/cache/prices.txt").count("\n") >= 300)
check("4. … the sync logged", "blockclock synced" in read(f"{h4}/logs/sleep.txt"), read(f"{h4}/logs/sleep.txt")[-300:])
sleepscreen(h4, "blockclock", f"{TMP}/4b.png")
check("4. the face drawn after it differs (its new numbers)", os.path.exists(f"{TMP}/4b.png") and not same(f"{TMP}/4b.png", f"{TMP}/4a.png"))

# 5. a Python app with no face: Today
h5 = home("quizme")
check("5. an app with no face: Today", sleepscreen(h5, "quizme", f"{TMP}/5.png") and same(f"{TMP}/5.png", f"{REF}/sleep-today.png"),
      read(f"{h5}/logs/sleep.txt")[-300:])

# 6. an app given a face (Quizme, here only): it says so at its next start; Screensaver offers it (its card captured);
#    chosen there, it is what `cyberslate sleepscreen` draws
QM = f"{KD}/vibe/quizme/main.py"
q = open(QM).read()
q = q.replace("    home = Decks\n", "    home = Decks\n    sleep = QFace\n")
q = q.replace("class QuizApp(kit.App):", "class QFace(Screen):\n    name = 'qface'\n    def draw(self, d):\n"
              "        d.clear(WHITE)\n        d.text_box(SANS, 20, MARGIN, 400, DW - 2 * MARGIN, 100, CENTRE, BLACK, 'A card to think about')\n\n\n"
              "class QuizApp(kit.App):")
with open(QM, "w") as f: f.write(q)
h6 = home("today")
e = dict(ENV, CYBERSLATE_HOME=h6, CYBERSLATE_LOG=f"{h6}/logs/shot.txt")
subprocess.run([host, "shot", "quizme", f"{TMP}/6q.png"], env=e, capture_output=True, timeout=60)
check("6. a new face: said at its start", read(f"{h6}/pyapps/quizme.caps") == "face=1\nsync=0\nbg=0\n", read(f"{h6}/pyapps/quizme.caps"))
subprocess.run([host, "shot", "screensaver", f"{TMP}/6s.png", "4000"], env=e, capture_output=True, timeout=60)
check("6. Screensaver offers it: its card captured", os.path.exists(f"{h6}/pyapps/quizme.face.png"), read(f"{h6}/logs/shot.txt")[-300:])
from drive import Slate
s = Slate("screensaver", host=host, env={k: e[k] for k in ("CYBERSLATE_DIR",)}, seed=h6, wait=2.5)
s.tap(619, 687, wait=1.0)   # (the sixth card: after Today, Block Clock, Photo, None, Mempool)
check("6. chosen there", "mode=quizme" in read(f"{s.home}/config/screensaver.conf"), read(f"{s.home}/config/screensaver.conf") + s.logtext()[-300:])
s.close()
with open(f"{h6}/config/screensaver.conf", "w") as f: f.write("mode=quizme\n")
check("6. … and drawn as the sleep screen", sleepscreen(h6, "quizme", f"{TMP}/6.png") and not same(f"{TMP}/6.png", f"{REF}/sleep-today.png")
      and "its sleep face drawn" in read(f"{h6}/logs/pyapp-quizme.txt"), read(f"{h6}/logs/pyapp-quizme.txt")[-300:])

# 7. an app made while the CyberSlate runs (the slate's own agent writes one; the check's start says what it offers):
#    a long-lived process that scanned the folders earlier must find its face without Apps coming to the front (tested
#    via the power menu's sleep-screen cards here; on the slate this covers the long-lived sleep watcher)
s = Slate("apps", host=host, env={k: e[k] for k in ("CYBERSLATE_DIR",)}, seed=h6, wait=2.5)
os.makedirs(f"{KD}/vibe/newface")
with open(f"{KD}/vibe/newface/main.py", "w") as f:
    f.write('import kit\nfrom slate import BLACK, DH, DW, WHITE, Draw, Screen\n\n\nclass Home(kit.KitScreen):\n    name = "newface"\n\n'
            '    def draw(self, d: Draw) -> None:\n        d.clear(WHITE)\n        d.header("New face")\n\n\n'
            'class Face(Screen):\n    name = "newface_face"\n\n    def draw(self, d: Draw) -> None:\n        d.clear(WHITE)\n'
            '        d.disc(DW / 2, DH / 2, 200, BLACK)\n\n\nclass NewFace(kit.App):\n    id = "newface"\n    home = Home\n    sleep = Face\n\n\n'
            'app = NewFace()\n')
with open(f"{KD}/vibe/newface/app.json", "w") as f: f.write('{"name": "New face"}\n')
os.makedirs(f"{s.home}/pyapps", exist_ok=True)
with open(f"{s.home}/pyapps/newface.caps", "w") as f: f.write("face=1\nsync=0\nbg=0\n")
s._line("powerkey 1 0 0 0"); s.wait(1.5)          # (the power button: its menu, over Apps)
s.tap(658, 912, wait=4.0)                         # (the sleep screen's ⌄: the cards)
check("7. an app made since the start: found without Apps in front", s.logged("pyapp: a new app: newface"), s.logtext()[-400:])
check("7. … its face offered (its card captured)", os.path.exists(f"{s.home}/pyapps/newface.face.png"), s.logtext()[-400:])
s.close()

shutil.copy(f"{TMP}/6s.png", os.environ["KEEP"]) if os.environ.get("KEEP") else None
shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
