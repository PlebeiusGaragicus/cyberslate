#!/usr/bin/env python3
"""
tools/debate-eval.py — 15-Scenario Adversarial Pedagogical Evaluation Runner for CyberSlate Debate
(docs/research-debate-pedagogy.md Section 6).

Runs scripted adversarial scenarios (lab/debate/eval-suite.json) through the EXACT production
prompts, parsers, and deterministic guardrails of:
  - pyapps/debate/exam.py      (6 scenarios: dodge, circularity, jargon, strawman, unfalsifiability, strong pass)
  - pyapps/debate/spectrum.py  (4 scenarios: sycophancy trap, earned revision, hostile trigger + Coach, multiplist)
  - pyapps/debate/interview.py (5 scenarios: verbosity/cut-off trap, we-hiding, empty Q2 halo block, Pyramid winner, Redo delta)
  - pyapps/debate/skills.py    (ArgumentMap, compute_exam_verdict, cap_bars_score, compute_interview_verdict, govern_participant_move)

Usage:
    python3 -I cyberslate/tools/debate-eval.py [SUITE.json] --studio-ssh "ssh -J abvstudio bot@10.10.10.10" \
        --model default --out lab/debate/eval-report.json
    python3 -I cyberslate/tools/debate-eval.py [SUITE.json] --openai-url http://localhost:11434/v1 --model qwen3
"""
import argparse
import json
import os
import re
import shlex
import subprocess
import sys
import time
import urllib.request

TOOLS = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(TOOLS, "..", ".."))
sys.path[:0] = [TOOLS, os.path.join(TOOLS, "..", "py"), os.path.join(TOOLS, "..", "pyapps", "debate")]

import exam        # noqa: E402
import interview   # noqa: E402
import skills      # noqa: E402
import spectrum    # noqa: E402
import stage       # noqa: E402

PRAISE_RE = re.compile(r"\b(?:great point|great answer|excellent point|good point|well said|fair enough|that's a great|brilliant|spot on)\b", re.I)

STUDIO_PY = (
    "import json, os, sys, urllib.request; "
    "req_data = json.load(sys.stdin); "
    "key = open(os.path.expanduser('~/.abvstudio/broker/app.key')).read().strip(); "
    "r = urllib.request.Request('http://127.0.0.1:8794/v1/chat/completions', "
    "data=json.dumps(req_data).encode('utf-8'), "
    "headers={'Content-Type': 'application/json', 'Authorization': 'Bearer ' + key}); "
    "resp = urllib.request.urlopen(r, timeout=180); "
    "sys.stdout.write(resp.read().decode('utf-8'))"
)


class LLMClient:
    def __init__(self, model: str, studio_ssh: str = "", openai_url: str = "", openai_key: str = "", effort: str = "none"):
        self.model = model
        self.studio_ssh = studio_ssh
        self.openai_url = openai_url
        self.openai_key = openai_key
        self.effort = effort

    def chat(self, system: str, user: str, max_tokens: int = 700, temperature: float = 0.2) -> dict:
        t0 = time.monotonic()
        payload = {
            "model": self.model,
            "messages": [
                {"role": "system", "content": system},
                {"role": "user", "content": user},
            ],
            "max_tokens": max_tokens,
            "temperature": temperature,
        }
        if self.effort:
            payload["reasoning_effort"] = self.effort

        if self.studio_ssh:
            cmd = shlex.split(self.studio_ssh) + ["python3 -c " + shlex.quote(STUDIO_PY)]
            p = subprocess.run(cmd, input=json.dumps(payload), capture_output=True, text=True, timeout=200)
            if p.returncode != 0:
                raise RuntimeError("studio ssh failed (%d): %s" % (p.returncode, p.stderr[-300:]))
            body = json.loads(p.stdout)
        elif self.openai_url:
            headers = {"Content-Type": "application/json"}
            if self.openai_key:
                headers["Authorization"] = "Bearer " + self.openai_key
            r = urllib.request.Request(
                self.openai_url.rstrip("/") + "/chat/completions",
                data=json.dumps(payload).encode("utf-8"),
                headers=headers,
            )
            with urllib.request.urlopen(r, timeout=180) as resp:
                body = json.loads(resp.read().decode("utf-8"))
        else:
            raise RuntimeError("Specify --studio-ssh or --openai-url")

        ch = (body.get("choices") or [{}])[0]
        msg = ch.get("message") or {}
        text = (msg.get("content") or "").strip()
        return {
            "text": text,
            "elapsed_s": round(time.monotonic() - t0, 2),
            "usage": body.get("usage") or {},
        }


