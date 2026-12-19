#!/usr/bin/env python3
"""
tests/chat-migrate-test.py — the C chat's conversations brought into Blank Slate (py/chatmigrate.py, run by
device/migrations/013-blankslate-chats.sh), from chats/ as the C chat left them:
  each STAMP.jsonl a kept chat under its own id, its questions and answers, what was sent to the model (tool calls and
    results too), its book (.book) as what it is about, its settings (.set), an app's key (.src), a clip waiting for
    its words (copied with it), a message waiting to be sent;
  the open chat (current.jsonl, not a filed one) the held chat; chats/ left as it was; run again: nothing doubled.
Usage: python3 -I tests/chat-migrate-test.py
"""
import glob, json, os, shutil, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g or not why else "   " + str(why)[:600]))
tmp = tempfile.mkdtemp()
c, d = f"{tmp}/chats", f"{tmp}/blankslate"
os.makedirs(c + "/audio"); os.makedirs(d)
def put(name, lines): open(f"{c}/{name}", "w").write("".join(json.dumps(l) + "\n" for l in lines))
BOOK = "6040a7eef491f199494168df4a6df559d52febb0dc899d4c3d107b7509854368"
put("2026-11-11-214210.jsonl", [{"role": "user", "content": "Who drew the cross?\n\n(Local time: Tue 9:42 PM)", "shown": "Who drew the cross?"},
                                 {"role": "assistant", "content": "", "tool_calls": [{"id": "c1", "type": "function", "function": {"name": "grep", "arguments": "{\"pattern\":\"cross\"}"}}]},
                                 {"role": "tool", "tool_call_id": "c1", "content": "ch/04:12: a small cross"},
                                 {"role": "assistant", "content": "The book hasn't said yet."}])
open(f"{c}/2026-11-11-214210.book", "w").write(f"/mnt/us/cyberslate/cache/books/{BOOK}\tThe Lantern Keeper\n")
open(f"{c}/2026-11-11-214210.set", "w").write("model=big-27b\nthinking=medium\nshort_replies=on\nmode=socratic\n")
put("2026-11-12-081530.jsonl", [{"role": "user", "content": "Spring or neap?"}, {"role": "assistant", "content": "Spring."},
                                 {"role": "user", "content": "", "audio": "C-1.wav", "secs": 4, "pending": 1},
                                 {"role": "user", "content": "Later, please", "unsent": 1}])
open(f"{c}/2026-11-12-081530.book", "w").write("\t\n")
open(f"{c}/audio/C-1.wav", "wb").write(b"RIFF....")
put("2026-11-13-090000.jsonl", [{"role": "user", "content": "Brief this memo"}, {"role": "assistant", "content": "Here it is."}])
open(f"{c}/2026-11-13-090000.src", "w").write("journal:V-20261113-085500.wav\n")
put("current.jsonl", [{"role": "user", "content": "What is on now?"}, {"role": "assistant", "content": "This."}])
before = sorted(os.listdir(c))
def run(): return subprocess.run([sys.executable, "-I", f"{ROOT}/py/chatmigrate.py", c, d, f"{ROOT}/py"], capture_output=True, text=True)
r = run()
check("it runs", r.returncode == 0 and "3 chats brought over" in r.stdout, r.stdout + r.stderr)
def rec(sid): return json.load(open(f"{d}/sessions/{sid}.json"))
a = rec("2026-11-11-214210")
check("a chat kept under its own id: its question as shown, the tool's chip, its answer",
      [(t["role"], t["text"]) for t in a["turns"]] == [("user", "Who drew the cross?"), ("tool", "grep"), ("assistant", "The book hasn't said yet.")], a["turns"])
check("… what the model was sent, tool call and result too", [m["role"] for m in a["llm_hist"]] == ["user", "assistant", "tool", "assistant"]
      and a["llm_hist"][1]["tool_calls"][0]["id"] == "c1", a["llm_hist"])
check("… its book what it is about", a["source"]["about"] == BOOK and a["source"]["items"] == [{"about": BOOK, "title": "The Lantern Keeper"}] and a["source"]["key"] == "about:" + BOOK, a.get("source"))
check("… its settings", a.get("settings") == {"model": "big-27b", "thinking": "medium", "terse": True, "mode": "socratic"}, a.get("settings"))
b = rec("2026-11-12-081530")
check("a clip waiting for its words: copied, still waiting; a message not sent: still waiting, not sent to the model",
      any(t.get("pending") and t.get("audio") == "C-1.wav" for t in b["turns"]) and os.path.exists(f"{d}/audio/C-1.wav")
      and any(t.get("unsent") and t["text"] == "Later, please" for t in b["turns"]) and len(b["llm_hist"]) == 2 and not b.get("source"), b)
check("an app's chat keeps its key (Journal finds it again)", rec("2026-11-13-090000")["source"]["key"] == "journal:V-20261113-085500.wav")
h = json.load(open(f"{d}/held.json"))
check("the open chat is the held chat", [t["text"] for t in h["turns"]] == ["What is on now?", "This."], h)
tsv = open(f"{d}/chats.tsv").read()
check("all of them listed (chats.tsv)", tsv.count("\n") == 4 and tsv.startswith("held\t"), tsv)
check("chats/ left as it was", sorted(os.listdir(c)) == before)
r = run()
check("run again: nothing doubled", "0 chats brought over, 3 there already" in r.stdout and len(glob.glob(f"{d}/sessions/*.json")) == 3, r.stdout)
shutil.rmtree(tmp)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
