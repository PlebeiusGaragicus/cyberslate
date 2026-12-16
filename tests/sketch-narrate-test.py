#!/usr/bin/env python3
"""
tests/sketch-narrate-test.py — Unit & scenario tests for Images' narrated sketch correlator
(`pyapps/photos/sketch_narrate.py`).

Tests geometry classification, audio-touch clock calibration, word-timestamp phrase splitting,
multi-stroke clustering, undo filtering, starred-asset auto-linking, chronological LLM timeline
formatting, strict JSON validation + coordinate anchoring, and offline heuristic fallback.

Usage: python3 -I tests/sketch-narrate-test.py
"""
import json
import math
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "pyapps", "photos"))

import sketch_narrate as sn  # noqa: E402

ok = []


def check(name, cond, detail=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else ("   " + str(detail)[:300])))


# 1. Geometry classification
g_pt = sn.classify_geometry("point", [[0.78, 0.18]])
check("1a. point geometry + upper-right quadrant",
      g_pt["shape"] == "point" and g_pt["quadrant"] == "upper-right" and g_pt["center"] == [0.78, 0.18], g_pt)

g_horiz = sn.classify_geometry("stroke", [[0.08, 0.72], [0.45, 0.73], [0.88, 0.71]])
check("1b. horizontal line classified",
      g_horiz["shape"] == "horizontal_line" and g_horiz["scale"] == "large" and g_horiz["quadrant"] == "lower-center", g_horiz)

g_vert = sn.classify_geometry("stroke", [[0.25, 0.28], [0.26, 0.45], [0.25, 0.64]])
check("1c. vertical line classified",
      g_vert["shape"] == "vertical_line" and g_vert["quadrant"] == "middle-left", g_vert)

# Curved arc from left to right (bowed upward)
arc_pts = [[0.20 + 0.05 * i, 0.50 - 0.18 * math.sin(math.pi * i / 8.0)] for i in range(9)]
g_arc = sn.classify_geometry("stroke", arc_pts)
check("1d. curved arc classified", g_arc["shape"] == "arc", g_arc)

# Closed loop (circle)
loop_pts = [[0.50 + 0.12 * math.cos(2 * math.pi * i / 16.0), 0.50 + 0.12 * math.sin(2 * math.pi * i / 16.0)] for i in range(17)]
g_loop = sn.classify_geometry("stroke", loop_pts)
check("1e. closed loop classified",
      g_loop["shape"] == "closed_loop" and g_loop["quadrant"] == "center", g_loop)

g_reg = sn.classify_geometry("region", [[0.60, 0.10], [0.90, 0.10], [0.90, 0.30], [0.60, 0.30]])
check("1f. region highlight classified",
      g_reg["shape"] == "region" and g_reg["quadrant"] == "upper-right", g_reg)

# 2. Clock calibration (cyberslate-mic sco_skip_s + SCO buffer skew)
t_rec = 1000.0
t_stop = 1012.46   # 12.46 s wall time vs 12.00 s WAV -> 0.46 s startup skip
cal = sn.calibrate_gestures(
    [{"id": "g1", "kind": "point", "pts": [[0.2, 0.3]], "t0_mono": 1003.46, "t1_mono": 1003.56, "active": True}],
    t_rec_mono=t_rec,
    t_stop_mono=t_stop,
    audio_ms=12000,
)
check("2. clock calibration removes leading SCO beep skip",
      abs(cal[0]["t0_ms"] - 3000) <= 5 and abs(cal[0]["t1_ms"] - 3100) <= 5, cal)

