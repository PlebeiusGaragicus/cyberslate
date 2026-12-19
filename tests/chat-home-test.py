#!/usr/bin/env python3
"""
tests/chat-home-test.py — the Assistant's page (agent_home.c) and Blank Slate's kept chats (chatdoor.c, sessionkit's
KeptScreen), on the Mac by taps, against tests/fake_llm.py, typed:
  the page lists the seed's chats, the one held first;
  Blank Slate: a fresh chat (the one held is kept); a question asked there is on the page's first row after ✕;
  a tap on a row takes that chat up again, its words there; the one that was held is kept in its place;
  Recent chats ›: all of them; a bin asks in a card, and only its Delete removes the chat and its files.
Usage: python3 -I tests/chat-home-test.py [BUILD_DIR/cyberslate-host]
"""
import glob, json, os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_llm
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g or not why else "   " + str(why)[:700]))
tmp = tempfile.mkdtemp(); sec = f"{tmp}/sec"
os.makedirs(sec + "/grants"); open(sec + "/grants/blankslate", "w").write("books=1\n")
srv = fake_llm.start()
a, b = srv.env_lines()
open(f"{sec}/llm.env", "w").write(a); open(f"{sec}/claude.env", "w").write(b)
s = Slate("chat", host=host, env=dict(CYBERSLATE_SECRETS=sec, CYBERSLATE_WIFI_IF="lo0", CYBERSLATE_FAKE_IP="10.0.0.5"))
D = f"{s.home}/blankslate"
def rows(): return [l.split("\t") for l in open(D + "/chats.tsv").read().splitlines()]
def held():
    try: return json.load(open(D + "/held.json"))
    except (OSError, ValueError): return {}
def words(): return [t.get("text", "") for t in held().get("turns", [])]
def wait_for(fn, secs=10.0):
    t = time.time()
    while time.time() - t < secs:
        if fn(): return True
        time.sleep(0.2)
    return fn()
ROW1_Y, ROW_H = 538, 73.5   # the page's first row's middle, a row's height
try:
    n0 = len(glob.glob(D + "/sessions/*.json"))
    check("the page opens on the seed's chats, the one held first", rows()[0][0] == "held" and n0 == 13, (rows()[:2], n0))
    s.tap(300, 330, 2.0)   # Blank Slate
    check("Blank Slate: a fresh chat, the one that was held kept", wait_for(lambda: s.logged("open blankslate")) and not words()
          and len(glob.glob(D + "/sessions/*.json")) == n0 + 1, (words(), len(glob.glob(D + "/sessions/*.json"))))
    s.tap(276, 962, 0.8); s.type("How deep is a fathom"); time.sleep(0.4); s.tap(595, 549, 0.5)
    check("a question asked there is answered", wait_for(lambda: "You said: How deep is a fathom" in words()), words())
    s.tap(40, 45, 1.5)     # ✕: back to the page
    check("… and is the page's first row", rows()[0][0] == "held" and rows()[0][6] == "How deep is a fathom", rows()[0])
    second = rows()[1]
    s.tap(300, ROW1_Y + ROW_H, 2.0)   # the second row: the chat about the book
    check("a row's tap takes that chat up again, its words there", wait_for(lambda: s.logged("chat: %s taken up" % second[0])) and wait_for(lambda: held().get("sid") == second[0])
          and second[6] in (words() or [""])[0], (second, words()[:1]))
    check("… and the one that was held is kept in its place", any(r[6] == "How deep is a fathom" and r[0] != "held" for r in rows()), rows()[:3])
    s.tap(40, 45, 1.5)
    s.tap(150, 458, 2.0)   # Recent chats ›
    n1 = len(glob.glob(D + "/sessions/*.json"))
    victim = rows()[1]
    s.tap(684, 331, 1.0)   # the second row's bin (the first is the one open now: it has none)
    check("the bin deletes nothing by itself: a card asks", len(glob.glob(D + "/sessions/*.json")) == n1 and os.path.exists(f"{D}/sessions/{victim[0]}.json"))
    s.tap(519, 812, 1.2)   # Delete (the card in the lower half: the tap was in the upper)
    check("its Delete removes the chat, its files and its line", not glob.glob(f"{D}/sessions/{victim[0]}.*") and all(r[0] != victim[0] for r in rows())
          and len(glob.glob(D + "/sessions/*.json")) == n1 - 1, rows()[:3])
    s.tap(300, 331, 2.0)   # that row now: the next chat, taken up from the list
    check("a row of the list takes its chat up", wait_for(lambda: held().get("sid") not in ("", None, second[0])), held().get("sid"))
    check("nothing crashed", not s.logged("CRASH") and "Traceback" not in open(f"{s.home}/logs/pyapp-blankslate.txt").read())
finally:
    s.close(); srv.stop(); shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
