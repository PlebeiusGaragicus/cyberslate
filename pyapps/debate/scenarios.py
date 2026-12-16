"""
scenarios.py — Debate Scenarios ("Sittings"), Saved Threads & Offline Walk "Takes".

Mirrors Academy's fire-and-forget Studio compiler + offline playback architecture for oral practice:
  - ScenarioStore: manages local + Studio-synced scenarios under app.data/scenarios/<sid>/, seeds the 4 curated
    starters (starters.py), pulls AI-generated e-ink room scenes (scene.jpg) + pre-rendered Kokoro question audio
    (audio/*.mp3) for 100% offline walks, uploads offline recorded WAV takes back to ABVStudio /debate for Whisper
    transcription + blind rubric/checklist grading + debrief TTS, and falls back transparently to on-device
    app.transcribe + app.llm_turn when no ABVStudio backend is configured.
  - ScenariosScreen:      Library of saved scenarios & threads with e-ink scene thumbnails, status & '+ New' button.
  - ScenarioDetailScreen: Saved thread view (like a chat thread in Agents) with room scene banner, Walk Take /
                          Live Dialogue buttons, chronological Take 1 -> Take 2 history, and popup delete confirm.
  - WalkRunScreen:        Full-screen offline walk recorder (zero accidental tap-outside pop-outs), room scene banner,
                          pre-cached voice playback (with built-in offline app.speak fallback), animated glyph,
                          countdown timer, question parts checklist, and local WAV capture.
  - TakeReviewScreen:     Archetype-aware scorecard (BARS 3-pill / NREMT Critical Checklist / Socratic 4-pill SOLO),
                          playable debrief audio, transcript view, 1-tap Take N+1 retry, and Aporia -> Academy button.
"""
import json
import os
import re
import time
from typing import Any

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT,
    MARGIN, PALE, RIGHT, SANS, SEMI, WHITE, Draw, Ev,
)

import skills
import stage

W = DW - 2 * MARGIN
_SAFE_SEG = re.compile(r"^[A-Za-z0-9_.-]+$")


def _url_quote(s: str) -> str:
    if _SAFE_SEG.match(s):
        return s
    import urllib.parse
    return urllib.parse.quote(s, safe="")

ARCH_LABEL = {
    "oral_board": "ORAL BOARD",
    "protocol_drill": "PROTOCOL DRILL",
    "socratic_prompt": "SOCRATIC",
}
ARCH_TILE = {
    "oral_board": "BOARD",
    "protocol_drill": "DRILL",
    "socratic_prompt": "SOCRATES",
}

# ---- Atomic local storage & ABVStudio sync ----

def _atomic_json(path: str, obj: Any) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(obj, f, ensure_ascii=False, indent=1)
    os.replace(tmp, path)


def _read_json(path: str) -> Any:
    if not os.path.isfile(path):
        return None
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


class ScenarioStore:
    """Manages local + ABVStudio-synced Debate Scenarios and Takes under <data>/scenarios/."""

    def __init__(self, data_dir: str) -> None:
        self.root = os.path.join(data_dir, "scenarios")
        self.active_take_id: "str | None" = None
        os.makedirs(self.root, exist_ok=True)
        if not self._has_real_scenarios():
            self._seed_starters()

    def _has_real_scenarios(self) -> bool:
        if not os.path.isdir(self.root):
            return False
        for name in os.listdir(self.root):
            m = _read_json(os.path.join(self.sdir(name), "meta.json"))
            if isinstance(m, dict) and not m.get("starter"):
                return True
        return False

    def prune_unused_starters(self) -> int:
        """Remove untouched built-in text-only starter packs once real Studio scenarios exist."""
        if not self._has_real_scenarios() or not os.path.isdir(self.root):
            return 0
        removed = 0
        for name in list(os.listdir(self.root)):
            d = self.sdir(name)
            m = _read_json(os.path.join(d, "meta.json"))
            if isinstance(m, dict) and m.get("starter"):
                if not self.list_takes(name):
                    import shutil
                    shutil.rmtree(d, ignore_errors=True)
                    removed += 1
        return removed

    def _seed_starters(self) -> None:
        import starters
        base_t = time.time() - 1000.0
        for idx, sc in enumerate(starters.STARTERS):
            sid = sc["id"]
            d = self.sdir(sid)
            if os.path.isfile(os.path.join(d, "meta.json")):
                continue
            os.makedirs(d, exist_ok=True)
            now = base_t - idx * 10.0
            meta = {
                "id": sid,
                "remote_id": "",
                "starter": True,
                "title": sc["title"],
                "subtitle": sc.get("subtitle", ""),
                "archetype": sc.get("archetype", "oral_board"),
                "setting": sc.get("setting", ""),
                "status": "ready",
                "note": "Built-in · ready offline",
                "error": "",
                "has_scene": False,
                "audio_files": [],
                "created": now,
                "updated": now,
            }
            _atomic_json(os.path.join(d, "meta.json"), meta)
            _atomic_json(os.path.join(d, "scenario.json"), sc)

    def sdir(self, sid: str) -> str:
        return os.path.join(self.root, sid)

    def tdir(self, sid: str, tid: str) -> str:
        return os.path.join(self.sdir(sid), "takes", tid)

    def scene_path(self, sid: str) -> str:
        p = os.path.join(self.sdir(sid), "scene.jpg")
        return p if os.path.isfile(p) else ""

    def audio_path(self, sid: str, name: str) -> str:
        p = os.path.join(self.sdir(sid), "audio", name)
        return p if os.path.isfile(p) else ""

    def list_scenarios(self) -> "list[dict[str, Any]]":
        out = []
        if not os.path.isdir(self.root):
            return out
        for name in os.listdir(self.root):
            d = self.sdir(name)
            m = _read_json(os.path.join(d, "meta.json"))
            if not isinstance(m, dict):
                continue
            m = dict(m)
            m["id"] = m.get("id") or name
            m["has_scene"] = bool(self.scene_path(name))
            adir = os.path.join(d, "audio")
            m["audio_files"] = sorted(os.listdir(adir)) if os.path.isdir(adir) else []
            takes = self.list_takes(name)
            m["takes"] = takes
            m["take_count"] = len(takes)
            m["latest_take"] = takes[0] if takes else None
            out.append(m)
        # Active/custom & recently practiced first; untouched starters below
        out.sort(key=lambda x: (
            0 if not x.get("starter") or x.get("take_count", 0) > 0 else 1,
            -float(x.get("updated") or x.get("created") or 0),
        ))
        return out

    def get_meta(self, sid: str) -> "dict[str, Any] | None":
        m = _read_json(os.path.join(self.sdir(sid), "meta.json"))
        return m if isinstance(m, dict) else None

    def get_scenario(self, sid: str) -> "dict[str, Any] | None":
        sc = _read_json(os.path.join(self.sdir(sid), "scenario.json"))
        return sc if isinstance(sc, dict) else None

    def save_meta(self, sid: str, meta: dict) -> None:
        meta["updated"] = time.time()
        _atomic_json(os.path.join(self.sdir(sid), "meta.json"), meta)

    def save_scenario(self, sid: str, meta: dict, sc: dict) -> None:
        os.makedirs(self.sdir(sid), exist_ok=True)
        _atomic_json(os.path.join(self.sdir(sid), "scenario.json"), sc)
        self.save_meta(sid, meta)

    def delete_scenario(self, sid: str) -> None:
        import shutil
        shutil.rmtree(self.sdir(sid), ignore_errors=True)

    def delete_take(self, sid: str, tid: str) -> None:
        import shutil
        shutil.rmtree(self.tdir(sid, tid), ignore_errors=True)

    def list_takes(self, sid: str) -> "list[dict[str, Any]]":
        troot = os.path.join(self.sdir(sid), "takes")
        if not os.path.isdir(troot):
            return []
        out = []
        for name in list(os.listdir(troot)):
            td = os.path.join(troot, name)
            tm = _read_json(os.path.join(td, "take.json"))
            if isinstance(tm, dict):
                tm = dict(tm)
                tid = tm.get("id") or name
                tm["id"] = tid
                # Sanitize any stale recording/in_progress takes left from a crash or abandoned walk
                if tm.get("status") in ("recording", "in_progress") and tid != self.active_take_id:
                    ans = tm.get("answers") or []
                    if not ans:
                        import shutil
                        shutil.rmtree(td, ignore_errors=True)
                        continue
                    tm["status"] = "pending_upload"
                    tm["note"] = "Partial (%d recorded) · tap to grade" % len(ans)
                    _atomic_json(os.path.join(td, "take.json"), tm)
                tm["has_debrief_audio"] = os.path.isfile(os.path.join(td, "debrief.mp3"))
                out.append(tm)
        out.sort(key=lambda x: (int(x.get("take_num") or 0), float(x.get("created") or 0)), reverse=True)
        return out

    def get_take(self, sid: str, tid: str) -> "dict[str, Any] | None":
        tm = _read_json(os.path.join(self.tdir(sid, tid), "take.json"))
        if isinstance(tm, dict):
            tm["has_debrief_audio"] = os.path.isfile(os.path.join(self.tdir(sid, tid), "debrief.mp3"))
            return tm
        return None

    def next_take_draft(self, sid: str, mode: str = "offline") -> "dict[str, Any]":
        """Allocate a Take id & take_num in memory without writing an empty take.json to disk yet."""
        existing = self.list_takes(sid)
        tnum = max((int(t.get("take_num") or 0) for t in existing), default=0) + 1
        import secrets
        tid = "t-" + secrets.token_hex(6)
        now = time.time()
        return {
            "id": tid,
            "remote_id": "",
            "scenario_id": sid,
            "take_num": tnum,
            "mode": mode,
            "status": "in_progress",
            "note": "In progress…",
            "error": "",
            "answers": [],
            "grades": [],
            "checklist_result": None,
            "socratic_result": None,
            "verdict": "",
            "score_label": "",
            "debrief": "",
            "aporia": "",
            "follow_up_question": "",
            "created": now,
            "updated": now,
        }

    def create_take(self, sid: str, mode: str = "offline") -> "dict[str, Any]":
        take = self.next_take_draft(sid, mode=mode)
        os.makedirs(self.tdir(sid, take["id"]), exist_ok=True)
        self.save_take(sid, take["id"], take)
        return take

    def save_take(self, sid: str, tid: str, take: dict) -> None:
        take["updated"] = time.time()
        _atomic_json(os.path.join(self.tdir(sid, tid), "take.json"), take)
        m = self.get_meta(sid)
        if m:
            self.save_meta(sid, m)

    def pending_takes(self) -> "list[tuple[str, str]]":
        out = []
        for sc in self.list_scenarios():
            for t in sc.get("takes") or []:
                if t.get("status") in ("pending_upload", "uploading", "queued", "transcribing", "grading", "voicing"):
                    out.append((sc["id"], t["id"]))
        return out


