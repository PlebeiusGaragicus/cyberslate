#!/usr/bin/env python3
"""
tests/chat-keep-test.py — the Agent's chat keeps what it should and deletes what it is told to, on the Mac by taps,
against tests/fake_llm.py ("… fail …": the endpoint answers 500):
  hold a question › Edit › Send, and the turn fails: the chat as it was is back (its answer too), the edited words
    are in the box, no version is left behind;
  a first message that fails: no filed chat is left holding it;
  the trash › Delete on a chat that had a turn here: gone under both its names (current.jsonl and its filed name), so
    Recent chats doesn't list it.
Usage: python3 -I tests/chat-keep-test.py [BUILD_DIR/cyberslate-host]
"""
import glob, os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_llm
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g or not why else "   " + str(why)[:600]))
tmp = tempfile.mkdtemp(); seed, sec = f"{tmp}/seed", f"{tmp}/sec"
shutil.copytree(f"{ROOT}/tools/shots-seed", seed); os.makedirs(sec)
srv = fake_llm.start()
a, b = srv.env_lines()
open(f"{sec}/llm.env", "w").write(a); open(f"{sec}/claude.env", "w").write(b)
s = Slate("chat", host=host, seed=seed, env=dict(CYBERSLATE_SECRETS=sec, CYBERSLATE_FAKE_IP="10.0.0.5"))
cur = f"{s.home}/chats/current.jsonl"
def read(p): return open(p).read() if os.path.exists(p) else ""
def wait_for(fn, secs=8.0):
    t = time.time()
    while time.time() - t < secs:
        if fn(): return True
        time.sleep(0.2)
    return fn()
def with_words(w): return [p for p in glob.glob(f"{s.home}/chats/2*.jsonl") if w in read(p)]
try:
    s.tap(652, 330, 1.2)                         # Options › : a new chat
    s.tap(300, 946, 1.0); s.type("fail first"); time.sleep(0.4)
    s.tap(622, 520, 0.5)
    wait_for(lambda: s.logged("bookchat: turn failed"))
    time.sleep(0.6)
    check("a first message that fails: no filed chat is left with it", not with_words("fail first"), with_words("fail first"))
    for _ in range(len("fail first")): s.key("backspace", 0.05)   # (it came back into the box)
    s.type("hello one"); time.sleep(0.4)
    s.tap(622, 520, 0.5)                         # Send (the keyboard up)
    wait_for(lambda: "You said: hello one" in read(cur))
    was = read(cur)
    check("a chat with its answer", was.count("\n") == 2 and "You said: hello one" in was, was)

    s.hold(645, 127, 1.0, 1.0)                   # the question › Edit · Delete
    s.tap(210, 311, 1.2)                         # Edit: its words in the box
    s.type(" fail now"); time.sleep(0.4)
    s.tap(622, 520, 0.5)
    wait_for(lambda: s.logged("bookchat: turn failed"))
    time.sleep(0.6)
    check("an Edit whose turn fails: the chat is as it was before the Edit, its answer too", read(cur) == was, read(cur))
    check("…and no version of it is left behind", not glob.glob(f"{s.home}/chats/current.v/*.jsonl"), glob.glob(f"{s.home}/chats/current.v/*"))
    check("…the log says so", s.logged("the edit wasn't answered"))

    check("the chat has its filed name too (its turn's)", len(with_words("hello one")) == 1, with_words("hello one"))
    s.tap(534, 45, 1.2)                          # the trash
    s.tap(546, 605, 1.5)                         # Delete, on the card
    check("Delete chat: gone under both names", not os.path.exists(cur) and not with_words("hello one"), [os.path.exists(cur), with_words("hello one")])
    left = [p for p in glob.glob(f"{s.home}/chats/2*.set") if not os.path.exists(p[:-4] + ".jsonl")]
    check("…with its settings", not left and not os.path.exists(f"{s.home}/chats/current.set"), left)
finally:
    s.close(); srv.stop(); shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
