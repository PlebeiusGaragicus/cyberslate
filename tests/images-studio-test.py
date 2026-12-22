#!/usr/bin/env python3
"""
tests/images-studio-test.py — Images' Studio (pyapps/photos) by real touches on the Mac, the Studio a stand-in on
127.0.0.1 that keeps every call:
  1. Home asks for the capabilities, the batches and the recent pictures
  2. Create: the template chosen, the idea typed, an asset attached and given a scene note; Queue -> the Sending card
     (this server has no /studio/submit: the slate asks the compile and the batch itself) -> See progress
  3. the batch screen, grouped by prompt, asks for its status
  4. a group's More seeds -> +2 seeds: POST /studio/batches/{id}/groups/{node_id}/more
  5. + Make Another Prompt Variety: a direction typed, Queue: POST /studio/batches/{id}/varieties
  6. a picture's view: its star, Info (palette and lineage), Refine -> Finish in 40-step Full
  7. the batch's Edit: its draft back in Create (sketch and asset note), Med chosen, Queue (a server with
     /studio/submit now: all handed over) -> See progress follows the sending to its batch
  8. Home's ★ Favorites asks /studio/assets?starred=1
  9. the sketch pad: a stroke kept without a Done; Strict; 2 attempts × 3 variations × 2 seeds; Vary by… -> Camera
     angles; Queue uploads the sketch and sends the twelve

Usage: python3 -I tests/images-studio-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server
import json
import os
import shutil
import sys
import tempfile
import threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []


def check(name, good, why=""):
    ok.append(bool(good))
    print(("ok   " if good else "FAIL ") + name + ("" if good else "   " + str(why)[-400:]))


JPG = open(f"{ROOT}/tools/shots-seed/photos/grid/ph001.jpg", "rb").read()
KEY = "k-studio-test"
calls = []
starred = set()

CAPS = {
    "engines": [
        {"id": "qwen-image-2.1", "label": "Qwen 2.1", "ops": ["generate", "edit", "control"], "default_steps": 40,
         "supports_negative": True, "available": True, "missing": [], "has_fast": True, "fast_steps": 6,
         "step_cache": True, "edit_assist": True, "guidance": True, "max_inputs": 10},
        {"id": "qwen-image-2.1-turbo", "label": "Qwen 2.1 Turbo", "ops": ["generate", "edit", "control"], "default_steps": 8,
         "supports_negative": False, "available": True, "missing": [], "has_fast": False, "fast_steps": None,
         "step_cache": False, "edit_assist": True, "guidance": False, "max_inputs": 10},
        {"id": "flux3-klein", "label": "FLUX Klein", "ops": ["generate", "edit"], "default_steps": 16,
         "supports_negative": False, "available": True, "missing": [], "has_fast": False, "fast_steps": None,
         "step_cache": False, "edit_assist": False, "guidance": False, "max_inputs": 10},
    ],
    "styles": [
        {"id": "none", "label": "No Style", "short": "Follow your words", "color": True, "has_sample": False},
        {"id": "photo_color", "label": "35mm Color", "short": "Natural color film", "color": True, "has_sample": True},
        {"id": "cinematic", "label": "Cinematic", "short": "Atmospheric film still", "color": True, "has_sample": True},
        {"id": "concept", "label": "Concept Art", "short": "Painterly illustration", "color": True, "has_sample": True},
    ],
    "templates": [
        {"id": "freeform", "label": "Freeform", "short": "Any picture from words", "width": 768, "height": 1024, "count": 6, "asset_kind": "", "needs_refs": False},
        {"id": "character_sheet", "label": "Character Sheet", "short": "Multi-view turnaround", "width": 1344, "height": 768, "count": 6, "asset_kind": "character", "needs_refs": False},
        {"id": "location", "label": "Location / Set", "short": "Empty scene plate", "width": 1024, "height": 768, "count": 6, "asset_kind": "scene", "needs_refs": False},
        {"id": "prop", "label": "Prop / Object", "short": "Isolated hero object", "width": 1024, "height": 1024, "count": 6, "asset_kind": "prop", "needs_refs": False},
        {"id": "scene_compose", "label": "Compose Scene", "short": "Combine tagged assets", "width": 1024, "height": 768, "count": 6, "asset_kind": "", "needs_refs": True},
        {"id": "portrait", "label": "Portrait", "short": "Character study", "width": 768, "height": 1024, "count": 6, "asset_kind": "character", "needs_refs": False},
    ],
    "queue": {"running": 0, "queued": 0, "loaded": "qwen-image-2.1", "paused": False},
    "tags": [{"tag": "cyberpunk", "count": 3}, {"tag": "detective", "count": 2}],
}


def make_batch(bid="b1", title="Mara Turnaround", extra_group=False):
    slots_g1 = [
        {"index": 0, "job_id": "j1", "node_id": "n1", "seed": 42, "label": "Golden hour low angle", "status": "done",
         "step": 6, "total_steps": 6, "take_id": "st1", "width": 1344, "height": 768, "vote": 0, "starred": "st1" in starred,
         "tags": ["character"], "is_preview": True, "details": "qwen-image-2.1 · generate · 1344×768 · seed 42 · 6 steps",
         "prompt": "Low-angle golden hour character turnaround of Mara."},
        {"index": 1, "job_id": "j2", "node_id": "n1", "seed": 43, "label": "Golden hour low angle", "status": "done",
         "step": 6, "total_steps": 6, "take_id": "st2", "width": 1344, "height": 768, "vote": 1, "starred": "st2" in starred,
         "tags": ["character"], "is_preview": True, "details": "qwen-image-2.1 · generate · 1344×768 · seed 43 · 6 steps",
         "prompt": "Low-angle golden hour character turnaround of Mara."},
    ]
    slots_g2 = [
        {"index": 2, "job_id": "j3", "node_id": "n2", "seed": 44, "label": "Misty harbor wide", "status": "done",
         "step": 6, "total_steps": 6, "take_id": "st3", "width": 1344, "height": 768, "vote": 0, "starred": "st3" in starred,
         "tags": ["character"], "is_preview": True, "details": "qwen-image-2.1 · generate · 1344×768 · seed 44 · 6 steps",
         "prompt": "Misty harbor wide view of Mara."},
    ]
    groups = [
        {"node_id": "n1", "index": 0, "label": "Golden hour low angle", "prompt": slots_g1[0]["prompt"],
         "engine": "qwen-image-2.1", "done": len(slots_g1), "total": len(slots_g1), "active": 0, "slots": slots_g1},
        {"node_id": "n2", "index": 1, "label": "Misty harbor wide", "prompt": slots_g2[0]["prompt"],
         "engine": "qwen-image-2.1", "done": len(slots_g2), "total": len(slots_g2), "active": 0, "slots": slots_g2},
    ]
    all_slots = list(slots_g1) + list(slots_g2)
    if extra_group:
        s3 = {"index": 3, "job_id": "j4", "node_id": "n3", "seed": 45, "label": "Rainstorm close-up", "status": "done",
              "step": 6, "total_steps": 6, "take_id": "st4", "width": 1344, "height": 768, "vote": 0, "starred": False,
              "tags": ["character"], "is_preview": True, "details": "qwen-image-2.1 · 6 steps",
              "prompt": "Close-up of Mara in a rainstorm."}
        groups.append({"node_id": "n3", "index": 2, "label": "Rainstorm close-up", "prompt": s3["prompt"],
                       "engine": "qwen-image-2.1", "done": 1, "total": 1, "active": 0, "slots": [s3]})
        all_slots.append(s3)
    return {
        "id": bid,
        "title": title,
        "project_id": "p1",
        "project_name": "CyberSlate Studio",
        "template": "character_sheet",
        "style": "cinematic",
        "intent": "weary courier Mara in patched green coat",
        "engine": "qwen-image-2.1",
        "engine_requested": "auto",
        "engine_reason": "Best for character sheet + attached ref",
        "sketch_id": "sk1",
        "sketch_mode": "guided_edit",
        "fast": True,
        "created_at": 1796000000,
        "updated_at": 1796000000,
        "group_count": len(groups),
        "total": len(all_slots),
        "done": len(all_slots),
        "running": 0, "queued": 0, "failed": 0, "cancelled": 0, "active": 0,
        "cover_take_id": "st1",
        "current_step": 0, "current_total_steps": 0, "est_remaining_s": 0.0,
        "slots": all_slots,
        "groups": groups,
        "draft": {
            "intent": "weary courier Mara in patched green coat",
            "template": "character_sheet",
            "style": "cinematic",
            "width": 1344, "height": 768,
            "engine": "auto", "fast": True, "varieties": 3, "seeds": 2,
            "sketch_id": "sk1", "sketch_mode": "guided_edit",
            "sketch_strokes": [{"size": "thin", "erase": False, "pts": [[0.1, 0.8], [0.9, 0.7]]}],
            "sketch_pins": [{"x": 0.7, "y": 0.3, "label": "lighthouse", "take_id": ""}],
            "refs": [{"take_id": "st1", "title": "Mara", "kind": "character", "note": "yellow umbrella"}],
            "project_id": "p1", "project_name": "CyberSlate Studio",
        },
    }


state = {"extra_group": False, "submit": False}   # submit: the server has POST /studio/submit (the first Queue: not)


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def send_json(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def send_bytes(self, code, body, ct="text/plain"):
        self.send_response(code)
        self.send_header("Content-Type", ct)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def authed(self):
        return self.headers.get("Authorization", "") == "Bearer " + KEY

    def do_GET(self):
        if not self.authed(): self.send_bytes(401, b"no"); return
        p = self.path
        calls.append(("GET", p, None))
        if p == "/photos/albums.tsv":
            self.send_bytes(200, b"p1\tCyberSlate Studio\timages\t3\t1796000000\tst1\t1344\t768\n")
        elif p == "/photos/studio/capabilities":
            self.send_json(200, CAPS)
        elif p.startswith("/photos/studio/batches?"):
            b = make_batch(extra_group=state["extra_group"])
            self.send_json(200, {"batches": [{k: v for k, v in b.items() if k not in ("slots", "groups", "draft")}]})
        elif p.startswith("/photos/studio/recent"):
            self.send_json(200, {"items": [
                {"id": "st1", "width": 1344, "height": 768, "title": "Mara", "starred": "st1" in starred, "vote": 1, "created": 1796000000},
                {"id": "st2", "width": 768, "height": 1024, "title": "Cliff", "starred": False, "vote": 0, "created": 1796000000},
            ], "total": 2})
        elif p == "/photos/studio/batches/s-1":   # (the sending: its batch, made at once here)
            self.send_json(200, make_batch("b1", "Mara Turnaround", extra_group=state["extra_group"]))
        elif p == "/photos/studio/batches/b1" or p == "/photos/studio/batches/bfin":
            b = make_batch("bfin" if p.endswith("/bfin") else "b1",
                           "Finish · Mara" if p.endswith("/bfin") else "Mara Turnaround",
                           extra_group=state["extra_group"])
            self.send_json(200, b)
        elif p.startswith("/photos/studio/assets"):
            items = [
                {"id": "st1", "node_id": "n1", "project_id": "p1", "project_name": "CyberSlate Studio",
                 "title": "Mara", "width": 1344, "height": 768, "created": 1796000000, "vote": 1,
                 "starred": True, "tags": ["cyberpunk"], "asset_kind": "character",
                 "asset_name": "Mara", "is_preview": True, "details": "qwen-image-2.1 · 6 steps", "prompt": "Mara"}
            ]
            self.send_json(200, {"items": items, "total": len(items), "tags": CAPS["tags"]})
        elif p.startswith("/photos/studio/takes/") and p.endswith("/info"):
            tid = p.split("/")[-2]
            self.send_json(200, {
                "id": tid, "node_id": "n1", "project_id": "p1", "project_name": "CyberSlate Studio",
                "title": "Mara Turnaround", "width": 1344, "height": 768, "seed": 42, "created": 1796000000,
                "vote": 0, "starred": tid in starred, "tags": ["cyberpunk", "courier"], "asset_kind": "character",
                "asset_name": "Mara", "visual_summary": "Courier Mara in green canvas coat", "is_preview": True,
                "can_finish": True, "can_upscale": True, "details": "qwen-image-2.1 · 1344×768 · seed 42 · 6 steps",
                "prompt": "Low-angle golden hour character turnaround of Mara.",
                "palette": {"names": ["warm amber", "forest", "slate blue"], "hex": ["#c87a32", "#2d5234", "#4a6580"]},
                "parents": [], "children": [],
            })
        elif p.startswith("/photos/studio/styles/") and ".jpg" in p:
            self.send_bytes(200, JPG, "image/jpeg")
        elif p.startswith("/photos/st") and ".jpg" in p:
            self.send_bytes(200, JPG, "image/jpeg")
        else:
            self.send_bytes(404, b"not found")

    def do_POST(self):
        if not self.authed(): self.send_bytes(401, b"no"); return
        n = int(self.headers.get("Content-Length", 0))
        body = json.loads(self.rfile.read(n).decode() or "{}")
        p = self.path
        calls.append(("POST", p, body))
        if p == "/photos/studio/submit":
            if not state["submit"]: self.send_json(404, {"detail": "Not Found"}); return
            self.send_json(202, {"id": "s-1", "title": "Mara", "pending": "writing", "active": 1, "total": 6, "done": 0,
                                 "slots": [], "groups": [], "status_text": "Qwen4 writing the prompts…"})
        elif p == "/photos/studio/compile":
            self.send_json(200, {
                "title": "Mara Turnaround",
                "engine": "qwen-image-2.1",
                "engine_requested": body.get("engine", "auto"),
                "engine_reason": "Best for character sheet + attached ref",
                "prompt": "Compiled Qwen 2.1 character sheet of Mara.",
                "negative_prompt": "", "visual_summary": "Mara in patched green coat",
                "tags": ["character", "courier"],
                "variants": [
                    {"label": "Golden hour low angle", "prompt": "Low-angle golden hour turnaround of Mara."},
                    {"label": "Misty harbor wide", "prompt": "Misty harbor turnaround of Mara."},
                    {"label": "Lantern twilight", "prompt": "Twilight lantern turnaround of Mara."},
                ][: max(1, int(body.get("varieties") or 3))],
                "family": "qwen21", "template": body.get("template", "freeform"), "style": body.get("style", "cinematic"),
                "by": "Qwen4 MoE", "seconds": 1.1,
            })
        elif p == "/photos/studio/sketches":
            auto_p = bool(body.get("new_project")) or (not body.get("project_id") and not body.get("project_name"))
            pid_out = "p_auto1" if auto_p else (body.get("project_id") or "p1")
            self.send_json(201, {
                "sketch_id": "sk1", "node_id": "nsk1", "project_id": pid_out,
                "project_name": ("Composition · " + pid_out[:4]) if auto_p else (body.get("project_name") or "CyberSlate Studio"),
                "auto_project": auto_p,
                "width": body.get("width", 768), "height": body.get("height", 1024),
                "stroke_count": len(body.get("strokes") or []),
                "pins": body.get("pins") or [],
            })
        elif p == "/photos/studio/batches":
            self.send_json(201, make_batch())
        elif p.startswith("/photos/studio/batches/") and p.endswith("/more"):
            self.send_json(201, make_batch())
        elif p.startswith("/photos/studio/batches/") and p.endswith("/varieties"):
            state["extra_group"] = True
            self.send_json(201, make_batch(extra_group=True))
        elif p.startswith("/photos/studio/takes/") and p.endswith("/star"):
            tid = p.split("/")[-2]
            if body.get("starred"): starred.add(tid)
            else: starred.discard(tid)
            self.send_json(200, {"id": tid, "starred": tid in starred})
        elif p.startswith("/photos/studio/takes/") and p.endswith("/finish"):
            self.send_json(201, make_batch("bfin", "Finish · Mara"))
        else:
            self.send_json(200, {})


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
URL = f"http://127.0.0.1:{srv.server_address[1]}/photos"

TMP = tempfile.mkdtemp(prefix="images-studio-test-")
seed = f"{TMP}/seed"
shutil.copytree(f"{ROOT}/tools/shots-seed", seed)
sec = f"{TMP}/sec"
os.makedirs(f"{sec}/grants", mode=0o700, exist_ok=True)
open(f"{sec}/photos.env", "w").write(f"PHOTOS_URL={URL}\nPHOTOS_KEY={KEY}\n")
open(f"{sec}/grants/photos", "w").write("keys=photos.env:PHOTOS_KEY\nhost=127.0.0.1\n")

V_STAR, V_CLOSE = 9, 6   # a picture's view (pyapps/photos/main.py): its star, its ✕ (it has no header)
THUMB0 = 100             # the batch screen: 100 + n, a picture


def called(m, path, since=0):
    """A call of method M to exactly PATH is among the stand-in's (those after the first SINCE)"""
    return any(mm == m and pp == path for mm, pp, _ in calls[since:])


