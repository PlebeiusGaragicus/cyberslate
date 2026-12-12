"""
store.py — Local-only persistence for Pray sittings, custom guides, and DPO preference feedback.

All data stays on the Kindle under app.data/:
  sessions/<sid>.json     saved sittings (messages, style, mode, theme, optional feedback rating)
  custom_personas.json    user-created guides (always wrapped in personas.BASE_LAYER at prompt time)
  feedback.jsonl          append-only thumbs up/down + 'say it like this' preference notes
"""
import json
import os
import time
from typing import TypedDict

import personas


class Turn(TypedDict):
    role: str        # "user" | "assistant"
    text: str
    at: float


class Sitting(TypedDict):
    id: str
    persona_id: str
    persona_name: str
    tradition: str
    style: str       # "open" | "hall" | "learn"
    mode: str        # "spoken" | "quiet"
    theme: str
    created: float
    updated: float
    messages: "list[Turn]"
    talk: str
    practice_min: int
    rating: str      # "" | "up" | "down"
    feedback_note: str


PREVIEW_SITTINGS: "list[Sitting]" = [
    {
        "id": "prev-zen-01",
        "persona_id": "zen",
        "persona_name": "The Zen Teacher",
        "tradition": "Zen (Chan) Buddhism",
        "style": "open",
        "mode": "quiet",
        "theme": "",
        "created": 1794500000.0,
        "updated": 1794500600.0,
        "messages": [
            {"role": "assistant", "text": "Come in and sit down. What are you carrying with you right now?", "at": 1794500000.0},
            {"role": "user", "text": "My head has been racing all afternoon about work I haven't finished yet.", "at": 1794500180.0},
            {"role": "assistant", "text": "Notice how busy that storyteller is. Right here on the chair, is anything actually chasing you, or just the thought of tomorrow? Take three slow breaths—feel the cup warm in your hands first.", "at": 1794500260.0},
        ],
        "talk": "",
        "practice_min": 0,
        "rating": "up",
        "feedback_note": "",
    },
    {
        "id": "prev-metta-02",
        "persona_id": "metta",
        "persona_name": "Loving-Kindness",
        "tradition": "Vipassana & Metta",
        "style": "hall",
        "mode": "spoken",
        "theme": "Beginning again when attention wanders",
        "created": 1794413600.0,
        "updated": 1794414800.0,
        "messages": [
            {"role": "assistant", "text": "How did that quiet practice feel? Remember, noticing you wandered is the moment of mindfulness, not a failure.", "at": 1794414400.0},
            {"role": "user", "text": "My mind drifted five times in three minutes, but coming back felt calmer each time.", "at": 1794414550.0},
            {"role": "assistant", "text": "That is the whole muscle—five gentle fresh starts. Carry one quiet phrase into the evening: May I live with ease.", "at": 1794414700.0},
        ],
        "talk": "Most people think meditation fails the moment attention wanders...",
        "practice_min": 3,
        "rating": "",
        "feedback_note": "",
    },
    {
        "id": "prev-checkin-03",
        "persona_id": "checkin",
        "persona_name": "Evening Check-in",
        "tradition": "Daily Reflection",
        "style": "open",
        "mode": "quiet",
        "theme": "",
        "created": 1794327200.0,
        "updated": 1794327900.0,
        "messages": [
            {"role": "assistant", "text": "Hey—pull up a chair. How was today?", "at": 1794327200.0},
            {"role": "user", "text": "Long day, a little tired, though my walk after lunch cleared my head.", "at": 1794327400.0},
            {"role": "assistant", "text": "I'm glad you got that walk in. What felt heaviest about the rest of the day?", "at": 1794327600.0},
        ],
        "talk": "",
        "practice_min": 0,
        "rating": "",
        "feedback_note": "",
    },
]


def _atomic_write_json(path: str, obj: object) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(obj, f, ensure_ascii=False, indent=2)
    os.replace(tmp, path)


