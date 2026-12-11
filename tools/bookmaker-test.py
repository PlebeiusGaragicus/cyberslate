#!/usr/bin/env python3
"""
tools/bookmaker-test.py — Deterministic tests for the v2 compiler-pipeline lesson builder (bookmaker.py) and
typed Thinking Pause support in pyapps/academy/talk.py & main.py.
"""
import json
import os
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
ACADEMY = os.path.join(TOOLS, "..", "pyapps", "academy")
PY = os.path.join(TOOLS, "..", "py")
sys.path[:0] = [ACADEMY, PY]

import bookmaker as bm   # noqa: E402
import talk              # noqa: E402


SAMPLE_MD = """# The Game of Play

## Chapter One: Two Kinds of Games

1

A finite game is played for the purpose of winning, an infinite game for the purpose of continuing the play.

We know that someone has won the game when all the players have agreed who among them is the winner. No other condition than the agreement of the players is absolutely required in determining who has won the game.

2

It is an invariable principle of all play, finite and infinite, that whoever plays, plays freely. Whoever must play, cannot play.

The rules of an infinite game are changed to prevent anyone from winning the game and to bring as many persons as possible into the play. Finite players play within boundaries; infinite players play with boundaries.

## Chapter Two: Masks and Titles

12

Players who veil their freedom forget that they entered the contest by choice. This self-veiling makes a chosen game feel mandatory.

18

A winner receives a title that records a completed past victory. Power belongs only to finite play and depends on an audience that defers to that title.
"""


def test_stage0_index_and_quote_safety():
    with tempfile.NamedTemporaryFile("w", suffix=".md", delete=False, encoding="utf-8") as f:
        f.write(SAMPLE_MD)
        path = f.name
    try:
        book = bm.read_source(path)
    finally:
        os.unlink(path)

    assert book["title"] == "The Game of Play", book
    assert len(book["chapters"]) == 2
    idx = bm.BookIndex(book, max_chunk_words=400)
    assert len(idx.chunks) == 2, idx.chunks
    p1 = idx.chunks[0]["para_ids"][0]
    assert idx.cite_for(p1) == "Chapter One, section 1", idx.cite_for(p1)

    # Exact match passes
    ok, snapped, err = idx.verify_quote(
        p1, "A finite game is played for the purpose of winning, an infinite game for the purpose of continuing the play.", {"ch1"}
    )
    assert ok and snapped.startswith("A finite game"), (ok, snapped, err)

    # Punctuation / case slip snaps cleanly to exact verbatim text
    ok, snapped, err = idx.verify_quote(
        p1, "a finite game is played for the purpose of winning — an infinite game for the purpose of continuing the play", {"ch1"}
    )
    assert ok and "winning, an infinite" in snapped, (ok, snapped, err)

    # CRITICAL SAFETY CHECK: semantic word swap ("infinite" -> "finite") MUST FAIL (unlike fuzzy ratio repair)
    ok, _, err = idx.verify_quote(
        p1, "A finite game is played for the purpose of winning, a finite game for the purpose of continuing the play.", {"ch1"}
    )
    assert not ok, "semantic word change must never pass or silently repair!"

    # Out-of-scope chunk para_id MUST FAIL
    p_ch2 = idx.chunks[1]["para_ids"][0]
    ok, _, err = idx.verify_quote(p_ch2, "Players who veil their freedom forget that they entered the contest by choice.", {"ch1"})
    assert not ok and "outside this unit" in err, (ok, err)
    print("  ok: stage 0 index + word-exact quote safety")
    return book, idx


def test_stage2_blueprint_checks(idx: bm.BookIndex):
    # Forward prerequisite DAG violation + ALL-CAPS series fix + missing chunk caught
    bad_bp = {
        "series": "Reading CARSE",
        "short": "The Game of Play",
        "year": 1986,
        "units": [
            {
                "id": "u1", "title": "Two games", "question": "How do they differ?",
                "why_it_matters": "You play both every day.",
                "enduring_understanding": "Purpose shapes rules.",
                "objectives": [
                    {"id": "o1", "bloom": "understand", "statement": "Distinguish finite and infinite games"},
                    {"id": "o2", "bloom": "bogus", "statement": "Invalid bloom verb"},
                ],
                "prerequisites": ["u2"],   # illegal forward prereq!
                "chunks": ["ch1"],
                "covers": "Ch 1",
                "misconceptions": ["Infinite means no rules"],
                "do_not_introduce": ["self-veiling", "title"],
                "sketch": "Introduces both games.",
            },
            {
                "id": "u2", "title": "Masks", "question": "Why does it feel forced?",
                "why_it_matters": "Helps spot chosen roles.",
                "enduring_understanding": "Roles are veiled choices.",
                "objectives": [
                    {"id": "o1", "bloom": "analyze", "statement": "Explain self-veiling"},
                    {"id": "o2", "bloom": "evaluate", "statement": "Critique titles as past facts"},
                ],
                "prerequisites": ["u1"],
                "chunks": ["ch1"],   # ch2 skipped!
                "covers": "Ch 2",
                "misconceptions": ["Power is physical force"],
                "do_not_introduce": [],
                "sketch": "Explains masks.",
            },
        ],
    }
    faults = bm.check_blueprint(bad_bp, idx)
    assert bad_bp["series"] == "Reading Carse", bad_bp["series"]
    assert any("invalid bloom" in f for f in faults), faults
    assert any("earlier units" in f for f in faults), faults
    assert any("ch2" in f for f in faults), faults
    print("  ok: stage 2 blueprint DAG, bloom, coverage, and series casing")


