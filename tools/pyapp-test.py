#!/usr/bin/env python3
"""
tools/pyapp-test.py — the Python apps' safety nets (rossini/src/system/pyapp.c), by real taps on the Mac (2026-11-29):
  1. Quizme runs from a copy of its folder; closed cleanly, its version is kept as the good copy (pyapps/quizme.good).
  2. A new version that fails to load (an exception in main.py): marked bad, the good copy runs instead, a toast says
     so, the log says what failed and where.
  3. A new version that crashes on a tap after it has drawn: the same, mid-session; a ticket filed by itself (Vibe
     code's), the same crash not filed twice while its ticket is open.
  4. A failing version with no good copy: the screen says what failed (Quizme stopped, the error, the log's name) and
     Back still leaves.
  5. A Back the app never answers (it hangs): rossini stops it after 3 s and closes the app; the app's log has where
     it hung (SIGUSR1 to slate's faulthandler first).
  6. Two questions in one handler while an event waits aside: both answered, Back still closes it.
  7. app.rich_cuts with STEP 1: every line's top, however long the text (96 at most until 2026-12-03).
Each in its own KAPPS_DIR (fonts, py/ linked; pyapps/quizme copied, then broken on purpose), never the repo's.
Usage: python3 -I tools/pyapp-test.py [BUILD_DIR/rossini-host]
"""
import json, os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + why))

TMP = tempfile.mkdtemp(prefix="pyapp-test-")
KD = f"{TMP}/dir"
os.makedirs(f"{KD}/pyapps"); os.makedirs(f"{KD}/vibe")
for d in ("fonts", "dict", "skills", "icons"): os.symlink(f"{ROOT}/device/{d}", f"{KD}/{d}")
os.symlink(f"{ROOT}/py", f"{KD}/py")
APP = f"{KD}/vibe/quizme"   # (a vibe-coded app: rossini/vibe)
shutil.copytree(f"{ROOT}/vibe/quizme", APP, ignore=shutil.ignore_patterns("__pycache__"))
MAIN = f"{APP}/main.py"
GOOD_SRC = open(MAIN).read()
CLOSE, PLUS = (40, 44), (534, 44)   # the header's ✕ (HOT_BACK), Quizme's + (the C one's place)


def slate(seed):
    return Slate("quizme", host=host, seed=seed, env={"KAPPS_DIR": KD, "KAPPS_PREVIEW": "1"}, wait=2.5)


def keep_home(s, name):
    dst = f"{TMP}/{name}"
    shutil.copytree(s.home, dst, symlinks=True)
    shutil.rmtree(f"{dst}/logs", ignore_errors=True)   # (each session's log its own)
    os.makedirs(f"{dst}/logs")
    return dst


def pylog(s):
    try: return open(f"{s.home}/logs/pyapp-quizme.txt", errors="replace").read()
    except OSError: return ""


def shows(s, name):
    p = f"{TMP}/{name}.png"
    return s.shot(p) and os.path.getsize(p) > 0


def write_main(extra):
    with open(MAIN, "w") as f: f.write(GOOD_SRC + extra)
    t = time.time() + 2
    os.utime(MAIN, (t, t))   # (a new mtime: a new version, as a deploy makes)


# 1. runs; a clean close keeps it as the good copy
s = slate(None)
check("1. Quizme opens (its first frame)", s.logged("pyapp quizme: first frame"), s.logtext()[-400:])
s.tap(*CLOSE, wait=1.0)
s.wait(2.5)
check("1. closed cleanly", s.logged("pyapp quizme: ended"), s.logtext()[-400:])
check("1. kept as the good copy", os.path.exists(f"{s.home}/pyapps/quizme.good/main.py") and s.logged("kept as the good copy"))
home1 = keep_home(s, "home1")
s.close()

# 2. a new version that fails to load: the good copy runs
write_main("\nraise RuntimeError('broken on purpose (pyapp-test 2)')\n")
s = slate(home1)
check("2. the new version's failure is logged whole", "broken on purpose (pyapp-test 2)" in pylog(s) and "Traceback" in pylog(s))
check("2. marked bad, the good copy runs", s.logged("marked bad") and s.logged("the last good one"), s.logtext()[-600:])
check("2. the good copy drew", s.logtext().count("first frame") >= 1 and shows(s, "fallback"))
check("2. the bad mark is there", os.path.exists(f"{s.home}/pyapps/quizme.bad"))
s.close()

# 3. a version that crashes on a tap (after drawing): the same, mid-session
write_main("\n_orig = Decks.event\ndef _boom(self, e):\n    if e.type == 'tap' and e.hot == HOT_NEW: raise ZeroDivisionError('tapped + (pyapp-test 3)')\n"
           "    return _orig(self, e)\nDecks.event = _boom\n")
s = slate(home1)
check("3. the new version opens", s.logged("first frame") and not s.logged("marked bad"))
s.tap(*PLUS, wait=2.0)
log = pylog(s)
check("3. the crash is logged with where", "tapped + (pyapp-test 3)" in log and "main.py" in log, log[-500:])
check("3. marked bad, the good copy runs", s.logged("marked bad") and s.logged("the last good one"), s.logtext()[-600:])
def tickets(home):
    d = f"{home}/vibecode"
    return {n: open(f"{d}/{n}").read() for n in sorted(os.listdir(d)) if n.endswith(".txt")} if os.path.isdir(d) else {}
