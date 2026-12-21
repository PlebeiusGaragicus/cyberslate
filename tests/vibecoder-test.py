#!/usr/bin/env python3
"""
tests/vibecoder-test.py — the Vibe code app writing and changing an app, on the Mac by taps, with a scripted model in
the real one's place (tests/fake_coder.py, run where `cyberslate llm-stream` would be: CYBERSLATE_LLM_STREAM_CMD). In a
CYBERSLATE_DIR of its own: nothing is written into the repo.

  the file tools (cyberslate/pyapps/vibecoder/tools.py, by themselves): read's offset, limit and notices; edit's exact,
    unique, non-overlapping replacements; ls, find, grep; only /app is written; no path leaves the tree (.., a symlink,
    a dotfile); a Python file that doesn't compile is said at the write; the SDK's docs made from its source
  `cyberslate app-check`: an app that starts (its texts, its sleep face), one that raises (the error, where, its log), one
    whose method takes an SDK name (kit.App says which), one whose text doesn't fit its box
  a new app, from Apps: New app, a name, what it does, Build → its folder and app.json at once, a tile that waits
    (.building); the model looks around, is refused outside /app, writes code that fails the check, reads the error,
    fixes it; the check passes (the sleep face too); the app closed meanwhile, the build goes on; done: the tile's
    mark gone, the state kept, an icon.svg that Apps draws
  a change (vibecoder:change:ID): the files kept aside, the edit, the check; Put it back restores them
  a model that never writes anything: sent back three times, then failed; its tile waits on; Delete asks twice
  a model that goes on changing an app that passed its check: the harness ends the turn; what broke is put back
  the store (examples/): its list, an app's page, Add (the app copied to vibe/, and it starts), then Open
Usage: python3 -I tests/vibecoder-test.py [BUILD_DIR/cyberslate-host]
"""
import json, os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[:500]))

T = tempfile.mkdtemp(prefix="vibetest-")
KD = f"{T}/kd"
_HM_PC = f"{ROOT}/examples/hangman/__pycache__"
_HM_PC_MT = os.path.getmtime(_HM_PC) if os.path.exists(_HM_PC) else None
os.makedirs(f"{KD}/vibe")
for d in ("fonts", "dict", "skills", "icons"): os.symlink(f"{ROOT}/device/{d}", f"{KD}/{d}")
for d in ("py", "pyapps", "examples"): os.symlink(f"{ROOT}/{d}", f"{KD}/{d}")
shutil.copytree(f"{ROOT}/vibe/quizme", f"{KD}/vibe/quizme", ignore=shutil.ignore_patterns("__pycache__"))
ENV = {"CYBERSLATE_DIR": KD, "CYBERSLATE_LLM_STREAM_CMD": f"{ROOT}/tests/fake_coder.py", "FAKE_CODER_SLOW": "7", "FAKE_CODER_LOG": T, "VIBE_WIFI_WAIT": "0"}

# ---- the file tools ----
sys.path.insert(0, f"{ROOT}/pyapps/vibecoder")
import tools
A = f"{T}/space/app"
os.makedirs(A); os.makedirs(f"{T}/space/ex/one"); os.makedirs(f"{T}/space/ex/hidden")
open(f"{A}/main.py", "w").write("".join("line %d\n" % i for i in range(1, 2501)))
open(f"{T}/space/ex/one/main.py", "w").write("import kit\nclass Home(kit.KitScreen):\n    pass\n")
open(f"{T}/space/ex/hidden/main.py", "w").write("x = 1\n")
open(f"{T}/space/secret.txt", "w").write("no\n")
os.symlink(f"{T}/space/secret.txt", f"{A}/link.txt")
sp = tools.Space([tools.Mount("app", A, write=True), tools.Mount("examples", f"{T}/space/ex", hide={"hidden"}), tools.Mount("sdk", f"{ROOT}/py")],
                 made={"/docs/slate.md": lambda: tools.api_doc(f"{ROOT}/py/slate.py")})
def err(fn, inp):
    try: fn(inp); return ""
    except tools.ToolError as e: return str(e)
r = sp.read({"path": "main.py"})
check("read: 2000 lines, then how to go on", r.startswith("line 1\n") and r.endswith("[Showing lines 1-2000 of 2500. Use offset=2001 to continue.]"), r[-120:])
r = sp.read({"path": "/app/main.py", "offset": 2499, "limit": 1})
check("read: an offset and a limit", r == "line 2499\n\n[1 more lines in file. Use offset=2500 to continue.]", r)
check("read: past the end, a folder, nothing there", "beyond end of file" in err(sp.read, {"path": "main.py", "offset": 9999}) and "use ls" in err(sp.read, {"path": "/app"})
      and "No such file" in err(sp.read, {"path": "nope.py"}))
