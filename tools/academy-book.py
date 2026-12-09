#!/usr/bin/env python3
"""
tools/academy-book.py — a lesson series for the Academy out of a DRM-free book, made on the Mac by a real model
(2026-12-09). The making is pyapps/plato/bookmaker.py's, the code the Academy will run on the Kindle; here each
request is sent by the Kindle with its own keys (tools/llm-via-kindle.sh: no key leaves it).

    python3 -I tools/academy-book.py BOOK.epub OUT_DIR [--model ID] [--effort E] [--jobs N] [--only 1,3] [--rounds R]

MODEL: an id of the Kindle's cache/models.txt ("default" is the Studio's; claude-opus-5-5 …; default: default).
The plan is made once (OUT_DIR/plan.json; delete it to plan again), then each lesson, N at a time (3), each sent back
with its faults up to R times (2). Kept in OUT_DIR, never in git (the book is the user's; its quotations are in them):
    plan.json                  the series
    artifacts/ID.json          each lesson that passed every check (Academy's shape: install into its data folder)
    lesson-K.json              the conversation of lesson K (every round), its faults, tokens and time
    report.json                tokens, time and faults, lesson by lesson
Install on the Kindle: lab/plato/prerender.sh OUT_DIR/artifacts/*.json (the voice), then copy them into
/mnt/us/rossini/plato/artifacts/.
"""
import json, os, subprocess, sys, tempfile, threading, time
from concurrent.futures import ThreadPoolExecutor

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(TOOLS, "..", "pyapps", "plato"))
import bookmaker as bm   # noqa: E402

a = sys.argv[1:]
def opt(name, default):
    if name in a:
        i = a.index(name); v = a[i + 1]; del a[i:i + 2]; return v
    return default
model, effort, jobs, only, rounds = opt("--model", "default"), opt("--effort", ""), int(opt("--jobs", "3")), opt("--only", ""), int(opt("--rounds", "2"))
if len(a) != 2: sys.exit(__doc__)
epub, out = a[0], os.path.abspath(a[1])
os.makedirs(os.path.join(out, "artifacts"), exist_ok=True)
say_lock = threading.Lock()
def say(*m):
    with say_lock: print(time.strftime("%H:%M:%S"), *m, flush=True)


def turn(system: str, messages: list, max_tokens: int) -> dict:
    """One request, sent by the Kindle: {"message", "text", "usage", "done" or "err", "s"}."""
    req = {"model": "" if model == "default" else model, "system": system, "messages": messages, "think": True, "cache": True, "max_tokens": max_tokens}
    if effort: req["effort"] = effort
    with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False, encoding="utf-8") as f:
        json.dump(req, f, ensure_ascii=False); path = f.name
    t0, r = time.time(), {"text": ""}
    try:
        p = subprocess.run([os.path.join(TOOLS, "llm-via-kindle.sh"), path], capture_output=True, text=True, timeout=3600)
    finally: os.unlink(path)
    for line in p.stdout.splitlines():
        try: e = json.loads(line)
        except ValueError: continue
        w, v = e.get("e"), e.get("v")
        if w == "text": r["text"] += v or ""
        elif w in ("message", "usage", "done", "err"): r[w] = v
    if "done" not in r and "err" not in r: r["err"] = "no answer (exit %d): %s" % (p.returncode, p.stderr.strip()[-300:])
    r["s"] = round(time.time() - t0, 1)
    return r


def ask(system: str, conv: list, max_tokens: int, tries: int = 3) -> dict:
    for k in range(tries):   # (the Studio's 404/502 now and then: NOTES 2026-12-08)
        r = turn(system, conv, max_tokens)
        if "err" not in r and r.get("message"): return r
        say("  request failed (%s); %s" % (r.get("err") or r.get("done"), "again" if k + 1 < tries else "giving up"))
        time.sleep(10)
    return r


def make(system: str, first: str, check, label: str, max_tokens: int):
    """Ask, check, send the faults back up to ROUNDS times: (the parsed answer or None, the conversation, log)."""
    conv, log, got = [{"role": "user", "content": first}], [], None
    for rnd in range(rounds + 1):
        r = ask(system, conv, max_tokens)
        if "err" in r or not r.get("message"):
            log.append({"round": rnd, "err": r.get("err"), "s": r["s"]}); return None, conv, log
        conv.append(r["message"])
        try: got = bm.parse_json(r["text"]); faults = check(got)
        except ValueError as e:
            got = None
            faults = (["your answer was cut off at the length limit before its JSON: think less, and write the JSON at once"]
                      if r.get("done") == "max_tokens" else ["your answer isn't valid JSON (%s)" % e])
        log.append({"round": rnd, "s": r["s"], "usage": r.get("usage"), "done": r.get("done"), "faults": faults})
        say("%s, round %d: %.0f s, %s, %d faults" % (label, rnd + 1, r["s"], r.get("usage"), len(faults)))
        for f in faults[:12]: say("    " + f)
        if not faults: return got, conv, log
        if rnd < rounds: conv.append({"role": "user", "content": bm.fix_message(faults)})
    return None, conv, log


book = bm.read_epub(epub)
say("%s by %s: %d chapters, %d words; model %s" % (book["title"], book["by"], len(book["chapters"]), bm.words(book), model))
system = bm.system(book)
quotes = bm.Quotes(book)
plan_path = os.path.join(out, "plan.json")
if os.path.exists(plan_path):
    plan = json.load(open(plan_path))
else:
    plan, conv, log = make(system, bm.plan_message(book), bm.check_plan, "plan", 32000)
    if not plan: sys.exit("no plan: %s" % log)
    json.dump(plan, open(plan_path, "w"), ensure_ascii=False, indent=1)
for i, l in enumerate(plan["lessons"]): say("  %d. %s: %s (%s)" % (i + 1, l["title"], l["question"], l["covers"]))

want = [int(x) - 1 for x in only.split(",") if x] or list(range(len(plan["lessons"])))
report = {}


def lesson(k: int) -> None:
    t0 = time.time()
    got, conv, log = make(system, bm.lesson_message(plan, k), lambda x: bm.check_lesson(x, quotes), "lesson %d" % (k + 1), 48000)
    json.dump({"model": model, "conv": conv, "log": log}, open(os.path.join(out, "lesson-%d.json" % (k + 1)), "w"), ensure_ascii=False, indent=1)
    entry = {"title": plan["lessons"][k]["title"], "ok": bool(got), "s": round(time.time() - t0), "rounds": len(log), "log": log}
    if got:
        art = bm.finish(got, book, plan, k)
        json.dump(art, open(os.path.join(out, "artifacts", art["id"] + ".json"), "w"), ensure_ascii=False, indent=1)
        entry["id"] = art["id"]
    report[k + 1] = entry


with ThreadPoolExecutor(jobs) as ex: list(ex.map(lesson, want))
old = {}
try: old = json.load(open(os.path.join(out, "report.json")))
except (OSError, ValueError): pass
old.update({str(k): v for k, v in report.items()})
json.dump(old, open(os.path.join(out, "report.json"), "w"), ensure_ascii=False, indent=1)
bad = [k for k, v in report.items() if not v["ok"]]
say("done: %d of %d lessons made%s" % (len(report) - len(bad), len(report), "; failed: %s" % bad if bad else ""))
sys.exit(1 if bad else 0)
