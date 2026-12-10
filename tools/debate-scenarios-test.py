#!/usr/bin/env python3
"""
tools/debate-scenarios-test.py — End-to-end rossini-host tap + HTTP stub + screenshot test for
Debate's Scenarios ("Sittings"), Saved Threads, Full-Screen Offline Walk Takes & Ask Socrates (+ New):
  1. Home renders 3 live stages + Scenarios & Takes card + '+ New' header button.
  2. ScenariosScreen auto-syncs with ABVStudio /debate HTTP stub: mirrors remote Olive Garden Hostess
     scenario, downloads real greyscale room scene.jpg + pre-rendered q1.mp3, alongside the 4 starters.
  3. ScenarioDetailScreen displays the room scene illustration banner, Walk Take / Live Dialogue buttons,
     and Take history.
  4. WalkRunScreen runs an offline Walk Take via SPECTRUM_HEARD, uploads WAV/transcript to Studio stub,
     polls graded BARS Take + debrief.mp3, and renders TakeReviewScreen (3-pill BARS scorecard).
  5. Built-in NREMT Paramedic Trauma starter runs a local fallback Walk Take omitting BSI/PPE and renders
     TakeReviewScreen with deterministic Critical Miss + checklist rows.
  6. SocratesAskScreen ('+ New') taps quick idea, aligns with Socrates, renders Ready-to-Build Brief card,
     and submits POST /debate/scenarios cleanly.
Run: python3 -I tools/debate-scenarios-test.py [BUILD_DIR/rossini-host] [--shots DIR]
"""
import http.server
import io
import json
import os
import shutil
import stat
import sys
import tempfile
import threading
import time
import urllib.parse

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "py"))
sys.path.insert(0, os.path.join(ROOT, "pyapps", "debate"))

from drive import Slate

# Minimal valid greyscale PNG (pure stdlib, zero PIL required) simulating a generated e-ink room scene
def _make_scene_jpg() -> bytes:
    import struct, zlib
    w, h = 240, 135
    rows = []
    for y in range(h):
        row = bytearray([0])
        for x in range(w):
            # Simple sketched conference table + 3 silhouettes on paper white
            if y >= 92 and 14 <= x <= 226:
                v = 185 if y > 96 else 30
            elif 42 <= y < 92 and any((x - cx) ** 2 + (y - 58) ** 2 < 220 for cx in (64, 120, 176)):
                v = 65
            elif 72 <= y < 92 and any(abs(x - cx) < 24 for cx in (64, 120, 176)):
                v = 120
            else:
                v = 242
            row.append(v)
        rows.append(bytes(row))
    raw = b"".join(rows)
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")


SAMPLE_JPG = _make_scene_jpg()
SAMPLE_MP3 = b"ID3-FAKE-MP3-AUDIO"

REMOTE_SCENARIO = {
    "id": "abcdef1234567890",
    "title": "Olive Garden Hostess",
    "subtitle": "Quiet corner booth · Hospitality BARS",
    "archetype": "oral_board",
    "setting": "A quiet corner booth at Olive Garden before dinner rush: the friendly shift manager smiles across a laminated menu while the general manager takes notes.",
    "status": "ready",
    "note": "Ready offline · 2 questions",
    "has_scene": True,
    "audio_files": ["intro.mp3", "q1.mp3", "q2.mp3"],
    "created": 1796900000.0,
    "updated": 1796900100.0,
    "takes": [],
    "scenario": {
        "title": "Olive Garden Hostess",
        "subtitle": "Quiet corner booth · Hospitality BARS",
        "archetype": "oral_board",
        "setting": "A quiet corner booth at Olive Garden before dinner rush.",
        "chair_name": "Carla",
        "chair_voice": "woman",
        "intro": "Thanks for sitting down with us before the rush.",
        "time_limit_s": 300,
        "questions": [
            {
                "speaker": "Carla", "role": "General Manager", "voice": "woman", "type": "behavioral_pbdi",
                "competency": "Guest warmth under pressure", "intro": "I am Carla, the GM.",
                "question": "Tell us about a time you calmed an upset customer during a rush. What did you personally do and what happened?",
                "parts": ["The tense situation", "Your personal action", "Result for the guest"],
                "bars": {"1": "Defensive", "3": "Warm and helpful", "5": "Immediate empathy, personal ownership, turned guest loyal"},
            },
            {
                "speaker": "Marco", "role": "Shift Lead", "voice": "man", "type": "situational",
                "competency": "Seating rotation & teamwork", "intro": "I am Marco.",
                "question": "A family of six has waited 40 minutes while two servers just got double-sat. How do you handle both the guests and the floor?",
                "parts": ["Communicating with the family", "Coordinating servers", "Fair rotation"],
                "bars": {"1": "Ignores servers", "3": "Updates family and checks servers", "5": "Proactive honest ETA, manager assist, protects server balance"},
            },
        ],
        "checklist": [],
    },
}