# ---- ABVStudio Background Sync + Local On-Device Grading Fallback ----

class ScenarioSync:
    """Syncs Scenarios, e-ink scene art, offline voice packs, and offline Walk Takes with ABVStudio
    (falling back seamlessly to local on-device transcription + LLM grading when no Studio server exists)."""

    def __init__(self, app) -> None:
        self.app = app
        self.store = ScenarioStore(app.data)
        self._syncing = False
        self._last_sync = 0.0
        self._inflight: "set[str]" = set()
        self._listeners: "list[Any]" = []

    def notify(self) -> None:
        for fn in list(self._listeners):
            try:
                fn()
            except Exception:
                pass
        try:
            self.app.redraw()
        except Exception:
            pass

    def base(self) -> str:
        return skills.studio_debate_base(self.app)

    def sync(self, on_done=None, force: bool = False) -> None:
        base = self.base()
        if not base or self._syncing:
            if on_done:
                on_done(False)
            return
        # Avoid hammering Studio on rapid back/forth screen navigation unless forced or work is pending
        if not force and self._last_sync > 0 and (time.monotonic() - self._last_sync) < 15.0:
            if not self.store.pending_takes():
                if on_done:
                    on_done(False)
                return
        self._syncing = True

        def got(r):
            self._syncing = False
            if not r.ok:
                if on_done:
                    on_done(False)
                return
            self._last_sync = time.monotonic()
            try:
                data = r.json()
                items = data.get("scenarios") if isinstance(data, dict) else []
            except Exception:
                items = []
            mirrored = 0
            changed = False
            for item in items or []:
                if isinstance(item, dict) and item.get("id"):
                    if self._mirror_remote(base, item):
                        changed = True
                    mirrored += 1
            if mirrored > 0:
                if self.store.prune_unused_starters() > 0:
                    changed = True
            self.process_pending_takes()
            if changed:
                self.notify()
            if on_done:
                on_done(True)

        self.app.https("%s/scenarios" % base, got, method="GET", auth="keys", timeout=20)

    def _mirror_remote(self, base: str, item: dict) -> bool:
        rid = str(item["id"])
        sid = "srv-" + rid
        d = self.store.sdir(sid)
        os.makedirs(d, exist_ok=True)
        old = self.store.get_meta(sid) or {}
        meta = {
            "id": sid,
            "remote_id": rid,
            "starter": False,
            "title": str(item.get("title") or old.get("title") or "Scenario"),
            "subtitle": str(item.get("subtitle") or old.get("subtitle") or ""),
            "archetype": str(item.get("archetype") or old.get("archetype") or "oral_board"),
            "setting": str(item.get("setting") or old.get("setting") or ""),
            "status": str(item.get("status") or "ready"),
            "note": str(item.get("note") or ""),
            "error": str(item.get("error") or ""),
            "has_scene": bool(item.get("has_scene")),
            "audio_files": list(item.get("audio_files") or []),
            "created": float(item.get("created") or old.get("created") or time.time()),
            "updated": float(item.get("updated") or old.get("updated") or time.time()),
        }
        changed = any(
            old.get(k) != meta[k]
            for k in ("title", "subtitle", "archetype", "setting", "status", "note", "error", "has_scene", "audio_files", "updated")
        ) or not old
        if changed:
            _atomic_json(os.path.join(d, "meta.json"), meta)

        # Fetch full scenario.json when ready and missing locally
        if meta["status"] == "ready" and not os.path.isfile(os.path.join(d, "scenario.json")):
            self._fetch_scenario_json(base, rid, sid)

        # Fetch e-ink scene.jpg when available and missing locally
        if meta["has_scene"] and not self.store.scene_path(sid):
            self._fetch_file(base, "%s/scenarios/%s/scene" % (base, rid), os.path.join(d, "scene.jpg"), "scene:" + rid)

        # Fetch offline audio pack clips incrementally
        for af in meta["audio_files"]:
            dst = os.path.join(d, "audio", af)
            if not os.path.isfile(dst):
                self._fetch_file(
                    base, "%s/scenarios/%s/audio/%s" % (base, rid, _url_quote(af)),
                    dst, "aud:%s:%s" % (rid, af),
                )

        # Pull newly graded remote takes
        for rt in item.get("takes") or []:
            rtid = str(rt.get("id") or "")
            if not rtid:
                continue
            local_t = self._find_take_by_remote(sid, rtid)
            if rt.get("status") == "graded" and (not local_t or local_t.get("status") != "graded"):
                self._fetch_take(base, rid, sid, rtid, local_t["id"] if local_t else ("srv-" + rtid))
        return changed

    def _find_take_by_remote(self, sid: str, rtid: str) -> "dict | None":
        for t in self.store.list_takes(sid):
            if t.get("remote_id") == rtid or t.get("id") == "srv-" + rtid:
                return t
        return None

    def _fetch_scenario_json(self, base: str, rid: str, sid: str) -> None:
        key = "sc:" + rid
        if key in self._inflight:
            return
        self._inflight.add(key)

        def got(r):
            self._inflight.discard(key)
            if not r.ok:
                return
            try:
                data = r.json()
                sc = data.get("scenario")
                if isinstance(sc, dict):
                    _atomic_json(os.path.join(self.store.sdir(sid), "scenario.json"), sc)
                    self.notify()
            except Exception:
                pass

        self.app.https("%s/scenarios/%s" % (base, rid), got, method="GET", auth="keys", timeout=20)

    def _fetch_file(self, _base: str, url: str, dst: str, key: str) -> None:
        if key in self._inflight:
            return
        self._inflight.add(key)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        tmp = dst + ".dl"

        def got(r):
            self._inflight.discard(key)
            if r.ok and os.path.isfile(tmp) and os.path.getsize(tmp) > 0:
                try:
                    os.replace(tmp, dst)
                    self.notify()
                    return
                except OSError:
                    pass
            try:
                if os.path.exists(tmp):
                    os.remove(tmp)
            except OSError:
                pass

        self.app.https(url, got, method="GET", save=tmp, auth="keys", timeout=45)

    def _fetch_take(self, base: str, rid: str, sid: str, rtid: str, local_tid: str) -> None:
        key = "tk:%s:%s" % (rid, rtid)
        if key in self._inflight:
            return
        self._inflight.add(key)

        def got(r):
            self._inflight.discard(key)
            if not r.ok:
                return
            try:
                t = r.json()
                if not isinstance(t, dict):
                    return
            except Exception:
                return
            t["id"] = local_tid
            t["remote_id"] = rtid
            t["scenario_id"] = sid
            self.store.save_take(sid, local_tid, t)
            if t.get("has_debrief_audio"):
                dst = os.path.join(self.store.tdir(sid, local_tid), "debrief.mp3")
                if not os.path.isfile(dst):
                    self._fetch_file(base, "%s/scenarios/%s/takes/%s/debrief.mp3" % (base, rid, rtid),
                                     dst, "deb:%s:%s" % (rid, rtid))
            self._record_skills_from_take(sid, t)
            self.app.toast("Graded: %s" % (t.get("score_label") or t.get("verdict") or "Take ready"))
            self.notify()

        self.app.https("%s/scenarios/%s/takes/%s" % (base, rid, rtid), got, method="GET", auth="keys", timeout=20)

    def _record_skills_from_take(self, sid: str, take: dict) -> None:
        if take.get("_skills_recorded"):
            return
        sc = self.store.get_scenario(sid) or {}
        arch = sc.get("archetype") or "oral_board"
        st = skills.SkillStore(self.app.data)
        try:
            if arch == "oral_board" and take.get("grades"):
                st.record_interview(sc.get("title", "Oral board"), take["grades"],
                                    "forward" if "forward" in str(take.get("verdict", "")).lower() else "not yet")
            elif arch == "socratic_prompt" and isinstance(take.get("socratic_result"), dict):
                sr = take["socratic_result"]
                st.record_exam(sc.get("title", "Socratic prompt"), sr.get("scores") or {},
                               take.get("verdict", ""), sr.get("solo", ""), take.get("aporia", ""))
            elif arch == "protocol_drill" and isinstance(take.get("checklist_result"), dict):
                cr = take["checklist_result"]
                pct = float(cr.get("pct") or 0)
                sc4 = max(1.0, min(4.0, 1.0 + (pct / 100.0) * 3.0))
                if cr.get("critical_misses"):
                    sc4 = min(sc4, 2.0)
                st._update_skill("structured_interview_star", sc4, "%s: %s" % (sc.get("title", "Drill")[:36], take.get("verdict", "")))
                if take.get("aporia"):
                    st.record_aporia(take["aporia"], "protocol", sc.get("title", ""))
                st.save()
            take["_skills_recorded"] = True
            self.store.save_take(sid, take["id"], take)
        except Exception:
            pass

    # ---- Upload & Grade Pending Offline Takes ----

    def process_pending_takes(self) -> None:
        for sid, tid in self.store.pending_takes():
            self.grade_or_upload_take(sid, tid)

    def grade_or_upload_take(self, sid: str, tid: str) -> None:
        key = "grade:%s:%s" % (sid, tid)
        if key in self._inflight:
            return
        meta = self.store.get_meta(sid) or {}
        take = self.store.get_take(sid, tid)
        if not take or take.get("status") == "graded":
            return
        rid = str(meta.get("remote_id") or "")
        base = self.base()
        # Studio-backed scenario: upload offline WAVs to Studio & let Whisper + Qwen4 + Kokoro grade in background!
        if base and rid:
            if take.get("remote_id") and take.get("status") in ("queued", "transcribing", "grading", "voicing"):
                self._fetch_take(base, rid, sid, take["remote_id"], tid)
                return
            self._upload_take_to_studio(base, rid, sid, tid, key)
            return
        # Built-in starter or offline-from-Studio: grade directly via app.transcribe + app.llm_turn!
        self._grade_take_locally(sid, tid, key)

    def _upload_take_to_studio(self, base: str, rid: str, sid: str, tid: str, key: str) -> None:
        self._inflight.add(key)
        take = self.store.get_take(sid, tid)
        if not take:
            self._inflight.discard(key)
            return
        take["status"] = "uploading"
        take["note"] = "Uploading take to ABVStudio…"
        self.store.save_take(sid, tid, take)
        self.notify()

        answers = list(take.get("answers") or [])
        pre_answers = [
            {"q_idx": int(a.get("q_idx", i)), "seconds": int(a.get("seconds", 0)),
             "cut": bool(a.get("cut", False)), "transcript": str(a.get("transcript") or "")}
            for i, a in enumerate(answers) if a.get("transcript")
        ]

        def created(r):
            if not r.ok:
                self._inflight.discard(key)
                take["status"] = "pending_upload"
                take["note"] = "Waiting for Wi-Fi / Studio…"
                self.store.save_take(sid, tid, take)
                self.notify()
                return
            try:
                rtid = str(r.json().get("id") or "")
            except Exception:
                rtid = ""
            if not rtid:
                self._inflight.discard(key)
                return
            take["remote_id"] = rtid
            self.store.save_take(sid, tid, take)
            wav_items = [a for a in answers if a.get("audio_file") and not a.get("transcript")]
            self._upload_next_wav(base, rid, rtid, sid, tid, wav_items, 0, key)

        self.app.https("%s/scenarios/%s/takes" % (base, rid), created, method="POST",
                       body={"mode": take.get("mode", "offline"), "answers": pre_answers}, auth="keys", timeout=20)

    def _upload_next_wav(self, base: str, rid: str, rtid: str, sid: str, tid: str,
                         wav_items: list, idx: int, key: str) -> None:
        if idx >= len(wav_items):
            def kicked(r):
                self._inflight.discard(key)
                take = self.store.get_take(sid, tid)
                if take:
                    if r.ok:
                        take["status"] = "grading"
                        take["note"] = "Studio is transcribing & grading…"
                        self.app.logm("debate: take %s queued for Studio grading" % tid)
                    else:
                        take["status"] = "pending_upload"
                        take["note"] = "Grade start failed · tap to retry"
                    self.store.save_take(sid, tid, take)
                    self.notify()
            self.app.https("%s/scenarios/%s/takes/%s/grade" % (base, rid, rtid), kicked,
                           method="POST", body={}, auth="keys", timeout=20)
            return

        a = wav_items[idx]
        ap = os.path.join(self.store.tdir(sid, tid), a["audio_file"])
        try:
            raw = open(ap, "rb").read()
        except OSError:
            self._upload_next_wav(base, rid, rtid, sid, tid, wav_items, idx + 1, key)
            return
        import urllib.parse
        qs = urllib.parse.urlencode({"seconds": int(a.get("seconds", 0)), "cut": "1" if a.get("cut") else "0"})
        url = "%s/scenarios/%s/takes/%s/audio/%d?%s" % (base, rid, rtid, int(a.get("q_idx", idx)), qs)

        def sent(r):
            if not r.ok:
                self._inflight.discard(key)
                take = self.store.get_take(sid, tid)
                if take:
                    take["status"] = "pending_upload"
                    take["note"] = "Upload paused · tap to retry"
                    self.store.save_take(sid, tid, take)
                    self.notify()
                return
            self._upload_next_wav(base, rid, rtid, sid, tid, wav_items, idx + 1, key)

        self.app.https(url, sent, method="POST", body=raw, headers={"Content-Type": "audio/wav"}, auth="keys", timeout=120)

    # ---- Transparent Local Fallback Grader (works on starters & bare LLM without Studio!) ----

    def _grade_take_locally(self, sid: str, tid: str, key: str) -> None:
        self._inflight.add(key)
        sc = self.store.get_scenario(sid) or {}
        take = self.store.get_take(sid, tid)
        if not take:
            self._inflight.discard(key)
            return
        answers = list(take.get("answers") or [])
        take["status"] = "transcribing"
        take["note"] = "Transcribing your take…"
        self.store.save_take(sid, tid, take)
        self.notify()

        def transcribe_idx(i: int) -> None:
            if i >= len(answers):
                take["answers"] = answers
                take["status"] = "grading"
                take["note"] = "Grading against hidden rubric…"
                self.store.save_take(sid, tid, take)
                self.notify()
                self._grade_local_rubric(sid, tid, sc, take, key)
                return
            a = answers[i]
            if a.get("transcript"):
                transcribe_idx(i + 1)
                return
            ap = os.path.join(self.store.tdir(sid, tid), a.get("audio_file") or "")
            if not ap or not os.path.isfile(ap):
                transcribe_idx(i + 1)
                return

            def heard(ok, txt):
                if ok and txt:
                    a["transcript"] = txt.strip()
                transcribe_idx(i + 1)
            self.app.transcribe(ap, heard)

        transcribe_idx(0)

    def _grade_local_rubric(self, sid: str, tid: str, sc: dict, take: dict, key: str) -> None:
        arch = sc.get("archetype") or "oral_board"
        answers = take.get("answers") or []

        def llm_call(sys_p: str, usr_p: str, max_t: int, cb) -> None:
            buf = []
            def ev(kind, val):
                if kind == "text":
                    buf.append(val)
                elif kind == "done":
                    cb(True, "".join(buf))
                elif kind in ("err", "stopped"):
                    cb(False, str(val))
            self.app.llm_turn(
                {"model": "", "system": sys_p, "effort": "none", "max_tokens": max_t,
                 "messages": [{"role": "user", "content": usr_p}]},
                ev,
            )

        def finish_error(msg: str) -> None:
            self._inflight.discard(key)
            take["status"] = "pending_upload"
            take["note"] = "Grade paused (%s)" % msg[:48]
            take["error"] = msg[:160]
            self.store.save_take(sid, tid, take)
            self.notify()

        if arch == "protocol_drill":
            ans0 = answers[0] if answers else {"transcript": "", "seconds": 0}
            checklist = sc.get("checklist") or []
            sys_p = (
                "You are a strict NREMT / OSCE oral-station proctor grading a spoken run-through against a hidden "
                "Critical Criteria Checklist. ONLY mark 'hit' if clearly verbalized, 'partial' if vague, 'missed' if omitted.\n"
                "JSON ONLY: {\"items\": [{\"id\":\"c1\",\"item\":\"...\",\"critical\":true,\"status\":\"hit|partial|missed\",\"evidence\":\"...\"}], "
                "\"strongest\":\"...\", \"gap\":\"...\", \"debrief\":\"crisp spoken debrief under 140 words\", \"aporia\":\"optional question\"}"
            )
            q0 = (sc.get("questions") or [{}])[0]
            usr_p = "Station: %s\nPrompt: %s\nChecklist:\n%s\n\nTranscript (%ds):\n%s" % (
                sc.get("title", ""), q0.get("question", ""), json.dumps(checklist), int(ans0.get("seconds", 0)),
                ans0.get("transcript") or "(nothing was heard)",
            )

            def got_proto(ok, raw):
                if not ok:
                    finish_error(raw); return
                try:
                    m = re.search(r"\{.*\}", raw, re.S)
                    parsed = json.loads(m.group(0)) if m else {}
                    items = parsed.get("items") or []
                    crit_map = {str(c.get("id", "")): bool(c.get("critical")) for c in checklist}
                    for it in items:
                        if isinstance(it, dict) and str(it.get("id", "")) in crit_map:
                            it["critical"] = crit_map[str(it.get("id", ""))]
                    ver = skills.compute_protocol_verdict(items)
                    take["checklist_result"] = {
                        "items": items, "strongest": str(parsed.get("strongest") or ""),
                        "gap": str(parsed.get("gap") or ""), **ver,
                    }
                    take["verdict"] = ver["verdict"]
                    cm = len(ver["critical_misses"])
                    take["score_label"] = "%d/%d (%d%%)%s" % (ver["hits"], ver["total"], ver["pct"],
                                                              " · %d crit miss" % cm if cm else "")
                    take["debrief"] = re.sub(r"[*_#`]+", "", str(parsed.get("debrief") or parsed.get("gap") or "")).strip()
                    take["aporia"] = str(parsed.get("aporia") or "").strip()
                    take["status"] = "graded"
                    take["note"] = "Graded · " + take["score_label"]
                    self._inflight.discard(key)
                    self.store.save_take(sid, tid, take)
                    self._record_skills_from_take(sid, take)
                    self.app.logm("debate: take %s graded locally (%s)" % (tid, take["score_label"]))
                    self.notify()
                except Exception as e:
                    finish_error(str(e))
            llm_call(sys_p, usr_p, 1200, got_proto)
            return

        if arch == "socratic_prompt":
            ans0 = answers[0] if answers else {"transcript": "", "seconds": 0}
            q0 = (sc.get("questions") or [{}])[0]
            sys_p = (
                "You are Socrates paired with an objective argumentation grader. Score 4 Toulmin/Joughin dimensions (1-4): "
                "clarity, warrants, rebuttal, method. Classify SOLO (prestructural|unistructural|multistructural|relational|extended_abstract).\n"
                "JSON ONLY: {\"scores\":{\"clarity\":1,\"warrants\":1,\"rebuttal\":1,\"method\":1}, \"solo\":\"...\", "
                "\"strongest\":\"...\", \"gap\":\"...\", \"follow_up_question\":\"...\", "
                "\"debrief\":\"Socrates spoken response under 150 words\", \"aporia\":\"crisp question\"}"
            )
            usr_p = "Prompt: %s\nQuestion: %s\nHooks: %s\n\nLearner (%ds):\n%s" % (
                sc.get("title", ""), q0.get("question", ""), json.dumps(sc.get("socratic_hooks") or {}),
                int(ans0.get("seconds", 0)), ans0.get("transcript") or "(nothing was heard)",
            )

            def got_soc(ok, raw):
                if not ok:
                    finish_error(raw); return
                try:
                    m = re.search(r"\{.*\}", raw, re.S)
                    parsed = json.loads(m.group(0)) if m else {}
                    rs = parsed.get("scores") or {}
                    scores = {k: max(1, min(4, int(rs.get(k, 1)))) for k in skills.EXAM_DIMS}
                    verdict, solo = skills.compute_exam_verdict(scores, "", str(parsed.get("solo") or ""))
                    avg4 = round(sum(scores.values()) / 4.0, 1)
                    take["socratic_result"] = {
                        "scores": scores, "solo": solo,
                        "strongest": str(parsed.get("strongest") or ""), "gap": str(parsed.get("gap") or ""),
                    }
                    take["verdict"] = verdict
                    take["score_label"] = "%.1f/4 · %s" % (avg4, solo.replace("_", " ").title())
                    take["follow_up_question"] = str(parsed.get("follow_up_question") or "").strip()
                    take["debrief"] = re.sub(r"[*_#`]+", "", str(parsed.get("debrief") or "")).strip()
                    take["aporia"] = str(parsed.get("aporia") or "").strip()
                    take["status"] = "graded"
                    take["note"] = "Graded · " + take["score_label"]
                    self._inflight.discard(key)
                    self.store.save_take(sid, tid, take)
                    self._record_skills_from_take(sid, take)
                    self.app.logm("debate: take %s graded locally (%s)" % (tid, take["score_label"]))
                    self.notify()
                except Exception as e:
                    finish_error(str(e))
            llm_call(sys_p, usr_p, 900, got_soc)
            return

        # oral_board: N isolated blind BARS passes using interview.py's exact prompts & caps!
        import interview as iv
        qs = sc.get("questions") or []
        ans_map = {int(a.get("q_idx", i)): a for i, a in enumerate(answers)}
        grades: "list[dict]" = []

        def grade_q(qi: int) -> None:
            if qi >= len(qs):
                mv, avg = skills.compute_interview_verdict(grades)
                verdict_lbl = "Move forward" if mv == "forward" else "Not yet"
                take["grades"] = grades
                take["verdict"] = verdict_lbl
                take["score_label"] = "%.1f/5 · %s" % (avg, verdict_lbl)
                lines = ["%s: %d/5 (%s; gap: %s)" % (g.get("speaker", "Q"), g["bars_score"], g.get("strongest", ""), g.get("gap", "")) for g in grades]
                deb_sys = "You are %s, panel chair. In under 140 plain spoken words (no lists/markdown), summarize these blind BARS scores honestly and give ONE target for Take 2." % sc.get("chair_name", "Chair")
                def got_deb(ok, txt):
                    take["debrief"] = re.sub(r"[*_#`]+", "", txt).strip() if ok and txt.strip() else " · ".join(lines)
                    take["status"] = "graded"
                    take["note"] = "Graded · " + take["score_label"]
                    self._inflight.discard(key)
                    self.store.save_take(sid, tid, take)
                    self._record_skills_from_take(sid, take)
                    self.app.logm("debate: take %s graded locally (%s)" % (tid, take["score_label"]))
                    self.notify()
                llm_call(deb_sys, "\n".join(lines) + "\nMechanical verdict: " + verdict_lbl, 380, got_deb)
                return

            q = qs[qi]
            a = ans_map.get(qi) or {"transcript": "", "seconds": 0, "cut": False}
            tr = str(a.get("transcript") or "")
            telem = skills.interview_telemetry(tr, int(a.get("seconds", 0)), bool(a.get("cut", False)))
            p_shim = {
                "name": q.get("speaker", "Panelist"), "role": q.get("role", ""),
                "type": q.get("type", "behavioral_pbdi"), "competency": q.get("competency", ""),
                "question": q.get("question", ""), "parts": q.get("parts") or [], "bars": q.get("bars") or {},
            }
            req = iv.grade_answer_request(sc.get("title", ""), sc.get("subtitle", ""), p_shim,
                                          {"text": tr, "seconds": telem["seconds"], "cut": telem["cut"]}, telem)

            def got_g(ok, raw):
                g = iv.parse_grade_json(raw, telem, p_shim["type"]) if ok else None
                if g is None:
                    g = {"bars_score": 1 if telem["words"] < 15 else 3, "raw_bars_score": 3,
                         "strongest": "Recorded answer.", "gap": "Could not parse structured rubric.", "telemetry": telem}
                g["q_idx"] = qi
                g["speaker"] = p_shim["name"]
                grades.append(g)
                grade_q(qi + 1)

            llm_call(iv.grade_answer_system(), req, 650, got_g)

        grade_q(0)