# 3. Phrase segmentation with word timestamps (run-on deictic pivot + silence split)
runon_sent = [{
    "text": "Over here we have a rocky cliff and up in the sky on the right put a pale full moon",
    "start": 3000,
    "end": 9500,
    "words": [
        ("Over", 3000, 3200), ("here", 3220, 3420), ("we", 3450, 3550), ("have", 3580, 3760),
        ("a", 3780, 3840), ("rocky", 3860, 4200), ("cliff", 4220, 4600),
        ("and", 4900, 5050), ("up", 5070, 5200), ("in", 5220, 5320), ("the", 5340, 5420),
        ("sky", 5450, 5750), ("on", 5800, 5920), ("the", 5940, 6020), ("right", 6050, 6350),
        ("put", 6400, 6600), ("a", 6620, 6680), ("pale", 6700, 7000), ("full", 7020, 7300), ("moon", 7320, 7700),
    ],
}]
segs = sn.segment_phrases(runon_sent)
check("3a. run-on sentence splits on spatial pivot",
      len(segs) == 2 and "rocky cliff" in segs[0]["text"] and "full moon" in segs[1]["text"], segs)

# Plain-text fallback when word timestamps are absent
fb_segs = sn.segment_phrases([], full_text="A misty harbor at dawn. Put a sailboat on the left.", audio_ms=6000)
check("3b. fallback proportional segmentation works without word times",
      len(fb_segs) == 2 and fb_segs[0]["start_ms"] == 0 and fb_segs[1]["end_ms"] >= 5500, fb_segs)

# 4. Multi-stroke clustering + undo filtering + near pre-existing stroke detection
cabin_gestures = sn.calibrate_gestures(
    [
        # 3 strokes forming one timber cabin in the center (within 1.1 s)
        {"id": "g1", "kind": "stroke", "stroke_id": "s1", "pts": [[0.40, 0.50], [0.60, 0.50], [0.60, 0.68], [0.40, 0.68]], "t0_mono": 1002.4, "t1_mono": 1003.0, "active": True},
        {"id": "g2", "kind": "stroke", "stroke_id": "s2", "pts": [[0.38, 0.50], [0.50, 0.38], [0.62, 0.50]], "t0_mono": 1003.3, "t1_mono": 1003.8, "active": True},
        {"id": "g3", "kind": "stroke", "stroke_id": "s3", "pts": [[0.48, 0.60], [0.48, 0.68], [0.52, 0.68]], "t0_mono": 1004.0, "t1_mono": 1004.4, "active": True},
        # Undone bad tree on left
        {"id": "g4", "kind": "stroke", "stroke_id": "s4", "pts": [[0.10, 0.40], [0.15, 0.60]], "t0_mono": 1006.0, "t1_mono": 1006.8, "active": False, "undone_mono": 1007.5},
        # Accidental double-tap at upper-right
        {"id": "g5", "kind": "point", "stroke_id": "", "pts": [[0.82, 0.18]], "t0_mono": 1009.0, "t1_mono": 1009.1, "active": True},
        {"id": "g6", "kind": "point", "stroke_id": "", "pts": [[0.83, 0.19]], "t0_mono": 1009.4, "t1_mono": 1009.5, "active": True},
    ],
    t_rec_mono=1000.0, t_stop_mono=1012.38, audio_ms=12000,
)
acts_c, undone_c = sn.cluster_gestures(
    cabin_gestures,
    existing_strokes=[{"size": "thin", "erase": False, "pts": [[0.78, 0.16], [0.85, 0.21]]}],
)
check("4a. 3 cabin strokes cluster into 1 multi_stroke_shape act",
      len(acts_c) == 2 and acts_c[0]["stroke_count"] == 3 and acts_c[0]["shape"] == "multi_stroke_shape", acts_c)
check("4b. undone stroke filtered out of active acts and kept in undone list",
      len(undone_c) == 1 and undone_c[0]["id"] == "g4" and undone_c[0]["undone_ms"] > 6500, undone_c)
check("4c. double-tap merged + snapped near pre-existing stroke",
      acts_c[1]["kind"] == "point" and acts_c[1]["stroke_count"] == 2 and "prior_stroke_1" in acts_c[1]["near_existing_stroke"], acts_c[1])

