#!/usr/bin/env python3
"""
tests/manifest-test.py — a Python app is its folder (pyapp.c's pa_scan, app_apps.c's apps_build), by real
taps on the Mac, in a CYBERSLATE_DIR of its own with apps made here (never the repo's):
  1. A folder with a main.py and an app.json is an app: its tile is in Apps where "after" says, under its name; a tap
     opens it; `cyberslate shot ID` and its deep link ID:settings open it by name.
  2. Its own glyph ("icon": shapes) is drawn; a folder with only a main.py is an app too, named after the folder, its
     initial on its tile, the last of the apps.
  3. A folder copied in while cyberslate runs is an app the next time Apps comes to the front: no build, no restart.
  4. The open app's header has the Settings button, which opens the screen its manifest names as its Settings.
  5. A system key goes with app.https(auth="keys") only once the system grants it (SECRETS/grants/ID), only to the
     grant's hosts; an app can't give itself one, widen it by a URL in a key file, or replace a secret by a file in config/.
Usage: python3 -I tests/manifest-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server, json, os, shutil, subprocess, sys, tempfile, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT, PANEL_W, PANEL_H

host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)))

TMP = tempfile.mkdtemp(prefix="manifest-test-")
KD = f"{TMP}/dir"
os.makedirs(f"{KD}/pyapps")
for d in ("fonts", "dict", "skills", "icons"): os.symlink(f"{ROOT}/device/{d}", f"{KD}/{d}")
os.symlink(f"{ROOT}/py", f"{KD}/py")

MAIN = '''import slate
from slate import *

class Main(Screen):
    name = "main"
    def enter(self): log("opened: main")
    def draw(self, d):
        d.clear(WHITE)
        d.header("%(id)s")
        d.text_box(SEMI, 20, MARGIN, 300, DW - 2 * MARGIN, 80, CENTRE, BLACK, "A folder, no C")
    def event(self, e):
        if e.type == "tap" and e.hot == HOT_BACK: self.app.pop()

class Settings(Main):
    name = "settings"
    def enter(self): log("opened: settings")

app = slate.App("%(id)s", Main)
def goto_settings(a): a.push(Settings)
%(more)s
'''


def make(id, manifest=None, more="", where=None):
    d = f"{where or KD + '/pyapps'}/{id}"
    os.makedirs(d)
    with open(f"{d}/main.py", "w") as f: f.write(MAIN % {"id": id, "more": more})
    if manifest is not None:
        with open(f"{d}/app.json", "w") as f: json.dump(manifest, f)
    return d


def usage_ids():
    """the ids `cyberslate APP` takes, in Apps' order (its usage text)"""
    r = subprocess.run([host, "nosuchapp"], env=dict(os.environ, CYBERSLATE_DIR=KD, CYBERSLATE_HOME=TMP), capture_output=True, text=True)
    return r.stderr.split("\n")[0].replace("usage: cyberslate ", "").split("|")


SEED = f"{TMP}/seed"   # the invented home, every app hidden but Papers and the ones made here: Apps is one page of them
def seed():
    if not os.path.isdir(SEED): shutil.copytree(f"{ROOT}/tools/shots-seed", SEED)
    os.makedirs(f"{SEED}/logs", exist_ok=True)
    mine = [n for n in os.listdir(f"{KD}/pyapps")]
    with open(f"{SEED}/config/hidden.conf", "w") as f:
        f.write("".join("%s=1\n" % i for i in usage_ids() if i not in mine + ["papers"]))
    return SEED


def slate(app="apps", env=None):
    e = {"CYBERSLATE_DIR": KD}
    e.update(env or {})
    return Slate(app, host=host, seed=seed(), env=e, wait=2.5)


def pylog(s, id):
    try: return open(f"{s.home}/logs/pyapp-{id}.txt", errors="replace").read()
    except OSError: return ""


def shot_cli(name, out, env=None):
    home = f"{TMP}/home-{len(os.listdir(TMP))}"
    shutil.copytree(seed(), home)
    e = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=KD, CYBERSLATE_SECRETS=f"{TMP}/nosec", CYBERSLATE_SCREEN=f"{PANEL_W}x{PANEL_H}@300", CYBERSLATE_STORAGE_TEST="1")
    e.update(env or {})
    r = subprocess.run([host, "shot", name, out], env=e, capture_output=True, text=True, timeout=60)
    return r.returncode == 0 and os.path.exists(out) and os.path.getsize(out) > 0, home


