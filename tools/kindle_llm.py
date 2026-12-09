"""
tools/kindle_llm.py — a request to a model from the Mac, sent by the Kindle with its own keys (tools/llm-via-kindle.sh:
no key leaves it), for the tools that try the slate's models from here (academy-book.py, academy-judge.py).
"""
import json, os, subprocess, tempfile, time

TOOLS = os.path.dirname(os.path.abspath(__file__))


def turn(model: str, system: str, messages: list, max_tokens: int, effort: str = "", think: bool = True) -> dict:
    """One request: {"text", "message", "usage", "done" or "err", "s"} (bookmaker's Answer). MODEL "default": the
    Studio's; EFFORT "": the model's own."""
    req = {"model": "" if model == "default" else model, "system": system, "messages": messages, "think": think, "cache": True,
           "max_tokens": max_tokens}
    if effort: req["effort"] = effort
    with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False, encoding="utf-8") as f:
        json.dump(req, f, ensure_ascii=False)
        path = f.name
    t0, r = time.time(), {"text": ""}
    try: p = subprocess.run([os.path.join(TOOLS, "llm-via-kindle.sh"), path], capture_output=True, text=True, timeout=5400)
    except subprocess.TimeoutExpired: p = None
    finally: os.unlink(path)
    for line in (p.stdout if p else "").splitlines():
        try: e = json.loads(line)
        except ValueError: continue
        w, v = e.get("e"), e.get("v")
        if w == "text": r["text"] += v or ""
        elif w in ("message", "usage", "done", "err"): r[w] = v
    if "done" not in r and "err" not in r:
        r["err"] = "no answer (%s)" % ("timed out" if p is None else "exit %d: %s" % (p.returncode, p.stderr.strip()[-300:]))
    r["s"] = round(time.time() - t0, 1)
    return r


def ask(model: str, system: str, messages: list, max_tokens: int, effort: str = "", tries: int = 3, say=print, label: str = "") -> dict:
    """turn(), tried again after a failure (the Studio's 404/502 now and then: NOTES 2026-12-08)."""
    for k in range(tries):
        r = turn(model, system, messages, max_tokens, effort)
        if "err" not in r and r.get("message"): return r
        say("  %s: request failed (%s); %s" % (label, r.get("err") or r.get("done"), "again" if k + 1 < tries else "giving up"))
        time.sleep(15)
    return r
