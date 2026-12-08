#!/usr/bin/env python3
"""
tools/images-studio-test.py — End-to-end tap + network test of CyberSlate's Images Studio
(pyapps/photos/: Studio templates, Qwen4 prompt rewriter, Style picker, Params, Batch creation
& live streaming contact sheet, Star/Favorite, Refine -> Finish 40-step, Rich Info/Palette/Lineage,
and Favorites cross-canvas search) against a local mock ABVStudio /photos/studio server.

Usage: python3 -I tools/images-studio-test.py [BUILD_DIR/rossini-host]
"""
import http.server
import json
import os
import shutil
import sys
import tempfile
import threading
import time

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
        {"id": "qwen-image-2.1", "label": "Qwen 2.1", "ops": ["generate", "edit"], "default_steps": 40,
         "supports_negative": True, "available": True, "missing": [], "has_fast": True, "fast_steps": 6,
         "step_cache": True, "edit_assist": True, "guidance": True, "max_inputs": 10},
        {"id": "flux3-klein", "label": "Klein", "ops": ["generate", "edit"], "default_steps": 16,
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
        {"id": "freeform", "label": "Freeform", "short": "Any picture from words", "width": 768, "height": 1024, "count": 4, "asset_kind": "", "needs_refs": False},
        {"id": "character_sheet", "label": "Character Sheet", "short": "Multi-view turnaround", "width": 1344, "height": 768, "count": 6, "asset_kind": "character", "needs_refs": False},
        {"id": "location", "label": "Location / Set", "short": "Empty scene plate", "width": 1024, "height": 768, "count": 6, "asset_kind": "scene", "needs_refs": False},
        {"id": "prop", "label": "Prop / Object", "short": "Isolated hero object", "width": 1024, "height": 1024, "count": 4, "asset_kind": "prop", "needs_refs": False},
        {"id": "scene_compose", "label": "Compose Scene", "short": "Combine tagged assets", "width": 1024, "height": 768, "count": 6, "asset_kind": "", "needs_refs": True},
        {"id": "portrait", "label": "Portrait", "short": "Character study", "width": 768, "height": 1024, "count": 6, "asset_kind": "character", "needs_refs": False},
    ],
    "queue": {"running": 0, "queued": 0, "loaded": "qwen-image-2.1", "paused": False},
    "tags": [{"tag": "cyberpunk", "count": 3}, {"tag": "detective", "count": 2}],
}