# 5. Full Lighthouse + Starred Asset Scenario (Heuristic)
lh_sentences = [
    {"text": "Okay, I want a moody twilight oil painting.", "start": 0, "end": 2400, "words": [
        ("Okay,", 0, 300), ("I", 350, 450), ("want", 480, 700), ("a", 720, 800),
        ("moody", 820, 1200), ("twilight", 1220, 1700), ("oil", 1720, 1950), ("painting.", 1980, 2400),
    ]},
    {"text": "Over here we have a jagged rocky cliff sloping into waves.", "start": 3300, "end": 5600, "words": [
        ("Over", 3300, 3550), ("here", 3580, 3800), ("we", 3820, 3920), ("have", 3940, 4120),
        ("a", 4140, 4200), ("jagged", 4220, 4580), ("rocky", 4600, 4900), ("cliff", 4920, 5200),
        ("sloping", 5220, 5400), ("into", 5420, 5500), ("waves.", 5510, 5600),
    ]},
    {"text": "Right here is a tall stone lighthouse.", "start": 6000, "end": 8000, "words": [
        ("Right", 6000, 6250), ("here", 6270, 6500), ("is", 6520, 6650), ("a", 6670, 6750),
        ("tall", 6780, 7050), ("stone", 7080, 7400), ("lighthouse.", 7420, 8000),
    ]},
    {"text": "Up in the sky here put a bright full moon.", "start": 8600, "end": 10500, "words": [
        ("Up", 8600, 8750), ("in", 8770, 8850), ("the", 8870, 8950), ("sky", 8970, 9250),
        ("here", 9270, 9480), ("put", 9500, 9700), ("a", 9720, 9780), ("bright", 9800, 10050),
        ("full", 10070, 10250), ("moon.", 10270, 10500),
    ]},
    {"text": "Put Mara down here looking up at the tower.", "start": 13800, "end": 15900, "words": [
        ("Put", 13800, 14000), ("Mara", 14020, 14350), ("down", 14380, 14650), ("here", 14680, 14900),
        ("looking", 14950, 15250), ("up", 15280, 15400), ("at", 15420, 15520), ("the", 15540, 15620), ("tower.", 15640, 15900),
    ]},
]
lh_gestures = sn.calibrate_gestures(
    [
        {"id": "g1", "kind": "stroke", "stroke_id": "s1", "pts": [[0.06, 0.72], [0.35, 0.74], [0.62, 0.86]], "t0_mono": 1003.5, "t1_mono": 1005.6, "active": True},
        {"id": "g2", "kind": "stroke", "stroke_id": "s2", "pts": [[0.24, 0.30], [0.24, 0.62]], "t0_mono": 1006.6, "t1_mono": 1008.2, "active": True},
        {"id": "g3", "kind": "point", "stroke_id": "", "pts": [[0.78, 0.18]], "t0_mono": 1009.2, "t1_mono": 1009.3, "active": True},
        {"id": "g4", "kind": "point", "stroke_id": "", "pts": [[0.70, 0.80]], "t0_mono": 1014.4, "t1_mono": 1014.5, "active": True},
    ],
    t_rec_mono=1000.0, t_stop_mono=1016.38, audio_ms=16000,
)
lh_phrases = sn.segment_phrases(lh_sentences)
lh_acts, lh_undone = sn.cluster_gestures(lh_gestures, lh_phrases)
refs = [{"take_id": "st1", "title": "Mara Turnaround", "kind": "character", "note": "patched green coat"}]
h_res = sn.heuristic_correlate(lh_acts, lh_phrases, refs=refs)

check("5a. heuristic places 4 spatially matched pins (global mood not pinned)",
      len(h_res["pins"]) == 4 and h_res["source"] == "heuristic", h_res["pins"])
check("5b. cliff, lighthouse, moon labels distilled cleanly",
      "cliff" in h_res["pins"][0]["label"].lower()
      and "lighthouse" in h_res["pins"][1]["label"].lower()
      and "moon" in h_res["pins"][2]["label"].lower(), h_res["pins"])
check("5c. Mara asset auto-linked to take_id st1 at lower-right",
      h_res["pins"][3]["take_id"] == "st1" and "mara" in h_res["pins"][3]["label"].lower()
      and h_res["pins"][3]["x"] == 0.7 and h_res["pins"][3]["y"] == 0.8, h_res["pins"][3])
check("5d. global style sentence preserved in synthesized intent",
      "moody twilight oil painting" in h_res["intent"].lower(), h_res["intent"])