def posts(path): return [b for m, pp, b in calls if m == "POST" and pp == path]


s = Slate("photos", host=host, seed=seed, env={"CYBERSLATE_FAKE_IP": "192.168.1.9", "CYBERSLATE_SECRETS": sec}, wait=2.5)
try:
    # 1. Home asks for the capabilities, the batches and the recent pictures
    s.wait_for(lambda: any(p.startswith("/photos/studio/recent") for _, p, _ in calls), 5)
    check("1. Home fetches capabilities, batches & recent mosaic",
          any(p == "/photos/studio/capabilities" for _, p, _ in calls)
          and any(p.startswith("/photos/studio/batches") for _, p, _ in calls)
          and any(p.startswith("/photos/studio/recent") for _, p, _ in calls), calls[:10])

    # 2. Create: Character Sheet, the idea, the asset Mara with a note of its own
    s.press("+ Create", 0.8)
    s.press("Freeform")                       # the template's pill: its choices
    s.press("Character Sh")
    s.press("Speak or tap your idea")
    s.type("weary courier Mara in patched green coat")
    s.press("Save", 0.8)
    s.press("+ Asset", 0.8)
    s.press("character · Mara", 0.5)
    s.press("Done (1)", 0.8)
    s.press("★ Mara")                         # the attached asset's chip: its note
    s.press("Type Note")
    s.type("holding a yellow umbrella")
    s.press("Save")
    s.press("Save Note")
    # Queue -> the Sending card; this server has no /studio/submit, so Qwen4's compile and the batch are asked from
    # the slate (3 varieties, Auto model, asset note, 3×2=6), the card waiting
    s.press("Queue", 0.3)
    s.wait_sees("See progress", 6)
    s.shot(f"{TMP}/sent.png")
    check("2a. the card: not closable while sending, then Close Images | See progress",
          not any(m == "GET" and p.startswith("/photos/studio/batches/b1") for m, p, _ in calls)
          and called("POST", "/photos/studio/submit"))
    s.press("See progress", 0.3)
    s.wait_for(lambda: called("GET", "/photos/studio/batches/b1"), 4)
    comp_call = next(iter(posts("/photos/studio/compile")), None)
    batch_call = next(iter(posts("/photos/studio/batches")), None)
    check("2. Auto Qwen4 compile sends engine=auto, varieties=3, spread=attempts & per-asset note",
          comp_call is not None and comp_call.get("engine") == "auto" and comp_call.get("varieties") == 3
          and comp_call.get("spread") == "attempts"
          and any("yellow umbrella" in (r.get("note") or "") for r in (comp_call.get("refs") or [])), comp_call)
    check("3. Queue submits 3 varieties × 2 seeds grouped batch with fresh auto canvas",
          batch_call is not None and batch_call.get("varieties") == 3 and batch_call.get("seeds") == 2
          and batch_call.get("engine_requested") == "auto"
          and batch_call.get("new_project") is True and batch_call.get("project_name") == "", batch_call)
    check("4. Grouped BatchScreen polls /studio/batches/b1", called("GET", "/photos/studio/batches/b1"), calls[-6:])

    # 4. the first group's More seeds -> +2 seeds
    s.press("More seeds")
    s.press("+2 seeds", 0.3)
    s.wait_for(lambda: called("POST", "/photos/studio/batches/b1/groups/n1/more"), 4)
    check("5. Per-group + Seeds calls /studio/batches/b1/groups/n1/more",
          any(m == "POST" and p == "/photos/studio/batches/b1/groups/n1/more" and b.get("count") == 2 for m, p, b in calls), calls[-6:])

    # 5. + Make Another Prompt Variety: a direction typed, Queue
    s.press("+ Make Another Prompt Variety", 0.8)
    s.press("Optional steering")              # the direction's box
    s.type("darker rainstorm, closer camera")
    s.press("Save")
    s.press("Queue", 0.3)
    s.wait_for(lambda: called("POST", "/photos/studio/batches/b1/varieties"), 4)
    var_call = next(iter(posts("/photos/studio/batches/b1/varieties")), None)
    check("6. Add Prompt Varieties sends direction + varieties × seeds",
          var_call is not None and "darker rainstorm" in (var_call.get("direction") or "")
          and var_call.get("varieties") == 2 and var_call.get("seeds") == 2, var_call)

    # 6. the first picture's view: its star, Info, Refine -> Finish in 40-step Full
    s.wait_sees("More seeds", 4)
    s.press_id(THUMB0, 1.0)
    s.press_id(V_STAR, 0.3)
    s.wait_for(lambda: called("POST", "/photos/studio/takes/st1/star"), 4)
    check("7. Starring a draft calls /studio/takes/st1/star",
          any(m == "POST" and p == "/photos/studio/takes/st1/star" and b.get("starred") is True for m, p, b in calls), calls[-5:])
    s.press("Info", 0.3)
    s.wait_for(lambda: called("GET", "/photos/studio/takes/st1/info"), 4)
    check("8. Info fetches palette & lineage (/studio/takes/st1/info)", called("GET", "/photos/studio/takes/st1/info"), calls[-5:])
    s.press("Hide")                           # Info, shut
    s.press("Refine", 0.8)
    s.press("Finish in 40-step Full", 0.3)
    s.wait_for(lambda: called("POST", "/photos/studio/takes/st1/finish"), 4)
    check("9. Refine -> Finish 40-step calls /studio/takes/st1/finish", called("POST", "/photos/studio/takes/st1/finish"), calls[-6:])

    # 7. back to the batch -> Edit: Create with its draft and sketch -> Med -> Queue
    s.wait_sees("Finish · Mara", 4)
    s.back(0.6)                               # the Finish batch -> the view
    s.press_id(V_CLOSE, 0.6)                  # the view -> the batch b1
    s.press("Edit", 0.8)
    s.press("Med", 0.5)                       # how closely the sketch is followed
    state["submit"] = True                    # (now a server with /studio/submit: the slate hands it all over)
    n_compile = len(posts("/photos/studio/compile"))
    n_submit = len(posts("/photos/studio/submit"))
    s.press("Queue", 0.3)
    s.wait_for(lambda: len(posts("/photos/studio/submit")) > n_submit, 5)
    s.wait_sees("See progress", 6)
    edit_sub = posts("/photos/studio/submit")[-1]
    edit_batch = edit_sub.get("batch") or {}
    check("10. Batch Edit restores sketch/draft, toggles Medium adherence & requests fresh auto canvas",
          edit_batch.get("sketch_mode") == "control_turbo_loose" and "Mara" in (edit_batch.get("intent") or "")
          and edit_batch.get("new_project") is True and edit_batch.get("project_id") == ""
          and (edit_sub.get("compile") or {}).get("sketch_mode") == "control_turbo_loose"
          and len(posts("/photos/studio/compile")) == n_compile, edit_sub)
    s.press("See progress", 0.3)              # the sending, then its batch
    check("10a. See progress follows the sending to its batch",
          s.wait_for(lambda: called("GET", "/photos/studio/batches/s-1"), 4), calls[-6:])

    # 8. back to Home (the sending's batch -> the batch b1 -> Home) -> ★ Favorites
    s.wait_sees("More seeds", 4)
    s.back(0.6); s.back(0.6)
    n_before_fav = len(calls)
    s.press("★ Favorites", 0.3)
    check("11. Favorites hero button queries /studio/assets?starred=1",
          s.wait_for(lambda: any(m == "GET" and p.startswith("/photos/studio/assets") and "starred=1" in p for m, p, _ in calls[n_before_fav:]), 4),
          calls[n_before_fav:])

    # 9. the sketch pad keeps a stroke with no Done; Strict; 2 attempts × 3 variations × 2 seeds = 12, steered by
    #    Vary by… -> Camera angles
    s.back(0.6)                               # Favorites -> Home
    s.press("+ Create", 0.8)
    s.press("+ Sketch", 0.8)
    s.swipe(420, 380, 600, 400, wait=0.5)     # a stroke drawn across the middle of the paper
    s.back(0.8)                               # ‹: Create again, the stroke kept
    s.press("Strict", 0.5)
    s.press("3 ▾", 0.5)                       # attempts
    s.press("2 attempts", 0.5)
    s.press("1 ▾", 0.5)                       # variations
    s.press("3 variations", 0.5)
    vary = ""
    try:
        s.press("Vary by")                    # the steering bar, there once there are variations
        s.press("Camera angles", 0.5)
        s.press("Save")
    except AssertionError as e: vary = "no Vary by… to press: " + str(e)[:200]
    s.press("Speak or tap your idea")
    s.type("rocky shore at dusk")
    s.press("Save")
    n_sk = len(posts("/photos/studio/sketches"))
    n_submit = len(posts("/photos/studio/submit"))
    s.press("Queue", 0.3)                     # uploads the sketch, sends the twelve
    s.wait_for(lambda: len(posts("/photos/studio/submit")) > n_submit, 5)
    sk_calls = posts("/photos/studio/sketches")
    last_sub = posts("/photos/studio/submit")[-1]
    last_comp = last_sub.get("compile") or {}
    last_batch = last_sub.get("batch") or {}
    check("12. Sketch auto-save + Strict + 2 attempts × 3 variations × 2 seeds = 12 + Vary by… + auto canvas",
          len(sk_calls) > n_sk and len(sk_calls[-1].get("strokes") or []) >= 1
          and sk_calls[-1].get("new_project") is True
          and last_batch.get("project_id") == "p_auto1" and last_batch.get("auto_name_project") is True
          and last_comp.get("attempts") == 2 and last_comp.get("variations") == 3
          and last_batch.get("attempts") == 2 and last_batch.get("variations") == 3
          and last_batch.get("seeds") == 2 and last_batch.get("count") == 12
          and last_comp.get("sketch_mode") == "control_turbo_strict"
          and last_comp.get("spread") == "explore"
          and "camera vantage point" in (last_comp.get("direction") or "").lower(),
          vary or (sk_calls[-1:] if sk_calls else [], last_comp, last_batch))
finally:
    s.close()
    srv.shutdown()
    shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
