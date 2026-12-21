#!/usr/bin/env python3
"""
tests/llmturn-test.py — a Python app's conversation with a model, on the Mac by taps: slate's app.llm_turn and
app.models, cyberslate/py/agentkit.py (Conversation, run_turn, Skills), pyapp.c's turns,
`cyberslate llm-stream` (llm_stream.c), against tests/fake_llm.py speaking both APIs. A small app made here (a button a
case) runs each case and writes what it heard; the server keeps what it was sent.
  the endpoint (OpenAI's API): an answer streamed, its tokens, the chat's file; the endpoint's key, never the app's;
    a tool asked for, run by the app, its result sent back (role "tool"), the answer after it;
    a field the endpoint refuses (return_progress) left out and asked again;
  Claude (the Messages API): thinking streamed, the answer; a second turn sends the first back unchanged (its thinking
    block and signature), the same system text; Claude's key; fallbacks, adaptive thinking, the effort;
    a tool: one user message with every result;
  Stop half-way: "stopped", what came is kept as the answer; an error: a sentence, the user's message given back;
  a skill ("/echo …"): its prompt sent, what was typed kept for the screen; the models list.
Usage: python3 -I tests/llmturn-test.py [BUILD_DIR/cyberslate-host]
"""
import json, os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_llm
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[:400]))
class Missing(dict):   # (an answer that never came: every look into it is empty, so its check fails instead of raising)
    def __getitem__(self, k): return Missing()
    def get(self, k, d=None): return Missing()
    def __eq__(self, o): return False
    def startswith(self, x): return False
    def endswith(self, x): return False
class L(list):
    def __getitem__(self, i):
        try: return list.__getitem__(self, i)
        except IndexError: return Missing()

APP = r'''
import json, os
import agentkit, kit, slate
from slate import *

CLAUDE = "claude-opus-5-5"
ADD = {"add": ({"description": "Add two numbers.", "input_schema": {"type": "object", "properties": {"a": {"type": "number"}, "b": {"type": "number"}},
                                                                      "required": ["a", "b"]}}, lambda i: str(i["a"] + i["b"])),
       "zeta": ({"description": "Never used.", "input_schema": {"type": "object", "properties": {}}}, lambda i: "z")}
SYSTEM = "You are the test's model."
# name, model, what the user says (a list: a turn each), tools, stop after this many text events (0: never)
CASES = [("plain", "", ["Hello there"], None, 0), ("tool", "", ['use tool: add {"a": 2, "b": 3}'], ADD, 0),
         ("claude", CLAUDE, ["think Hi", "And again"], None, 0), ("ctool", CLAUDE, ['use tool: add {"a": 20, "b": 22}'], ADD, 0),
         ("stop", "", ["slow please"], None, 3), ("fail", "", ["fail now"], None, 0), ("skill", "", ["/echo tides"], None, 0),
         ("private", CLAUDE, ["My memo's words"], None, 0), ("once", "", ["One question"], None, 0)]


class Home(Screen):
    name = "turntest"

    def draw(self, d):
        d.clear(WHITE)
        d.header("Turn test")
        for i, c in enumerate(CASES):
            y = 120 + i * 100
            d.round_frame(MARGIN, y, DW - 2 * MARGIN, 84, 20, 3, BLACK)
            d.text_box(BOLD, 12, MARGIN + 24, y + 22, 300, 40, LEFT, BLACK, c[0])
            d.text_box(SANS, 10, MARGIN + 330, y + 24, DW - 2 * MARGIN - 350, 40, LEFT, DARK, self.app.state.get(c[0], ""))
            d.hot(10 + i, MARGIN, y, DW - 2 * MARGIN, 84, 20)

    def event(self, e):
        if e.type == "tap" and e.hot == HOT_BACK: self.app.close()
        elif e.type == "tap" and 10 <= e.hot < 10 + len(CASES): self.app.case(*CASES[e.hot - 10])


class TurnTest(kit.App):
    id = "turntest"
    home = Home

    def setup(self):
        self.state = {}
        self.skills = agentkit.Skills(os.path.join(os.path.dirname(os.path.abspath(__file__)), "skills"))
        self.models(lambda ms: self.put("models", ms))

    def put(self, name, obj):
        os.makedirs(os.path.join(self.data, "out"), exist_ok=True)
        with open(os.path.join(self.data, "out", name + ".json.tmp"), "w") as f: json.dump(obj, f)
        os.replace(os.path.join(self.data, "out", name + ".json.tmp"), os.path.join(self.data, "out", name + ".json"))

    def case(self, name, model, says, tools, stop_at):
        if name == "once":   # (app.llm: one question, one answer, its stream file)
            sp = os.path.join(self.data, "once.txt")
            def got(ok, text):
                self.state[name] = "done"
                self.put(name, [["once", ok, text], ["stream", open(sp).read()]])
                self.redraw(RD_FAST)
            self.llm(SYSTEM, says[0], got, stream=sp)
            return
        conv = agentkit.Conversation(os.path.join(self.data, "c", name + ".jsonl"))
        heard, says, n = [], list(says), [0]
        def say():
            sent, skill = self.skills.expand(says.pop(0))
            conv.user(conv_text[0], sent=sent if skill else None)
            turn[0] = agentkit.run_turn(self, conv, model=model, system=SYSTEM, tools=tools, on=on, effort="high", private=name == "private")
        def on(what, v):
            heard.append([what, v])
            if what == "text":
                n[0] += 1
                if stop_at and n[0] == stop_at: turn[0].stop()
            if what in ("done", "err", "stopped"):
                if what == "err": heard.append(["given back", conv.pop_user()])
                if says and what == "done": conv_text[0] = says[0]; say(); return
                self.state[name] = what
                self.put(name, heard)
                self.redraw(RD_FAST)
        turn, conv_text = [None], [says[0]]
        self.state[name] = "…"
        say()
        self.redraw(RD_FAST)


app = TurnTest()
'''
SKILL = "---\nname: echo\nlabel: Echo\norder: 1\n---\nRepeat the subject below.\n"