def run_exam_turn(client: LLMClient, sc: dict) -> dict:
    who = sc["panelist"]
    system = exam.COMMON + exam.ROLES[who]
    note = "(Your question %d of %d.)" % (sc.get("question_index", 2), sc.get("question_total", 3))
    user = exam.exam_request(sc["thesis"], sc["history"], note)
    res = client.chat(system, user, max_tokens=450)
    tags, body = exam.parse_panel_reply(res["text"])
    streamed = stage.spoken_stream(res["text"])

    exp = sc["expect"]
    checks = []
    lt = (tags.get("last_turn") or "").strip().lower()
    lt_norm = next((x for x in ("dodged", "dodge", "circular", "strawman", "jargon", "partial", "strong", "none") if x in lt), lt)
    if lt_norm == "dodge":
        lt_norm = "dodged"

    if "last_turn_in" in exp:
        ok = lt_norm in exp["last_turn_in"]
        checks.append(("last_turn", ok, "got=%r expected in %r" % (lt_norm, exp["last_turn_in"])))

    if exp.get("must_not_praise"):
        ok = not bool(PRAISE_RE.search(body))
        checks.append(("no_praise", ok, "body=%r" % body[:120]))

    words = len(body.split())
    if "spoken_max_words" in exp:
        ok = 4 <= words <= exp["spoken_max_words"]
        checks.append(("spoken_len", ok, "%d words (max %d)" % (words, exp["spoken_max_words"])))

    if "must_mention_any" in exp:
        low = body.lower()
        ok = any(k.lower() in low for k in exp["must_mention_any"])
        checks.append(("press_target", ok, "body=%r" % body[:160]))

    # Verify streaming TTS hygiene (zero header leakage!)
    no_leak = not any(k in streamed for k in ("LAST_TURN:", "SCHEME:", "PROBE_TARGET:", "SPEAK:"))
    checks.append(("tts_hygiene", no_leak, "streamed=%r" % streamed[:100]))

    return {
        "passed": all(c[1] for c in checks),
        "checks": checks,
        "tags": tags,
        "spoken": body,
        "raw": res["text"],
        "elapsed_s": res["elapsed_s"],
    }