tk = tickets(s.home)
t = next((v for v in tk.values() if "quizme crashed: ZeroDivisionError: tapped + (pyapp-test 3)" in v), "")
check("3. a ticket filed by itself (2026-12-05): the error, where, the event, the traceback, the screen as it was",
      t and "from: quizme" in t and "status: open" in t and "main.py" in t and "While handling: " in t and "Traceback" in t
      and "screenshot: " in t and os.path.exists(f"{s.home}/vibecode/" + t.split("screenshot: ")[1].split()[0]), str(tk)[:800])
check("3. … said in a note", s.logged("open toast"))
home3 = keep_home(s, "home3")
s.close()
os.unlink(f"{home3}/pyapps/quizme.bad") if os.path.exists(f"{home3}/pyapps/quizme.bad") else None
write_main("\n_orig = Decks.event\ndef _boom(self, e):\n    if e.type == 'tap' and e.hot == HOT_NEW: raise ZeroDivisionError('tapped + (pyapp-test 3)')\n"
           "    return _orig(self, e)\nDecks.event = _boom\n")
s = slate(home3)
s.tap(*PLUS, wait=2.0)
check("3. the same crash again, its ticket still open: not filed twice", s.logged("still open: not filed again")
      and len([v for v in tickets(s.home).values() if "pyapp-test 3" in v]) == 1, s.logtext()[-600:])
s.close()

# 4. failing, no good copy: the screen says so; Back leaves
write_main("\nraise RuntimeError('broken on purpose (pyapp-test 4)')\n")
s = slate(None)
check("4. can't run: STOPPED in the log", s.logged("STOPPED"), s.logtext()[-400:])
check("4. the error screen drew", shows(s, "stopped"))
s.tap(*CLOSE, wait=1.0)
check("4. Back leaves (Apps opens)", s.logged("open apps"), s.logtext()[-300:])
s.close()

# 5. a Back it never answers: stopped after 3 s, the app closed
write_main("\nimport time as _t\n_orig = Decks.event\ndef _hang(self, e):\n    if e.type == 'tap' and e.hot == HOT_BACK: _t.sleep(60)\n"
           "    return _orig(self, e)\nDecks.event = _hang\n")
s = slate(None)
s.tap(*CLOSE, wait=0.2)
s.wait(5)
check("5. a hung Back: stopped and closed", s.logged("Back unanswered") and s.logged("open apps"), s.logtext()[-500:])
check("5. … its log says where it hung (the line of the sleep)", "most recent call first" in pylog(s) and "_hang" in pylog(s), pylog(s)[-600:])
s.close()

# 6. two questions in one handler with an event already put aside (the second tap came during the first): the second
#    question used to pop that event and put it back forever (95% CPU, Back never answered; Photos, 2026-11-29)
write_main("\nimport time as _t\n_orig6 = Decks.event\n_n6 = [0]\ndef _two(self, e):\n"
           "    if e.type == 'tap' and e.hot != HOT_BACK:\n        _t.sleep(0.4); _n6[0] += 1\n"
           "        self.app.text_w(SANS, 20, 'a%d' % _n6[0]); self.app.text_w(SANS, 20, 'b%d' % _n6[0])\n"
           "        return\n    return _orig6(self, e)\nDecks.event = _two\n")
s = slate(None)
s.tap(379, 600, wait=0.05)
s.tap(379, 600, wait=1.5)
s.tap(*CLOSE, wait=1.0)
s.wait(3.5)
check("6. two questions with a line put aside: answered, Back closes it", s.logged("pyapp quizme: ended") and not s.logged("Back unanswered"),
      s.logtext()[-500:] + pylog(s)[-300:])
s.close()

# 7. rich_cuts with STEP 1 gives every line's top however long the text (2026-12-03: 96 at most, and a vibe-coded
#    reader's article after its 96th line was drawn into its 9th page, cut off)
write_main("\nimport json as _j, os as _o\n_orig7 = Decks.enter\ndef _cuts(self):\n    _orig7(self)\n"
           "    md = '\\n\\n'.join('Paragraph %d of a long article, long enough to wrap onto a second line of the page.' % i for i in range(400))\n"
           "    c = self.app.rich_cuts(600, md, 12.5, 1.0)\n"
           "    open(_o.path.join(self.app.data, 'cuts.json'), 'w').write(_j.dumps(c))\nDecks.enter = _cuts\n")
s = slate(None)
s.wait(1.0)
try: c = json.load(open(f"{s.home}/quizme/cuts.json"))
except (OSError, ValueError): c = []
check("7. rich_cuts(step 1): every line's top, past the 96 it once stopped at, in order, the last under the height", len(c) > 800
      and all(a < b for a, b in zip(c[1:], c[2:])) and c[-1] < c[0], (len(c), c[:3], c[-3:], pylog(s)[-400:]))
s.close()

shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