def tiles(s, *names):
    """those of NAMES that are tiles in Apps, in the order they are laid out (a row at a time, left to right)"""
    v = s.seen()
    return [n for _, _, n in sorted((round(t[1]), t[0], t[4]) for t in v.texts if t[4] in names)]


RING = [["ring", 0, 0, 34, 7, 1], ["disc", 0, 0, 13, 1], ["line", -30, 30, 30, -30, 5, 0.5]]
make("hello", {"name": "Hello", "what": "A folder, no C", "after": "papers", "icon": RING, "settings": "settings"})
make("plain")

# ---- 1, 2: in Apps, by its manifest; opened by a tap and by name
s = slate()
a1 = f"{TMP}/apps1.png"
s.shot(a1)
ids = usage_ids()
check("1 its id is one `cyberslate APP` takes, after the app its manifest names", ids[:2] == ["papers", "hello"] or ids[ids.index("papers") + 1] == "hello", ids[:8])
order = tiles(s, "Papers", "Hello", "Plain")   # (Papers, then Hello: "after": "papers"; then Plain: no "after")
s.press("Hello")
check("1 a folder with an app.json: its tile is after the app it names, and a tap opens it",
      order[:2] == ["Papers", "Hello"] and s.logged("apps: open hello") and "opened: main" in pylog(s, "hello"), (order, s.logtext()[-400:]))
s.back()
s.press("Plain")
check("2 a folder with only a main.py is an app: named after the folder, the last of the apps",
      order[2:] == ["Plain"] and s.logged("apps: open plain") and "opened: main" in pylog(s, "plain"), (order, s.logtext()[-300:]))
s.close()

okc, _ = shot_cli("hello", f"{TMP}/hello.png")
check("1 `cyberslate shot hello`: opened by name", okc)
okc, home = shot_cli("hello:settings", f"{TMP}/hello-settings.png")
check("1 its deep link hello:settings opens that screen", okc and "opened: settings" in open(f"{home}/logs/pyapp-hello.txt").read())
okc, _ = shot_cli("nosuchapp", f"{TMP}/none.png")
check("1 a name with no folder is no app", not okc)

# its own glyph: Apps with the shapes, and with none (its initial): the pictures differ, and only there
m = f"{KD}/pyapps/hello/app.json"
man = json.load(open(m))
shot_cli("apps", f"{TMP}/icon-ops.png")
json.dump(dict(man, icon="eye"), open(m, "w"))
shot_cli("apps", f"{TMP}/icon-named.png")
json.dump({k: v for k, v in man.items() if k != "icon"}, open(m, "w"))
shot_cli("apps", f"{TMP}/icon-none.png")
json.dump(man, open(m, "w"))
b = [open(f"{TMP}/icon-{k}.png", "rb").read() for k in ("ops", "named", "none")]
check("2 its own shapes, a system glyph by name, or its initial: three different tiles", len(set(b)) == 3)

# ---- 3: a folder copied in while it runs
s = slate()
make("late", {"name": "Late", "after": "hello"}, where=TMP)
shutil.move(f"{TMP}/late", f"{KD}/pyapps/late")
s.press("Hello"); s.back()   # (Hello opened and closed: Apps comes to the front again)
check("3 a folder copied in while cyberslate runs: found when Apps comes back", s.wait_log("pyapp: a new app: late", 3), s.logtext()[-300:])
order = tiles(s, "Hello", "Late", "Plain")
s.press("Late")
check("3 … its tile after Hello's, and it opens",
      order == ["Hello", "Late", "Plain"] and s.logged("apps: open late") and "opened: main" in pylog(s, "late"), (order, s.logtext()[-300:]))
s.back()

# ---- 3b: vibe-coded apps (KD/vibe) always follow the Vibe code app on the second page, never on the first page,
# whatever their "after" names; one "after" another is placed beside it
make("wander", {"name": "Wander", "after": "papers"}, where=f"{KD}/vibe")
make("wander2", {"name": "Wander 2", "after": "wander"}, where=f"{KD}/vibe")
make("first", {"name": "First", "last": 1})   # ("last": 1, the Vibe code app's: the first after Settings)
ids = usage_ids()   # (Beta and Settings have no id there: they sit after the last core app, "plain", with Beta's own Storytime)
check("3b a vibe-coded app that names a built-in one: after Settings all the same, the last of the vibe-coded; the built-in order as it was",
      ids.index("wander") > ids.index("hotspot") and ids[ids.index("papers") + 1] == "hello", ids)
