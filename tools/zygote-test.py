#!/usr/bin/env python3
"""
tools/zygote-test.py — the warm Python (rossini/py/zygote.py, pyapp.c's zygote_*; 2026-11-29) by real taps on the Mac:
it gets ready by itself after rossini starts; Quizme and Journal opened from Apps are forked from it ("from the warm
Python" in their logs) and draw; a closed one's process goes; a change to py/ (a deploy) starts it anew, that open
cold, and the next one warm again; Calendar, whose views.py has an SDK module's name, gets its own (#186). In its own KAPPS_DIR (py/ copied, so it can be changed), never the repo's.
Usage: python3 -I tools/zygote-test.py [BUILD_DIR/rossini-host]
"""
import os, re, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + why))

TMP = tempfile.mkdtemp(prefix="zygote-test-")
KD = f"{TMP}/dir"
os.makedirs(KD)
for d in ("fonts", "dict", "skills", "icons"): os.symlink(f"{ROOT}/device/{d}", f"{KD}/{d}")
for d in ("pyapps", "vibe"): os.symlink(f"{ROOT}/{d}", f"{KD}/{d}")
shutil.copytree(f"{ROOT}/py", f"{KD}/py", ignore=shutil.ignore_patterns("__pycache__"))
QUIZME, JOURNAL, CLOSE = (641, 148), (640, 148), (40, 44)   # (Apps' tiles: the second page's fourth (Vibe code, Pink Noise, Eyeball, Quizme: the vibe-coded apps' page, 2026-12-02), the first page's fourth; the header's ✕)
def page(n): s.swipe(600, 500, 150, 500) if n == 2 else s.swipe(150, 500, 600, 500)   # Apps' second page, its first

s = Slate("apps", host=host, env={"KAPPS_DIR": KD}, wait=1.5)
def pylog(app):
    try: return open(f"{s.home}/logs/pyapp-{app}.txt", errors="replace").read()
    except OSError: return ""
def until(f, secs):
    t = time.time() + secs
    while time.time() < t:
        if f(): return True
        time.sleep(0.1)
    return False
def starts(app): return re.findall(r"started .*", pylog(app))

check("it gets ready by itself", until(lambda: s.logged("the warm Python ready"), 25), s.logtext()[-400:])
page(2)
s.tap(*QUIZME, wait=0.2)
check("Quizme: forked from it", until(lambda: starts("quizme") and "warm Python" in starts("quizme")[-1], 3), pylog("quizme")[-400:])
check("… and draws", until(lambda: s.logged("pyapp quizme: first frame"), 3), s.logtext()[-400:])
pid = int((re.findall(r"pid (\d+)", starts("quizme")[-1]) or ["0"])[0])
s.tap(*CLOSE, wait=1.5)
alive = True
if pid:
    try: os.kill(pid, 0)
    except OSError: alive = False
check("closed: its process gone", pid and not alive, f"pid {pid}")
page(1)
s.tap(*JOURNAL, wait=0.2)
check("Journal: forked from it too", until(lambda: starts("journal") and "warm Python" in starts("journal")[-1], 3), pylog("journal")[-400:])
check("… and draws", until(lambda: s.logged("pyapp journal: first frame"), 3), s.logtext()[-400:])
s.tap(*CLOSE, wait=1.0)
with open(f"{KD}/py/slate.py", "a") as f: f.write("\n# (a deploy's change)\n")
page(2)
s.tap(*QUIZME, wait=0.2)
until(lambda: s.logged("pyapp quizme: first frame") and len(starts("quizme")) >= 2, 5)
L = starts("quizme")
check("py/ changed: that open cold", len(L) >= 2 and "warm Python" not in L[-1] and s.logged("the SDK changed"), str(L[-2:]))
s.tap(*CLOSE, wait=0.5)
check("… then warm again", until(lambda: s.logtext().count("the warm Python ready") >= 2, 25), s.logtext()[-400:])
s.tap(*QUIZME, wait=0.2)
check("… and the next open from it", until(lambda: len(starts("quizme")) >= 3 and "warm Python" in starts("quizme")[-1], 3), str(starts("quizme")[-1:]))
s.tap(*CLOSE, wait=0.5)
until(lambda: s.logtext().count("the warm Python ready") >= 3, 25)
page(1)
s.tap(466, 148, wait=0.2)   # Calendar (the first page's third): its own views.py, a name the SDK has too (#186, #187)
until(lambda: s.logged("pyapp calendar: first frame") or "Error" in pylog("calendar"), 6)
check("an app's own module named as one of the SDK's (Calendar's views.py): its own, from the warm Python",
      s.logged("pyapp calendar: first frame") and "warm Python" in (starts("calendar") or [""])[-1] and "ImportError" not in pylog("calendar"),
      s.logtext()[-900:])
s.tap(*CLOSE, wait=0.5)
check("no crash", all("CRASH" not in pylog(a) and "STOPPED" not in pylog(a) for a in ("quizme", "journal", "calendar")),
      pylog("quizme")[-300:] + pylog("journal")[-300:])
s.close()
shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
