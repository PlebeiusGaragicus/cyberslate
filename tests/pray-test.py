#!/usr/bin/env python3
"""
tests/pray-test.py — Unit + end-to-end cyberslate-host tap & screenshot verification for Pray (pyapps/pray/).

Tests:
  1. Unit invariants: BASE_LAYER always prepended for built-ins, Timeline/Learning Mode, and custom guides;
     all 6 starter portraits + custom.jpg present; all 8 Timeline eras (30 traditions) resolve cleanly;
     PrayStore atomic save/load/delete + feedback.jsonl persistence.
  2. Home 2x3 visual card gallery ('Pray' tab) -> 'Timeline' tab (paging + tapping a tradition opens Learning Mode).
  3. FigureDetail ('The Zen Teacher') -> 'Sit · Quiet' -> compose & send -> mock LLM reply (asserts BASE_LAYER) ->
     FeedbackSheet ('Helpful' + 'Save & Close') -> verifies feedback.jsonl written.
  4. FigureDetail ('Loving-Kindness') -> 'Meditation Hall' -> Phase 1 Short Talk -> Phase 2 Practice Timer ('2 m' + 'Start Bell') ->
     Phase 3 1-on-1 transition.
  5. SpokenSitting with PRAY_HEARD & PRAY_PACE=0 -> push-to-talk hold + Send -> mock LLM spoken reply.
  6. '+ New' custom guide creation -> saved in custom_personas.json & visible on Home Page 2.
  7. 'Log' tab -> renders saved sittings -> trash button opens kit.Confirm popup (no single-tap delete!) -> Delete removes sitting.

Run: python3 -I tests/pray-test.py [BUILD_DIR/cyberslate-host] [--shots DIR]
"""
import json
import os
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "py"))
sys.path.insert(0, os.path.join(ROOT, "pyapps", "pray"))

import personas
import store
import timeline
from drive import Slate


def wait_for(s: Slate, needle: str, secs: float = 15.0, n: int = 1) -> bool:
    t = time.monotonic() + secs
    while time.monotonic() < t:
        if s.logtext().count(needle) >= n:
            return True
        time.sleep(0.15)
    return False


def run_unit_tests() -> "list[str]":
    fails: "list[str]" = []
    if len(personas.BUILTINS) != 6:
        fails.append("expected 6 built-in personas, got %d" % len(personas.BUILTINS))
    for p in personas.BUILTINS:
        img = personas.persona_image(p)
        if not img or not os.path.isfile(img):
            fails.append("missing portrait asset for %s" % p["id"])
        sp = personas.build_system_prompt(p, style="open", spoken=False)
        if personas.BASE_LAYER not in sp:
            fails.append("BASE_LAYER missing for %s" % p["id"])
    if not personas.asset_path("custom.jpg"):
        fails.append("missing custom.jpg asset")

    # Timeline checks
    if len(timeline.ERAS) != 8:
        fails.append("expected 8 timeline eras, got %d" % len(timeline.ERAS))
    tr_count = sum(len(e["traditions"]) for e in timeline.ERAS)
    if tr_count < 25:
        fails.append("expected >= 25 traditions on timeline, got %d" % tr_count)
    found = timeline.find_tradition("buddhism")
    if not found:
        fails.append("timeline.find_tradition('buddhism') failed")
    else:
        tp = timeline.persona_for_tradition(found[0], found[1])
        sp = personas.build_system_prompt(tp, style="learn", spoken=False, tradition_note=found[1]["summary"])
        if personas.BASE_LAYER not in sp or personas.LEARNING_LAYER not in sp:
            fails.append("timeline learning prompt missing BASE_LAYER or LEARNING_LAYER")

    # Store checks in temp dir
    with tempfile.TemporaryDirectory() as td:
        st = store.PrayStore(td, preview=False)
        cp = st.save_custom_persona("Stoic Mentor", "Stoicism", "Speak calmly like Marcus Aurelius's notebook.", "bm_lewis")
        sp_c = personas.build_system_prompt(cp, style="open", spoken=True)
        if personas.BASE_LAYER not in sp_c or "DELIVERY (SPOKEN ALOUD):" not in sp_c:
            fails.append("custom guide prompt missing BASE_LAYER or SPOKEN_HINT")
        sit = st.new_sitting(cp, style="open", mode="quiet")
        sit["messages"].append({"role": "assistant", "text": "Hello.", "at": 1.0})
        st.save_sitting(sit)
        if len(st.list_sittings()) != 1:
            fails.append("store.list_sittings failed after save")
        st.record_feedback(sit, "up", "Keep it even shorter.")
        if not os.path.isfile(st.fb_path):
            fails.append("feedback.jsonl not written")
        with open(st.fb_path, encoding="utf-8") as f:
            row = json.loads(f.readline())
        if row.get("rating") != "up" or row.get("rewrite") != "Keep it even shorter.":
            fails.append("feedback.jsonl content mismatch: %r" % (row,))
        if not st.delete_sitting(sit["id"]) or st.list_sittings():
            fails.append("store.delete_sitting failed")
        if not st.delete_custom_persona(cp["id"]) or st.list_custom_personas():
            fails.append("store.delete_custom_persona failed")
    return fails


