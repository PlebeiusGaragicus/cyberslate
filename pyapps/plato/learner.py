"""
learner.py — Deterministic Per-Objective Learner Model & Prerequisite DAG Engine for the Academy (Tier 2, 2026-12-09).

Implements the learner-model.schema.json design from docs/research-ai-tutor-pedagogy.md in pure Python:
- Tracks per-objective mastery bands (unseen | exposed | fragile | developing | mastered),
  timestamped evidence logs by modality (lesson, predict, check, apply, placement, oral_exam, review),
  and active vs. resolved misconceptions.
- Runs deterministic Knowledge Space Theory outer-fringe calculation over each course's compiled
  prerequisites DAG (unit_id / id), powering:
    1. 'Recommended next' outer-fringe highlighting on SeriesScreen,
    2. ZPD Diagnostic Placement ('Test out' / 'Already know this?') on LessonOverview,
    3. Just-in-time prerequisite detours when a learner struggles in talk.py.

Persists inside app.data/learner.json with automatic backwards-compatible migration from Tier 1 files.
"""
import json
import os
import re
import time
from typing import Any, TypedDict

BANDS = ("unseen", "exposed", "fragile", "developing", "mastered")
BAND_LABEL = {
    "unseen": "New",
    "exposed": "Seen",
    "fragile": "Fragile",
    "developing": "Developing",
    "mastered": "Mastered",
}
BAND_RANK = {"unseen": 0, "exposed": 1, "fragile": 1, "developing": 2, "mastered": 3}

STATUS_RANK = {"": 0, "explored": 1, "completed": 2, "mastered": 3}
MAX_EVIDENCE = 25
DELAYED_SECS = 12 * 3600   # >=12h between separate successful retrievals promotes developing -> mastered


class EvidenceItem(TypedDict, total=False):
    at: int
    modality: str      # lesson | predict | check | apply | placement | oral_exam | review
    verdict: str       # correct | partial | misconception | explained | passed | revisions | not_yet | good | again
    attempts: int
    solo: str
    rating: int


class ObjectiveRecord(TypedDict, total=False):
    key: str
    art_id: str
    obj_id: str
    bloom: str
    statement: str
    band: str
    evidence: "list[EvidenceItem]"
    active_misconceptions: "list[str]"
    resolved_misconceptions: "list[str]"
    updated: int


class UnitSummary(TypedDict):
    total: int
    mastered: int
    developing: int
    fragile: int
    exposed: int
    unseen: int
    satisfied: bool
    active_misconceptions: "list[str]"


def obj_key(art_id: str, obj_id: str) -> str:
    return "%s:%s" % (art_id, obj_id)


def _slug(s: str) -> str:
    return re.sub(r"[^a-z0-9]+", "-", (s or "").lower()).strip("-")


def art_objectives(art: dict) -> "list[dict]":
    """Normalized list of objectives for ART (synthesizes o1 from question for legacy v1 artifacts;
    empty for non-gated Book Overviews and CliffNotes chapters)."""
    if art.get("kind") == "overview" or art.get("order") == 0 or art.get("style") == "cliffnotes":
        return []
    objs = [o for o in (art.get("objectives") or []) if isinstance(o, dict) and o.get("id") and o.get("statement")]
    if objs:
        return objs
    q = (art.get("question") or art.get("title") or "").strip()
    return [{"id": "o1", "bloom": "understand", "statement": q}] if q else []


def step_objective_ids(art: dict, step: dict) -> "list[str]":
    """Objective ID(s) targeted by STEP (explicit step['objective'], else parent part's objectives, else all)."""
    oid = str(step.get("objective") or "").strip()
    if oid:
        return [oid]
    pidx = step.get("part")
    parts = art.get("parts") or []
    if isinstance(pidx, int) and 0 <= pidx < len(parts):
        pobjs = [str(x).strip() for x in (parts[pidx].get("objectives") or []) if str(x).strip()]
        if pobjs:
            return pobjs
    objs = art_objectives(art)
    return [objs[0]["id"]] if objs else []