# 6. LLM timeline formatting & strict JSON validation / coordinate anchoring / fallback
sys_p, usr_p = sn.build_llm_messages(
    lh_acts, undone_c, lh_phrases,
    full_text=" ".join(s["text"] for s in lh_sentences),
    width=768, height=1024, refs=refs,
    existing_pins=[{"x": 0.12, "y": 0.14, "label": "storm clouds", "take_id": ""}],
    existing_intent="dramatic coastal scene",
)
check("6a. LLM prompt interleaves SPEECH, GESTURE, UNDO, EXISTING_PINS, ATTACHED_ASSETS",
      "TIMELINE:" in usr_p and "GESTURE G1" in usr_p and "UNDO" in usr_p
      and 'take_id="st1"' in usr_p and "EXISTING_PROMPT: dramatic coastal scene" in usr_p
      and "storm clouds" in usr_p, usr_p[:400])

# Simulate fenced LLM JSON with: 1) drifted coords on G2 (should anchor back!), 2) hallucinated take_id on G3 (should strip!), 3) omitted take_id on Mara (should auto-link!), 4) near-duplicate of existing storm clouds pin (should update!)
fake_llm = """```json
{
  "title": "Twilight Lighthouse & Mara",
  "intent": "Dramatic moody twilight oil painting of a jagged rocky cliff topped by a weathered stone lighthouse, pale full moon in the upper-right sky, and Mara standing on the lower-right shore looking up.",
  "pins": [
    {"gesture_id": "G1", "x": 0.34, "y": 0.77, "label": "rocky cliff", "take_id": ""},
    {"gesture_id": "G2", "x": 0.92, "y": 0.92, "label": "stone lighthouse", "take_id": ""},
    {"gesture_id": "G3", "x": 0.78, "y": 0.18, "label": "full moon", "take_id": "hallucinated_999"},
    {"gesture_id": "G4", "x": 0.70, "y": 0.80, "label": "Mara", "take_id": ""},
    {"gesture_id": "", "x": 0.13, "y": 0.15, "label": "dark storm clouds", "take_id": ""}
  ]
}
```"""
llm_res = sn.resolve_narration(
    fake_llm, lh_acts, lh_phrases, refs=refs,
    existing_pins=[{"x": 0.12, "y": 0.14, "label": "storm clouds", "take_id": ""}],
    existing_intent="dramatic coastal scene",
)
pins_by_lbl = {p["label"]: p for p in llm_res["pins"]}
check("6b. LLM reply parsed with source=llm",
      llm_res["source"] == "llm" and llm_res["title"] == "Twilight Lighthouse & Mara", llm_res)
check("6c. drifted G2 coordinates anchored back onto G2 center",
      abs(pins_by_lbl["stone lighthouse"]["x"] - lh_acts[1]["center"][0]) < 0.01
      and abs(pins_by_lbl["stone lighthouse"]["y"] - lh_acts[1]["center"][1]) < 0.01, pins_by_lbl)
check("6d. hallucinated take_id stripped and Mara take_id auto-filled",
      pins_by_lbl["full moon"]["take_id"] == "" and pins_by_lbl["Mara"]["take_id"] == "st1", pins_by_lbl)
check("6e. existing near-duplicate pin updated in place (5 total, not 6)",
      len(llm_res["pins"]) == 5 and "dark storm clouds" in pins_by_lbl and "storm clouds" not in pins_by_lbl, llm_res["pins"])

# Malformed LLM reply gracefully falls back to heuristic
fb_res = sn.resolve_narration("Sorry, I could not parse that.", lh_acts, lh_phrases, refs=refs)
check("6f. malformed LLM reply seamlessly falls back to heuristic",
      fb_res["source"] == "heuristic" and len(fb_res["pins"]) == 4 and fb_res["pins"][3]["take_id"] == "st1", fb_res)

