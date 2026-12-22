#!/usr/bin/env python3
"""
tests/blankslate-features-test.py — Blank Slate's empty-chat setup canvas, per-model dynamic thinking levels,
conversation modes (including Brief), 1-tap Add content, header trash delete, edit/versions, read aloud, and
background answer landing, on the Mac by real touches against tests/fake_llm.py:
  empty chat: Conversation mode chips directly on the canvas (Brief, Socratic), Model & thinking › opens ModelScreen
    showing each model's declared efforts (Off/Low/Med/High for Qwen4, no segmented bar for non-thinking models,
    Low/Med/High/XHigh/Max for Claude), and For new chats keeps them;
  "/wiki …": that mode for the one message;
  a question held: Edit (its words in the box; sent: the earlier answer kept as a version, ‹ › between them) and
    Delete (a card asks; the question and its answer gone, from what the model is sent too);
  an answer coming when the chat is left: it lands in that chat (Answering… on the list meanwhile);
  header trash button (active chats): asks in a card before deleting the chat;
  read aloud on: the answer is said;
  1-tap Add a book, paper, article or recording › on the empty chat: the slate's picker, a paper chosen.
Usage: python3 -I tests/blankslate-features-test.py [BUILD_DIR/cyberslate-host]
"""
import json, os, shutil, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_llm
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g or not why else "   " + str(why)[:700]))
tmp = tempfile.mkdtemp(); seed, sec = f"{tmp}/seed", f"{tmp}/sec"
shutil.copytree(f"{ROOT}/tools/shots-seed", seed); os.makedirs(sec + "/grants")
shutil.rmtree(f"{seed}/blankslate"); os.makedirs(f"{seed}/blankslate"); open(f"{seed}/blankslate/.pyapp", "w").close()
open(sec + "/grants/blankslate", "w").write("books=1\n")
# models of each kind: one that can think not at all, one that never thinks, and Claude (xhigh, max)
open(f"{seed}/cache/models.txt", "w").write(
    "qwen4-moe\tQwen 4 MoE\t200000\tnone,low,medium,high\tmedium\n"
    "open-model-small\tOpen Model Small\t128000\t-\t\n"
    "claude-opus-5-5\tClaude Opus 5.5\t1000000\tlow,medium,high,xhigh,max\tmedium\n"
)
open(f"{seed}/config/default_model", "w").write("qwen4-moe\n")
srv = fake_llm.start()
a, b = srv.env_lines()
open(f"{sec}/llm.env", "w").write(a); open(f"{sec}/claude.env", "w").write(b)
s = Slate("blankslate", host=host, seed=seed, env=dict(CYBERSLATE_SECRETS=sec, CYBERSLATE_WIFI_IF="lo0", CYBERSLATE_FAKE_IP="10.0.0.5"))
D = f"{s.home}/blankslate"
def held():
    try: return json.load(open(D + "/held.json"))
    except (OSError, ValueError): return {}
def turns(): return [(t.get("role"), t.get("text", "")) for t in held().get("turns", [])]
def ask(text, wait=0.5):
    s.type(text); s.press("Send", wait)   # (typing opens the keyboard; Send is beside the words)
