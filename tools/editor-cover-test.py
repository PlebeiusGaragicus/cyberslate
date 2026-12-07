#!/usr/bin/env python3
"""
tools/editor-cover-test.py — vibe code ticket #17 (2026-11-14), on the Mac by real taps: "hi" typed in the Bot's box,
then the control center's Vibe code over it, "ok" typed there and saved, Vibe code's list closed, the Bot left. The
Bot's draft (chats/draft.txt, written as it's left) must be its own "Hi", not the ticket's "ok" (the editor is one;
editor.c keeps a covered screen's text and gives it back). The ticket must be filed with "ok".
Usage: python3 -I tools/editor-cover-test.py [BUILD_DIR/rossini-host]
"""
import glob, os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/rossini/rossini-host"
tmp = tempfile.mkdtemp(); home = f"{tmp}/home"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True)
for f in glob.glob(f"{home}/chats/draft.txt"): os.remove(f)
fifo, log = f"{tmp}/in", f"{home}/logs/kapps.txt"
os.mkfifo(fifo)
env = dict(os.environ, KAPPS_HOME=home, KAPPS_DIR=__import__("drive").kapps_dir(root), ROSSINI_SECRETS=f"{tmp}/sec", KAPPS_STORAGE_TEST="1",
           KAPPS_LOG=log, KAPPS_INPUT=fifo, KAPPS_SCREEN="1072x1448@300")
p = subprocess.Popen([host, "chat"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out, cs = open(fifo, "w"), [99990000000]
def tap(x, y, wait=0.6):
    for what in ("down", "up"):
        cs[0] += 5; out.write(f"{cs[0]} {what} {round(x*1072/758)} {round(y*1072/758)} 0 0\n"); out.flush(); time.sleep(0.08)
    time.sleep(wait)
PITCH, ROW0, ROW = (758 - 12) / 10, 1024 - 398 + 10, 96   # keyboard.h's on the design canvas (touch-replay.py)
ROWS = ["qwertyuiop", "asdfghjkl", "zxcvbnm"]
def key(c):
    for r, keys in enumerate(ROWS):
        if c in keys: tap(6 + (keys.index(c) + (0, 0.5, 1.5)[r] + 0.5) * PITCH, ROW0 + r * ROW + 48, 0.3)
def logged(s): return s in open(log).read()
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
time.sleep(2)
tap(141, 212)                     # the Agent's home: New chat (its first card)
if not logged("open bookchat\n") and not logged("open bookchat "):
    tap(650, 44)                  # (the header's +)
check("a chat open", logged("open bookchat"))
tap(340, 948); key("h"); key("i")  # the Bot's box, "hi"
tap(690, 44)                      # the control center
tap(615, 348)                     # Vibe code (beside Battery and Sync since 2026-11-15)
check("Vibe code's field over the Bot", logged("open vibecode_new"))   # (its own screen since 2026-11-14)
key("o"); key("k")
tap(515, 44)                      # Save
check("the ticket filed", logged("vibe code: #"))
tap(44, 44)                       # Vibe code's list closed: the Bot again
tap(44, 44)                       # the Bot left (its draft written)
time.sleep(0.5)
d = open(f"{home}/chats/draft.txt").read().strip() if os.path.exists(f"{home}/chats/draft.txt") else "(none)"
t = [open(f).read() for f in glob.glob(f"{home}/vibecode/T-2*.txt")]
check(f"the Bot's draft is its own (\"{d}\")", d.lower() == "hi")
check("the ticket says ok", any(x.lower().endswith("\n\nok\n") for x in t))
p.terminate(); p.wait()
shutil.rmtree(tmp)
print("all as expected" if all(ok) else "NOT as expected")