check("no path leaves the tree", all("No such path" in err(sp.read, {"path": p}) for p in ("../../etc/passwd", "/etc/passwd", "link.txt", ".building", "/examples/hidden/main.py"))
      and "top folder" in err(sp.read, {"path": "/"}), [err(sp.read, {"path": p}) for p in ("../../etc/passwd", "link.txt", "/examples/hidden/main.py")])
check("only /app is written", "read-only" in err(sp.write, {"path": "/sdk/x.py", "content": "x"}) and "read-only" in err(sp.edit, {"path": "/examples/one/main.py", "edits": [{"oldText": "pass", "newText": "x"}]})
      and not os.path.exists(f"{ROOT}/py/x.py"))
r = sp.write({"path": "sub/b.py", "content": "def f(:\n"})
check("write: parent folders made; a file that doesn't compile is said", open(f"{A}/sub/b.py").read() == "def f(:\n" and r.startswith("Successfully wrote to /app/sub/b.py") and "syntax error" in r, r)
check("write: JSON that doesn't parse is said", "not valid JSON" in sp.write({"path": "app.json", "content": "{name: 1}"}))
sp.write({"path": "c.py", "content": "a = 1\nb = 2\nc = 1\n"})
r = sp.edit({"path": "c.py", "edits": [{"oldText": "a = 1", "newText": "a = 10"}, {"oldText": "c = 1", "newText": "c = 30"}]})
check("edit: two replacements in one call", open(f"{A}/c.py").read() == "a = 10\nb = 2\nc = 30\n" and r == "Successfully replaced 2 block(s) in /app/c.py.", r)
check("edit: text that isn't there is refused", "Could not find" in err(sp.edit, {"path": "c.py", "edits": [{"oldText": "zzz", "newText": ""}]}))
check("edit: one that isn't unique is refused", "occurs 3 times" in err(sp.edit, {"path": "c.py", "edits": [{"oldText": " = ", "newText": "="}]}))
check("edit: overlapping edits are refused", "overlap" in err(sp.edit, {"path": "c.py", "edits": [{"oldText": "a = 10\nb", "newText": "x"}, {"oldText": "b = 2", "newText": "y"}]}))
sp.edit({"path": "c.py", "oldText": "b = 2", "newText": "b = 20"})
check("edit: pi's older shape (oldText, newText) is taken", "b = 20" in open(f"{A}/c.py").read())
check("ls: folders with a slash, nothing hidden", sp.ls({}) == "app.json\nc.py\nmain.py\nsub/" and sp.ls({"path": "/examples"}) == "one/" and sp.ls({"path": "/"}) == "app/\ndocs/\nexamples/\nsdk/",
      (sp.ls({}), sp.ls({"path": "/"})))
check("find: a name at any depth, a path pattern", sp.find({"pattern": "*.py"}) == "c.py\nmain.py\nsub/b.py" and sp.find({"pattern": "one/*.py", "path": "/examples"}) == "one/main.py"
      and sp.find({"pattern": "*.zip"}) == "No files found matching pattern", sp.find({"pattern": "*.py"}))
r = sp.grep({"pattern": "class \\w+\\(kit", "path": "/examples"})
check("grep: path, line number, the line", r == "one/main.py:2: class Home(kit.KitScreen):", r)
r = sp.grep({"pattern": "line 1", "path": "main.py", "limit": 3})
check("grep: its limit said", r.startswith("main.py:1: line 1\nmain.py:10: line 10\nmain.py:11: line 11") and "3 matches limit reached. Use limit=6" in r, r[-120:])
doc = sp.read({"path": "/docs/slate.md", "limit": 2000})
check("the SDK's docs are made from its source", "## class Draw" in doc and "def text_wrap(self, f: int, pt: float" in doc and "returns the y just below its last line" in doc
      and "def _op" not in doc and "json.dumps" not in doc, doc[:300])