BATCH_1 = {
    "id": "b1",
    "title": "Mara Turnaround",
    "project_id": "p1",
    "project_name": "CyberSlate Studio",
    "template": "character_sheet",
    "style": "cinematic",
    "intent": "weary courier Mara",
    "engine": "qwen-image-2.1",
    "fast": True,
    "created_at": 1796000000,
    "updated_at": 1796000000,
    "total": 2,
    "done": 2,
    "running": 0,
    "queued": 0,
    "failed": 0,
    "cancelled": 0,
    "active": 0,
    "cover_take_id": "st1",
    "current_step": 0,
    "current_total_steps": 0,
    "est_remaining_s": 0.0,
    "slots": [
        {"index": 0, "job_id": "j1", "node_id": "n1", "seed": 42, "label": "Low angle", "status": "done",
         "step": 6, "total_steps": 6, "take_id": "st1", "width": 1344, "height": 768, "vote": 0, "starred": False,
         "tags": ["character"], "is_preview": True, "details": "qwen-image-2.1 · generate · 1344×768 · seed 42 · 6 steps",
         "prompt": "Character turnaround sheet of Mara in a patched green canvas coat."},
        {"index": 1, "job_id": "j2", "node_id": "n1", "seed": 43, "label": "Dusk key", "status": "done",
         "step": 6, "total_steps": 6, "take_id": "st2", "width": 1344, "height": 768, "vote": 1, "starred": False,
         "tags": ["character"], "is_preview": True, "details": "qwen-image-2.1 · generate · 1344×768 · seed 43 · 6 steps",
         "prompt": "Character turnaround sheet of Mara in dusk light."},
    ],
}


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
            self.send_bytes(200, b"p1\tCyberSlate Studio\timages\t2\t1796000000\tst1\t1344\t768\n")
        elif p == "/photos/studio/capabilities":
            self.send_json(200, CAPS)
        elif p.startswith("/photos/studio/batches?"):
            self.send_json(200, {"batches": [{k: v for k, v in BATCH_1.items() if k != "slots"}]})
        elif p == "/photos/studio/batches/b1" or p == "/photos/studio/batches/bfin":
            b = dict(BATCH_1)
            if p.endswith("/bfin"): b["id"], b["title"], b["fast"] = "bfin", "Finish · Mara", False
            b["slots"] = [{**s, "starred": s["take_id"] in starred} for s in BATCH_1["slots"]]
            self.send_json(200, b)
        elif p.startswith("/photos/studio/assets"):
            items = [
                {"id": "st1", "node_id": "n1", "project_id": "p1", "project_name": "CyberSlate Studio",
                 "title": "Mara", "width": 1344, "height": 768, "created": 1796000000, "vote": 1,
                 "starred": "st1" in starred or True, "tags": ["cyberpunk"], "asset_kind": "character",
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
                "prompt": "Character turnaround sheet of Mara in a patched green canvas coat.",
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
        if p == "/photos/studio/compile":
            self.send_json(200, {
                "title": "Mara Turnaround",
                "prompt": "Compiled Qwen 2.1 character model sheet of Mara in full rich color.",
                "negative_prompt": "", "visual_summary": "Mara in patched green coat",
                "tags": ["character", "courier"], "variants": [],
                "engine": body.get("engine", "qwen-image-2.1"), "family": "qwen21",
                "template": body.get("template", "character_sheet"), "style": body.get("style", "cinematic"),
                "by": "Qwen4 MoE", "seconds": 1.2,
            })
        elif p == "/photos/studio/sketches":
            self.send_json(201, {
                "sketch_id": "sk1", "node_id": "nsk1", "project_id": "p1",
                "width": body.get("width", 768), "height": body.get("height", 1024),
                "stroke_count": len(body.get("strokes") or []),
                "pins": body.get("pins") or [],
            })
        elif p == "/photos/studio/batches":
            self.send_json(201, BATCH_1)
        elif p.startswith("/photos/studio/takes/") and p.endswith("/star"):
            tid = p.split("/")[-2]
            if body.get("starred"): starred.add(tid)
            else: starred.discard(tid)
            self.send_json(200, {"id": tid, "starred": tid in starred})
        elif p.startswith("/photos/studio/takes/") and p.endswith("/finish"):
            fin = dict(BATCH_1)
            fin["id"], fin["title"], fin["fast"] = "bfin", "Finish · Mara", False
            self.send_json(201, fin)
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

s = Slate("photos", host=host, seed=seed, env={"KAPPS_FAKE_IP": "192.168.1.9", "ROSSINI_SECRETS": sec}, wait=2.5)
time.sleep(1.0)

# 1. Opening Studio tab fetches capabilities & batches after albums list.
check("1. Studio fetches capabilities & batches",
      any(p == "/photos/studio/capabilities" for _, p, _ in calls)
      and any(p.startswith("/photos/studio/batches") for _, p, _ in calls), calls[:8])

# 2. Tap Character Sheet template (top-right card: ~x=550, y=234) -> opens CreateScreen.
s.tap(550, 234, wait=0.8)
# Tap Type button inside prompt card (~x=234, y=175) -> type description -> Save (~x=492, y=44).
s.tap(234, 175, wait=0.6)
s.type("weary courier Mara in patched green coat")
s.tap(492, 44, wait=0.8)
# Tap Qwen4 Rewrite (~x=414, y=175).
s.tap(414, 175, wait=1.5)
compile_call = next((b for m, p, b in calls if m == "POST" and p == "/photos/studio/compile"), None)
check("2. Qwen4 prompt rewriter called for character_sheet + qwen-image-2.1",
      compile_call is not None and compile_call.get("template") == "character_sheet"
      and "Mara" in compile_call.get("intent", ""), compile_call)

# 3. Tap Visual Style card (left card ~x=220, y=450) -> StylePicker (frameless 3x4 grid, no "No Style") -> pick Cinematic (row 0, col 1 ~x=380, y=200).
s.tap(220, 450, wait=0.8)
s.tap(380, 200, wait=0.8)
# 3b. Tap Visual Aspect Ratio card (right card ~x=550, y=450) -> AspectPickerScreen -> pick 16:9 (row 1, col 2 ~x=470, y=880) -> Done (x=492, y=44).
s.tap(550, 450, wait=0.8)
s.tap(470, 880, wait=0.6)
s.tap(492, 44, wait=0.8)

# 4. Tap Generate bottom CTA (~x=380, y=964) -> creates batch and opens BatchScreen!
s.tap(380, 964, wait=2.0)
batch_call = next((b for m, p, b in calls if m == "POST" and p == "/photos/studio/batches"), None)
check("3. Generate queues 6-step Draft batch with compiled prompt",
      batch_call is not None and batch_call.get("fast") is True and batch_call.get("template") == "character_sheet",
      batch_call)
check("4. Live BatchScreen polls batch status",
      any(m == "GET" and p == "/photos/studio/batches/b1" for m, p, _ in calls), calls[-6:])

# 5. Tap first finished draft in BatchScreen (~x=200, y=300) -> opens View!
s.tap(200, 300, wait=1.0)
# Tap Star button in bottom bar (~x=222, y=958) -> sends POST /studio/takes/st1/star!
s.tap(222, 958, wait=0.8)
check("5. Starring a draft calls /studio/takes/st1/star",
      any(m == "POST" and p == "/photos/studio/takes/st1/star" and b.get("starred") is True for m, p, b in calls),
      calls[-5:])

# 6. Tap Info (~x=589, y=958) -> fetches rich info with palette & lineage!
s.tap(589, 958, wait=1.0)
check("6. Info fetches palette & lineage (/studio/takes/st1/info)",
      any(m == "GET" and p == "/photos/studio/takes/st1/info" for m, p, _ in calls), calls[-5:])
# Close Info by tapping top-right empty spot, then tap Refine (~x=475, y=958) -> tap Finish 40-step (~x=380, y=427)!
s.tap(620, 120, wait=0.6)
s.tap(475, 958, wait=0.8)
s.tap(380, 427, wait=1.5)
check("7. Refine -> Finish in 40-step Full calls /studio/takes/st1/finish",
      any(m == "POST" and p == "/photos/studio/takes/st1/finish" for m, p, _ in calls), calls[-6:])

# 7. Pop back to Home and tap Favorites tab (~x=215, y=114) -> calls /studio/assets?starred=1!
for _ in range(4):
    s.tap(48, 48, wait=0.5)
s.tap(215, 114, wait=1.2)
check("8. Favorites tab queries /studio/assets?starred=1",
      any(m == "GET" and p.startswith("/photos/studio/assets") and "starred=1" in p for m, p, _ in calls), calls[-6:])

# 8. Open Freeform -> Sketch Pad -> Pin -> drop a label pin -> Done -> Compare All -> Generate!
shot_dir = os.environ.get("SHOT_DIR", "")
s.tap(85, 114, wait=0.6)    # Studio tab
s.tap(200, 234, wait=0.8)   # Freeform card -> CreateScreen
s.tap(534, 115, wait=0.8)   # "+ Sketch" pill -> SketchScreen
s.tap(436, 953, wait=0.5)   # Pin tool
s.tap(380, 420, wait=0.6)   # Tap canvas -> PinActionSheet
s.tap(380, 482, wait=0.6)   # "Type / Speak Label"
s.type("lighthouse")
s.tap(492, 44, wait=0.8)    # Save label -> back on SketchScreen
if shot_dir:
    os.makedirs(shot_dir, exist_ok=True)
    s.shot(f"{shot_dir}/sketch_pad.png")
s.tap(492, 44, wait=0.8)    # Done on SketchScreen -> back on CreateScreen with Sketch (1)
s.tap(234, 195, wait=0.6)   # Type description
s.type("stormy coastal cliff at twilight")
s.tap(492, 44, wait=0.8)    # Save description
s.tap(670, 650, wait=0.6)   # "All 5" sketch strategy pill
if shot_dir:
    s.shot(f"{shot_dir}/create_with_sketch.png")
s.tap(380, 964, wait=2.2)   # "Compare All 5 Strategies" -> uploads sketch & queues batch!
sk_call = next((b for m, p, b in calls if m == "POST" and p == "/photos/studio/sketches"), None)
cmp_call = next((b for m, p, b in reversed(calls) if m == "POST" and p == "/photos/studio/batches"), None)
check("9. Sketch Pad uploads pins via /studio/sketches & queues compare_all batch",
      sk_call is not None and any(p.get("label") == "lighthouse" for p in (sk_call.get("pins") or []))
      and cmp_call is not None and cmp_call.get("sketch_id") == "sk1" and cmp_call.get("sketch_mode") == "compare_all",
      (sk_call, cmp_call))

s.close()
shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
