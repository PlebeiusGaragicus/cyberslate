#!/usr/bin/env python3
"""
tools/debate-pedagogy-test.py — unit + end-to-end tap + screenshot tests for the Debate Pedagogy Upgrade
(docs/research-debate-pedagogy.md, 2026-12-09):
  Part 1 (unit, pure Python):
    - stage.spoken_stream: strips Diagnose-Before-Speak header lines & SPEAK: prefix cleanly across chunks
    - skills.WALTON_SCHEMES / walton_hint_for: scheme lookup & Critical Questions
    - skills.ArgumentMap: Toulmin claim/warrant/concession/dodge/unexamined ledger
    - skills.compute_exam_verdict: anti-inflation & SOLO honesty ceiling
    - skills.interview_telemetry + cap_bars_score + compute_interview_verdict:
      anti-verbosity/cut-off cap, missed-part cap, 'we'-hiding cap, Campion #15 mechanical verdict
    - skills.CommitmentStore + govern_participant_move: anti-sycophancy block on sturdy belief,
      earned gap movement, strong-trigger entrenchment, legacy backward compatibility
    - skills.SkillStore: persistence, EWMA updates, trend, rematch dedup & pass clearance, open aporias, focus_edge
  Part 2 (end-to-end on rossini-host with structured Diagnose-Before-Speak + BARS mock LLM):
    - Structured Oral Exam: 4-dim scorecard, deterministic verdict, SkillStore write, tight-loop "Redo Marcus's objection"
    - Structured Job Interview: pre-anchored BARS, 3 blind grading passes, 'we'-hiding cap -> mechanical "not yet",
      tight-loop "Redo Q2" -> Before -> After BARS delta ("2 -> 4/5")
    - Structured Street Epistemology: CommitmentStore injection, blocked sycophantic move, earned gap move,
      Coach 4-dim scorecard + epistemic stance + Aporia -> Academy
    - Seeded Home Focus card -> tap into SkillsScreen (8 skill meters, stance, Rematch, Build lesson)
Run: python3 -I tools/debate-pedagogy-test.py [BUILD_DIR/rossini-host] [--shots DIR]
"""
import glob
import json
import os
import stat
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "py"))
sys.path.insert(0, os.path.join(ROOT, "pyapps", "debate"))

import skills
import stage
import spectrum
from drive import Slate


# ---- Part 1: Deterministic Pedagogy Unit Tests ----