MOCK_LLM = r'''#!/usr/bin/env python3
import json, sys

def say(e, v):
    sys.stdout.write(json.dumps({"e": e, "v": v}, separators=(",", ":")) + "\n")
    sys.stdout.flush()

req = json.load(open(sys.argv[1]))
system = req.get("system", "")
user = req["messages"][-1]["content"]

if "design a custom spoken-practice Scenario Pack" in system:
    text = (
        "Wonderful — a quiet corner booth before the Friday rush is a great stage for hospitality under pressure. "
        "I have your scenario ready to build.\n"
        'BRIEF: {"title": "Olive Garden Hostess", "archetype": "oral_board", '
        '"setting": "Quiet corner booth at Olive Garden before dinner rush with a friendly shift lead and observant GM.", '
        '"prompt": "Interview me to be a hostess at an Olive Garden restaurant at a quiet booth before dinner rush."}'
    )
elif "running a live, dynamic oral simulation" in system:
    if "PHASE 2 ESCALATION" in system:
        text = "Command from Interior Division, MAYDAY MAYDAY MAYDAY, roof sagging on Charlie side and breath sounds are absent on the right chest! What is your immediate order?"
    else:
        text = "Copy your initial orders. Primary crew confirms heavy black smoke pushing from Charlie eaves and pulse is 128 weak radial. What do you order next?"
elif "NREMT / OSCE oral-station proctor" in system:
    text = json.dumps({
        "items": [
            {"id": "c1", "item": "BSI / PPE verbalized", "critical": True, "status": "missed", "evidence": "omitted"},
            {"id": "c2", "item": "Scene safety confirmed", "critical": True, "status": "hit", "evidence": "scene is safe"},
            {"id": "c3", "item": "Mechanism of injury (MOI) identified", "critical": False, "status": "hit", "evidence": "motorcycle crash"},
            {"id": "c4", "item": "Number of patients verified", "critical": False, "status": "hit", "evidence": "one rider"},
            {"id": "c5", "item": "Additional resources requested", "critical": False, "status": "hit", "evidence": "called ALS"},
            {"id": "c6", "item": "C-spine stabilization considered early", "critical": True, "status": "hit", "evidence": "holding c-spine"},
            {"id": "c7", "item": "General impression & AVPU responsiveness", "critical": False, "status": "hit", "evidence": "groaning verbal"},
            {"id": "c8", "item": "Airway assessment & patency", "critical": True, "status": "hit", "evidence": "checking airway"},
            {"id": "c9", "item": "Breathing assessment & high-flow O2 / chest check", "critical": True, "status": "hit", "evidence": "high flow oxygen"},
            {"id": "c10", "item": "Circulation & immediate major hemorrhage control", "critical": True, "status": "hit", "evidence": "tourniquet on thigh"},
            {"id": "c11", "item": "Rapid head-to-toe trauma scan & baseline vitals", "critical": False, "status": "partial", "evidence": "quick scan"},
            {"id": "c12", "item": "High-priority transport decision verbalized", "critical": True, "status": "hit", "evidence": "load and go"},
        ],
        "strongest": "Rapid tourniquet application for the thigh bleed and decisive load-and-go transport.",
        "gap": "You omitted BSI and PPE before patient contact — an automatic NREMT critical criterion.",
        "debrief": "Strong trauma tempo overall — you controlled the thigh bleed with a tourniquet and called load-and-go immediately. However, you never verbalized BSI and PPE before approaching the patient, which is an automatic critical fail. On Take 2, say BSI scene safe in your very first breath.",
        "aporia": "Why does NREMT weigh scene safety and BSI ahead of immediate hemorrhage intervention?",
    })
else:
    text = "Ready."

for i in range(0, len(text), 64):
    say("text", text[i:i + 64])
say("message", {"role": "assistant", "content": [{"type": "text", "text": text}]})
say("done", "end_turn")
'''