# 7. Speech-only (no gestures touched during recording)
only_phrases = sn.segment_phrases([{"text": "Make it a snowy Japanese garden at dusk.", "start": 0, "end": 2800, "words": []}])
sp_res = sn.resolve_narration("", [], only_phrases, existing_pins=[{"x": 0.5, "y": 0.5, "label": "bridge", "take_id": ""}])
check("7. speech-only narration updates intent and keeps existing pins",
      "snowy Japanese garden" in sp_res["intent"] and len(sp_res["pins"]) == 1 and sp_res["pins"][0]["label"] == "bridge", sp_res)

# 8. Relational connector phrases ("This connects to a glowing portal over there.")
check("8. connector preamble strips cleanly to subject noun phrase",
      sn.extract_pin_label("This connects to a glowing portal over there.") == "glowing portal",
      sn.extract_pin_label("This connects to a glowing portal over there."))


# 9. SketchScreen state-machine tests (auto-save on every swipe, quick-tap Point, Point-tool region,
#    Undo during & after narration, Back-while-recording auto-decipher & pop, offline heuristic fallback)
sys.path.insert(0, os.path.join(ROOT, "py"))
import tempfile
import sketch_ui  # noqa: E402
from slate import HOT_BACK, Ev  # noqa: E402


class _FakeDraft:
    def __init__(self):
        self.width = 768
        self.height = 1024
        self.sketch_strokes = []
        self.sketch_pins = []
        self.sketch_id = "old_sk"
        self.sketch_dirty = False
        self.intent = ""
        self.title = ""
        self.refs = [{"take_id": "st1", "title": "Mara Turnaround", "kind": "character", "note": ""}]

    def invalidate_compile(self):
        pass


class _FakeApp:
    def __init__(self, data_dir, tr_reply, llm_reply):
        self.data = data_dir
        self.stack = []
        self._rec_cb = None
        self._rec_path = ""
        self._tr_reply = tr_reply
        self._llm_reply = llm_reply
        self.inks = []
        self.toasts = []
        self.redraws = []
        self._jid = 0

    def top(self):
        return self.stack[-1] if self.stack else None

    def push(self, cls, *a):
        s = cls(self, *a)
        self.stack.append(s)
        s.enter()
        return s

    def pop(self):
        if self.stack:
            s = self.stack.pop()
            s.leave()

    def backdrop(self):
        pass

    def redraw(self, mode=1):
        self.redraws.append(mode)

    def update(self, *a):
        pass

    def ink(self, pts, t=5.0, g=0, clip=None):
        self.inks.append((list(pts), t, g))

    def toast(self, msg):
        self.toasts.append(msg)

    def recording(self):
        return self._rec_cb is not None

    def record(self, path, on, max_s=180, clean=False, wave=True):
        self._rec_path = path
        self._rec_cb = on
        on("rec", 0)

    def record_stop(self):
        cb = self._rec_cb
        self._rec_cb = None
        if cb:
            cb("done", 12.0)

    def transcribe(self, path, done, times=False):
        self._jid += 1
        ok_tr, txt, sents = self._tr_reply
        done(ok_tr, txt, sents)
        return self._jid

    def llm_turn(self, req, on):
        self._jid += 1
        if self._llm_reply is None:
            on("err", "offline")
        else:
            on("text", self._llm_reply)
            on("done", "end_turn")
        return self._jid

    def cancel(self, job):
        pass