class PrayStore:
    def __init__(self, data_dir: str, preview: bool = False) -> None:
        self.root = data_dir
        self.preview = preview
        self.sess_dir = os.path.join(data_dir, "sessions")
        self.custom_path = os.path.join(data_dir, "custom_personas.json")
        self.fb_path = os.path.join(data_dir, "feedback.jsonl")
        os.makedirs(self.sess_dir, exist_ok=True)

    # ---- Personas (built-ins + custom) ----

    def list_custom_personas(self) -> "list[personas.Persona]":
        if not os.path.isfile(self.custom_path):
            return []
        try:
            with open(self.custom_path, "r", encoding="utf-8") as f:
                raw = json.load(f)
            if not isinstance(raw, list):
                return []
            out: "list[personas.Persona]" = []
            for item in raw:
                if isinstance(item, dict) and item.get("id") and item.get("name"):
                    out.append({
                        "id": str(item["id"]),
                        "name": str(item["name"]),
                        "short": str(item.get("short") or item["name"]),
                        "subtitle": str(item.get("subtitle") or "Personal contemplative guide"),
                        "tradition": str(item.get("tradition") or "Personal Practice"),
                        "voice": str(item.get("voice") or "bm_george"),
                        "img": str(item.get("img") or "custom.jpg"),
                        "prompt": str(item.get("prompt") or ""),
                        "opening": str(item.get("opening") or "Sit down and take a breath. What is on your mind today?"),
                        "themes": list(item.get("themes") or ["Presence and gratitude", "What matters most today"]),
                        "practice": str(item.get("practice") or "Take three slow, steady breaths and rest in quiet attention."),
                        "custom": True,
                        "notes": str(item.get("notes") or ""),
                    })
            return out
        except Exception:
            return []

    def all_personas(self) -> "list[personas.Persona]":
        return list(personas.BUILTINS) + self.list_custom_personas()

    def get_persona(self, pid: str) -> "personas.Persona | None":
        b = personas.builtin_by_id(pid)
        if b is not None:
            return b
        for p in self.list_custom_personas():
            if p["id"] == pid:
                return p
        return None

    def save_custom_persona(
        self,
        name: str,
        tradition: str,
        prompt: str,
        voice: str = "bm_george",
        notes: str = "",
        pid: str = "",
    ) -> personas.Persona:
        items = self.list_custom_personas()
        clean_name = " ".join(name.split())[:48] or "Quiet Guide"
        clean_trad = " ".join(tradition.split())[:64] or "Personal Practice"
        clean_prompt = prompt.strip() or (
            "You are a warm, attentive contemplative companion grounded in %s. "
            "Listen deeply, ask gentle questions, and help the user find clarity and compassion." % clean_trad
        )
        import uuid
        new_id = pid or ("custom-" + uuid.uuid4().hex[:10])
        entry: personas.Persona = {
            "id": new_id,
            "name": clean_name,
            "short": clean_name,
            "subtitle": clean_trad,
            "tradition": clean_trad,
            "voice": voice if voice in personas.VOICE_LABELS else "bm_george",
            "img": "custom.jpg",
            "prompt": clean_prompt,
            "opening": "Welcome. Take a breath—what would you like to sit with today?",
            "themes": [
                "Stepping back into stillness",
                "Carrying %s into everyday life" % clean_trad,
            ],
            "practice": "Rest with your breath for a few quiet minutes. Let thoughts pass without chasing them.",
            "custom": True,
            "notes": notes.strip(),
        }
        replaced = False
        for i, old in enumerate(items):
            if old["id"] == new_id:
                items[i] = entry
                replaced = True
                break
        if not replaced:
            items.append(entry)
        _atomic_write_json(self.custom_path, items)
        return entry

    def delete_custom_persona(self, pid: str) -> bool:
        items = self.list_custom_personas()
        kept = [p for p in items if p["id"] != pid]
        if len(kept) == len(items):
            return False
        _atomic_write_json(self.custom_path, kept)
        return True

    # ---- Sittings ----

    def new_sitting(
        self,
        persona: personas.Persona,
        style: str = "open",
        mode: str = "quiet",
        theme: str = "",
        talk: str = "",
        practice_min: int = 0,
    ) -> Sitting:
        now = time.time()
        import uuid
        sid = "sit-%d-%s" % (int(now), uuid.uuid4().hex[:6])
        return {
            "id": sid,
            "persona_id": persona["id"],
            "persona_name": persona["name"],
            "tradition": persona["tradition"],
            "style": style,
            "mode": mode,
            "theme": theme,
            "created": now,
            "updated": now,
            "messages": [],
            "talk": talk,
            "practice_min": int(practice_min),
            "rating": "",
            "feedback_note": "",
        }

    def save_sitting(self, sit: Sitting) -> None:
        if self.preview:
            return
        sit["updated"] = time.time()
        path = os.path.join(self.sess_dir, "%s.json" % sit["id"])
        _atomic_write_json(path, sit)

    def load_sitting(self, sid: str) -> "Sitting | None":
        if self.preview:
            for p in PREVIEW_SITTINGS:
                if p["id"] == sid:
                    return json.loads(json.dumps(p))
        path = os.path.join(self.sess_dir, "%s.json" % sid)
        if not os.path.isfile(path):
            return None
        try:
            with open(path, "r", encoding="utf-8") as f:
                data = json.load(f)
            if isinstance(data, dict) and data.get("id"):
                return data  # type: ignore[return-value]
        except Exception:
            pass
        return None

    def list_sittings(self, persona_id: str = "") -> "list[Sitting]":
        out: "list[Sitting]" = []
        if os.path.isdir(self.sess_dir):
            for fn in os.listdir(self.sess_dir):
                if not fn.endswith(".json"):
                    continue
                p = os.path.join(self.sess_dir, fn)
                try:
                    with open(p, "r", encoding="utf-8") as f:
                        d = json.load(f)
                    if isinstance(d, dict) and d.get("id") and d.get("messages"):
                        if not persona_id or d.get("persona_id") == persona_id:
                            out.append(d)  # type: ignore[arg-type]
                except Exception:
                    continue
        if not out and self.preview:
            for d in PREVIEW_SITTINGS:
                if not persona_id or d.get("persona_id") == persona_id:
                    out.append(json.loads(json.dumps(d)))
        out.sort(key=lambda s: float(s.get("updated") or s.get("created") or 0.0), reverse=True)
        return out

    def count_by_persona(self) -> "dict[str, int]":
        counts: "dict[str, int]" = {}
        if not os.path.isdir(self.sess_dir):
            if self.preview:
                for d in PREVIEW_SITTINGS:
                    pid = str(d.get("persona_id") or "")
                    counts[pid] = counts.get(pid, 0) + 1
            return counts
        idx_path = os.path.join(self.root, ".sittings_index.json")
        cached: "dict[str, dict]" = {}
        try:
            with open(idx_path, "r", encoding="utf-8") as f:
                raw = json.load(f)
            if isinstance(raw, dict) and raw.get("v") == 1 and isinstance(raw.get("items"), dict):
                cached = raw["items"]
        except (OSError, ValueError):
            cached = {}
        new_cache: "dict[str, dict]" = {}
        dirty = False
        any_real = False
        for ent in os.scandir(self.sess_dir):
            if not ent.name.endswith(".json") or not ent.is_file():
                continue
            try:
                st = ent.stat()
            except OSError:
                continue
            sz, mt = st.st_size, int(st.st_mtime_ns)
            rec = cached.get(ent.name)
            if isinstance(rec, dict) and rec.get("sz") == sz and rec.get("mt") == mt:
                pid = str(rec.get("pid") or "")
                has_msg = bool(rec.get("ok"))
                new_cache[ent.name] = rec
            else:
                pid, has_msg = "", False
                try:
                    with open(ent.path, "r", encoding="utf-8") as f:
                        d = json.load(f)
                    if isinstance(d, dict) and d.get("id") and d.get("messages"):
                        pid = str(d.get("persona_id") or "")
                        has_msg = True
                except Exception:
                    pass
                new_cache[ent.name] = {"sz": sz, "mt": mt, "pid": pid, "ok": has_msg}
                dirty = True
            if has_msg:
                any_real = True
                counts[pid] = counts.get(pid, 0) + 1
        if (dirty or len(new_cache) != len(cached)) and not self.preview:
            try:
                with open(idx_path + ".tmp", "w", encoding="utf-8") as f:
                    json.dump({"v": 1, "items": new_cache}, f, separators=(",", ":"))
                os.replace(idx_path + ".tmp", idx_path)
            except OSError:
                pass
        if not any_real and self.preview:
            for d in PREVIEW_SITTINGS:
                pid = str(d.get("persona_id") or "")
                counts[pid] = counts.get(pid, 0) + 1
        return counts

    def delete_sitting(self, sid: str) -> bool:
        path = os.path.join(self.sess_dir, "%s.json" % sid)
        if os.path.isfile(path):
            try:
                os.remove(path)
                return True
            except OSError:
                return False
        return False

    # ---- Preference feedback (for future local DPO / prompt tuning) ----

    def record_feedback(
        self,
        sit: Sitting,
        rating: str,
        rewrite: str = "",
    ) -> None:
        sit["rating"] = rating
        if rewrite.strip():
            sit["feedback_note"] = rewrite.strip()
        self.save_sitting(sit)
        if self.preview:
            return
        last_reply = ""
        for m in reversed(sit.get("messages") or []):
            if m.get("role") == "assistant":
                last_reply = str(m.get("text") or "")
                break
        rec = {
            "ts": time.time(),
            "session_id": sit["id"],
            "persona_id": sit["persona_id"],
            "style": sit["style"],
            "rating": rating,
            "reply": last_reply,
            "rewrite": rewrite.strip(),
        }
        try:
            os.makedirs(self.root, exist_ok=True)
            with open(self.fb_path, "a", encoding="utf-8") as f:
                f.write(json.dumps(rec, ensure_ascii=False) + "\n")
        except OSError:
            pass
