#!/usr/bin/env python3
"""
tools/academy-judge.py — lessons scored against the book by a strong model, to measure the lesson-making harness
(bookmaker.py) as it changes (2026-12-09). The user: "Of course Opus can make a wonderful lesson.. but it should
rather work to build us a lesson-building harness": the judge is for building the harness, never part of it.

    python3 -I tools/academy-judge.py BOOK.epub OUT.json LESSON.json… [--model claude-opus-5-5] [--jobs 4]

Each lesson is read with the whole book (bookmaker.system: the same text the writers had, so a model's cache reads the
book once) and scored 1 to 5 on voice, faithfulness, clarity, pauses, shape and Socrates, with its worst lines and
what to change in the harness so it doesn't happen again. OUT.json: {file: the judgement}; a table is printed.
"""
import json, os, sys, threading
from concurrent.futures import ThreadPoolExecutor

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [TOOLS, os.path.join(TOOLS, "..", "pyapps", "academy")]
import bookmaker as bm   # noqa: E402
import kindle_llm   # noqa: E402

a = sys.argv[1:]
def opt(name, default):
    if name in a:
        i = a.index(name); v = a[i + 1]; del a[i:i + 2]; return v
    return default
model, jobs = opt("--model", "claude-opus-5-5"), int(opt("--jobs", "4"))
if len(a) < 3: sys.exit(__doc__)
book = bm.read_epub(a[0])
out, files = a[1], a[2:]
system = bm.system(book)
DIMS = ("voice", "faithful", "clarity", "pauses", "shape", "socrates", "pedagogy")
ASK = """You are judging a lesson made for this book by an AI harness, so that the harness can be improved. Hold it to
the bar of the example lesson and the guide above. Read it against the book.

```json
%s
```

Score each from 1 (fails) to 5 (as good as the example):
- voice: a human teacher talking (whole thoughts, questions raised before they're answered, concrete), never an AI
- faithful: what it says the author says is in the book and not bent; nothing important invented; no later-chapter leakage
- clarity: a listener hearing it once, without the text, can follow it (no aphorism stacking, double negatives, or lost pronouns)
- pauses: pre-instruction predict guesses vs post-instruction diagnostic checks; each "plain" is true to its quote; look_for relies ONLY on what was already taught
- shape: the opening puzzle, the order of ideas, the return at the end; the right length
- socrates: the questions test understanding and point strictly at the parts that teach them
- pedagogy: clear learning objectives, real misconception targeting (not all "any honest answer counts"), constructive alignment

Answer with JSON only, in one ```json block:
{"voice": N, "faithful": N, "clarity": N, "pauses": N, "shape": N, "socrates": N, "pedagogy": N, "overall": N (1 to 10),
 "worst": [{"text": "a line of the lesson", "why": "…"}] (the three worst), "errors": ["each factual error about the book"],
 "harness": ["what to change in the writer's instructions or checks so this lesson would have come out better"]}"""
lock = threading.Lock()
res = {}
try: res = json.load(open(out))
except (OSError, ValueError): pass


def judge(path: str) -> None:
    art = json.load(open(path))
    lesson = {k: art[k] for k in ("title", "question", "why_it_matters", "enduring_understanding", "objectives", "misconceptions", "parts", "socrates") if k in art}
    r = kindle_llm.ask(model, system, [{"role": "user", "content": ASK % json.dumps(lesson, ensure_ascii=False, indent=1)}], 32000, "medium", label=path)
    try: j = bm.parse_json(r.get("text", ""))
    except ValueError as e: j = {"err": "not JSON: %s" % e, "text": r.get("text", "")[-500:]}
    with lock:
        res[path] = j
        json.dump(res, open(out, "w"), ensure_ascii=False, indent=1)
        print("%-60s %s" % (os.path.basename(path)[:60], " ".join("%s %s" % (d[:5], j.get(d, "?")) for d in DIMS + ("overall",))), flush=True)


with ThreadPoolExecutor(jobs) as ex: list(ex.map(judge, files))
ok = [res[f] for f in files if isinstance(res.get(f), dict) and "overall" in res[f]]
if ok: print("mean over %d: %s" % (len(ok), " ".join("%s %.2f" % (d[:5], sum(j[d] for j in ok) / len(ok)) for d in DIMS + ("overall",))))
