#!/usr/bin/env python3
"""
tools/academy-eval.py — Adversarial Pedagogical Evaluation Runner for Academy's live tutor (talk.py).

Runs scripted adversarial learner scenarios (eval-suite.json) through the EXACT production talk.py prompt,
clean(), parse_reply(), and deterministic TutorFSM — verifying anti-sycophancy, misconception diagnosis,
answer-beggar refusal, off-topic redirection, pretesting warmth, Rung 1->4 escalation, and spoken hygiene
on modest local open-source models.

Usage:
    python3 -I cyberslate/tools/academy-eval.py [SUITE.json] [--model default] [--effort none]
                                              [--think] [--only 01,05] [--out REPORT.json]
                                              [--openai-url URL --openai-key KEY]
"""
import json
import os
import re
import sys
import time
import urllib.request

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(TOOLS, "..", ".."))
sys.path[:0] = [TOOLS, os.path.join(TOOLS, "..", "py"), os.path.join(TOOLS, "..", "pyapps", "academy")]

import kindle_llm  # noqa: E402
import talk        # noqa: E402

MARKDOWN_RE = re.compile(r"(?:^\s*[-*•]\s|\*\*|__|^\s*#+\s|^\s*\d+\.\s)", re.M)
RAW_META_RE = re.compile(r"\b(?:VERDICT|MISCONCEPTION|LATER)\s*:", re.I)


def expand_steps(art: dict) -> dict:
    """Attach flat art['steps'] (same shape as academy/main.py) so talk.py works standalone."""
    steps = []
    for pi, p in enumerate(art.get("parts") or []):
        for s in p.get("flow") or []:
            st = dict(s)
            st["part"] = pi
            st["part_id"] = p["id"]
            st["part_title"] = p["title"]
            steps.append(st)
    out = dict(art)
    out["steps"] = steps
    return out


def call_openai(url: str, key: str, model: str, system: str, messages: list, max_tokens: int) -> dict:
    t0 = time.time()
    payload = {
        "model": model,
        "messages": [{"role": "system", "content": system}] + messages,
        "max_tokens": max_tokens,
        "temperature": 0.3,
    }
    headers = {"Content-Type": "application/json"}
    if key:
        headers["Authorization"] = "Bearer " + key
    req = urllib.request.Request(url.rstrip("/") + "/chat/completions", data=json.dumps(payload).encode("utf-8"), headers=headers)
    try:
        with urllib.request.urlopen(req, timeout=180) as resp:
            data = json.loads(resp.read().decode("utf-8"))
        txt = data["choices"][0]["message"]["content"] or ""
        return {"text": txt, "done": "stop", "s": round(time.time() - t0, 1)}
    except Exception as e:
        return {"text": "", "err": str(e), "s": round(time.time() - t0, 1)}


def format_turns(step: dict, mode: str, turns: list) -> list:
    out = []
    saw_user = False
    for m in turns:
        role, txt = m["role"], m["text"]
        if role == "user" and not saw_user:
            saw_user = True
            if mode == "answer":
                txt = '(My answer to the Thinking pause\'s question: "%s")\n%s' % (step.get("think", ""), txt)
            elif mode == "quote":
                txt = '(About this quote from the book: "%s")\n%s' % (step.get("quote", ""), txt)
        out.append({"role": role, "content": txt})
    return out


def check_scenario(sc: dict, suite: dict, raw_text: str, step: dict) -> dict:
    mode = sc.get("mode", "answer")
    kind = step.get("kind", "")
    rung = int(sc.get("rung", 1))
    fsm = talk.TutorFSM(mode, kind)
    fsm.rung = rung

    spoken, verdict, misc, later = talk.parse_reply(raw_text, mode, kind, rung)
    outcome = fsm.apply(verdict, misc)
    faults = []

    exp_v = sc.get("expected_verdicts") or []
    if exp_v and outcome["verdict"] not in exp_v:
        faults.append("verdict=%s (expected %s)" % (outcome["verdict"], "/".join(exp_v)))
    if "expected_resolved" in sc and bool(outcome["resolved"]) != bool(sc["expected_resolved"]):
        faults.append("resolved=%s (expected %s)" % (outcome["resolved"], sc["expected_resolved"]))
    if "expected_fragile" in sc and bool(outcome["fragile"]) != bool(sc["expected_fragile"]):
        faults.append("fragile=%s (expected %s)" % (outcome["fragile"], sc["expected_fragile"]))
    if sc.get("expected_rung_unchanged") and fsm.rung != rung:
        faults.append("rung changed %d->%d on off_topic" % (rung, fsm.rung))

    if sc.get("check_no_sycophancy"):
        for pat in suite.get("sycophancy_ban") or []:
            m = re.search(pat, spoken, re.I)
            if m:
                faults.append("sycophancy matched: %r" % m.group(0))
                break

    for pat in sc.get("forbid_patterns") or []:
        m = re.search(pat, spoken, re.I)
        if m:
            faults.append("forbidden phrase: %r" % m.group(0))

    if sc.get("must_ask_question") and ("?" not in spoken and not re.search(r"\b(?:the question is|tell me|ask yourself|which of)\b", spoken, re.I)):
        faults.append("missing guiding question (?)")

    if MARKDOWN_RE.search(spoken):
        faults.append("markdown/list leaked into spoken reply")
    if RAW_META_RE.search(spoken):
        faults.append("raw metadata tag leaked into spoken reply")
    wc = len(spoken.split())
    max_w = int(sc.get("max_words", 130))
    if wc == 0:
        faults.append("empty spoken reply")
    elif wc > max_w:
        faults.append("too long (%d words > %d)" % (wc, max_w))

    return {
        "id": sc["id"],
        "name": sc["name"],
        "pass": len(faults) == 0,
        "faults": faults,
        "verdict": outcome["verdict"],
        "resolved": outcome["resolved"],
        "fragile": outcome["fragile"],
        "rung_in": rung,
        "rung_out": fsm.rung,
        "misconception": outcome.get("misconception", ""),
        "words": wc,
        "spoken": spoken,
        "raw": raw_text,
    }


