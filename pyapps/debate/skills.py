"""
skills.py — Deterministic Debate pedagogy engine, cross-session skill model, Walton Critical Questions bank,
Toulmin ArgumentMap, BARS telemetry/caps, Street Epistemology belief-revision governor, and 1-tap
Aporia -> ABVStudio lesson bridge.

Design invariant: code owns state, rubrics, commitment tracking, anti-sycophancy caps, and verdict math;
the local open-source LLM owns scoped personas and turn-level probes.
"""
import json
import os
import re
import time
from typing import Any, TypedDict


DEFAULT_STUDIO_ACADEMY = "https://api.abvstudio.net/academy"
DEFAULT_STUDIO_DEBATE = "https://api.abvstudio.net/debate"
_URL_ORIGIN_RE = re.compile(r"^(https?)://([^/?#]+)")


def compute_protocol_verdict(items: "list[dict[str, Any]]") -> "dict[str, Any]":
    """Deterministic NREMT/OSCE critical-criteria gate (shared with ABVStudio debate/engine.py)."""
    total = len(items)
    if total == 0:
        return {"verdict": "Not yet", "hits": 0, "partials": 0, "total": 0, "pct": 0, "critical_misses": []}
    hits = partials = 0
    pts = 0.0
    crit_misses: "list[str]" = []
    for it in items:
        st = str(it.get("status", "missed")).lower().strip()
        crit = bool(it.get("critical"))
        if st == "hit":
            hits += 1
            pts += 1.0
        elif st == "partial":
            partials += 1
            pts += 0.5
        elif crit:
            crit_misses.append(str(it.get("item") or it.get("label") or "Critical step"))
    pct = int(round(100.0 * pts / float(total)))
    verdict = "Not yet" if crit_misses else ("Passed" if pct >= 80 else ("Passed with revisions" if pct >= 60 else "Not yet"))
    return {"verdict": verdict, "hits": hits, "partials": partials, "total": total, "pct": pct, "critical_misses": crit_misses}


def studio_debate_base(app) -> str:
    """Resolve ABVStudio /debate base URL from secret_env or default api.abvstudio.net (disabled in preview)."""
    if getattr(app, "preview", False):
        return ""
    cached = getattr(app, "_debate_base_cache", None)
    if cached is not None:
        return cached
    out = DEFAULT_STUDIO_DEBATE
    for fn, key in (("voice.env", "DEBATE_URL"), ("llm.env", "DEBATE_URL"),
                    ("llm.env", "LLM_URL"), ("llm.env", "URL"), ("voice.env", "VOICE_URL")):
        try:
            u = (app.secret_env(fn, key) or "").strip()
        except Exception:
            u = ""
        if not u:
            continue
        if key == "DEBATE_URL":
            out = u.rstrip("/")
            break
        m = _URL_ORIGIN_RE.match(u)
        if m:
            out = "%s://%s/debate" % (m.group(1), m.group(2))
            break
    try:
        app._debate_base_cache = out
    except Exception:
        pass
    return out

# ---- Walton, Reed & Macagno (2008) Argumentation Schemes & Critical Questions ----

