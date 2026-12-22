#!/usr/bin/env python3
"""
tests/editor-cover-test.py — a covered screen's text is kept (editor.c: the editor is shared), on the Mac by real
touches: "hi" typed in Blank Slate's box, then the control center's Ticket (Vibe code's new ticket) over it, "ok"
typed there and saved, Vibe code's list closed, and Blank Slate's box sent. What is sent must be its own "Hi", not the ticket's "ok"; the ticket
must be filed with "ok".
Usage: python3 -I tests/editor-cover-test.py [BUILD_DIR/cyberslate-host]
"""
import glob, json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate
host = sys.argv[1] if len(sys.argv) > 1 else None
PANEL = 9003   # the header's status panel (src/toolkit/ui.h): a tap opens the control center
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g or not why else "   " + str(why)[:500]))
s = Slate("blankslate", host=host)
try:
    check("a chat open", s.logged("open blankslate"))
    s.tap(300, s.find("Send")[1], 0.8); s.type("hi")   # Blank Slate's box (no words, no id): left of Send
    s.press_id(PANEL, 0.8)
    s.press("Ticket", 1.0)
    check("Vibe code's field over the chat", s.logged("open vibecode_new"))
    s.type("ok")
    s.press("Save", 0.8)
    check("the ticket filed", s.logged("vibe code: #"))
    s.back(1.0)                          # Vibe code's list closed: the chat again
    s.key("enter", 0.3)                  # its box sent as it is
    def turns():
        try: return json.load(open(f"{s.home}/blankslate/held.json")).get("turns", [])
        except (OSError, ValueError): return []
    s.wait_for(lambda: any(x.get("role") == "user" and x.get("text", "").lower().strip() in ("hi", "ok") for x in turns()), 3)
    turns = turns()
    said = [t.get("text", "") for t in turns if t.get("role") == "user"]
    t = [open(f).read() for f in glob.glob(f"{s.home}/vibecode/T-2*.txt")]
    check("the chat's box is its own (%r)" % said[-1:], [x.lower().strip() for x in said[-1:]] == ["hi"], turns[-2:])
    check("the ticket says ok", any(x.lower().endswith("\n\nok\n") for x in t), t)
finally:
    s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
