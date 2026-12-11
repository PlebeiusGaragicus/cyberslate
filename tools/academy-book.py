#!/usr/bin/env python3
"""
tools/academy-book.py — Compiler-pipeline Course & CliffNotes builder for the Academy (v3, 2026-12-10).

Turns any DRM-free book or document (.epub, .txt, .md) of any length into either:
  - `--style course` (default, compiler-v3):
      Stage 0  Deterministic paragraph-anchored index (index.json)
      Stage 1  Map: chapter/chunk Reading Cards (~4k–6k tokens each, cards/*.json)
      Stage 2  Reduce: Backward-Design Course Blueprint (blueprint.json)
      Unit 00  Book Overview (abstract, course-wide learning objectives, roadmap)
      Stage 3  Per unit: Outline (brief -> real opening + predict -> teach -> recap) -> Narration -> Assessments
      Stage 4  Scoped Fidelity & Marine Corps Alignment Audit + targeted patching
  - `--style cliffnotes` (cliffnotes-v1):
      Stage 0  Deterministic paragraph-anchored index + zero-LLM reading-order chapter plan
      Unit 00  Book Overview (At a Glance: abstract, themes/arc, chapter roadmap)
      Chapters 1-pass scoped 60/40 distillation + deterministic word-exact quote verification

    python3 -I tools/academy-book.py SOURCE.(epub|txt|md) OUT_DIR
                                     [--style course|cliffnotes] [--short TITLE]
                                     [--model ID] [--effort E] [--jobs N] [--only 0,1,3]
                                     [--rounds R] [--reviews V] [--max-chunk-words W]

MODEL: an id from the Kindle's cache/models.txt ("default": the Studio's local model; claude-opus-5-5 ...).
EFFORT: medium unless said (safe & fast now that every pass is scoped to 4k–10k tokens).
"""
import json
import os
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [TOOLS, os.path.join(TOOLS, "..", "pyapps", "academy")]
import bookmaker as bm   # noqa: E402
import kindle_llm        # noqa: E402

a = sys.argv[1:]


def opt(name: str, default: str) -> str:
    if name in a:
        i = a.index(name)
        v = a[i + 1]
        del a[i:i + 2]
        return v
    return default


style = opt("--style", bm.STYLE_COURSE).strip().lower()
if style not in bm.VALID_STYLES:
    sys.exit("invalid --style %r (expected %s)" % (style, ", ".join(bm.VALID_STYLES)))
short_override = opt("--short", "").strip()
model = opt("--model", "default")
effort = opt("--effort", "medium")
jobs = int(opt("--jobs", "1"))                 # 1 by default: protects modest local server KV cache
only = opt("--only", "")
rounds = int(opt("--rounds", "2"))
reviews = int(opt("--reviews", "1"))
chunk_w = int(opt("--max-chunk-words", str(bm.CHUNK_MAX_WORDS)))

if len(a) != 2:
    sys.exit(__doc__)
src_path, out = a[0], os.path.abspath(a[1])
os.makedirs(os.path.join(out, "artifacts"), exist_ok=True)
say_lock = threading.Lock()


def say(*m) -> None:
    with say_lock:
        print(time.strftime("%H:%M:%S"), *m, flush=True)


def store_path(key: str) -> str:
    return os.path.join(out, key + ".json")


def load_stage(key: str):
    p = store_path(key)
    if not os.path.exists(p): return None
    try:
        with open(p, encoding="utf-8") as f: return json.load(f)
    except (OSError, ValueError):
        return None


def save_stage(key: str, val) -> None:
    p = store_path(key)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    tmp = p + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(val, f, ensure_ascii=False, indent=1)
    os.replace(tmp, p)


def drive(gen):
    """Run a CompilerJob generator to completion, answering each Ask via kindle_llm."""
    try:
        q = next(gen)
        while True:
            ans = kindle_llm.ask(
                model, q["system"], q["messages"], q["max_tokens"], effort,
                say=say, label=q["label"],
            )
            q = gen.send(ans)
    except StopIteration as e:
        return e.value


# Stage 0: Parse & Index
book = bm.read_source(src_path)
index = bm.BookIndex(book, max_chunk_words=chunk_w)
say(
    "%s by %s [%s]: %d chapters, %d words -> %d chunks (%d paras); model %s, effort %s, jobs %d"
    % (book["title"], book["by"] or "unknown", style, len(book["chapters"]), bm.words(book),
       len(index.chunks), len(index.paras), model, effort, jobs)
)
save_stage("index", {
    "title": book["title"], "by": book["by"], "year": book["year"], "file": book["file"],
    "style": style, "words": bm.words(book), "chunks": index.chunks,
})