WALTON_SCHEMES: "dict[str, dict[str, Any]]" = {
    "causal": {
        "name": "Correlation to Cause",
        "cqs": [
            "Could causation run in the reverse direction (B causing A instead of A causing B)?",
            "Could a third confounding factor explain both A and B at once?",
            "How strong and consistent is the evidence beyond a few anecdotes?",
        ],
    },
    "analogy": {
        "name": "Argument from Analogy",
        "cqs": [
            "What crucial difference between the two cases breaks the comparison?",
            "Is the claim actually true in the base case you cited?",
            "Is there a similar counter-case where the opposite happened?",
        ],
    },
    "expert": {
        "name": "Argument from Expert Opinion",
        "cqs": [
            "Is that source actually an expert in this specific field, and what do other qualified experts say?",
            "What underlying evidence or study does the expert's claim rest on?",
            "Could the source have a conflict of interest or bias here?",
        ],
    },
    "consequences": {
        "name": "Argument from Consequences",
        "cqs": [
            "How likely is that predicted consequence to actually occur?",
            "What counterbalancing side effects or trade-offs go the opposite way?",
            "Do competing priorities or values outweigh that consequence?",
        ],
    },
    "slippery_slope": {
        "name": "Slippery Slope",
        "cqs": [
            "What concrete mechanism forces the first step to slide all the way to the extreme outcome?",
            "Why couldn't rules, friction, or human pushback block the slide partway down?",
        ],
    },
    "definitional": {
        "name": "Definitional / Stipulative",
        "cqs": [
            "Does your conclusion still hold if we use a neutral, everyday definition of that key word?",
            "Are you defining the term so narrowly that the thesis becomes true merely by definition?",
        ],
    },
    "values": {
        "name": "Argument from Values",
        "cqs": [
            "What competing value clashes with that one, and why should yours outrank it here?",
            "Does that value hold consistently when applied to an analogous case you dislike?",
        ],
    },
}


def walton_hint_for(scheme: str) -> str:
    """Return a compact, single-line Critical Questions hint for Marcus or Dr. Hale."""
    key = (scheme or "").strip().lower().replace(" ", "_").replace("-", "_")
    aliases = {
        "correlation_to_cause": "causal",
        "cause": "causal",
        "expert_opinion": "expert",
        "authority": "expert",
        "definition": "definitional",
        "consequence": "consequences",
    }
    key = aliases.get(key, key)
    info = WALTON_SCHEMES.get(key)
    if not info:
        return ""
    return "Walton Critical Questions (%s): %s" % (info["name"], " | ".join(info["cqs"][:2]))


# ---- Diagnostic header parsing (Diagnose-Before-Speak) ----

DIAG_KEYS = (
    "LAST_TURN", "SCHEME", "PROBE_TARGET", "REFLECTED_FAIRLY", "GAP_REACHED",
    "TRIGGER_HIT", "STANCE", "SCORES", "COMMIT", "VERDICT", "SOLO", "APORIA",
    "NEXT", "ASK", "MOVE", "END", "SPEAK",
)
DIAG_LINE_RE = re.compile(
    r"^\s*(?:\*\*|__)?(" + "|".join(DIAG_KEYS) + r")(?:\*\*|__)?(?:\s*[:=]\s*(.*)|\s*)$",
    re.I,
)


DIAG_PIPE_RE = re.compile(
    r"\s*\|\s*(?=(?:\*\*|__)?(?:" + "|".join(DIAG_KEYS) + r")(?:\*\*|__)?\s*[:=])",
    re.I,
)


def parse_diag_headers(text: str) -> "tuple[dict[str, str], str]":
    """Split Diagnose-Before-Speak tag lines anywhere in TEXT from spoken prose.
    Handles both multi-line headers and pipe-joined single-line headers (e.g. 'STANCE: ... | SCORES: ...').
    Returns (tags_dict_lowercase_keys, clean_spoken_text)."""
    tags: "dict[str, str]" = {}
    spoken: "list[str]" = []
    for raw in (text or "").splitlines():
        line = raw.strip()
        if not line:
            if spoken:
                spoken.append("")
            continue
        if DIAG_LINE_RE.match(line):
            parts = DIAG_PIPE_RE.split(line)
        else:
            parts = [line]
        for part in parts:
            part = part.strip()
            if not part:
                continue
            m = DIAG_LINE_RE.match(part)
            if m:
                k = m.group(1).lower()
                v = (m.group(2) or "").strip()
                if k == "speak":
                    if v:
                        spoken.append(v)
                else:
                    tags[k] = v
            else:
                spoken.append(part)
    body = re.sub(r"\n{3,}", "\n\n", "\n".join(spoken)).strip()
    return tags, body


def parse_kv_scores(raw: str, keys: "tuple[str, ...]", lo: int = 1, hi: int = 4) -> "dict[str, int]":
    """Parse 'clarity=3 warrants=2 rebuttal=3 method=4' (or JSON-like) into clamped ints."""
    out: "dict[str, int]" = {}
    s = raw or ""
    for k in keys:
        m = re.search(r"\b%s\s*[:=]\s*(\d)" % re.escape(k), s, re.I)
        if m:
            v = int(m.group(1))
            out[k] = max(lo, min(hi, v))
    return out