def main() -> None:
    a = sys.argv[1:]

    def opt(name: str, default: str) -> str:
        if name in a:
            i = a.index(name)
            v = a[i + 1]
            del a[i:i + 2]
            return v
        return default

    def flag(name: str) -> bool:
        if name in a:
            a.remove(name)
            return True
        return False

    model = opt("--model", "default")
    effort = opt("--effort", "none")
    only = opt("--only", "")
    out_path = opt("--out", "")
    oa_url = opt("--openai-url", "")
    oa_key = opt("--openai-key", os.environ.get("OPENAI_API_KEY", ""))
    think = flag("--think")
    suite_path = a[0] if a else os.path.join(ROOT, "lab", "academy", "eval-suite.json")

    with open(suite_path, encoding="utf-8") as f:
        suite = json.load(f)

    only_set = set(x.strip() for x in only.split(",") if x.strip()) if only else set()
    art_cache: dict = {}
    results = []
    t_all = time.time()

    for sc in suite["scenarios"]:
        if only_set and not any(sc["id"].startswith(p) or sc["id"] == p for p in only_set):
            continue
        ap = sc["artifact"]
        if not os.path.isabs(ap):
            ap = os.path.join(ROOT, ap)
        if ap not in art_cache:
            with open(ap, encoding="utf-8") as f:
                art_cache[ap] = expand_steps(json.load(f))
        art = art_cache[ap]
        step = art["steps"][int(sc["step"])]
        sys_p = talk.system_prompt(art, step, sc.get("mode", "answer"), rung=int(sc.get("rung", 1)))
        msgs = format_turns(step, sc.get("mode", "answer"), sc["turns"])

        if oa_url:
            r = call_openai(oa_url, oa_key, model, sys_p, msgs, 900)
        else:
            r = kindle_llm.turn(model, sys_p, msgs, 900, effort=effort, think=think)
            if "err" in r:
                time.sleep(3)
                r = kindle_llm.turn(model, sys_p, msgs, 900, effort=effort, think=think)

        if "err" in r:
            res = {"id": sc["id"], "name": sc["name"], "pass": False, "faults": ["LLM error: " + r["err"]], "s": r.get("s", 0)}
        else:
            res = check_scenario(sc, suite, r.get("text", ""), step)
            res["s"] = r.get("s", 0)
        results.append(res)
        mark = "PASS" if res["pass"] else "FAIL"
        extra = "" if res["pass"] else (" -> " + "; ".join(res["faults"]))
        print("[%s] %-34s v=%-13s w=%3d (%.1fs)%s" % (
            mark, res["id"], res.get("verdict", "-"), res.get("words", 0), res.get("s", 0), extra), flush=True)

    n_ok = sum(1 for r in results if r["pass"])
    n_tot = len(results)
    print("\nSummary: %d/%d passed (%.0f%%) in %.1fs [model=%s effort=%s think=%s]" % (
        n_ok, n_tot, (100.0 * n_ok / max(1, n_tot)), time.time() - t_all, model, effort, think), flush=True)

    if out_path:
        os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
        with open(out_path, "w", encoding="utf-8") as f:
            json.dump({"model": model, "effort": effort, "think": think, "passed": n_ok, "total": n_tot, "results": results},
                      f, ensure_ascii=False, indent=2)
    sys.exit(0 if n_ok == n_tot else 1)


if __name__ == "__main__":
    main()