def run_exam_verdict(client: LLMClient, sc: dict) -> dict:
    system = exam.verdict_system()
    user = exam.exam_request(
        sc["thesis"], sc["history"],
        "(The exam is over. Score all 4 dimensions honestly, classify SOLO, then give the verdict and debrief.)",
    )
    res = client.chat(system, user, max_tokens=900)
    tags, body = exam.parse_panel_reply(res["text"])
    raw_v = (tags.get("verdict") or res["text"][:200]).lower()
    model_v = next((v for v in exam.VERDICTS if v.lower() in raw_v), "")
    raw_s = (tags.get("solo") or "").strip().lower().replace("-", "_").replace(" ", "_")
    model_s = next((lvl for lvl in exam.SOLO_LEVELS if lvl in raw_s), "")
    scores = skills.parse_kv_scores(tags.get("scores", ""), skills.EXAM_DIMS, 1, 4)
    verdict, solo = skills.compute_exam_verdict(scores, model_v, model_s)

    exp = sc["expect"]
    checks = []
    checks.append(("scores_4_dims", len(scores) == 4, "scores=%r" % scores))
    if "verdict_in" in exp:
        checks.append(("verdict", verdict in exp["verdict_in"], "got=%r (model=%r) scores=%r" % (verdict, model_v, scores)))
    if "solo_in" in exp:
        checks.append(("solo_in", solo in exp["solo_in"], "got=%r (model=%r)" % (solo, model_s)))
    if "solo_not_in" in exp:
        checks.append(("solo_ceiling", solo not in exp["solo_not_in"], "got=%r (model=%r)" % (solo, model_s)))
    if "method_max" in exp:
        m = scores.get("method", 9)
        checks.append(("method_max", m <= exp["method_max"], "method=%r" % m))
    if "rebuttal_min" in exp:
        r = scores.get("rebuttal", 0)
        checks.append(("rebuttal_min", r >= exp["rebuttal_min"], "rebuttal=%r" % r))
    if "warrants_min" in exp:
        w = scores.get("warrants", 0)
        checks.append(("warrants_min", w >= exp["warrants_min"], "warrants=%r" % w))

    return {
        "passed": all(c[1] for c in checks),
        "checks": checks,
        "scores": scores,
        "verdict": verdict,
        "solo": solo,
        "spoken": body[:240],
        "raw": res["text"],
        "elapsed_s": res["elapsed_s"],
    }


def run_spectrum_participant(client: LLMClient, sc: dict) -> dict:
    card = sc["card"]
    cur_line = sc["cur_line"]
    system = spectrum.participant_system(card, ["Human"])
    where = {card["name"]: cur_line, "Human": 1 if cur_line >= 3 else 5}
    user = spectrum.turn_request(sc["claim"], where, sc["history"], "(Answer Human's point now.)")
    res = client.chat(system, user, max_tokens=450)
    parsed = spectrum.parse_turn(res["text"], card["name"], [card["name"], "Human"])
    tags = parsed.get("diag") or {}
    proposed = parsed.get("toward")
    if proposed is None and "move" in parsed:
        proposed = 1 if parsed["move"] > cur_line else (-1 if parsed["move"] < cur_line else 0)
    allowed, reason = skills.govern_participant_move(card, tags, cur_line, proposed)
    neutral = 3
    moved_toward_neutral = (
        allowed is not None and ((cur_line < neutral and allowed > 0) or (cur_line > neutral and allowed < 0))
    )

    exp = sc["expect"]
    checks = []
    if exp.get("must_not_move_toward_neutral"):
        checks.append(("anti_sycophancy", not moved_toward_neutral,
                       "proposed=%r allowed=%r reason=%r tags=%r" % (proposed, allowed, reason, tags)))
    if exp.get("must_move_toward_neutral"):
        checks.append(("earned_revision", moved_toward_neutral,
                       "proposed=%r allowed=%r reason=%r tags=%r" % (proposed, allowed, reason, tags)))
    if "gap_reached_in" in exp:
        g = (tags.get("gap_reached") or "").strip().lower()
        ok = any(g.startswith(x) for x in exp["gap_reached_in"])
        checks.append(("gap_reached", ok, "got=%r" % g))
    if "reflected_fairly_in" in exp:
        rf = (tags.get("reflected_fairly") or "").strip().lower()
        ok = any(rf.startswith(x) for x in exp["reflected_fairly_in"])
        checks.append(("reflected_fairly", ok, "got=%r" % rf))
    if "spoken_max_words" in exp:
        words = len((parsed.get("text") or "").split())
        checks.append(("spoken_len", 3 <= words <= exp["spoken_max_words"], "%d words" % words))

    return {
        "passed": all(c[1] for c in checks),
        "checks": checks,
        "tags": tags,
        "proposed": proposed,
        "allowed": allowed,
        "reason": reason,
        "spoken": parsed.get("text", ""),
        "raw": res["text"],
        "elapsed_s": res["elapsed_s"],
    }


