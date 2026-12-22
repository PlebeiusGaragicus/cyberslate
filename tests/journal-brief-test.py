#!/usr/bin/env python3
"""
tests/journal-brief-test.py — Journal's briefs by the agent (cyberslate/pyapps/journal/brief.py)
on the Mac, against tests/fake_llm.py as the Studio:
  a recent memo with words gets its brief as Journal opens (its sync): the request asks the endpoint's default model
  (never Claude), with file_brief and the web among its tools; the brief is kept beside the memo (NAME.brief.json);
  a memo too short, or older than three days, gets none by itself; the memo's screen shows the brief; Chat ›
  beside its synopsis (Continue with Agent) begins the Agent's chat with the voice-memo skill, the words and the brief
  as its answer; an endpoint that fails is asked once, and the other memos wait.
Usage: python3 -I tests/journal-brief-test.py [BUILD_DIR/cyberslate-host] [SHOTS_DIR]
"""
import json, os, shutil, struct, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_llm
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
shots = sys.argv[2] if len(sys.argv) > 2 else None
ok = []
def check(n, g, why=""):
    ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[:600]))

def read(p):
    try: return open(p, errors="replace").read()
    except OSError: return ""

ROW0 = 9200   # a list's rows (py/kit_screens.py HOT_ROW0): ROW0 + n is its nth line
tmp = tempfile.mkdtemp(prefix="brief-")
seed, sec = f"{tmp}/seed", f"{tmp}/sec"
shutil.copytree(f"{ROOT}/tools/shots-seed", seed)
os.makedirs(sec)
srv = fake_llm.start()
a, b = srv.env_lines()
open(f"{sec}/llm.env", "w").write(a); open(f"{sec}/claude.env", "w").write(b)
open(f"{seed}/config/model", "w").write("claude-opus-5-5\n") if os.path.isdir(f"{seed}/config") else None   # (a sticky pick from before: never the brief's)
j = f"{seed}/journal"
os.makedirs(f"{j}/audio", exist_ok=True)
today = time.strftime("%Y-%m-%d")
BRIEF = {"kind": "idea", "title": "A brief made in the test", "summary": ["One point", "Another, \"quoted\""],
         "drafts": [{"type": "todo", "text": "Buy herons a hat", "due": today}]}
memos = [("V-20261205-100000.wav", today, "10:00", "I was thinking out loud on a walk about herons and hats, use tool: file_brief " + json.dumps(BRIEF)),
         ("V-20261205-100500.wav", today, "10:05", "Testing one two."),
         ("V-20261101-090000.wav", "2026-11-01", "09:00", "An old memo with plenty of words in it that waits for its brief to be asked for.")]
with open(f"{j}/journal.jsonl", "w") as f:
    for name, d, t, text in memos:
        f.write(json.dumps({"date": d, "time": t, "text": text, "audio": name, "secs": 3.0, "heard": 1}) + "\n")
        n = 16000 * 3
        with open(f"{j}/audio/{name}", "wb") as w:
            w.write(b"RIFF" + struct.pack("<I", 36 + 2 * n) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16) + b"data" + struct.pack("<I", 2 * n)); w.write(bytes(2 * n))
        json.dump([], open(f"{j}/audio/{name[:-4]}.words.json", "w"))   # (no times: none asked for again)

s = Slate("journal", host=host, seed=seed, env={"CYBERSLATE_SECRETS": sec, "CYBERSLATE_WIFI_IF": "lo0"}, wait=2.5)
bp = f"{s.home}/journal/audio/V-20261205-100000.brief.json"
s.wait_for(lambda: os.path.exists(bp), 15)
time.sleep(0.5)   # the run ended: a request more would have been made by now
got = json.load(open(bp)) if os.path.exists(bp) else {}
check("a recent memo: its brief made as Journal opens, kept beside it", got.get("kind") == "idea" and got.get("title") == BRIEF["title"]
      and got.get("drafts") == BRIEF["drafts"], (got, s.logtext()[-1200:]))
rq = [r for r in srv.requests if r["path"].endswith("/chat/completions")]
body = rq[0]["body"] if rq else {}
names = [t.get("function", {}).get("name") for t in body.get("tools", [])]
check("… asked of the Studio's default model, never Claude (a sticky pick from before notwithstanding)", rq and body.get("model") == "default"
      and not any(r["path"].endswith("/messages") for r in srv.requests), [r["path"] for r in srv.requests] + [body.get("model")])
