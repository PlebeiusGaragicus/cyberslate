#!/usr/bin/env python3
"""
tests/editor-cover-test.py — a covered screen's text is kept (editor.c: the editor is shared), on the Mac by real
taps: "hi" typed in Blank Slate's box, then the control center's Vibe code over it, "ok" typed there and saved, Vibe
code's list closed, and Blank Slate's box sent. What is sent must be its own "Hi", not the ticket's "ok"; the ticket
must be filed with "ok".
Usage: python3 -I tests/editor-cover-test.py [BUILD_DIR/cyberslate-host]
"""
import glob, json, os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g or not why else "   " + str(why)[:500]))
s = Slate("blankslate", host=host)
try:
    check("a chat open", s.logged("open blankslate"))
    s.tap(276, 962, 0.8); s.type("hi")   # Blank Slate's box
    s.tap(690, 44, 0.8)                  # the control center
    s.tap(615, 348, 1.0)                 # Vibe code (beside Battery and Sync)
    check("Vibe code's field over the chat", s.logged("open vibecode_new"))
    s.type("ok")
    s.tap(515, 44, 0.8)                  # Save
    check("the ticket filed", s.logged("vibe code: #"))
    s.tap(44, 44, 1.0)                   # Vibe code's list closed: the chat again
    s.key("enter", 1.5)                  # its box sent as it is
    try: turns = json.load(open(f"{s.home}/blankslate/held.json")).get("turns", [])
    except (OSError, ValueError): turns = []
    said = [t.get("text", "") for t in turns if t.get("role") == "user"]
    t = [open(f).read() for f in glob.glob(f"{s.home}/vibecode/T-2*.txt")]
    check("the chat's box is its own (%r)" % said[-1:], [x.lower().strip() for x in said[-1:]] == ["hi"], turns[-2:])
    check("the ticket says ok", any(x.lower().endswith("\n\nok\n") for x in t), t)
finally:
    s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