def test_end_to_end_compiler_and_surgical_repair(book: bm.Book, idx: bm.BookIndex):
    ch1_pids = idx.chunks[0]["para_ids"]
    ch2_pids = idx.chunks[1]["para_ids"]

    # Build a synthetic full compiler run where narration initially leaks a forbidden term & has an em-dash,
    # verifying: (a) em-dash is auto-cleaned, (b) forbidden leak triggers surgical repair of ONLY 1 part,
    # (c) Stage 3C check pause rejects "any honest answer counts" and retries cleanly,
    # (d) Stage 4 audit patches 1 part while locking quotes, (e) resumability caches every stage.
    store = {}
    calls = []

    def fake_ask(q: bm.Ask) -> bm.Answer:
        label = q["label"]
        calls.append(label)
        if label == "card ch1":
            ans = {
                "chunk_id": "ch1",
                "summary": "Carse separates finite games played to win from infinite games played to continue playing, grounded in free agreement and rule dynamics.",
                "concepts": [{"term": "finite game", "definition": "played to win", "para_id": ch1_pids[0]}],
                "claims": [{"claim": "Whoever must play cannot play", "para_id": ch1_pids[2]}],
                "examples": [{"example": "winners exist by players' agreement", "para_id": ch1_pids[1]}],
                "quotes": [
                    {"para_id": ch1_pids[0], "text": "A finite game is played for the purpose of winning, an infinite game for the purpose of continuing the play.", "why": "Core thesis"},
                    {"para_id": ch1_pids[2], "text": "It is an invariable principle of all play, finite and infinite, that whoever plays, plays freely. Whoever must play, cannot play.", "why": "Freedom rule"},
                    {"para_id": ch1_pids[3], "text": "Finite players play within boundaries; infinite players play with boundaries.", "why": "Boundary rule"},
                ],
                "misconceptions": [{"wrong_idea": "Infinite games have no rules", "correction": "Their rules change to keep play going", "para_id": ch1_pids[3]}],
            }
        elif label == "card ch2":
            ans = {
                "chunk_id": "ch2",
                "summary": "Players veil their freedom so chosen contests feel mandatory, and titles turn completed wins into past-facing power.",
                "concepts": [{"term": "self-veiling", "definition": "hiding one's own choice to play", "para_id": ch2_pids[0]}],
                "claims": [{"claim": "Power depends on audience deference to titles", "para_id": ch2_pids[1]}],
                "examples": [{"example": "title recording past win", "para_id": ch2_pids[1]}],
                "quotes": [
                    {"para_id": ch2_pids[0], "text": "Players who veil their freedom forget that they entered the contest by choice.", "why": "Self-veiling"},
                ],
                "misconceptions": [{"wrong_idea": "Titles grant future freedom", "correction": "Titles lock in a past win", "para_id": ch2_pids[1]}],
            }
        elif label == "blueprint":
            ans = {
                "series": "Reading CARSE",
                "short": "The Game of Play",
                "year": 1986,
                "units": [
                    {
                        "id": "two-games", "title": "Two kinds of games",
                        "question": "How can you tell playing to win from playing to keep playing?",
                        "why_it_matters": "Most workplace and family friction comes from playing the wrong kind of game.",
                        "enduring_understanding": "A game's purpose dictates whether its rules must freeze or evolve.",
                        "objectives": [
                            {"id": "o1", "bloom": "understand", "statement": "Distinguish finite and infinite games by purpose and freedom"},
                            {"id": "o2", "bloom": "analyze", "statement": "Explain how finite and infinite players treat boundaries and rule changes"},
                        ],
                        "prerequisites": [],
                        "chunks": ["ch1"],
                        "covers": "Chapter One, sections 1-2",
                        "misconceptions": ["Infinite games have no rules at all"],
                        "do_not_introduce": ["self-veiling", "titles"],
                        "sketch": "Sorts finite from infinite games and examines freedom and boundaries.",
                    },
                    {
                        "id": "masks", "title": "Masks and titles",
                        "question": "Why do chosen roles feel compulsory?",
                        "why_it_matters": "Helps you notice where you treat chosen roles as unchangeable fate.",
                        "enduring_understanding": "Self-veiling hides choice so finite contests stay convincing.",
                        "objectives": [
                            {"id": "o1", "bloom": "understand", "statement": "Explain self-veiling"},
                            {"id": "o2", "bloom": "analyze", "statement": "Contrast titles with ongoing play"},
                        ],
                        "prerequisites": ["two-games"],
                        "chunks": ["ch2"],
                        "covers": "Chapter Two, sections 12-18",
                        "misconceptions": ["Power comes from force alone"],
                        "do_not_introduce": [],
                        "sketch": "Explores self-veiling and titles.",
                    },
                ],
            }
        elif label == "book overview":
            ans = {
                "question": "How does the difference between playing to win and playing to keep playing shape human life?",
                "abstract": "The Game of Play opens by dividing human activity into finite contests played to finish with a winner and infinite games played to keep play alive, then traces how freedom, boundaries, self-veiling, and titles work.",
                "parts": [
                    {
                        "id": "about-this-book",
                        "title": "About This Book",
                        "steps": [
                            {"say": "This course guides you through James Carse's The Game of Play from 1986. Rather than treating games as mere pastimes, Carse uses play as a lens for all human commitment, ambition, and freedom. His opening chapter puts two completely different ways of playing on the table at once: finite contests played to declare a winner and end, versus infinite play aimed at keeping the game going."},
                            {"para_id": ch1_pids[0], "quote": "A finite game is played for the purpose of winning, an infinite game for the purpose of continuing the play.", "plain": "Said another way: finite games are played to win and finish, while infinite games are played to keep the play alive."},
                        ],
                    },
                    {
                        "id": "course-roadmap",
                        "title": "What You'll Learn",
                        "steps": [
                            {"say": "Across two focused lessons, you will build a crisp framework straight from Carse's text. In Lesson 1, we examine the core divide between finite and infinite play, why player agreement settles a winner, why coerced activity can never be play, and how finite players stay within fixed boundaries while infinite players reshape boundaries. In Lesson 2, we turn to self-veiling and titles to see how chosen roles come to feel compulsory."},
                        ],
                    },
                    {
                        "id": "what-to-watch-for",
                        "title": "What to Watch For",
                        "steps": [
                            {"say": "Keep an eye on two tempting mistakes as we read. People often assume an infinite game is simply a longer finite game or a game with no rules at all, when Carse shows it actually changes rules deliberately so no one can end play. People also confuse power with brute force rather than audience deference to past titles. Let's start with Lesson 1."},
                        ],
                    },
                ],
            }
        elif label == "unit-01 outline":
            ans = {
                "title": "Two kinds of games",
                "question": "How can you tell playing to win from playing to keep playing?",
                "opening_anchor": "Carse's real two-sentence opening distinguishing finite games played to win from infinite games played to continue play.",
                "parts": [
                    {"id": "overview", "title": "Lesson Overview", "role": "brief", "objectives": ["o1", "o2"], "goal": "Announce source book, lesson span, abstract, and learning objectives.", "quotes": [], "pause": None},
                    {"id": "real-opening", "title": "Two Kinds of Play", "role": "opening", "objectives": ["o1"], "goal": "Open directly from Carse's real opening thesis on finite vs infinite play.", "quotes": [{"para_id": ch1_pids[0], "quote": "A finite game is played for the purpose of winning, an infinite game for the purpose of continuing the play."}], "pause": {"kind": "predict", "objective": "o1", "target": "Predict what separates finite and infinite games in practice"}},
                    {"id": "agreement", "title": "Who decides the winner", "role": "teach", "objectives": ["o1"], "goal": "Agreement settles a finite game.", "quotes": [{"para_id": ch1_pids[1], "quote": "We know that someone has won the game when all the players have agreed who among them is the winner."}], "pause": {"kind": "check", "objective": "o1", "target": "Why a scoreboard alone doesn't end the game"}},
                    {"id": "freedom", "title": "Play requires freedom", "role": "teach", "objectives": ["o1"], "goal": "Whoever must play cannot play.", "quotes": [{"para_id": ch1_pids[2], "quote": "It is an invariable principle of all play, finite and infinite, that whoever plays, plays freely. Whoever must play, cannot play."}], "pause": {"kind": "apply", "objective": "o1", "target": "Spot a chosen activity vs a coerced one"}},
                    {"id": "boundaries", "title": "Playing with boundaries", "role": "teach", "objectives": ["o2"], "goal": "Rules change in infinite play to prevent anyone winning.", "quotes": [{"para_id": ch1_pids[3], "quote": "Finite players play within boundaries; infinite players play with boundaries."}], "pause": {"kind": "check", "objective": "o2", "target": "Explain why infinite games still have rules"}},
                    {"id": "recap", "title": "Lesson Recap", "role": "recap", "objectives": ["o1", "o2"], "goal": "Summarize Part 1's objectives and enduring takeaways in Carse's terms.", "quotes": [], "pause": None},
                ],
            }
        elif label == "unit-01 narration":
            brief_txt = (
                "Lesson 1 of James Carse's The Game of Play, covering Chapter One, sections one and two. "
                "Carse opens by splitting all human play into contests played to finish with a winner versus play aimed at keeping the game alive. "
                "By the end of this lesson, you will be able to distinguish finite and infinite games by purpose and freedom, "
                "and explain how finite and infinite players treat boundaries and rule changes differently."
            )
            s2 = "Notice how directly Carse states that contrast without any warm-up stories. He does not start with clocks, scores, or trophies; everything turns on what the players entered the game to accomplish. One group is aiming at a decisive finish that names a victor and closes the game, while the other is protecting the ongoing play itself so everyone stays engaged and new players can join."
            ans = {
                "parts": [
                    {"id": "overview", "steps": [
                        {"say": brief_txt},
                    ]},
                    {"id": "real-opening", "steps": [
                        {"say": "Carse puts his entire thesis on the table in his very first line — no elaborate setup, just one sharp distinction."},   # em-dash auto-cleaned!
                        {"quote_idx": 0, "plain": "Said another way: some games exist to name a winner and stop, while others exist so that everyone can keep playing."},
                        {"say": s2},
                        {"say": "Before we examine how Carse lays out the rules behind each game, test your intuition on what happens when a contest gets close to ending."},
                    ]},
                    {"id": "agreement", "steps": [
                        {"say": "If a finite game exists to produce a winner, how do you know anyone actually won? Not simply because an outsider shouted a verdict from the sidelines."},
                        {"say": s2},
                        {"quote_idx": 0, "plain": "Said another way: a contest ends with a winner only when the players themselves agree on who won."},
                        {"say": "Without the players agreeing, even a scoreboard or a trophy leaves the real contest unsettled in everyone's mind. Every finished match rests on shared consent among the people who played it."},
                        {"say": s2},
                    ]},
                    {"id": "freedom", "steps": [
                        {"say": "That agreement only makes sense if you chose to enter the game freely instead of being forced into it."},
                        {"say": s2},
                        {"quote_idx": 0, "plain": "Said another way: all true play is freely chosen, and anyone forced into an activity is not actually playing."},
                        {"say": "Once coercion takes over, the game vanishes completely and you are only going through the motions. Real play begins the moment you could walk away yet choose to step onto the field anyway."},
                    ]},
                    {"id": "boundaries", "steps": [
                        {"say": "Here is where self-veiling sneaks in early — wait, that is a forbidden leak we expect the compiler to catch and repair surgically!"},
                        {"say": s2},
                        {"quote_idx": 0, "plain": "Said another way: finite players stay inside fixed edges, while infinite players reshape edges so the play can keep going."},
                        {"say": "Infinite play still has real rules, changed deliberately whenever someone is about to win and end things for everyone else."},
                    ]},
                    {"id": "recap", "steps": [
                        {"say": "Let's pull together the core ideas from this lesson. First, finite games aim to finish with an agreed winner, whereas infinite games aim to keep play alive. Second, all genuine play requires free choice — whoever must play cannot play. Third, finite players stay within fixed rules and boundaries, while infinite players play with boundaries, altering rules to keep the game open."},
                        {"say": s2},
                        {"say": s2},
                    ]},
                ]
            }
        elif label == "unit-01 repair-parts 1":
            # Surgical repair fixes ONLY 'boundaries' without touching the other 5 parts!
            assert "boundaries" in q["messages"][0]["content"] and "overview" not in q["messages"][0]["content"]
            ans = {
                "parts": [
                    {"id": "boundaries", "steps": [
                        {"say": "Now look at what happens to the rules when one player pulls far ahead. In chess, changing the rules breaks the game, because fixed rules are how everyone agrees who won."},
                        {"say": "Infinite players move in the exact opposite direction: whenever a contest threatens to end with one victor and everyone else pushed out, they rework the rules to keep the game open."},
                        {"quote_idx": 0, "plain": "Said another way: finite players stay inside fixed edges, while infinite players reshape edges so the play can keep going."},
                        {"say": "Infinite play still has real rules, changed deliberately whenever someone is about to win and end things for everyone else."},
                    ]}
                ]
            }
        elif label == "unit-01 assessments":
            if len(q["messages"]) == 1:
                # Deliberately violate check rule ("any honest answer counts") on round 1 to test rejection!
                ans = {
                    "pauses": [
                        {"part_id": "real-opening", "kind": "predict", "objective": "o1", "think": "From Carse's opening line, what do you think makes a game finite versus infinite in practice?", "look_for": "Any honest guess counts here.", "misconceptions": [], "hint": "Think about what the players are aiming for."},
                        {"part_id": "agreement", "kind": "check", "objective": "o1", "think": "What is strictly required for a finite game to have a winner?", "look_for": "Any honest answer counts here.", "misconceptions": [], "hint": ""},
                        {"part_id": "freedom", "kind": "apply", "objective": "o1", "think": "Pick a routine in your week: are you playing it freely or being forced?", "look_for": "Names a real routine and distinguishes genuine choice from coercion.", "misconceptions": ["Confusing high cost of leaving with absence of choice"], "hint": "Could you refuse, even if refusing costs something?"},
                        {"part_id": "boundaries", "kind": "check", "objective": "o2", "think": "Why do infinite players change rules?", "look_for": "To prevent anyone from winning and keep more people in play.", "misconceptions": ["Thinking infinite games have no rules"], "hint": "What happens to an infinite game if someone wins?"},
                    ],
                    "socrates": [
                        {"ask": "Explain finite vs infinite games in your own words.", "parts": ["real-opening"], "objective": "o1", "look_for": "Winning vs continuing.", "misconceptions": ["Infinite means casual"]},
                        {"ask": "Apply boundaries to work.", "parts": ["boundaries"], "objective": "o2", "look_for": "Within vs with boundaries.", "misconceptions": ["No rules"]},
                        {"ask": "Someone says infinite games have no rules. Answer them.", "parts": ["boundaries"], "objective": "o2", "look_for": "Rules change deliberately to keep play going.", "misconceptions": ["Anything goes"]},
                        {"ask": "How does freedom connect to player agreement?", "parts": ["agreement", "freedom"], "objective": "o1", "look_for": "Both rely on free choice by players.", "misconceptions": ["Scoreboards force agreement"]},
                    ],
                    "retrieval": [
                        {"objective": "o1", "part": "real-opening", "prompt": "What is the purpose of a finite game vs an infinite game?", "answer": "Finite games aim to win; infinite games aim to continue play."},
                        {"objective": "o1", "part": "freedom", "prompt": "Why can't someone forced to participate be playing a game?", "answer": "All play requires free choice; coercion destroys play."},
                        {"objective": "o2", "part": "boundaries", "prompt": "How do finite and infinite players treat boundaries differently?", "answer": "Finite players stay within fixed boundaries; infinite players play with boundaries to keep play alive."},
                    ],
                }
            else:
                # Round 2 fixes the check pause properly!
                ans = {
                    "pauses": [
                        {"part_id": "real-opening", "kind": "predict", "objective": "o1", "think": "From Carse's opening line, what do you think makes a game finite versus infinite in practice?", "look_for": "Welcome any intuition; strong guesses notice finite games aim to finish with a winner while infinite games aim to keep play going.", "misconceptions": [], "hint": "Compare what each game is trying to achieve."},
                        {"part_id": "agreement", "kind": "check", "objective": "o1", "think": "What is strictly required for a finite game to have a winner?", "look_for": "Agreement of all the players, not just a referee or scoreboard.", "misconceptions": ["Thinking a referee or scoreboard settles it alone"], "hint": "Who actually has to accept the verdict?"},
                        {"part_id": "freedom", "kind": "apply", "objective": "o1", "think": "Pick a routine in your week: are you playing it freely or being forced?", "look_for": "Names a real routine and distinguishes genuine free participation from coercion.", "misconceptions": ["Confusing an unpleasant task with true lack of play"], "hint": "Ask whether you chose to enter the routine."},
                        {"part_id": "boundaries", "kind": "check", "objective": "o2", "think": "Why do infinite players change the rules during play?", "look_for": "They change rules whenever someone is about to win so the game doesn't end and more people can join.", "misconceptions": ["Thinking infinite games have no rules at all"], "hint": "What happens to an infinite game if someone wins?"},
                    ],
                    "socrates": [
                        {"ask": "Explain finite vs infinite games in your own words.", "parts": ["real-opening"], "objective": "o1", "look_for": "Winning vs continuing.", "misconceptions": ["Infinite means casual"]},
                        {"ask": "Apply playing within vs with boundaries to a real situation.", "parts": ["boundaries"], "objective": "o2", "look_for": "Fixed edges vs reshaping limits to keep play going.", "misconceptions": ["No rules"]},
                        {"ask": "Someone tells you infinite games have no rules. How do you answer?", "parts": ["boundaries"], "objective": "o2", "look_for": "Infinite games have rules that change deliberately to prevent a final win.", "misconceptions": ["Anything goes"]},
                        {"ask": "How does free play connect to players agreeing on a winner?", "parts": ["agreement", "freedom"], "objective": "o1", "look_for": "Because entering is free, every outcome rests on players continuing to agree.", "misconceptions": ["Scoreboards force agreement"]},
                    ],
                    "retrieval": [
                        {"objective": "o1", "part": "real-opening", "prompt": "What is the purpose of a finite game vs an infinite game?", "answer": "Finite games aim to win; infinite games aim to continue play."},
                        {"objective": "o1", "part": "freedom", "prompt": "Why can't someone forced to participate be playing a game?", "answer": "All play requires free choice; coercion destroys play."},
                        {"objective": "o2", "part": "boundaries", "prompt": "How do finite and infinite players treat boundaries differently?", "answer": "Finite players stay within fixed boundaries; infinite players play with boundaries to keep play alive."},
                    ],
                }
        elif label == "unit-01 audit 1":
            ans = {"issues": [{"where": "recap", "problem": "Slightly repetitive phrasing", "fix": "Tighten the recap sentence"}]}
        elif label == "unit-01 patch 1":
            ans = {
                "parts": [
                    {"id": "recap", "title": "Lesson Recap", "flow": [
                        {"say": "To recap: finite games aim to conclude with an agreed winner, infinite games aim to keep play alive, all play requires free choice, and infinite players alter boundaries whenever an ending threatens."},
                        {"say": "This week, watch what happens to the rules the moment someone starts to pull ahead. That tells you which game is really underway."},
                    ]}
                ]
            }
        else:
            raise AssertionError("unexpected call: %s" % label)
        txt = "```json\n%s\n```" % json.dumps(ans)
        return {"text": txt, "message": {"role": "assistant", "content": txt}, "done": "end_turn", "s": 1.0, "usage": {"in": 100, "out": 100}}

    def drive(gen):
        try:
            q = next(gen)
            while True: q = gen.send(fake_ask(q))
        except StopIteration as e:
            return e.value

    job = bm.CompilerJob(book, idx, rounds=2, reviews=1, load=store.get, save=store.__setitem__, model="test-oss")
    cards = [drive(job.extract_chunk(c["id"])) for c in idx.chunks]
    bp = drive(job.blueprint(cards))
    ov = drive(job.compile_overview(bp))
    assert ov is not None and ov["order"] == 0 and ov["kind"] == "overview" and ov["style"] == "course", ov
    art = drive(job.compile_unit(bp, 0, cards))
    assert art is not None and art["made"]["pipeline"] == "compiler-v3" and art["style"] == "course", job.log

    # Verify surgical repair ran instead of full narration rewrite
    assert "unit-01 repair-parts 1" in calls, calls
    assert "unit-01 narration r2" not in calls, calls
    assert "self-veiling" not in json.dumps(art).lower(), "forbidden term leaked!"
    assert "\u2014" not in json.dumps(art), "em dash survived normalization!"

    # Verify compatibility with legacy check_lesson AND talk.py!
    legacy_faults = bm.check_lesson(art, bm.Quotes(book))
    assert not legacy_faults, legacy_faults

    # Verify talk.py uses typed pauses ('predict' vs 'check') + misconceptions + hint
    flat = []
    for k, p in enumerate(art["parts"]):
        for s in p["flow"]:
            flat.append(dict(s, part=k, part_id=p["id"], part_title=p["title"]))
    predict_step = next(s for s in flat if s.get("kind") == "predict")
    check_step = next(s for s in flat if s.get("kind") == "check")
    p_sys = talk.system_prompt(art, predict_step, mode="answer")
    c_sys = talk.system_prompt(art, check_step, mode="answer", rung=1)
    r4_sys = talk.system_prompt(art, check_step, mode="answer", rung=4)
    assert "PRE-INSTRUCTION PREDICTION" in p_sys, p_sys
    assert "DIAGNOSTIC MASTERY CHECK" in c_sys and "Common misconceptions" in c_sys and "SCAFFOLDING STEP 1 OF 4" in c_sys, c_sys
    assert "SCAFFOLDING STEP 4 OF 4" in r4_sys and "CALIBRATION EXAMPLES" in r4_sys, r4_sys
    # Verify deterministic TutorFSM escalation & streaming tag cleanup
    assert talk.clean("Yes.\nVERDICT: correct\nMISCONCEPTION: none") == "Yes."
    assert talk.clean("Think again.\nVERD", streaming=True) == "Think again."
    fsm = talk.TutorFSM("answer", "check")
    assert not fsm.apply("off_topic")["resolved"] and fsm.rung == 1
    assert not fsm.apply("misconception", "length")["resolved"] and fsm.rung == 2
    assert not fsm.apply("partial")["resolved"] and fsm.rung == 3
    assert not fsm.apply("partial")["resolved"] and fsm.rung == 4
    esc = fsm.apply("partial")
    assert esc["resolved"] and esc["fragile"] and esc["verdict"] == "explained"

    # Verify resumability: a second run with populated store makes ZERO model calls for cards/blueprint/outline/narration/assessments!
    before = len(calls)
    job2 = bm.CompilerJob(book, idx, rounds=2, reviews=0, load=store.get, save=store.__setitem__, model="test-oss")
    cards2 = [drive(job2.extract_chunk(c["id"])) for c in idx.chunks]
    bp2 = drive(job2.blueprint(cards2))
    art2 = drive(job2.compile_unit(bp2, 0, cards2))
    assert art2 is not None and len(calls) == before, (len(calls), before)
    print("  ok: end-to-end compiler pipeline, surgical repair, assessment checks, talk.py prompts, resumability")