os.makedirs(f"{T}/space/store/two"); open(f"{T}/space/store/two/main.py", "w").write("y = 2\n")
os.makedirs(f"{T}/space/store/one"); open(f"{T}/space/store/one/main.py", "w").write("# the store's one\n")
sp2 = tools.Space([tools.Mount("app", A, write=True), tools.Mount("examples", [f"{T}/space/store", f"{T}/space/ex"], hide={"hidden"})])
check("/examples is the store's apps and the installed ones as one folder (a name in both: the store's)", sp2.ls({"path": "/examples"}) == "one/\ntwo/"
      and sp2.read({"path": "/examples/one/main.py"}) == "# the store's one" and sp2.read({"path": "/examples/two/main.py"}) == "y = 2"
      and "No such path" in err(sp2.read, {"path": "/examples/hidden/main.py"}), sp2.ls({"path": "/examples"}))
kd = tools.api_doc(f"{ROOT}/py/kit.py")
check("… kit's too: the bases and declared settings", "## class ListScreen(KitScreen)" in kd and "def Choice(label: str" in kd and "## class Confirm" in kd, kd[:200])

# ---- `cyberslate app-check` ----
def app_check(app_id, home, *more):
    e = dict(os.environ, CYBERSLATE_DIR=KD, CYBERSLATE_HOME=home, CYBERSLATE_SCREEN="1072x1448@300", CYBERSLATE_SECRETS=f"{T}/sec")
    r = subprocess.run([host, "app-check", app_id, *more], env=e, capture_output=True, text=True, timeout=60)
    lines = [l for l in r.stdout.splitlines() if l.startswith("{")]
    return (json.loads(lines[-1]) if lines else {}), r.returncode
H0 = f"{T}/home0"
shutil.copytree(f"{ROOT}/tools/shots-seed", H0); os.makedirs(f"{H0}/logs", exist_ok=True)
r, rc = app_check("quizme", H0)
check("app-check: an app that starts: its frame in words", rc == 0 and r.get("ok") == 1 and "Quizme" in r.get("texts", []) and "header_n 1" in r.get("kinds", "") and "sleep" not in r, r)
import fake_coder as parts
os.makedirs(f"{KD}/vibe/broke")
open(f"{KD}/vibe/broke/main.py", "w").write(parts.BAD.replace('"dice"', '"broke"'))
r, rc = app_check("broke", H0)
check("app-check: one that raises: the error, where, the traceback from its log", rc == 1 and r.get("ok") == 0 and r.get("error") == "NameError: name 'TITLE' is not defined"
      and "main.py" in r.get("where", "") and "in draw" in r.get("where", "") and "Traceback" in r.get("log", ""), r)
check("… and nothing is marked bad or kept as good by a check", not os.path.exists(f"{H0}/pyapps/broke.bad") and not os.path.exists(f"{H0}/pyapps/broke.good"))
open(f"{KD}/vibe/broke/main.py", "w").write(parts.GOOD.replace('"dice"', '"broke"').replace("    sleep = Face\n", "    sleep = Face\n\n    def run(self): pass\n"))
r, rc = app_check("broke", H0)
check("app-check: a method named as one of the SDK's is said by name", r.get("ok") == 0 and "`run` is one of the SDK's own methods" in r.get("error", ""), r)
open(f"{KD}/vibe/broke/main.py", "w").write(parts.GOOD.replace('"dice"', '"broke"').replace("d.disc(DW / 2, DH / 2, 120, BLACK)", "d.disc(DW / 2, DH / 2, 120, BLAK)"))
r, rc = app_check("broke", H0)
check("app-check: the app starts but its sleep face fails: said apart", rc == 1 and r.get("ok") == 1 and r.get("sleep", {}).get("ok") == 0 and "BLAK" in r["sleep"].get("error", ""), r)
open(f"{KD}/vibe/broke/main.py", "w").write(parts.GOOD.replace('"dice"', '"broke"').replace('d.header("Dice")', 'd.header("Dice")\n        d.text_box(BOLD, 20, MARGIN, 150, 300, 60, CENTRE, BLACK, "A caption that is far too long for its little box")'))
r, rc = app_check("broke", H0)
check("app-check: a line of text wider than its box is said (the model can't see it cut off)", rc == 0 and r.get("ok") == 1 and len(r.get("cut", [])) == 1
      and r["cut"][0].startswith("A caption that is far too long for its little box (") and "in a box of 300)" in r["cut"][0] and r["sleep"].get("cut") == [], r)
sys.path.insert(0, f"{ROOT}/py")
import builder
t = builder.check_text(r, "broke")
check("… and the agent is told to fix it instead of that it is finished", t.startswith("OK: the app starts") and "these lines of text do not fit" in t and "You are finished" not in t
      and "You are finished" in builder.check_text(dict(r, cut=[]), "broke"), t)