check("3b … one that names a vibe-coded app is after it", ids[ids.index("wander") + 1] == "wander2", ids)
check('3b "last": 1 is the first after Settings, before every vibe-coded app',
      ids[ids.index("plain") + 1:ids.index("first")] == ["storytime"] and ids.index("first") + 1 == ids.index("pinknoise"), ids)
for d in ("vibe/wander", "vibe/wander2", "pyapps/first"): shutil.rmtree(f"{KD}/{d}")

# ---- 4: its Settings: the header's button in the open app (ui.h's HOT_HEADER_GENIE, which has no words)
s.press("Hello")
s.press_id(9005)
s.wait_for(lambda: "opened: settings" in pylog(s, "hello"), 3)
check("4 its header has Settings, which opens its own screen", "opened: settings" in pylog(s, "hello"), pylog(s, "hello")[-300:])
s.close()
shutil.rmtree(f"{KD}/pyapps/late")

# ---- 5: a system key only by the system's grant
seen = []
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        seen.append(self.headers.get("Authorization", ""))
        self.send_response(200); self.send_header("Content-Length", "2"); self.end_headers(); self.wfile.write(b"ok")
    def log_message(self, *a): pass
srv = http.server.HTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
URL = "http://127.0.0.1:%d/x" % srv.server_port
make("keyed", {"name": "Keyed", "keys": "keyed.env:KEYED_KEY", "host": "127.0.0.1"}, more='''
def got(r): log("keys: status %%s refused %%s error %%r" %% (r.status, r.refused, r.error))
class Ask(Main):
    def enter(self): self.app.https("%s", got, auth="keys")
app = slate.App("keyed", Ask)
''' % URL)
sec = f"{TMP}/sec"
os.makedirs(f"{sec}/grants", mode=0o700)
with open(f"{sec}/keyed.env", "w") as f: f.write("KEYED_KEY=k-777\n")


def keyed():
    s = slate("keyed", env={"CYBERSLATE_SECRETS": sec, "CYBERSLATE_FAKE_IP": "192.168.1.9"})
    for _ in range(40):
        if "keys: status" in pylog(s, "keyed"): break
        time.sleep(0.25)
    l = pylog(s, "keyed")
    s.close()
    return l


l = keyed()
check("5 no grant: the key isn't sent, whatever the app's own manifest says", "keys: status 0" in l and not seen, l[-300:])
with open(f"{sec}/grants/keyed", "w") as f: f.write("keys=keyed.env:KEYED_KEY\nhost=127.0.0.1\n")
l = keyed()
check("5 granted by the system (SECRETS/grants/keyed): sent as Bearer to the grant's host", "keys: status 200" in l and seen == ["Bearer k-777"], (l[-300:], seen))
with open(f"{sec}/grants/keyed", "w") as f: f.write("keys=keyed.env:KEYED_KEY\nhost=example.org\n")
with open(f"{sec}/keyed.env", "w") as f: f.write("KEYED_KEY=k-777\nKEYED_URL=%s\n" % URL)
seen.clear()
l = keyed()
check("5 granted for another host: not sent here, though a URL in the key file names this one", "keys: status 0" in l and not seen, (l[-300:], seen))
# a file of a secret's name put into config/ (an app can write there) never replaces the secret that is set
with open(f"{sec}/grants/keyed", "w") as f: f.write("keys=keyed.env:KEYED_KEY\nhost=127.0.0.1 example.org\n")
seed()
with open(f"{SEED}/config/keyed.env", "w") as f: f.write("KEYED_KEY=k-of-the-apps-own\n")
seen.clear()
l = keyed()
check("5 a keyed.env dropped into config/ doesn't replace the one set (and a grant may list hosts)",
      seen == ["Bearer k-777"] and "k-777" in open(f"{sec}/keyed.env").read(), (l[-300:], seen))
os.unlink(f"{SEED}/config/keyed.env")

shutil.rmtree(TMP, ignore_errors=True)
print("%d of %d passed" % (sum(ok), len(ok)))
sys.exit(0 if all(ok) else 1)