def placement_questions(art: dict, limit: int = 2) -> "list[dict]":
    """Pick up to LIMIT diagnostic placement questions covering distinct objectives of ART."""
    parts = art.get("parts") or []
    part_by_id = {p.get("id", ""): idx for idx, p in enumerate(parts)}
    cands: "list[dict]" = []

    # 1. Prefer post-instruction 'check' / 'faded' pauses, then 'apply' pauses
    for prio, want_kind in ((0, "check"), (0, "faded"), (1, "apply")):
        for pi, p in enumerate(parts):
            pobjs = [str(x) for x in (p.get("objectives") or []) if x]
            for st in p.get("flow") or []:
                if not st.get("think") or st.get("kind") != want_kind:
                    continue
                oid = str(st.get("objective") or (pobjs[0] if pobjs else "o1"))
                cands.append({
                    "prio": prio,
                    "question": str(st["think"]).strip(),
                    "look_for": str(st.get("look_for") or "").strip(),
                    "misconceptions": list(st.get("misconceptions") or art.get("misconceptions") or []),
                    "hint": str(st.get("hint") or "").strip(),
                    "part_idx": pi,
                    "part_title": str(p.get("title") or ""),
                    "obj_id": oid,
                })

    # 2. Fallback to Socrates oral-exam questions (works for legacy v1 artifacts too)
    for k, sq in enumerate(art.get("socrates") or []):
        ask = str(sq.get("ask") or "").strip()
        if not ask:
            continue
        pnames = sq.get("parts") or []
        pi = part_by_id.get(pnames[0], 0) if pnames else 0
        oid = str(sq.get("objective") or ("o%d" % (k + 1)))
        cands.append({
            "prio": 2,
            "question": ask,
            "look_for": str(sq.get("look_for") or "").strip(),
            "misconceptions": list(art.get("misconceptions") or []),
            "hint": "",
            "part_idx": pi,
            "part_title": str(parts[pi].get("title") or "") if 0 <= pi < len(parts) else "",
            "obj_id": oid,
        })

    cands.sort(key=lambda x: (x["prio"], x["part_idx"]))
    picked: "list[dict]" = []
    seen_objs: "set[str]" = set()
    # First pass: distinct objectives
    for c in cands:
        if len(picked) >= limit:
            break
        if c["obj_id"] not in seen_objs:
            seen_objs.add(c["obj_id"])
            picked.append(c)
    # Second pass: fill remaining slots if unit had 1 objective with multiple checks
    for c in cands:
        if len(picked) >= limit:
            break
        if c not in picked:
            picked.append(c)
    return picked


def placement_prompt(art: dict, q: dict) -> str:
    """Compact Diagnose-Before-Speak prompt for grading a ZPD placement check on a modest local model."""
    mis = "; ".join(q.get("misconceptions") or [])
    return (
        "You are running a quick diagnostic placement check to see if an adult learner ALREADY understands this concept "
        "before taking the lesson \"%s\" (%s).\n\n"
        "Placement question: \"%s\"\n"
        "What genuine mastery looks like: %s\n"
        "%s\n"
        "GRADING RULES (strict, zero sycophancy):\n"
        "- If they clearly capture the real core mechanism in their own words: confirm briefly and emit VERDICT: correct.\n"
        "- If they only have part of it, give vague buzzwords, or say 'I don't know': be warm and brief, note what's "
        "missing without lecturing, and emit VERDICT: partial.\n"
        "- If they hold a misconception: kindly name the snag in one sentence (no fake praise!) and emit VERDICT: misconception.\n"
        "- Speak in 1 to 3 warm plain sentences (under 65 words, no markdown or bullets).\n\n"
        "OUTPUT FORMAT (strict — diagnose FIRST, then SPEAK:):\n"
        "VERDICT: correct | partial | misconception\n"
        "MISCONCEPTION: <short phrase, or none>\n"
        "SPEAK: <1 to 3 warm spoken sentences>\n"
        % (
            art.get("title", ""),
            art.get("question", ""),
            q["question"],
            q.get("look_for") or art.get("enduring_understanding") or "(accurate explanation of the core mechanism)",
            ("Common misconceptions to watch for: %s\n" % mis) if mis else "",
        )
    )