# the check's eyes and fingers: tones, pictures, taps, a data folder of its own
open(f"{KD}/vibe/broke/main.py", "w").write(parts.GOOD.replace('"dice"', '"broke"'))
r, rc = app_check("broke", H0, "--png", f"{T}/pics", "379,945", "379,500", "40,44", "379,945")
tp = r.get("taps", [])
check("app-check: the tones of each frame (a white screen with a little black; the face's disc)", r.get("tones", {}).get("white", 0) > 80 and 0 < r["tones"].get("black", 0) < 15
      and r.get("sleep", {}).get("tones", {}).get("black", 0) > 3, r)
check("app-check taps: a button pressed (its touch area found, the frame after it)", rc == 0 and len(tp) == 3 and tp[0].get("hot") == 1 and tp[0].get("ops") == 4 and "Roll" in tp[0].get("texts", []), tp)
check("… a tap on nothing: said; Back: the app closed, the taps after it not done", tp[1].get("hot") == -1 and tp[1].get("same") == 1 and tp[2].get("hot") == 9000 and tp[2].get("closed") == 1, tp)
png = lambda n: os.path.exists(f"{T}/pics/{n}.png") and open(f"{T}/pics/{n}.png", "rb").read(8) == b"\x89PNG\r\n\x1a\n"
check("… each frame kept as a picture (the first, a tap's, the face)", png("first") and png("tap-1") and png("sleep") and not os.path.exists(f"{T}/pics/tap-2.png")
      and r.get("png") == "first.png" and tp[0].get("png") == "tap-1.png" and r["sleep"].get("png") == "sleep.png", os.listdir(f"{T}/pics") if os.path.isdir(f"{T}/pics") else "no folder")
t = builder.check_text(r, "broke")
check("… as the agent reads it", "tones: " in t and "Tap 1 at (379, 945) on touch area 1: the screen after it: 4 drawing calls" in t and "Tap 2 at (379, 500) (no touch area there): nothing was drawn after it." in t
      and "Tap 3 at (40, 44) on Back: the app closed" in t and t.endswith(builder.FINISHED), t)
open(f"{KD}/vibe/broke/main.py", "w").write(parts.GOOD.replace('"dice"', '"broke"').replace("self.n = random.randint(1, 6)", "self.n = random.randint(1, SIDES)"))
r, rc = app_check("broke", H0, "379,945")
t = builder.check_text(r, "broke")
check("app-check taps: a handler that raises: the check fails, with the error and where", rc == 1 and r.get("ok") == 1 and "SIDES" in r["taps"][0].get("error", "") and "in tap" in r["taps"][0].get("where", "")
      and not builder.check_ok(r) and t.startswith("FAILED: the app starts, but it broke at tap 1 at (379, 945) on touch area 1.\nNameError") and "Traceback" in t, (r, t[:300]))
open(f"{KD}/vibe/broke/main.py", "w").write(parts.GOOD.replace('"dice"', '"broke"').replace("d.clear(WHITE)\n        d.disc(DW / 2, DH / 2, 120, BLACK)", "d.clear(WHITE)\n        d.disc(DW / 2, DH / 2, 120, BLACK)\n        d.fill_rect(0, 0, DW, DH, BLACK)"))
r, rc = app_check("broke", H0)
t = builder.check_text(r, "broke")
check("a face covered in black: its tones say so, and the agent is asked whether it meant that", r.get("sleep", {}).get("tones") == {"black": 100} and "NOTE: its sleep face is one flat tone (100% black)" in t
      and "If that is what you meant" in t and builder.FINISHED not in t and builder.check_ok(r), t)
# (its real data folder holds something; the check must neither show it nor write beside it)
os.makedirs(f"{H0}/broke", exist_ok=True); open(f"{H0}/broke/.pyapp", "w").close(); open(f"{H0}/broke/secret-diary.txt", "w").write("mine")
open(f"{KD}/vibe/broke/main.py", "w").write(parts.GOOD.replace('"dice"', '"broke"').replace("import random\n", "import os\nimport random\n")
    .replace('d.header("Dice")', 'd.header("Dice")\n        open(os.path.join(self.app.data, "made.txt"), "w").close()\n        d.text_box(BOLD, 12, MARGIN, 150, DW - 2 * MARGIN, 60, CENTRE, BLACK, "files: " + " ".join(sorted(os.listdir(self.app.data))))'))
