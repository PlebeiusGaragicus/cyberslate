#!/usr/bin/env python3
"""
tests/llmstream-test.py — `cyberslate llm-stream` (src/runtime/llm_stream.c) run as a program against a server made
here, for what a well-behaved stand-in never does:
  a 400 that is the request's own (a prompt past the context): told as it is, no optional field recorded as refused;
  an endpoint that refuses one optional field without naming it: found by leaving each out in turn, that one alone
    kept (cache/llm-refused.txt), the others sent again next time;
  Claude's connection ending while it thinks: no thinking block without its signature in the message;
  tool calls whose deltas carry no index: each call kept;
  an app granted the Studio's models only (`local`): Claude refused after the request is parsed.
Usage: python3 -I tests/llmstream-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server, json, os, shutil, subprocess, sys, tempfile, threading
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/../.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[:500]))

CASE, SEEN = {"f": None}, []
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self): self.err(404, "not here")
    def err(self, code, msg):
        b = json.dumps({"error": {"message": msg}}).encode()
        self.send_response(code); self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def sse(self):
        self.send_response(200); self.send_header("Content-Type", "text/event-stream"); self.send_header("Connection", "close"); self.end_headers()
    def ev(self, o):
        self.wfile.write(("data: %s\n\n" % (o if isinstance(o, str) else json.dumps(o))).encode()); self.wfile.flush()
    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length") or 0)))
        SEEN.append(body)
        try: CASE["f"](self, body, len(SEEN))
        except (BrokenPipeError, ConnectionResetError): pass
        self.close_connection = True
srv = http.server.HTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
port = srv.server_address[1]

tmp = tempfile.mkdtemp(prefix="llmstream-")
home, sec = f"{tmp}/home", f"{tmp}/sec"
os.makedirs(f"{home}/cache"); os.makedirs(f"{home}/chats"); os.makedirs(sec)
open(f"{sec}/llm.env", "w").write(f"LLM_URL=http://127.0.0.1:{port}/v1\nAPI_KEY=test\nMODEL=m1\n")
open(f"{sec}/claude.env", "w").write(f"ANTHROPIC_API_KEY=test\nANTHROPIC_URL=http://127.0.0.1:{port}/v1/messages\n")
env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=ROOT, CYBERSLATE_SECRETS=sec, VOICE_URL="http://127.0.0.1:9/x")
refused = f"{home}/cache/llm-refused.txt"

def stream(req, case, *more):
    """llm-stream on REQ against CASE: (exit status, its events, the requests the server saw)."""
    CASE["f"] = case; del SEEN[:]
    open(f"{home}/req.json", "w").write(json.dumps(req))
    r = subprocess.run([host, "llm-stream", f"{home}/req.json", *more], env=env, capture_output=True, text=True, timeout=60)
    evs = [json.loads(l) for l in r.stdout.split("\n") if l.startswith("{")]
    return r.returncode, evs, list(SEEN)
def fields(b): return [k for k in ("return_progress", "reasoning_effort", "stream_options") if k in b]
def say(h, text="Fine."):
    h.sse()
    h.ev({"choices": [{"index": 0, "delta": {"content": text}, "finish_reason": None}]})
    h.ev({"choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}]}); h.ev("[DONE]")
ASK = {"model": "", "system": "s", "messages": [{"role": "user", "content": "hi"}], "effort": "high"}

try:
    # ---- a 400 of the request's own ----
    rc, evs, seen = stream(ASK, lambda h, b, n: h.err(400, "the request exceeds the available context size (131072 tokens)"))
    check("a 400 that names no field: told as the endpoint said it", rc == 1 and evs and evs[-1]["e"] == "err" and "context size" in evs[-1]["v"], evs)
    check("…and no optional field is kept as refused", not os.path.exists(refused), open(refused).read() if os.path.exists(refused) else "")

    # ---- one field refused, not named ----
    def no_effort(h, b, n): h.err(400, "bad request") if "reasoning_effort" in b else say(h)
    rc, evs, seen = stream(ASK, no_effort)
    kept = open(refused).read() if os.path.exists(refused) else ""
    check("a field refused without being named: found by leaving each out in turn, the request answers",
          rc == 0 and any(e["e"] == "text" for e in evs) and [fields(b) for b in seen] == [["return_progress", "reasoning_effort", "stream_options"], ["reasoning_effort", "stream_options"], ["stream_options"]],
          [fields(b) for b in seen])
    check("…only that field is kept as refused", kept.strip().split("\n") == [f"http://127.0.0.1:{port}/v1/chat/completions\treasoning_effort"], kept)
    rc, evs, seen = stream(ASK, no_effort)
    check("…and the next request sends the others again, in one go", rc == 0 and [fields(b) for b in seen] == [["return_progress", "stream_options"]], [fields(b) for b in seen])
    os.unlink(refused)

    # ---- a field refused by name ----
    rc, evs, seen = stream(ASK, lambda h, b, n: h.err(400, "unknown field: return_progress") if "return_progress" in b else say(h))
    check("a field refused by name: left out, kept, asked once more", rc == 0 and len(seen) == 2 and open(refused).read().strip().endswith("\treturn_progress"), [fields(b) for b in seen])
    os.unlink(refused)

    # ---- Claude: cut while it thinks ----
    def cut_thinking(h, b, n):
        h.sse()
        h.ev({"type": "message_start", "message": {"usage": {"input_tokens": 10}}})
        h.ev({"type": "content_block_start", "index": 0, "content_block": {"type": "thinking", "thinking": "", "signature": ""}})
        h.ev({"type": "content_block_delta", "index": 0, "delta": {"type": "thinking_delta", "thinking": "Let me think about"}})
    rc, evs, seen = stream({"model": "claude-opus-5-5", "system": "s", "messages": [{"role": "user", "content": "hi"}]}, cut_thinking)
    msg = next((e["v"] for e in evs if e["e"] == "message"), None)
    check("Claude cut while it thought: the message holds no thinking block without a signature",
          rc == 0 and msg is not None and not [k for k in msg["content"] if k.get("type") == "thinking"] and evs[-1] == {"e": "done", "v": "cut"}, evs)
    def whole_thinking(h, b, n):
        h.sse()
        h.ev({"type": "content_block_start", "index": 0, "content_block": {"type": "thinking", "thinking": "", "signature": ""}})
        h.ev({"type": "content_block_delta", "index": 0, "delta": {"type": "thinking_delta", "thinking": "Hm."}})
        h.ev({"type": "content_block_delta", "index": 0, "delta": {"type": "signature_delta", "signature": "SIG"}})
        h.ev({"type": "content_block_stop", "index": 0})
        h.ev({"type": "content_block_start", "index": 1, "content_block": {"type": "text", "text": ""}})
        h.ev({"type": "content_block_delta", "index": 1, "delta": {"type": "text_delta", "text": "Hello."}})
        h.ev({"type": "content_block_stop", "index": 1})
        h.ev({"type": "message_delta", "delta": {"stop_reason": "end_turn"}, "usage": {"output_tokens": 3}}); h.ev({"type": "message_stop"})
    rc, evs, seen = stream({"model": "claude-opus-5-5", "system": "s", "messages": [{"role": "user", "content": "hi"}]}, whole_thinking)
    msg = next((e["v"] for e in evs if e["e"] == "message"), {"content": []})
    check("…a whole one is kept with its signature", msg["content"][:1] == [{"type": "thinking", "thinking": "Hm.", "signature": "SIG"}], msg)

    # ---- tool calls with no index ----
    def no_index(h, b, n):
        h.sse()
        h.ev({"choices": [{"index": 0, "delta": {"tool_calls": [{"id": "a1", "type": "function", "function": {"name": "add", "arguments": "{\"a\":"}}]}}]})
        h.ev({"choices": [{"index": 0, "delta": {"tool_calls": [{"function": {"arguments": "1}"}}]}}]})
        h.ev({"choices": [{"index": 0, "delta": {"tool_calls": [{"id": "b2", "type": "function", "function": {"name": "add", "arguments": "{\"a\":2}"}}]}}]})
        h.ev({"choices": [{"index": 0, "delta": {}, "finish_reason": "tool_calls"}]}); h.ev("[DONE]")
    TOOL = [{"name": "add", "description": "x", "input_schema": {"type": "object", "properties": {"a": {"type": "number"}}}}]
    rc, evs, seen = stream(dict(ASK, tools=TOOL), no_index)
    calls = [e["v"] for e in evs if e["e"] == "tool"]
    check("tool calls sent with no index: both kept, each with its own arguments",
          rc == 0 and calls == [{"id": "a1", "name": "add", "input": {"a": 1}}, {"id": "b2", "name": "add", "input": {"a": 2}}] and evs[-1] == {"e": "done", "v": "tool_use"}, calls)

    # ---- OpenAI tool call cut mid-arguments: dropped instead of emitted with {} ----
    def cut_oa_tool(h, b, n):
        h.sse()
        h.ev({"choices": [{"index": 0, "delta": {"content": "Checking."}, "finish_reason": None}]})
        h.ev({"choices": [{"index": 0, "delta": {"tool_calls": [{"index": 0, "id": "c1", "type": "function", "function": {"name": "add", "arguments": "{\"a\":"}}]}}]})
    rc, evs, seen = stream(dict(ASK, tools=TOOL), cut_oa_tool)
    check("OpenAI tool call cut mid-arguments: not emitted as empty call",
          rc == 0 and not [e for e in evs if e["e"] == "tool"] and evs[-1] == {"e": "done", "v": "cut"}, evs)

    # ---- the Studio's models only ----
    rc, evs, seen = stream({"system": "x" * 6000, "messages": [{"role": "user", "content": "hi"}], "model": "claude-opus-5-5"}, whole_thinking, home, "local")
    check("`local`: Claude is refused whatever the request's shape, and nothing is sent", rc == 1 and not seen and "local Studio only" in evs[-1]["v"], evs)

finally:
    srv.shutdown()
    shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
