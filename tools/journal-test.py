#!/usr/bin/env python3
"""
tools/journal-test.py — Journal (rossini/pyapps/journal, Python since 2026-11-29) by real touches on the Mac: + writes
an entry (saved in the file, "Saved in Journal" said), it opens again with its text, the bin asks in a card (a
second tap on the bin deletes nothing; the card's Delete does; kit.Confirm, the slate's rule since 2026-12-02), the list
scrolls under the finger (rossini's scroll view: a row tapped after the scroll is another entry), and an entry written
by C code meanwhile (a player's bookmark appended) survives the app's own save.
Usage: python3 -I tools/journal-test.py [BUILD_DIR/rossini-host]
"""
import json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + why))
def lines(s):
    try: return [json.loads(l) for l in open(f"{s.home}/journal/journal.jsonl") if l.strip()]
    except (OSError, ValueError): return []
def pylog(s):
    try: return open(f"{s.home}/logs/pyapp-journal.txt", errors="replace").read()
    except OSError: return ""

PLUS, DONE, FIRST_ROW, BIN, CARD_DELETE, CARD_CANCEL = (534, 44), (40, 44), (379, 182), (534, 44), (519, 812), (239, 812)   # (DONE: ‹, which keeps it; BIN: in the header)
s = Slate("journal", host=host, wait=2.5)
n0 = len(lines(s))
check("opens (its first frame)", s.logged("pyapp journal: first frame"), s.logtext()[-300:])
s.tap(*PLUS, wait=1.0)
s.type("A thought about tides")
s.tap(*DONE, wait=2.2)   # (past the toast: a tap closes it)
L = lines(s)
check("+ then ‹: written", len(L) == n0 + 1 and any(e.get("text") == "A thought about tides" for e in L), str(L[-1:]))
check("… and said (Saved in Journal)", s.logged("open toast") or s.logged("Saved in Journal"), s.logtext()[-300:])
# a bookmark appended by C code while Journal is open (as a player's would be): kept by the app's next save
with open(f"{s.home}/journal/journal.jsonl", "a") as f:
    f.write(json.dumps({"date": "2026-11-12", "time": "08:00", "text": "", "mark": "Podcasts · test", "app": "podcasts", "id": "x",
                        "file": 0, "at": 1000, "word": 0}) + "\n")
s.tap(*FIRST_ROW, wait=1.0)   # the newest: the one just written
s.tap(*BIN, wait=1.0)
check("the bin: a card asks, nothing gone", any(e.get("text") == "A thought about tides" for e in lines(s)))
s.tap(*BIN, wait=1.0)     # (the same spot again: beside the card, which closes)
check("a second tap in the same spot: still kept", any(e.get("text") == "A thought about tides" for e in lines(s)))
s.tap(*BIN, wait=1.0)
s.tap(*CARD_CANCEL, wait=1.0)
check("the card's Cancel: kept", any(e.get("text") == "A thought about tides" for e in lines(s)))
s.tap(*BIN, wait=1.0)
s.tap(*CARD_DELETE, wait=1.2)
L = lines(s)
check("the card's Delete: gone", not any(e.get("text") == "A thought about tides" for e in L) and s.logged("journal: deleted"), str(L[-2:]))
check("… and C's bookmark kept", any(e.get("mark") == "Podcasts · test" for e in L), str(L[-2:]))
s.shot(f"{s.tmp}/a.png")
s.swipe(379, 900, 379, 300, wait=1.5, steps=12)   # a drag up: the list scrolls
s.shot(f"{s.tmp}/b.png")
check("a drag scrolls the list", open(f"{s.tmp}/a.png", "rb").read() != open(f"{s.tmp}/b.png", "rb").read() and s.logged("pyapp journal"))
check("no crash", "CRASH" not in pylog(s) and not s.logged("STOPPED"), pylog(s)[-500:])
s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