def test_real_epub_if_present():
    epub = os.path.join(TOOLS, "..", "..", "lab", "academy", "books", "finite-and-infinite-games.epub")
    if not os.path.exists(epub): return
    book = bm.read_source(epub)
    idx = bm.BookIndex(book)
    assert len(idx.chunks) >= 8 and len(idx.paras) > 500
    assert all(c["words"] <= int(bm.CHUNK_MAX_WORDS * 1.35) for c in idx.chunks), [(c["id"], c["words"]) for c in idx.chunks]
    print("  ok: real EPUB indexed into %d balanced chunks (%d paras, max %d words)"
          % (len(idx.chunks), len(idx.paras), max(c["words"] for c in idx.chunks)))


def test_fsrs_and_ask_helpers():
    import fsrs
    import ask
    # FSRS deterministic progression: Good grows interval, Again resets to 10m + increments lapses
    with tempfile.TemporaryDirectory() as td:
        deck = fsrs.ReviewDeck(td)
        art = {
            "id": "demo-01", "title": "Demo Lesson",
            "retrieval": [
                {"objective": "o1", "part": "p1", "prompt": "What is X?", "answer": "Y."},
                {"objective": "o2", "part": "p2", "prompt": "Why Z?", "answer": "Because W."},
            ],
        }
        assert deck.enroll_artifact(art, now=1000.0) == 2
        assert len(deck.due_cards(now=1000.0)) == 2
        c1, iv1 = deck.rate("demo-01:r1", 3, now=1000.0)   # Good -> ~3d
        assert iv1 >= 1.0 and c1["reps"] == 1 and c1["state"] == "review", (c1, iv1)
        c2, iv2 = deck.rate("demo-01:r1", 3, now=1000.0 + iv1 * fsrs.DAY)
        assert iv2 > iv1, (iv1, iv2)
        c3, iv3 = deck.rate("demo-01:r1", 1, now=1000.0 + (iv1 + iv2) * fsrs.DAY)  # Again -> 10m
        assert iv3 < 0.02 and c3["lapses"] == 1, (c3, iv3)
        # Fragile pause enrollment (Rung 4 escape hatch) + Oral Exam FSRS sync
        fcid = deck.enroll_fragile(art, {"part_id": "p1", "think": "Why does X hold?", "look_for": "Because Y."}, 7, "length", now=2000.0)
        assert fcid == "demo-01:p7" and deck.cards[fcid]["state"] == "relearning" and deck.cards[fcid]["due"] == 2600.0
        assert deck.record_exam("demo-01", "Passed", now=3000.0) == 3

    # Ask Plato brief extraction + speech cleanup
    raw = 'Sounds great, let us explore this!\nBRIEF: {"title":"Entropy","question":"Why does disorder grow?","depth":"single","mode":"understand"}'
    b = ask.extract_brief(raw)
    assert b and b["title"] == "Entropy" and b["depth"] == "single", b
    assert "BRIEF" not in ask.clean_speech(raw)
    print("  ok: FSRS deterministic scheduler, fragile re-checks, exam sync, Ask Plato parser")


