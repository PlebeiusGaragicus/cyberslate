#!/usr/bin/env python3
"""
tests/podcasts-grid-test.py — Podcasts' Shows as cards and its Refresh (the word alone) on the Mac by real taps, the
seed's shows: a tap on a card opens the show, a hold its actions;
a tap at the status line's left does nothing, on its word Refresh refreshes. Usage:
python3 -I tests/podcasts-grid-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
tmp = tempfile.mkdtemp(); home, bin_ = f"{tmp}/home", f"{tmp}/bin"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True); os.makedirs(bin_)
for t in ("lipc-get-prop", "lipc-set-prop", "lipc-send-event", "lipc-wait-event", "lipc-hash-prop", "wpa_cli", "iptables"):
    open(f"{bin_}/{t}", "w").write("#!/bin/sh\nexit 0\n"); os.chmod(f"{bin_}/{t}", 0o755)
for t in ("curl", "wget"):
    open(f"{bin_}/{t}", "w").write("#!/bin/sh\nexit 7\n"); os.chmod(f"{bin_}/{t}", 0o755)
fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
os.mkfifo(fifo)
env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=__import__("drive").cs_dir(root), CYBERSLATE_SECRETS=f"{tmp}/sec", CYBERSLATE_STORAGE_TEST="1",
           CYBERSLATE_LOG=log, CYBERSLATE_INPUT=fifo, CYBERSLATE_SCREEN="1072x1448@300", PODCASTS_DIR=f"{home}/media/podcasts", SHOT_NOW="1794508200", CYBERSLATE_PREVIEW="1",
           PATH=f"{bin_}:{os.environ['PATH']}")
p = subprocess.Popen([host, "podcasts"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out, cs = open(fifo, "w"), [99990000000]
def touch(x, y, hold=0.08, wait=0.7):
    for what in ("down", "up"):
        cs[0] += 5; out.write(f"{cs[0]} {what} {round(x*1072/758)} {round(y*1072/758)} 0 0\n"); out.flush()
        time.sleep(hold if what == "down" else 0.08)
    time.sleep(wait)
def logged(s): return open(log).read().count(s)
time.sleep(2)
# app_podcasts.c: the tabs at 102–162, the status line 168–214, the cards from 216 (3 across, pitch (1024-64-216)/3)
touch(379, 132)                                   # Shows (the middle of three tabs: Episodes · Shows · Bookmarks)
touch(30 + 698 / 6, 216 + 6 + 90)                 # the first card
check("a tap on a card opens its show", logged("open podcast_show") == 1)
touch(44, 44)                                     # back
touch(30 + 698 / 2, 216 + 6 + 248 + 90, hold=1.0) # the fifth card, held
check("a hold opens its actions", logged("open podcast_actions") == 1)
touch(380, 900)                                   # (the card closes: a tap outside it)
touch(60, 191); touch(150, 191)                   # the status line's left part
check("the status line's left: no refresh", logged("podcasts: refresh") == 0)
for x in range(720, 400, -24):                    # leftwards along it until its word Refresh
    touch(x, 191, wait=0.4)
    if logged("podcasts: refresh"): break
check("its word Refresh: a refresh", logged("podcasts: refresh") == 1)
p.terminate(); p.wait()
print(open(log).read()[-1500:]) if not all(ok) else None; shutil.rmtree(tmp)
print("all as expected" if all(ok) else "NOT as expected")
