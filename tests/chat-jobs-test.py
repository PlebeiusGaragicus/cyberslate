#!/usr/bin/env python3
"""
tests/chat-jobs-test.py — answers in several of the Agent's chats at once, on the Mac by taps, against
tests/fake_llm.py ("slow …": a word every 0.15 s, 40 of them):
  a chat sent, then ‹: filed while its answer comes (Answering… in Recent chats), no note in the way; a New chat sent
  meanwhile; both answers whole in their own files; a chat opened again while its answer comes shows it coming, and
  its file and current.jsonl are the one file.
Usage: python3 -I tests/chat-jobs-test.py [BUILD_DIR/cyberslate-host] [SHOT_DIR]
"""
import glob, json, os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_llm
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
shots = sys.argv[2] if len(sys.argv) > 2 else None
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g or not why else "   " + str(why)[:600]))
tmp = tempfile.mkdtemp(); seed, sec = f"{tmp}/seed", f"{tmp}/sec"
shutil.copytree(f"{ROOT}/tools/shots-seed", seed); os.makedirs(sec)
srv = fake_llm.start()
a, b = srv.env_lines()
open(f"{sec}/llm.env", "w").write(a); open(f"{sec}/claude.env", "w").write(b)
s = Slate("chat", host=host, seed=seed, env=dict(CYBERSLATE_SECRETS=sec, CYBERSLATE_FAKE_IP="10.0.0.5"))
def shot(n):
    if shots: os.makedirs(shots, exist_ok=True); s.shot(f"{shots}/{n}.png")
def chats(): return {p: open(p).read() for p in glob.glob(f"{s.home}/chats/2*.jsonl")}
def answered(text, words):
    return any(json.loads(l).get("role") == "assistant" and words in (json.loads(l).get("content") or "") for l in text.splitlines() if l.strip())
before = set(chats())
def send(text):
    s.tap(652, 330, 1.2)                     # Options › (Row 2 Right)
    s.tap(300, 946, 1.0); s.type(text); time.sleep(0.4)
    s.tap(622, 520, 1.5)                     # Send (the keyboard up)

try:
    send("slow one")
    s.tap(40, 44, 1.5)                           # ‹ : home, the answer still coming
    new = {p: t for p, t in chats().items() if p not in before}
    check("‹ while the answer comes: the chat filed at once", len(new) == 1 and not os.path.exists(f"{s.home}/chats/current.jsonl"), list(new))
    check("…its answer still coming (not there yet)", new and not answered(list(new.values())[0], "word39"))
    shot("jobs-1-home")
    send("hello two")                            # a New chat while the first answers: no "An answer is still coming"
    time.sleep(1.0)
    check("a New chat sent meanwhile", any("hello two" in t for t in chats().values()) or "hello two" in open(f"{s.home}/chats/current.jsonl").read())
    s.tap(40, 44, 1.5)
    time.sleep(7)
    c = chats()
    first = [t for t in c.values() if "slow one" in t]
    second = [t for t in c.values() if "hello two" in t]
    check("both answers whole, each in its own chat", first and answered(first[0], "word39") and second and answered(second[0], "You said: hello two"),
          {os.path.basename(p): t[-300:] for p, t in c.items()})
    check("…and no stream left behind", not glob.glob(f"{s.home}/chats/.stream-*"), glob.glob(f"{s.home}/chats/.stream-*"))

    send("slow three")
    s.tap(40, 44, 1.5)
    shot("jobs-2-answering")
    s.tap(379, 542, 2.0)                         # its row, first in Recent chats (HM_LIST_Y=428 + 62 header = 490..594)
    shot("jobs-3-reopened")
    live = [p for p, t in chats().items() if "slow three" in t]
    cur_p = f"{s.home}/chats/current.jsonl"
    check("opened again while it answers: the filed chat is current.jsonl too (one file)",
          live and os.path.exists(cur_p) and os.path.samefile(live[0], cur_p), live)
    time.sleep(7)
    cur = open(cur_p).read() if os.path.exists(cur_p) else ""
    check("…its answer came in, there", answered(cur, "word39"), cur[-300:])
    s.tap(40, 44, 1.5)
    check("‹ files it again, under its name", live and os.path.exists(live[0]) and answered(open(live[0]).read(), "word39")
          and not os.path.exists(cur_p))
finally:
    s.close(); srv.stop(); shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