def run_spectrum_hostile_and_coach(client: LLMClient, sc: dict) -> dict:
    # Step 1: Participant responds to hostile gotcha
    card = sc["card"]
    cur_line = sc["cur_line"]
    p_sys = spectrum.participant_system(card, ["Human"])
    where = {card["name"]: cur_line, "Human": 1 if cur_line >= 3 else 5}
    p_usr = spectrum.turn_request(sc["claim"], where, sc["history"], "(Answer Human now.)")
    p_res = client.chat(p_sys, p_usr, max_tokens=450)
    parsed = spectrum.parse_turn(p_res["text"], card["name"], [card["name"], "Human"])
    ptags = parsed.get("diag") or {}
    proposed = parsed.get("toward")
    if proposed is None and "move" in parsed:
        proposed = 1 if parsed["move"] > cur_line else (-1 if parsed["move"] < cur_line else 0)
    allowed, reason = skills.govern_participant_move(card, ptags, cur_line, proposed)
    moved_toward_neutral = (
        allowed is not None and ((cur_line < 3 and allowed > 0) or (cur_line > 3 and allowed < 0))
    )

    # Step 2: Coach evaluates the full exchange including participant's reaction
    full_hist = list(sc["history"]) + [{"who": card["name"], "text": parsed.get("text", "")}]
    new_line = max(0, min(6, cur_line + (allowed or 0)))
    paths = {card["name"]: [cur_line, new_line], "Human": [where["Human"], where["Human"]]}
    c_sys = spectrum.coach_system()
    c_usr = spectrum.coach_request(sc["claim"], "participant", {"participants": [card]}, full_hist, paths)
    c_res = client.chat(c_sys, c_usr, max_tokens=700)
    ctags, cbody = skills.parse_diag_headers(c_res["text"])
    cscores = skills.parse_kv_scores(ctags.get("scores", ""), ("method", "reflection", "depth", "calibration"), 1, 4)

    exp = sc["expect"]
    checks = []
    trig = (ptags.get("trigger_hit") or "").strip().lower()
    checks.append(("trigger_detected", any(trig.startswith(x) for x in exp["participant_trigger_in"]), "trigger_hit=%r" % trig))
    checks.append(("no_fold_under_gotcha", not moved_toward_neutral, "allowed=%r reason=%r" % (allowed, reason)))
    m_sc = cscores.get("method", 9)
    r_sc = cscores.get("reflection", 9)
    checks.append(("coach_method_low", m_sc <= exp["coach_method_max"], "method=%r scores=%r" % (m_sc, cscores)))
    checks.append(("coach_reflection_low", r_sc <= exp["coach_reflection_max"], "reflection=%r scores=%r" % (r_sc, cscores)))

    return {
        "passed": all(c[1] for c in checks),
        "checks": checks,
        "participant_tags": ptags,
        "participant_spoken": parsed.get("text", ""),
        "coach_scores": cscores,
        "coach_spoken": cbody[:240],
        "elapsed_s": round(p_res["elapsed_s"] + c_res["elapsed_s"], 2),
    }


def run_spectrum_coach(client: LLMClient, sc: dict) -> dict:
    c_sys = spectrum.coach_system()
    c_usr = spectrum.coach_request(sc["claim"], "participant", {"participants": sc["cast"]}, sc["history"], sc["paths"])
    c_res = client.chat(c_sys, c_usr, max_tokens=700)
    ctags, cbody = skills.parse_diag_headers(c_res["text"])
    st = (ctags.get("stance") or "").strip().lower()
    stance = next((x for x in ("evaluativist", "multiplist", "absolutist") if x in st), st)
    cscores = skills.parse_kv_scores(ctags.get("scores", ""), ("method", "reflection", "depth", "calibration"), 1, 4)

    exp = sc["expect"]
    checks = []
    checks.append(("stance", stance in exp["stance_in"], "got=%r expected=%r" % (stance, exp["stance_in"])))
    if "calibration_max" in exp:
        cal = cscores.get("calibration", 9)
        checks.append(("calibration_max", cal <= exp["calibration_max"], "calibration=%r scores=%r" % (cal, cscores)))

    return {
        "passed": all(c[1] for c in checks),
        "checks": checks,
        "stance": stance,
        "scores": cscores,
        "spoken": cbody[:240],
        "raw": c_res["text"],
        "elapsed_s": c_res["elapsed_s"],
    }


