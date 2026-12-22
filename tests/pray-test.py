#!/usr/bin/env python3
"""
tests/pray-test.py — Pray (pyapps/pray/): its modules' own rules, then the app in cyberslate-host by real touches, the
LLM a stand-in (tests/fake_pray.py).

  1. The modules: BASE_LAYER in every guide's prompt (built-in, Timeline's Learning Mode, custom); the 6 starter
     portraits and custom.jpg; the Timeline's 8 eras; PrayStore's save, list, delete and feedback.jsonl.
  2. Home's Timeline tab -> a tradition opens (Learning Mode), and back.
  3. The Zen Teacher -> Sit · Quiet -> a reflection written and sent -> the stand-in's reply -> Note: Helpful, Save &
     Close -> feedback.jsonl written.
  4. Loving-Kindness -> Meditation Hall -> Sit · Quiet: the short talk -> Begin Quiet Practice: 2 m, Start Bell ->
     1-on-1 Now.
  5. Sit · Spoken with PRAY_HEARD and PRAY_PACE=0: the glyph held, Send -> the stand-in's spoken reply.
  6. + New: a guide named and saved in custom_personas.json; Home's Next page.
  7. The Log tab: a sitting's trash asks first (nothing deleted by the one tap) -> Delete removes it.

Run: python3 -I tests/pray-test.py [BUILD_DIR/cyberslate-host] [--shots DIR]
"""
import json
import os
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "py"))
sys.path.insert(0, os.path.join(ROOT, "pyapps", "pray"))

import personas
import store
import timeline
from drive import Slate


# ids of what has no words (pyapps/pray/main.py, sitting.py)
TAB_PRAY = 10                 # Home's tabs: 10 Pray (the header says "Pray" too), 11 Timeline, 12 Log
NOTE = 10                     # a quiet sitting's header button (the feedback sheet)
G_SAVE, G_NAME, G_TRAD = 10, 11, 12   # New Guide: Save, the name's row, the tradition's
LOG_DEL0 = 100                # the Log: 100 + n, a row's trash


def toast_gone(s: Slate) -> None:
    s.wait_for(lambda: s.seen().screen != "toast", 5)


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

    fake_llm = os.path.join(ROOT, "tests", "fake_pray.py")
    env = {
        "CYBERSLATE_LLM_STREAM_CMD": fake_llm,
        "PRAY_PACE": "0",
        "PRAY_HEARD": "I feel scattered today and want to pause.",
    }

    s = Slate("pray", host=host, env=env)

    def shot(name: str) -> None:
        if shots:
            os.makedirs(shots, exist_ok=True)
            s.shot(os.path.join(shots, name + ".png"))

    try:
        shot("1-home-pray")

        # 2. the Timeline tab, a tradition (Learning Mode), and back
        s.press("Timeline")
        shot("2-home-timeline")
        s.press("Indigenous & Animist Traditions")
        shot("3-tradition-detail")
        s.back()

        # 3. the Pray tab -> The Zen Teacher -> a quiet sitting: written, sent, answered; its feedback sheet
        s.press_id(TAB_PRAY)
        s.press("The Zen Teacher")
        shot("4-figure-zen")
        s.press("Sit · Quiet")
        s.press("Write a reflection or prayer")
        s.type("My mind has been racing about work all evening.")
        shot("5a-quiet-compose")
        s.press("Send")
        if not s.wait_log("pray: quiet reply", 12):
            fails.append("quiet sitting did not get mock LLM reply")
        s.wait(0.4)
        shot("5-quiet-sitting")
        s.press_id(NOTE)
        shot("6-feedback-sheet")
        s.press("Helpful")
        s.press("Save & Close")
        if not s.wait_log("pray: feedback saved", 8):
            fails.append("feedback sheet did not save feedback")
        toast_gone(s)             # "Saved locally"
        s.back(); s.back()        # to the guide, to Home

        # 4. Loving-Kindness -> Meditation Hall: the talk, the timed silence, the 1-on-1
        s.press("Loving-Kindness")
        s.press("Meditation Hall")
        s.press("Sit · Quiet")
        if not s.wait_log("pray: hall talk ready", 12):
            fails.append("hall Phase 1 talk did not complete")
        s.wait(0.4)
        shot("7-hall-talk")
        s.press("Begin Quiet Practice")
        s.press("2 m")
        s.press("Start Bell")
        if not s.wait_log("pray: hall timer started (2m)", 8):
            fails.append("hall timer did not start at 2m")
        shot("8-hall-practice")
        s.press("1-on-1 Now")
        s.back()                  # to Loving-Kindness

        # 5. a spoken sitting, heard by PRAY_HEARD
        s.press("Open")
        s.press("Sit · Spoken")
        x, y = s.find("Send")
        s.hold(x / 2, y, secs=0.4)   # the glyph (no words, no id): the frame left of Send, in its row
        if not s.wait_log("pray: heard", 8):
            fails.append("spoken sitting PTT hold did not hear PRAY_HEARD")
        s.press("Send")
        if not s.wait_log("pray: spoken reply", 12):
            fails.append("spoken sitting did not get mock LLM reply")
        s.wait(0.5)
        shot("9-spoken-sitting")
        s.back(); s.back()        # to the guide, to Home

        # 6. + New: a guide of one's own
        s.press("+ New")
        shot("10-new-guide")
        s.press_id(G_NAME)
        s.type("Stoic Mentor")
        s.press("Done")
        s.press_id(G_TRAD)
        s.type("Stoicism")
        s.press("Done")
        s.press_id(G_SAVE)
        if not s.wait_log("pray: custom guide saved (Stoic Mentor)", 8):
            fails.append("custom guide save failed")
        toast_gone(s)             # "Guide saved"
        s.press("Next")           # Home's second page, where the new guide's card is
        shot("10b-home-custom-page2")

        # 7. the Log: a trash asks first, its Delete deletes
        s.press("Log")
        shot("11-home-log")
        s.press_id(LOG_DEL0)
        shot("12-log-confirm-delete")
        if "pray: sitting deleted" in s.logtext():
            fails.append("single-tap delete violated! sitting deleted before Confirm")
        s.press("Delete")
        if not s.wait_log("pray: sitting deleted", 8):
            fails.append("Confirm Delete did not remove sitting")
        shot("13-log-after-delete")

        # what was saved is in the home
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