def start_stub():
    state = {"events": [], "takes": {}, "created_scenarios": []}
    lock = threading.Lock()

    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *_a): pass

        def send_json(self, code, obj):
            b = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(b)))
            self.end_headers()
            self.wfile.write(b)

        def do_GET(self):
            p = urllib.parse.urlsplit(self.path).path
            with lock:
                if p == "/debate/scenarios":
                    state["events"].append("GET /scenarios")
                    sc = dict(REMOTE_SCENARIO)
                    sc["takes"] = [
                        {"id": tid, "take_num": t["take_num"], "status": t["status"],
                         "verdict": t["verdict"], "score_label": t["score_label"],
                         "has_debrief_audio": True, "created": t["created"], "updated": t["updated"]}
                        for tid, t in state["takes"].items()
                    ]
                    return self.send_json(200, {"scenarios": [sc] + state["created_scenarios"]})
                if p == "/debate/scenarios/abcdef1234567890":
                    return self.send_json(200, REMOTE_SCENARIO)
                if p == "/debate/scenarios/abcdef1234567890/scene":
                    state["events"].append("GET /scene")
                    self.send_response(200)
                    self.send_header("Content-Type", "image/jpeg")
                    self.send_header("Content-Length", str(len(SAMPLE_JPG)))
                    self.end_headers()
                    self.wfile.write(SAMPLE_JPG)
                    return
                if p.startswith("/debate/scenarios/abcdef1234567890/audio/"):
                    state["events"].append("GET /audio")
                    self.send_response(200)
                    self.send_header("Content-Type", "audio/mpeg")
                    self.send_header("Content-Length", str(len(SAMPLE_MP3)))
                    self.end_headers()
                    self.wfile.write(SAMPLE_MP3)
                    return
                if p.endswith("/debrief.mp3"):
                    self.send_response(200)
                    self.send_header("Content-Type", "audio/mpeg")
                    self.send_header("Content-Length", str(len(SAMPLE_MP3)))
                    self.end_headers()
                    self.wfile.write(SAMPLE_MP3)
                    return
                parts = [x for x in p.split("/") if x]
                if len(parts) == 5 and parts[3] == "takes" and parts[4] in state["takes"]:
                    return self.send_json(200, state["takes"][parts[4]])
                self.send_json(404, {"error": "not found"})

        def do_POST(self):
            n = int(self.headers.get("Content-Length") or 0)
            body = self.rfile.read(n) if n > 0 else b""
            p = urllib.parse.urlsplit(self.path).path
            with lock:
                if p == "/debate/scenarios":
                    state["events"].append("POST /scenarios")
                    d = json.loads(body.decode("utf-8"))
                    new_sc = {
                        "id": "fedcba9876543210",
                        "title": (d.get("brief") or {}).get("title") or "New Scenario",
                        "subtitle": "Building on ABVStudio…",
                        "archetype": d.get("archetype") or "oral_board",
                        "setting": (d.get("brief") or {}).get("setting") or "",
                        "status": "writing",
                        "note": "Compiling rubric & room scene…",
                        "has_scene": False,
                        "audio_files": [],
                        "takes": [],
                        "created": time.time(),
                        "updated": time.time(),
                    }
                    state["created_scenarios"].append(new_sc)
                    return self.send_json(202, new_sc)
                if p == "/debate/scenarios/abcdef1234567890/takes":
                    state["events"].append("POST /takes")
                    d = json.loads(body.decode("utf-8")) if body else {}
                    tid = "1111222233334444"
                    state["takes"][tid] = {
                        "id": tid, "scenario_id": "abcdef1234567890", "take_num": 1, "mode": "offline",
                        "status": "recording", "answers": d.get("answers") or [], "grades": [],
                        "verdict": "", "score_label": "", "debrief": "", "aporia": "",
                        "has_debrief_audio": False, "created": time.time(), "updated": time.time(),
                    }
                    return self.send_json(201, state["takes"][tid])
                if p.endswith("/grade"):
                    state["events"].append("POST /grade")
                    tid = p.split("/")[-2]
                    t = state["takes"][tid]
                    t["status"] = "graded"
                    t["verdict"] = "Move forward"
                    t["score_label"] = "4.0/5 · Move forward"
                    t["grades"] = [
                        {"q_idx": 0, "speaker": "Carla", "bars_score": 4, "raw_bars_score": 4,
                         "strongest": "Warm empathy and immediate personal recovery.", "gap": "Add wait-time check."},
                        {"q_idx": 1, "speaker": "Marco", "bars_score": 4, "raw_bars_score": 4,
                         "strongest": "Protected double-sat servers while updating the family honestly.", "gap": "Mention comped breadsticks."},
                    ]
                    t["debrief"] = "You handled both hospitality questions with genuine warmth and crisp personal ownership. Carla liked how calmly you de-escalated the frustrated table, and Marco appreciated how you protected the double-sat servers instead of blindly dumping a six-top on them."
                    t["has_debrief_audio"] = True
                    return self.send_json(202, t)
                self.send_json(404, {"error": "not found"})

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
    th = threading.Thread(target=srv.serve_forever, daemon=True)
    th.start()
    return srv, state


