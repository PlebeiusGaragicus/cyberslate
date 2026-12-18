"""
history.py — the Assistant's one conversation, in the two shapes its two ways of talking need.

What the model has been told and has answered is kept once, in `llm_hist` (held.json): the call helper's shape
(chat completions': {"role": "user"|"assistant"|"tool", "content", "tool_calls", "tool_call_id"}), because a call
reports each message so (`hist` events) and takes them back so (app.call(history=)). A typed turn runs on agentkit,
whose Conversation is in the neutral shape ({"role": "user"|"assistant", "content": text or blocks}): to_neutral()
makes that from the kept messages before a typed turn, from_neutral() turns what the turn added back. So a chat that
goes from voice to typing and back is one conversation to the model, tool calls and their results included.
"""
from __future__ import annotations

import json
from typing import Any


def to_neutral(hist: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """The kept messages as agentkit's: an assistant's tool_calls as tool_use blocks, the `tool` messages after it as
    one user message of tool_result blocks. What doesn't fit (a result with no call before it) is left out."""
    out: list[dict[str, Any]] = []
    for m in hist:
        role, text = m.get("role"), m.get("content")
        text = text if isinstance(text, str) else ""
        if role == "user":
            if text: out.append({"role": "user", "content": text})
        elif role == "assistant":
            blocks: list[dict[str, Any]] = [{"type": "text", "text": text}] if text else []
            for c in m.get("tool_calls") or []:
                fn = c.get("function") or {}
                try: inp = json.loads(fn.get("arguments") or "{}")
                except ValueError: inp = {}
                blocks.append({"type": "tool_use", "id": str(c.get("id", "")), "name": str(fn.get("name", "")), "input": inp if isinstance(inp, dict) else {}})
            if blocks: out.append({"role": "assistant", "content": blocks if len(blocks) > 1 or blocks[0]["type"] != "text" else text})
        elif role == "tool":
            res = {"type": "tool_result", "tool_use_id": str(m.get("tool_call_id", "")), "content": text}
            asked = out and out[-1]["role"] == "assistant" and isinstance(out[-1]["content"], list) and any(b.get("type") == "tool_use" for b in out[-1]["content"])
            more = out and out[-1]["role"] == "user" and isinstance(out[-1]["content"], list) and all(b.get("type") == "tool_result" for b in out[-1]["content"])
            if more: out[-1]["content"].append(res)
            elif asked: out.append({"role": "user", "content": [res]})
    while out and out[0]["role"] != "user": out.pop(0)
    return out


def from_neutral(msgs: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """agentkit's messages as the kept ones (the other way round)."""
    out: list[dict[str, Any]] = []
    for m in msgs:
        c = m.get("content")
        if isinstance(c, str):
            if c: out.append({"role": m.get("role", "user"), "content": c})
            continue
        if not isinstance(c, list): continue
        text = "\n\n".join(b.get("text", "") for b in c if isinstance(b, dict) and b.get("type") == "text" and b.get("text"))
        if m.get("role") == "assistant":
            calls = [{"id": b.get("id", ""), "type": "function", "function": {"name": b.get("name", ""), "arguments": json.dumps(b.get("input") or {}, ensure_ascii=False)}}
                     for b in c if isinstance(b, dict) and b.get("type") == "tool_use"]
            if calls: out.append({"role": "assistant", "content": text, "tool_calls": calls})
            elif text: out.append({"role": "assistant", "content": text})
        else:
            for b in c:
                if isinstance(b, dict) and b.get("type") == "tool_result":
                    r = b.get("content")
                    r = r if isinstance(r, str) else " ".join(x.get("text", "") for x in r if isinstance(x, dict)) if isinstance(r, list) else ""
                    out.append({"role": "tool", "tool_call_id": b.get("tool_use_id", ""), "content": r})
            if text: out.append({"role": "user", "content": text})
    return out
