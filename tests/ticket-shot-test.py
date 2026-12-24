#!/usr/bin/env python3
"""
tests/ticket-shot-test.py — a ticket with the screen it is about (src/runtime/tickets.c, src/shell/app_tickets.c), on the
Mac by presses of words: filed from the control center with its picture, marked up (the picture as taken kept beside
it, the header's line), left out, and deleted with every file of it.
Usage: python3 -I tests/ticket-shot-test.py [BUILD_DIR/cyberslate-host]
"""
import glob, os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate
host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-300:]))

STATUS = 9003                                  # the header's status, which opens the control center (src/toolkit/ui.h)
SAVE, MARKUP, MORE = 1, 4, 2                   # app_tickets.c's: the new ticket's Save and Markup; a ticket's …
s = Slate("apps", host=host)
D = f"{s.home}/vibecode"
def files(): return sorted(os.path.basename(p) for p in glob.glob(f"{D}/T-*"))
def text(id): return open(f"{D}/{id}.txt").read() if os.path.exists(f"{D}/{id}.txt") else ""
seed = files()
def new(): return [f for f in files() if f not in seed]
def compose():
    s.press_id(STATUS); s.press("Ticket", 1.2)

compose()
check("the control center's Ticket: a new ticket, the screen's picture taken", s.seen().screen == "vibecode_new" and len(new()) == 1 and new()[0].endswith(".png"), (s.seen().screen, new()))
id = new()[0][:-4] if new() else "none"
s.press_id(MARKUP, 1.0)
s.stroke([(300, 300), (500, 300), (500, 450)]); s.press("Done", 1.2)
check("Markup: the picture as taken and the strokes kept beside it", set(new()) == {f"{id}.png", f"{id}.orig.png", f"{id}.marks"}, (s.seen().words(), new()))
s.type("the tiles"); s.press_id(SAVE, 1.0)
t = text(id)
check("Save: filed under the picture's id, open, the next number", "\nstatus: open\n" in t and f"\nscreenshot: {id}.png\n" in t and "number: 2\n" in t and t.lower().rstrip().endswith("the tiles"), t)
check("… its header says the picture is marked", "\nmarkup: red marks" in t.split("\n\n")[0], t)
check("… said on a card over the app it was filed from", s.sees("Ticket #2 filed"), s.seen().words())
time.sleep(2.5)

seed += new()
compose(); s.press("Include"); s.type("no picture"); s.press_id(SAVE, 1.0)
n = new()
check("Include off: the note alone, no picture left behind", len(n) == 1 and n[0].endswith(".txt") and "screenshot:" not in text(n[0][:-4]), n)
time.sleep(2.5)
s.close()

s2 = Slate("vibecode", host=host, seed=None, files={f"vibecode/{id}.txt": t, f"vibecode/{id}.png": "x", f"vibecode/{id}.orig.png": "x", f"vibecode/{id}.marks": "x"})
s2.press(t.rstrip().splitlines()[-1] if t else "none"); s2.press_id(MORE); s2.press("Delete"); s2.press("Delete", nth=1)
left = [os.path.basename(p) for p in glob.glob(f"{s2.home}/vibecode/{id}*")]
check("Delete: its text, its pictures and its strokes", not left and s2.logged(f"{id} deleted"), left)
s2.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