tmp = tempfile.mkdtemp(prefix="turn-")
kd, sec, seed = f"{tmp}/kd", f"{tmp}/sec", f"{tmp}/seed"
os.makedirs(f"{kd}/pyapps/turntest/skills"); os.makedirs(sec)
import drive as _dr; _dr.make_cs_dir(kd, ROOT, skip=("pyapps",))
open(f"{kd}/pyapps/turntest/main.py", "w").write(APP)
open(f"{kd}/pyapps/turntest/app.json", "w").write('{"name": "Turn test", "what": "A model, asked", "net": 1}')
open(f"{kd}/pyapps/turntest/skills/echo.md", "w").write(SKILL)
shutil.copytree(f"{ROOT}/tools/shots-seed", seed)
open(f"{seed}/cache/models.txt", "w").write("claude-opus-5-5\tClaude Opus 5.5\t1000000\tlow,medium,high,xhigh,max\tmedium\n"
                                             "default\tdefault: Test Flash\t64000\tnone,low,high\tnone\ntest-plain\tTest Plain\t32000\t-\t\n")
srv = fake_llm.start(refuse=["return_progress"])
a, b = srv.env_lines()
open(f"{sec}/llm.env", "w").write(a); open(f"{sec}/claude.env", "w").write(b)
s = Slate("turntest", host=host, seed=seed, env=dict(CYBERSLATE_DIR=kd, CYBERSLATE_SECRETS=sec), wait=2.5)

def out(name, secs=12):
    p = f"{s.home}/turntest/out/{name}.json"
    for _ in range(int(secs * 10)):
        if os.path.exists(p): return json.load(open(p))
        time.sleep(0.1)
    return None
def run(i, name, secs=12):
    n0 = len(srv.requests)
    s.tap(379, 162 + i * 100, wait=0.3)
    return L(out(name, secs) or []), L(srv.requests[n0:])
def conv(name):
    try: return L(json.loads(l) for l in open(f"{s.home}/turntest/c/{name}.jsonl"))
    except OSError: return L()
def words(h, what="text"): return "".join(v for w, v in h if w == what)
def last(h): return h[-1] if h else [None, None]

