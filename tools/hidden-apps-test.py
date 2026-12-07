#!/usr/bin/env python3
"""
tools/hidden-apps-test.py — Settings › Hidden apps and Vibe code's tabs (2026-11-14), on the Mac by real taps:
Calendar's switch hides it and shows it again (config/hidden.conf), Cashu's stub (hidden by default) is switched on
from page 2; in Vibe code the Done tab lists only the done ticket (deleting the row shown there, with its two taps,
removes the done one). Usage: python3 -I tools/hidden-apps-test.py [BUILD_DIR/rossini-host]
"""
import os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/rossini/rossini-host"
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)

def run(app, steps):
    tmp = tempfile.mkdtemp(); home = f"{tmp}/home"
    shutil.copytree(f"{root}/tools/shots-seed", home)
    os.makedirs(f"{home}/logs", exist_ok=True)
    fifo, log = f"{tmp}/in", f"{home}/logs/kapps.txt"
    os.mkfifo(fifo)
    env = dict(os.environ, KAPPS_HOME=home, KAPPS_DIR=__import__("drive").kapps_dir(root), ROSSINI_SECRETS=f"{tmp}/sec",
               KAPPS_STORAGE_TEST="1", KAPPS_LOG=log, KAPPS_INPUT=fifo, KAPPS_SCREEN="1072x1448@300")
    p = subprocess.Popen([host, app], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    out, cs = open(fifo, "w"), [99990000000]
    def tap(x, y):
        for what in ("down", "up"):
            cs[0] += 5; out.write(f"{cs[0]} {what} {round(x*1072/758)} {round(y*1072/758)} 0 0\n"); out.flush(); time.sleep(0.08)
        time.sleep(0.6)
    def conf():
        try: return open(f"{home}/config/hidden.conf").read()
        except OSError: return ""
    time.sleep(2)
    steps(tap, conf, home, lambda s: s in open(log).read())
    p.terminate(); p.wait()
    shutil.rmtree(tmp)

ROW_Y = lambda r: 88 + 4 + r * 78 + 39      # app_hidden.c: LIST_Y + row * ROW + half a row
def hidden(tap, conf, home, logged):
    tap(379, ROW_Y(1))                      # Calendar (page 1, the second row: Apps' order since 2026-11-30)
    check("Calendar hidden", "calendar=1" in conf() and logged("hidden apps: calendar hidden"))
    tap(379, ROW_Y(1))
    check("Calendar shown again", "calendar=0" in conf() and logged("hidden apps: calendar shown"))
    tap(650, 980)                           # the pager's next
    tap(379, ROW_Y(3))                      # Cashu (page 2: Photos, Debate, Talk (since 2026-12-01), then Cashu; the Vibe code app and the vibe-coded apps after it)
    check("Cashu (hidden by default) shown", "wallet=0" in conf() and logged("hidden apps: wallet shown"))
run("hidden", hidden)

def vibe(tap, conf, home, logged):
    d = f"{home}/vibecode"
    tap(220, 116)                           # the Done tab (Open 2 · Done 1 · Ignored 0 · All 3)
    tap(379, 88 + 60 + 52)                  # its first row: the done ticket
    tap(534, 44)                            # … (left of the header's indicator): its menu
    tap(379, 460); tap(519, 812)            # Delete (upper half), confirm card's Delete (lower half)
    check("Done tab: its row is the done ticket", not os.path.exists(f"{d}/T-20261111-210500.txt")
          and os.path.exists(f"{d}/T-20261112-083000.txt"))
    tap(70, 116)                            # Open
    tap(379, 88 + 60 + 52)                  # its first row: #3, the newest
    tap(534, 44); tap(379, 336)             # …, Mark as ignored
    check("… Mark as ignored: status ignored", "status: ignored" in open(f"{d}/T-20261112-090500.txt").read())
run("vibecode", vibe)
print("all as expected" if all(ok) else "NOT as expected")
