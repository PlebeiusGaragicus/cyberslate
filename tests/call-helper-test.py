#!/usr/bin/env python3
"""
tests/call-helper-test.py — the real `cyberslate-call-host` binary driven against `cyberslate-host llm-stream`
and local HTTP stand-ins for OpenAI, Claude, and TTS (never touching any external host):
  1. Studio (OpenAI) streamed turn: inline <think> and Markdown stripped before TTS/agent, `hist` emitted.
  2. Claude streamed turn: thinking signature preserved in history, `hist` emitted for Claude too.
  3. Tool round-trip with large (>10 KB) input and `result_file` (P6): full payload reaches the next LLM round.
  4. Long `say_file` (>10 KB, P6): full user text reaches the model without 8 KB truncation.
  5. Tool round cap (V9): an endless tool loop halts cleanly with `err Too many tool calls in one turn`.
  6. `end_call` (--end-tool): hangs up cleanly after speaking without forwarding `end_call` as an app tool.
  7. `--history` resume: OpenAI `tool_calls` + `tool` JSONL translates cleanly into neutral blocks.
  8. `reset`: clears history mid-call without closing the helper.
  9. Endpoint error: surfaces `err` and returns to `state listening`.
  13. `--prefill`: while a turn is said (a stand-in live transcriber, src/audio/host_audio_stubs.c) its words so far go to
      a Studio model for one token; the turn's own request begins with the same bytes. Not for one of Claude's.
Usage: python3 -I tests/call-helper-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server, json, os, queue, shutil, subprocess, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.abspath(f"{ROOT}/../.build/cyberslate/cyberslate-host")
call_bin = os.path.join(os.path.dirname(host), "cyberslate-call-host")
ok = []

def check(name, good, why=""):
    ok.append(bool(good))
    print(("ok   " if good else "FAIL ") + name + ("" if good else "   " + str(why)[:500]))

if not os.path.isfile(call_bin):
    sys.exit(f"FAIL missing {call_bin}")

CASE = {"llm": None}
SEEN, TTS_SEEN = [], []

class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def err(self, code, msg):
        b = json.dumps({"error": {"message": msg}}).encode()
        self.send_response(code); self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def sse(self):
        self.send_response(200); self.send_header("Content-Type", "text/event-stream")
        self.send_header("Connection", "close"); self.end_headers()
    def ev(self, o):
        self.wfile.write(("data: %s\n\n" % (o if isinstance(o, str) else json.dumps(o))).encode())
        self.wfile.flush()
    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n)
        if self.path == "/v1/audio/speech":
            req = json.loads(raw)
            TTS_SEEN.append(req.get("input", ""))
            # Return 10 ms of silent 24 kHz s16le PCM (480 bytes) so speak() completes promptly.
            pcm = b"\x00" * 480
            self.send_response(200); self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(pcm))); self.end_headers(); self.wfile.write(pcm)
            self.close_connection = True
            return
        body = json.loads(raw)
        SEEN.append((self.path, body))
        try:
            CASE["llm"](self, body, len(SEEN))
        except (BrokenPipeError, ConnectionResetError):
            pass
        self.close_connection = True

srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
port = srv.server_address[1]

tmp = tempfile.mkdtemp(prefix="call-helper-")
home, sec, run_dir = f"{tmp}/home", f"{tmp}/sec", f"{tmp}/run"
os.makedirs(f"{home}/cache"); os.makedirs(sec); os.makedirs(run_dir)
open(f"{sec}/llm.env", "w").write(f"LLM_URL=http://127.0.0.1:{port}/v1\nAPI_KEY=test-key-not-real\nMODEL=studio-m1\n")
open(f"{sec}/claude.env", "w").write(f"ANTHROPIC_API_KEY=test-key-not-real\nANTHROPIC_URL=http://127.0.0.1:{port}/v1/messages\n")
open(f"{sec}/voice.env", "w").write(
    f"API_KEY=test-key-not-real\n"
    f"VOICE_URL=http://127.0.0.1:{port}/v1/audio/speech\n"
    f"TRANSCRIBE_URL=http://127.0.0.1:{port}/v1/audio/transcriptions\n"
    f"TRANSCRIBE_WS_URL=ws://127.0.0.1:{port}/v1/audio/transcriptions/stream\n"
)
close_log = f"{tmp}/close.log"
env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=ROOT, CYBERSLATE_SECRETS=sec, CYBERSLATE_RUN_DIR=run_dir, CYBERSLATE_CALL_CLOSE_LOG=close_log)
env.pop("CYBERSLATE_LLM_STREAM_CMD", None)

class CallProc:
    def __init__(self, model="studio-m1", extra=(), more_env=None):
        cmd = [call_bin, model, "bm_george", "1.0", "--cyberslate", host, "--ptt", *extra]
        self.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                                  env=dict(env, **(more_env or {})), bufsize=1)
        self.q = queue.Queue()
        self.lines = []
        threading.Thread(target=self._read, daemon=True).start()
    def _read(self):
        for l in self.p.stdout:
            l = l.rstrip("\r\n")
            self.lines.append(l)
            self.q.put(l)
        self.q.put(None)
    def send(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
    def wait_for(self, pred, timeout=15.0):
        dl = time.time() + timeout
        got = []
        while time.time() < dl:
            try:
                l = self.q.get(timeout=max(0.05, dl - time.time()))
            except queue.Empty:
                break
            if l is None:
                return None, got
            got.append(l)
            if pred(l):
                return l, got
        return None, got
    def close(self):
        try:
            self.send("end")
            self.p.wait(timeout=8)
        except Exception:
            self.p.kill()
            self.p.wait()

def oa_say(h, text):
    h.sse()
    h.ev({"choices": [{"index": 0, "delta": {"content": text}, "finish_reason": None}]})
    h.ev({"choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}]})
    h.ev("[DONE]")

def claude_say(h, text, sig="SIG123"):
    h.sse()
    h.ev({"type": "message_start", "message": {"usage": {"input_tokens": 12}}})
    h.ev({"type": "content_block_start", "index": 0, "content_block": {"type": "thinking", "thinking": "", "signature": ""}})
    h.ev({"type": "content_block_delta", "index": 0, "delta": {"type": "thinking_delta", "thinking": "quiet thought"}})
    h.ev({"type": "content_block_delta", "index": 0, "delta": {"type": "signature_delta", "signature": sig}})
    h.ev({"type": "content_block_stop", "index": 0})
    h.ev({"type": "content_block_start", "index": 1, "content_block": {"type": "text", "text": ""}})
    h.ev({"type": "content_block_delta", "index": 1, "delta": {"type": "text_delta", "text": text}})
    h.ev({"type": "content_block_stop", "index": 1})
    h.ev({"type": "message_delta", "delta": {"stop_reason": "end_turn"}, "usage": {"output_tokens": 5}})
    h.ev({"type": "message_stop"})

try:
    # 1. Studio (OpenAI): <think> + Markdown stripped, hist emitted
    del SEEN[:], TTS_SEEN[:]
    CASE["llm"] = lambda h, b, n: oa_say(h, "<think>internal reasoning</think>Hello **world**! Second sentence.")
    c = CallProc("studio-m1")
    hit, _ = c.wait_for(lambda l: l == "state listening")
    check("starts and reaches state listening", hit is not None, c.lines)
    c.send("say Hi there")
    hit, got = c.wait_for(lambda l: l == "state listening")
    agents = [l[6:] for l in got if l.startswith("agent ")]
    hists = [json.loads(l[5:]) for l in got if l.startswith("hist ")]
    check("Studio turn strips <think> and Markdown before speaking",
          " ".join(agents) == "Hello world! Second sentence." and all("internal" not in a for a in agents), (agents, got))
    check("Studio turn emits user + assistant hist lines",
          [m["role"] for m in hists] == ["user", "assistant"] and "Hi there" in hists[0]["content"], hists)
    c.close()

    # 2. Claude: thinking signature preserved on turn 2, hist emitted for Claude too
    del SEEN[:], TTS_SEEN[:]
    CASE["llm"] = lambda h, b, n: claude_say(h, "First reply." if n == 1 else "Second reply.", sig=f"SIG{n}")
    c = CallProc("claude-sonnet-4-6")
    c.wait_for(lambda l: l == "state listening")
    c.send("say Turn one")
    _, got1 = c.wait_for(lambda l: l == "state listening")
    c.send("say Turn two")
    _, got2 = c.wait_for(lambda l: l == "state listening")
    hists1 = [json.loads(l[5:]) for l in got1 if l.startswith("hist ")]
    msg2 = SEEN[1][1]["messages"] if len(SEEN) >= 2 else []
    asst1 = msg2[1]["content"] if len(msg2) >= 2 else []
    check("Claude turn emits hist lines and returns to listening",
          [m["role"] for m in hists1] == ["user", "assistant"] and any(l == "agent First reply." for l in got1), (hists1, got1))
    check("Claude follow-up preserves thinking signature in neutral history",
          isinstance(asst1, list) and any(b.get("type") == "thinking" and b.get("signature") == "SIG1" for b in asst1), msg2)
    c.close()

    # 3 & 4. Tool round-trip with >10 KB result_file + >10 KB say_file (P6)
    del SEEN[:], TTS_SEEN[:]
    tools_f = f"{tmp}/tools.json"
    open(tools_f, "w").write(json.dumps([{"name": "lookup", "description": "Look up.", "input_schema": {"type": "object", "properties": {"q": {"type": "string"}}}}]))
    big_res = "RES_START " + ("x" * 11000) + " RES_TAIL_MARKER"
    big_say = "SAY_START " + ("y" * 11000) + " SAY_TAIL_MARKER"
    def tool_case(h, b, n):
        if n == 1:
            h.sse()
            h.ev({"choices": [{"index": 0, "delta": {"tool_calls": [{"index": 0, "id": "t1", "type": "function",
                 "function": {"name": "lookup", "arguments": json.dumps({"q": "Q" * 3000})}}]}, "finish_reason": None}]})
            h.ev({"choices": [{"index": 0, "delta": {}, "finish_reason": "tool_calls"}]})
            h.ev("[DONE]")
        else:
            oa_say(h, "Got the big result.")
    CASE["llm"] = tool_case
    c = CallProc("studio-m1", ["--tools", tools_f])
    c.wait_for(lambda l: l == "state listening")
    say_f = f"{tmp}/big_say.txt"
    open(say_f, "w").write(big_say)
    c.send(f"say_file {say_f}")
    tl, _ = c.wait_for(lambda l: l.startswith("tool "))
    check("large tool call (>3 KB input) emitted whole",
          tl is not None and tl.startswith("tool t1 lookup ") and ("Q" * 3000) in tl, tl)
    res_f = f"{tmp}/big_res.txt"
    open(res_f, "w").write(big_res)
    c.send(f"result_file t1 {res_f}")
    _, got = c.wait_for(lambda l: l == "state listening")
    req1_u = SEEN[0][1]["messages"][-1]["content"] if SEEN else ""
    req2_t = SEEN[1][1]["messages"][-1]["content"] if len(SEEN) >= 2 else ""
    check("P6: say_file >10 KB reaches model without truncation",
          "SAY_START" in req1_u and "SAY_TAIL_MARKER" in req1_u and not os.path.exists(say_f), len(req1_u))
    check("P6: result_file >10 KB reaches follow-up round without truncation",
          "RES_START" in req2_t and "RES_TAIL_MARKER" in req2_t and not os.path.exists(res_f) and any("Got the big result." in l for l in got), (len(req2_t), got))
    c.close()

    # 5. Tool round cap (V9): infinite tool loop halts at MAX_TOOL_ROUNDS (20)
    del SEEN[:]
    def loop_case(h, b, n):
        h.sse()
        h.ev({"choices": [{"index": 0, "delta": {"tool_calls": [{"index": 0, "id": f"loop_{n}", "type": "function",
             "function": {"name": "lookup", "arguments": "{}"}}]}, "finish_reason": None}]})
        h.ev({"choices": [{"index": 0, "delta": {}, "finish_reason": "tool_calls"}]})
        h.ev("[DONE]")
    CASE["llm"] = loop_case
    c = CallProc("studio-m1", ["--tools", tools_f])
    c.wait_for(lambda l: l == "state listening")
    c.send("say loop forever")
    hit_err = None
    dl = time.time() + 25.0
    while time.time() < dl:
        l, _ = c.wait_for(lambda s: s.startswith("tool ") or s.startswith("err "), timeout=10.0)
        if l is None: break
        if l.startswith("tool "):
            tid = l.split()[1]
            c.send(f"result {tid} ok")
        elif l.startswith("err "):
            hit_err = l
            break
    check("V9: endless tool loop stops at 20 rounds with error",
          hit_err is not None and "Too many tool calls" in hit_err and len(SEEN) == 20, (hit_err, len(SEEN)))
    c.close()

    # 6. end_call (--end-tool): hangs up cleanly and is not forwarded as an app tool
    del SEEN[:]
    def end_case(h, b, n):
        h.sse()
        h.ev({"choices": [{"index": 0, "delta": {"content": "Goodbye now."}, "finish_reason": None}]})
        h.ev({"choices": [{"index": 0, "delta": {"tool_calls": [{"index": 0, "id": "ec1", "type": "function",
             "function": {"name": "end_call", "arguments": "{}"}}]}, "finish_reason": None}]})
        h.ev({"choices": [{"index": 0, "delta": {}, "finish_reason": "tool_calls"}]})
        h.ev("[DONE]")
    CASE["llm"] = end_case
    c = CallProc("studio-m1", ["--end-tool"])
    c.wait_for(lambda l: l == "state listening")
    c.send("say bye")
    hit, got = c.wait_for(lambda l: l == "ended")
    check("end_call hangs up cleanly without exposing end_call to app",
          hit == "ended" and "hangup" in got and any("Goodbye now." in l for l in got) and not any(l.startswith("tool ") for l in got), got)
    c.p.wait(timeout=5)

    # 7. --history resume (OpenAI tool_calls + tool JSONL) + 8. reset
    del SEEN[:]
    hist_f = f"{tmp}/hist.jsonl"
    open(hist_f, "w").write("\n".join(json.dumps(m) for m in [
        {"role": "user", "content": "Check weather"},
        {"role": "assistant", "content": "Checking.", "tool_calls": [{"id": "c9", "type": "function", "function": {"name": "lookup", "arguments": "{\"q\":\"rain\"}"}}]},
        {"role": "tool", "tool_call_id": "c9", "content": "Sunny"},
        {"role": "assistant", "content": "It is sunny."},
    ]) + "\n")
    CASE["llm"] = lambda h, b, n: claude_say(h, "Resumed ok.")
    c = CallProc("claude-sonnet-4-6", ["--history", hist_f])
    c.wait_for(lambda l: l == "state listening")
    c.send("say And tomorrow?")
    c.wait_for(lambda l: l == "state listening")
    m0 = SEEN[0][1]["messages"] if SEEN else []
    check("--history translates OpenAI tool_calls/tool into neutral blocks for Claude",
          len(m0) == 5 and m0[1]["role"] == "assistant" and any(b.get("type") == "tool_use" and b.get("id") == "c9" for b in m0[1]["content"])
          and m0[2]["role"] == "user" and m0[2]["content"][0].get("type") == "tool_result" and m0[2]["content"][0].get("tool_use_id") == "c9", m0)
    c.send("reset")
    c.wait_for(lambda l: l == "note reset")
    c.send("say Fresh start")
    c.wait_for(lambda l: l == "state listening")
    m1 = SEEN[1][1]["messages"] if len(SEEN) >= 2 else []
    check("reset clears prior history for subsequent turns",
          len(m1) == 1 and "Fresh start" in m1[0]["content"], m1)

    # 9. Endpoint error returns to listening
    CASE["llm"] = lambda h, b, n: h.err(500, "model overloaded")
    c.send("say fail please")
    hit, got = c.wait_for(lambda l: l == "state listening")
    check("endpoint error emits err and returns to listening",
          hit == "state listening" and any(l.startswith("err ") and "model overloaded" in l for l in got), got)
    c.close()

    # 10. end vs end sent close reasons (plan-mic-session.md step 1)
    if os.path.exists(close_log):
        os.unlink(close_log)
    c = CallProc("studio-m1")
    c.wait_for(lambda l: l == "state listening")
    c.send("end")
    c.wait_for(lambda l: l == "ended")
    c.p.wait(timeout=5)
    c2 = CallProc("studio-m1")
    c2.wait_for(lambda l: l == "state listening")
    c2.send("end sent")
    c2.wait_for(lambda l: l == "ended")
    c2.p.wait(timeout=5)
    reasons = open(close_log).read().strip().splitlines() if os.path.exists(close_log) else []
    check("end vs end sent call sco_close vs sco_close_sent",
          reasons == ["ended", "sent"], reasons)

    # 11. `cut` during active LLM reply stops cleanly back to listening without hearing
    del SEEN[:]
    def slow_say(h, b, n):
        if n == 1:
            h.sse()
            h.ev({"choices": [{"index": 0, "delta": {"content": "Starting a very long reply. "}, "finish_reason": None}]})
            time.sleep(8.0)
            h.ev({"choices": [{"index": 0, "delta": {"content": "Should never finish."}, "finish_reason": "stop"}]})
            h.ev("[DONE]")
        else:
            oa_say(h, "Next turn works cleanly.")
    CASE["llm"] = slow_say
    c = CallProc("studio-m1")
    c.wait_for(lambda l: l == "state listening")
    c.send("say Tell me a long story")
    c.wait_for(lambda l: l.startswith("agent "))
    t0 = time.time()
    c.send("cut")
    hit, got = c.wait_for(lambda l: l == "state listening", timeout=5.0)
    dt_cut = time.time() - t0
    check("`cut` during reply emits cut + state listening promptly without entering hearing",
          hit == "state listening" and "cut" in got and "state hearing" not in got and dt_cut < 3.0, (dt_cut, got))
    c.send("say Follow up after cut")
    hit2, got2 = c.wait_for(lambda l: l == "state listening")
    check("follow-up turn after `cut` succeeds cleanly",
          hit2 == "state listening" and any("Next turn works cleanly." in l for l in got2), got2)
    c.close()

    # 12. `cut` during in-flight tool wait aborts immediately with balanced tool_result in history
    del SEEN[:]
    def slow_tool(h, b, n):
        if n == 1:
            h.sse()
            h.ev({"choices": [{"index": 0, "delta": {"tool_calls": [{"index": 0, "id": "t_cut", "type": "function",
                 "function": {"name": "lookup", "arguments": "{\"q\":\"slow\"}"}}]}, "finish_reason": None}]})
            h.ev({"choices": [{"index": 0, "delta": {}, "finish_reason": "tool_calls"}]})
            h.ev("[DONE]")
        else:
            oa_say(h, "Recovered after tool interrupt.")
    CASE["llm"] = slow_tool
    c = CallProc("studio-m1", ["--tools", tools_f])
    c.wait_for(lambda l: l == "state listening")
    c.send("say Run a slow tool")
    tl, _ = c.wait_for(lambda l: l.startswith("tool t_cut "))
    t0 = time.time()
    c.send("cut")
    hit, got = c.wait_for(lambda l: l == "state listening", timeout=5.0)
    dt_tcut = time.time() - t0
    c.send("say Ask something else")
    hit2, got2 = c.wait_for(lambda l: l == "state listening", timeout=10.0)
    req2_msgs = SEEN[1][1]["messages"] if len(SEEN) >= 2 else []
    tool_msgs = [m for m in req2_msgs if m.get("role") == "tool" and m.get("tool_call_id") == "t_cut"]
    check("`cut` during tool wait wakes immediately (<3 s) and closes tool_use with balanced tool_result",
          tl is not None and hit == "state listening" and dt_tcut < 3.0
          and len(tool_msgs) == 1 and "Interrupted" in tool_msgs[0].get("content", "")
          and any("Recovered after tool interrupt." in l for l in got2),
          (dt_tcut, tool_msgs, got2))
    c.close()

    # 13. --prefill: the words of a turn reach the model as they are said; the turn's request begins as the last of those did
    import math, struct
    WORDS = "It was low tide this morning and the herons were out on the flats by the old pier again"
    pcm = f"{tmp}/voice.pcm"
    open(pcm, "wb").write(b"".join(struct.pack("<h", int(8000 * math.sin(i * 0.17))) for i in range(16000 * 8)))
    said_env = {"CYBERSLATE_CALL_RX_PCM": pcm, "CYBERSLATE_CALL_STT_WORDS": WORDS}
    def ahead_llm(h, b, n):
        h.sse()
        one = b.get("max_tokens") == 1
        h.ev({"choices": [{"index": 0, "delta": {"content": "x" if one else "Herons like low water."}, "finish_reason": "length" if one else "stop"}]})
        h.ev({"choices": [], "usage": {"prompt_tokens": 400, "completion_tokens": 1, "prompt_tokens_details": {"cached_tokens": 380}}})
        h.ev("[DONE]")
    def a_turn(model, extra):
        del SEEN[:]
        CASE["llm"] = (lambda h, b, n: claude_say(h, "Herons like low water.")) if model.startswith("claude") else ahead_llm
        c = CallProc(model, extra, more_env=said_env)
        c.wait_for(lambda l: l == "state listening")
        c.send("talk")
        c.wait_for(lambda l: l.startswith("partial ") and "herons" in l, timeout=12.0)
        time.sleep(1.0)
        c.send("pause")
        c.wait_for(lambda l: l.startswith("heard"), timeout=8.0)
        c.send("send")
        c.wait_for(lambda l: l == "state listening", timeout=12.0)
        c.close()
        return [b for _, b in SEEN if b.get("max_tokens") == 1], [b for _, b in SEEN if b.get("max_tokens") != 1], c.lines
    ahead, turn, lines = a_turn("studio-m1", ["--prefill"])
    draft = ahead[-1]["messages"][-1]["content"] if ahead else None
    said = turn[0]["messages"][-1]["content"] if turn else ""
    check("--prefill: the words so far go to the model while the turn is said, more than once, and are said in the log",
          len(ahead) >= 2 and len(turn) == 1 and len(ahead[0]["messages"][-1]["content"]) < len(draft)
          and any(l.startswith("note read ahead: ") and "20 of 400 tokens new" in l for l in lines), ([a["messages"][-1] for a in ahead], lines[-12:]))
    check("--prefill: the turn's own request begins with what was last read ahead (the same instructions, then those words)",
          bool(draft) and said.startswith(draft) and WORDS in said and ahead[-1]["messages"][:-1] == turn[0]["messages"][:-1]
          and turn[0]["messages"][-1]["role"] == "user", (draft, said))
    ahead, turn, lines = a_turn("studio-m1", [])
    check("without --prefill nothing is read ahead", not ahead and len(turn) == 1, lines[-8:])
    ahead, turn, lines = a_turn("claude-sonnet-4-6", ["--prefill"])
    check("--prefill with one of Claude's models: nothing is read ahead", not ahead and len(turn) == 1, lines[-8:])

finally:
    srv.shutdown()
    shutil.rmtree(tmp, ignore_errors=True)

print(f"call-helper-test: {'ok' if all(ok) else 'FAILED'} ({sum(ok)}/{len(ok)})")
sys.exit(0 if all(ok) else 1)