_tmp_dir = tempfile.mkdtemp(prefix="sketch-ui-test-")
try:
    dr = _FakeDraft()
    done_called = []
    fake_llm_reply = json.dumps({
        "title": "Twilight Lighthouse",
        "intent": "Dramatic twilight coastal oil painting with a tall stone lighthouse on the left and Mara on the right.",
        "pins": [
            {"gesture_id": "G1", "x": 0.25, "y": 0.45, "label": "stone lighthouse", "take_id": ""},
            {"gesture_id": "G2", "x": 0.72, "y": 0.78, "label": "Mara", "take_id": "st1"},
        ],
    })
    app = _FakeApp(_tmp_dir, (True, "Tall stone lighthouse here and Mara down here.", lh_sentences), fake_llm_reply)
    scr = app.push(sketch_ui.SketchScreen, dr, lambda: done_called.append(True))

    # 9a. Drawing a stroke auto-saves immediately into CreateDraft without any Done button
    scr.event(Ev({"ev": "down", "x": 200, "y": 300}))
    scr.event(Ev({"ev": "move", "x": 200, "y": 500}))
    scr.event(Ev({"ev": "up", "x": 200, "y": 500}))
    check("9a. single stroke auto-saves into CreateDraft immediately",
          len(dr.sketch_strokes) == 1 and dr.sketch_dirty is True and dr.sketch_id == "", dr.sketch_strokes)

    # 9b. Tap Talk -> draw stroke + quick tap Point (doesn't pollute strokes!) + Point-tool region -> Stop
    scr.event(Ev({"ev": "tap", "hot": sketch_ui.HOT_MIC, "x": 500, "y": 44}))
    check("9b. tapping Talk enters recording state", scr.rec_state == "recording", scr.rec_state)

    # Draw a real stroke while recording
    scr.event(Ev({"ev": "down", "x": 260, "y": 320}))
    scr.event(Ev({"ev": "move", "x": 260, "y": 520}))
    scr.event(Ev({"ev": "up", "x": 260, "y": 520}))
    n_strokes_after_draw = len(scr.strokes)

    # Quick tap (< 18 du) while recording in Thin tool -> becomes Point marker, NOT a ControlNet stroke
    scr.event(Ev({"ev": "down", "x": 540, "y": 720}))
    scr.event(Ev({"ev": "up", "x": 542, "y": 722}))
    check("9c. quick tap while recording registers Point marker without adding ControlNet stroke",
          len(scr.strokes) == n_strokes_after_draw and len(scr._temp_markers) == 1 and scr._temp_markers[0]["kind"] == "point",
          (len(scr.strokes), scr._temp_markers))

    # Switch to Point (Pin) tool while recording and circle a region -> dashed temp marker, no stroke pollution
    scr.event(Ev({"ev": "tap", "hot": 13, "x": 450, "y": 950}))
    scr.event(Ev({"ev": "down", "x": 480, "y": 200}))
    scr.event(Ev({"ev": "move", "x": 560, "y": 200}))
    scr.event(Ev({"ev": "move", "x": 560, "y": 280}))
    scr.event(Ev({"ev": "up", "x": 480, "y": 280}))
    check("9d. circling in Point mode while recording logs region highlight without adding stroke",
          len(scr.strokes) == n_strokes_after_draw and len(scr._temp_markers) == 2 and scr._temp_markers[1]["kind"] == "region",
          scr._temp_markers)

    # Tap Stop -> transcribes + deciphers + places pins + updates intent + clears temp markers
    scr.event(Ev({"ev": "tap", "hot": sketch_ui.HOT_MIC, "x": 500, "y": 44}))
    check("9e. Stop deciphers narration into pins + prompt and clears temp markers",
          scr.rec_state == "off" and len(scr._temp_markers) == 0 and len(dr.sketch_pins) == 2
          and any(p["take_id"] == "st1" for p in dr.sketch_pins)
          and "lighthouse" in dr.intent.lower(), (scr.rec_state, dr.sketch_pins, dr.intent))

    # 9f. One tap of Undo reverts the whole narration batch (pins + prompt) while keeping drawn strokes
    scr.event(Ev({"ev": "tap", "hot": 14, "x": 550, "y": 950}))
    check("9f. single Undo reverts narration pins & prompt while preserving strokes",
          len(dr.sketch_pins) == 0 and dr.intent == "" and len(dr.sketch_strokes) == n_strokes_after_draw,
          (dr.sketch_pins, dr.intent, len(dr.sketch_strokes)))

    # 9g. Tapping Back (‹) while still recording stops, deciphers offline fallback, auto-saves, and pops!
    app._llm_reply = None   # force offline heuristic fallback
    scr.event(Ev({"ev": "tap", "hot": sketch_ui.HOT_MIC, "x": 500, "y": 44}))
    scr.event(Ev({"ev": "down", "x": 540, "y": 720}))
    scr.event(Ev({"ev": "up", "x": 541, "y": 721}))
    scr.event(Ev({"ev": "tap", "hot": HOT_BACK, "x": 44, "y": 44}))
    check("9g. Back while recording deciphers (offline fallback), auto-saves, and pops to CreateScreen",
          app.top() is None and bool(done_called) and bool(dr.intent.strip())
          and any("(offline)" in t for t in app.toasts), (app.top(), done_called, dr.intent, app.toasts))