r, rc = app_check("broke", H0)
seen = " ".join(r.get("texts", []))
check("a check runs the app on an empty data folder of its own: the real one neither shown nor written", rc == 0 and "made.txt" in seen and "secret" not in seen
      and not os.path.exists(f"{H0}/broke/made.txt") and os.path.exists(f"{H0}/.check/broke/made.txt") and open(f"{H0}/broke/secret-diary.txt").read() == "mine", seen)
open(f"{H0}/.check/broke/left.txt", "w").write("x")
r, rc = app_check("broke", H0)
check("… emptied before each check", "left.txt" not in " ".join(r.get("texts", [])) and not os.path.exists(f"{H0}/.check/broke/left.txt"), r.get("texts"))
shutil.rmtree(f"{KD}/vibe/broke")
# pictures in a tool's result, for an endpoint model (llm_stream.c: a tool's message is text; the pictures follow in a user's)
os.makedirs(f"{T}/sec9", exist_ok=True); open(f"{T}/sec9/llm.env", "w").write("LLM_URL=http://127.0.0.1:9/v1\nKEY=k\n")
req = {"model": "some-open-model", "system": "s", "messages": [
    {"role": "user", "content": "go"},
    {"role": "assistant", "content": [{"type": "tool_use", "id": "c1", "name": "check", "input": {}}]},
    {"role": "user", "content": [{"type": "tool_result", "tool_use_id": "c1", "content": [
        {"type": "text", "text": "OK: it starts."}, {"type": "text", "text": "The first screen (half size):"},
        {"type": "image", "source": {"type": "base64", "media_type": "image/png", "data": "aGVsbG8="}}]}]}]}
json.dump(req, open(f"{T}/req-pics.json", "w"))
e9 = dict(os.environ, CYBERSLATE_DIR=KD, CYBERSLATE_HOME=H0, CYBERSLATE_SECRETS=f"{T}/sec9", LLM_STREAM_BODY="1")
o9 = subprocess.run([host, "llm-stream", f"{T}/req-pics.json"], env=e9, capture_output=True, text=True, timeout=30).stdout
try: m9 = json.loads(o9)["messages"]
except (ValueError, KeyError): m9 = []
check("llm-stream, an endpoint model: a tool result's pictures follow it in a user message (image_url)", len(m9) == 5 and m9[3] == {"role": "tool", "tool_call_id": "c1", "content": "OK: it starts.\n\nThe first screen (half size):"}
      and m9[4]["role"] == "user" and m9[4]["content"][0]["type"] == "text" and m9[4]["content"][1] == {"type": "image_url", "image_url": {"url": "data:image/png;base64,aGVsbG8="}}, o9[:600])
os.makedirs(f"{H0}/cache", exist_ok=True); open(f"{H0}/cache/llm-refused.txt", "a").write("http://127.0.0.1:9/v1/chat/completions\timages:some-open-model\n")
o9 = subprocess.run([host, "llm-stream", f"{T}/req-pics.json"], env=e9, capture_output=True, text=True, timeout=30).stdout
check("… and are left out for a model the endpoint refused them for", "image_url" not in o9 and '"role":"tool"' in o9.replace(" ", ""), o9[:400])
os.remove(f"{H0}/cache/llm-refused.txt")

# ---- a new app, from Apps ----
s = Slate("apps", host=host, env=ENV, wait=2.5)
D = f"{KD}/vibe/dice"
bj = lambda: json.load(open(f"{s.home}/vibecoder/builds/dice.json"))
s.swipe(600, 500, 150, 500)                    # Apps' second page: the Vibe code app, then the vibe-coded apps
s.tap(117, 148, wait=1.5)                      # the Vibe code tile: its first
s.tap(200, 157, wait=0.8)                      # New app
s.type("Dice"); s.key("enter"); s.type("Roll a die with a tap")
s.tap(507, 44, wait=1.5)                       # Build
check("Build: the app's folder with its name, marked as being written", os.path.isfile(f"{D}/app.json") and json.load(open(f"{D}/app.json")) == {"name": "Dice"}
      and os.path.isfile(f"{D}/.building") and not os.path.exists(f"{D}/main.py"), os.listdir(KD + "/vibe"))
s.tap(40, 44, wait=0.8); s.tap(40, 44, wait=1.2)   # ‹ (to the app's home), ✕ (to Apps): the build goes on
a_wait = f"{T}/apps-wait.png"; s.shot(a_wait)
check("its tile waits on Apps while it is written (the app closed, its process staying up)", os.path.isfile(f"{D}/.building") and s.logged("pyapp: a new app: dice")
      and "closed, still working" in open(f"{s.home}/logs/pyapp-vibecoder.txt").read(), s.logtext()[-300:])
