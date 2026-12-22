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
import glob, json, os, shutil, sys, tempfile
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
ROW0, BIN0 = 100, 140   # a chat's row on the page (agent_home.c) and in the list (sessionkit's KeptScreen); its bin there
try:
    n0 = len(glob.glob(D + "/sessions/*.json"))
    check("the page opens on the seed's chats, the one held first", rows()[0][0] == "held" and n0 == 13, (rows()[:2], n0))
    s.press("Blank Slate", 2.0)
    check("Blank Slate: a fresh chat, the one that was held kept", s.wait_log("open blankslate", 10) and not words()
          and len(glob.glob(D + "/sessions/*.json")) == n0 + 1, (words(), len(glob.glob(D + "/sessions/*.json"))))
    s.type("How deep is a fathom"); s.press("Send", 0.5)   # (typing opens the keyboard; Send is beside the words)
    check("a question asked there is answered", s.wait_for(lambda: "You said: How deep is a fathom" in words(), 10), words())
    s.back(1.5)           # ✕: back to the page
    check("… and is the page's first row", rows()[0][0] == "held" and rows()[0][6] == "How deep is a fathom", rows()[0])
    second = rows()[1]
    s.press_id(ROW0 + 1, 2.0)   # the second row: the chat about the book
    check("a row's tap takes that chat up again, its words there", s.wait_log("chat: %s taken up" % second[0], 10) and s.wait_for(lambda: held().get("sid") == second[0], 10)
          and second[6] in (words() or [""])[0], (second, words()[:1]))
    check("… and the one that was held is kept in its place", any(r[6] == "How deep is a fathom" and r[0] != "held" for r in rows()), rows()[:3])
    s.back(1.5)
    s.press("Recent chats", 2.0)
    n1 = len(glob.glob(D + "/sessions/*.json"))
    victim = rows()[1]
    s.press_id(BIN0 + 1, 1.0)   # the second row's bin (the first is the one open now: it has none)
    check("the bin deletes nothing by itself: a card asks", len(glob.glob(D + "/sessions/*.json")) == n1 and os.path.exists(f"{D}/sessions/{victim[0]}.json"))
    s.press("Delete", 1.2)   # the card's own
    check("its Delete removes the chat, its files and its line", not glob.glob(f"{D}/sessions/{victim[0]}.*") and all(r[0] != victim[0] for r in rows())
          and len(glob.glob(D + "/sessions/*.json")) == n1 - 1, rows()[:3])
    s.press_id(ROW0 + 1, 2.0)   # that row now: the next chat, taken up from the list
    check("a row of the list takes its chat up", s.wait_for(lambda: held().get("sid") not in ("", None, second[0]), 10), held().get("sid"))
    check("nothing crashed", not s.logged("CRASH") and "Traceback" not in open(f"{s.home}/logs/pyapp-blankslate.txt").read())
finally:
    s.close(); srv.stop(); shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