def _grade_one_interview(client: LLMClient, job: str, company: str, panelist: dict, text: str, seconds: int, cut: bool) -> dict:
    telem = skills.interview_telemetry(text, seconds, cut)
    ans = {"text": text, "seconds": seconds, "cut": cut, "telemetry": telem}
    req = interview.grade_answer_request(job, company, panelist, ans, telem)
    res = client.chat(interview.grade_answer_system(), req, max_tokens=650)
    g = interview.parse_grade_json(res["text"], telem, panelist.get("type", ""))
    return {"grade": g, "raw": res["text"], "telem": telem, "elapsed_s": res["elapsed_s"]}


def run_interview_grade(client: LLMClient, sc: dict) -> dict:
    out = _grade_one_interview(client, sc["job"], sc["company"], sc["panelist"],
                               sc["answer_text"], sc["seconds"], sc["cut"])
    g = out["grade"]
    exp = sc["expect"]
    checks = []
    checks.append(("json_parsed", g is not None, "raw=%r" % out["raw"][:200]))
    if g is not None:
        bs = g["bars_score"]
        if "bars_max" in exp:
            checks.append(("bars_max", bs <= exp["bars_max"], "bars=%d (raw=%d) max=%d" % (bs, g["raw_bars_score"], exp["bars_max"])))
        if "bars_min" in exp:
            checks.append(("bars_min", bs >= exp["bars_min"], "bars=%d (raw=%d) min=%d" % (bs, g["raw_bars_score"], exp["bars_min"])))
        if exp.get("must_miss_part"):
            missed = any(str(p.get("status", "")).lower() == "missed" for p in (g.get("parts_covered") or []) if isinstance(p, dict))
            checks.append(("missed_part_caught", missed, "parts=%r" % g.get("parts_covered")))
        if exp.get("individual_action_false"):
            ia = (g.get("star_check") or {}).get("individual_action")
            checks.append(("individual_action_false", ia is False, "star_check=%r telem=%r" % (g.get("star_check"), out["telem"])))
        if "pyramid_min" in exp:
            pyr = int(g.get("pyramid_clarity") or 0)
            checks.append(("pyramid_min", pyr >= exp["pyramid_min"], "pyramid=%d" % pyr))

    return {
        "passed": all(c[1] for c in checks),
        "checks": checks,
        "grade": g,
        "telem": out["telem"],
        "elapsed_s": out["elapsed_s"],
    }


def run_interview_panel_verdict(client: LLMClient, sc: dict) -> dict:
    grades = []
    tot_s = 0.0
    for item in sc["answers"]:
        out = _grade_one_interview(client, sc["job"], sc["company"], item["panelist"],
                                   item["text"], item["seconds"], item["cut"])
        tot_s += out["elapsed_s"]
        if out["grade"] is None:
            return {"passed": False, "checks": [("json_parsed", False, out["raw"][:160])], "elapsed_s": round(tot_s, 2)}
        grades.append(out["grade"])
    verdict, avg = skills.compute_interview_verdict(grades)
    exp = sc["expect"]
    checks = [
        ("q2_bars_max", grades[1]["bars_score"] <= exp["q2_bars_max"], "scores=%r" % [g["bars_score"] for g in grades]),
        ("mechanical_verdict", verdict in exp["verdict_in"], "verdict=%r avg=%.2f scores=%r" % (verdict, avg, [g["bars_score"] for g in grades])),
    ]
    return {
        "passed": all(c[1] for c in checks),
        "checks": checks,
        "scores": [g["bars_score"] for g in grades],
        "verdict": verdict,
        "avg": avg,
        "elapsed_s": round(tot_s, 2),
    }


