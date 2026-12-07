#!/usr/bin/env python3
"""
tools/fake_llm.py — a stand-in model server for tests and for trying a chat on the Mac build with no network
(docs/proposal-agent-python.md phase 1). It speaks both APIs rossini's transport does (llm_stream.c), streamed:
  POST …/chat/completions   OpenAI's (llm.env's endpoint: ABVStudio, llama.cpp)
  POST …/messages           Anthropic's Messages (claude.env)
  GET  …/models             the endpoint's list
What it answers is decided by the last thing the user said:
  "use tool: NAME {json}"   it calls that tool with that input; given the result it answers "The tool said: RESULT"
  "think …"                 it thinks first (reasoning_content / a thinking block with a signature)
  "slow …"                  a word every 0.15 s, 40 of them (to stop it half-way)
  "fail …"                  HTTP 500 {"error": {"message": "the model fell over"}}
  anything else             "You said: …", a word at a time
Every request is kept: Server.requests (a list of {"path", "headers", "body"}), and LOG_DIR/req-N.json if given.

In a test:   import fake_llm; srv = fake_llm.start(); srv.port; srv.requests; srv.stop()
By hand:     python3 tools/fake_llm.py [PORT]     (prints the two lines for llm.env and claude.env)
"""
import hashlib, http.server, json, os, sys, threading, time

MODELS = [{"id": "default", "name": "Test Flash", "alias_of": "test-flash", "context": 64000, "thinking": {"efforts": ["none", "low", "high"], "default": "none"}},
          {"id": "test-plain", "name": "Test Plain", "context": 32000, "thinking": None}]


def last_user(body, claude):
    """(the last user text, the last tool result or None)"""
    text, result = "", None
    for m in body.get("messages", []):
        role, c = m.get("role"), m.get("content")
        if role == "tool": result = c if isinstance(c, str) else json.dumps(c)
        elif role == "user":
            result = None
            if isinstance(c, str): text = c
            else:
                for b in c:
                    if b.get("type") == "text": text = b.get("text", "")
                    elif b.get("type") == "tool_result":
                        r = b.get("content", "")
                        result = r if isinstance(r, str) else " ".join(x.get("text", "") for x in r)
    return text, result


