#!/usr/bin/env python3
"""
tools/replay_coder.py REQ.json — a build of the Vibe code app played again: the model's side of a real build, word for
word, at the pace it went (the demo reel, 2026-12-05: Quotes, made on the Basic by Qwen4 35B-A3B on 2026-12-03).

Run in `rossini llm-stream`'s place (ROSSINI_LLM_STREAM_CMD), as tools/fake_coder.py is. REPLAY_BUILD is a kept build:
a folder with build.json (the build's state, its steps' times) and chat-1.jsonl (its conversation), as
docs/demo-reel/quotes-build. The Nth answer asked for is the conversation's Nth assistant message, printed as llm-stream's
events after the time the model took for it then (from the steps; REPLAY_SPEED: 2 is twice as fast). Its tool calls keep
their ids, so the tools run for real on the Mac (the files written, the check run and pictured) and the build goes as it
went, unless the SDK has changed under it.
"""
import json, os, sys, time


def say(e, v): sys.stdout.write(json.dumps({"e": e, "v": v}, separators=(",", ":")) + "\n"); sys.stdout.flush()


def turns(build):
    """the assistant messages of the conversation, each with the seconds the model took before it"""
    st = json.load(open(os.path.join(build, "build.json"), encoding="utf-8"))
    msgs = [json.loads(l) for l in open(os.path.join(build, "chat-1.jsonl"), encoding="utf-8") if l.strip()]
    steps = [s for s in st["steps"] if not (s["kind"] == "note" and s["text"].startswith("Asked"))]
    out, k, end = [], 0, st["started"]
    for m in msgs:
        if m.get("role") != "assistant": continue
        blocks = m["content"] if isinstance(m["content"], list) else [{"type": "text", "text": m["content"]}]
        calls = [b for b in blocks if b.get("type") == "tool_use"]
        times = []
        for b in blocks:   # what each block left in the steps: a text beside a call a "say"; a check two; a tool one
            want = (["say"] if calls else ["note"]) if b.get("type") == "text" else ["check", "check"] if b.get("name") == "check" else ["tool"]
            for kind in want:
                while k < len(steps) and steps[k]["kind"] != kind: k += 1
                if k < len(steps): times.append(steps[k]["t"]); k += 1
        start = times[0] if times else end
        out.append((m, max(0, start - end)))
        end = times[-1] if times else end
    return out, st


def main():
    req = json.load(open(sys.argv[1], encoding="utf-8"))
    n = sum(1 for m in req.get("messages", []) if m.get("role") == "assistant")
    ts, st = turns(os.environ["REPLAY_BUILD"])
    if n >= len(ts): say("text", "(the replay has no more answers)"); say("done", "end_turn"); return
    m, secs = ts[n]
    time.sleep(secs / float(os.environ.get("REPLAY_SPEED", "1")))
    content = m["content"] if isinstance(m["content"], list) else [{"type": "text", "text": m["content"]}]
    for b in content:
        if b.get("type") == "text": say("text", b["text"])
        elif b.get("type") == "tool_use": say("tool", {"id": b["id"], "name": b["name"], "input": b["input"]})
    say("usage", {"in": st["tokens_in"] // len(ts), "out": st["tokens_out"] // len(ts), "cached": 0, "context": 524288})
    say("message", {"role": "assistant", "content": content})
    say("done", "tool_use" if any(b.get("type") == "tool_use" for b in content) else "end_turn")


if __name__ == "__main__":
    main()