cards: "list[dict]" = []
if style == bm.STYLE_CLIFFNOTES:
    bp_job = bm.CompilerJob(book, index, rounds, reviews, note=say, load=load_stage, save=save_stage, model=model)
    bp = bp_job.cliffnotes_blueprint(short_override=short_override)
else:
    # Stage 1: Map — Chapter/Chunk Reading Cards (sequential when jobs=1 to preserve KV cache)
    def make_card(chunk: bm.Chunk):
        job = bm.CompilerJob(book, index, rounds, reviews, note=say, load=load_stage, save=save_stage, model=model)
        card = drive(job.extract_chunk(chunk["id"]))
        if card is None:
            raise RuntimeError("failed to extract Reading Card for %s" % chunk["id"])
        return card

    if jobs <= 1:
        cards = [make_card(c) for c in index.chunks]
    else:
        with ThreadPoolExecutor(jobs) as ex:
            cards = list(ex.map(make_card, index.chunks))

    # Stage 2: Reduce — Backward-Design Course Blueprint
    bp_job = bm.CompilerJob(book, index, rounds, reviews, note=say, load=load_stage, save=save_stage, model=model)
    bp = drive(bp_job.blueprint(cards))
    if not bp:
        sys.exit("blueprint failed: %s" % bp_job.log)
    if short_override:
        bp["short"] = short_override

for i, u in enumerate(bp["units"]):
    say("  %d. [%s] %s — %s (%s)" % (i + 1, u["id"], u["title"], u["question"], u["covers"]))

want_nums = [int(x) for x in only.split(",") if x.strip()] if only else [0] + list(range(1, len(bp["units"]) + 1))
report: "dict[int, dict]" = {}


def build_overview() -> None:
    t0 = time.time()
    job = bm.CompilerJob(book, index, rounds, reviews, note=say, load=load_stage, save=save_stage, model=model)
    gen = job.compile_cliffnotes_overview(bp) if style == bm.STYLE_CLIFFNOTES else job.compile_overview(bp)
    art = drive(gen)
    save_stage("unit-00/log", {"model": model, "effort": effort, "style": style, "log": job.log})
    entry = {
        "title": "Book Overview",
        "ok": bool(art),
        "s": round(time.time() - t0),
    }
    if art:
        with open(os.path.join(out, "artifacts", art["id"] + ".json"), "w", encoding="utf-8") as f:
            json.dump(art, f, ensure_ascii=False, indent=1)
        entry["id"] = art["id"]
    report[0] = entry
    say("unit 00 (overview): %s in %d s" % ("compiled" if art else "FAILED", entry["s"]))


def build_unit(k: int) -> None:
    t0 = time.time()
    job = bm.CompilerJob(book, index, rounds, reviews, note=say, load=load_stage, save=save_stage, model=model)
    gen = job.compile_cliffnotes_unit(bp, k) if style == bm.STYLE_CLIFFNOTES else job.compile_unit(bp, k, cards)
    art = drive(gen)
    save_stage("unit-%02d/log" % (k + 1), {"model": model, "effort": effort, "style": style, "log": job.log})
    entry = {
        "title": bp["units"][k]["title"],
        "ok": bool(art),
        "s": round(time.time() - t0),
        "steps": [
            {x: e.get(x) for x in ("step", "round", "s", "done", "err") if e.get(x) is not None}
            | {"faults": len(e.get("faults") or [])}
            for e in job.log
        ],
    }
    if art:
        with open(os.path.join(out, "artifacts", art["id"] + ".json"), "w", encoding="utf-8") as f:
            json.dump(art, f, ensure_ascii=False, indent=1)
        entry["id"] = art["id"]
    report[k + 1] = entry
    say("unit %d: %s in %d s" % (k + 1, "compiled" if art else "FAILED", entry["s"]))


if 0 in want_nums:
    build_overview()

unit_ks = [n - 1 for n in want_nums if 1 <= n <= len(bp["units"])]
if jobs <= 1:
    for k in unit_ks:
        build_unit(k)
else:
    with ThreadPoolExecutor(jobs) as ex:
        list(ex.map(build_unit, unit_ks))

old = load_stage("report") or {}
old.update({str(k): v for k, v in report.items()})
save_stage("report", old)
bad = [k for k, v in report.items() if not v["ok"]]
say("done: %d of %d items compiled%s" % (len(report) - len(bad), len(report), "; failed: %s" % bad if bad else ""))
sys.exit(1 if bad else 0)