def test_tier2_learner_model_and_dag():
    import learner
    with tempfile.TemporaryDirectory() as td:
        # Backwards-compatible v1 learner.json migration
        with open(os.path.join(td, "learner.json"), "w") as f:
            json.dump({"last": {}, "status": {"u1": "completed"}, "answered": {"u1": [3]}}, f)
        store = learner.LearnerStore(td)
        a1 = {
            "id": "u1", "unit_id": "two-kinds-of-play", "title": "Playing to Win", "order": 1,
            "question": "What separates finite from infinite play?",
            "objectives": [
                {"id": "o1", "bloom": "understand", "statement": "Distinguish finite from infinite play."},
                {"id": "o2", "bloom": "apply", "statement": "Apply boundaries to a real contest."},
            ],
            "prerequisites": [],
            "parts": [
                {"id": "p1", "title": "Gym", "objectives": ["o1"], "flow": [{"kind": "check", "objective": "o1", "think": "Q1?", "look_for": "A1"}]},
                {"id": "p2", "title": "Bounds", "objectives": ["o2"], "flow": [{"kind": "apply", "objective": "o2", "think": "Q2?", "look_for": "A2"}]},
            ],
        }
        a2 = {
            "id": "u2", "unit_id": "titles-power", "title": "Who Confers the Title?", "order": 2,
            "question": "What is power?",
            "objectives": [{"id": "o1", "bloom": "analyze", "statement": "Distinguish power from strength."}],
            "prerequisites": ["two-kinds-of-play"],
            "parts": [{"id": "p1", "title": "Power", "objectives": ["o1"], "flow": [{"kind": "check", "objective": "o1", "think": "Q3?", "look_for": "A3"}]}],
        }
        a3 = {
            "id": "u3", "unit_id": "law-horizon", "title": "Law and Horizon", "order": 3,
            "question": "Why does law work?",
            "objectives": [{"id": "o1", "bloom": "evaluate", "statement": "Evaluate consent behind law."}],
            "prerequisites": ["two-kinds-of-play", "titles-power"],
            "parts": [{"id": "p1", "title": "Law", "objectives": ["o1"], "flow": []}],
        }
        shelf = [a1, a2, a3]

        # Outer fringe: u1 is already completed -> u2 is Recommended next, u3 still missing u2!
        assert store.missing_prereqs(a2, shelf) == []
        assert [x["id"] for x in store.missing_prereqs(a3, shelf)] == ["u2"]
        assert store.recommended_next(shelf)["id"] == "u2"
        assert store.detour_prereq(a3, shelf)["id"] == "u2"

        # Per-objective transitions: unseen -> exposed -> developing -> fragile -> developing -> mastered
        store.record_exposed(a2, 0, now=1000)
        assert store.objective_of(a2, "o1")["band"] == "exposed"
        store.record_check(a2, {"part": 0, "kind": "check", "objective": "o1"},
                           {"verdict": "explained", "attempts": 4, "fragile": True, "misconception": "power as force"}, now=1100)
        rec = store.objective_of(a2, "o1")
        assert rec["band"] == "fragile" and "power as force" in rec["active_misconceptions"]
        store.record_review("u2", "o1", 3, now=50000)   # Good review moves fragile -> developing + resolves misconception!
        rec = store.objective_of(a2, "o1")
        assert rec["band"] == "developing" and not rec["active_misconceptions"] and "power as force" in rec["resolved_misconceptions"]
        store.record_review("u2", "o1", 3, now=150000)  # Delayed Good retrieval promotes developing -> mastered!
        assert store.objective_of(a2, "o1")["band"] == "mastered"
        assert store.recommended_next(shelf)["id"] == "u3"

        # ZPD Placement: pass all -> mastered; miss one -> returns exact missed part index
        qs = learner.placement_questions(a1, limit=2)
        assert len(qs) == 2 and qs[0]["obj_id"] != qs[1]["obj_id"]
        passed, mp = store.record_placement(a1, [
            {"obj_id": "o1", "part_idx": 0, "verdict": "correct", "misconception": ""},
            {"obj_id": "o2", "part_idx": 1, "verdict": "misconception", "misconception": "length"},
        ], now=200000)
        assert not passed and mp == 1 and store.objective_of(a1, "o1")["band"] == "mastered"
        passed2, _ = store.record_placement(a3, [{"obj_id": "o1", "part_idx": 0, "verdict": "correct", "misconception": ""}], now=200100)
        assert passed2 and store.status_of("u3") == "mastered"
    print("  ok: Tier 2 per-objective learner model, misconception lifecycle, DAG outer fringe, ZPD placement")


