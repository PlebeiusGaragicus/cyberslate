#!/usr/bin/env python3
"""
tests/apps-pages-test.py — Apps' home on the Mac by real touches (src/shell/app_apps.c): the first page is the
first-party apps in the owner's order, ending with the Beta folder (the apps still being tried: Storytime among them)
and Settings; the page after it begins with the Vibe app; there is no page before the first or after the last.
Usage: python3 -I tests/apps-pages-test.py [BUILD_DIR/cyberslate-host]
"""
import os, subprocess, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-400:]))

COL, ROW = [176, 344, 512, 680, 848], [177, 356, 535]   # the grid's tiles: five across, three rows a page
def tile(n): return COL[n % 5], ROW[n // 5]
FIRST = ["chat", "calendar", "journal", "messages", "scratch", "reader", "papers", "audio", "photos", "debate", "academy", "logic"]

s = drive.Slate("apps", host=host)
def pages(): return [l.split("apps: page ")[1] for l in s.logtext().splitlines() if "apps: page " in l]
def since(): return s.logtext()[n:]

r = subprocess.run([host, "nosuchapp"], env=s.env, capture_output=True, text=True)   # (its usage: the ids in Apps' order)
ids = r.stderr.split("\n")[0].replace("usage: cyberslate ", "").split("|")
check("the first-party apps in the owner's order", [i for i in ids if i in FIRST] == FIRST, ids)
n = len(s.logtext())
s.tap(*tile(3), 1.2)
check("the fourth tile is Messages", "open messages" in since(), since())
s.tap(40, 44, 1.0)
n = len(s.logtext())
s.tap(*tile(12), 1.0)                 # Beta, after Logic
s.tap(680, 155, 1.5)                  # (the folder's fourth: Talk, Pray, Math, Storytime)
check("after Logic the Beta folder, Storytime inside", "open experiments" in since() and "open storytime" in since(), since())
s.tap(40, 44, 1.0); s.tap(40, 44, 1.0)
n = len(s.logtext())
s.tap(*tile(13), 1.0)
check("Settings is the last of the first-party apps", "open utilities" in since(), since())
s.tap(40, 44, 1.0)
s.swipe(150, 400, 600, 400)           # right, on the first page: nowhere to go
check("no page before the first", pages() == [], pages())
s.swipe(600, 400, 150, 400); s.swipe(600, 400, 150, 400)
check("a swipe left: the second page, and no page after the last", pages() == ["2 of 2"], pages())
n = len(s.logtext())
s.tap(*tile(0), 1.5)
check("the page after the first-party apps starts with the Vibe app", "apps: open vibecoder" in since(), since())
s.close()
print("all as expected" if all(ok) else f"{ok.count(False)} FAILED")
sys.exit(0 if all(ok) else 1)