class LearnerStore:
    """Persistent learner model stored in app.data/learner.json (v2 per-objective + v1 compatible)."""

    def __init__(self, data_dir: str) -> None:
        self.path = os.path.join(data_dir, "learner.json")
        self.data: "dict[str, Any]" = self._blank()
        self.load()

    @staticmethod
    def _blank() -> "dict[str, Any]":
        return {
            "schema_version": 2,
            "last": {},
            "status": {},
            "answered": {},
            "skipped": {},
            "checks": {},
            "exams": {},
            "type": {},
            "objectives": {},
            "placement": {},
        }

    def load(self) -> None:
        self.data = self._blank()
        try:
            with open(self.path, encoding="utf-8") as f:
                raw = json.load(f)
            if isinstance(raw, dict):
                for k in ("last", "status", "answered", "skipped", "checks", "exams", "type", "objectives", "placement"):
                    if isinstance(raw.get(k), dict):
                        self.data[k] = raw[k]
        except (OSError, ValueError):
            pass

    def save(self) -> None:
        try:
            os.makedirs(os.path.dirname(self.path), exist_ok=True)
            with open(self.path + ".tmp", "w", encoding="utf-8") as f:
                json.dump(self.data, f, ensure_ascii=False, indent=1)
            os.replace(self.path + ".tmp", self.path)
        except OSError:
            pass

    # ---- Objective record helpers ----

    def _ensure_obj(self, art: dict, obj: dict, now: int) -> ObjectiveRecord:
        aid = art["id"]
        oid = str(obj["id"])
        k = obj_key(aid, oid)
        rec = self.data["objectives"].get(k)
        if not isinstance(rec, dict):
            # Backwards-compatible initial band from legacy v1 status if present
            st = str(self.data["status"].get(aid, ""))
            band = "mastered" if st == "mastered" else ("exposed" if st in ("explored", "completed") else "unseen")
            rec = {
                "key": k,
                "art_id": aid,
                "obj_id": oid,
                "bloom": str(obj.get("bloom") or "understand"),
                "statement": str(obj.get("statement") or ""),
                "band": band,
                "evidence": [],
                "active_misconceptions": [],
                "resolved_misconceptions": [],
                "updated": now,
            }
            self.data["objectives"][k] = rec
        else:
            rec["bloom"] = str(obj.get("bloom") or rec.get("bloom") or "understand")
            rec["statement"] = str(obj.get("statement") or rec.get("statement") or "")
            rec.setdefault("evidence", [])
            rec.setdefault("active_misconceptions", [])
            rec.setdefault("resolved_misconceptions", [])
        return rec  # type: ignore[return-value]

    def _add_evidence(self, rec: ObjectiveRecord, item: EvidenceItem) -> None:
        ev = rec.setdefault("evidence", [])
        ev.append(item)
        if len(ev) > MAX_EVIDENCE:
            del ev[:-MAX_EVIDENCE]
        rec["updated"] = int(item.get("at") or time.time())

    def _add_misconception(self, rec: ObjectiveRecord, misc: str) -> None:
        m = " ".join((misc or "").split()).strip()[:160]
        if not m or m.lower() in ("none", "n/a", "null", "-"):
            return
        act = rec.setdefault("active_misconceptions", [])
        if not any(x.lower() == m.lower() for x in act):
            act.append(m)

    def _resolve_misconceptions(self, rec: ObjectiveRecord) -> None:
        act = rec.get("active_misconceptions") or []
        if not act:
            return
        res = rec.setdefault("resolved_misconceptions", [])
        for m in act:
            if not any(x.lower() == m.lower() for x in res):
                res.append(m)
        rec["active_misconceptions"] = []

    def objective_of(self, art: dict, obj_id: str) -> ObjectiveRecord:
        objs = art_objectives(art)
        match = next((o for o in objs if o["id"] == obj_id), {"id": obj_id, "bloom": "understand", "statement": ""})
        return self._ensure_obj(art, match, int(time.time()))

    def status_of(self, aid: str) -> str:
        st = str(self.data["status"].get(aid, ""))
        return st if st in STATUS_RANK else ""

    def upgrade_status(self, aid: str, level: str) -> None:
        cur = self.status_of(aid)
        if STATUS_RANK.get(level, 0) > STATUS_RANK.get(cur, 0):
            self.data["status"][aid] = level
            self.save()

    def remove_artifact(self, aid: str) -> None:
        """Erase all stored mastery, answer, exam, and placement records for AID."""
        if not aid: return
        changed = False
        for k in ("status", "answered", "skipped", "checks", "exams", "placement"):
            d = self.data.get(k)
            if isinstance(d, dict) and aid in d:
                d.pop(aid, None)
                changed = True
        objs = self.data.get("objectives")
        if isinstance(objs, dict):
            pref = aid + ":"
            for k in [x for x in list(objs.keys()) if x.startswith(pref) or (isinstance(objs.get(x), dict) and objs[x].get("art_id") == aid)]:
                objs.pop(k, None)
                changed = True
        last = self.data.get("last")
        if isinstance(last, dict) and last.get("id") == aid:
            self.data["last"] = {}
            changed = True
        if changed:
            self.save()

    # ---- Pedagogical event recorders (deterministic mastery state machine) ----

    def record_exposed(self, art: dict, part_idx: int, now: "int | None" = None) -> None:
        """Mark objectives taught in PART_IDX as at least 'exposed'."""
        parts = art.get("parts") or []
        if not (0 <= part_idx < len(parts)):
            return
        t = int(time.time()) if now is None else int(now)
        pobjs = set(str(x) for x in (parts[part_idx].get("objectives") or []) if x)
        objs = art_objectives(art)
        targets = [o for o in objs if o["id"] in pobjs] if pobjs else objs[:1]
        changed = False
        for o in targets:
            rec = self._ensure_obj(art, o, t)
            if rec.get("band", "unseen") == "unseen":
                rec["band"] = "exposed"
                self._add_evidence(rec, {"at": t, "modality": "lesson", "verdict": "exposed"})
                changed = True
        if changed:
            self.save()

    def record_check(self, art: dict, step: dict, outcome: dict, now: "int | None" = None) -> None:
        """Update per-objective mastery from a Thinking Pause outcome in talk.py."""
        t = int(time.time()) if now is None else int(now)
        oids = step_objective_ids(art, step)
        if not oids:
            return
        objs = {o["id"]: o for o in art_objectives(art)}
        verdict = str(outcome.get("verdict") or "")
        attempts = int(outcome.get("attempts") or 1)
        fragile = bool(outcome.get("fragile") or False)
        misc = str(outcome.get("misconception") or "")
        modality = str(step.get("kind") or "check")

        for oid in oids:
            o = objs.get(oid) or {"id": oid, "bloom": "understand", "statement": ""}
            rec = self._ensure_obj(art, o, t)
            cur = str(rec.get("band") or "unseen")
            prev_ok = [
                e for e in (rec.get("evidence") or [])
                if e.get("modality") in ("check", "apply", "review", "oral_exam")
                and e.get("verdict") in ("correct", "passed", "good")
                and (t - int(e.get("at") or 0)) >= DELAYED_SECS
            ]
            self._add_evidence(rec, {"at": t, "modality": modality, "verdict": verdict, "attempts": attempts})
            if modality == "predict":
                if cur == "unseen":
                    rec["band"] = "exposed"
            elif verdict == "correct":
                self._resolve_misconceptions(rec)
                if cur == "mastered" or prev_ok:
                    rec["band"] = "mastered"
                else:
                    rec["band"] = "developing"
            elif fragile or verdict == "explained":
                rec["band"] = "fragile"
                self._add_misconception(rec, misc)
            elif verdict in ("partial", "misconception"):
                if cur == "unseen":
                    rec["band"] = "exposed"
                self._add_misconception(rec, misc)
        self.save()

    def record_review(self, art_id: str, obj_id: str, rating: int, now: "int | None" = None) -> None:
        """Update objective mastery from an FSRS spaced-review card rating (1=Again..4=Easy)."""
        if not art_id or not obj_id:
            return
        t = int(time.time()) if now is None else int(now)
        k = obj_key(art_id, obj_id)
        rec = self.data["objectives"].get(k)
        if not isinstance(rec, dict):
            rec = {
                "key": k, "art_id": art_id, "obj_id": obj_id,
                "bloom": "understand", "statement": "", "band": "developing",
                "evidence": [], "active_misconceptions": [], "resolved_misconceptions": [], "updated": t,
            }
            self.data["objectives"][k] = rec
        cur = str(rec.get("band") or "developing")
        v = "again" if rating <= 1 else ("hard" if rating == 2 else "good")
        self._add_evidence(rec, {"at": t, "modality": "review", "verdict": v, "rating": int(rating)})
        if rating <= 1:
            rec["band"] = "fragile"
        elif rating >= 3:
            self._resolve_misconceptions(rec)
            if cur in ("developing", "mastered"):
                rec["band"] = "mastered"
            else:
                rec["band"] = "developing"
        elif rating == 2 and cur == "unseen":
            rec["band"] = "developing"
        self.save()

    def record_exam(self, art: dict, verdict: str, solo: str = "", now: "int | None" = None) -> None:
        """Update all objectives of ART from a Debate Oral Exam verdict & SOLO classification."""
        t = int(time.time()) if now is None else int(now)
        v = (verdict or "").strip()
        v_norm = "passed" if v == "Passed" else ("revisions" if "revision" in v.lower() else "not_yet")
        for o in art_objectives(art):
            rec = self._ensure_obj(art, o, t)
            cur = str(rec.get("band") or "unseen")
            self._add_evidence(rec, {"at": t, "modality": "oral_exam", "verdict": v_norm, "solo": solo})
            if v_norm == "passed":
                rec["band"] = "mastered"
                self._resolve_misconceptions(rec)
            elif v_norm == "revisions":
                if cur in ("unseen", "exposed"):
                    rec["band"] = "developing"
            else:
                if cur != "mastered":
                    rec["band"] = "fragile"
        self.save()

    def record_placement(self, art: dict, results: "list[dict]", now: "int | None" = None) -> "tuple[bool, int]":
        """Apply ZPD Diagnostic Placement results for ART.
        Returns (passed_all, first_missed_part_idx)."""
        t = int(time.time()) if now is None else int(now)
        objs = {o["id"]: o for o in art_objectives(art)}
        n_ok = 0
        first_missed_part = 0
        saw_miss = False

        for r in results:
            oid = str(r.get("obj_id") or "o1")
            v = str(r.get("verdict") or "partial")
            misc = str(r.get("misconception") or "")
            o = objs.get(oid) or {"id": oid, "bloom": "understand", "statement": ""}
            rec = self._ensure_obj(art, o, t)
            self._add_evidence(rec, {"at": t, "modality": "placement", "verdict": v})
            if v == "correct":
                n_ok += 1
                rec["band"] = "mastered"
                self._resolve_misconceptions(rec)
            else:
                if not saw_miss:
                    saw_miss = True
                    first_missed_part = int(r.get("part_idx") or 0)
                if rec.get("band", "unseen") == "unseen":
                    rec["band"] = "exposed"
                if misc:
                    self._add_misconception(rec, misc)

        passed = bool(results) and (n_ok == len(results))
        if passed:
            for o in art_objectives(art):
                rec = self._ensure_obj(art, o, t)
                rec["band"] = "mastered"
                self._resolve_misconceptions(rec)
            self.upgrade_status(art["id"], "mastered")
        self.data["placement"][art["id"]] = {
            "passed": passed,
            "score": n_ok,
            "total": len(results),
            "missed_part": first_missed_part if saw_miss else -1,
            "at": t,
        }
        self.save()
        return passed, first_missed_part

    # ---- Summaries & Prerequisite DAG (Knowledge Space Theory) ----

    def unit_summary(self, art: dict) -> UnitSummary:
        objs = art_objectives(art)
        counts = {"mastered": 0, "developing": 0, "fragile": 0, "exposed": 0, "unseen": 0}
        miscs: "list[str]" = []
        now = int(time.time())
        for o in objs:
            rec = self._ensure_obj(art, o, now)
            b = str(rec.get("band") or "unseen")
            counts[b if b in counts else "unseen"] += 1
            for m in rec.get("active_misconceptions") or []:
                if m not in miscs:
                    miscs.append(m)
        tot = len(objs)
        st = self.status_of(art["id"])
        is_light = (art.get("kind") == "overview" or art.get("order") == 0 or art.get("style") == "cliffnotes")
        # Satisfied if completed/mastered (or explored for Overview/CliffNotes) OR >=half of objectives developing/mastered
        satisfied = (st in ("completed", "mastered")) or (is_light and st == "explored") or (
            tot > 0 and counts["fragile"] == 0 and (counts["mastered"] + counts["developing"]) >= max(1, (tot + 1) // 2)
        )
        return {
            "total": tot,
            "mastered": counts["mastered"],
            "developing": counts["developing"],
            "fragile": counts["fragile"],
            "exposed": counts["exposed"],
            "unseen": counts["unseen"],
            "satisfied": satisfied,
            "active_misconceptions": miscs,
        }

    def resolve_prereqs(self, art: dict, shelf_arts: "list[dict]") -> "list[dict]":
        """Resolve ART['prerequisites'] (unit_id, artifact id, or slug) against SHELF_ARTS."""
        raw = [str(p).strip() for p in (art.get("prerequisites") or []) if str(p).strip()]
        if not raw:
            return []
        by_key: "dict[str, dict]" = {}
        for a in shelf_arts:
            if a["id"] == art["id"]:
                continue
            by_key[a["id"]] = a
            if a.get("unit_id"):
                by_key[str(a["unit_id"])] = a
            by_key[_slug(a.get("title", ""))] = a
        out: "list[dict]" = []
        seen: "set[str]" = set()
        for p in raw:
            hit = by_key.get(p) or by_key.get(_slug(p))
            if hit is None:
                # Fallback: substring match on artifact id or unit_id
                pl = _slug(p)
                for a in shelf_arts:
                    if a["id"] != art["id"] and (pl in _slug(a["id"]) or pl in _slug(a.get("title", ""))):
                        hit = a
                        break
            if hit is not None and hit["id"] not in seen:
                seen.add(hit["id"])
                out.append(hit)
        return out

    def missing_prereqs(self, art: dict, shelf_arts: "list[dict]") -> "list[dict]":
        return [pa for pa in self.resolve_prereqs(art, shelf_arts) if not self.unit_summary(pa)["satisfied"]]

    def detour_prereq(self, art: dict, shelf_arts: "list[dict]") -> "dict | None":
        """Best prerequisite unit to offer as a just-in-time detour when struggling on ART."""
        prereqs = self.resolve_prereqs(art, shelf_arts)
        if not prereqs:
            return None
        # Prefer an unsatisfied or fragile prerequisite; otherwise the immediate direct prerequisite
        for pa in reversed(prereqs):
            s = self.unit_summary(pa)
            if not s["satisfied"] or s["fragile"] > 0:
                return pa
        return prereqs[-1]

    def outer_fringe(self, shelf_arts: "list[dict]") -> "list[dict]":
        """Knowledge Space Theory outer fringe: unfinished units whose prerequisites are all satisfied."""
        ordered = sorted(shelf_arts, key=lambda a: a.get("order", 99))
        fringe: "list[dict]" = []
        for a in ordered:
            if self.unit_summary(a)["satisfied"]:
                continue
            if not self.missing_prereqs(a, ordered):
                fringe.append(a)
        return fringe

    def recommended_next(self, shelf_arts: "list[dict]") -> "dict | None":
        """The single highest-priority next lesson on the learner's outer fringe."""
        fr = self.outer_fringe(shelf_arts)
        if fr:
            return fr[0]
        ordered = sorted(shelf_arts, key=lambda a: a.get("order", 99))
        for a in ordered:
            if not self.unit_summary(a)["satisfied"]:
                return a
        return None
