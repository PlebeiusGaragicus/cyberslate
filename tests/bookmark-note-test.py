#!/usr/bin/env python3
"""
tests/bookmark-note-test.py — a bookmark's note from the awake player, on the Mac: cyberslate-host apps with a last played
(a seed episode); the headphones' Play opens it in Podcasts' player; its bookmark + makes the bookmark in the player's
own marks file (nothing handed to Journal) and opens the card; Add a note opens the field (paused while it's typed, if
it played); typed and saved, the note is on that bookmark in the player's marks file and the card is gone. Then another
bookmark: its card's trash opens a confirm card whose Delete takes it out of the player's list, and Podcasts' Bookmarks
tab × deletes via a confirm card too. Usage: python3 -I tests/bookmark-note-test.py [BUILD_DIR/cyberslate-host]
"""
import json, os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
tmp = tempfile.mkdtemp(); home = f"{tmp}/home"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True)
open(f"{home}/config/startup.conf", "w").write("start=apps\n")
open(f"{home}/config/lastplay", "w").write("podcasts\ta077d29a85bb69e5\tThe North Wall\tMosses\t\n")
jdir = f"{home}/journal"   # (Journal's data folder: the seed's)
fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
os.mkfifo(fifo)
env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=__import__("drive").cs_dir(root), CYBERSLATE_SECRETS=f"{tmp}/sec", CYBERSLATE_STORAGE_TEST="1",
           CYBERSLATE_LOG=log, CYBERSLATE_INPUT=fifo, CYBERSLATE_SCREEN="1072x1448@300",
           PODCASTS_DIR=f"{home}/media/podcasts", AUDIOBOOKS_DIR=f"{home}/media/audiobooks", CYBERSLATE_PAUSE_SLEEP_CMD="true")
p = subprocess.Popen([host, "apps"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out, cs = open(fifo, "w"), [99990000000]
def send(what, x=0, y=0):
    cs[0] += 5; out.write(f"{cs[0]} {what} {round(x*1072/758) if isinstance(x, (int, float)) else x} {round(y*1072/758)} 0 0\n"); out.flush(); time.sleep(0.08)
def tap(x, y): send("down", x, y); send("up", x, y); time.sleep(0.5)
def logged(s): return s in open(log).read()
MARKS = f"{home}/podcasts/a077d29a85bb69e5.marks"
def marks():   # (the player's own file: FILE, MS, WHEN, NOTE, LABEL, CLIP a line)
    return [l.split("\t") for l in open(MARKS).read().splitlines()] if os.path.exists(MARKS) else []
def journal(): return open(f"{jdir}/journal.jsonl").read() if os.path.exists(f"{jdir}/journal.jsonl") else ""
journal0 = journal()   # (the seed's entries: what must still be all of it after a bookmark)
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
time.sleep(2)
send("hpbutton", 0); time.sleep(1.5)
check("the headphones' Play: the episode in Podcasts' player", logged("open audiobook"))
tap(64, 238)   # the bookmark + (P_SIDE_X, under Contents)
m = marks()
check("the bookmark +: a bookmark in the player's own file, the episode named in it", logged("audiobooks: bookmark: file") and len(m) == 1
      and len(m[0]) == 6 and "The North Wall" in m[0][4])
check("… nothing handed to Journal", "journal:" not in open(log).read() and journal() == journal0 and not os.path.isdir(f"{home}/journal/inbox"))
check("… and its card", logged("open player_mark"))
tap(150, 810)   # Add a note
check("Add a note: the field", logged("open field"))
send("kbd", 1)
for k in "gulls":
    send("type", k)
time.sleep(0.3)
tap(510, 44)    # Save (left of the status slot, STATUS_W 150)
time.sleep(0.5)
m = marks()
check("saved: the note on that bookmark, in the player's file", len(m) == 1 and m[0][3] == "gulls" and "The North Wall" in m[0][4])
tail = open(log).read().split("open field")[-1]
check("the card closed with the field", "player_mark" not in tail or "closed" in tail)
# the card's trash: opens confirm card in upper half; tapping same spot cancels, card's Delete removes it
tap(64, 238)                    # another bookmark +
tap(678, 694)                   # the trash (the card's top right, lower half -> confirm card in upper half)
check("the trash once: confirm card opens, both still there", len(marks()) == 2 and logged("open confirm"))
tap(519, 502)                   # confirm card's Delete
m = marks()
check("confirm Delete: out of the player's list, the first with its note still there", len(m) == 1 and m[0][3] == "gulls" and logged("bookmark taken back"))
# Podcasts' Bookmarks tab lists it (with the seed's three); its × opens confirm card in lower half
tap(40, 44)                     # ‹ the player: Podcasts' list
tap(632, 132)                   # the third tab: Bookmarks
tap(690, 268)                   # the first row's × (upper half -> confirm card in lower half)
check("Bookmarks: the newest one's × once keeps it", len(marks()) == 1)
tap(519, 812)                   # confirm card's Delete
check("… confirm card deletes it", len(marks()) == 0 and logged("podcasts: a bookmark deleted"))
p.terminate(); p.wait()
print(open(log).read().split("open audiobook")[-1][-1500:] if not all(ok) else "", end="")
print("all as expected" if all(ok) else "NOT as expected")