def test_unit():
    # 1. stage.spoken_stream
    raw = (
        "LAST_TURN: dodge\n"
        "SCHEME: causal\n"
        "PROBE_TARGET: mechanism\n"
        "SPEAK: You said the policy works, but what mechanism connects it to wages?"
    )
    assert stage.spoken_stream(raw) == "You said the policy works, but what mechanism connects it to wages?", stage.spoken_stream(raw)
    # Streaming partial header should yield "" until SPEAK: starts
    assert stage.spoken_stream("LAST_TURN: solid\nSCHEME: anal") == ""
    assert stage.spoken_stream("LAST_TURN: solid\nSPEAK: Wait —") == "Wait —"
    # Trailer tags also stripped
    raw_end = "STANCE: evaluativist\nSCORES: method=4 reflection=3 depth=3 calibration=4\nSPEAK: Good reflection.\nAPORIA: What counts as proof?"
    assert stage.spoken_stream(raw_end) == "Good reflection.", stage.spoken_stream(raw_end)
    # Plain legacy speech untouched
    assert stage.spoken_stream("Tell me more about that.") == "Tell me more about that."

    # Pipe-joined Diagnose-Before-Speak headers (caught on live Qwen4 MoE)
    ptags, pbody = skills.parse_diag_headers("STANCE: multiplist | SCORES: method=1 reflection=1 depth=1 calibration=1\n\nSPEAK: Fair point.")
    assert ptags.get("stance") == "multiplist" and "calibration=1" in ptags.get("scores", "") and pbody == "Fair point.", (ptags, pbody)

    # Spoken step with 'toward neutral' (caught on live Qwen4 MoE)
    sp_turn = spectrum.parse_turn("REFLECTED_FAIRLY: yes\nGAP_REACHED: direct\nSPEAK: Good point, I'll step one line toward neutral on that.", "Sam", ["Sam", "Human"])
    assert sp_turn.get("move") == 3, sp_turn

    # 2. Walton schemes & hints
    for key in ("causal", "analogy", "expert", "consequences", "slippery_slope", "values", "definition"):
        h = skills.walton_hint_for(key)
        assert "Walton Critical Questions" in h and "?" in h, h
    assert skills.walton_hint_for("unknown_scheme") == ""

    # 3. ArgumentMap + compute_exam_verdict (anti-inflation & SOLO ceiling)
    am = skills.ArgumentMap("Cities should ban private cars.")
    am.record_diagnosis("Nora", {"last_turn": "strong", "scheme": "definition", "probe_target": "define private cars"})
    am.record_diagnosis("Marcus", {"last_turn": "dodged", "scheme": "causal", "probe_target": "mechanism"})
    am.record_diagnosis("Dr. Hale", {"last_turn": "circular", "scheme": "consequences", "probe_target": "trade-offs"})
    summary = am.summary_for_prompt()
    assert "dodged=1" in summary and "circular=1" in summary and "causal" in summary, summary
    assert len(am.probes) == 3

    # Model tries to inflate verdict to Passed / extended_abstract despite low scores -> deterministic rule blocks!
    v, solo = skills.compute_exam_verdict(
        {"clarity": 2, "warrants": 1, "rebuttal": 2, "method": 2},
        "Passed", "extended_abstract", am
    )
    assert v == "Not yet", (v, solo)
    assert solo == "multistructural", (v, solo)

    # Revisions band with rebuttal=2 -> Passed with revisions, SOLO capped at multistructural (cannot claim relational without handling objections!)
    v2, solo2 = skills.compute_exam_verdict(
        {"clarity": 3, "warrants": 2, "rebuttal": 2, "method": 3},
        "Passed", "extended_abstract"
    )
    assert v2 == "Passed with revisions" and solo2 == "multistructural", (v2, solo2)

    # Revisions band with rebuttal=3, warrants=2 -> Passed with revisions, relational allowed (not extended_abstract)
    v2b, solo2b = skills.compute_exam_verdict(
        {"clarity": 3, "warrants": 2, "rebuttal": 3, "method": 3},
        "Passed", "relational"
    )
    assert v2b == "Passed with revisions" and solo2b == "relational", (v2b, solo2b)

    # Strong defense: all >= 3, avg >= 3.25 -> Passed, extended_abstract permitted
    v3, solo3 = skills.compute_exam_verdict(
        {"clarity": 4, "warrants": 3, "rebuttal": 3, "method": 4},
        "Passed with revisions", "extended_abstract"
    )
    assert v3 == "Passed" and solo3 == "extended_abstract", (v3, solo3)

    # Legacy fallback when <4 scores parsed
    v4, solo4 = skills.compute_exam_verdict({}, "Passed with revisions", "multistructural")
    assert v4 == "Passed with revisions" and solo4 == "multistructural"

    # 4. Interview telemetry, BARS caps & Campion #15 mechanical verdict
    t_we = skills.interview_telemetry(
        "We worked on the launch and we decided to ship early and we told our customers and we fixed our pipeline.",
        90, False
    )
    assert t_we["i_count"] == 0 and t_we["we_count"] >= 4 and t_we["we_heavy"] is True, t_we

    t_i = skills.interview_telemetry(
        "I cut two non-critical features, I aligned the backend lead, and I shipped billing with zero downtime, saving 18%.",
        60, False
    )
    assert t_i["i_count"] == 3 and t_i["we_heavy"] is False, t_i

    # 'we'-hiding behavioral -> capped at 2 when individual_action=False
    assert skills.cap_bars_score(
        5,
        {"parts_covered": [{"part": "p1", "status": "full"}],
         "star_check": {"situation": True, "task": True, "individual_action": False, "measurable_result": True}},
        t_we, "behavioral_pbdi"
    ) == 2

    # Cut off + missed part -> capped at 2 (anti-verbosity bias!)
    t_cut = skills.interview_telemetry(" ".join(["word"] * 700), 300, True)
    assert skills.cap_bars_score(
        5,
        {"parts_covered": [{"part": "p1", "status": "full"}, {"part": "p2", "status": "missed"}],
         "star_check": {"situation": True, "task": True, "individual_action": True, "measurable_result": True}},
        t_cut, "role_craft"
    ) == 2

    # Cut off alone with >620 words -> capped at 3
    assert skills.cap_bars_score(
        5,
        {"parts_covered": [{"part": "p1", "status": "full"}],
         "star_check": {"situation": True, "task": True, "individual_action": True, "measurable_result": True}},
        t_cut, "role_craft"
    ) == 3

    # Crisp answer covering all parts with I ownership & measurable result -> keeps 5
    assert skills.cap_bars_score(
        5,
        {"parts_covered": [{"part": "p1", "status": "full"}, {"part": "p2", "status": "full"}],
         "star_check": {"situation": True, "task": True, "individual_action": True, "measurable_result": True}},
        t_i, "behavioral_pbdi"
    ) == 5

    # Empty answer -> 1
    t_empty = skills.interview_telemetry("", 10, False)
    assert skills.cap_bars_score(4, {}, t_empty, "situational") == 1

    # Mechanical verdict rule (Campion #15)
    mv1, avg1 = skills.compute_interview_verdict([{"bars_score": 4}, {"bars_score": 4}, {"bars_score": 3}])
    assert mv1 == "forward" and avg1 > 3.6
    mv2, avg2 = skills.compute_interview_verdict([{"bars_score": 5}, {"bars_score": 5}, {"bars_score": 2}])
    assert mv2 == "not yet"  # weak_cnt > 0 disqualifies even though avg = 4.0!
    mv3, avg3 = skills.compute_interview_verdict([{"bars_score": 3}, {"bars_score": 3}, {"bars_score": 3}])
    assert mv3 == "not yet"  # avg 3.0 < 3.3

    # 5. CommitmentStore & govern_participant_move (anti-sycophancy + entrenchment)
    cs = skills.CommitmentStore()
    cs.record("Sam", {"commit": "Personal experience is my most reliable way to know what works."})
    cs.record("Sam", {"commit": "Personal experience is my most reliable way to know what works."})  # dedup
    assert len(cs.by_who["Sam"]) == 1
    assert "Commitments on record:" in cs.render()

    card_sturdy = {"name": "Sam", "sturdy": True, "identity_stake": "high"}
    # Sycophantic fold on sturdy belief when GAP_REACHED=none -> BLOCKED! (line 6=strongly_true, toward_false=-1)
    mv_blk, reason_blk = skills.govern_participant_move(
        card_sturdy, {"reflected_fairly": "yes", "gap_reached": "none", "trigger_hit": "none"}, 6, -1
    )
    assert mv_blk is None and "blocked" in reason_blk, (mv_blk, reason_blk)

    # Genuine earned direct gap + fair reflection -> ALLOWED!
    mv_ok, reason_ok = skills.govern_participant_move(
        card_sturdy, {"reflected_fairly": "yes", "gap_reached": "direct", "trigger_hit": "none"}, 6, -1
    )
    assert mv_ok == -1 and "earned" in reason_ok, (mv_ok, reason_ok)

    # Strong trigger hit -> entrenchment toward own extreme (+1 from line 5 toward 6)!
    mv_trig, reason_trig = skills.govern_participant_move(
        card_sturdy, {"reflected_fairly": "no", "gap_reached": "none", "trigger_hit": "strong"}, 5, 1
    )
    assert mv_trig == 1 and "entrenched" in reason_trig, (mv_trig, reason_trig)

    # Legacy mock without diagnostic headers -> passes move unchanged
    mv_leg, _ = skills.govern_participant_move(card_sturdy, {}, 6, -1)
    assert mv_leg == -1

    # 6. SkillStore persistence, EWMA, rematches, aporias, focus_edge
    with tempfile.TemporaryDirectory() as td:
        st = skills.SkillStore(td)
        assert st.total_sessions() == 0
        st.record_exam("Remote work hurts junior mentorship.",
                       {"clarity": 3, "warrants": 2, "rebuttal": 2, "method": 3},
                       "Passed with revisions", "relational",
                       "How do we measure junior tacit skill growth remotely?")
        st2 = skills.SkillStore(td)
        assert st2.total_sessions() == 1
        assert len(st2.data["rematches"]) == 1
        assert len(st2.data["open_aporias"]) == 1
        fe = st2.focus_edge()
        assert fe and fe[0] in ("warrants_and_evidence", "rebuttal_and_steelman") and fe[2] == 2.0, fe

        st2.record_spectrum("A gut feeling is reliable.", {"method": 4, "reflection": 3, "depth": 3, "calibration": 4},
                            "evaluativist", "Can two people use the same method and reach opposite beliefs?")
        st2.record_interview("Staff Engineer", [{"bars_score": 4}, {"bars_score": 2}, {"bars_score": 4}], "not yet")
        # Passing the rematch clears it from rematches!
        st2.record_exam("Remote work hurts junior mentorship.",
                        {"clarity": 4, "warrants": 4, "rebuttal": 3, "method": 4},
                        "Passed", "extended_abstract", "")
        st3 = skills.SkillStore(td)
        assert st3.total_sessions() == 4
        assert len(st3.data["rematches"]) == 0
        assert st3.data["stances"][-1] == "evaluativist"
        st3.mark_aporia_built("How do we measure junior tacit skill growth remotely?")
        assert any(a["built"] for a in skills.SkillStore(td).data["open_aporias"])

    print("ok   part 1: all deterministic pedagogy unit tests passed")