# ---- Screen 1: Scenarios & Takes Library ----

HOT_NEW = 1
HOT_SYNC = 2
HOT_PREV = 3
HOT_NEXT = 4
HOT_CARD0 = 20


class ScenariosScreen(kit.KitScreen):
    """Saved Debate Scenarios ("Sittings") & Threads library with e-ink scene thumbnails and '+ New'."""
    name = "debate_scenarios"

    def __init__(self, app, sync: "ScenarioSync | None" = None) -> None:
        super().__init__(app)
        self.sync = sync or ScenarioSync(app)
        self.page = 0
        self._items: "list[dict]" = []
        self._poll_pending = False

    def enter(self) -> None:
        if self._on_update not in self.sync._listeners:
            self.sync._listeners.append(self._on_update)
        self.sync.sync(lambda _ok: self._schedule_poll())

    def resume(self) -> None:
        self._schedule_poll()
        self.app.redraw()

    def leave_cleanup(self) -> None:
        self._poll_pending = False
        if self._on_update in self.sync._listeners:
            self.sync._listeners.remove(self._on_update)

    def _on_update(self) -> None:
        self.app.redraw()

    def _schedule_poll(self) -> None:
        if self._poll_pending:
            return
        items = self.sync.store.list_scenarios()
        active = any(
            x.get("status") in ("queued", "researching", "writing", "imaging", "voicing")
            or any(t.get("status") in ("uploading", "queued", "transcribing", "grading", "voicing") for t in (x.get("takes") or []))
            for x in items
        )
        if active and self.sync.base():
            self._poll_pending = True
            self.app.after(8.0, self._poll_tick)

    def _poll_tick(self) -> None:
        self._poll_pending = False
        if self.app.top() is self:
            self.sync.sync(lambda _ok: self._schedule_poll(), force=True)

    def back(self) -> None:
        self.leave_cleanup()
        self.app.pop()

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Scenarios", "+ New", HOT_NEW)
        self._items = self.sync.store.list_scenarios()
        y = HEADER_H + 16.0

        # Pending offline takes or Studio sync strip
        pending = self.sync.store.pending_takes()
        if pending:
            bh = 52.0
            d.round_rect(MARGIN, y, W, bh, 14, PALE)
            d.round_frame(MARGIN, y, W, bh, 14, 1.5, BLACK)
            d.text_box(SEMI, 9.0, MARGIN + 16, y, W - 180, bh, LEFT, BLACK,
                       "%d offline take%s ready to grade" % (len(pending), "" if len(pending) == 1 else "s"))
            d.small_button(HOT_SYNC, DW - MARGIN - 156, y + 6, 146, 40, "Sync now", 1)
            y += bh + 14.0

        per_page = 4
        pages = max(1, (len(self._items) + per_page - 1) // per_page)
        self.page = max(0, min(self.page, pages - 1))
        chunk = self._items[self.page * per_page:(self.page + 1) * per_page]

        ch = 166.0
        for idx, sc in enumerate(chunk):
            sid = sc["id"]
            d.round_rect(MARGIN, y, W, ch, 20, WHITE)
            d.round_frame(MARGIN, y, W, ch, 20, 2.5, BLACK)

            # Left visual thumbnail (generated e-ink room scene OR clean monochrome archetype tile)
            tx, ty, tw, th = MARGIN + 14, y + 14, 152.0, ch - 28.0
            sp = self.sync.store.scene_path(sid)
            if sp:
                d.round_frame(tx, ty, tw, th, 12, 1.5, GRAY)
                d.image(sp, tx + 2, ty + 2, tw - 4, th - 4)
            else:
                d.round_rect(tx, ty, tw, th, 12, PALE)
                d.round_frame(tx, ty, tw, th, 12, 1.5, GRAY)
                d.text_box(BOLD, 9.0, tx + 6, ty, tw - 12, th, CENTRE, DARK,
                           ARCH_TILE.get(sc.get("archetype", ""), "STAGE"))

            rx = tx + tw + 18.0
            rw = W - (rx - MARGIN) - 18.0
            badge = ARCH_LABEL.get(sc.get("archetype", ""), "SCENARIO")
            if sc.get("status") == "ready":
                badge += " · OFFLINE READY"
            else:
                badge += " · " + str(sc.get("status", "")).upper()
            d.text_box(SEMI, 8.0, rx, y + 14, rw, 22, LEFT, GRAY, badge)
            d.text_wrap(BOLD, 11.2, rx, y + 36, rw, 2, 0, LEFT, BLACK, sc.get("title", "Scenario"))

            lt = sc.get("latest_take")
            if sc.get("status") != "ready":
                sub = sc.get("note") or sc.get("error") or "Building on Studio…"
            elif lt:
                st_lbl = lt.get("score_label") or lt.get("note") or lt.get("status", "")
                sub = "Take %d · %s" % (int(lt.get("take_num") or 1), st_lbl)
            else:
                sub = sc.get("subtitle") or sc.get("note") or "Tap to start Take 1"
            d.text_box(SANS, 9.0, rx, y + ch - 40, rw, 28, LEFT, DARK if lt else GRAY, sub)

            d.hot_shape(HOT_CARD0 + idx, MARGIN, y, W, ch, MARGIN, y, W, ch, 20)
            y += ch + 16.0

        if pages > 1:
            fy = DH - 82.0
            if self.page > 0:
                d.small_button(HOT_PREV, MARGIN, fy, 150, 48, "‹ Prev")
            d.text_box(SANS, 9.5, MARGIN + 160, fy, W - 320, 48, CENTRE, GRAY,
                       "Page %d of %d" % (self.page + 1, pages))
            if self.page + 1 < pages:
                d.small_button(HOT_NEXT, DW - MARGIN - 150, fy, 150, 48, "Next ›")

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_NEW:
            from socrates_ask import SocratesAskScreen
            self.app.push(SocratesAskScreen, self.sync)
            return
        if hot == HOT_SYNC:
            self.sync.sync(force=True)
            self.sync.process_pending_takes()
            self.app.toast("Syncing & grading takes…")
            self.app.redraw()
            return
        if hot == HOT_PREV and self.page > 0:
            self.page -= 1
            self.app.redraw()
            return
        if hot == HOT_NEXT:
            self.page += 1
            self.app.redraw()
            return
        idx = hot - HOT_CARD0
        per_page = 4
        real_idx = self.page * per_page + idx
        if 0 <= idx < per_page and 0 <= real_idx < len(self._items):
            sid = self._items[real_idx]["id"]
            self.app.push(ScenarioDetailScreen, sid, self.sync)


# ---- Screen 2: Scenario Detail / Saved Thread ("Sittings & Takes") ----

HOT_WALK = 10
HOT_LIVE = 11
HOT_DEL = 12
HOT_TAKE0 = 30


class ScenarioDetailScreen(kit.KitScreen):
    """A saved Scenario thread (just like a chat thread in Agents): room scene, Walk Take / Live, and Take history."""
    name = "debate_scenario_detail"

    def __init__(self, app, sid: str, sync: ScenarioSync) -> None:
        super().__init__(app)
        self.sid = sid
        self.sync = sync
        self._takes: "list[dict]" = []
        self._poll_pending = False

    def enter(self) -> None:
        if self._on_update not in self.sync._listeners:
            self.sync._listeners.append(self._on_update)
        self.sync.sync(lambda _ok: self._schedule_poll())

    def resume(self) -> None:
        self._schedule_poll()
        self.app.redraw()

    def _schedule_poll(self) -> None:
        if self._poll_pending:
            return
        takes = self.sync.store.list_takes(self.sid)
        meta = self.sync.store.get_meta(self.sid) or {}
        active = meta.get("status") not in ("ready", "error") or any(
            t.get("status") in ("uploading", "queued", "transcribing", "grading", "voicing") for t in takes
        )
        if active and self.sync.base():
            self._poll_pending = True
            self.app.after(2.5, self._poll_tick)

    def _poll_tick(self) -> None:
        self._poll_pending = False
        if self.app.top() is self:
            self.sync.sync(lambda _ok: self._schedule_poll(), force=True)

    def _on_update(self) -> None:
        self.app.redraw()

    def back(self) -> None:
        if self._on_update in self.sync._listeners:
            self.sync._listeners.remove(self._on_update)
        self.app.pop()

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        meta = self.sync.store.get_meta(self.sid) or {}
        sc = self.sync.store.get_scenario(self.sid) or {}
        title = meta.get("title") or sc.get("title") or "Scenario"
        d.header(title[:28])

        y = HEADER_H + 14.0
        sp = self.sync.store.scene_path(self.sid)
        if sp:
            sh = 236.0
            d.round_frame(MARGIN, y, W, sh, 16, 2, BLACK)
            d.image(sp, MARGIN + 3, y + 3, W - 6, sh - 6)
            y += sh + 10.0
            if meta.get("setting") or sc.get("setting"):
                y = d.text_wrap(SANS, 9.0, MARGIN, y, W, 2, 0, LEFT, DARK, meta.get("setting") or sc.get("setting")) + 12.0
        else:
            # Crisp room-setting card when no generated scene image is present yet
            sh = 174.0
            d.round_rect(MARGIN, y, W, sh, 18, PALE)
            d.round_frame(MARGIN, y, W, sh, 18, 2, BLACK)
            badge = ARCH_LABEL.get(meta.get("archetype", ""), "SCENARIO")
            if meta.get("status") != "ready":
                badge += " · " + str(meta.get("note") or meta.get("status") or "")
            d.text_box(SEMI, 8.2, MARGIN + 20, y + 14, W - 40, 22, LEFT, GRAY, badge)
            d.text_box(BOLD, 11.5, MARGIN + 20, y + 38, W - 40, 32, LEFT, BLACK, title)
            d.text_wrap(SANS, 9.0, MARGIN + 20, y + 74, W - 40, 3, 0, LEFT, DARK,
                        meta.get("setting") or sc.get("setting") or meta.get("subtitle") or "")
            y += sh + 14.0

        # Primary action buttons (every archetype offers offline Walk Take + archetype-native Live mode)
        ready = meta.get("status") == "ready" and bool(sc.get("questions"))
        arch = meta.get("archetype") or sc.get("archetype") or "oral_board"
        if ready:
            bw = (W - 18.0) / 2.0
            live_lbl = "Live Panel" if arch == "oral_board" else ("Live Simulation" if arch == "protocol_drill" else "Live Dialogue")
            d.button(HOT_WALK, MARGIN, y, bw, 76, "Walk Take", 1)
            d.button(HOT_LIVE, MARGIN + bw + 18.0, y, bw, 76, live_lbl, 0)
            y += 90.0
        else:
            d.round_rect(MARGIN, y, W, 62, 16, PALE)
            d.text_box(SEMI, 9.5, MARGIN + 18, y, W - 36, 62, CENTRE, DARK,
                       meta.get("note") or meta.get("error") or "Building scenario on Studio…")
            y += 76.0

        # Saved Takes history (chronological newest first)
        self._takes = self.sync.store.list_takes(self.sid)
        hdr_row_y = y
        d.text_box(SEMI, 9.5, MARGIN, hdr_row_y + 10, W - 110, 30, LEFT, GRAY,
                   "Your takes (%d)" % len(self._takes))
        if not meta.get("starter"):
            kit.trash_button(d, HOT_DEL, DW - MARGIN - kit.TRASH_W, hdr_row_y)
        y += max(44.0, kit.TRASH_H + 8.0)

        if not self._takes:
            d.text_wrap(SANS, 9.5, MARGIN, y + 8, W, 3, 0, LEFT, GRAY,
                        "No takes yet. Tap Walk Take to practice offline on a walk — your answers will save locally and grade automatically once back on Wi-Fi.")
            return

        th = 78.0
        for idx, t in enumerate(self._takes[:5]):
            if y + th > DH - 20:
                break
            st = t.get("status", "")
            d.round_rect(MARGIN, y, W, th, 16, PALE if st == "pending_upload" else WHITE)
            d.round_frame(MARGIN, y, W, th, 16, 2, BLACK if st == "graded" else GRAY)
            tnum = int(t.get("take_num") or (idx + 1))
            d.text_box(BOLD, 10.5, MARGIN + 20, y + 10, 140, 28, LEFT, BLACK, "Take %d" % tnum)
            ts = time.strftime("%b %d · %H:%M", time.localtime(float(t.get("created") or time.time())))
            d.text_box(SANS, 8.5, MARGIN + 150, y + 12, W - 210, 26, LEFT, GRAY, ts)
            sub = t.get("score_label") or t.get("note") or st
            d.text_box(SEMI, 9.2, MARGIN + 20, y + 40, W - 80, 28, LEFT, BLACK if st == "graded" else DARK, sub)
            d.text_box(BOLD, 13, DW - MARGIN - 44, y, 28, th, RIGHT, BLACK, "›")
            d.hot_shape(HOT_TAKE0 + idx, MARGIN, y, W, th, MARGIN, y, W, th, 16)
            y += th + 12.0

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_WALK:
            self.app.push(WalkRunScreen, self.sid, self.sync)
            return
        if hot == HOT_LIVE:
            sc = self.sync.store.get_scenario(self.sid) or {}
            arch = sc.get("archetype") or (self.sync.store.get_meta(self.sid) or {}).get("archetype") or "oral_board"
            if arch == "oral_board":
                from interview import Interview
                self.app.push(Interview, sc)
            elif arch == "protocol_drill":
                self.app.push(ProtocolLiveScreen, self.sid, self.sync)
            else:
                self.app.push(SocraticLiveScreen, self.sid, self.sync)
            return
        if hot == HOT_DEL:
            meta = self.sync.store.get_meta(self.sid) or {}
            if meta.get("starter"):
                return
            def do_del():
                rid = str(meta.get("remote_id") or "")
                base = self.sync.base()
                if base and rid:
                    self.app.https("%s/scenarios/%s" % (base, rid), lambda _r: None, method="DELETE", auth="keys", timeout=15)
                self.sync.store.delete_scenario(self.sid)
                self.back()
            kit.Confirm.ask(self.app, e, "Delete scenario?", "Remove this scenario and all its recorded takes?", do_del, yes="Delete")
            return
        idx = hot - HOT_TAKE0
        if 0 <= idx < len(self._takes):
            t = self._takes[idx]
            if t.get("status") == "pending_upload":
                self.sync.grade_or_upload_take(self.sid, t["id"])
                self.app.toast("Grading take…")
                self.app.redraw()
            else:
                self.app.push(TakeReviewScreen, self.sid, t["id"], self.sync)


# ---- Screen 3: Full-Screen Offline Walk Recorder (Zero Accidental Pop-Outs!) ----

HOT_DONE_REC = 10
HOT_REPLAY = 11
HOT_START_REC = 12


class WalkRunScreen(kit.KitScreen):
    """Full-screen offline Walk Take runner: plays cached question voice (or built-in offline app.speak),
    records directly to local WAV files with animated glyph & gentle e-ink countdown, and queues grading on Wi-Fi."""
    name = "debate_walk_run"

    def __init__(self, app, sid: str, sync: ScenarioSync) -> None:
        super().__init__(app)
        self.sid = sid
        self.sync = sync
        self.sc = sync.store.get_scenario(sid) or {}
        self.qs = list(self.sc.get("questions") or [])
        self.time_limit = int(self.sc.get("time_limit_s") or 300)
        # Keep draft in memory until at least one question is actually recorded — no ghost "Recording…" takes!
        self.take = sync.store.next_take_draft(sid, mode="offline")
        self.sync.store.active_take_id = self.take["id"]
        self.q_idx = 0
        self.phase = "speaking"  # speaking | ready | starting | recording | finished
        self.note = ""
        self.started_t = 0.0
        self.gen = 0
        self.gone = False

    def enter(self) -> None:
        if self.phase == "speaking" and self.q_idx == 0 and not self.note:
            self._play_question(0)

    def _mic_state(self) -> int:
        if stage.HEARD or stage.PACE == 0:
            return 2
        try:
            return int(self.app.mic())
        except Exception:
            return 0

    def _mic_error_msg(self, m: int) -> str:
        if m == 1:
            return "Connect Bluetooth headphones to hear & record"
        return "Headset mic is off (Settings: hold Bluetooth)"

    def _stop_audio(self) -> None:
        try:
            self.app.play_stop()
        except Exception:
            pass
        try:
            self.app.speak_stop()
        except Exception:
            pass

    def _finalize_on_exit(self) -> None:
        """Clean up active take cleanly on Back: discard empty takes; save partial takes as pending_upload."""
        self.gone = True
        self.gen += 1
        self._stop_audio()
        if self.phase in ("starting", "recording"):
            try:
                self.app.record_stop()
            except Exception:
                pass
        if self.sync.store.active_take_id == self.take["id"]:
            self.sync.store.active_take_id = None
        ans = self.take.get("answers") or []
        if not ans:
            self.sync.store.delete_take(self.sid, self.take["id"])
        elif self.take.get("status") in ("recording", "in_progress"):
            self.take["status"] = "pending_upload"
            self.take["note"] = "Partial (%d/%d) · tap to grade" % (len(ans), max(1, len(self.qs)))
            self.sync.store.save_take(self.sid, self.take["id"], self.take)

    def back(self) -> None:
        if self.phase in ("starting", "recording"):
            def abandon():
                self._finalize_on_exit()
                self.app.pop()
            kit.Confirm.ask(self.app, None, "Stop this take?", "Your current recording has not finished yet.", abandon, yes="Stop")
            return
        self._finalize_on_exit()
        self.app.pop()

    def _play_question(self, idx: int) -> None:
        if self.gone or idx >= len(self.qs):
            return
        self.gen += 1
        g = self.gen
        self.q_idx = idx
        self.note = ""
        q = self.qs[idx]
        self.app.logm("walk: question %d of %d" % (idx + 1, len(self.qs)))

        # In host test mode (SPECTRUM_PACE=0 / SPECTRUM_HEARD), jump straight to recording cleanly
        if stage.HEARD or stage.PACE == 0:
            self.phase = "speaking"
            self.app.after(0.15, lambda: (not self.gone and g == self.gen) and self._start_recording())
            self.app.redraw()
            return

        # Without a Bluetooth headset, don't pretend to speak or record — let the user read & connect headphones
        m = self._mic_state()
        if m < 2:
            self.phase = "ready"
            self.note = self._mic_error_msg(m)
            self.app.redraw()
            return

        self.phase = "speaking"
        mp3 = self.sync.store.audio_path(self.sid, "q%d.mp3" % (idx + 1))

        def after_prompt() -> None:
            if not self.gone and g == self.gen and self.phase == "speaking":
                self._start_recording()

        if mp3:
            def on_play(what, val):
                if self.gone or g != self.gen or self.phase != "speaking":
                    return
                if what == "end":
                    after_prompt()
                elif what == "err":
                    self.phase = "ready"
                    mm = self._mic_state()
                    self.note = self._mic_error_msg(mm) if mm < 2 else str(val or "Audio unavailable — tap to record")
                    self.app.redraw()
            self.app.play(mp3, on=on_play)
        else:
            spoken = " ".join(x for x in (str(q.get("intro") or "").strip(), str(q.get("question") or "").strip()) if x)
            def on_spk(what, val):
                if self.gone or g != self.gen or self.phase != "speaking":
                    return
                if what == "end":
                    after_prompt()
                elif what == "err":
                    self.phase = "ready"
                    mm = self._mic_state()
                    self.note = self._mic_error_msg(mm) if mm < 2 else str(val or "Audio unavailable — tap to record")
                    self.app.redraw()
            self.app.speak(spoken, on=on_spk)
        self.app.redraw()

    def _start_recording(self) -> None:
        if self.gone:
            return
        self.gen += 1
        g = self.gen
        fname = "q%d.wav" % (self.q_idx + 1)

        # Automated test hook (SPECTRUM_HEARD) so cyberslate-host tests drive WalkRunScreen end-to-end!
        if stage.HEARD:
            self.phase = "recording"
            self.started_t = time.monotonic()
            self.note = ""
            heard_txt = stage.HEARD.pop(0)
            self.app.logm("walk: simulated answer %d (%d words)" % (self.q_idx + 1, len(heard_txt.split())))
            self.app.after(0.2, lambda: (not self.gone and g == self.gen) and self._finish_answer(fname, 45, False, heard_txt))
            self.app.redraw()
            return

        # Refuse to pretend we're recording when no Bluetooth headset mic is available!
        m = self._mic_state()
        if m < 2:
            self.phase = "ready"
            self.note = self._mic_error_msg(m)
            self.app.redraw()
            return

        td = self.sync.store.tdir(self.sid, self.take["id"])
        os.makedirs(td, exist_ok=True)
        wav_path = os.path.join(td, fname)

        self.phase = "starting"
        self.note = "Starting headset microphone…"
        self.app.redraw()

        def on_rec(kind, val):
            if self.gone:
                # On vfat (/mnt/us), remove the temp take dir once cyberslate-mic releases the open wav fd
                if kind in ("done", "err") and not self.take.get("answers"):
                    self.sync.store.delete_take(self.sid, self.take["id"])
                return
            if g != self.gen:
                return
            if kind == "rec":
                self.phase = "recording"
                self.started_t = time.monotonic()
                self.note = ""
                self._tick_timer(g)
                self.app.redraw()
            elif kind == "err":
                self.phase = "ready"
                self.note = str(val or "Microphone unavailable")
                self.app.redraw()
            elif kind == "done":
                secs = float(val or 0.0)
                if secs < 0.6:
                    self.phase = "ready"
                    self.note = "That was too short — tap Record to try again"
                    self.app.redraw()
                    return
                elapsed = max(1, int(round(secs)))
                cut = elapsed >= self.time_limit - 2
                self._finish_answer(fname, min(self.time_limit, elapsed), cut, "")

        self.app.record(wav_path, on_rec, max_s=self.time_limit, clean=False, wave=True)

    def _tick_timer(self, g: int) -> None:
        if self.gone or g != self.gen or self.phase != "recording":
            return
        left = self.time_limit - (time.monotonic() - self.started_t)
        self.app.redraw()
        if left <= 0:
            return
        # Gentle e-ink cadence (matching stage.py): once per minute, then at 30s and 10s
        nxt = left - (int(left) // 60) * 60 if left > 60 else (left - 30 if left > 30 else left - 10 if left > 10 else left)
        self.app.after(max(1.0, nxt + 0.05), lambda: self._tick_timer(g))

    def _time_left_label(self) -> str:
        left = max(0, int(self.time_limit - (time.monotonic() - self.started_t) + 0.5))
        return "%d min left" % ((left + 59) // 60) if left > 60 else "%d sec left" % left

    def _finish_answer(self, fname: str, secs: int, cut: bool, transcript: str) -> None:
        if self.gone:
            return
        ans = [a for a in (self.take.get("answers") or []) if int(a.get("q_idx", -1)) != self.q_idx]
        ans.append({
            "q_idx": self.q_idx,
            "audio_file": fname,
            "seconds": int(secs),
            "cut": bool(cut),
            "transcript": transcript,
        })
        ans.sort(key=lambda x: int(x.get("q_idx", 0)))
        self.take["answers"] = ans
        self.take["status"] = "in_progress"
        self.take["note"] = "Answered %d of %d…" % (len(ans), max(1, len(self.qs)))
        self.sync.store.save_take(self.sid, self.take["id"], self.take)
        self.app.logm("walk: saved q%d (%ds)" % (self.q_idx + 1, secs))

        if self.q_idx + 1 < len(self.qs):
            self._play_question(self.q_idx + 1)
            return

        # All questions answered! Save cleanly as pending_upload and auto-grade if online!
        self.phase = "finished"
        if self.sync.store.active_take_id == self.take["id"]:
            self.sync.store.active_take_id = None
        self.take["status"] = "pending_upload"
        self.take["note"] = "Saved offline · ready to grade"
        self.sync.store.save_take(self.sid, self.take["id"], self.take)
        self.app.logm("walk: take %d complete (%d answers)" % (self.take["take_num"], len(ans)))

        online = True
        try:
            online = bool(self.app.wifi()[1])
        except Exception:
            online = True
        if online or stage.HEARD is not None:
            self.sync.grade_or_upload_take(self.sid, self.take["id"])
            self.app.toast("Take saved · grading now")
        else:
            self.app.toast("Saved offline · will grade on Wi-Fi")
        self.gone = True
        self.app.pop()

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        q = self.qs[self.q_idx] if self.q_idx < len(self.qs) else {}
        hdr = "Take %d · Q%d/%d" % (int(self.take.get("take_num") or 1), self.q_idx + 1, max(1, len(self.qs)))
        d.header(hdr, "Replay", HOT_REPLAY)
        y = HEADER_H + 12.0

        # Room scene banner so you feel seated across from the panel / booth / stoa!
        sp = self.sync.store.scene_path(self.sid)
        if sp:
            sh = 186.0
            d.round_frame(MARGIN, y, W, sh, 14, 2, BLACK)
            d.image(sp, MARGIN + 2, y + 2, W - 4, sh - 4)
            y += sh + 12.0

        speaker = q.get("speaker") or self.sc.get("chair_name") or "Panel"
        role = q.get("role") or ""
        d.text_box(SEMI, 9.5, MARGIN, y, W, 30, LEFT, GRAY,
                   "%s%s" % (speaker, (" · " + role) if role else ""))
        y += 34.0

        parts = q.get("parts") or []
        if parts:
            for i, p in enumerate(parts[:4]):
                d.text_box(BOLD, 11, MARGIN, y, 42, 34, LEFT, BLACK, "%d." % (i + 1))
                y = d.text_wrap(SANS, 11, MARGIN + 42, y, W - 42, 3, 0, LEFT, BLACK, str(p)) + 10.0
            y += 6.0

        q_txt = str(q.get("question") or "")
        avail_h = (DH - 228.0) - y
        if q_txt and avail_h > 40:
            lines = max(2, int(avail_h // self.app.line_h(SANS, 9.5)))
            d.text_wrap(SANS, 9.5, MARGIN, y, W, lines, 0, LEFT, DARK, q_txt)

        # Full-screen dedicated recording footer (no dismissible popup!)
        fy = DH - 216.0
        d.hline(MARGIN, DW - MARGIN, fy, 1.5, LIGHT)
        fy += 12.0
        if self.phase == "recording":
            lbl = "RECORDING · %s" % self._time_left_label()
            d.text_box(BOLD, 10.2, MARGIN, fy, W, 32, LEFT, BLACK, lbl)
            gy = fy + 38.0
            done_w = 196.0
            cols = int((W - done_w - 18 - 28) / 12)
            gw = cols * 12 + 28
            d.round_frame(MARGIN, gy, gw, 112, 22, 6, BLACK)
            d.vglyph(MARGIN + 14, gy + 14, 3, cols)
            d.button(HOT_DONE_REC, DW - MARGIN - done_w, gy, done_w, 112, "I'm done", 1)
        elif self.phase == "starting":
            d.text_box(SEMI, 10.0, MARGIN, fy, W, 36, LEFT, DARK, self.note or "Starting headset microphone…")
            d.round_rect(MARGIN, fy + 44, W, 88, 18, PALE)
            d.round_frame(MARGIN, fy + 44, W, 88, 18, 2, GRAY)
            d.text_box(SEMI, 10.2, MARGIN, fy + 44, W, 88, CENTRE, DARK, "Wait for the beep…")
        else:
            msg = self.note or ("Listening to %s…" % speaker if self.phase == "speaking" else "Ready to record")
            d.text_box(SEMI, 9.8, MARGIN, fy, W, 36, LEFT, DARK, msg)
            d.button(HOT_START_REC, MARGIN, fy + 44, W, 88, "Record answer now", 1)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_REPLAY:
            if self.phase in ("starting", "recording"):
                return
            self._stop_audio()
            self._play_question(self.q_idx)
            return
        if hot == HOT_START_REC and self.phase not in ("starting", "recording"):
            self._stop_audio()
            self._start_recording()
            return
        if hot == HOT_DONE_REC and self.phase == "recording":
            try:
                self.app.record_stop()
            except Exception:
                pass


# ---- Screen 4: Graded Take Review (BARS / NREMT Checklist / Socratic 4-Dim + Debrief Audio) ----

HOT_PLAY_DEB = 10
HOT_TOGGLE_TR = 11
HOT_RETRY_TAKE = 12
HOT_ACADEMY_AP = 13


class TakeReviewScreen(kit.KitScreen):
    """Rich review of a graded Take: archetype scorecard, playable debrief audio, transcript, Take N+1 & Aporia."""
    name = "debate_take_review"

    def __init__(self, app, sid: str, tid: str, sync: ScenarioSync) -> None:
        super().__init__(app)
        self.sid = sid
        self.tid = tid
        self.sync = sync
        self.show_transcript = False
        self.playing = False
        self.sent_aporia = False

    def enter(self) -> None:
        if self._on_update not in self.sync._listeners:
            self.sync._listeners.append(self._on_update)
        t = self.sync.store.get_take(self.sid, self.tid)
        if t and t.get("status") != "graded":
            self.sync.sync()

    def _on_update(self) -> None:
        self.app.redraw()

    def back(self) -> None:
        if self._on_update in self.sync._listeners:
            self.sync._listeners.remove(self._on_update)
        try:
            self.app.play_stop()
            self.app.speak_stop()
        except Exception:
            pass
        self.app.pop()

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        sc = self.sync.store.get_scenario(self.sid) or {}
        t = self.sync.store.get_take(self.sid, self.tid) or {}
        arch = sc.get("archetype") or "oral_board"
        tnum = int(t.get("take_num") or 1)
        d.header("Take %d · %s" % (tnum, (sc.get("title") or "Review")[:20]),
                 "Debrief" if self.show_transcript else "Transcript", HOT_TOGGLE_TR)
        y = HEADER_H + 14.0

        if t.get("status") != "graded":
            d.round_rect(MARGIN, y + 10, W, 110, 18, PALE)
            d.round_frame(MARGIN, y + 10, W, 110, 18, 2, BLACK)
            d.text_wrap(BOLD, 11, MARGIN + 22, y + 26, W - 44, 2, 0, CENTRE, BLACK,
                        t.get("note") or "Grading in progress…")
            if t.get("error"):
                d.text_wrap(SANS, 9, MARGIN + 22, y + 72, W - 44, 2, 0, CENTRE, DARK, t["error"])
            return

        # ---- Top Archetype Scorecard ----
        if arch == "oral_board" and t.get("grades"):
            gs = t["grades"][:3]
            pw = (W - 8.0 * (len(gs) - 1)) / max(1, len(gs))
            for i, g in enumerate(gs):
                px = MARGIN + i * (pw + 8.0)
                v = int(g.get("bars_score") or 0)
                d.round_rect(px, y, pw, 58, 12, PALE if v < 3 else WHITE)
                d.round_frame(px, y, pw, 58, 12, 1.5, BLACK if v >= 3 else GRAY)
                d.text_box(SEMI, 8.2, px + 6, y + 6, pw - 12, 22, CENTRE, GRAY,
                           "Q%d · %s" % (i + 1, str(g.get("speaker") or "")[:9]))
                d.text_box(BOLD, 9.8, px + 6, y + 30, pw - 12, 24, CENTRE, BLACK, "%d/5" % v)
            y += 66.0
            d.text_box(SEMI, 9.2, MARGIN, y, W, 26, LEFT, DARK, "Panel: %s" % (t.get("score_label") or t.get("verdict") or ""))
            y += 30.0

        elif arch == "protocol_drill" and isinstance(t.get("checklist_result"), dict):
            cr = t["checklist_result"]
            crits = cr.get("critical_misses") or []
            bh = 68.0 if crits else 52.0
            d.round_rect(MARGIN, y, W, bh, 14, PALE if crits else WHITE)
            d.round_frame(MARGIN, y, W, bh, 14, 2, BLACK)
            d.text_box(BOLD, 10.5, MARGIN + 16, y + 8, W - 32, 28, LEFT, BLACK,
                       "%s · %d/%d (%d%%)" % (cr.get("verdict", ""), cr.get("hits", 0), cr.get("total", 0), cr.get("pct", 0)))
            if crits:
                d.text_box(SEMI, 8.8, MARGIN + 16, y + 38, W - 32, 24, LEFT, DARK,
                           "CRITICAL MISS: " + ", ".join(crits)[:64])
            y += bh + 10.0

        elif arch == "socratic_prompt" and isinstance(t.get("socratic_result"), dict):
            sr = t["socratic_result"]
            scores = sr.get("scores") or {}
            dims = (("clarity", "Clarity"), ("warrants", "Warrants"), ("rebuttal", "Rebuttal"), ("method", "Method"))
            pw = (W - 24.0) / 4.0
            for i, (k, lbl) in enumerate(dims):
                px = MARGIN + i * (pw + 8.0)
                v = int(scores.get(k, 0))
                d.round_rect(px, y, pw, 58, 12, PALE if v < 3 else WHITE)
                d.round_frame(px, y, pw, 58, 12, 1.5, BLACK if v >= 3 else GRAY)
                d.text_box(SEMI, 8.2, px + 6, y + 6, pw - 12, 22, CENTRE, GRAY, lbl)
                d.text_box(BOLD, 9.5, px + 6, y + 30, pw - 12, 24, CENTRE, BLACK, "%d/4" % v if v else "-")
            y += 66.0
            d.text_box(SEMI, 9.0, MARGIN, y, W, 26, LEFT, GRAY,
                       "%s · SOLO: %s" % (t.get("verdict", ""), str(sr.get("solo") or "").replace("_", " ").title()))
            y += 30.0

        d.hline(MARGIN, DW - MARGIN, y, 1.5, LIGHT)
        y += 12.0
        foot_top = DH - 178.0

        # ---- Main Content (Debrief / Checklist / Transcript) ----
        if self.show_transcript:
            parts = []
            for a in t.get("answers") or []:
                parts.append("Q%d (%ds): %s" % (int(a.get("q_idx", 0)) + 1, int(a.get("seconds", 0)),
                                                a.get("transcript") or "(no transcript)"))
            txt = "\n\n".join(parts) or "(No transcript recorded)"
            lines = max(4, int((foot_top - y) // self.app.line_h(SANS, 9.6)))
            d.text_wrap(SANS, 9.6, MARGIN, y, W, lines, 0, LEFT, BLACK, txt)
        elif arch == "protocol_drill" and isinstance(t.get("checklist_result"), dict):
            # Show Critical Checklist rows cleanly (missed first so they're unmistakable)
            items = list(t["checklist_result"].get("items") or [])
            items.sort(key=lambda x: (0 if x.get("status") == "missed" and x.get("critical") else
                                      1 if x.get("status") == "missed" else
                                      2 if x.get("status") == "partial" else 3))
            rh = 34.0
            for it in items:
                if y + rh > foot_top - 110:
                    break
                st = str(it.get("status", "missed")).lower()
                mark = "✓" if st == "hit" else ("~" if st == "partial" else "✗")
                crit_tag = " [CRIT]" if it.get("critical") else ""
                d.text_box(BOLD, 9.5, MARGIN, y, 28, rh, LEFT, BLACK if st != "missed" else DARK, mark)
                d.text_box(SEMI if it.get("critical") and st == "missed" else SANS, 9.0, MARGIN + 28, y, W - 28, rh, LEFT,
                           BLACK if st == "missed" else DARK, str(it.get("item", "")) + crit_tag)
                y += rh
            if t.get("debrief") and foot_top - y > 48:
                y += 6
                lines = max(2, int((foot_top - y) // self.app.line_h(SANS, 9.2)))
                d.text_wrap(SANS, 9.2, MARGIN, y, W, lines, 0, LEFT, DARK, t["debrief"])
        else:
            body = t.get("debrief") or ""
            if t.get("follow_up_question"):
                body = (body + "\n\nSocrates asks for Take %d: %s" % (tnum + 1, t["follow_up_question"])).strip()
            lines = max(4, int((foot_top - y) // self.app.line_h(SANS, 10.2)))
            d.text_wrap(SANS, 10.2, MARGIN, y, W, lines, 0, LEFT, BLACK, body)

        # ---- Footer Actions ----
        by1 = DH - 164.0
        ap = t.get("aporia") or ""
        d.small_button(HOT_PLAY_DEB, MARGIN, by1, 210, 46, "Stop audio" if self.playing else "Play debrief")
        if ap:
            if self.sent_aporia:
                d.text_box(SANS, 9.0, DW - MARGIN - 200, by1, 200, 46, RIGHT, GRAY, "Sent to Academy")
            else:
                d.small_button(HOT_ACADEMY_AP, DW - MARGIN - 190, by1, 190, 46, "Teach me")

        d.button(HOT_RETRY_TAKE, MARGIN, DH - 102.0, W, 80, "Record Take %d" % (tnum + 1), 1)

    def tap(self, hot: int, e: Ev) -> None:
        t = self.sync.store.get_take(self.sid, self.tid) or {}
        if hot == HOT_TOGGLE_TR:
            self.show_transcript = not self.show_transcript
            self.app.redraw()
            return
        if hot == HOT_PLAY_DEB:
            if self.playing:
                self.playing = False
                try:
                    self.app.play_stop()
                    self.app.speak_stop()
                except Exception:
                    pass
                self.app.redraw()
                return
            mp3 = os.path.join(self.sync.store.tdir(self.sid, self.tid), "debrief.mp3")
            self.playing = True
            def done(what, val):
                if what in ("end", "err"):
                    self.playing = False
                    if what == "err" and val:
                        self.app.toast(str(val))
                    self.app.redraw()
            if os.path.isfile(mp3):
                self.app.play(mp3, on=done)
            elif t.get("debrief"):
                self.app.speak(t["debrief"], on=done)
            else:
                self.playing = False
            self.app.redraw()
            return
        if hot == HOT_ACADEMY_AP and t.get("aporia") and not self.sent_aporia:
            self.sent_aporia = True
            sc = self.sync.store.get_scenario(self.sid) or {}
            skills.send_aporia_to_academy(self.app, t["aporia"], "scenario", sc.get("title", ""))
            self.app.redraw()
            return
        if hot == HOT_RETRY_TAKE:
            self.back()
            self.app.push(WalkRunScreen, self.sid, self.sync)


# ---- Screen 5: Tight-Loop Live Socratic Dialogue (socratic_prompt archetype) ----

class SocraticLiveScreen(stage.Stage):
    """Tight back-and-forth Socratic elenchus anchored to a socratic_prompt Scenario Pack.
    Every turn Socrates genuinely responds to the learner's own definition using the scenario's counterexamples
    and distinctions; tapping End saves and grades the dialogue right into the scenario's Takes thread."""
    name = "debate_socratic_live"
    right_label = "End"

    def __init__(self, app, sid: str, sync: ScenarioSync) -> None:
        super().__init__(app)
        self.sid = sid
        self.sync = sync
        self.sc = sync.store.get_scenario(sid) or {}
        self.title = str(self.sc.get("title") or "Socrates")[:24]
        q0 = (self.sc.get("questions") or [{}])[0]
        self.speaker = str(q0.get("speaker") or self.sc.get("chair_name") or "Socrates")
        kok = str(q0.get("kokoro") or self.sc.get("chair_kokoro") or "bm_george")
        self.voice = {"socrates": kok}
        self.opening = " ".join(x for x in (str(q0.get("intro") or "").strip(), str(q0.get("question") or "").strip()) if x)
        if not self.opening:
            self.opening = "Tell me plainly, friend: how would you define %s?" % (self.sc.get("title") or "this idea")
        self.turns: "list[tuple[str, str]]" = [("Socrates", self.opening)]
        self.started_t = time.monotonic()
        self.gone = False

    def enter(self) -> None:
        if not self.view:
            self.say("socrates", self.opening, self.your_turn)
            self.app.redraw()

    def name_of(self, who: str) -> str:
        return "You" if who == "you" else self.speaker

    def _socrates_system(self) -> str:
        hooks = self.sc.get("socratic_hooks") or {}
        cex = "; ".join(str(x) for x in (hooks.get("counterexamples") or [])[:4])
        dist = "; ".join(str(x) for x in (hooks.get("expected_distinctions") or [])[:4])
        return (
            "You are %s conducting a live, tight-loop Socratic dialogue on: %s.\n"
            "Setting: %s\n"
            "Rules: speak in plain, warm, crisp speech (under 80 words, whole sentences, no Markdown, no lists). "
            "First briefly reflect or test ONE exact claim the learner just made; then offer ONE vivid counterexample, "
            "edge case, or sharp distinction and end with ONE penetrating question. Never lecture or hand over the answer.\n"
            "%s%s"
            % (
                self.speaker,
                self.sc.get("title", ""),
                self.sc.get("setting", ""),
                ("Helpful counterexamples to draw on when apt: " + cex + "\n") if cex else "",
                ("Key distinctions to test: " + dist + "\n") if dist else "",
            )
        )

    def sent(self, text: str) -> None:
        if self.gone:
            return
        self.hush()
        self.yours = False
        self.turns.append(("Learner", text))
        self.show("you", text)
        self.busy = "%s is reflecting…" % self.speaker
        self.app.redraw()

        transcript = "\n".join("%s: %s" % (who, msg) for who, msg in self.turns[-10:])
        usr = transcript + "\n\n(Respond as %s in <=80 spoken words, pressing one distinction or counterexample.)" % self.speaker

        def got(ok: bool, raw: str) -> None:
            if self.gone:
                return
            self.busy = ""
            if not ok or not raw.strip():
                self.note = "Could not reach model — tap Send to try again"
                self.your_turn()
                self.app.redraw()
                return
            reply = re.sub(r"[*_#`]+", "", raw).strip()
            self.turns.append(("Socrates", reply))
            self.app.logm("socratic_live: reply (%d words)" % len(reply.split()))
            self.say("socrates", reply, self.your_turn)
            self.app.redraw()

        self.request("socrates", self._socrates_system(), usr, got, 320, voiced=True)

    def _finish_and_save(self) -> None:
        learner_turns = [msg for who, msg in self.turns if who == "Learner" and msg.strip()]
        if learner_turns:
            take = self.sync.store.create_take(self.sid, mode="live")
            full_tr = "\n".join("%s: %s" % (who, msg) for who, msg in self.turns)
            secs = max(10, int(round(time.monotonic() - self.started_t)))
            take["answers"] = [{
                "q_idx": 0,
                "audio_file": "",
                "seconds": secs,
                "cut": False,
                "transcript": full_tr,
            }]
            take["status"] = "pending_upload"
            take["note"] = "Live dialogue (%d turns) · grading…" % len(learner_turns)
            self.sync.store.save_take(self.sid, take["id"], take)
            self.sync.grade_or_upload_take(self.sid, take["id"])
            self.app.toast("Dialogue saved · grading now")
        self.gone = True
        self.leave()
        self.app.pop()

    def right_tap(self) -> None:
        self._finish_and_save()

    def back(self) -> None:
        self._finish_and_save()


# ---- Screen 6: Dynamic Evolving Live Incident / Clinical Simulation (protocol_drill archetype) ----

class ProtocolLiveScreen(stage.Stage):
    """Live branching incident / clinical case simulation for protocol_drill scenarios (Fire Chief ICS,
    Doctor Oral Boards, NREMT Trauma): gives realistic radio/exam updates in response to your orders,
    escalates with authentic curveballs (e.g., Mayday, hemodynamic crash), and grades the finished run
    against the scenario's hidden Critical Criteria Checklist."""
    name = "debate_protocol_live"
    right_label = "End"

    def __init__(self, app, sid: str, sync: ScenarioSync) -> None:
        super().__init__(app)
        self.sid = sid
        self.sync = sync
        self.sc = sync.store.get_scenario(sid) or {}
        self.title = str(self.sc.get("title") or "Live Simulation")[:24]
        q0 = (self.sc.get("questions") or [{}])[0]
        self.speaker = str(q0.get("speaker") or self.sc.get("chair_name") or "Incident Control")
        kok = str(q0.get("kokoro") or self.sc.get("chair_kokoro") or "bm_lewis")
        self.voice = {"control": kok}
        self.opening = " ".join(x for x in (str(q0.get("intro") or "").strip(), str(q0.get("question") or "").strip()) if x)
        if not self.opening:
            self.opening = "You are on scene for %s. Give your initial size-up and first actions." % (self.sc.get("title") or "this incident")
        self.turns: "list[tuple[str, str]]" = [("Control", self.opening)]
        self.phase_n = 1
        self.started_t = time.monotonic()
        self.gone = False

    def _turn(self) -> None:
        self.app.logm("protocol_live: your turn")
        self.your_turn()

    def enter(self) -> None:
        if not self.view:
            self.app.logm("protocol_live: started (%s)" % self.title)
            self.say("control", self.opening, self._turn)
            self.app.redraw()

    def name_of(self, who: str) -> str:
        return "You" if who == "you" else self.speaker

    def draw_top(self, d: Draw, top: float) -> float:
        lbl = "LIVE SIMULATION · UPDATE %d · TAP END TO GRADE" % self.phase_n
        d.text_box(SEMI, 8.2, MARGIN, top - 6, W, 24, LEFT, GRAY, lbl)
        return top + 24.0

    def _sim_system(self) -> str:
        chk = self.sc.get("checklist") or []
        chk_lines = ", ".join(
            ("%s%s" % (str(c.get("item", "")), " [CRITICAL]" if c.get("critical") else ""))
            for c in chk[:14] if isinstance(c, dict)
        )
        if self.phase_n == 1:
            pacing = (
                "PHASE 1 UPDATE: Briefly acknowledge the exact orders or assessments the candidate just gave, "
                "report realistic immediate findings (e.g., 360 observations, radio reports, vitals, ECG/imaging, or "
                "physical findings) ONLY for things they actually asked for or acted on, and add one developing "
                "operational or clinical pressure. Ask what they order next."
            )
        elif self.phase_n == 2:
            pacing = (
                "PHASE 2 ESCALATION: Deliver ONE urgent, realistic high-stakes complication appropriate to this "
                "scenario (for Fire/ICS: an urgent interior radio MAYDAY with a trapped/disoriented firefighter or "
                "structural roof sag; for medical/trauma: acute shock, arrhythmia, or sudden airway/neuro decline) "
                "while reporting results of their prior orders. Demand their immediate command."
            )
        elif self.phase_n == 3:
            pacing = (
                "PHASE 3 FOLLOW-THROUGH: Report the realistic outcome of their emergency intervention (e.g., RIT "
                "progress & PAR status, or hemodynamic response to medication/procedure). If a major hazard or "
                "critical step remains unaddressed, press them on it through realistic field/clinical consequences "
                "without ever naming the checklist item directly."
            )
        else:
            pacing = (
                "PHASE 4 WRAP-UP: Report the final stabilization or disposition outcome resulting from their orders, "
                "and concisely tell them the scenario is complete and they can tap End for their checklist debrief."
            )
        return (
            "You are %s running a live, dynamic oral simulation for: %s.\n"
            "Setting: %s\n"
            "Hidden Critical Checklist (NEVER recite, hint at, or coach on these — only play the real world truthfully "
            "so omissions have realistic consequences): %s\n\n"
            "%s\n"
            "Rules: speak in crisp, authentic radio/clinical speech (under 85 words, whole sentences, no Markdown, "
            "no bullet lists, no stage directions). Never break character or praise/grade during the live simulation."
            % (self.speaker, self.sc.get("title", ""), self.sc.get("setting", ""), chk_lines, pacing)
        )

    def sent(self, text: str) -> None:
        if self.gone:
            return
        self.hush()
        self.yours = False
        self.turns.append(("Candidate", text))
        self.show("you", text)
        self.busy = "Field update incoming…"
        self.app.redraw()

        transcript = "\n".join("%s: %s" % (who, msg) for who, msg in self.turns[-10:])
        usr = transcript + "\n\n(Deliver the next live operational/clinical update in <=85 crisp spoken words.)"

        def got(ok: bool, raw: str) -> None:
            if self.gone:
                return
            self.busy = ""
            if not ok or not raw.strip():
                self.note = "Could not reach model — tap Send to try again"
                self.your_turn()
                self.app.redraw()
                return
            reply = re.sub(r"[*_#`]+", "", raw).strip()
            self.phase_n += 1
            self.turns.append(("Control", reply))
            self.app.logm("protocol_live: update %d (%d words)" % (self.phase_n, len(reply.split())))
            self.say("control", reply, self._turn)
            self.app.redraw()

        self.request("control", self._sim_system(), usr, got, 340, voiced=True)

    def _finish_and_save(self) -> None:
        cand_turns = [msg for who, msg in self.turns if who == "Candidate" and msg.strip()]
        if cand_turns:
            take = self.sync.store.create_take(self.sid, mode="live")
            full_tr = "\n".join("%s: %s" % (who, msg) for who, msg in self.turns)
            secs = max(15, int(round(time.monotonic() - self.started_t)))
            take["answers"] = [{
                "q_idx": 0,
                "audio_file": "",
                "seconds": secs,
                "cut": False,
                "transcript": full_tr,
            }]
            take["status"] = "pending_upload"
            take["note"] = "Live simulation (%d orders) · grading…" % len(cand_turns)
            self.sync.store.save_take(self.sid, take["id"], take)
            self.sync.grade_or_upload_take(self.sid, take["id"])
            self.app.toast("Simulation saved · grading checklist")
        self.gone = True
        self.leave()
        self.app.pop()

    def right_tap(self) -> None:
        self._finish_and_save()

    def back(self) -> None:
        self._finish_and_save()
