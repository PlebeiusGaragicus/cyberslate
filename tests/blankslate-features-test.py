#!/usr/bin/env python3
"""
tests/blankslate-features-test.py — Blank Slate's empty-chat setup canvas, per-model dynamic thinking levels,
conversation modes (including Brief), 1-tap Add content, header trash delete, edit/versions, read aloud, and
background answer landing, on the Mac by taps against tests/fake_llm.py:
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
import json, os, shutil, sys, tempfile, time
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
# Seed cache/models.txt with per-model effort variety: zero-thinking Studio model, non-thinking model, and Claude (xhigh/max)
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
def wait_for(fn, secs=10.0):
    t = time.time()
    while time.time() - t < secs:
        if fn(): return True
        time.sleep(0.2)
    return fn()
def ask(text, wait=0.5):
    s.tap(276, 962, 0.8); s.type(text); time.sleep(0.4)
    s.tap(595, 549, wait)   # Send, the keyboard up
def last_rq(): return srv.requests[-1]["body"] if srv.requests else {}
def system(rq): return (rq.get("messages") or [{}])[0].get("content", "")
TRASH, BACK = (534, 44), (40, 44)
try:
    wait_for(lambda: s.logged("first frame")); time.sleep(0.5)
    # ---- empty-chat canvas: mode chip + Model & thinking screen (per-model efforts) ----
    s.tap(162, 305, 0.5)       # Brief mode chip directly on empty chat
    s.tap(602, 305, 0.5)       # switch to Socratic mode chip directly on empty chat
    s.tap(380, 130, 1.0)       # Model & thinking button on empty chat
    # Default is Qwen 4 MoE (none,low,medium,high): tap Off (x=116, y=174)
    s.tap(116, 174, 0.5)
    # Pick Claude Opus 5.5 (row 3: y=485) -> 5 segments (Low,Med,High,XHigh,Max) -> tap XHigh (x=519, y=174)
    s.tap(250, 485, 0.6)
    s.tap(519, 174, 0.5)
    # Now switch back to Qwen 4 MoE (row 1: y=357) -> 4 segments (Off,Low,Medium,High) -> tap Off (x=116, y=174)
    s.tap(250, 357, 0.6)
    s.tap(116, 174, 0.5)
    if os.environ.get("SHOTS"): s.shot(os.environ["SHOTS"] + "/feat-settings.png")
    s.tap(*BACK, 1.0)
    ask("What is a lighthouse")
    wait_for(lambda: ("assistant", "You said: What is a lighthouse") in turns())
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
    s.hold(675, 131, 1.2, 1.0)                    # the first question held
    s.tap(519, 812, 1.0)                          # Edit
    s.type(" now"); time.sleep(0.3)
    s.tap(595, 549, 0.5)                          # Send
    wait_for(lambda: any(x == "You said: What is a lighthouse now" for _r, x in turns()))
    h = held()
    v = (h.get("versions") or {}).get("0") or {}
    check("Edit: the question asked anew from there, the earlier chat kept as a version", [x for r, x in turns() if r == "user"] == ["What is a lighthouse now"]
          and len(v.get("list") or []) == 2 and v.get("cur") == 1 and "You said: What is a lighthouse\"" in json.dumps(v["list"][0]), (turns(), v))
    lx = 0
    for x in range(60, 480, 22):                  # ‹ beside the question (where depends on its words' width)
        s.tap(x, 129, 0.35)
        if (held().get("versions") or {}).get("0", {}).get("cur") == 0: lx = x; break
    check("‹: the earlier version back, its answer with it", [x for r, x in turns() if r == "user"][:1] == ["What is a lighthouse"]
          and (held().get("versions") or {}).get("0", {}).get("cur") == 0, turns())
    for x in range(lx + 60, 560, 22):             # › (the bubble's width changed with its words: found again)
        s.tap(x, 129, 0.35)
        if (held().get("versions") or {}).get("0", {}).get("cur") == 1: break
    check("›: the edited one again", [x for r, x in turns() if r == "user"] == ["What is a lighthouse now"], turns())
    check("… what the model was sent cut there too", [m["role"] for m in h.get("llm_hist", [])] == ["user", "assistant"], h.get("llm_hist"))
    # ---- delete a question ----
    ask("Second question")
    wait_for(lambda: ("assistant", "You said: Second question") in turns())
    n_hist = len(held().get("llm_hist", []))
    s.hold(675, 131, 1.2, 1.0)                    # the first question again
    s.tap(240, 812, 1.0)                          # Delete (the card's left button)
    check("Delete asks first: nothing gone yet", len([1 for r, _x in turns() if r == "user"]) == 2)
    s.tap(519, 502, 1.2)                          # its Delete (the card in the upper half now)
    check("… then the question and its answer are gone, and from what the model is sent", [x for r, x in turns() if r == "user"] == ["Second question"]
          and len(held().get("llm_hist", [])) == n_hist - 2, (turns(), held().get("llm_hist")))
    ask("/wiki tides")
    wait_for(lambda: len(turns()) >= 4)
    rq = last_rq()
    msg = rq["messages"][-1]["content"] if rq.get("messages") else ""
    check("/wiki: that mode's paragraph sent before the words, the bubble as typed", "Wikipedia" in msg and "tides" in msg
          and ("user", "/wiki tides") in turns(), msg[:300])
    # ---- an answer coming when the chat is left ----
    ask("slow please", 0.3)
    time.sleep(0.6)
    s.tap(*BACK, 1.0)                             # ✕: the app closes, the answer goes on
    check("left while it answers: the list says Answering…", wait_for(lambda: "\tSecond question\t1" in open(D + "/chats.tsv").read()
          or any(l.endswith("\t1") for l in open(D + "/chats.tsv").read().splitlines()), 4), open(D + "/chats.tsv").read())
    check("… and it lands in that chat", wait_for(lambda: any(r == "assistant" and x.startswith("You said: word0") or "word39" in x for r, x in turns()), 15)
          and not any(l.endswith("\t1") for l in open(D + "/chats.tsv").read().splitlines()), turns()[-2:])
finally:
    s.close()

# ---- Part 2: Brief mode, Claude xhigh effort, header trash confirm delete, read aloud, and 1-tap Add content ----
open(f"{seed}/blankslate/.pyapp", "w").close()
s = Slate("blankslate", host=host, seed=seed, env=dict(CYBERSLATE_SECRETS=sec, CYBERSLATE_WIFI_IF="lo0", CYBERSLATE_FAKE_IP="10.0.0.5"))
D = f"{s.home}/blankslate"
try:
    wait_for(lambda: s.logged("first frame")); time.sleep(0.5)
    s.tap(162, 305, 0.5)                          # Brief mode chip directly on empty chat
    s.tap(380, 130, 1.0)                          # Model & thinking button
    s.tap(250, 485, 0.6)                          # Claude Opus 5.5 (row 3)
    s.tap(519, 174, 0.5)                          # XHigh effort (segment 4 of 5)
    s.tap(*BACK, 1.0)
    s.tap(352, 44, 0.8)                           # the speaking head: read aloud on
    check("read aloud on: kept", os.path.exists(D + "/read-aloud"))
    ask("Say hello")
    check("… an answer is said", wait_for(lambda: s.logged("speak: 1 sentence"), 8), s.logtext()[-500:])
    rq = last_rq()
    cl_sys = (rq.get("system") or [{}])[0].get("text", "") if isinstance(rq.get("system"), list) else ""
    check("Brief mode + Claude XHigh sent in Anthropic request",
          "mode is Brief" in cl_sys and rq.get("model") == "claude-opus-5-5"
          and (rq.get("output_config") or {}).get("effort") == "xhigh",
          (rq.get("model"), rq.get("output_config"), cl_sys[-200:]))
    # Header trash button: asks in blurred card, never single-tap delete
    s.tap(*TRASH, 1.0)
    check("header trash asks first: chat not deleted on first tap", bool(turns()))
    s.tap(519, 812, 2.8)                          # Confirm Delete (wait for "Deleted" toast to clear)
    check("header trash confirm deletes chat and returns to empty setup canvas", not turns() and not os.path.exists(D + "/held.json"), turns())
    # 1-tap Add a book, paper, article or recording › right on the empty chat canvas!
    s.tap(380, 197, 2.0)
    check("1-tap Add › on empty chat opens slate picker", wait_for(lambda: s.logged("open chat_picker"), 4))
    s.tap(295, 162, 1.0)                          # Papers
    s.tap(380, 256, 2.5)                          # the first paper
    items = (held().get("source") or {}).get("items") or []
    check("a paper chosen: the chat is about it", len(items) == 1 and items[0]["about"].startswith("arxiv-") and s.logged("chat: arxiv-"), (items, s.logtext()[-400:]))
    check("nothing crashed", not s.logged("CRASH") and "Traceback" not in open(f"{s.home}/logs/pyapp-blankslate.txt").read())
finally:
    s.close(); srv.stop(); shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