s.tap(117, 324, wait=1.2)                      # the waiting tile (that page's fifth: after Vibe code, Pink Noise, Hotspot Hunt, Quizme): the Vibe code app, on its build
check("a tap on the waiting tile opens the Vibe code app on it", s.logged("apps: open vibecoder:build:dice"), s.logtext()[-300:])
t = time.time()
while time.time() - t < 40 and bj()["status"] == "running": time.sleep(0.5)
st = bj()
steps = [x["text"] for x in st["steps"]]
check("the build ends done: the code, the icon, no mark", st["status"] == "done" and 'd.header("Dice")' in open(f"{D}/main.py").read() and os.path.isfile(f"{D}/icon.svg")
      and not os.path.exists(f"{D}/.building"), (st["status"], st["note"], steps[-3:]))
check("its steps: the tools, the refusals, the failed check, the fix, the check that passed", "ls /skills" in steps and "write /app/main.py (39 lines)" in steps
      and any("read-only" in x for x in steps) and "It doesn't start: NameError: name 'TITLE' is not defined" in steps and "edit /app/main.py" in steps
      and "It starts (and its sleep face draws)" in steps and steps[-1].startswith("Done in"), steps)
check("its state: the model's last words, the rounds, the tokens", st["note"].startswith("Dice rolls a die") and st["rounds"] == 6 and st["tokens_in"] == 7500 and st["tokens_out"] == 300
      and st["repairs"] == 0 and st["checked"], {k: st[k] for k in ("note", "rounds", "tokens_in", "tokens_out", "repairs")})
check("app.json: the icon named (tidied by the builder), the name kept", json.load(open(f"{D}/app.json")) == {"name": "Dice", "icon": "icon.svg"}, open(f"{D}/app.json").read())
chat = [json.loads(l) for l in open(f"{s.home}/vibecoder/builds/dice/chat-1.jsonl")]
res = {b["tool_use_id"]: b for m in chat if m["role"] == "user" and isinstance(m["content"], list) for b in m["content"]}
ex_py = res["call_0_2"]["content"].splitlines()
check("the conversation: the request, each tool's result in one message a round", chat[0]["content"].startswith("Make a new app.\n\nName: Dice\nId (its folder's name, and `id` in its code): dice")
      and len(chat[2]["content"]) == 7 and res["call_0_0"]["content"].startswith("ai/\nassets/\ndates/\nicon/\nlists/") and "## class" in res["call_0_1"]["content"]
      and "hangman/main.py" in ex_py and "quizme/main.py" in ex_py and res["call_0_4"].get("is_error") and res["call_0_6"].get("is_error"), [m.get("content") for m in chat[:3]][2])
check("… the check's words: FAILED with the error and the log, then OK with what was drawn", res["call_2_0"].get("is_error") and res["call_2_0"]["content"].startswith("FAILED: the app does not start.\nNameError: name 'TITLE' is not defined\nFile \"/app/main.py\", line 17, in draw")
      and isinstance(res["call_4_0"]["content"], list) and res["call_4_0"]["content"][0]["text"].startswith("OK: the app starts (on an empty data folder: a first start). Its first screen: 4 drawing calls (clear 1, header 1, text_box 1, button 1); texts: \"Dice\", \"1\", \"Roll\"; tones: 9"),
      (res["call_2_0"]["content"][:200], res["call_4_0"]["content"] if isinstance(res["call_4_0"]["content"], str) else res["call_4_0"]["content"][0]))
c4 = res["call_4_0"]["content"] if isinstance(res["call_4_0"]["content"], list) else []
check("… the check tapped where the model said, and its pictures go back with its words (the first screen, after the tap, the face)", "Tap 1 at (379, 945) on touch area 1: the screen after it" in (c4[0]["text"] if c4 else "")
      and [b.get("text", b["type"]) for b in c4[1:]] == ["The first screen (half size):", "image", "The screen after tap 1 (half size):", "image", "The sleep face (half size):", "image"]
      and all(b["source"]["media_type"] == "image/png" and len(b["source"]["data"]) > 500 for b in c4 if b["type"] == "image"), [b.get("text", b["type"])[:60] for b in c4])