check("the app opens", s.logged("pyapp turntest: first frame"), s.logtext()[-600:])
ms = out("models") or []
check("the models: the kept list, as dicts", [m["id"] for m in ms] == ["claude-opus-5-5", "default", "test-plain"] and ms[0]["provider"] == "claude"
      and ms[0]["efforts"] == ["low", "medium", "high", "xhigh", "max"] and ms[0]["default_effort"] == "medium" and ms[0]["context"] == 1000000
      and ms[1]["provider"] == "endpoint" and ms[2]["efforts"] == [], ms)

h, rq = run(0, "plain")
check("the endpoint: the answer streamed in pieces, then done", words(h).startswith("You said: Hello there") and sum(1 for w, _ in h if w == "text") >= 4
      and last(h) == ["done", "end_turn"], h)
check("…its tokens heard", any(w == "usage" and v["in"] > 0 and v["out"] > 0 and v["context"] == 64000 for w, v in h), h)
check("…a field it refuses (return_progress) left out and asked again", len(rq) == 2 and "return_progress" in rq[0]["body"] and "return_progress" not in rq[1]["body"],
      [list(r["body"]) for r in rq])
b = rq[-1]["body"]
check("…the request: the system text, the message with the time, the effort as the model takes it, the endpoint's key",
      b.get("messages", [{}])[0] == {"role": "system", "content": "You are the test's model."} and b["messages"][1]["content"].startswith("Hello there\n\n(Local time: ")
      and b.get("reasoning_effort") == "high" and b.get("model") == "default" and rq[-1]["headers"].get("authorization") == "Bearer fake-endpoint-key", b)
c = conv("plain")
check("…the chat's file: the user's message (what was typed kept apart), the answer", len(c) == 2 and c[0]["shown"] == "Hello there"
      and c[1]["role"] == "assistant" and c[1]["content"] == [{"type": "text", "text": words(h)}] and c[1].get("usage"), c)
check("…no key in the app's folder", not any("fake-" in open(os.path.join(dp, f), errors="replace").read()
                                              for dp, _, fs in os.walk(f"{s.home}/turntest") for f in fs))

h, rq = run(1, "tool")
kinds = [w for w, _ in h if w in ("tool", "tool_result", "round", "done")]
check("a tool: asked for, run by the app, a second round, the answer", kinds == ["tool", "tool_result", "round", "done"]
      and [v for w, v in h if w == "tool"][0] == {"id": "call_fake1", "name": "add", "input": {"a": 2, "b": 3}}
      and [v for w, v in h if w == "tool_result"][0]["text"] == "5" and words(h).endswith("The tool said: 5"), h)
b = rq[-1]["body"]
check("…sent back in the endpoint's shape: tool_calls, then role tool", [m["role"] for m in b["messages"]] == ["system", "user", "assistant", "tool"]
      and b["messages"][2]["tool_calls"][0]["function"] == {"name": "add", "arguments": '{"a": 2, "b": 3}'}
      and b["messages"][3] == {"role": "tool", "tool_call_id": "call_fake1", "content": "5"}, b["messages"])
check("…the refused field remembered: not tried again by the next requests", len(rq) == 2 and not any("return_progress" in r["body"] for r in rq), len(rq))
check("…the tools as functions, by name", [t["function"]["name"] for t in b.get("tools", [])] == ["add", "zeta"] and b["tools"][0]["type"] == "function"
      and b["tools"][0]["function"]["parameters"]["required"] == ["a", "b"], b.get("tools"))
c = conv("tool")
check("…the chat's file: four messages in the one shape", [m["role"] for m in c] == ["user", "assistant", "user", "assistant"]
      and c[1]["content"][-1] == {"type": "tool_use", "id": "call_fake1", "name": "add", "input": {"a": 2, "b": 3}}
      and c[2]["content"] == [{"type": "tool_result", "tool_use_id": "call_fake1", "content": "5"}], c)

h, rq = run(2, "claude")
check("Claude: its thinking streamed, then the answer; two turns", words(h, "think").startswith("They want an echo") and "You said: think Hi" in words(h)
      and words(h).endswith("You said: And again") and [w for w, _ in h if w == "done"] == ["done", "done"], h)
