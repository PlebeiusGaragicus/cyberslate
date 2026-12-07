#!/usr/bin/env python3
"""
tools/chat-modes-test.py — a new chat's Conversational modes and a content's questions, on the Mac by taps, against
tools/fake_llm.py (2026-12-04, the user: "every mode needs to be the same kind of thing - a skill file", "a mode should
last the whole conversation", "Tap to highlight selected... another tap to remove", "summarize isn't a mode"):
  a mode (Wikipedia article, rossini/skills/wiki.md) tapped: the new chat's mode, not written as a default (config/,
  ticket #180), its thinking set (medium); tapped again: none; chosen, then a message sent: the mode's paragraph in
  the instructions, the message as typed, medium thinking; then a new chat: on the defaults again, no mode;
  with a book: Summarize chapter first of its questions; its tap puts its chip in the box (2026-12-05) and sends
  nothing; Send sends its words, with how far through the book they are in the instructions.
Usage: python3 -I tools/chat-modes-test.py [BUILD_DIR/rossini-host] [SHOT_DIR]
"""
import os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_llm
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/rossini/rossini-host"
shots = sys.argv[2] if len(sys.argv) > 2 else None
ok = []
def check(n, g): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n)
def slate():
    global tmp, srv
    tmp = tempfile.mkdtemp(); seed, sec = f"{tmp}/seed", f"{tmp}/sec"
    shutil.copytree(f"{ROOT}/tools/shots-seed", seed); os.makedirs(sec)
    srv = fake_llm.start()
    a, b = srv.env_lines()
    open(f"{sec}/llm.env", "w").write(a); open(f"{sec}/claude.env", "w").write(b)
    return Slate("chat", host=host, seed=seed, env=dict(ROSSINI_SECRETS=sec, KAPPS_FAKE_IP="10.0.0.5"))
def done(s): s.close(); srv.stop(); shutil.rmtree(tmp, ignore_errors=True)
def shot(s, n):
    if shots: os.makedirs(shots, exist_ok=True); s.shot(f"{shots}/{n}.png")
def sent(): return [r for r in srv.requests if "chat/completions" in r["path"]]
def last_user(r): return [m for m in r["body"]["messages"] if m["role"] == "user"][-1]["content"]
def system(r): return [m for m in r["body"]["messages"] if m["role"] == "system"][0]["content"]
def cfg(s, n):
    p = f"{s.home}/config/{n}"
    return open(p).read().strip() if os.path.exists(p) else ""

# 1. a mode
s = slate()
s.tap(379, 210, 1.2)                     # New chat
s.tap(346, 555, 1.0)                     # Wikipedia article, one of the six shown (two rows, More › after them)
check("a mode tapped: the new chat's mode, not the defaults' (#180)", s.logged("bookchat: the mode wiki") and cfg(s, "mode") == "" and cfg(s, "thinking") == "")
shot(s, "modes-1-chosen")
s.tap(346, 555, 1.0)                     # tapped again (in its place: the modes keep theirs, 2026-12-05): none
check("tapped again: no mode", s.logged("bookchat: the mode none"))
s.tap(346, 555, 1.0)                     # chosen again
s.tap(300, 946, 1.0); s.type("Photosynthesis"); time.sleep(0.4)
s.tap(622, 520, 3.0)                     # Send (the keyboard up)
r = sent()
check("sent: the message as typed, the mode's paragraph in the instructions",
      r and last_user(r[-1]) == "Photosynthesis" and "This conversation's mode is Wikipedia article" in system(r[-1]))
time.sleep(2.0)
s.tap(40, 44, 1.5)                       # ‹ (the Agent's home)
s.tap(379, 210, 1.2)                     # New chat
s.tap(300, 946, 1.0); s.type("Tides"); time.sleep(0.4)
s.tap(622, 520, 3.0)
r = sent()
check("a new chat after it: the defaults again (no mode, thinking high: #180)",
      r and last_user(r[-1]) == "Tides" and "This conversation's mode" not in system(r[-1]) and r[-1]["body"].get("reasoning_effort") == "high")
done(s)

# 2. a book's questions
s = slate()
book = open(f"{ROOT}/tools/shots-seed/chats/2026-11-05-221133.book").read().replace("@HOME@", s.home)
s.tap(379, 210, 1.2)
open(f"{s.home}/chats/current.book", "w").write(book)   # (a book in it: the picker opened and closed reads it)
s.tap(379, 873, 1.5); s.tap(40, 44, 1.5)
shot(s, "modes-2-book")
s.tap(163, 755, 1.2)                     # Summarize chapter, first of its questions
check("Summarize chapter: nothing sent, its chip in the box", not sent() and s.logged('the question "Summarize chapter" chosen'))
shot(s, "modes-3-chip")
s.tap(622, 946, 3.0)                     # Send (beside the box)
r = sent()
check("Send: its question", r and last_user(r[-1]).startswith("Summarize the chapter I'm reading."))
check("…the instructions say how far through the book they are", r and "of the way through the book" in system(r[-1]))
done(s)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