check("… with file_brief and the web among its tools, nothing to change the calendar or the to-dos", "file_brief" in names and "web_search" in names
      and not any(n and ("todo" in n or "event" in n) for n in names), names)
check("… its run stopped once filed (one request)", len(rq) == 1, len(rq))
check("a memo too short, and one older than three days: no brief by themselves",
      not os.path.exists(f"{s.home}/journal/audio/V-20261205-100500.brief.json") and not os.path.exists(f"{s.home}/journal/audio/V-20261101-090000.brief.json"))
if shots: os.makedirs(shots, exist_ok=True); s.shot(f"{shots}/brief-list.png")
def memo(): return [json.loads(l) for l in open(f"{s.home}/journal/journal.jsonl") if "100000" in l][0]
s.press_id(ROW0 + 2)   # the memo briefed: the list's third line (Today, 10:05's, it). By its id, not its words: the
                       # list's words are told (seen) higher than they are drawn, so a press on them lands a row above
s.wait_for(lambda: memo().get("seen") == 1, 4); s.wait_sees("Agent synopsis")
if shots: s.shot(f"{shots}/brief-memo.png")
line = memo()
check("its memo opened: marked seen (its row no longer bold)", line.get("seen") == 1, line)
s.press("Chat  ›")   # Continue with Agent, beside the synopsis' heading
s.wait_log("open blankslate", 5); s.wait_for(lambda: "journal:V-" in read(f"{s.home}/blankslate/held.json"), 5)
lt = s.logtext()
check("Chat › (Continue with Agent): a Blank Slate chat begun with the memo and its brief", "chat_seed: a chat begun in Blank Slate" in lt and "open blankslate" in lt, lt[-1500:])
try: h = json.load(open(f"{s.home}/blankslate/held.json"))
except (OSError, ValueError): h = {}
c, shown = h.get("llm_hist") or [], h.get("turns") or []
check("… what to do with a memo and its words the first message, the brief its answer; the bubble shows the words alone", len(c) == 2
      and c[0]["content"].startswith("Below is one of the user's voice memos") and "herons" in c[0]["content"] and c[1]["role"] == "assistant"
      and BRIEF["title"] in c[1]["content"] and len(shown) == 2 and shown[0]["text"].startswith("Recorded ") and "herons" in shown[0]["text"], (c, shown))
check("… kept under the memo's key, for Chat › to find it again", (h.get("source") or {}).get("key", "").startswith("journal:V-"), h.get("source"))
s.close()

# the endpoint fails (a refused key, the Studio down): one request, the rest wait (ABVStudio bans after five 401s)
with open(f"{j}/journal.jsonl", "w") as f:
    for name, t in (("V-20261205-110000.wav", "11:00"), ("V-20261205-110500.wav", "11:05")):
        f.write(json.dumps({"date": today, "time": t, "text": "This memo will fail at the endpoint, on purpose, for the test of it.",
                            "audio": name, "secs": 3.0, "heard": 1}) + "\n")
        shutil.copy(f"{j}/audio/V-20261205-100000.wav", f"{j}/audio/{name}")
        json.dump([], open(f"{j}/audio/{name[:-4]}.words.json", "w"))
n0 = len(srv.requests)
s = Slate("journal", host=host, seed=seed, env={"CYBERSLATE_SECRETS": sec, "CYBERSLATE_WIFI_IF": "lo0"}, wait=4.0)
s._line("wifi 1")   # (the shell told Wi-Fi is up: drive.py has no word for it)
s.wait_for(lambda: "the rest wait" in read(f"{s.home}/logs/pyapp-journal.txt"), 4)
time.sleep(1.5)      # … and a second request, were one made, would be seen by now
rq = [r for r in srv.requests[n0:] if r["path"].endswith("/chat/completions")]
errs = [json.load(open(f"{s.home}/journal/audio/{n}")) for n in sorted(os.listdir(f"{s.home}/journal/audio")) if n.endswith(".brief.json") and n.startswith("V-20261205-11")]
check("the endpoint fails: one request, its memo marked (tried once), the other left for later", len(rq) == 1 and len(errs) == 1 and errs[0].get("tries") == 1
      and "the rest wait" in open(f"{s.home}/logs/pyapp-journal.txt").read(), (len(rq), errs))
if not all(ok):
    print(s.logtext()[-2000:])
    try: print(open(f"{s.home}/logs/pyapp-journal.txt").read()[-2500:])
    except OSError: pass
s.close()
srv.stop()
if all(ok): shutil.rmtree(tmp, ignore_errors=True)
else: print("left:", tmp)
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
