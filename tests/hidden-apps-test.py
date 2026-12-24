#!/usr/bin/env python3
"""
tests/hidden-apps-test.py — Settings › System & Kobo › Hidden apps (src/shell/settings/app_hidden.c) and Tickets' tabs
(src/shell/app_tickets.c) on the Mac, by presses of words and controls: Cashu starts hidden, with no tile in Beta, and
its switch brings the tile; Calendar's switch hides it and shows it again (config/hidden.conf); hidden, it still opens
by its name and has no tile in Apps. In Tickets the Done tab lists the done ticket alone; a ticket's … deletes it once
its card has asked, and marks one as ignored. Usage: python3 -I tests/hidden-apps-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import HOT_BACK, Slate
host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-300:]))
def conf(s):
    p = f"{s.home}/config/hidden.conf"
    return dict(l.split("=", 1) for l in open(p).read().split()) if os.path.exists(p) else {}
def flip(s, name):                             # the switch of NAME's row: it has no words, its id is its row's place
    y, v = s.find(name)[1], s.seen()
    s.tap(*next((hx + w / 2, hy + h / 2) for i, hx, hy, w, h, _ in v.hots if 100 <= i < 9000 and hy <= y <= hy + h))

NEXT, MORE = 9002, 2                           # the pager's next (ui.h), a ticket's … (app_tickets.c): no words
s = Slate("apps", host=host)
s.press("Beta")
check("Cashu starts hidden: no tile in Beta", s.seen().screen == "experiments" and s.sees("Talk") and not s.sees("Cashu"), s.seen().words())
s.back(); s.press("Settings"); s.press("System & Kobo"); s.press("Hidden apps")
for want, word in (("1", "hidden"), ("0", "shown")):
    flip(s, "Calendar")
    check(f"Calendar's switch: {word}", conf(s).get("calendar") == want and s.logged(f"hidden apps: calendar {word}")
          and s.sees("Hidden · Plan the future") == (want == "1"), (conf(s), s.seen().words()))
flip(s, "Calendar")
for _ in range(3):                             # Cashu's row is on a later page
    if not s.sees("Cashu"): s.press_id(NEXT)
flip(s, "Cashu")
check("Cashu's switch shows it", conf(s).get("cashu") == "0" and s.logged("hidden apps: cashu shown"), conf(s))
up = s.restart("calendar")                     # the shell again, on the hidden app: a link to it still opens it
s.wait_for(lambda: s.seen().hot(HOT_BACK), 10)
check("hidden, Calendar still opens by its name", up and conf(s).get("calendar") == "1" and s.seen().screen == "calendar", (up, conf(s)))
s.back()
apps = s.seen()
s.press("Beta")
check("… and in Apps its tile is gone; Cashu's is in Beta", apps.screen == "apps" and "Journal" in apps.words()
      and "Calendar" not in apps.words() and s.sees("Cashu"), (apps.words(), s.seen().words()))
s.close()

T = "vibecode/T-202611%s.txt"
s = Slate("vibecode", host=host, files={"vibecode/T-20261220-170626.txt": "number: 1\nstatus: open\n\nAn app crashed.\n",
                                        T % "11-210500": "number: 2\nstatus: done\n\nA done ticket.\n",
                                        T % "12-083000": "number: 3\nstatus: open\n\nAn older open ticket.\n",
                                        T % "12-090500": "number: 4\nstatus: open\n\nThe newest open ticket.\n"})
def there(k): return os.path.exists(f"{s.home}/" + T % k)
s.press("Done 1")
check("Tickets' Done tab lists the done ticket alone", s.sees("A done ticket.") and not s.sees("open ticket."), s.seen().words())
s.press("A done ticket."); s.press_id(MORE); s.press("Delete")
asked = s.seen().screen == "confirm" and there("11-210500")
s.press("Delete", nth=1)                       # the card's own Delete, drawn after the menu's
check("… Delete asks first, then removes that ticket alone", asked and not there("11-210500") and there("12-083000")
      and there("12-090500") and s.wait_sees("Done 0"), (asked, s.seen().words()))
s.press("Open 3"); s.press("The newest open ticket."); s.press_id(MORE); s.press("Mark as ignored")
s.back()
check("… Mark as ignored: its status, and its tab's count", "status: ignored" in open(f"{s.home}/" + T % "12-090500").read()
      and s.wait_sees("Ignored 1") and not s.sees("The newest open ticket."), s.seen().words())
s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