def test_tier3_worked_examples_and_scenes():
    import visuals
    import talk

    # 1. STEM auto-detection
    euclid_txt = (
        "Proposition 1. On a given finite straight line to construct an equilateral triangle. "
        "Let AB be the given straight line. With centre A and radius AB let the circle BCD be described by Postulate 3. "
        "By Common Notion 1, things equal to the same thing are equal to one another."
    )
    assert bm.is_stem_text(euclid_txt), "Euclid should trigger STEM mode"
    assert not bm.is_stem_text("A finite game is played for the purpose of winning, an infinite game for continuing the play."), \
        "Pure prose should not trigger STEM mode"

    # 2. Worked example schema + mode-aware fading + non-leaking speech
    we = {
        "title": "Euclid Book I, Proposition 1",
        "problem": "Construct an equilateral triangle on segment AB using only compass and straightedge.",
        "steps": [
            {"label": "Step 1", "math": "Draw circle(A, AB)", "why": "Postulate 3 lets us draw a circle centered at A through B."},
            {"label": "Step 2", "math": "Draw circle(B, BA)", "why": "Draw a second circle centered at B passing through A."},
            {"label": "Step 3", "math": "Mark intersection C; join AC and BC", "why": "Postulate 1 connects C to A and B."},
            {"label": "Step 4", "math": "AC = AB and BC = BA, so AC = BC = AB", "why": "Equal radii (Def. 15) + Common Notion 1."},
        ],
        "faded_from": 4,
    }
    assert not visuals.check_worked_example(we), visuals.check_worked_example(we)
    assert visuals.check_worked_example({"problem": "", "steps": []})
    assert visuals.effective_fade_at(we, "explore") is None
    assert visuals.effective_fade_at(we, "understand") == 4
    assert visuals.effective_fade_at(we, "mastery") == 4
    assert visuals.effective_fade_at(we, "understand", revealed=True) is None
    assert visuals.effective_fade_at(we, "mastery", answered=True) is None

    sp_faded = visuals.worked_example_speech(we, fade_at=4)
    assert "Common Notion 1" not in sp_faded, "Faded speech must not spoil hidden Step 4"
    assert "complete step 4" in sp_faded.lower()
    sp_full = visuals.worked_example_speech(we, fade_at=None)
    assert "Common Notion 1" in sp_full

    # 3. Valid ManimCE `scene.py` Euclid diagram + prebake JSON round-trip + invalid scene catch
    euclid_scene = (
        "A = [-0.55, -0.32, 0]\n"
        "B = [0.55, -0.32, 0]\n"
        "C = [0.0, 0.633, 0]\n"
        "c1 = Circle(radius=1.1, color=GREY, stroke_width=2).move_to(A)\n"
        "c2 = Circle(radius=1.1, color=GREY, stroke_width=2).move_to(B)\n"
        "tri = Polygon(A, B, C, color=BLACK, stroke_width=3.5)\n"
        "dA = Dot(A, color=BLACK); dB = Dot(B, color=BLACK); dC = Dot(C, color=BLACK)\n"
        "tA = MathTex('A').scale(0.75).next_to(dA, DL, buff=0.14)\n"
        "tB = MathTex('B').scale(0.75).next_to(dB, DR, buff=0.14)\n"
        "tC = MathTex('C').scale(0.75).next_to(dC, UP, buff=0.14)\n"
        "self.add(c1, c2, tri, dA, dB, dC, tA, tB, tC)\n"
    )
    ok, errs, fr = visuals.validate_scene(euclid_scene, aspect=0.42)
    assert ok and fr is not None, f"Valid Euclid scene failed: {errs}"
    fj = visuals.frame_to_json(fr)
    assert fj and (fj.get("fills") or fj.get("strokes"))
    with tempfile.TemporaryDirectory() as td:
        fr_disk, e2 = visuals.render_scene(euclid_scene, aspect=0.42, cache_dir=td)
        assert fr_disk is not None and not e2
        fr_pre, e3 = visuals.render_scene("", aspect=0.42, prebaked=fj)
        assert fr_pre is not None and not e3

    bad_ok, bad_errs, _ = visuals.validate_scene("x = UnknownShape()", aspect=0.42)
    assert not bad_ok and bad_errs

    # 4. Talk prompt injects worked example steps on kind='faded'
    art_stub = {
        "title": "Euclid Prop 1", "question": "How do two circles guarantee equal sides?",
        "sources": {"book": {"by": "Euclid", "title": "Elements", "where": "Book I"}},
        "parts": [{"id": "p1", "title": "Construction", "flow": [
            {"worked_example": we, "kind": "faded", "think": "Why must AC equal BC?", "look_for": "Common Notion 1"},
        ]}],
    }
    step = dict(art_stub["parts"][0]["flow"][0], part=0, part_id="p1", part_title="Construction")
    sprompt = talk.system_prompt(art_stub, step, mode="answer", rung=1)
    assert "FADED WORKED-EXAMPLE COMPLETION" in sprompt and "STUDENT MUST COMPLETE" in sprompt
    print("  ok: Tier 3 STEM worked examples, faded completion, scene.py diagram validation & Talk integration")


