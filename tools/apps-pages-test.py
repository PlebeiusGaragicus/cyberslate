#!/usr/bin/env python3
"""
tools/apps-pages-test.py — Apps in pages (2026-11-30: "allow for the app home screen to scroll left and right … just
have a dot(s)") on the Mac by real touches, two rows a page (KAPPS_APPS_ROWS=2) so the seed's apps make more than one:
a swipe left shows the next page, its first tile opens the ninth app (Papers), a swipe right goes back, and there is no
page before the first or after the last. The pages are in two parts (2026-12-02: "The first page is for 'first party'
apps … the first app on the second page is the 'Vibe code' app and all vibe coded apps follow it and are never shown
on the first page"): the built-in apps end with the Experiments folder and Settings (2026-12-10), and the next
page starts with Vibe code, the vibe-coded apps after it. Logic follows the Academy (2026-12-11): a 17th built-in tile.
Usage: python3 -I tools/apps-pages-test.py [BUILD_DIR/rossini-host]
"""
import os, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tools")
import drive
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/rossini/rossini-host"
ok = []
def check(n, g, why=""): ok.append(g); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + why))
s = drive.Slate("apps", host=host, env={"KAPPS_APPS_ROWS": "2"})
def pages(): return [l.split("apps: page ")[1] for l in s.logtext().splitlines() if "apps: page " in l]
s.swipe(150, 500, 600, 500)                      # right, on the first page: nowhere to go
check("no page before the first", pages() == [])
s.swipe(600, 500, 150, 500)                      # left: the second page
check("a swipe left: the second page", pages() == ["2 of 4"])
s.tap(117, 148, 1.2)                             # its first tile: the ninth app
check("its first tile opens Papers", s.logged("apps: open papers") or s.logged("open papers"))
s.tap(40, 44, 1.0)                               # ✕: back to Apps, the page as it was
s.swipe(600, 500, 150, 500)                      # (17 built-in tiles since Logic, 2026-12-11: with 2 rows a page they
s.swipe(600, 500, 150, 500)                      # fill two pages and Settings starts a third; the vibe-coded are the fourth)
s.swipe(600, 500, 150, 500)
check("back in Apps on that page; swipes left: the third, the fourth, and no page after the last", pages() == ["2 of 4", "3 of 4", "4 of 4"], str(pages()))
s.tap(117, 148, 1.5)                             # the fourth page's first tile: the Vibe code app
check("the page after the built-in apps starts with Vibe code", s.logged("apps: open vibecoder"))
s.tap(40, 44, 1.0)
s.tap(292, 148, 1.2)                             # … then the vibe-coded apps: Pink Noise
check("… and a vibe-coded app follows it", s.logged("apps: open pinknoise"))
s.tap(40, 44, 1.0)
s.swipe(150, 500, 600, 500)                      # the third page: Settings alone
n = len(s.logtext())
s.tap(117, 148, 1.2)                             # Settings, the last of the built-in
s.tap(117, 148, 1.2)                             # (the folder's first: Wi-Fi)
check("Settings is the last of the built-in apps", "apps: open wifi" in s.logtext()[n:], s.logtext()[n:])
s.tap(40, 44, 1.0); s.tap(40, 44, 1.0)
s.swipe(150, 500, 600, 500)                      # the second page: Papers, Debate, Academy, Logic / Math, Images, Messages, Experiments
n = len(s.logtext())
s.tap(641, 148, 1.2)                             # its fourth: Logic (after the Academy)
check("Logic follows the Academy", "open logic" in s.logtext()[n:], s.logtext()[n:])
s.tap(40, 44, 1.0)
n = len(s.logtext())
s.tap(641, 324, 1.2)                             # its eighth: the Experiments folder (before Settings since 2026-12-10)
s.tap(117, 148, 1.2)                             # (the folder's first shown: Talk; Cashu is hidden in the seed)
check("Experiments is the second-last of the built-in apps: Talk inside", "open talk" in s.logtext()[n:], s.logtext()[n:])
s.tap(40, 44, 1.0); s.tap(40, 44, 1.0)
s.swipe(150, 500, 600, 500)
check("three swipes right: the first", pages() == ["2 of 4", "3 of 4", "4 of 4", "3 of 4", "2 of 4", "1 of 4"], str(pages()))
s.tap(117, 148, 0.8)
check("the first page's first tile is Kindle's", s.logged("apps: return to Kindle"))
print(s.logtext()[-1500:]) if not all(ok) else None
s.close()
print("all as expected" if all(ok) else "NOT as expected")
