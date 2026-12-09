#!/usr/bin/env python3
"""
tools/academy-book.py — a lesson series for the Academy out of a DRM-free book, made on the Mac by a real model
(2026-12-09). The making is pyapps/plato/bookmaker.py's Job (the code the Academy will run on the Kindle): a plan,
then each lesson drafted, checked by the program (its quotations looked for in the book, a near-miss repaired),
reviewed by the model as an editor against the book (each claim's evidence looked for by the program), revised and
checked again. Here each request is sent by the Kindle with its own keys (tools/llm-via-kindle.sh: no key leaves it).

    python3 -I tools/academy-book.py BOOK.epub OUT_DIR [--model ID] [--effort E] [--jobs N] [--only 1,3]
                                     [--rounds R] [--reviews V]

MODEL: an id of the Kindle's cache/models.txt ("default": the Studio's, the one this harness is for; claude-opus-5-5 …).
EFFORT: medium unless said (the user, 2026-12-09: "a medium effort level at least"). The plan is made once
(OUT_DIR/plan.json; delete it to plan again); then the lessons, N at a time (3). R: rounds of faults sent back (2);
V: editor's reviews (1). Kept in OUT_DIR, never in git (the book is the user's; its quotations are in them):
    plan.json                  the series
    artifacts/ID.json          each lesson made (Academy's shape: install into its data folder)
    lesson-K.json              lesson K's steps (time, tokens, faults, repairs, the editor's issues) and conversations
    report.json                every lesson's steps, in short
Install on the Kindle: lab/plato/prerender.sh OUT_DIR/artifacts/*.json (the voice), then copy them into
/mnt/us/rossini/plato/artifacts/.
"""
import json, os, sys, threading, time
from concurrent.futures import ThreadPoolExecutor

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [TOOLS, os.path.join(TOOLS, "..", "pyapps", "plato")]
import bookmaker as bm   # noqa: E402
import kindle_llm   # noqa: E402

a = sys.argv[1:]
def opt(name, default):
    if name in a:
        i = a.index(name); v = a[i + 1]; del a[i:i + 2]; return v
    return default
model, effort, jobs, only = opt("--model", "default"), opt("--effort", "medium"), int(opt("--jobs", "3")), opt("--only", "")
rounds, reviews = int(opt("--rounds", "2")), int(opt("--reviews", "1"))
if len(a) != 2: sys.exit(__doc__)
epub, out = a[0], os.path.abspath(a[1])
os.makedirs(os.path.join(out, "artifacts"), exist_ok=True)
say_lock = threading.Lock()
def say(*m):
    with say_lock: print(time.strftime("%H:%M:%S"), *m, flush=True)


def drive(system: str, gen):
    """Run a Job's generator to its end, answering each Ask by the Kindle: what it returns."""
    try:
        q = next(gen)
        while True: q = gen.send(kindle_llm.ask(model, system, q["messages"], q["max_tokens"], effort, say=say, label=q["label"]))
    except StopIteration as e:
        return e.value


book = bm.read_epub(epub)
say("%s by %s: %d chapters, %d words; model %s, effort %s, %d review(s)" % (book["title"], book["by"], len(book["chapters"]), bm.words(book), model, effort, reviews))
system = bm.system(book)
quotes = bm.Quotes(book)
plan_path = os.path.join(out, "plan.json")
if os.path.exists(plan_path):
    plan = json.load(open(plan_path))
else:
    job = bm.Job(book, quotes, rounds, reviews, note=say)
    plan = drive(system, job.plan())
    if not plan: sys.exit("no plan: %s" % job.log)
    json.dump(plan, open(plan_path, "w"), ensure_ascii=False, indent=1)
for i, l in enumerate(plan["lessons"]): say("  %d. %s: %s (%s)" % (i + 1, l["title"], l["question"], l["covers"]))

want = [int(x) - 1 for x in only.split(",") if x] or list(range(len(plan["lessons"])))
report = {}


def lesson(k: int) -> None:
    t0 = time.time()
    job = bm.Job(book, quotes, rounds, reviews, note=lambda m: say(m))
    art = drive(system, job.lesson(plan, k))
    json.dump({"model": model, "effort": effort, "log": job.log, "convs": job.convs}, open(os.path.join(out, "lesson-%d.json" % (k + 1)), "w"),
              ensure_ascii=False, indent=1)
    entry = {"title": plan["lessons"][k]["title"], "ok": bool(art), "s": round(time.time() - t0),
             "steps": [{x: e.get(x) for x in ("step", "round", "s", "done", "err") if e.get(x) is not None}
                       | {"faults": len(e.get("faults") or []), "repaired": len(e.get("repaired") or []), "issues": len(e.get("issues") or [])}
                       for e in job.log]}
    if art:
        json.dump(art, open(os.path.join(out, "artifacts", art["id"] + ".json"), "w"), ensure_ascii=False, indent=1)
        entry["id"] = art["id"]
    report[k + 1] = entry
    say("lesson %d: %s in %d s" % (k + 1, "made" if art else "FAILED", entry["s"]))


with ThreadPoolExecutor(jobs) as ex: list(ex.map(lesson, want))
old = {}
try: old = json.load(open(os.path.join(out, "report.json")))
except (OSError, ValueError): pass
old.update({str(k): v for k, v in report.items()})
json.dump(old, open(os.path.join(out, "report.json"), "w"), ensure_ascii=False, indent=1)
bad = [k for k, v in report.items() if not v["ok"]]
say("done: %d of %d lessons made%s" % (len(report) - len(bad), len(report), "; failed: %s" % bad if bad else ""))
sys.exit(1 if bad else 0)