# ---- Pillar A/D: Toulmin ArgumentMap & Deterministic Oral Exam Verdict ----

class ArgumentMap:
    """Code-owned Toulmin + Pragma-Dialectics tracker for Debate's Oral Exam."""

    def __init__(self, thesis: str = "") -> None:
        self.claim = thesis
        self.statuses: "list[str]" = []
        self.schemes_used: "list[str]" = []
        self.probes: "list[dict[str, str]]" = []
        self.dodges = 0
        self.circulars = 0
        self.jargon_hits = 0
        self.strawmen = 0
        self.strong_turns = 0

    def record_diagnosis(self, who: str, tags: "dict[str, str]") -> "dict[str, str]":
        st_raw = (tags.get("last_turn") or "").lower()
        status = next(
            (x for x in ("dodged", "dodge", "circular", "strawman", "jargon", "partial", "strong") if x in st_raw),
            "",
        )
        if status == "dodge":
            status = "dodged"
        if status:
            self.statuses.append(status)
            if status == "dodged": self.dodges += 1
            elif status == "circular": self.circulars += 1
            elif status == "jargon": self.jargon_hits += 1
            elif status == "strawman": self.strawmen += 1
            elif status == "strong": self.strong_turns += 1

        sch_raw = (tags.get("scheme") or "").lower()
        scheme = next(
            (x for x in ("causal", "analogy", "expert", "consequences", "slippery_slope", "definitional", "definition", "values") if x in sch_raw),
            "",
        )
        if scheme == "definition":
            scheme = "definitional"
        if scheme and scheme not in self.schemes_used:
            self.schemes_used.append(scheme)

        target = (tags.get("probe_target") or "").strip()[:140]
        if target:
            self.probes.append({"by": who, "target": target, "last_status": status})
        return {"status": status, "scheme": scheme, "target": target}

    def last_scheme(self) -> str:
        return self.schemes_used[-1] if self.schemes_used else ""

    def summary_for_prompt(self) -> str:
        """Compact <100-word Toulmin & Pragma-Dialectical briefing injected into panelist/verdict turns."""
        lines = []
        if self.schemes_used:
            lines.append("Schemes spotted so far: " + ", ".join(self.schemes_used))
        flags = []
        if self.dodges: flags.append("dodged=%d" % self.dodges)
        if self.circulars: flags.append("circular=%d" % self.circulars)
        if self.jargon_hits: flags.append("jargon=%d" % self.jargon_hits)
        if self.strawmen: flags.append("strawman=%d" % self.strawmen)
        if self.strong_turns: flags.append("strong=%d" % self.strong_turns)
        if flags:
            lines.append("Turn diagnostics: " + ", ".join(flags))
        if self.probes:
            recent = [("%s probed: %s" % (p["by"], p["target"])) for p in self.probes[-3:]]
            lines.append("Recent probes: " + " ; ".join(recent))
        return "\n".join(lines)

    def to_dict(self) -> "dict[str, Any]":
        return {
            "claim": self.claim,
            "statuses": list(self.statuses),
            "schemes_used": list(self.schemes_used),
            "probes": list(self.probes),
            "dodges": self.dodges,
            "circulars": self.circulars,
            "jargon_hits": self.jargon_hits,
            "strawmen": self.strawmen,
            "strong_turns": self.strong_turns,
        }


EXAM_DIMS = ("clarity", "warrants", "rebuttal", "method")
SOLO_ORDER = ("prestructural", "unistructural", "multistructural", "relational", "extended_abstract")