def test_ai_hook_ban_and_cliffnotes(book: bm.Book, idx: bm.BookIndex):
    # 1. Verify Ticket #208 AI-hook cliché ban catches cheesy hooks without false-positives on normal prose
    for bad in (
        "Picture this. You have a job interview coming up.",
        "It is 9:47 on a Tuesday night at the neighborhood rec center.",
        "Picture your twentieth high school reunion in a banquet hall.",
        "Imagine walking into a crowded room.",
    ):
        f = bm._check_spoken_text(bad, "test", [])
        assert f, "Expected AI hook ban to catch: %r" % bad
    ok_prose = "Adam Smith opens with the bigger picture of how ordinary workers divide simple tasks."
    assert not bm._check_spoken_text(ok_prose, "test", []), bm._check_spoken_text(ok_prose, "test", [])

    # 2. Verify deterministic zero-LLM CliffNotes plan + Overview (00) + Chapter 1 (60/40 classic blend)
    ch1_pids = idx.chunks[0]["para_ids"]
    store = {}
    job = bm.CompilerJob(book, idx, rounds=1, reviews=0, load=store.get, save=store.__setitem__, model="test-oss")
    bp_cn = job.cliffnotes_blueprint()
    assert bp_cn["style"] == bm.STYLE_CLIFFNOTES and len(bp_cn["units"]) >= 1, bp_cn

    def fake_cn_ask(q: bm.Ask) -> bm.Answer:
        lbl = q["label"]
        if lbl == "cliffnotes overview":
            ans = {
                "question": "How do finite contests and infinite play differ across human life?",
                "abstract": "The Game of Play contrasts finite games played to win with infinite games played to keep play going, then traces freedom, boundaries, self-veiling, and titles.",
                "genre": "nonfiction",
                "takeaways": [
                    "Finite games aim to win and stop; infinite games aim to keep play alive.",
                    "All genuine play requires free choice; whoever must play cannot play.",
                ],
                "terms": [{"term": "Finite game", "meaning": "A contest played within fixed boundaries to declare a winner."}],
                "parts": [
                    {"id": "at-a-glance", "title": "Book at a Glance", "steps": [
                        {"say": "This CliffNotes guide covers James Carse's The Game of Play. Rather than opening with warm-up anecdotes, Carse opens straight with a stark contrast between finite games played to conclude with an agreed winner and infinite games played to keep everyone playing together."},
                        {"para_id": ch1_pids[0], "quote": "A finite game is played for the purpose of winning, an infinite game for the purpose of continuing the play.", "plain": "Said another way: finite games aim to win, and infinite games aim to keep play alive."},
                    ]},
                    {"id": "core-arc", "title": "Main Themes and Arc", "steps": [
                        {"say": "Across the work, Carse examines how player agreement defines winning without any external authority, why coercion destroys play completely so that whoever must play cannot play, how finite players remain inside fixed boundaries while infinite players alter boundaries to keep the game open, and how self-veiling turns chosen roles into rigid titles that audiences defer to long after a match ends."},
                    ]},
                    {"id": "chapter-roadmap", "title": "Chapter Roadmap", "steps": [
                        {"say": "The chapters move directly from the foundational rules of finite and infinite play in Chapter One into masks, self-veiling, and past-facing titles in Chapter Two. Listen straight through to hear the core argument and verbatim passages in reading order without detours, and hold the voice glyph anytime if you want to pause and ask Plato a question."},
                    ]},
                ],
            }
        else:
            ans = {
                "title": "Two Kinds of Games",
                "question": "Carse contrasts finite games played to win with infinite play sustained by free choice and flexible boundaries.",
                "genre": "nonfiction",
                "takeaways": [
                    "Winning exists strictly by agreement of the players.",
                    "Whoever must play cannot play; all play is freely chosen.",
                    "Finite players play within boundaries; infinite players play with boundaries.",
                ],
                "terms": [
                    {"term": "Infinite game", "meaning": "Play whose rules change to prevent ending and bring more people in."},
                ],
                "parts": [
                    {"id": "brief", "title": "Chapter Brief", "steps": [
                        {"say": "Chapter One of The Game of Play. Carse distinguishes finite contests played to win from infinite play aimed at continuing, covering player agreement, freedom, and boundaries."},
                    ]},
                    {"id": "purpose-agreement", "title": "Purpose and Agreement", "steps": [
                        {"say": "Carse begins without warm-up stories by separating all play into two distinct kinds based on purpose rather than length or stakes."},
                        {"para_id": ch1_pids[0], "quote": "A finite game is played for the purpose of winning, an infinite game for the purpose of continuing the play.", "plain": "Said another way: finite games are played to win, and infinite games are played to keep the play alive."},
                        {"say": "For any finite contest to actually end, Carse notes that only one condition settles the result."},
                        {"para_id": ch1_pids[1], "quote": "We know that someone has won the game when all the players have agreed who among them is the winner. No other condition than the agreement of the players is absolutely required in determining who has won the game.", "plain": "Said another way: a winner exists solely because all the players agree on who won."},
                    ]},
                    {"id": "freedom-boundaries", "title": "Freedom and Boundaries", "steps": [
                        {"say": "Both forms of play share one absolute prerequisite: genuine voluntary entry."},
                        {"para_id": ch1_pids[2], "quote": "It is an invariable principle of all play, finite and infinite, that whoever plays, plays freely. Whoever must play, cannot play.", "plain": "Said another way: play is always freely chosen, and coercion destroys play."},
                        {"say": "That freedom shows up directly in how each player treats rules and limits."},
                        {"para_id": ch1_pids[3], "quote": "The rules of an infinite game are changed to prevent anyone from winning the game and to bring as many persons as possible into the play. Finite players play within boundaries; infinite players play with boundaries.", "plain": "Said another way: finite players stay inside fixed edges, while infinite players reshape edges so play keeps going."},
                    ]},
                    {"id": "recap", "title": "Chapter Recap", "steps": [
                        {"say": "Bottom line: purpose separates finite from infinite play, agreement settles finite winners, freedom makes all play possible, and infinite players reshape rules to keep everyone in the game."},
                    ]},
                ],
            }
        txt = "```json\n%s\n```" % json.dumps(ans)
        return {"text": txt, "message": {"role": "assistant", "content": txt}, "done": "end_turn", "s": 0.5}

    def drive_cn(gen):
        try:
            q = next(gen)
            while True: q = gen.send(fake_cn_ask(q))
        except StopIteration as e:
            return e.value

    cn_ov = drive_cn(job.compile_cliffnotes_overview(bp_cn))
    assert cn_ov is not None and cn_ov["order"] == 0 and cn_ov["style"] == "cliffnotes", cn_ov
    cn_ch = drive_cn(job.compile_cliffnotes_unit(bp_cn, 0))
    assert cn_ch is not None and cn_ch["style"] == "cliffnotes" and cn_ch["made"]["pipeline"] == "cliffnotes-v1", cn_ch
    assert len(cn_ch["takeaways"]) == 3 and len(cn_ch["terms"]) == 1
    print("  ok: AI-hook cliché ban + CliffNotes 60/40 compiler (00 overview + chapter)")


if __name__ == "__main__":
    print("bookmaker-test.py:")
    b, i = test_stage0_index_and_quote_safety()
    test_stage2_blueprint_checks(i)
    test_end_to_end_compiler_and_surgical_repair(b, i)
    test_ai_hook_ban_and_cliffnotes(b, i)
    test_real_epub_if_present()
    test_fsrs_and_ask_helpers()
    test_tier2_learner_model_and_dag()
    test_tier3_worked_examples_and_scenes()
    print("ALL PASSED")
