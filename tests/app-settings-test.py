#!/usr/bin/env python3
"""
tests/app-settings-test.py — an app's own Settings page (src/shell/app_info.c: apps:info:ID, the page the header's ✦
opens) on the Mac, by presses of its words: a C app's rows save to its conf (Audio's skips, for both players;
Storytime's length); a Python app's declared choices save in its data folder (Bitcoin's years, whose note follows the
choice; Quizme's cards); a vibe-coded app's Archive asks first, then hides the app; Papers' row opens its topics
(src/apps/papers_topics.c, config/papers-topics.txt: the eight it starts with, 24 at most, at least one).
Usage: python3 -I tests/app-settings-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate
host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-300:]))
def page(id, **kw): return Slate(f"apps:info:{id}", host=host, **kw)
def lines(s, rel): return open(f"{s.home}/{rel}").read().split() if os.path.exists(f"{s.home}/{rel}") else []
def flip(s, name):                             # the switch of NAME's row: it has no words, its id is its row's place
    y, v = s.find(name)[1], s.seen()
    s.tap(*next((hx + w / 2, hy + h / 2) for i, hx, hy, w, h, _ in v.hots if 100 <= i < 9000 and hy <= y <= hy + h))

s = page("audio")
s.press("45 s"); s.press("15 s", nth=1)        # Skip back's, then Skip forward's (the second "15 s")
both = [lines(s, f"config/{f}.conf") for f in ("podcasts", "audiobooks")]
check("Audio's page: back 45 s, forward 15 s, for both players", all({"skip_back=45", "skip_fwd=15"} <= set(c) for c in both), both)
s.close()
s = page("storytime")
s.wait_sees("Length to start with", 10); s.press("60 min")
check("Storytime's page: 60 minutes", s.wait_for(lambda: "minutes=60" in lines(s, "storytime/settings.conf"), 6), lines(s, "storytime/settings.conf"))
s.close()
s = page("blockclock")                         # (a Python app's rows come once the app has said what it declares)
s.wait_sees("Years of price shown", 10); s.press("2")
check("Bitcoin's page: 2 years, in its data folder; its note follows", s.wait_for(lambda: "years=2" in lines(s, "blockclock/settings.conf"), 6)
      and s.wait_sees("The last 2 years", 6), (lines(s, "blockclock/settings.conf"), s.seen().words()))
s.close()
s = page("quizme")
s.wait_sees("Cards to start with", 10); s.press("40")
check("Quizme's page: 40 cards", s.wait_for(lambda: "cards=40" in lines(s, "quizme/settings.conf"), 6), lines(s, "quizme/settings.conf"))
s.press("Archive")
asked = s.seen().screen == "archive_card" and s.sees("Archive Quizme?") and not lines(s, "config/hidden.conf")
s.press("Archive", nth=1)                      # the card's own Archive, drawn after the page's
check("… its Archive asks first, then hides the app and leaves its page", asked and lines(s, "config/hidden.conf") == ["quizme=1"]
      and s.logged("apps: quizme archived") and not s.sees("Cards to start with"), (asked, lines(s, "config/hidden.conf"), s.seen().words()))
s.close()

EIGHT = ["cs.AI", "cs.LG", "cs.IR", "cs.RO", "cs.MA", "cs.CR", "cs.HC", "cs.SI"]
MORE = ["econ.EM", "econ.GN", "econ.TH", "eess.AS", "eess.IV", "eess.SP", "eess.SY", "q-fin.CP", "q-fin.GN", "q-fin.MF",
        "stat.AP", "stat.CO", "stat.ME", "stat.ML", "stat.OT"]
def maths(followed, *switches):
    """Papers' page with FOLLOWED in its file (none: no file), its Topics row, Mathematics, those SWITCHES pressed"""
    s = page("papers", files={"papers/topics.txt": "".join(t + "\n" for t in followed)} if followed else None)
    s.wait_sees("followed", 8); s.press("followed"); s.wait_sees("Mathematics", 6); s.press("Mathematics")
    for t in switches: flip(s, t)
    return s, lines(s, "papers/topics.txt")
s, now = maths([], "math.AC")
s.back(); s.back()
check("Papers' topics: the eight it starts with, then the one switched on; its page counts them", now == EIGHT + ["math.AC"]
      and s.sees("9 followed"), (now, s.seen().words()))
s.close()
s, now = maths(EIGHT + MORE, "math.AC", "math.AG")
check("… 24 at most: the 25th is refused, and a note says why", now == EIGHT + MORE + ["math.AC"] and s.sees("24 topics at most"),
      (now, s.seen().words()))
s.close()
s, now = maths(["math.AC", "math.AG"], "math.AC", "math.AG")
check("… at least one: the last stays on, and a note says why", now == ["math.AG"] and s.sees("needs at least one topic"), (now, s.seen().words()))
s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