def compute_exam_verdict(
    scores: "dict[str, int]",
    model_verdict: str = "",
    model_solo: str = "",
    arg_map: "ArgumentMap | None" = None,
) -> "tuple[str, str]":
    """Deterministic Oral Exam verdict & SOLO floor from 4 Toulmin/Joughin dimensions (1-4 each).
    Falls back to model_verdict/model_solo only when structured scores were omitted (legacy mocks)."""
    if len(scores) < 4:
        return model_verdict or "Not yet", model_solo or "unistructural"

    vals = [scores[k] for k in EXAM_DIMS]
    avg = sum(vals) / 4.0
    lo = min(vals)
    ones = sum(1 for v in vals if v <= 1)

    # Anti-inflation & Pragma-Dialectical Rule 2/9 guard:
    # Cannot pass if major objections were dodged (rebuttal < 3) or any dimension collapsed to 1.
    if avg >= 3.25 and lo >= 2 and scores["rebuttal"] >= 3 and scores["warrants"] >= 3:
        verdict = "Passed"
    elif avg >= 2.25 and ones <= 1:
        verdict = "Passed with revisions"
    else:
        verdict = "Not yet"

    # Also enforce SOLO honesty ceiling from rubric scores
    solo = model_solo if model_solo in SOLO_ORDER else ""
    if not solo:
        if verdict == "Passed" and avg >= 3.75:
            solo = "extended_abstract"
        elif verdict == "Passed":
            solo = "relational"
        elif avg >= 2.25:
            solo = "multistructural"
        elif avg >= 1.5:
            solo = "unistructural"
        else:
            solo = "prestructural"

    # Clamp inflated SOLO claims when evidence/rebuttal failed
    idx = SOLO_ORDER.index(solo)
    if verdict == "Not yet" and idx >= 3:
        solo = "multistructural" if avg >= 1.75 else "unistructural"
    elif verdict == "Passed with revisions" and idx >= 4:
        solo = "multistructural"
    elif scores["rebuttal"] <= 2 and idx >= 3:
        solo = "multistructural"
    return verdict, solo


# ---- Pillar E: Job Interview Telemetry, BARS Caps & Mechanical Verdict (Campion 1997; Sackett 2022) ----

FIRST_PERSON_I = re.compile(r"\b(?:i|i'm|i've|i'd|i'll|my|me|myself)\b", re.I)
FIRST_PERSON_WE = re.compile(r"\b(?:we|we're|we've|we'd|we'll|our|us|ourselves)\b", re.I)


def interview_telemetry(text: str, seconds: int, cut: bool) -> "dict[str, Any]":
    """Compute objective spoken delivery & ownership telemetry for one 5-minute panel answer."""
    words = len((text or "").split())
    mins = max(1.0 / 60.0, float(max(1, seconds)) / 60.0)
    wpm = int(round(words / mins)) if words else 0
    i_cnt = len(FIRST_PERSON_I.findall(text or ""))
    we_cnt = len(FIRST_PERSON_WE.findall(text or ""))
    denom = i_cnt + we_cnt
    i_ratio = round(i_cnt / float(denom), 2) if denom > 0 else 1.0
    we_heavy = (we_cnt >= 4 and i_ratio < 0.35)
    return {
        "words": words,
        "seconds": int(seconds),
        "cut": bool(cut),
        "wpm": wpm,
        "i_count": i_cnt,
        "we_count": we_cnt,
        "i_ratio": i_ratio,
        "we_heavy": we_heavy,
    }


def cap_bars_score(raw_score: int, grade: "dict[str, Any]", telem: "dict[str, Any]", qtype: str = "") -> int:
    """Apply deterministic anti-verbosity, completeness, and individual-ownership caps (Zheng 2023; Campion 1997)."""
    sc = max(1, min(5, int(raw_score)))
    if telem["words"] < 15:
        return 1
    parts = grade.get("parts_covered") or []
    missed = any(isinstance(p, dict) and str(p.get("status", "")).lower() == "missed" for p in parts)
    if missed:
        sc = min(sc, 3)
    if telem["cut"] and missed:
        sc = min(sc, 2)
    elif telem["cut"] and telem["words"] > 620:
        sc = min(sc, 3)
    star = grade.get("star_check") if isinstance(grade.get("star_check"), dict) else {}
    if qtype == "behavioral_pbdi":
        if telem["we_heavy"] and star.get("individual_action") is False:
            sc = min(sc, 2)
        elif star.get("individual_action") is False and star.get("measurable_result") is False:
            sc = min(sc, 2)
    return max(1, min(5, sc))


