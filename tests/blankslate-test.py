#!/usr/bin/env python3
"""
tests/blankslate-test.py — Blank Slate (pyapps/blankslate: the SDK's session screen with a plain model behind it), on
the Mac by taps, against tests/fake_llm.py, with no headset (typed):
  it opens; a question typed and sent is answered, streamed into the transcript and kept in held.json;
  what the model is sent: Blank Slate's own instructions, nothing of the owner's (no notes, no calendar), and its
    tools are the web's two and `show`, none of the Assistant's;
  a tool the model calls runs and its result goes back;
  `+` archives the session (its words in sessions/) and the next starts empty.
Usage: python3 -I tests/blankslate-test.py [BUILD_DIR/cyberslate-host]
"""
import glob, json, os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_llm
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g or not why else "   " + str(why)[:600]))
tmp = tempfile.mkdtemp(); seed, sec = f"{tmp}/seed", f"{tmp}/sec"
shutil.copytree(f"{ROOT}/tools/shots-seed", seed); os.makedirs(sec)
shutil.rmtree(f"{seed}/blankslate")   # (no chats yet: this one's alone are counted)
srv = fake_llm.start()
a, b = srv.env_lines()
open(f"{sec}/llm.env", "w").write(a); open(f"{sec}/claude.env", "w").write(b)
s = Slate("blankslate", host=host, seed=seed, env=dict(CYBERSLATE_SECRETS=sec, CYBERSLATE_WIFI_IF="lo0", CYBERSLATE_FAKE_IP="10.0.0.5"))
held_p = f"{s.home}/blankslate/held.json"
def held():
    try: return json.load(open(held_p))
    except (OSError, ValueError): return {}
def turns(): return [(t.get("role"), t.get("text", "")) for t in held().get("turns", [])]
def wait_for(fn, secs=10.0):
    t = time.time()
    while time.time() - t < secs:
        if fn(): return True
        time.sleep(0.2)
    return fn()
YES_X, YES_Y = 519, 812   # kit.Confirm's right button, the card in the lower half
def ask(text):
    s.tap(276, 962, 0.8); s.type(text); time.sleep(0.4)
    s.tap(595, 549, 0.5)   # Send, the keyboard up
try:
    check("Blank Slate opens, typed (no headset)", wait_for(lambda: s.logged("open blankslate")) and not s.logged("CRASH"))
    n0 = len(srv.requests)
    ask("What is a blank slate")
    check("a typed question is answered and kept", wait_for(lambda: ("assistant", "You said: What is a blank slate") in turns()), turns())
    rq = srv.requests[n0]["body"] if len(srv.requests) > n0 else {}
    system = (rq.get("messages") or [{}])[0].get("content", "")
    names = sorted(t["function"]["name"] for t in rq.get("tools", []))
    check("the model is told who it is and nothing of the owner", "You know nothing about them" in system and "Calendar" not in system and "notes" not in system.lower(), system[:300])
    check("its tools are the web's two and show, none of the Assistant's", names == ["show", "web_fetch", "web_search"], names)
    ask('use tool: show {"view": "x"}')   # (not a view: what matters here is that the call runs and its answer goes back)
    check("a tool the model calls runs in the app, and its result goes back to the model",
          wait_for(lambda: any(r == "assistant" and "The tool said: Nothing was shown" in x for r, x in turns())), turns()[-2:])
    s.tap(534, 45, 1.0)    # + : a fresh session; the card asks (in the lower half: the tap was in the upper)
    s.tap(YES_X, YES_Y, 1.5)   # Start fresh
    kept = glob.glob(f"{s.home}/blankslate/sessions/*.json")
    check("+ archives the session with its words, and the next starts empty",
          len(kept) == 1 and "What is a blank slate" in open(kept[0]).read() and not turns(), (kept, turns()))
    check("nothing crashed", not s.logged("CRASH") and "Traceback" not in open(f"{s.home}/logs/pyapp-blankslate.txt").read())
finally:
    s.close(); srv.stop(); shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