finally:
    import shutil
    shutil.rmtree(_tmp_dir, ignore_errors=True)

# 10. Universal speech-guided splitting & automatic geometric topology / proportion graph
face_phrases = [
    {"index": 1, "start_ms": 500, "end_ms": 1800, "text": "Two hollow black eyes", "has_deictic": False, "spatial_hints": []},
    {"index": 2, "start_ms": 2100, "end_ms": 3400, "text": "And a long wrinkled nose right below", "has_deictic": True, "spatial_hints": ["lower"]},
]
face_gestures = sn.calibrate_gestures(
    [
        {"id": "g1", "kind": "stroke", "stroke_id": "s1", "pts": [[0.42, 0.36], [0.48, 0.36], [0.48, 0.41], [0.42, 0.41], [0.42, 0.36]], "t0_mono": 1001.0, "t1_mono": 1001.6, "active": True},
        {"id": "g2", "kind": "stroke", "stroke_id": "s2", "pts": [[0.49, 0.42], [0.51, 0.49], [0.48, 0.50]], "t0_mono": 1002.4, "t1_mono": 1003.0, "active": True},
    ],
    t_rec_mono=1000.0, t_stop_mono=1004.38, audio_ms=4000,
)
face_acts, _ = sn.cluster_gestures(face_gestures, phrases=face_phrases)
check("10a. speech phrase boundary splits rapidly drawn adjacent features into separate acts",
      len(face_acts) == 2 and face_acts[0]["id"] == "G1" and face_acts[1]["id"] == "G2", face_acts)

# Tapered teardrop above left figure pointing down toward left figure + big head / small body framing
teardrop_pts = [
    [0.12, 0.14], [0.22, 0.08], [0.36, 0.08], [0.44, 0.16],
    [0.42, 0.30], [0.34, 0.42], [0.28, 0.52],   # sharp bottom apex pointing straight at (0.26, 0.66)
    [0.21, 0.40], [0.13, 0.28], [0.12, 0.14],
]
topo_gestures = sn.calibrate_gestures(
    [
        {"id": "g1", "kind": "stroke", "stroke_id": "s1", "pts": teardrop_pts, "t0_mono": 1001.0, "t1_mono": 1002.2, "active": True},
        {"id": "g2", "kind": "stroke", "stroke_id": "s2", "pts": [[0.20, 0.62], [0.32, 0.62], [0.32, 0.88], [0.20, 0.88], [0.20, 0.62]], "t0_mono": 1004.0, "t1_mono": 1005.2, "active": True},
        # Inner box inside G2
        {"id": "g3", "kind": "stroke", "stroke_id": "s3", "pts": [[0.23, 0.66], [0.29, 0.66], [0.29, 0.72], [0.23, 0.72], [0.23, 0.66]], "t0_mono": 1007.0, "t1_mono": 1007.6, "active": True},
    ],
    t_rec_mono=1000.0, t_stop_mono=1009.38, audio_ms=9000,
)
topo_acts, _ = sn.cluster_gestures(topo_gestures)
_, topo_usr = sn.build_llm_messages(topo_acts, [], [], full_text="test", width=768, height=1024)
check("10b. topology detects tapered apex pointing toward G2, containment inside G2, and full-frame proportions",
      any("points toward G2" in r for r in topo_acts[0].get("relations") or [])
      and any("inside G2" in r for r in topo_acts[2].get("relations") or [])
      and "SKETCH_FRAMING:" in topo_usr and "full-frame vertical composition" in topo_usr
      and "size=" in topo_usr, (topo_acts[0].get("relations"), topo_acts[2].get("relations"), topo_usr[:450]))

passed = sum(1 for x in ok if x)
print("\n%d/%d passed" % (passed, len(ok)))
sys.exit(0 if passed == len(ok) else 1)
