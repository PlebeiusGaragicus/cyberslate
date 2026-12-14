#!/usr/bin/env python3
"""
tools/academy-book.py — Compiler-pipeline lesson, Course & CliffNotes builder for the Academy.

Turns any DRM-free book or document (.epub, .txt, .md) of any length into one of:
  - `--style lesson --ratio 8|4` (lesson-v1, pyapps/academy/lessonmaker.py):
      Stage 0  The index, and which chapters are the book (notes, credits, captions and a timeline are not)
      Stage 1  Reading Cards for the body's chunks
      Cast     The book's cast: one spelling, a role for each name
      Plan     A weight for every chunk (the model), the ratio's words and the lessons (code): plan.md to read
      Unit 00  Book Overview: the book's bottom lines, cast, where the time goes, the book's own timeline
      Lessons  Brief (bottom lines, cast) -> narration a stretch at a time -> pauses -> audit
      Last     Every lesson's bottom lines as one review
    `--pin CHAPTER=+1,CHAPTER=-1`: more or less of a chapter (its number in plan.md), no model asked again for the plan.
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
                                     [--style course|cliffnotes|lesson] [--ratio 8|4] [--pin N=+1,M=-1] [--short TITLE]
                                     [--model ID] [--effort E] [--jobs N] [--only 0,1,3]
                                     [--rounds R] [--reviews V] [--max-chunk-words W]

MODEL: an id from the Kindle's cache/models.txt ("default": the Studio's local model; claude-opus-5-5 ...).
EFFORT: medium unless said (every pass is scoped to 4k–10k tokens).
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
import lessonmaker as lm # noqa: E402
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
ratio = int(opt("--ratio", "8"))
pins = {x.split("=")[0].strip(): int(x.split("=")[1]) for x in opt("--pin", "").split(",") if "=" in x}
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
                model, q["system"], q["messages"], q["max_tokens"], q.get("effort") or effort,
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
cast: "list[dict]" = []


def new_job():
    kw = dict(rounds=rounds, reviews=reviews, note=say, load=load_stage, save=save_stage, model=model)
    if style == bm.STYLE_LESSON:
        return lm.LessonJob(book, index, ratio=ratio, pins=pins, short=short_override, **kw)
    return bm.CompilerJob(book, index, **kw)


def write_plan_md(plan: dict) -> None:
    """plan.md: where the time goes, to read before the lessons are made."""
    lines = ["# %s, 1/%d: %d words in %d lessons, about %s" % (plan["short"], plan["ratio"], plan["words"], len(plan["units"]), lm.minutes_label(plan["minutes"])),
             "", "Kind: %s. %s" % (plan["kind"], plan["abstract"]), "", "## The book's bottom lines", ""]
    lines += ["%d. %s [%s; %s]" % (n, b["text"], b["stance"], ", ".join(b["from"])) for n, b in enumerate(plan["bottom_lines"], 1)]
    lines += ["", "## Where the time goes", "", "| # | Chapter | Source | Gets | Share | Why | Passed over |", "|---|---|---|---|---|---|---|"]
    for c in plan["chapters"]:
        lines.append("| %d%s | %s | %d | %d | %d%% | %s | %s |" % (
            c["chapter"], " (pinned %+d)" % c["pin"] if c["pin"] else "", c["title"], c["source"], c["words"],
            round(100.0 * c["words"] / max(1, plan["words"])), c["why"], c["skip"]))
    sec = {x["chunk"]: x for x in plan["sections"]}
    lines += ["", "## Lessons", ""]
    for k, u in enumerate(plan["units"], 1):
        lines.append("%d. %s: %d words. %s" % (k, u["covers"], u["words"], u["question"]))
        for cid in u["chunks"]:
            lines.append("   - %s w%d → %d words. %s%s" % (cid, sec[cid]["weight"], plan["alloc"][cid], sec[cid]["why"],
                                                          (" PASSED OVER: " + sec[cid]["skip"]) if cid in plan["passed"] else ""))
    with open(os.path.join(out, "plan.md"), "w", encoding="utf-8") as f: f.write("\n".join(lines) + "\n")


if style == bm.STYLE_CLIFFNOTES:
    bp_job = bm.CompilerJob(book, index, rounds, reviews, note=say, load=load_stage, save=save_stage, model=model)
    bp = bp_job.cliffnotes_blueprint(short_override=short_override)
else:
    # Stage 1: Map — Chapter/Chunk Reading Cards (sequential when jobs=1 to preserve KV cache)
    def make_card(chunk: bm.Chunk):
        job = new_job()
        card = drive(job.extract_chunk(chunk["id"]))
        if card is None:
            raise RuntimeError("failed to extract Reading Card for %s" % chunk["id"])
        return card

    card_ids = set(new_job().card_chunks()) if style == bm.STYLE_LESSON else None
    to_card = [c for c in index.chunks if card_ids is None or c["id"] in card_ids]
    if jobs <= 1:
        cards = [make_card(c) for c in to_card]
    else:
        with ThreadPoolExecutor(jobs) as ex:
            cards = list(ex.map(make_card, to_card))

    bp_job = new_job()
    if style == bm.STYLE_LESSON:
        cast = drive(bp_job.cast(cards))
        if cast is None:
            sys.exit("cast failed: %s" % bp_job.log)
        bp = drive(bp_job.plan(cards, cast))
        if not bp:
            sys.exit("plan failed: %s" % bp_job.log)
        write_plan_md(bp)
    else:
        # Stage 2: Reduce — Backward-Design Course Blueprint
        bp = drive(bp_job.blueprint(cards))
        if not bp:
            sys.exit("blueprint failed: %s" % bp_job.log)
        if short_override:
            bp["short"] = short_override

for i, u in enumerate(bp["units"]):
    say("  %d. [%s] %s — %s (%s)" % (i + 1, u["id"], u["title"], u["question"], u["covers"]))

n_last = len(bp["units"]) + (1 if style == bm.STYLE_LESSON else 0)   # (a lesson course ends on its review)
want_nums = [int(x) for x in only.split(",") if x.strip()] if only else [0] + list(range(1, n_last + 1))
report: "dict[int, dict]" = {}


def build_overview() -> None:
    t0 = time.time()
    job = new_job()
    if style == bm.STYLE_LESSON: gen = job.compile_overview(bp, cast)
    else: gen = job.compile_cliffnotes_overview(bp) if style == bm.STYLE_CLIFFNOTES else job.compile_overview(bp)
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
    job = new_job()
    if style == bm.STYLE_LESSON: gen = job.compile_review(bp, cards, cast) if k == len(bp["units"]) else job.compile_lesson(bp, k, cards, cast)
    else: gen = job.compile_cliffnotes_unit(bp, k) if style == bm.STYLE_CLIFFNOTES else job.compile_unit(bp, k, cards)
    art = drive(gen)
    save_stage("unit-%02d/log" % (k + 1), {"model": model, "effort": effort, "style": style, "log": job.log})
    entry = {
        "title": bp["units"][k]["title"] if k < len(bp["units"]) else "Review",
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


if style == bm.STYLE_LESSON:   # (a lesson's cast and what it carries over come from the briefs before it: made in order, once)
    if drive(new_job().brief(bp, len(bp["units"]) - 1, cards, cast)) is None:
        sys.exit("a lesson's brief failed")

if 0 in want_nums:
    build_overview()

unit_ks = [n - 1 for n in want_nums if 1 <= n <= n_last]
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