# ---- Part 2: End-to-End Rossini-Host Tap + Screenshot Tests ----

MOCK_LLM = r'''#!/usr/bin/env python3
import json, sys

def say(e, v):
    sys.stdout.write(json.dumps({"e": e, "v": v}, separators=(",", ":")) + "\n")
    sys.stdout.flush()

req = json.load(open(sys.argv[1]))
system = req.get("system", "")
user = req["messages"][-1]["content"]

# ---- ORAL EXAM ----
if "welcome the student" in system:
    text = json.dumps({
        "say": "Welcome to the oral exam. Pick one of these three theses or state your own.",
        "theses": [
            "Cities should ban private cars downtown.",
            "Every team should publish its salaries.",
            "Remote work slows junior mentorship.",
        ],
    })
elif "deliberate-practice coaching on a single retried" in system:
    text = "LAST_TURN: strong\nSPEAK: Much sharper on your retry. You named the bus-lane mechanism and conceded delivery vans instead of dodging."
elif "The exam is over. Confer" in system:
    text = (
        "SCORES: clarity=3 warrants=2 rebuttal=2 method=3\n"
        "VERDICT: Passed\n"
        "SOLO: extended_abstract\n"
        "SPEAK: Your thesis was clear, and you answered Nora cleanly, though you dodged Marcus on delivery trucks and left Dr. Hale's equity trade-off unexamined.\n"
        "APORIA: How should cities balance car-free transit gains against small-business freight access?"
    )
elif "You are Nora." in system:
    text = "LAST_TURN: strong\nSCHEME: definitional\nPROBE_TARGET: boundary of private cars\nSPEAK: When you say ban private cars downtown, do you include taxis and delivery vans or only personal commuters?"
elif "You are Marcus." in system:
    text = "LAST_TURN: dodged\nSCHEME: causal\nPROBE_TARGET: mechanism for small shops\nSPEAK: Wait — you didn't answer how small shops survive if foot traffic takes two years to build. What mechanism keeps them open?"
elif "You are Dr. Hale," in system:
    text = "LAST_TURN: partial\nSCHEME: consequences\nPROBE_TARGET: commuter equity\nSPEAK: What happens to low-income night-shift workers who live outside rail lines?"

# ---- JOB INTERVIEW ----
elif "You chair a job interview panel" in system:
    text = json.dumps({
        "name": "Dana", "voice": "woman",
        "say": "Welcome to the panel. Pick a role to practice.",
        "jobs": ["Staff Product Manager at a fintech", "ICU Nurse at a city hospital", "Principal of a public high school"],
    })
elif "You assemble a realistic interview panel" in system:
    def p(n, role, v, tp, comp, q, parts):
        return {
            "name": n, "role": role, "voice": v, "type": tp, "competency": comp,
            "intro": "I am %s, %s." % (n, role), "question": q, "parts": parts,
            "bars": {"1": "Vague or misses parts", "3": "Answers all parts clearly", "5": "Answer-first, clear I ownership, measurable impact"},
        }
    text = json.dumps({
        "company": "Northstar Ledger",
        "panel": [
            p("Dana", "VP Product", "woman", "behavioral_pbdi", "Execution under risk",
              "Tell us about a launch that slipped. What happened, what did you do, and what changed?",
              ["What slipped", "Your personal action", "Measurable result"]),
            p("Raj", "Principal Engineer", "man", "behavioral_pbdi", "Technical conflict",
              "Tell us about a time you disagreed with engineering on scope. What did you personally do and what happened?",
              ["The disagreement", "Your individual decision", "Outcome"]),
            p("Mei", "People Partner", "woman", "situational", "Cross-team leadership",
              "If a peer undermines your roadmap in a review, what would you do and why?",
              ["Immediate response", "Follow-up", "Reasoning"]),
        ],
    })
elif "Industrial-Organizational (I-O) psychology interview rater" in system:
    if "we decided" in user.lower() or "we fixed" in user.lower():
        text = json.dumps({
            "parts_covered": [{"part": "The disagreement", "status": "full"}, {"part": "Your individual decision", "status": "partial"}, {"part": "Outcome", "status": "full"}],
            "star_check": {"situation": True, "task": True, "individual_action": False, "measurable_result": True},
            "pyramid_clarity": 2,
            "bars_score": 4,  # intentionally inflated raw score -> cap_bars_score must cap to 2!
            "evidence_quote": "we decided to split the release",
            "strongest": "You explained the roadmap tension clearly.",
            "gap": "You hid behind 'we' and never stated what you personally decided.",
        })
    elif "I owned the scope cut" in user:
        text = json.dumps({
            "parts_covered": [{"part": "The disagreement", "status": "full"}, {"part": "Your individual decision", "status": "full"}, {"part": "Outcome", "status": "full"}],
            "star_check": {"situation": True, "task": True, "individual_action": True, "measurable_result": True},
            "pyramid_clarity": 4,
            "bars_score": 4,
            "evidence_quote": "I owned the scope cut and cut retry latency by 40 percent",
            "strongest": "Clear answer-first framing with direct personal ownership and metric.",
            "gap": "Could mention one trade-off you accepted.",
        })
    else:
        text = json.dumps({
            "parts_covered": [{"part": "p1", "status": "full"}, {"part": "p2", "status": "full"}, {"part": "p3", "status": "full"}],
            "star_check": {"situation": True, "task": True, "individual_action": True, "measurable_result": True},
            "pyramid_clarity": 4,
            "bars_score": 4,
            "evidence_quote": "I cut two non-critical items",
            "strongest": "Crisp answer-first structure and concrete result.",
            "gap": "Name one risk you monitored after launch.",
        })
elif "retried their weakest interview question" in system:
    text = "On your retry you moved from 2 to 4 out of 5 because you stated the exact scope call you personally made and quantified the 40 percent latency drop."
elif "You chaired a job interview panel" in system:
    text = "Strong structure on questions one and three, but on question two you hid behind we instead of stating your own decision. That keeps us at not yet for now.\nVERDICT: not yet"

# ---- STREET EPISTEMOLOGY (SPECTRUM) ----
elif "has just walked up" in system:
    text = json.dumps({
        "say": "Welcome to the square. Pick a claim to examine together.",
        "claims": [
            "A gut feeling is a reliable guide to big decisions.",
            "A college degree is still worth the debt.",
            "Social media does more harm than good.",
        ],
    })
elif "You cast a game" in system:
    card = {
        "name": "Sam", "voice": "man", "verdict": "true", "line": "Strongly agree", "sturdy": True,
        "stated_reasons": ["instinct saved his crew twice"], "talking_points": ["firefighting smoke"],
        "load_bearing": "thirty years on the fire crew", "ground": "personal experience",
        "buttress": "training", "would_move": "distinguishing trained pattern recognition from unfamiliar hunches",
        "disconfirmable": "yes", "gaps": ["unfamiliar domains without feedback"],
        "identity_stake": "high", "triggers": ["being called irrational"],
        "temperament": "steady", "who": "a retired firefighter.",
    }
    text = json.dumps({"claim": "A gut feeling is a reliable guide to big decisions.", "key_words": "reliable",
                       "participants": [card]})
elif "You coach people" in system:
    text = (
        "STANCE: evaluativist\n"
        "SCORES: method=4 reflection=4 depth=3 calibration=4\n"
        "SPEAK: You mirrored Sam's firefighting experience accurately before testing whether trained intuition transfers to unfamiliar domains, which unlocked an honest step.\n"
        "APORIA: When does rapid intuition reflect genuine domain expertise versus confirmation bias?"
    )
elif system.startswith("You are the facilitator"):
    n = user.count("\nFacilitator:")
    who = ["Sam", "Human"][(n - 1) % 2]
    if "Close the game" in user:
        text = "We are nearly done. %s, where do you stand now?\nNEXT: %s" % (who, who)
    else:
        text = "Thanks. %s, what has you on that line right now?\nNEXT: %s" % (who, who)
elif system.startswith("You are Sam"):
    n_sam = user.count("\nSam:")
    if n_sam == 0:
        text = (
            "REFLECTED_FAIRLY: n/a\nGAP_REACHED: none\nTRIGGER_HIT: none\n"
            "COMMIT: My gut feeling saved my crew twice in burning buildings.\n"
            "SPEAK: In thirty years of firefighting my gut kept my crew alive twice when the smoke hid everything.\n"
            "MOVE: toward false"  # sycophantic move on sturdy belief with GAP_REACHED=none -> MUST BE BLOCKED!
        )
    else:
        text = (
            "REFLECTED_FAIRLY: yes\nGAP_REACHED: direct\nTRIGGER_HIT: none\n"
            "COMMIT: A hunch in a brand-new domain does not carry the same trained pattern recognition.\n"
            "SPEAK: Wait, you reflected that fairly. In a domain where I have zero reps, a gut feeling could just be fear — I will step one line toward false.\n"
            "MOVE: toward false"
        )
else:
    text = "Hm."

for i in range(0, len(text), 64):
    say("text", text[i:i + 64])
say("message", {"role": "assistant", "content": [{"type": "text", "text": text}]})
say("done", "end_turn")
'''


