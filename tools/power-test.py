#!/usr/bin/env python3
"""
tools/power-test.py — the power button on the Mac (rossini/src/system/powermenu.c, screenshot.c, app_button.c,
2026-11-16) by `powerkey` lines (shell.c's helper writes one for each press on the Kindle).
Power button shortcuts (the default): a press opens them, a press closes them, two presses sleep; Sleep sleeps; ▾ shows
the sleep screens' cards, one chosen; ⏻'s Restart asks again before it restarts; Home goes to Apps; a tap above closes;
left untouched past the idle limit (ROSSINI_IDLE_SLEEP_S, here 6 s) the Kindle sleeps.
Screenshot (the shortcuts' button): taken; Save to Photos writes photos/screenshots/shot-….png;
Markup's stroke and Done; Journal entry: an entry with "image"; Vibe code ticket: a ticket with the screenshot,
and one with Include off (#76). Photos: the Screenshots tab (#77).
Power button sleeps (tap=kindle): a press opens nothing of ours. Usage: python3 -I tools/power-test.py [BUILD_DIR/rossini-host]
"""
import glob, os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

host = sys.argv[1] if len(sys.argv) > 1 else None
tmp = tempfile.mkdtemp()
env = {"ROSSINI_PAUSE_SLEEP_CMD": f"echo slept >> {tmp}/slept", "ROSSINI_RESTART_CMD": f"echo restart >> {tmp}/restart",
       "ROSSINI_IDLE_SLEEP_S": "600"}
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
def slept(): return open(f"{tmp}/slept").read().count("slept") if os.path.exists(f"{tmp}/slept") else 0
def key(s, wait=0.9): s._line("powerkey 1 0 0 0"); time.sleep(wait)
SLEEP, PICK, PWR, HOME, SHOT, OUTSIDE = (386, 912), (658, 912), (104, 912), (206, 786), (551, 786), (379, 300)
BLOCKCLOCK = (379, 320)                            # the second card, ▾ open (3 across, above the rows)
RESTART = (246, 677)                               # ⏻'s popover

s = Slate("todo", host=host, env=env)
key(s)
check("a press: the power menu", s.logged("power button: the menu"))
key(s)
check("a press again: closed", s.logged("power_menu closed"))
key(s, 0.2); key(s)
check("two presses: the Kindle sleeps", s.logged("two taps: the Kindle sleeps") and slept() == 1)
key(s); s.tap(*SLEEP)
check("Sleep: the Kindle sleeps", s.logged("the shortcuts' Sleep: the Kindle sleeps") and slept() == 2)
key(s); s.tap(*PICK); s.tap(*BLOCKCLOCK)
check("▾, a card: that sleep screen chosen", s.logged("screensaver: blockclock (the power menu)"))
s.tap(*PWR); s.tap(*RESTART)
check("Restart once: asks again", not os.path.exists(f"{tmp}/restart"))
s.tap(*RESTART); time.sleep(2.5)
check("Restart twice: restarts", s.logged("power: Restart") and os.path.exists(f"{tmp}/restart"))
s.close()

s = Slate("todo", host=host, env=env)
key(s); s.tap(*OUTSIDE); key(s)
check("a tap outside the card: closed (the next press opens it again)", s.logtext().count("power button: the menu") == 2)
s.tap(*HOME)
check("Home: back to Apps", s.logged("power: Home") and s.logged("closed: Apps"))
s.close()

s = Slate("todo", host=host, env=env)
key(s); s.tap(*SHOT)
check("Screenshot: taken, its options up", s.logged("screenshot: taken") and s.logged("open screenshot"))
s.tap(557, 846)                                    # Save to Photos
check("… Save to Photos: in Photos' Screenshots", len(glob.glob(f"{s.home}/photos/screenshots/shot-*.png")) == 1)
s.tap(200, 846)                                    # Markup
s.swipe(200, 300, 500, 500); s.tap(549, 958)       # a stroke, Done
check("… Markup: a stroke, Done", s.logged("markup done (1 stroke)"))
s.tap(200, 954); time.sleep(0.5)                   # Journal entry
s.type("look at this"); s.tap(40, 44); time.sleep(0.5)    # (‹ keeps it: no Done since 2026-12-05)
j = open(f"{s.home}/journal/journal.jsonl").read() if os.path.exists(f"{s.home}/journal/journal.jsonl") else ""
check("… Journal entry: written with the picture, \"Saved in Journal\" said", s.logged("open toast") and '"image":"J-' in j and "look at this" in j
      and len(glob.glob(f"{s.home}/journal/images/J-*.png")) == 1)
key(s); s.tap(*SHOT); s.tap(557, 954); time.sleep(0.5)   # a new one: Vibe code ticket
check("… Vibe code ticket: with the screenshot", s.logged("(the power button's)"))
s.tap(653, 396)                                    # Include: off (ticket #76)
s.type("no picture needed"); s.tap(513, 44); time.sleep(0.6)   # Save
t = sorted(glob.glob(f"{s.home}/vibecode/T-*.txt"))[-1]
check("… Include off: filed without it, the picture let go", "no picture needed" in open(t).read()
      and "screenshot:" not in open(t).read() and not os.path.exists(t[:-4] + ".png"))
s.close()

seed = f"{tmp}/seed"                               # Photos: its Screenshots tab (ticket #77)
shutil.copytree(f"{ROOT}/tools/shots-seed", seed)
os.makedirs(f"{seed}/photos/screenshots")
shutil.copy(f"{ROOT}/device/icons/ss-today.png", f"{seed}/photos/screenshots/shot-20261116-120000.png")
s = Slate("photos", host=host, env=env, seed=seed)
s.tap(495, 44); time.sleep(0.6)                    # Shots button in Images header
check("Photos: the Screenshots tab opens the screenshots", s.logged("photos: album screenshots (1 here)"))
s.tap(130, 300); time.sleep(0.6)                   # the screenshot, whole
s.tap(365, 958)                                    # Delete -> confirm card in upper half
check("… Delete once: kept", os.path.exists(f"{s.home}/photos/screenshots/shot-20261116-120000.png"))
s.tap(519, 502); time.sleep(0.5)                   # confirm card's Delete
check("… confirm card Delete: deleted (#78)", not os.path.exists(f"{s.home}/photos/screenshots/shot-20261116-120000.png")
      and s.logged("screenshot shot-20261116-120000 deleted"))
s.close()

s = Slate("todo", host=host, env=env)
open(f"{s.home}/config/button.conf", "w").write("tap=kindle\n")
key(s)
check("Kindle: a press opens nothing of ours", not s.logged("power button: the menu") and not s.logged("screenshot: taken"))
s.close()

s = Slate("todo", host=host, env=env)             # To-do's save, said (ticket #67); opened and closed, nothing
s.tap(465, 44); time.sleep(0.8); s.type("Buy milk"); s.tap(507, 44); time.sleep(0.6)
check("To-do: a new item saved, \"Saved in To-do\" said", s.logged("open toast"))
s.close()

env["ROSSINI_IDLE_SLEEP_S"] = "6"
s = Slate("todo", host=host, env=env)
n0 = slept()
s.wait(3); s.tap(300, 50); s.wait(4)
check("touched 4 s ago: awake", slept() == n0)
s.wait(4)
check("untouched 6 s: the Kindle sleeps", s.logged("nothing holding it: the Kindle sleeps") and slept() == n0 + 1)
s.close()

print("all as expected" if all(ok) else "NOT as expected")