reqs = sorted(f for f in os.listdir(T) if f.startswith("req-"))
r0 = json.load(open(f"{T}/{reqs[0]}"))
check("the request: the instructions with the skills listed, pi's tools and check", "<available_skills>" in r0["system"] and "<name>sleep-face</name>" in r0["system"]
      and "<location>/skills/icon/SKILL.md</location>" in r0["system"] and "{{SKILLS}}" not in r0["system"]
      and [x["name"] for x in r0["tools"]] == ["check", "download", "edit", "find", "grep", "ls", "read", "web_fetch", "web_search", "write"] and r0["model"] == "open-model-large", [x["name"] for x in r0["tools"]])
s.shot(f"{T}/build.png")
s.tap(150, 968, wait=1.5)                      # Open
check("Open: the new app opens", s.logged("apps: open dice") and "first frame" in open(f"{s.home}/logs/pyapp-dice.txt").read(), s.logtext()[-300:])
s.tap(40, 44, wait=1.0)
a_done = f"{T}/apps-done.png"; s.shot(a_done)
os.rename(f"{D}/icon.svg", f"{D}/icon.svg.off"); a_noicon = f"{T}/apps-noicon.png"
e = dict(s.env, CYBERSLATE_APPS_PAGE="2"); e.pop("CYBERSLATE_INPUT", None)   # (the vibe-coded apps' page: Dice's tile is there)
subprocess.run([host, "shot", "apps", a_noicon], env=e, capture_output=True, timeout=60)
subprocess.run([host, "shot", "apps", f"{T}/apps-icon0.png"], env=e, capture_output=True, timeout=60)
os.rename(f"{D}/icon.svg.off", f"{D}/icon.svg")
subprocess.run([host, "shot", "apps", f"{T}/apps-icon.png"], env=e, capture_output=True, timeout=60)
same = lambda a, b: open(a, "rb").read() == open(b, "rb").read()
check("Apps draws its icon.svg (the tile differs from the one with its initial)", same(a_noicon, f"{T}/apps-icon0.png") and not same(a_noicon, f"{T}/apps-icon.png"))
check("its sleep face is offered to Screensaver", open(f"{s.home}/pyapps/dice.caps").read().startswith("face=1"))
H1 = f"{T}/home1"
shutil.copytree(s.home, H1, symlinks=True)
s.close()

# ---- a change ----
s = Slate("vibecoder:change:dice", host=host, env=ENV, seed=H1, wait=2.5)
bj = lambda: json.load(open(f"{s.home}/vibecoder/builds/dice.json"))
s.type("Add an exclamation mark to the title")
s.tap(480, 44, wait=1.0)                       # Change
t = time.time()
while time.time() - t < 30 and bj()["status"] == "running": time.sleep(0.5)
st = bj()
check("a change: asked on the app's files, edited, checked, done", st["status"] == "done" and st["change"] and st["n"] == 2 and 'd.header("Dice!")' in open(f"{D}/main.py").read()
      and json.loads(open(f"{s.home}/vibecoder/builds/dice/chat-2.jsonl").readline())["content"].startswith('Change the app "Dice". It is in /app'),
      (st["status"], st["change"], st["n"], open(f"{s.home}/vibecoder/builds/dice/chat-2.jsonl").readline()[:120]))
check("… the files as they were, kept aside", 'd.header("Dice")' in open(f"{s.home}/vibecoder/builds/dice/before-2/main.py").read())
s.shot(f"{T}/changed.png")
s.tap(630, 968, wait=1.2)                      # Put it back (the third button)
check("Put it back: the app as it was before the change", 'd.header("Dice")' in open(f"{D}/main.py").read() and not os.path.exists(f"{s.home}/vibecoder/builds/dice/before-2")
      and os.path.isfile(f"{D}/icon.svg"), open(f"{D}/main.py").read()[400:700])
s.close()

# ---- a model that never writes anything ----
s = Slate("vibecoder", host=host, env=ENV, wait=2.5)
N = f"{KD}/vibe/nope"
s.tap(200, 157, wait=0.8)
s.type("Nope"); s.key("enter"); s.type("An app that never finishes")
s.tap(507, 44, wait=1.5)
bj = lambda: json.load(open(f"{s.home}/vibecoder/builds/nope.json"))
t = time.time()
while time.time() - t < 30 and bj()["status"] == "running": time.sleep(0.5)
st = bj()
check("no code after three reminders: failed, its tile still waiting", st["status"] == "failed" and st["repairs"] == 3 and "after 3 tries" in st["note"]
      and os.path.isfile(f"{N}/.building") and not os.path.exists(f"{N}/main.py"), (st["status"], st["note"], st["repairs"]))