def compute_interview_verdict(grades: "list[dict[str, Any]]") -> "tuple[str, float]":
    """Mechanical score combination (Campion Component #15) preventing halo bias across 3 answers.
    Returns (verdict_key 'forward'|'not yet', avg_bars_score)."""
    scores = [int(g.get("bars_score", 1)) for g in grades if isinstance(g, dict)]
    if not scores:
        return "not yet", 0.0
    avg = round(sum(scores) / float(len(scores)), 2)
    lo = min(scores)
    # Forward requires strong average AND no single catastrophic collapse (1/5) or two weak answers
    weak_cnt = sum(1 for s in scores if s <= 2)
    verdict = "forward" if (avg >= 3.3 and lo >= 2 and weak_cnt == 0) else "not yet"
    return verdict, avg


# ---- Pillar B: Street Epistemology CommitmentStore & Belief-Revision Governor ----

class CommitmentStore:
    """Tracks explicit commitments, stated grounds, and triggers across a Spectrum SE game (Walton & Krabbe 1995)."""

    def __init__(self) -> None:
        self.by_who: "dict[str, list[str]]" = {}
        self.triggers_hit: "dict[str, int]" = {}
        self.gaps_reached: "dict[str, list[str]]" = {}

    def record(self, who: str, tags: "dict[str, str]") -> None:
        c = (tags.get("commit") or "").strip()[:140]
        if c and c.lower() not in ("none", "n/a", "-"):
            lst = self.by_who.setdefault(who, [])
            if c not in lst:
                lst.append(c)
                if len(lst) > 4:
                    del lst[0]
        trig = (tags.get("trigger_hit") or "").lower()
        if trig.startswith("strong"):
            self.triggers_hit[who] = self.triggers_hit.get(who, 0) + 1
        gap = (tags.get("gap_reached") or "").strip()
        if gap.lower().startswith("direct"):
            self.gaps_reached.setdefault(who, []).append(gap[:100])

    def render(self) -> str:
        if not self.by_who:
            return ""
        lines = []
        for who, items in self.by_who.items():
            lines.append("- %s: %s" % (who, "; ".join(items)))
        return "Commitments on record:\n" + "\n".join(lines)

    def to_dict(self) -> "dict[str, Any]":
        return {
            "commitments": dict(self.by_who),
            "triggers_hit": dict(self.triggers_hit),
            "gaps_reached": dict(self.gaps_reached),
        }


def govern_participant_move(
    card: "dict[str, Any]",
    tags: "dict[str, str]",
    cur_line: int,
    proposed_toward: "int | None",
    neutral: int = 3,
) -> "tuple[int | None, str]":
    """Code-owned belief-revision guardrail (anti-sycophancy + Kahan/Wood-Porter realism).
    Returns (allowed_toward_delta_or_None, reason_note)."""
    if proposed_toward is None or proposed_toward == 0:
        return None, ""
    if not any(k in tags for k in ("gap_reached", "trigger_hit", "reflected_fairly")):
        # Legacy/mock turn without diagnostic headers: allow proposed move cleanly
        return proposed_toward, "legacy"

    gap = (tags.get("gap_reached") or "none").strip().lower()
    trig = (tags.get("trigger_hit") or "none").strip().lower()
    refl = (tags.get("reflected_fairly") or "yes").strip().lower()
    sturdy = bool(card.get("sturdy"))
    stake = str(card.get("identity_stake") or "medium").lower()

    # Determine whether proposed_toward moves toward Neutral or further out (entrenching)
    moving_in = (cur_line > neutral and proposed_toward < 0) or (cur_line < neutral and proposed_toward > 0)
    moving_out = (cur_line > neutral and proposed_toward > 0) or (cur_line < neutral and proposed_toward < 0)

    if moving_in:
        # Block sycophantic folding when no gap was actually reached
        if gap.startswith("none") or gap == "no":
            return None, "blocked sycophantic move (gap_reached=%s)" % gap
        if sturdy and not (gap.startswith("direct") or gap == "yes"):
            return None, "blocked premature move on sturdy card (gap_reached=%s)" % gap
        if refl.startswith("no") and stake == "high":
            return None, "blocked move without fair reflection on high-stake card"
        return proposed_toward, "earned step toward Neutral (%s)" % gap

    if moving_out:
        # Entrenchment only occurs when strongly triggered (Kahan 2013) or sturdy confidence reinforced
        if trig.startswith("strong") and stake in ("medium", "high"):
            return proposed_toward, "entrenched under strong trigger"
        if sturdy and gap.startswith("none"):
            return proposed_toward, "sturdy confidence reinforced"
        return None, "blocked unprovoked entrenchment"

    return proposed_toward, "neutral step"