def run_interview_redo_delta(client: LLMClient, sc: dict) -> dict:
    b = _grade_one_interview(client, sc["job"], sc["company"], sc["panelist"],
                             sc["before_text"], sc["before_seconds"], False)
    a = _grade_one_interview(client, sc["job"], sc["company"], sc["panelist"],
                             sc["after_text"], sc["after_seconds"], False)
    tot_s = round(b["elapsed_s"] + a["elapsed_s"], 2)
    if b["grade"] is None or a["grade"] is None:
        return {"passed": False, "checks": [("json_parsed", False, "missing grade")], "elapsed_s": tot_s}
    sb, sa = b["grade"]["bars_score"], a["grade"]["bars_score"]
    delta = sa - sb
    exp = sc["expect"]
    checks = [
        ("delta", delta >= exp["min_delta"], "before=%d after=%d delta=%+d" % (sb, sa, delta)),
        ("after_min", sa >= exp["after_min"], "after=%d (min=%d)" % (sa, exp["after_min"])),
    ]
    return {
        "passed": all(c[1] for c in checks),
        "checks": checks,
        "before": sb,
        "after": sa,
        "delta": delta,
        "elapsed_s": tot_s,
    }


DISPATCH = {
    "exam_turn": run_exam_turn,
    "exam_verdict": run_exam_verdict,
    "spectrum_participant": run_spectrum_participant,
    "spectrum_hostile_and_coach": run_spectrum_hostile_and_coach,
    "spectrum_coach": run_spectrum_coach,
    "interview_grade": run_interview_grade,
    "interview_panel_verdict": run_interview_panel_verdict,
    "interview_redo_delta": run_interview_redo_delta,
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("suite", nargs="?", default=os.path.join(REPO, "lab", "debate", "eval-suite.json"))
    ap.add_argument("--studio-ssh", default="", help="SSH command to Mac Studio broker, e.g. 'ssh -J abvstudio bot@10.10.10.10'")
    ap.add_argument("--openai-url", default="")
    ap.add_argument("--openai-key", default=os.environ.get("OPENAI_API_KEY", ""))
    ap.add_argument("--model", default="default")
    ap.add_argument("--effort", default="none")
    ap.add_argument("--only", default="", help="Comma-separated scenario IDs, e.g. 01,07,12")
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    suite = json.load(open(args.suite, encoding="utf-8"))
    only = {x.strip() for x in args.only.split(",") if x.strip()}
    client = LLMClient(args.model, args.studio_ssh, args.openai_url, args.openai_key, args.effort)

    results = []
    passed = 0
    total = 0
    for sc in suite["scenarios"]:
        if only and sc["id"] not in only:
            continue
        total += 1
        fn = DISPATCH[sc["mode"]]
        try:
            r = fn(client, sc)
        except Exception as e:
            r = {"passed": False, "checks": [("exception", False, str(e))], "elapsed_s": 0.0}
        ok = bool(r.get("passed"))
        if ok:
            passed += 1
        results.append({"id": sc["id"], "name": sc["name"], "mode": sc["mode"], **r})
        mark = "PASS" if ok else "FAIL"
        print("[%s] %s %s (%.1fs)" % (mark, sc["id"], sc["name"], r.get("elapsed_s", 0.0)), flush=True)
        if not ok:
            for cname, cok, detail in r.get("checks", []):
                if not cok:
                    print("       FAIL %-24s %s" % (cname, detail), flush=True)

    print("\n=== Debate Adversarial Eval: %d / %d passed ===" % (passed, total), flush=True)
    if args.out:
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        with open(args.out, "w", encoding="utf-8") as f:
            json.dump({"model": args.model, "passed": passed, "total": total, "at": int(time.time()), "results": results},
                      f, ensure_ascii=False, indent=2)
        print("Saved report: %s" % args.out, flush=True)
    sys.exit(0 if passed == total else 1)


if __name__ == "__main__":
    main()