def wait_for(fn, secs=15.0):
    t = time.monotonic() + secs
    while time.monotonic() < t:
        if fn():
            return True
        time.sleep(0.15)
    return False


def main():
    a = sys.argv[1:]
    shots = ""
    if "--shots" in a:
        i = a.index("--shots")
        shots = a[i + 1]
        del a[i:i + 2]
    host = a[0] if a else None

    srv, state = start_stub()
    port = srv.server_address[1]
    base_url = "http://127.0.0.1:%d/debate" % port

    with tempfile.TemporaryDirectory() as td:
        mock_llm = os.path.join(td, "mock_llm.py")
        open(mock_llm, "w").write(MOCK_LLM)
        os.chmod(mock_llm, os.stat(mock_llm).st_mode | stat.S_IXUSR)

        sec_dir = os.path.join(td, "sec")
        os.makedirs(os.path.join(sec_dir, "grants"), mode=0o700, exist_ok=True)
        ve = os.path.join(sec_dir, "voice.env")
        gr = os.path.join(sec_dir, "grants", "debate")
        open(ve, "w").write("API_KEY=test-key\nDEBATE_URL=%s\n" % base_url)
        open(gr, "w").write("keys=voice.env:API_KEY\nhost=127.0.0.1\n")
        for fp in (ve, gr):
            os.chmod(fp, 0o600)

        def save_shot(s, name):
            if shots:
                os.makedirs(shots, exist_ok=True)
                s.shot(os.path.join(shots, name + ".png"))

        # ---- 1. Home + Scenarios Library + Studio Room Scene + Walk Take + Graded BARS Review ----
        heard = [
            "I listened calmly to the upset couple, apologized directly without excuses, personally brought warm breadsticks and updated the kitchen ticket so their meal arrived in eight minutes.",
            "I would give the family of six an honest ten-minute update at the host stand, ask the manager to help clear a clean section, and stagger seating so neither server gets overwhelmed.",
        ]
        env = {
            "ROSSINI_LLM_STREAM_CMD": mock_llm,
            "ROSSINI_SECRETS": sec_dir,
            "SPECTRUM_PACE": "0",
            "SPECTRUM_HEARD": "|".join(heard),
        }
        s = Slate("debate", env=env, **({"host": host} if host else {}))
        try:
            assert wait_for(lambda: "GET /scene" in state["events"], 12.0), "1: Studio sync/scene failed: %r\n%s" % (state["events"], s.logtext())
            time.sleep(0.6)
            # Verify Studio sync pruned untouched text-only starter-* duplicates
            scen_root = os.path.join(s.home, "debate", "scenarios")
            dirs = sorted(os.listdir(scen_root)) if os.path.isdir(scen_root) else []
            assert dirs == ["srv-abcdef1234567890"], "1b: expected untouched starters pruned after Studio sync, got %r" % (dirs,)
            save_shot(s, "1a-tab-debate")
            # Tap Interview tab (middle of top segmented bar: x=262..496, y=100..150 -> 379, 125)
            s.tap(379, 125)
            time.sleep(0.6)
            save_shot(s, "1b-tab-interview")
            # Tap Scenario tab (right third: x=496..730, y=100..150 -> 613, 125)
            s.tap(613, 125)
            time.sleep(0.5)
            save_shot(s, "1c-tab-scenario")
            print("ok   1: Flattened Home tabs (Debate | Interview | Scenario) synced Studio scene & pruned starters")

            # Switch back to Interview tab and tap top-left card (Olive Garden Hostess: x=28..370, y=166..412 -> 199, 289)
            s.tap(379, 125)
            time.sleep(0.5)
            s.tap(199, 289)
            time.sleep(0.8)
            save_shot(s, "3-scenario-detail")

            # Tap Walk Take (left button under room scene: y ~ 88+14+236+10+56+12 = 416 -> tap 200, 445)
            s.tap(200, 445)
            assert wait_for(lambda: "POST /grade" in state["events"], 15.0), "2: Walk Take upload/grade failed: %r\n%s" % (state["events"], s.logtext())
            # Wait for auto-poll to pull graded Take AND the 'Graded:' toast to clear!
            time.sleep(5.5)
            save_shot(s, "3b-detail-graded")
            # Tap Take 1 row (y ~ 588..666 -> tap 379, 625)
            s.tap(379, 625)
            time.sleep(0.8)
            save_shot(s, "4-take-review-bars")
            print("ok   2: Studio Walk Take -> upload -> graded BARS TakeReviewScreen rendered")
        finally:
            s.close()

        # ---- 2. Built-in NREMT Paramedic Trauma Drill (Local Grader + Critical Fail) ----
        nremt_heard = [
            "Scene is safe, high-speed motorcycle crash, one patient, calling ALS and police for traffic, holding manual c-spine, patient groaning so verbal on AVPU, checking airway patent, placing high-flow oxygen, immediate tourniquet on the bleeding right thigh, quick trauma scan, load and go to trauma center.",
        ]
        s2 = Slate("debate:scenarios", env={
            "ROSSINI_LLM_STREAM_CMD": mock_llm,
            "SPECTRUM_PACE": "0",
            "SPECTRUM_HEARD": "|".join(nremt_heard),
        }, **({"host": host} if host else {}))
        try:
            time.sleep(0.8)
            # debate:scenarios opens Home on the Scenario tab where NREMT Trauma starter is Card 0 (199, 289)
            s2.tap(199, 289)
            time.sleep(0.6)
            # Tap Walk Take (left button under 174px setting card: x=28..370, y=290..366 -> tap 200, 328)
            s2.tap(200, 328)
            assert wait_for(lambda: "graded locally" in s2.logtext(), 15.0), "3: NREMT local grade failed!\n" + s2.logtext()
            time.sleep(2.8)  # wait for toast to clear
            # Tap Take 1 row on detail screen (y = 290+90+52 = 432..510 -> tap 379, 470)
            s2.tap(379, 470)
            time.sleep(0.8)
            save_shot(s2, "5-take-review-nremt")
            print("ok   3: Built-in NREMT Trauma Walk Take -> local Critical Miss checklist rendered")
        finally:
            s2.close()

        # ---- 2b. Live Simulation (ProtocolLiveScreen) on Scenario tab: multi-turn updates + escalation + End ----
        sim_heard = [
            "BSI scene safe, manual c-spine, check airway and place tourniquet on right thigh.",
            "Immediate needle decompression right chest, high-flow oxygen, load and go to trauma center.",
        ]
        s2b = Slate("debate:scenarios", env={
            "ROSSINI_LLM_STREAM_CMD": mock_llm,
            "SPECTRUM_PACE": "0",
            "SPECTRUM_HEARD": "|".join(sim_heard),
        }, **({"host": host} if host else {}))
        try:
            time.sleep(0.8)
            s2b.tap(199, 289)  # Scenario tab Card 0 (NREMT Trauma)
            time.sleep(0.5)
            # Tap Live Simulation (right button under 174px setting card: x=388..730, y=290..366 -> tap 560, 328)
            s2b.tap(560, 328)
            assert wait_for(lambda: "protocol_live: your turn" in s2b.logtext(), 10.0), "3a: Live Simulation did not open!\n" + s2b.logtext()
            # Hold glyph (200, 946) -> Send (653, 946) for Turn 1
            s2b.hold(200, 946, 0.5)
            assert wait_for(lambda: s2b.logtext().count("spectrum: heard") >= 1, 8.0), "3b0: heard 1 missing!\n" + s2b.logtext()
            s2b.tap(653, 946)
            assert wait_for(lambda: "protocol_live: update 2" in s2b.logtext(), 12.0), "3b: Live Simulation update 1 failed!\n" + s2b.logtext()
            assert wait_for(lambda: s2b.logtext().count("protocol_live: your turn") >= 2, 10.0), "3b2: turn 2 missing!\n" + s2b.logtext()
            save_shot(s2b, "10-protocol-live-sim")
            # Hold glyph -> Send for Turn 2 (triggers PHASE 2 ESCALATION / Mayday!)
            s2b.hold(200, 946, 0.5)
            assert wait_for(lambda: s2b.logtext().count("spectrum: heard") >= 2, 8.0), "3c0: heard 2 missing!\n" + s2b.logtext()
            s2b.tap(653, 946)
            assert wait_for(lambda: "protocol_live: update 3" in s2b.logtext(), 12.0), "3c: Live Simulation escalation failed!\n" + s2b.logtext()
            assert wait_for(lambda: s2b.logtext().count("protocol_live: your turn") >= 3, 10.0), "3c2: turn 3 missing!\n" + s2b.logtext()
            # Tap End in header (495, 44) -> saves & grades checklist take!
            s2b.tap(495, 44)
            assert wait_for(lambda: "graded locally" in s2b.logtext(), 15.0), "3d: Live Simulation End grade failed!\n" + s2b.logtext()
            print("ok   3b: Live Simulation (ProtocolLiveScreen) ran dynamic updates + escalation + checklist grade")
        finally:
            s2b.close()

        # ---- 3. Ask Socrates (+ New Scenario) Alignment -> Brief Card -> POST /debate/scenarios ----
        s3 = Slate("debate:ask", env={
            "ROSSINI_LLM_STREAM_CMD": mock_llm,
            "ROSSINI_SECRETS": sec_dir,
            "SPECTRUM_PACE": "0",
        }, **({"host": host} if host else {}))
        try:
            time.sleep(0.8)
            save_shot(s3, "6-ask-socrates")
            # Tap first quick idea pill ("Olive Garden hostess", y ~ 405..467 -> tap 379, 435)
            s3.tap(379, 435)
            assert wait_for(lambda: "debate: ask brief ready" in s3.logtext(), 12.0), "4: Ask Socrates brief failed!\n" + s3.logtext()
            time.sleep(0.8)
            save_shot(s3, "7-ask-brief")
            # Tap Build Scenario button at foot (y=908..992 -> tap 379, 950)
            s3.tap(379, 950)
            assert wait_for(lambda: "POST /scenarios" in state["events"], 12.0), "5: POST /scenarios failed: %r\n%s" % (state["events"], s3.logtext())
            print("ok   4: Ask Socrates (+ New) aligned brief & dispatched POST /debate/scenarios")
        finally:
            s3.close()

        # ---- 4. Regression: No headphones -> never claims Recording, Back leaves 0 ghost takes ----
        s4 = Slate("debate", env={}, **({"host": host} if host else {}))
        try:
            time.sleep(0.8)
            # Debate tab Card 0 is starter Socrates: What is Virtue? (199, 289) -> Detail -> Walk Take
            s4.tap(199, 289)
            time.sleep(0.5)
            # Walk Take (left button under 174px setting card: y = 102+174+14 = 290..366 -> tap 200, 328)
            s4.tap(200, 328)
            time.sleep(0.6)
            save_shot(s4, "8-walk-no-headphones")
            # Tap "Record answer now" button at footer (y = 878..966 -> tap 379, 920)
            s4.tap(379, 920)
            time.sleep(0.5)
            # Tap Back arrow in header (top-left: 44, 44)
            s4.tap(44, 44)
            time.sleep(0.5)
            # Must NOT have created any ghost take.json OR logged a bogus record path error!
            log4 = s4.logtext()
            assert "must go in the app's data folder" not in log4, "6a: bogus record path error!\n" + log4
            scen_root4 = os.path.join(s4.home, "debate", "scenarios")
            leftover = []
            for dname in os.listdir(scen_root4):
                tdir = os.path.join(scen_root4, dname, "takes")
                if os.path.isdir(tdir):
                    leftover.extend(os.listdir(tdir))
            assert not leftover, "6b: ghost take left on disk after Back without recording: %r" % (leftover,)
            print("ok   5: No-headphones Walk Take refused false recording & Back left 0 ghost takes")
        finally:
            s4.close()

        # ---- 4b. Regression (Ticket #209): Live Panel opens Olive Garden Interview (never Oral exam!) ----
        s5 = Slate("debate:interviews", env={
            "ROSSINI_LLM_STREAM_CMD": mock_llm,
            "ROSSINI_SECRETS": sec_dir,
        }, **({"host": host} if host else {}))
        try:
            assert wait_for(lambda: "GET /scene" in state["events"], 10.0)
            time.sleep(0.8)
            # Interview tab Card 0 is Olive Garden Hostess (199, 289) -> Detail -> Live Panel (right button: 560, 445)
            s5.tap(199, 289)
            time.sleep(0.6)
            s5.tap(560, 445)
            time.sleep(0.8)
            save_shot(s5, "9-olive-garden-live-panel")
            log5 = s5.logtext()
            assert "interview: scenario panel Carla" in log5, "6c: Live Panel did not launch Olive Garden Interview!\n" + log5
            assert "Nora" not in log5, "6d: Oral exam Nora leaked into Olive Garden Live Panel!\n" + log5
            print("ok   5b: Olive Garden Live Panel launches Carla & Marco Interview (never Oral exam)")
        finally:
            s5.close()

        # ---- 5. Unit check: ScenarioStore sanitizes stale 'recording' takes left by a crash ----
        import scenarios as scen_mod
        with tempfile.TemporaryDirectory() as td_st:
            st = scen_mod.ScenarioStore(td_st)
            sid0 = st.list_scenarios()[0]["id"]
            # Stale empty recording take -> auto-removed
            empty_td = st.tdir(sid0, "t-ghost")
            os.makedirs(empty_td, exist_ok=True)
            open(os.path.join(empty_td, "take.json"), "w").write(json.dumps({
                "id": "t-ghost", "take_num": 1, "status": "recording", "note": "Recording…", "answers": [], "created": 1.0,
            }))
            # Stale partial recording take (1 recorded answer) -> promoted to pending_upload
            part_td = st.tdir(sid0, "t-partial")
            os.makedirs(part_td, exist_ok=True)
            open(os.path.join(part_td, "take.json"), "w").write(json.dumps({
                "id": "t-partial", "take_num": 2, "status": "recording", "note": "Recording…",
                "answers": [{"q_idx": 0, "audio_file": "q1.wav", "seconds": 30}], "created": 2.0,
            }))
            takes = st.list_takes(sid0)
            assert len(takes) == 1 and takes[0]["id"] == "t-partial", "7a: stale sanitization failed: %r" % (takes,)
            assert takes[0]["status"] == "pending_upload", "7b: partial take not promoted: %r" % (takes[0],)
            assert not os.path.exists(empty_td), "7c: empty ghost take directory not deleted!"
            print("ok   6: ScenarioStore sanitized stale empty & partial 'recording' takes")

    srv.shutdown()
    print("debate-scenarios-test: ok")


if __name__ == "__main__":
    main()