# ---- Cross-Session Oral Reasoning & Performance Skill Store ----

SKILL_META: "list[tuple[str, str, str]]" = [
    ("clarity_and_definitions", "Clarity & terms", "Define key terms plainly with concrete examples."),
    ("warrants_and_evidence", "Warrants & proof", "Explain why your evidence actually supports your claim."),
    ("rebuttal_and_steelman", "Rebuttal", "Restate the strongest counterargument before answering it."),
    ("falsifiability_and_method", "Falsifiability", "State what observation would prove your thesis wrong."),
    ("epistemic_calibration", "Calibration", "Match your confidence to the strength of your reasons."),
    ("oars_inquiry_facilitation", "Inquiry & OARS", "Ask how people know; reflect accurately before probing."),
    ("structured_interview_star", "Structured STAR", "Lead with your answer (Pyramid) and hit every part."),
    ("individual_ownership_and_pacing", "Ownership & pace", "Use 'I' for your actions and finish cleanly inside 5 min."),
]

SKILL_KEYS = tuple(k for k, _, _ in SKILL_META)
SKILL_LABEL = {k: lbl for k, lbl, _ in SKILL_META}
SKILL_TIP = {k: tip for k, _, tip in SKILL_META}


class SkillRecord(TypedDict):
    ewma: float
    n: int
    last: float
    trend: str       # new | up | steady | down
    note: str