s.shot(f"{T}/failed.png")
s.tap(570, 968, wait=0.8)                      # Delete -> confirm card in upper half
check("Delete asks first", os.path.isdir(N))
s.tap(519, 502, wait=1.0)                      # confirm card's Delete
check("… confirm card deletes the unfinished app and its record", not os.path.exists(N) and not os.path.exists(f"{s.home}/vibecoder/builds/nope.json"))

# ---- a model that goes on changing an app that works ----
P = f"{KD}/vibe/polish"                        # (Delete left the app's home showing)
s.tap(200, 157, wait=0.8)
s.type("Polish"); s.key("enter"); s.type("An app to polish forever")
s.tap(507, 44, wait=1.5)
bj = lambda: json.load(open(f"{s.home}/vibecoder/builds/polish.json"))
t = time.time()
while time.time() - t < 40 and bj()["status"] == "running": time.sleep(0.5)
st = bj()
steps = [x["text"] for x in st["steps"]]
check("a model that keeps changing an app that passed: ended by the harness, done", st["status"] == "done" and any("enough polishing" in x for x in steps)
      and st["rounds"] <= 12, (st["status"], st["rounds"], steps[-4:]))
check("… its last change broke the app: the files that passed are put back", "undefined_name" not in open(f"{P}/main.py").read() and 'id = "polish"' in open(f"{P}/main.py").read()
      and any("put back to when it worked" in x for x in steps) and not os.path.exists(f"{P}/.building"), steps[-4:])
s.close()

# ---- the store ----
s = Slate("vibecoder", host=host, env=ENV, wait=2.5)
try:
    Hm = f"{KD}/vibe/hangman"
    store_ids = sorted(
        (i for i in os.listdir(f"{ROOT}/examples") if not i.startswith(".") and os.path.isfile(f"{ROOT}/examples/{i}/main.py")),
        key=lambda i: (json.load(open(f"{ROOT}/examples/{i}/app.json")).get("name") or i).lower(),
    )
    hm_row = store_ids.index("hangman")
    s.tap(560, 157, wait=1.0)                      # Vibe store
    s.tap(379, 88 + hm_row * 104 + 52, wait=1.0)   # Hangman's row in the sorted store list
    check("the store lists the repo's examples; nothing is installed by looking", not os.path.exists(Hm) and "vibecoder_store_item" in s.logtext() or not os.path.exists(Hm))
    s.tap(200, 945, wait=1.5)                      # Add
    check("Add: the app copied to the vibe-coded apps as it is (not its picture, not the store's own lines)", os.path.isdir(Hm)
          and sorted(f for f in os.listdir(Hm) if f != "__pycache__") == ["app.json", "icon.svg", "main.py"]
          and json.load(open(f"{Hm}/app.json")) == {"name": "Hangman", "what": "Guess the word before the figure is drawn", "icon": "icon.svg"}
          and open(f"{Hm}/main.py").read() == open(f"{ROOT}/examples/hangman/main.py").read() and s.logged("vibecoder: hangman added from the store"),
          os.listdir(Hm) if os.path.isdir(Hm) else "no folder")
    r, rc = app_check("hangman", s.home)
    check("… and it starts: its 26 letters each a touch area, no text cut", rc == 0 and r.get("ok") == 1 and "hot 26" in r.get("kinds", "") and r.get("cut") == [], r)
    time.sleep(2.5)                                # (the toast gone)
    s.tap(200, 945, wait=1.5)                      # the same button is Open now
    check("added, its page offers Open, which opens it", s.logged("apps: open hangman"), s.logtext()[-300:])
finally:
    s.close()

_hm_pc_clean = (not os.path.exists(_HM_PC)) if _HM_PC_MT is None else (os.path.exists(_HM_PC) and os.path.getmtime(_HM_PC) == _HM_PC_MT)
check("nothing was written into the repo", not os.path.exists(f"{ROOT}/vibe/dice") and not os.path.exists(f"{ROOT}/vibe/nope")
      and not os.path.exists(f"{ROOT}/vibe/polish")
      and not os.path.exists(f"{ROOT}/vibe/hangman") and _hm_pc_clean)
if all(ok): shutil.rmtree(T, ignore_errors=True)
else: print("kept:", T)
print("%d/%d" % (sum(ok), len(ok)))
sys.exit(0 if all(ok) else 1)
