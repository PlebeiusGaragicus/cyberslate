#!/usr/bin/env python3
"""
tools/app-settings-test.py — the settings on Apps' app pages (hold an app; vibe code ticket #12, 2026-11-14) on the Mac
by real taps: Podcasts' skips (config/podcasts.conf skip_back/skip_fwd), Papers' topics (papers_topics.c:
config/papers-topics.txt; 24 at most since ticket #27, at least one), Storytime's length (storytime.conf); and the Python apps' declared
settings on the same pages: Quizme's cards (quizme/settings.conf, its data folder), Bitcoin's years (blockclock/settings.conf). Usage: python3 -I tools/app-settings-test.py [BUILD_DIR/rossini-host]
"""
import os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/rossini/rossini-host"
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)

def run(app, steps):
    tmp = tempfile.mkdtemp(); home, bin_ = f"{tmp}/home", f"{tmp}/bin"
    shutil.copytree(f"{root}/tools/shots-seed", home)
    os.makedirs(f"{home}/logs", exist_ok=True); os.makedirs(bin_)
    for t in ("lipc-get-prop", "lipc-set-prop", "lipc-send-event", "lipc-wait-event", "lipc-hash-prop", "wpa_cli", "iptables"):
        open(f"{bin_}/{t}", "w").write("#!/bin/sh\nexit 0\n"); os.chmod(f"{bin_}/{t}", 0o755)
    for t in ("curl", "wget"):
        open(f"{bin_}/{t}", "w").write("#!/bin/sh\nexit 7\n"); os.chmod(f"{bin_}/{t}", 0o755)
    fifo = f"{tmp}/in"; os.mkfifo(fifo)
    env = dict(os.environ, KAPPS_HOME=home, KAPPS_DIR=__import__("drive").kapps_dir(root), ROSSINI_SECRETS=f"{tmp}/sec", KAPPS_STORAGE_TEST="1",
               KAPPS_LOG=f"{home}/logs/kapps.txt", KAPPS_INPUT=fifo, KAPPS_SCREEN="1072x1448@300", PATH=f"{bin_}:{os.environ['PATH']}")
    p = subprocess.Popen([host, app], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    out, cs = open(fifo, "w"), [99990000000]
    def tap(x, y, wait=0.6):
        for what in ("down", "up"):
            cs[0] += 5; out.write(f"{cs[0]} {what} {round(x*1072/758)} {round(y*1072/758)} 0 0\n"); out.flush(); time.sleep(0.08)
        time.sleep(wait)
    def conf(name, app=None):   # (a C app's: config/NAME; a Python app's: in its data folder, HOME/APP/NAME)
        f = f"{home}/{app or 'config'}/{name}"
        return open(f).read() if os.path.exists(f) else ""
    time.sleep(2)
    steps(tap, conf)
    p.terminate(); p.wait()
    shutil.rmtree(tmp)

# the page (app_apps.c info_draw): the section's line at 88+30+150 = 268; a choice row: its name (52), then the pill (64)
SEG = lambda k, n=5: 30 + (758 - 60) / n * (k + 0.5)   # (MARGIN 30)
def podcasts(tap, conf):
    tap(SEG(3), 268 + 64 + 52 + 32)                      # Back: 45 s
    tap(SEG(1), 268 + 64 + 134 + 52 + 32)                # Forward: 15 s
    c = conf("podcasts.conf")
    check("Podcasts' page: back 45 s, forward 15 s", "skip_back=45" in c and "skip_fwd=15" in c)
run("apps:info:podcasts", podcasts)

# (a Python app's declared settings, kit.Settings: on its page as the C apps' rows are. A page first opened asks the app
#  for them, with no screen: a moment)
def quizme(tap, conf):
    time.sleep(2.0)
    tap(SEG(2, 3), 268 + 64 + 52 + 32, wait=1.0)         # A NEW DECK, Cards to start with: 40
    check("Quizme's page: 40 cards", "cards=40" in conf("settings.conf", "quizme"))
run("apps:info:quizme", quizme)

def blockclock(tap, conf):
    time.sleep(2.0)
    tap(SEG(1, 8), 268 + 64 + 52 + 32, wait=1.0)         # PRICE CHART, Years of price shown: 2
    check("Bitcoin's page: 2 years", "years=2" in conf("settings.conf", "blockclock"))
run("apps:info:blockclock", blockclock)

def storytime(tap, conf):
    tap(SEG(1, 3), 268 + 64 + 52 + 32)                   # 60 min
    check("Storytime's page: 60 minutes", "minutes=60" in conf("storytime.conf"))
run("apps:info:storytime", storytime)

# Topics (papers_topics.c): the groups from 88+4+60, 78 each; a group's topics from 92, 78 each, 9 a page
GROUP = lambda g: 152 + 78 * g + 39
ROW = lambda k: 92 + 78 * k + 39
def topics(tap, conf):
    tap(400, 268 + 64 + 39)                              # Topics ›
    tap(400, GROUP(3))                                   # Mathematics
    tap(400, ROW(0))                                     # math.AC on
    f = conf("papers-topics.txt").split()
    check("following math.AC (after the eight)", f[:8] == ["cs.AI", "cs.LG", "cs.IR", "cs.RO", "cs.MA", "cs.CR", "cs.HC", "cs.SI"] and f[8:] == ["math.AC"])
    NEXT, PREV = (700, 1024 - 76 + 32), (100, 1024 - 76 + 32)   # (the pager's halves)
    for k in range(1, 9): tap(400, ROW(k))               # math.AG … math.DG: 17
    tap(*NEXT)
    for k in range(0, 8): tap(400, ROW(k))               # math.DS … math.HO: 24; math.KT (the 25th) refused
    f = conf("papers-topics.txt").split()
    check("24 at most", len(f) == 24 and "math.HO" in f and "math.KT" not in f)
    for k in range(0, 7): tap(400, ROW(k))               # those seven off again
    tap(*PREV)
    for k in range(4, 9): tap(400, ROW(k))               # math.CA … math.DG off: 12, as before ticket #27
    check("back to twelve", len(conf("papers-topics.txt").split()) == 12)
    tap(400, ROW(0))                                     # math.AC off
    check("one off again", "math.AC" not in conf("papers-topics.txt").split())
    tap(44, 44)                                          # back to the groups
    tap(400, GROUP(0))                                   # Computer science: turn all its followed off
    # (the list is alphabetical: unfollow them by their places, 9 a page)
    ids = ["cs.AI", "cs.AR", "cs.CC", "cs.CE", "cs.CG", "cs.CL", "cs.CR", "cs.CV", "cs.CY", "cs.DB", "cs.DC", "cs.DL", "cs.DM",
           "cs.DS", "cs.ET", "cs.FL", "cs.GL", "cs.GR", "cs.GT", "cs.HC", "cs.IR", "cs.IT", "cs.LG", "cs.LO", "cs.MA", "cs.MM",
           "cs.MS", "cs.NE", "cs.NI", "cs.OH", "cs.OS", "cs.PF", "cs.PL", "cs.RO", "cs.SC", "cs.SD", "cs.SE", "cs.SI"]
    page = 0
    for i, cid in enumerate(ids):
        while i // 9 > page: tap(700, 1024 - 76 + 32); page += 1   # (the pager's right half: the next page)
        if cid in conf("papers-topics.txt").split(): tap(400, ROW(i % 9))
    f = conf("papers-topics.txt").split()
    check("every cs one off: the math ones left", f == ["math.AG", "math.AP", "math.AT"])
    tap(44, 44); tap(400, GROUP(3))                      # Mathematics again: all three off, the last refused
    for k in (1, 2, 3): tap(400, ROW(k))
    check("at least one is kept", conf("papers-topics.txt").split() == ["math.AT"])
run("apps:info:papers", topics)
print("all as expected" if all(ok) else "NOT as expected")
