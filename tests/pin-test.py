#!/usr/bin/env python3
"""
tests/pin-test.py — Unlock's PIN (lockscreen.c) on the Mac by real taps: PIN chosen (1234,
twice) → saved salted (unlock-pin, never the digits) and the mode pin; then None: the PIN asked first, a wrong one
refused, the right one turns it off and deletes it. Usage: python3 -I tests/pin-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
tmp = tempfile.mkdtemp(); home, sec = f"{tmp}/home", f"{tmp}/sec"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True); os.makedirs(sec)
fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
os.mkfifo(fifo)
env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=__import__("drive").cs_dir(root), CYBERSLATE_SECRETS=sec, CYBERSLATE_STORAGE_TEST="1",
           CYBERSLATE_LOG=log, CYBERSLATE_INPUT=fifo, CYBERSLATE_SCREEN="1072x1448@300")
p = subprocess.Popen([host, "unlock"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out, cs = open(fifo, "w"), [99990000000]
def tap(x, y, wait=0.5):
    for what in ("down", "up"):
        cs[0] += 5; out.write(f"{cs[0]} {what} {round(x*1072/758)} {round(y*1072/758)} 0 0\n"); out.flush(); time.sleep(0.08)
    time.sleep(wait)
# lockscreen.c: the cards from HEADER_H + 90, 138 high, 18 apart; the keypad's rows from SET_PLATE_Y + 70 + 50, 92 + 20
CARD = lambda i: 178 + i * 156 + 69
KEY = {str(d): (227 + 152 * ((d - 1) % 3), 394 + 112 * ((d - 1) // 3)) for d in range(1, 10)}
KEY["0"], KEY["del"], KEY["ok"] = (379, 730), (227, 730), (531, 730)
def enter(code):
    for c in code: tap(*KEY[c], 0.3)
    tap(*KEY["ok"], 1.0)
def conf(): f = f"{home}/config/startup.conf"; return open(f).read() if os.path.exists(f) else ""
time.sleep(2)
tap(400, CARD(3), 1.0)                       # PIN
enter("1234"); enter("1234")
stored = open(f"{sec}/unlock-pin").read() if os.path.exists(f"{sec}/unlock-pin") else ""
check("PIN chosen: saved hashed, the mode pin", "lock=pin" in conf() and len(stored.split()) == 2 and "1234" not in stored)
tap(400, CARD(0), 1.0)                       # None: the PIN first
enter("9999")
check("a wrong PIN refused", "a wrong PIN at Unlock" in open(log).read() and "lock=pin" in conf())
enter("1234")
check("the right one: off, deleted", "lock=none" in conf() and not os.path.exists(f"{sec}/unlock-pin"))
p.terminate(); p.wait()
print(open(log).read()[-1500:]) if not all(ok) else None
shutil.rmtree(tmp)
print("all as expected" if all(ok) else "NOT as expected")