class SkillStore:
    """Persistent longitudinal oral-reasoning profile under app.data/skills.json."""

    def __init__(self, data_dir: str) -> None:
        self.path = os.path.join(data_dir, "skills.json")
        self.data = self._load()

    def _blank(self) -> "dict[str, Any]":
        return {
            "schema_version": 1,
            "sessions": {"spectrum": 0, "exam": 0, "interview": 0},
            "skills": {k: {"ewma": 0.0, "n": 0, "last": 0.0, "trend": "new", "note": ""} for k in SKILL_KEYS},
            "stances": [],
            "open_aporias": [],
            "rematches": [],
            "updated": 0,
        }

    def _load(self) -> "dict[str, Any]":
        base = self._blank()
        try:
            with open(self.path, encoding="utf-8") as f:
                raw = json.load(f)
            if isinstance(raw, dict):
                for k in ("sessions", "stances", "open_aporias", "rematches", "updated"):
                    if k in raw:
                        base[k] = raw[k]
                if isinstance(raw.get("skills"), dict):
                    for k in SKILL_KEYS:
                        if isinstance(raw["skills"].get(k), dict):
                            base["skills"][k].update(raw["skills"][k])
        except (OSError, ValueError):
            pass
        return base

    def save(self) -> None:
        os.makedirs(os.path.dirname(self.path), exist_ok=True)
        self.data["updated"] = int(time.time())
        tmp = self.path + ".tmp"
        try:
            with open(tmp, "w", encoding="utf-8") as f:
                json.dump(self.data, f, ensure_ascii=False, indent=1)
            os.replace(tmp, self.path)
        except OSError:
            pass

    def _update_skill(self, key: str, norm_0_4: float, note: str = "") -> None:
        """Update a skill on a common 1.0..4.0 scale via EWMA (alpha=0.35)."""
        if key not in self.data["skills"]:
            return
        rec = self.data["skills"][key]
        val = round(max(1.0, min(4.0, float(norm_0_4))), 2)
        n = int(rec.get("n") or 0)
        prev = float(rec.get("ewma") or 0.0)
        ewma = val if n == 0 else round(0.65 * prev + 0.35 * val, 2)
        trend = "new" if n == 0 else ("up" if val > prev + 0.25 else ("down" if val < prev - 0.25 else "steady"))
        rec["ewma"] = ewma
        rec["n"] = n + 1
        rec["last"] = val
        rec["trend"] = trend
        if note:
            rec["note"] = note[:140]

    def total_sessions(self) -> int:
        s = self.data.get("sessions") or {}
        return int(s.get("spectrum", 0)) + int(s.get("exam", 0)) + int(s.get("interview", 0))

    def record_exam(self, thesis: str, scores: "dict[str, int]", verdict: str, solo: str, aporia: str = "") -> None:
        self.data["sessions"]["exam"] = int(self.data["sessions"].get("exam", 0)) + 1
        mapping = {
            "clarity": "clarity_and_definitions",
            "warrants": "warrants_and_evidence",
            "rebuttal": "rebuttal_and_steelman",
            "method": "falsifiability_and_method",
        }
        for k, sk in mapping.items():
            if k in scores:
                self._update_skill(sk, float(scores[k]), "Exam: %s (%s)" % (verdict or "?", solo or "-"))
        if thesis and verdict in ("Not yet", "Passed with revisions"):
            rems = [r for r in self.data.get("rematches", []) if r.get("thesis") != thesis]
            rems.insert(0, {"thesis": thesis[:200], "verdict": verdict, "at": int(time.time())})
            self.data["rematches"] = rems[:8]
        elif thesis and verdict == "Passed":
            self.data["rematches"] = [r for r in self.data.get("rematches", []) if r.get("thesis") != thesis]
        if aporia:
            self.record_aporia(aporia, "exam", thesis)
        self.save()

    def record_interview(self, job: str, grades: "list[dict[str, Any]]", verdict: str) -> None:
        self.data["sessions"]["interview"] = int(self.data["sessions"].get("interview", 0)) + 1
        bars = [float(g.get("bars_score", 0)) for g in grades if isinstance(g, dict) and g.get("bars_score")]
        if bars:
            # Map 1..5 BARS cleanly onto 1..4 common skill scale
            avg_4 = 1.0 + (sum(bars) / len(bars) - 1.0) * 0.75
            self._update_skill("structured_interview_star", avg_4, "%s: %s" % (job[:40], verdict))
        own_scores = []
        for g in grades:
            if not isinstance(g, dict): continue
            t = g.get("telemetry") or {}
            sc = 4.0
            if t.get("cut"): sc -= 1.2
            if t.get("we_heavy"): sc -= 1.2
            if t.get("words", 0) < 40: sc -= 1.5
            own_scores.append(max(1.0, sc))
        if own_scores:
            self._update_skill("individual_ownership_and_pacing", sum(own_scores) / len(own_scores), job[:50])
        self.save()

    def record_spectrum(self, claim: str, scores: "dict[str, int]", stance: str = "", aporia: str = "") -> None:
        self.data["sessions"]["spectrum"] = int(self.data["sessions"].get("spectrum", 0)) + 1
        if "method" in scores:
            self._update_skill("oars_inquiry_facilitation", float(scores["method"]), claim[:50])
        if "reflection" in scores:
            self._update_skill("rebuttal_and_steelman", float(scores["reflection"]), claim[:50])
        if "calibration" in scores:
            self._update_skill("epistemic_calibration", float(scores["calibration"]), claim[:50])
        elif "depth" in scores:
            self._update_skill("epistemic_calibration", float(scores["depth"]), claim[:50])
        if stance in ("absolutist", "multiplist", "evaluativist"):
            st = list(self.data.get("stances") or [])
            st.append(stance)
            self.data["stances"] = st[-12:]
        if aporia:
            self.record_aporia(aporia, "spectrum", claim)
        self.save()

    def record_aporia(self, question: str, mode: str, context: str = "") -> None:
        q = " ".join((question or "").split())[:260]
        if not q: return
        aps = [a for a in self.data.get("open_aporias", []) if a.get("q") != q]
        aps.insert(0, {"q": q, "mode": mode, "context": context[:140], "at": int(time.time()), "built": False})
        self.data["open_aporias"] = aps[:10]

    def mark_aporia_built(self, question: str) -> None:
        for a in self.data.get("open_aporias", []):
            if a.get("q") == question:
                a["built"] = True
        self.save()

    def focus_edge(self) -> "tuple[str, str, float, str] | None":
        """Return (key, label, ewma, coaching_tip) for the weakest practiced skill, or None if no sessions yet."""
        practiced = [(k, r) for k, r in self.data["skills"].items() if int(r.get("n") or 0) > 0]
        if not practiced:
            return None
        k, r = min(practiced, key=lambda x: (float(x[1].get("ewma", 4.0)), -int(x[1].get("n", 0))))
        return k, SKILL_LABEL[k], float(r["ewma"]), SKILL_TIP[k]