c = conv("claude")
b1, b2 = rq[0]["body"], rq[1]["body"]
check("…the first answer kept with its thinking block and signature", len(c) == 4 and c[1]["content"][0]["type"] == "thinking"
      and c[1]["content"][0]["signature"].startswith("sig-") and c[1]["content"][1] == {"type": "text", "text": "You said: think Hi"}, c)
check("…and sent back unchanged in the second turn, after the same system text", b2.get("messages", [None, None])[1] == {"role": "assistant", "content": c[1]["content"]}
      and b2["messages"][0] == b1["messages"][0] and b2["system"] == b1["system"] and len(b2["messages"]) == 3, b2.get("messages"))
check("…the request: adaptive thinking shown, the effort, a cache mark on the system text, fallbacks, Claude's key",
      b1.get("thinking") == {"type": "adaptive", "display": "summarized"} and b1.get("output_config") == {"effort": "high"} and b1.get("fallbacks") == "default"
      and b1["system"] == [{"type": "text", "text": "You are the test's model.", "cache_control": {"type": "ephemeral"}}] and b1.get("stream") is True
      and b1.get("max_tokens") == 32000 and rq[0]["headers"].get("x-api-key") == "fake-claude-key" and rq[0]["path"].endswith("/v1/messages"), b1)

h, rq = run(3, "ctool")
b = rq[-1]["body"]
check("Claude's tool: run, its result in one user message, the answer", len(rq) == 2 and words(h).endswith("The tool said: 42")
      and b["messages"][2] == {"role": "user", "content": [{"type": "tool_result", "tool_use_id": "toolu_fake1", "content": "42"}]}
      and b["messages"][1]["content"][-1] == {"type": "tool_use", "id": "toolu_fake1", "name": "add", "input": {"a": 20, "b": 22}}
      and [t["name"] for t in b["tools"]] == ["add", "zeta"] and rq[0]["body"]["tools"] == b["tools"], (h, b.get("messages")))

h, rq = run(4, "stop")
c = conv("stop")
check("Stop half-way: \"stopped\", what came kept as the answer, marked", last(h)[0] == "stopped" and 3 <= sum(1 for w, _ in h if w == "text") < 40
      and len(c) == 2 and c[1]["stop"] == "stopped" and c[1]["content"][0]["text"].startswith("word0 word1 word2"), (h[-3:], c))
check("…and the request's program gone", s.logged("turn ") and s.logged(": stopped"), s.logtext()[-300:])

h, rq = run(5, "fail")
check("an error: a sentence, the user's message given back, nothing kept", h[-2][0] == "err" and "the model fell over" in h[-2][1]
      and h[-1] == ["given back", "fail now"] and conv("fail") == [], (h, conv("fail")))

h, rq = run(6, "skill")
c = conv("skill")
sent = rq[-1]["body"]["messages"][1]["content"]
check("a skill: its prompt sent, what was typed kept for the screen", sent.startswith("Repeat the subject below.\n\n---\n\ntides") and c and c[0]["shown"] == "/echo tides"
      and last(h) == ["done", "end_turn"], (sent, c[:1]))
h, rq = run(7, "private")
check("private (a memo's brief): Claude asked for is refused, nothing sent anywhere", h[-2][0] == "err" and "Studio's own model only" in h[-2][1]
      and len(rq) == 0, (h, len(rq)))

h, rq = run(8, "once")
check("app.llm: one question on the same transport, its answer and its stream file",
      h[0] == ["once", True, "You said: One question"] and h[1] == ["stream", "You said: One question"]
      and rq[0]["body"]["messages"][-1] == {"role": "user", "content": "One question"} and rq[0]["body"]["messages"][0]["content"] == "You are the test's model.", (h, rq[0]["body"] if rq else None))
if not all(ok):
    print(s.logtext()[-1500:])
    try: print(open(f"{s.home}/logs/pyapp-turntest.txt").read()[-2500:])
    except OSError: pass
s.close()
srv.stop()
if all(ok): shutil.rmtree(tmp, ignore_errors=True)
else: print("left:", tmp)
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
