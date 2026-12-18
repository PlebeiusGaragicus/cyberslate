#!/usr/bin/env python3
"""
tests/agentkit-test.py — cyberslate/py/agentkit.py's Conversation and run_turn by themselves (an app made here that
keeps what it is asked and is answered by hand; no slate, no server), for the chat's file staying fit to send:
  an answer left with an open tool call (the app ended while a card waited, a deploy, the power) is closed before the
    next message, and a file already saved with one after it is closed in the request, not rewritten;
  Stop while one tool of a round has run and another waits: the one that ran keeps its result;
  a thinking block with no signature (an answer cut while it thought) is not sent back.
Usage: python3 -I tests/agentkit-test.py
"""
import json, os, shutil, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{ROOT}/py")
import agentkit
ok = []
def check(n, g, why=""):
    ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[:500]))
class App:
    def __init__(self): self.reqs, self.cb, self.cancelled = [], None, []
    def llm_turn(self, req, cb): self.reqs.append(json.loads(json.dumps(req))); self.cb = cb; return len(self.reqs)
    def cancel(self, job): self.cancelled.append(job)
def results(msgs): return {b["tool_use_id"]: b["content"] for m in msgs if isinstance(m["content"], list) for b in m["content"] if b.get("type") == "tool_result"}
def paired(msgs):
    """Every tool_use is answered in the very next message."""
    for k, m in enumerate(msgs):
        ids = [b["id"] for b in m["content"] if b.get("type") == "tool_use"] if isinstance(m["content"], list) else []
        if ids and (k + 1 >= len(msgs) or not set(ids) <= set(results(msgs[k + 1:k + 2]))): return False
    return True
tmp = tempfile.mkdtemp(prefix="agentkit-")
OPEN = [{"role": "user", "content": "add milk to my list"},
        {"role": "assistant", "content": [{"type": "tool_use", "id": "t1", "name": "add_todo", "input": {"title": "milk"}}]}]
def saved(name, lines):
    p = f"{tmp}/{name}.jsonl"
    open(p, "w").write("".join(json.dumps(l) + "\n" for l in lines))
    return p
try:
    conv = agentkit.Conversation(saved("a", OPEN))
    conv.user("never mind, what time is it?", when=False)
    app = App(); agentkit.run_turn(app, conv, tools={})
    sent = app.reqs[0]["messages"]
    check("an open tool call, then a new message: the call is closed before it, as not run", paired(sent) and results(sent).get("t1", "").startswith("Not run"), sent)
    check("…in one user message with the new words (roles still alternate)", [m["role"] for m in sent] == ["user", "assistant", "user"] and "what time" in json.dumps(sent[-1]), [m["role"] for m in sent])

    p = saved("b", OPEN + [{"role": "user", "content": "never mind"}])   # (a file from before: the open call already has a message after it)
    before = open(p).read()
    conv = agentkit.Conversation(p)
    sent = conv.request_messages()
    check("a saved chat with an open call in its middle: closed in the request", paired(sent) and results(sent).get("t1", "").startswith("Not run"), sent)
    check("…and its file is not rewritten", open(p).read() == before)

    conv = agentkit.Conversation(f"{tmp}/c.jsonl"); conv.user("add milk, and eggs", when=False)
    ran, waits = [], []
    def add(inp):
        if inp["title"] == "eggs": return agentkit.Later(lambda done: waits.append(done))
        ran.append(inp["title"]); return "Added: " + inp["title"]
    app = App(); t = agentkit.run_turn(app, conv, tools={"add": ({"description": "x", "input_schema": {"type": "object"}}, add)})
    app.cb("message", {"role": "assistant", "content": [{"type": "tool_use", "id": "t1", "name": "add", "input": {"title": "milk"}},
                                                         {"type": "tool_use", "id": "t2", "name": "add", "input": {"title": "eggs"}}]})
    app.cb("done", "tool_use")
    heard = []; t.on = lambda what, v: heard.append(what)
    t.stop()
    r = results(agentkit.Conversation(conv.path).messages)
    check("Stop while the second tool of a round waits: the first keeps its result, the second is not run",
          ran == ["milk"] and r.get("t1") == "Added: milk" and r.get("t2", "").startswith("Not run") and heard == ["stopped"] and not t.running, r)
    waits[0]("Added: eggs")
    check("…and its late answer changes nothing", results(agentkit.Conversation(conv.path).messages) == r and len(app.reqs) == 1)

    p = saved("d", [{"role": "user", "content": "hi"},
                    {"role": "assistant", "content": [{"type": "thinking", "thinking": "Let me", "signature": ""}], "stop": "cut"},
                    {"role": "user", "content": "again"},
                    {"role": "assistant", "content": [{"type": "thinking", "thinking": "Hm.", "signature": "SIG"}, {"type": "text", "text": "Hello."}]}])
    sent = agentkit.Conversation(p).request_messages()
    think = [b for m in sent if isinstance(m["content"], list) for b in m["content"] if b.get("type") == "thinking"]
    check("a thinking block with no signature is not sent back; a signed one is, as it was", think == [{"type": "thinking", "thinking": "Hm.", "signature": "SIG"}], think)
finally:
    shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
