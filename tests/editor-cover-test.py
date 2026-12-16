#!/usr/bin/env python3
"""
tests/editor-cover-test.py — covered editor state preservation (editor.c), on the Mac by real taps: "hi" typed in the
Agent's box, then the control center's Vibe code over it, "ok" typed there and saved, Vibe code's list closed, the
Agent left. The Agent's draft (chats/draft.txt, written as it's left) must be its own "Hi", not the ticket's "ok" (the
editor is shared; editor.c keeps a covered screen's text and restores it). The ticket must be filed with "ok".
Usage: python3 -I tests/editor-cover-test.py [BUILD_DIR/cyberslate-host]
"""
import glob, os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
tmp = tempfile.mkdtemp(); home = f"{tmp}/home"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True)
for f in glob.glob(f"{home}/chats/draft.txt"): os.remove(f)
fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
os.mkfifo(fifo)
env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=__import__("drive").cs_dir(root), CYBERSLATE_SECRETS=f"{tmp}/sec", CYBERSLATE_STORAGE_TEST="1",
           CYBERSLATE_LOG=log, CYBERSLATE_INPUT=fifo, CYBERSLATE_SCREEN="1072x1448@300")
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
tap(555, 330)                     # Assistant home: New chat › (Row 2 Right)
if not logged("open bookchat\n") and not logged("open bookchat "):
    tap(650, 44)                  # (the header's +)
check("a chat open", logged("open bookchat"))
tap(340, 948); key("h"); key("i")  # the Agent's box, "hi"
tap(690, 44)                      # the control center
tap(615, 348)                     # Vibe code (beside Battery and Sync)
check("Vibe code's field over the Bot", logged("open vibecode_new"))   # (opens its own screen)
key("o"); key("k")
tap(515, 44)                      # Save
check("the ticket filed", logged("vibe code: #"))
tap(44, 44)                       # Vibe code's list closed: the Agent again
tap(44, 44)                       # the Agent left (its draft written)
time.sleep(0.5)
d = open(f"{home}/chats/draft.txt").read().strip() if os.path.exists(f"{home}/chats/draft.txt") else "(none)"
t = [open(f).read() for f in glob.glob(f"{home}/vibecode/T-2*.txt")]
check(f"the Bot's draft is its own (\"{d}\")", d.lower() == "hi")
check("the ticket says ok", any(x.lower().endswith("\n\nok\n") for x in t))
p.terminate(); p.wait()
shutil.rmtree(tmp)
print("all as expected" if all(ok) else "NOT as expected")