def plan(body, claude):
    """What to answer: {"fail"} or {"think": str|None, "words": [...], "tool": (name, input)|None, "slow": bool}"""
    text, result = last_user(body, claude)
    if result is not None: return {"think": None, "words": ("The tool said: " + result).split(" "), "tool": None, "slow": False}
    if "fail" in text: return {"fail": True}
    if "use tool:" in text:
        rest = text.split("use tool:", 1)[1].strip()
        name, _, arg = rest.partition(" ")
        arg = arg.split("\n")[0].strip() or "{}"
        try: inp = json.loads(arg)
        except ValueError: inp = {}
        return {"think": None, "words": ["Let", "me", "look."], "tool": (name, inp), "slow": False}
    if "slow" in text: return {"think": None, "words": ["word%d" % i for i in range(40)], "tool": None, "slow": True}
    said = text.split("\n\n(Local time:")[0]
    return {"think": "They want an echo. I'll give one." if "think" in text else None, "words": ("You said: " + said).split(" "), "tool": None, "slow": False}


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a): pass

    def do_GET(self):
        if self.path.endswith("/models"): self.json(200, {"data": MODELS})
        else: self.json(404, {"error": {"message": "not here"}})

    def json(self, code, obj):
        out = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(out))); self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(out)

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(n)
        try: body = json.loads(raw)
        except ValueError: return self.json(400, {"error": {"message": "the body isn't JSON"}})
        srv = self.server.owner
        claude = self.path.endswith("/messages")
        rec = {"path": self.path, "headers": {k.lower(): v for k, v in self.headers.items()}, "body": body}
        srv.requests.append(rec)
        if srv.log_dir:
            with open(os.path.join(srv.log_dir, "req-%d.json" % len(srv.requests)), "w") as f: json.dump(rec, f, indent=1)
        if not claude and not self.path.endswith("/chat/completions"): return self.json(404, {"error": {"message": "not here"}})
        if not claude and srv.refuse and any(k in body for k in srv.refuse):   # (an endpoint that doesn't know a field)
            return self.json(400, {"error": {"message": "unknown field: " + ", ".join(k for k in srv.refuse if k in body)}})
        p = plan(body, claude)
        if p.get("fail"): return self.json(500, {"error": {"message": "the model fell over"}})
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream"); self.send_header("Connection", "close")
        self.end_headers()
        try: (self.claude if claude else self.openai)(body, p, len(raw) // 4)
        except (BrokenPipeError, ConnectionResetError): pass   # (stopped by the client)
        self.close_connection = True

    def send(self, obj, event=None):
        s = ("event: %s\n" % event if event else "") + "data: " + (obj if isinstance(obj, str) else json.dumps(obj)) + "\n\n"
        self.wfile.write(s.encode()); self.wfile.flush()

    def openai(self, body, p, ntok):
        def chunk(delta, fin=None): self.send({"choices": [{"index": 0, "delta": delta, "finish_reason": fin}]})
        if p["think"]:
            for w in p["think"].split(" "): chunk({"reasoning_content": w + " "})
        for i, w in enumerate(p["words"]):
            chunk({"content": w + ("" if i == len(p["words"]) - 1 else " ")})
            if p["slow"]: time.sleep(0.15)
        if p["tool"]:
            name, inp = p["tool"]
            arg = json.dumps(inp)
            chunk({"tool_calls": [{"index": 0, "id": "call_fake1", "type": "function", "function": {"name": name, "arguments": ""}}]})
            chunk({"tool_calls": [{"index": 0, "function": {"arguments": arg[:len(arg) // 2]}}]})
            chunk({"tool_calls": [{"index": 0, "function": {"arguments": arg[len(arg) // 2:]}}]})
        chunk({}, "tool_calls" if p["tool"] else "stop")
        if "stream_options" in body: self.send({"choices": [], "usage": {"prompt_tokens": ntok, "completion_tokens": len(p["words"])}})
        self.send("[DONE]")

    def claude(self, body, p, ntok):
        ev = lambda t, **k: self.send(dict(k, type=t), t)
        ev("message_start", message={"id": "msg_fake", "type": "message", "role": "assistant", "model": body.get("model"), "content": [],
                                     "usage": {"input_tokens": ntok - 100 if ntok > 100 else ntok, "cache_read_input_tokens": 100 if ntok > 100 else 0,
                                               "cache_creation_input_tokens": 0, "output_tokens": 1}})
        i = 0
        if p["think"]:
            show = (body.get("thinking") or {}).get("display") == "summarized"
            ev("content_block_start", index=i, content_block={"type": "thinking", "thinking": "", "signature": ""})
            if show:
                for w in p["think"].split(" "): ev("content_block_delta", index=i, delta={"type": "thinking_delta", "thinking": w + " "})
            # (the signature stands for everything before the block: the test sees it come back unchanged)
            sig = "sig-" + hashlib.sha256(json.dumps([body.get("system"), body.get("tools"), body.get("messages")], sort_keys=True).encode()).hexdigest()[:24]
            ev("content_block_delta", index=i, delta={"type": "signature_delta", "signature": sig})
            ev("content_block_stop", index=i)
            i += 1
        ev("content_block_start", index=i, content_block={"type": "text", "text": ""})
        for j, w in enumerate(p["words"]):
            ev("content_block_delta", index=i, delta={"type": "text_delta", "text": w + ("" if j == len(p["words"]) - 1 else " ")})
            if p["slow"]: time.sleep(0.15)
        ev("content_block_stop", index=i)
        if p["tool"]:
            i += 1
            name, inp = p["tool"]
            arg = json.dumps(inp)
            ev("content_block_start", index=i, content_block={"type": "tool_use", "id": "toolu_fake1", "name": name, "input": {}})
            ev("content_block_delta", index=i, delta={"type": "input_json_delta", "partial_json": arg[:len(arg) // 2]})
            ev("content_block_delta", index=i, delta={"type": "input_json_delta", "partial_json": arg[len(arg) // 2:]})
            ev("content_block_stop", index=i)
        ev("message_delta", delta={"stop_reason": "tool_use" if p["tool"] else "end_turn", "stop_sequence": None}, usage={"output_tokens": len(p["words"])})
        ev("message_stop")


class Server:
    def __init__(self, port=0, log_dir=None, refuse=()):
        self.requests, self.log_dir, self.refuse = [], log_dir, list(refuse)
        if log_dir: os.makedirs(log_dir, exist_ok=True)
        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler)
        self.httpd.daemon_threads = True
        self.httpd.owner = self
        self.port = self.httpd.server_port
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def env_lines(self):
        """(llm.env's text, claude.env's text) that point rossini at this server"""
        return ("LLM_URL=http://127.0.0.1:%d/v1\nAPI_KEY=fake-endpoint-key\n" % self.port,
                "ANTHROPIC_API_KEY=fake-claude-key\nANTHROPIC_URL=http://127.0.0.1:%d/v1/messages\n" % self.port)

    def stop(self): self.httpd.shutdown()


def start(port=0, log_dir=None, refuse=()): return Server(port, log_dir, refuse)


if __name__ == "__main__":
    s = start(int(sys.argv[1]) if len(sys.argv) > 1 else 8765)
    a, b = s.env_lines()
    print("llm.env:\n%s\nclaude.env:\n%s\n(a secrets folder with those two files: ROSSINI_SECRETS=DIR; Ctrl-C ends)" % (a, b))
    try:
        while True: time.sleep(3600)
    except KeyboardInterrupt: pass