def last_rq(): return srv.requests[-1]["body"] if srv.requests else {}
def system(rq): return (rq.get("messages") or [{}])[0].get("content", "")
def chats(): return open(D + "/chats.tsv").read() if os.path.exists(D + "/chats.tsv") else ""
def toast_gone(): s.wait_for(lambda: s.seen().screen != "toast", 5)   # (a word typed over a toast is taken by the toast)
def cur(): return (held().get("versions") or {}).get("0", {}).get("cur")
# ids of what has no words: main.py's header trash and Model & thinking button (it names the model, not itself),
# py/session_draw.py's speaking head, the picker's first row
TRASH, MODEL, TTS, PICK0 = 30, 31, 25, 100
try:
    s.wait_log("first frame", 10); s.wait(0.5)
    # ---- empty-chat canvas: mode chip + Model & thinking screen (per-model efforts) ----
    s.press("Brief")
    s.press("Socratic")
    s.press_id(MODEL, 1.0)
    s.press("Off")                 # the default, Qwen 4 MoE: Off | Low | Medium | High
    s.press("Claude Opus 5.5")     # Low | Med | High | XHigh | Max
    s.press("XHigh")
    s.press("Qwen 4 MoE")          # and back: its four again
    s.press("Off")
    if os.environ.get("SHOTS"): s.shot(os.environ["SHOTS"] + "/feat-settings.png")
    s.back(1.0)
    ask("What is a lighthouse")
    s.wait_for(lambda: ("assistant", "You said: What is a lighthouse") in turns(), 10)
    check("empty-chat setup & Model screen: chosen mode, model, and zero-thinking effort kept",
          held().get("settings") == {"mode": "socratic", "thinking": "none", "model": "qwen4-moe"},
          held().get("settings"))
    rq = last_rq()
    check("mode paragraph in system instructions (Socratic raises no-thinking to at least none/mode)",
          "mode is Socratic" in system(rq), system(rq)[-300:])
    check("model and zero thinking (reasoning_effort: none) sent in request",
          rq.get("model") == "qwen4-moe" and rq.get("reasoning_effort") == "none",
          (rq.get("model"), rq.get("reasoning_effort")))
    # ---- edit and versions ----
    s.hold(*s.find("What is a lighthouse"), 1.2, 1.0)   # the first question held
    s.press("Edit", 1.0)
    ask(" now")
    s.wait_for(lambda: any(x == "You said: What is a lighthouse now" for _r, x in turns()), 10)
    h = held()
    v = (h.get("versions") or {}).get("0") or {}
    check("Edit: the question asked anew from there, the earlier chat kept as a version", [x for r, x in turns() if r == "user"] == ["What is a lighthouse now"]
          and len(v.get("list") or []) == 2 and v.get("cur") == 1 and "You said: What is a lighthouse\"" in json.dumps(v["list"][0]), (turns(), v))
    s.press("‹"); s.wait_for(lambda: cur() == 0, 3)
    check("‹: the earlier version back, its answer with it", [x for r, x in turns() if r == "user"][:1] == ["What is a lighthouse"]
          and (held().get("versions") or {}).get("0", {}).get("cur") == 0, turns())
    s.press("›"); s.wait_for(lambda: cur() == 1, 3)
    check("›: the edited one again", [x for r, x in turns() if r == "user"] == ["What is a lighthouse now"], turns())
    check("… what the model was sent cut there too", [m["role"] for m in h.get("llm_hist", [])] == ["user", "assistant"], h.get("llm_hist"))
    # ---- delete a question ----
    ask("Second question")
    s.wait_for(lambda: ("assistant", "You said: Second question") in turns(), 10)
    n_hist = len(held().get("llm_hist", []))
    x, y = s.find("said:")                        # (the first question is above the screen, the keyboard up:
    s.swipe(x, y, x, y + 170)                     #  the transcript dragged down by an answer's words brings it back)
    s.hold(*s.find("What is a lighthouse now"), 1.2, 1.0)   # the first question again
    s.press("Delete", 1.0)
    check("Delete asks first: nothing gone yet", len([1 for r, _x in turns() if r == "user"]) == 2)
    s.press("Delete", 1.2)                        # the card that asks: its Delete
    check("… then the question and its answer are gone, and from what the model is sent", [x for r, x in turns() if r == "user"] == ["Second question"]
          and len(held().get("llm_hist", [])) == n_hist - 2, (turns(), held().get("llm_hist")))
    toast_gone()                                  # "Deleted"
    ask("/wiki tides")
    s.wait_for(lambda: len(turns()) >= 4, 10)
    rq = last_rq()
    msg = rq["messages"][-1]["content"] if rq.get("messages") else ""
    check("/wiki: that mode's paragraph sent before the words, the bubble as typed", "Wikipedia" in msg and "tides" in msg
          and ("user", "/wiki tides") in turns(), msg[:300])
    # ---- an answer coming when the chat is left ----
    ask("slow please", 0.3)
    s.wait(0.6)
    s.back(1.0)                                   # ✕: the app closes, the answer goes on
    check("left while it answers: the list says Answering…", s.wait_for(lambda: "\tSecond question\t1" in chats()
          or any(l.endswith("\t1") for l in chats().splitlines()), 4), chats())
    check("… and it lands in that chat", s.wait_for(lambda: any(r == "assistant" and x.startswith("You said: word0") or "word39" in x for r, x in turns()), 15)
          and not any(l.endswith("\t1") for l in chats().splitlines()), turns()[-2:])
finally:
    s.close()

# ---- Part 2: Brief mode, Claude xhigh effort, header trash confirm delete, read aloud, and 1-tap Add content ----
open(f"{seed}/blankslate/.pyapp", "w").close()
s = Slate("blankslate", host=host, seed=seed, env=dict(CYBERSLATE_SECRETS=sec, CYBERSLATE_WIFI_IF="lo0", CYBERSLATE_FAKE_IP="10.0.0.5"))
D = f"{s.home}/blankslate"
try:
    s.wait_log("first frame", 10); s.wait(0.5)
    s.press("Brief")
    s.press_id(MODEL, 1.0)
    s.press("Claude Opus 5.5")
    s.press("XHigh")
    s.back(1.0)
    s.press_id(TTS, 0.8)                          # the speaking head: read aloud on
    check("read aloud on: kept", os.path.exists(D + "/read-aloud"))
    ask("Say hello")
    check("… an answer is said", s.wait_log("speak: 1 sentence", 8), s.logtext()[-500:])
    rq = last_rq()
    cl_sys = (rq.get("system") or [{}])[0].get("text", "") if isinstance(rq.get("system"), list) else ""
    check("Brief mode + Claude XHigh sent in Anthropic request",
          "mode is Brief" in cl_sys and rq.get("model") == "claude-opus-5-5"
          and (rq.get("output_config") or {}).get("effort") == "xhigh",
          (rq.get("model"), rq.get("output_config"), cl_sys[-200:]))
    # the header's trash asks in a card: one tap deletes nothing
    s.press_id(TRASH, 1.0)
    check("header trash asks first: chat not deleted on first tap", bool(turns()))
    s.press("Delete", 0.5)                        # the card's own
    toast_gone()                                  # "Deleted"
    check("header trash confirm deletes chat and returns to empty setup canvas", not turns() and not os.path.exists(D + "/held.json"), turns())
    s.press("+ Add a book, paper, article or recording", 1.0)   # on the empty chat itself
    check("1-tap Add › on empty chat opens slate picker", s.wait_log("open chat_picker", 4))
    s.press("Papers", 1.0)
    s.press_id(PICK0, 2.5)                        # the first paper
    items = (held().get("source") or {}).get("items") or []
    check("a paper chosen: the chat is about it", len(items) == 1 and items[0]["about"].startswith("arxiv-") and s.logged("chat: arxiv-"), (items, s.logtext()[-400:]))
    check("nothing crashed", not s.logged("CRASH") and "Traceback" not in open(f"{s.home}/logs/pyapp-blankslate.txt").read())
finally:
    s.close(); srv.stop(); shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