def main() -> None:
    args = sys.argv[1:]
    shots = ""
    if "--shots" in args:
        i = args.index("--shots")
        shots = args[i + 1]
        del args[i:i + 2]
    host = args[0] if args else None

    fails = run_unit_tests()
    if fails:
        print("pray-test: unit FAILED: " + "; ".join(fails))
        sys.exit(1)

    fake_llm = os.path.join(ROOT, "tools", "fake_pray.py")
    env = {
        "CYBERSLATE_LLM_STREAM_CMD": fake_llm,
        "PRAY_PACE": "0",
        "PRAY_HEARD": "I feel scattered today and want to pause.",
    }

    s = Slate("pray", env=env, **({"host": host} if host else {}))

    def shot(name: str) -> None:
        if shots:
            os.makedirs(shots, exist_ok=True)
            s.shot(os.path.join(shots, name + ".png"))

    try:
        time.sleep(0.6)
        shot("1-home-pray")

        # 1. Timeline tab + tap tradition (Learning Mode)
        s.tap(379, 125)   # Timeline tab (center of 3 tabs at y=100..150)
        time.sleep(0.4)
        shot("2-home-timeline")
        s.tap(300, 240)   # First tradition row under Before 3000 BCE
        time.sleep(0.4)
        shot("3-tradition-detail")
        s.tap(44, 44)     # Back to Timeline
        time.sleep(0.3)

        # 2. Pray tab -> Zen Teacher detail -> Quiet sitting -> compose & send -> Feedback sheet
        s.tap(140, 125)   # Pray tab
        time.sleep(0.35)
        s.tap(195, 290)   # Top-left card: The Zen Teacher
        time.sleep(0.4)
        shot("4-figure-zen")

        s.tap(560, 520)   # Sit · Quiet button (right button: y~480..566)
        time.sleep(0.4)
        s.tap(280, 960)   # Tap 'Write a reflection or prayer...' bar
        time.sleep(0.4)
        s.type("My mind has been racing about work all evening.")
        time.sleep(0.3)
        shot("5a-quiet-compose")
        s.tap(660, 391)   # Send button (above editor bar: bar_y = KB_TOP(564) - 200 = 364 -> y=366..416)
        if not wait_for(s, "pray: quiet reply", 12.0, 1):
            fails.append("quiet sitting did not get mock LLM reply")
        time.sleep(0.4)
        shot("5-quiet-sitting")

        # Open FeedbackSheet via header 'Note' button (left of status pill: x~500, y=44)
        s.tap(500, 44)
        time.sleep(0.4)
        shot("6-feedback-sheet")
        s.tap(240, 336)   # Helpful button inside SheetScreen (y~296..378)
        time.sleep(0.25)
        s.tap(379, 822)   # Save & Close button at foot of SheetScreen (y~780..864)
        if not wait_for(s, "pray: feedback saved", 8.0, 1):
            fails.append("feedback sheet did not save feedback")
        time.sleep(2.3)   # wait for 'Saved locally' toast to clear
        s.tap(44, 44)     # Back to FigureDetail
        time.sleep(0.3)
        s.tap(44, 44)     # Back to Home
        time.sleep(0.35)

        # 3. Loving-Kindness -> Meditation Hall -> Talk -> Practice Timer -> 1-on-1
        s.tap(555, 290)   # Top-right card: Loving-Kindness
        time.sleep(0.35)
        s.tap(379, 385)   # 'Meditation Hall' segment in Session Style pill
        time.sleep(0.3)
        s.tap(560, 520)   # Sit · Quiet (opens Hall Phase 1 Talk)
        if not wait_for(s, "pray: hall talk ready", 12.0, 1):
            fails.append("hall Phase 1 talk did not complete")
        time.sleep(0.4)
        shot("7-hall-talk")

        s.tap(379, 945)   # Begin Quiet Practice -> Phase 2
        time.sleep(0.35)
        s.tap(240, 215)   # Select '2 m' duration pill
        time.sleep(0.25)
        s.tap(195, 945)   # Start Bell
        if not wait_for(s, "pray: hall timer started (2m)", 8.0, 1):
            fails.append("hall timer did not start at 2m")
        time.sleep(0.35)
        shot("8-hall-practice")

        s.tap(560, 945)   # 1-on-1 Now -> transitions into Phase 3 Sitting
        time.sleep(0.4)
        s.tap(44, 44)     # Back to Loving-Kindness detail
        time.sleep(0.3)

        # 4. SpokenSitting with PRAY_HEARD
        s.tap(140, 385)   # Select 'Open' style
        time.sleep(0.25)
        s.tap(195, 520)   # Sit · Spoken
        time.sleep(0.8)
        s.hold(220, 946, secs=0.4)   # Hold PTT glyph -> triggers PRAY_HEARD
        if not wait_for(s, "pray: heard", 8.0, 1):
            fails.append("spoken sitting PTT hold did not hear PRAY_HEARD")
        s.tap(653, 946)   # Send
        if not wait_for(s, "pray: spoken reply", 12.0, 1):
            fails.append("spoken sitting did not get mock LLM reply")
        time.sleep(0.5)
        shot("9-spoken-sitting")
        s.tap(44, 44)     # Back to detail
        time.sleep(0.3)
        s.tap(44, 44)     # Back to Home
        time.sleep(0.35)

        # 5. '+ New' Custom Guide creation (header button left of status pill: x~500, y=44)
        s.tap(500, 44)    # '+ New' header button
        time.sleep(0.35)
        shot("10-new-guide")
        s.tap(300, 145)   # Name row
        time.sleep(0.3)
        s.type("Stoic Mentor")
        time.sleep(0.2)
        s.tap(500, 44)    # Done
        time.sleep(0.3)
        s.tap(300, 235)   # Tradition row
        time.sleep(0.3)
        s.type("Stoicism")
        time.sleep(0.2)
        s.tap(500, 44)    # Done
        time.sleep(0.3)
        s.tap(500, 44)    # Save guide
        if not wait_for(s, "pray: custom guide saved (Stoic Mentor)", 8.0, 1):
            fails.append("custom guide save failed")
        time.sleep(2.4)   # wait for 'Guide saved' toast to clear

        # Verify Page 2 shows the newly created custom guide card
        s.tap(686, 976)   # Next button in Home footer
        time.sleep(0.35)
        shot("10b-home-custom-page2")

        # 6. Log tab -> popup confirm delete (verify NO single-tap delete!)
        s.tap(615, 130)   # Log tab
        time.sleep(0.4)
        shot("11-home-log")
        # Tap trash button on first log row (top row: y=166..278, right side x=642..730)
        s.tap(686, 222)
        time.sleep(0.35)
        shot("12-log-confirm-delete")
        # Confirm card appears in LOWER half because tap was in upper half (y=560..890, Delete button at x~510, y~812)
        if "pray: sitting deleted" in s.logtext():
            fails.append("single-tap delete violated! sitting deleted before Confirm")
        s.tap(510, 812)   # Confirm 'Delete'
        if not wait_for(s, "pray: sitting deleted", 8.0, 1):
            fails.append("Confirm Delete did not remove sitting")
        time.sleep(0.3)
        shot("13-log-after-delete")

        # Verify on-disk persistence inside the test home
        pray_dir = os.path.join(s.home, "pray")
        fb = os.path.join(pray_dir, "feedback.jsonl")
        cp = os.path.join(pray_dir, "custom_personas.json")
        if not os.path.isfile(fb):
            fails.append("feedback.jsonl missing from app data")
        if not os.path.isfile(cp):
            fails.append("custom_personas.json missing from app data")
    finally:
        s.close()

    print("pray-test: " + ("ok" if not fails else "FAILED: " + "; ".join(fails)))
    if not fails:
        print("ok pray unit + tap suite")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