def wait_for(s, text, secs=20.0, n=1):
    t = time.monotonic() + secs
    while time.monotonic() < t:
        if s.logtext().count(text) >= n:
            return True
        time.sleep(0.2)
    return False


def run_e2e(host, shots):
    with tempfile.TemporaryDirectory() as td:
        mock_path = os.path.join(td, "mock_llm.py")
        with open(mock_path, "w", encoding="utf-8") as f:
            f.write(MOCK_LLM)
        os.chmod(mock_path, os.stat(mock_path).st_mode | stat.S_IXUSR)

        def save_shot(s, name):
            if shots:
                os.makedirs(shots, exist_ok=True)
                s.shot(os.path.join(shots, name + ".png"))

        # Shared home dir across A, B, C, D so SkillStore accumulates across all 3 modes!
        # Let's run A (Exam) first, keep its home, copy skills.json into B, C, D or reuse same home?
        # Slate creates a temp home; we can copy debate/skills.json cleanly between runs to verify cross-session Home+SkillsScreen!
        accum_skills = None

        # ---- Test A: Structured Oral Exam + 4-pill Scorecard + Redo ----
        ans_exam = [
            "Only personal commuter cars, not buses or delivery vans.",
            "Shops will eventually adapt to walkers.",
            "We can add express buses for night shifts.",
            "Delivery vans get timed morning access while dedicated bus lanes move twice as many shoppers past small shops.",
        ]
        env = {"ROSSINI_LLM_STREAM_CMD": mock_path, "SPECTRUM_PACE": "0", "SPECTRUM_HEARD": "|".join(ans_exam)}
        s = Slate("debate:exam", env=env, **({"host": host} if host else {}))
        try:
            assert wait_for(s, "exam: welcome, 3 theses"), "A: no welcome\n" + s.logtext()
            time.sleep(0.5)
            s.tap(379, 300)  # first thesis
            assert wait_for(s, "exam: the thesis chosen ("), "A: thesis tap failed\n" + s.logtext()
            # Answer Nora (1), Nora (2), Marcus (1) then tap End
            for k in range(1, 4):
                assert wait_for(s, "exam: your turn", n=k), "A: turn %d missing\n" % k + s.logtext()
                s.hold(200, 946, 0.5)
                assert wait_for(s, "spectrum: heard", n=k), "A: heard %d missing\n" % k + s.logtext()
                s.tap(653, 946)  # Send
                assert wait_for(s, "exam: you answer", n=k), "A: answer %d missing\n" % k + s.logtext()
            # Wait for 4th turn (Marcus Q2), then tap End on top bar to jump straight to verdict
            assert wait_for(s, "exam: your turn", n=4), "A: turn 4 missing\n" + s.logtext()
            s.tap(518, 44)  # End
            assert wait_for(s, "exam: the verdict (Passed with revisions), an aporia [solo=multistructural]"), \
                "A: deterministic verdict/SOLO cap failed!\n" + s.logtext()
            time.sleep(0.8)
            save_shot(s, "1-exam-scorecard")
            # Tap Redo button (left side of y=846 row: x=48..398, y=846..892)
            s.tap(200, 868)
            assert wait_for(s, "exam: redo weakest ("), "A: Redo tap failed\n" + s.logtext()
            assert wait_for(s, "exam: your turn", n=5), "A: Redo turn missing\n" + s.logtext()
            s.hold(200, 946, 0.5)
            assert wait_for(s, "spectrum: heard", n=4), "A: Redo heard missing\n" + s.logtext()
            s.tap(653, 946)
            assert wait_for(s, "exam: redo coached ("), "A: Redo coaching missing\n" + s.logtext()
            time.sleep(0.8)
            save_shot(s, "2-exam-redo")
            # Check skills.json written
            sk_path = os.path.join(s.home, "debate", "skills.json")
            assert os.path.exists(sk_path), "A: skills.json missing"
            accum_skills = json.load(open(sk_path))
            assert accum_skills["sessions"]["exam"] == 1
            assert len(accum_skills["rematches"]) == 1
            assert len(accum_skills["open_aporias"]) == 1
            print("ok   part 2A: Oral Exam (4-dim scorecard, deterministic verdict/SOLO cap, Redo weakest)")
        finally:
            s.close()

        # ---- Test B: Structured Job Interview + Blind BARS + We-hiding Cap + Redo Q2 Delta ----
        ans_iv = [
            "I cut two non-critical features, I aligned the backend lead, and I shipped billing with zero downtime saving 18 percent.",
            "We had a scope debate and we decided to split the release and we fixed our tracking.",
            "I would speak privately right after, listen to their concern, and establish decision norms for future reviews.",
            "I owned the scope cut, aligned the principal engineer on our error budget, and cut retry latency by 40 percent.",
        ]
        env = {"ROSSINI_LLM_STREAM_CMD": mock_path, "SPECTRUM_PACE": "0", "SPECTRUM_HEARD": "|".join(ans_iv)}
        s = Slate("debate:interview", env=env, **({"host": host} if host else {}))
        try:
            assert wait_for(s, "interview: welcome, 3 jobs"), "B: no welcome"
            s.tap(379, 263)  # first job
            assert wait_for(s, "interview: panel Dana"), "B: no panel"
            assert wait_for(s, "interview: q2 BARS 2/5 (raw=4"), "B: we-hiding BARS cap failed!\n" + s.logtext()
            assert wait_for(s, "interview: feedback (", 30), "B: no feedback"
            assert s.logged("verdict not yet"), "B: mechanical verdict should be not yet\n" + s.logtext()
            time.sleep(1.5)
            save_shot(s, "3-interview-bars")
            # Tap Redo Q2 button (x=394..538, y=846..890)
            s.tap(465, 868)
            assert wait_for(s, "interview: redo q2"), "B: Redo Q2 tap failed\n" + s.logtext()
            assert wait_for(s, "interview: redo q2 BARS 2 -> 4/5", 20), "B: Redo Q2 delta failed!\n" + s.logtext()
            assert wait_for(s, "interview: redo coached (", 20), "B: Redo Q2 coaching failed!\n" + s.logtext()
            time.sleep(0.8)
            save_shot(s, "4-interview-redo")
            iv_sk = json.load(open(os.path.join(s.home, "debate", "skills.json")))
            assert iv_sk["sessions"]["interview"] == 1
            print("ok   part 2B: Job Interview (pre-anchored BARS, we-hiding cap 4->2, mechanical verdict, Redo Q2 2->4/5)")
        finally:
            s.close()

        # ---- Test C: Structured Spectrum + Anti-Sycophancy Block + Earned Move + Coach Scorecard ----
        ans_sp = [
            "Sam, you said your gut kept your crew alive twice in smoke. In a totally new field with zero reps, how could you tell instinct from plain fear?",
            "I am staying where I am.",
        ]
        env = {"ROSSINI_LLM_STREAM_CMD": mock_path, "SPECTRUM_PACE": "0", "SPECTRUM_HEARD": "|".join(ans_sp)}
        s = Slate("debate:spectrum", env=env, **({"host": host} if host else {}))
        try:
            assert wait_for(s, "spectrum: welcome, 3 claims"), "C: no welcome\n" + s.logtext()
            s.tap(379, 250)  # claim 0
            assert wait_for(s, "spectrum: the claim chosen"), "C: claim tap failed\n" + s.logtext()
            time.sleep(0.6)
            # Tap "Disagree" (row 5, 0-indexed) so Sam stands across on "Strongly agree" (index 0 -> line 6)
            top = 88 + 20 + 50 + 10 + 46
            rh = min(92.0, (1024 - 40 - top - 7 * 12) / 7)
            s.tap(379, int(top + 5 * (rh + 12) + rh / 2))
            assert wait_for(s, "spectrum: cast Sam"), "C: Sam not cast\n" + s.logtext()
            assert wait_for(s, "spectrum: the user's turn", 30), "C: user turn missing\n" + s.logtext()
            # Verify Sam's first sycophantic move was BLOCKED (still only 1 position in paths, at index 0 = Strongly agree!)
            ses_files = sorted(glob.glob(os.path.join(s.home, "debate", "sessions", "spectrum-*.json")))
            d0 = json.load(open(ses_files[-1]))
            assert len(d0["paths"]["Sam"]) == 1, "C: sycophantic move was NOT blocked! paths=%r" % d0["paths"]
            assert d0["commitments"]["commitments"].get("Sam"), "C: commitment not stored! %r" % d0["commitments"]
            # Speak our reflective SE question
            s.hold(200, 946, 0.4)
            assert wait_for(s, "spectrum: heard", n=1), "C: heard 1 missing\n" + s.logtext()
            s.tap(653, 946)  # Send
            # Sam responds with REFLECTED_FAIRLY=yes & GAP_REACHED=direct -> earns move to Agree!
            assert wait_for(s, "steps to Agree"), "C: earned gap move failed!\n" + s.logtext()
            # Tap Wrap up on top bar (x=488, y=44)
            assert wait_for(s, "spectrum: the user's turn", 30, n=2), "C: user turn 2 missing\n" + s.logtext()
            s.tap(488, 44)
            s.hold(200, 946, 0.4)
            assert wait_for(s, "spectrum: heard", n=2), "C: heard 2 missing\n" + s.logtext()
            s.tap(653, 946)
            assert wait_for(s, "spectrum: the coach's debrief (", 30), "C: coach failed\n" + s.logtext()
            assert s.logged("stance=evaluativist"), "C: stance missing\n" + s.logtext()
            time.sleep(0.8)
            save_shot(s, "5-spectrum-coach")
            sp_sk = json.load(open(os.path.join(s.home, "debate", "skills.json")))
            assert sp_sk["sessions"]["spectrum"] == 1
            assert sp_sk["stances"][-1] == "evaluativist"
            print("ok   part 2C: Street Epistemology (sycophantic move blocked, earned move allowed, Coach scorecard & stance)")
        finally:
            s.close()

        # ---- Test D: Seeded Home (Focus Card) -> Tap into SkillsScreen -> Build Lesson & Rematch ----
        import shutil
        seeded_home = os.path.join(td, "seeded_home")
        shutil.copytree(os.path.join(ROOT, "tools", "shots-seed"), seeded_home)
        os.makedirs(os.path.join(seeded_home, "debate"), exist_ok=True)
        open(os.path.join(seeded_home, "debate", ".pyapp"), "w").close()
        st = skills.SkillStore(os.path.join(seeded_home, "debate"))
        st.record_exam("Cities should ban private cars downtown.",
                       {"clarity": 3, "warrants": 2, "rebuttal": 2, "method": 3},
                       "Passed with revisions", "relational",
                       "How should cities balance car-free transit gains against freight access?")
        st.record_spectrum("A gut feeling is reliable.", {"method": 4, "reflection": 3, "depth": 3, "calibration": 4},
                           "evaluativist", "When does intuition reflect expertise versus bias?")
        st.record_interview("Staff Product Manager", [{"bars_score": 4}, {"bars_score": 2}, {"bars_score": 4}], "not yet")

        s = Slate("debate", seed=seeded_home,
                  env={"ROSSINI_LLM_STREAM_CMD": mock_path, "SPECTRUM_PACE": "0"},
                  **({"host": host} if host else {}))
        try:
            time.sleep(0.8)
            save_shot(s, "6-home-focus")
            # Tap Deliberate Practice Focus card (below 3 stage cards + Scenarios card: y ~ 710..852 -> center y=780)
            s.tap(379, 780)
            time.sleep(0.8)
            save_shot(s, "7-skills-screen")
            # Tap first "Teach me" button (bottom aporia card) -> verify Academy handoff in log!
            # Compute y: HEADER_H(88)+18 + 30 + 28 + 14 + 4*76 + 12 = 494; Rematch header(28) + 1 card(92) = 614;
            # Aporias header(32) = 646 -> card 0 at y=646..728, button at x=512..698, y=663..711
            s.tap(605, 686)
            assert wait_for(s, "agora: an aporia to the Academy"), "D: Teach me tap failed!\n" + s.logtext()
            time.sleep(2.6)  # wait for toast to dismiss
            # Tap Rematch button (card 0 at y=522..604, button at x=546..698, y=539..587)
            s.tap(622, 562)
            assert wait_for(s, "exam: the thesis chosen ("), "D: Rematch tap failed!\n" + s.logtext()
            print("ok   part 2D: Seeded Home (Focus card) + SkillsScreen (meters, Build lesson, Rematch)")
        finally:
            s.close()


def main():
    a = sys.argv[1:]
    shots = ""
    if "--shots" in a:
        i = a.index("--shots")
        shots = a[i + 1]
        del a[i:i + 2]
    host = a[0] if a else None
    test_unit()
    run_e2e(host, shots)
    print("debate-pedagogy-test: ok")


if __name__ == "__main__":
    main()