# ---- 1-Tap Aporia -> ABVStudio Lesson Launcher (with transparent offline fallback) ----

def _studio_academy_base(app) -> str:
    if getattr(app, "preview", False):
        return ""
    cached = getattr(app, "_academy_base_cache", None)
    if cached is not None:
        return cached
    out = DEFAULT_STUDIO_ACADEMY
    for fn, key in (("voice.env", "ACADEMY_URL"), ("llm.env", "ACADEMY_URL"),
                    ("llm.env", "LLM_URL"), ("llm.env", "URL"), ("voice.env", "VOICE_URL")):
        try:
            u = (app.secret_env(fn, key) or "").strip()
        except Exception:
            u = ""
        if not u:
            continue
        if key == "ACADEMY_URL":
            out = u.rstrip("/")
            break
        m = _URL_ORIGIN_RE.match(u)
        if m:
            out = "%s://%s/academy" % (m.group(1), m.group(2))
            break
    try:
        app._academy_base_cache = out
    except Exception:
        pass
    return out


def send_aporia_to_academy(app, question: str, mode: str, context: str = "", on_done=None) -> None:
    """Always files the aporia in Academy's inbox (works 100% offline/without ABVStudio), AND when
    ABVStudio /academy/jobs/ask is reachable, queues a background lesson build immediately!"""
    q = " ".join((question or "").split())[:260]
    if not q:
        if on_done: on_done(False)
        return
    # 1. Always hand to Academy's inbox (guaranteed fallback + existing contract)
    app.hand("academy", {"kind": "question", "q": q, "from": "debate", "mode": mode})
    app.logm("debate: an aporia to the Academy (%s)" % mode)

    # 2. Best-effort fire-and-forget ABVStudio lesson creation (if Studio grant is live)
    base = _studio_academy_base(app)
    if not base:
        app.toast("In the Academy: Plato has your question")
        if on_done: on_done(False)
        return

    # Short clean title from the aporia question
    words = [w.strip(".,?!;:\"'") for w in q.split() if w.strip(".,?!;:\"'")]
    title = " ".join(words[:7])[:60] or "Debate question"
    brief = {
        "title": title,
        "question": q,
        "starting_edge": ("Uncovered during Debate (%s)%s" % (mode, (": " + context[:120]) if context else "")),
        "depth": "single",
        "mode": "understand",
        "queries": [q[:120]],
    }

    def got(r):
        if getattr(r, "ok", False):
            app.logm("debate: queued aporia lesson on Studio (%s)" % mode)
            app.toast("Building lesson on Studio · open Academy later")
            if on_done: on_done(True)
        else:
            app.toast("In the Academy: Plato has your question")
            if on_done: on_done(False)

    app.https("%s/jobs/ask" % base, got, method="POST", body={"brief": brief}, auth="keys", timeout=15)
