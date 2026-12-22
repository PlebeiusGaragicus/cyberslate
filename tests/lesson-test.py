#!/usr/bin/env python3
"""
tests/lesson-test.py — the Academy's lesson compiler (pyapps/academy/lessonmaker.py) with a scripted model: which
chapters are the book, the ratio's words shared out by weight and by a reader's pin, lessons cut at chapters, a
narration sent back for a name that is not in the book, a name outside the lesson's cast and a passed-over stretch
left unnamed, a variant spelling put right by code, a number's paragraph found for it, the finished artifact's
shape, and a second run that asks the model nothing. Then, on the Mac build (cyberslate-host), that lesson played by
presses of its words: its bottom lines and cast as lists, the bottom lines a tap away, a pause and its Continue, the end; and a raised
hand whose teacher (tests/fake_llm.py) is given the book's own paragraphs for the step and looks further with grep.
Run: python3 -I tests/lesson-test.py [BUILD_DIR/cyberslate-host]
"""
import json
import os
import re
import shutil
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [os.path.join(TOOLS, "..", "pyapps", "academy"), os.path.join(TOOLS, "..", "py")]

import bookmaker as bm     # noqa: E402
import booklook            # noqa: E402
import lessonmaker as lm   # noqa: E402
import talk                # noqa: E402

BOOK_MD = """# The Meeting

Author: Ana Reyes
Year: 2018

## 24

MEETINGS. This engraving ran as a banner across the top of the first page of the first chapter of an old atlas, and it shows the two leaders bowing to one another on the causeway while their attendants look on from both sides of the lake.

Courtesy of the John Carter Brown Library at Brown University.

## Timeline

1502

The emperor Montezuma takes the throne of Tenochtitlan and rules the Mexica empire from the island city in the lake for the next eighteen years of his life.

1519

The captain Cortés sails from Cuba against the orders of the governor and meets Montezuma on the causeway into Tenochtitlan in November of that year.

## Chapter 1: The Causeway

On the eighth of November 1519 the emperor Montezuma came out along the causeway to meet the captain Cortés. The emperor was carried under a canopy of green feathers, and the lords of Tenochtitlan walked before him sweeping the ground.

Speeches were made through two interpreters. Gifts changed hands: necklaces of gold from the emperor, a string of glass beads from the captain. The visitors were then lodged in a palace beside the great square.

Nothing in the earliest letters describes a surrender. Cortés wrote to his king that Moctezuma had given a long speech of welcome, and only a year later did the speech become, in the captain's telling, a handing over of the empire.

The governor of Cuba, Velázquez, had forbidden the voyage, and the captain needed a story that turned a mutiny into a conquest. A surrender freely given was that story.

## Chapter 2: The Price of Feathers

Here the argument stops for a long account of what feathers cost in the markets of the island city. A cloak of quetzal feathers was worth a hundred cotton mantles in one year and sixty in another.

The lists go on through cacao beans, obsidian blades, salt, and the wages of porters, with a table for each. A porter was paid in beans by the day, and the beans could be counterfeited with clay.

None of this bears on the meeting itself, though it shows how rich the city was, and how carefully its markets were watched by the judges who sat there every day.

The account then turns to the tribute lists, town by town, with the loads of maize, the bundles of mantles and the jars of honey that each province owed, and it ends with a comparison of two surviving copies that differ in their totals.

## Chapter 3: The Invention

The surrender was invented afterwards. Reyes argues that it was built in three stages: the captain's second letter, the histories written by his chaplain, and the paintings made for the kings of Spain two centuries on.

Each stage added what the last one lacked. The letter supplied the speech. The chaplain supplied a prophecy, that the emperor took the strangers for returning gods. The painters supplied the kneeling.

What the lords of Tenochtitlan remembered was different. In their accounts Montezuma received a guest, as a great lord receives an ambassador, and held him in the city where he could be watched.

So the meeting was a welcome and a trap at once, and the war that followed was not the breaking of a promise but the failure of a plan. That is the book's claim, and it rests on reading the earliest sources before the later ones.

## Notes

1. The second letter is cited from the edition of 1522, and all translations are the author's own unless another translator is named in the bibliography at the end.

2. For the prices of feathers see the market lists, which survive in a single copy that was made for the judges of the city in the middle of the century.
"""

ok: "list[bool]" = []
ROOT = os.path.dirname(TOOLS)
HOT_PAUSE, HOT_NEXT = 2, 4   # pyapps/academy/main.py: the lesson's ⏸ and ⏭, which have no words


def check(name: str, good: bool, detail: str = "") -> None:
    ok.append(bool(good))
    print(("ok   " if good else "FAIL ") + name + ((": " + detail) if detail and not good else ""))


def main() -> None:
    d = tempfile.mkdtemp()
    src = os.path.join(d, "the-meeting.md")
    with open(src, "w", encoding="utf-8") as f: f.write(BOOK_MD)
    book = bm.read_source(src)
    ix = bm.BookIndex(book)
    mat = lm.matter(ix)
    kinds = [mat[i] for i in sorted(mat)]
    check("the book is its chapters: a caption, the timeline and the notes are not", kinds == ["scrap", "card", "body", "body", "body", "back"], str(kinds))
    chunks = lm.body_chunks(ix, mat)
    c1, c2, c3 = [c["id"] for c in chunks]
    tl = lm.timeline(ix, mat)
    check("the book's own timeline is kept as dates", [t["when"] for t in tl] == ["1502", "1519"] and "Cortés" in tl[1]["what"], str(tl))
    check("a caption leads into the chapter after it", lm.scraps_before(ix, mat) == {chunks[0]["id"]: [ix.chunks[0]["id"]]}, str(lm.scraps_before(ix, mat)))
    est = lm.estimate(book, ix)
    check("the ratios are offered with their length before any model is asked", est[4]["words"] == 2 * est[8]["words"] and est[8]["lessons"] == 1, str(est))
    check("a book this short is not offered thirty minutes: its 1/8 is shorter", lm.QUICK not in est and list(est) == [8, 4], str(est))
    long_book = dict(book, chapters=[dict(c, text="\n\n".join([c["text"]] * 120)) for c in book["chapters"]])
    est_long = lm.estimate(long_book)
    check("a long book is offered thirty minutes first, then 1/8 and 1/4",
          list(est_long) == [0, 8, 4] and est_long[0]["lessons"] == 1 and 28 <= est_long[0]["minutes"] <= 31 and est_long[8]["minutes"] > 40, str(est_long))
    check("the sizes have names", [lm.size_label(r) for r in lm.SIZES] == ["30 min", "1/8", "1/4"] and lm.size_of("0") == 0 and lm.size_of(None) == 8 and lm.size_of(3) == 8)

    P = {c["id"]: c["para_ids"] for c in chunks}
    secs = [{"chunk": c1, "weight": 5, "why": "The meeting is what the book is about.", "skip": ""},
            {"chunk": c2, "weight": 0, "why": "A digression on prices.", "skip": "A long account of what feathers and cacao cost in the city's markets."},
            {"chunk": c3, "weight": 4, "why": "The book's claim is made here.", "skip": ""}]
    n = {c["id"]: c["words"] for c in chunks}
    a = lm.allocate(chunks, secs, 4)
    check("the ratio's words go by weight, a passed-over chapter gets a mention",
          a[c2] <= lm.MENTION_WORDS and a[c1] > a[c3] > a[c2] and abs(sum(a.values()) - sum(n.values()) / 4.0) < 25, str(a))
    check("no chapter gets more than half its source", all(a[c] <= n[c] // 2 + 1 for c in a), str((a, n)))
    big = [dict(c, words=c["words"] * 60) for c in chunks]
    a_big = lm.allocate(big, secs, 4)
    up = lm.allocate(big, secs, 4, {str(chunks[1]["chapter"]): 1})
    down = lm.allocate(big, secs, 4, {str(chunks[0]["chapter"]): -1})
    check("a reader's pin moves the words, with no model asked", up[c2] > 3 * a_big[c2] and down[c1] < a_big[c1] and down[c3] > a_big[c3], str((a_big, up, down)))
    check("what is passed over: a low weight, unless the reader pins it up", lm.passed_over(chunks, secs) == [c2] and lm.passed_over(chunks, secs, {str(chunks[1]["chapter"]): 1}) == [])
    # the thirty-minute size: a long book of thirty stretches, a third of them heavy
    many = [{"id": "x%d" % k, "words": 3000, "chapter": k + 1} for k in range(30)]
    msecs = [{"chunk": c["id"], "weight": (5, 3, 2, 4, 1, 3)[k % 6], "why": "", "skip": ""} for k, c in enumerate(many)]
    qp = lm.passed_over(many, msecs, None, lm.QUICK)
    told = [c["id"] for c in many if c["id"] not in qp]
    qa = lm.allocate(many, msecs, lm.QUICK, None, qp)
    wt = {s["chunk"]: s["weight"] for s in msecs}
    check("thirty minutes tells only the heaviest stretches, each with enough words to be told",
          len(told) == 14 and min(wt[c] for c in told) >= 3 and all(wt[c] >= 4 for c in told[:1]) and sum(1 for c in told if wt[c] >= 4) == 10
          and min(qa[c] for c in told) >= 150 and sum(qa[c] for c in told) / len(told) >= 300 and all(qa[c] <= lm.MENTION_WORDS for c in qp)
          and abs(sum(qa.values()) - lm.QUICK_WORDS) < 60, str((told, sorted(qa[c] for c in told), sum(qa.values()))))
    pinned = lm.passed_over(many, msecs, {"5": 1, "1": -1}, lm.QUICK)
    check("a pin holds at thirty minutes too: up is told, down is passed over", "x4" not in pinned and "x0" in pinned and "x4" in qp and "x0" not in qp, str(pinned))
    check("the other sizes pass over what they did", lm.passed_over(many, msecs) == [c["id"] for c in many if wt[c["id"]] <= 1])
    cuts = lm.cut_lessons(ix, big, a_big)
    check("lessons are cut at chapters", cuts == [[c1, c2], [c3]] or cuts == [[c1], [c2, c3]], str(cuts))

    W = lm.Words(ix)
    frm = [P[c1][1]]
    f = lm.ground("In 1519 the emperor met the captain, and Columbus watched.", frm, P[c1], W, set(), "step")
    check("a number's paragraph is found for it; a name that is nowhere in the book is a fault",
          P[c1][0] in frm and len(f) == 1 and "Columbus" in f[0], str((frm, f)))

    # ---- the whole pipeline, with a scripted model ----
    calls: "list[str]" = []
    store: "dict[str, object]" = {}
    tries: "dict[str, int]" = {}

    def card(cid: str, summary: str, names: list) -> dict:
        ps = P[cid]
        first = ix.paras[ps[0]]["text"].split(". ")[0].rstrip(".") + "."
        return {"chunk_id": cid, "summary": summary,
                "concepts": [{"term": "surrender", "definition": "a handing over of the empire", "para_id": ps[0]}],
                "claims": [{"claim": summary, "para_id": ps[0]}, {"claim": "A second claim.", "para_id": ps[-1]}],
                "examples": [], "quotes": [{"para_id": ps[0], "text": first, "why": "opens the chapter"}],
                "misconceptions": [{"wrong_idea": "The emperor surrendered at once.", "correction": "The earliest letters describe a welcome.", "para_id": ps[0]}],
                "names": names, "dates": [{"when": "1519", "what": "the meeting", "para_id": ps[0]}]}

    lines = [{"text": "Montezuma welcomed Cortés into Tenochtitlan as a guest in 1519.", "stance": "reports", "from": [P[c1][0]]},
             {"text": "Reyes argues that the surrender was invented afterwards, in three stages.", "stance": "argues", "from": [P[c3][0]]},
             {"text": "The lords of the city remembered a welcome that was also a trap.", "stance": "reports", "from": [P[c3][2]]}]
    good_parts = [
        {"id": "the-causeway", "title": "The causeway", "line": 1, "steps": [
            {"say": "This is the first point: what the meeting was. On the eighth of November 1519 Montezuma came out along the causeway under a canopy of green feathers to meet Cortés. Speeches were made through two interpreters, gifts changed hands, and the visitors were lodged in a palace.", "from": [P[c1][1]]},
            {"para_id": P[c1][2], "quote": "Nothing in the earliest letters describes a surrender.", "plain": "Said another way: the first letters do not say the emperor gave up.", "why": "better"},
            {"say": "The governor of Cuba had forbidden the voyage, so the captain needed a story that turned a mutiny into a conquest.", "from": [P[c1][3]]},
            {"say": "Reyes now stops for a long account of what feathers and cacao cost in the city's markets. What matters of it for us is only how rich the city was.", "over": [c2], "from": []},
        ]},
        {"id": "the-invention", "title": "The invention", "line": 2, "steps": [
            {"say": "This is the second point. Reyes argues that the surrender was built in three stages: the second letter of Cortés, the histories of his chaplain, and the paintings made two centuries on. What the lords of Tenochtitlan remembered was different: Montezuma received a guest and held him where he could be watched.", "from": [P[c3][0], P[c3][2]]},
        ]},
    ]

    again_prompt: "list[str]" = []
    pauses_ans: dict = {}
    quick_run = {"on": False}
    asked: "dict[str, str]" = {}

    def answer(q: bm.Ask) -> bm.Answer:
        nonlocal pauses_ans
        label = q["label"]
        calls.append(label)
        tries[label] = tries.get(label, 0) + (0 if len(q["messages"]) > 1 else 1)
        if quick_run["on"]: asked[label] = q["messages"][0]["content"]
        if label == "card " + c1:
            ans = card(c1, "Montezuma welcomed Cortés on the causeway in 1519, and the earliest letters describe no surrender.", [
                {"name": "Montezuma", "kind": "person", "role": "emperor of the Mexica", "para_id": P[c1][0]},
                {"name": "Moctezuma", "kind": "person", "role": "the emperor", "para_id": P[c1][2]},
                {"name": "Cortés", "kind": "person", "role": "the Spanish captain", "para_id": P[c1][0]},
                {"name": "Velázquez", "kind": "person", "role": "governor of Cuba", "para_id": P[c1][3]},
                {"name": "Tenochtitlan", "kind": "place", "role": "the island capital", "para_id": P[c1][0]},
                {"name": "Atlantis", "kind": "place", "role": "not in the book", "para_id": P[c1][0]}])
        elif label == "card " + c2:
            ans = card(c2, "A long account of what feathers, cacao and labour cost in the markets of the city.", [])
        elif label == "card " + c3:
            ans = card(c3, "Reyes argues the surrender was invented afterwards in three stages.", [
                {"name": "Reyes", "kind": "person", "role": "the author", "para_id": P[c3][0]}])
        elif label == "cast":
            ans = {"cast": [
                {"name": "Moctezuma", "variants": ["Montezuma"], "kind": "person", "role": "the emperor of the Mexica"},
                {"name": "Cortés", "variants": [], "kind": "person", "role": "the Spanish captain"},
                {"name": "Velázquez", "variants": [], "kind": "person", "role": "the governor of Cuba"},
                {"name": "Tenochtitlan", "variants": [], "kind": "place", "role": "the island capital of the empire"}]}
        elif label == "plan":
            ans = {"kind": "history", "abstract": "Reyes retells the meeting of Montezuma and Cortés and argues that the famous surrender was invented later.",
                   "bottom_lines": lines, "sections": secs}
        elif label == "lesson 01 brief":
            ans = {"title": "Lesson 1: A welcome, not a surrender", "question": "What happened on the causeway, and who made it a surrender?",
                   "opens": "This is the only lesson of Ana Reyes's The Meeting, and it runs through the whole book.",
                   "bottom_lines": lines, "cast": ["Montezuma", "Cortés", "Tenochtitlan"]}
        elif label == "lesson 01 narration 1 of 2":
            ans = {"parts": [good_parts[0]]}
        elif label == "lesson 01 narration 2 of 2":
            ans = {"parts": [good_parts[1]]}
        elif label == "lesson 01 audit 1, stretch 1 of 2":
            ans = {"issues": []}
        elif label == "lesson 01 audit 1, stretch 2 of 2":
            ans = {"issues": [{"where": "s2-the-invention", "what": "say", "problem": "Says two centuries on without saying for whom.", "fix": "Say the paintings were made for the kings of Spain."}]}
        elif label.startswith("lesson 01 narration"):
            if len(q["messages"]) == 1:   # (the first try: three things for the check to send back, two for it to mend)
                bad = json.loads(json.dumps(good_parts))
                bad[0]["steps"][0]["say"] = bad[0]["steps"][0]["say"].replace("Montezuma came", "Moctezuma came") + " The admiral Columbus would have approved."
                bad[0]["steps"][0]["from"] = [P[c1][1]]
                bad[0]["steps"][2]["say"] = "Velázquez had forbidden the voyage, so the captain needed a story that turned a mutiny into a conquest."
                del bad[0]["steps"][3]
                ans = {"parts": bad}
            else:
                ans = {"parts": good_parts}
        elif label == "lesson 01 pauses":
            ans = pauses_ans = {"pauses": [
                {"after": "s1-the-causeway", "kind": "check", "line": 1, "think": "What do the earliest letters say happened on the causeway?",
                 "answer": "They describe a welcome with speeches and gifts. None of them describes a surrender.",
                 "look_for": "A welcome, speeches, gifts; no surrender in the earliest letters.", "misconceptions": ["The emperor gave up his empire at once."],
                 "hint": "Think of what changed hands that day."},
                {"after": "s1-the-invention", "kind": "apply", "line": 2, "think": "Where have you seen a story improved by each person who retold it?",
                 "answer": "Any example where each telling adds what the last lacked, as the letter, the chaplain and the painters did.",
                 "look_for": "An example with stages, each adding something.", "misconceptions": [], "hint": "The surrender was built in three stages."}],
                "socrates": [{"ask": "%d. Explain how the surrender came to be." % k, "parts": ["s1-the-invention"], "line": 2,
                              "look_for": "Three stages.", "misconceptions": []} for k in range(1, 5)],
                "retrieval": [{"line": k, "part": "s1-the-causeway", "prompt": "Recall point %d." % k, "answer": lines[k - 1]["text"]} for k in (1, 2, 3)]}
        elif label == "lesson 01 audit 1":
            ans = {"issues": [   # (as a real editor answers: more than the id in `where`, and a pause among the parts)
                {"where": "s1-the-invention, flow 1 (%s)" % P[c3][0], "problem": "Says two centuries on without saying for whom.", "fix": "Say the paintings were made for the kings of Spain."},
                {"where": "s1-the-causeway, check hint", "problem": "The hint gives the answer away.", "fix": "Point at the day, not at the gifts."}]}
        elif label == "lesson 01 pauses again":
            again_prompt.append(q["messages"][0]["content"])
            ans = json.loads(json.dumps(pauses_ans))
            ans["pauses"][0]["hint"] = "Think of the day on the causeway."
        elif label.startswith("lesson 01 patch"):
            ans = {"steps": [{"say": "This is the second point. Reyes argues that the surrender was built in three stages: the second letter of Cortés, the histories of his chaplain, and the paintings made for the kings of Spain two centuries on. What the lords of Tenochtitlan remembered was different: Montezuma received a guest and held him where he could be watched.", "from": [P[c3][0]]}]}
        elif label == "book overview":
            ans = {"question": "What happened when Montezuma met Cortés, and who turned it into a surrender?",
                   "about": " ".join(["This short course is on The Meeting, by Ana Reyes, published in 2018. It is a history, and it does one thing: it goes back to the day in November 1519 when the emperor of the Mexica met a Spanish captain on the causeway into his city, and asks what the people who were there said about it before the story hardened. Reyes reads the earliest letters first and the famous later accounts second, and that order is the whole method of the book."] * 2)[:900],
                   "roadmap": "The course is a single sitting. Most of it goes to two chapters: the meeting itself, and the chapter where Reyes shows the surrender being built afterwards, stage by stage. A middle chapter on what feathers and cacao cost in the city's markets is passed over in a sentence, because nothing in it bears on the meeting. You will hear the bottom lines first, then the book in the author's own order, and then the bottom lines again."}
        else:
            raise AssertionError("an unexpected request: %s" % label)
        txt = "```json\n%s\n```" % json.dumps(ans, ensure_ascii=False)
        return {"text": txt, "message": {"role": "assistant", "content": txt}, "done": "end_turn", "s": 0.1, "usage": {"in": 1, "out": 1}}

    def drive(gen):
        try:
            q = next(gen)
            while True: q = gen.send(answer(q))
        except StopIteration as e:
            return e.value

    notes: "list[str]" = []

    def job(**kw):
        return lm.LessonJob(book, ix, ratio=4, rounds=2, reviews=1, note=notes.append, load=store.get, save=store.__setitem__, model="test", **kw)

    j = job()
    check("only the body is read for cards", j.card_chunks() == [c1, c2, c3])
    cards = [drive(j.extract_chunk(c)) for c in j.card_chunks()]
    check("a card's names are kept", all(c is not None for c in cards) and len(cards[0]["names"]) == 6, str(notes[-4:]))
    cast = drive(j.cast(cards))
    by = {e["name"]: e for e in cast or []}
    check("the cast has one spelling, the book's commonest", "Montezuma" in by and by["Montezuma"]["variants"] == ["Moctezuma"] and "Atlantis" not in by, str(cast))
    check("each name knows where it first appears", by["Montezuma"]["first"] == P[c1][0] and by["Velázquez"]["first"] == P[c1][3], str(cast))
    plan = drive(j.plan(cards, cast))
    check("the plan is one lesson of about a quarter of the book",
          plan is not None and plan["style"] == "lesson" and len(plan["units"]) == 1 and plan["kind"] == "history"
          and store.get("blueprint") is plan and len(plan["chapters"]) == 3 and plan["chapters"][1]["skip"].startswith("A long account"), str(notes[-6:]))
    ov = drive(j.compile_overview(plan, cast))
    check("unit 00 has the book's bottom lines, its cast, where the time goes and the timeline",
          ov is not None and ov["order"] == 0 and ov["kind"] == "overview" and [p["id"] for p in ov["parts"]] == ["about-this-book", "bottom-line", "cast", "roadmap"]
          and len(ov["plan"]["chapters"]) == 3 and len(ov["timeline"]) == 2 and ov["parts"][1]["flow"][0]["points"][1]["stance"] == "argues", str(notes[-6:]))
    art = drive(j.compile_lesson(plan, 0, cards, cast))
    check("the lesson compiles", art is not None, "\n".join(notes[-14:]))
    if art is None:
        sys.exit(1)
    sent = [m for m in notes if "narration" in m or m.startswith("    ")]
    check("the first narration is sent back for the three faults", any("Columbus" in m for m in sent) and any("Velázquez" in m and "governor of Cuba" in m for m in sent)
          and any("passed-over" in m for m in sent) and tries.get("lesson 01 narration 1 of 1") == 1, "\n".join(sent))
    ids = [p["id"] for p in art["parts"]]
    check("a lesson plays: bottom line, cast, the body, the bottom line again", ids == ["bottom-line", "cast", "s1-the-causeway", "s1-the-invention", "recap"], str(ids))
    bl = art["parts"][0]["flow"][0]
    check("the bottom lines are a step of points, said as sentences", len(bl["points"]) == 3 and bl["say"].startswith("This is the only lesson") and bl["points"][0]["from"] == [P[c1][0]]
          and art["parts"][-1]["flow"][0]["ask"] == "What were the bottom lines?")
    cs = art["parts"][1]["flow"][0]
    check("the cast is who is new, each with a role", [r["name"] for r in cs["cast"]] == ["Montezuma", "Cortés", "Tenochtitlan"] and "Three names to hold on to." in cs["say"]
          and "Montezuma, the emperor of the Mexica." in cs["say"], str(cs))
    body = art["parts"][2]["flow"]
    check("every narrated step records its paragraphs, a number's included", body[0]["from"] == [P[c1][0], P[c1][1]] and body[2]["from"] == [P[c1][3]], str([s.get("from") for s in body]))
    check("a passed-over stretch is named, with where it is", body[3]["over"]["from"] == P[c2][0] and body[3]["over"]["to"] == P[c2][-1] and body[3]["over"]["title"].startswith("Chapter 2"), str(body[3]))
    check("a quotation keeps its reason and its paragraph", body[1]["quote"].startswith("Nothing in the earliest letters") and body[1]["why"] == "better" and body[1]["para_id"] == P[c1][2])
    check("a pause follows its part, with the answer to say", body[-1]["kind"] == "check" and body[-1]["answer"].startswith("They describe a welcome") and body[-1]["objective"] == "b1")
    check("the audit's fix is in, though the editor wrote more than the part's id", "for the kings of Spain" in art["parts"][3]["flow"][0]["say"])
    check("a pause the editor faulted is written again, told what was wrong", again_prompt and "The hint gives the answer away" in again_prompt[0]
          and body[-1]["hint"] == "Think of the day on the causeway.", str(body[-1]))
    check("the bottom lines are the lesson's objectives, and the oral exam's", [o["id"] for o in art["objectives"]] == ["b1", "b2", "b3"] and len(art["socrates"]) == 4
          and art["socrates"][0]["objective"] == "b2" and not art["socrates"][0]["ask"].startswith("1."))
    check("the artifact says what it is", art["style"] == "lesson" and art["ratio"] == 4 and art["made"]["pipeline"] == "lesson-v1" and art["made"]["paras"] == len(ix.para_order)
          and art["id"].startswith("the-meeting-l4-01-") and art["title"] == "A welcome, not a surrender" and art["reading_assignment"]["covers"].startswith("Chapter 1"), art["id"])
    rv = drive(j.compile_review(plan, cards, cast))
    check("the last unit is every lesson's bottom lines", rv is not None and rv["kind"] == "review" and rv["order"] == 2 and len(rv["parts"]) == 1 and len(rv["parts"][0]["flow"][0]["points"]) == 3)

    before = len(calls)
    j2 = job()
    cards2 = [drive(j2.extract_chunk(c)) for c in j2.card_chunks()]
    cast2 = drive(j2.cast(cards2))
    plan2 = drive(j2.plan(cards2, cast2))
    art2 = drive(j2.compile_lesson(plan2, 0, cards2, cast2))
    check("a second run asks the model nothing", len(calls) == before and art2 is not None and art2["parts"] == art["parts"], str(calls[before:]))
    j3 = job(pins={str(chunks[1]["chapter"]): 1})
    plan3 = drive(j3.plan(cards2, cast2))
    check("a pin changes the plan without the model", len(calls) == before and plan3["passed"] == [] and plan2["passed"] == [c2] and plan3["units"][0]["sig"] != plan2["units"][0]["sig"]
          and plan3["chapters"][1]["pin"] == 1, str(plan3["alloc"]))

    # ---- the same book in thirty minutes: one lesson, heard straight through ----
    keep = (lm.QUICK_CHUNK_WORDS, lm.GROUP_SRC_MAX, lm.AUDIT_SRC_MAX)
    lm.QUICK_CHUNK_WORDS, lm.GROUP_SRC_MAX, lm.AUDIT_SRC_MAX = 20, max(n[c1], n[c3]) + 5, max(n[c1], n[c3]) + 5   # (a book this small: two stretches told, each its own narration and audit)
    quick_run["on"] = True
    before = len(calls)
    jq = lm.LessonJob(book, ix, ratio=lm.QUICK, rounds=2, reviews=1, note=notes.append, load=store.get, save=store.__setitem__, model="test")
    cardsq = [drive(jq.extract_chunk(c)) for c in jq.card_chunks()]
    castq = drive(jq.cast(cardsq))
    planq = drive(jq.plan(cardsq, castq))
    check("a second size reads nothing again: the cards, the cast and the weights are kept", calls[before:] == [], str(calls[before:]))
    check("thirty minutes is one lesson, the whole book, with no overview and no review",
          planq is not None and planq["ratio"] == 0 and len(planq["units"]) == 1 and planq["units"][0]["chunks"] == [c1, c2, c3]
          and planq["series"] == "The Meeting (30 min)" and not lm.has_overview(planq) and lm.has_overview(plan) and planq["passed"] == [c2]
          and planq["units"][0]["groups"] == [[c1, c2], [c3]] and any("plan: history, 30 min" in m for m in notes), str(planq and (planq["units"], planq["passed"])))
    artq = drive(jq.compile_lesson(planq, 0, cardsq, castq))
    check("the thirty-minute lesson compiles", artq is not None, "\n".join(notes[-14:]))
    if artq is None:
        sys.exit(1)
    flows = [st for p in artq["parts"] for st in p["flow"]]
    check("it says what it is", artq["ratio"] == 0 and artq["kind"] == "lesson" and artq["order"] == 1 and artq["id"].startswith("the-meeting-q30-01-")
          and artq["series"] == "The Meeting (30 min)" and artq["made"]["ratio"] == 0, artq["id"])
    check("it plays: bottom line, cast, the body, the bottom line again",
          [p["id"] for p in artq["parts"]] == ["bottom-line", "cast", "s1-the-causeway", "s2-the-invention", "recap"], str([p["id"] for p in artq["parts"]]))
    check("it is heard straight through: no pause, though the model wrote two", not any(st.get("think") for st in flows)
          and "\"pauses\": []" in asked["lesson 01 pauses"] and "heard straight through" in asked["lesson 01 pauses"])
    check("the questions for after it are kept", len(artq["socrates"]) == 4 and len(artq["retrieval"]) == 3)
    check("what it passes over is named", any(st.get("over", {}).get("from") == P[c2][0] for st in flows))
    check("its brief is told it is the whole book", "the whole book in one sitting" in asked["lesson 01 brief"] and "lesson 1 of 1" not in asked["lesson 01 brief"]
          and "The whole book in one sitting" in asked["lesson 01 narration 1 of 2"])
    a1, a2 = asked["lesson 01 audit 1, stretch 1 of 2"], asked["lesson 01 audit 1, stretch 2 of 2"]
    check("the audit reads it a stretch at a time, each with its own source",
          "This is stretch 1 of 2" in a1 and "s1-the-causeway" in a1 and "s2-the-invention" not in a1 and "sweeping the ground" in a1 and "The painters supplied" not in a1
          and "This is stretch 2 of 2" in a2 and "s2-the-invention" in a2 and "The painters supplied" in a2 and "sweeping the ground" not in a2)
    check("and its fix is in", "for the kings of Spain" in artq["parts"][3]["flow"][0]["say"] and "lesson 01 pauses again" not in calls[before:], str(calls[before:]))
    check("a lesson that fits is audited in one piece", lm.audit_slices(plan, 0, ix) == [[0]] and "This is stretch" not in lm.audit_prompt(art, ix, plan, 0))
    lm.QUICK_CHUNK_WORDS, lm.GROUP_SRC_MAX, lm.AUDIT_SRC_MAX = keep
    quick_run["on"] = False

    # ---- the teacher's book ----
    bt = booklook.BookText(src, art["made"]["paras"])
    bt._read(os.path.join(d, "index"))
    full = dict(art, steps=[dict(st, part=k, part_id=p["id"], part_title=p["title"]) for k, p in enumerate(art["parts"]) for st in p["flow"]])
    check("the book is read under the compiler's paragraph ids", bt.trusted and bt.text(P[c1][2]).startswith("Nothing in the earliest letters")
          and bt.pid_of(bt.where(P[c1][2])) == P[c1][2] and bt.pid_of("ch/03:3") == P[c1][2] and bt.pid_of("ch/99:1") == "")
    check("a step's paragraphs: what it condenses, and what it passes over", bt.step_pids(full["steps"][2]) == [P[c1][0], P[c1][1]]
          and bt.step_pids(full["steps"][5]) == P[c2], str(bt.step_pids(full["steps"][5])))
    other = booklook.BookText(src, 999); other._read(os.path.join(d, "index"))
    check("an artifact made from another text loses the paragraph ids, not the tools", not other.trusted and other.step_pids(full["steps"][2]) == [] and "counterfeited" in other.grep({"pattern": "counterfeited"}))
    with_book = talk.system_prompt(full, full["steps"][4], "ask", source=bt.render(bt.step_pids(full["steps"][5])), book=True)
    check("the teacher's prompt with the book: its words, the three labels, where the answer came from",
          "THE BOOK'S OWN WORDS" in with_book and "passed over a stretch" in with_book and "SOURCE:" in with_book and "Outside the book" in with_book
          and "up to 160 words" in with_book and "Reyes now stops" in with_book)
    check("without the book it says so", "not on this slate" in talk.system_prompt(full, full["steps"][2], "ask", book=False))
    graded = talk.system_prompt(full, full["steps"][6], "answer", rung=1)
    check("grading a pause is as it was: the lesson alone", "THE BOOK" not in graded and "DIAGNOSTIC MASTERY CHECK" in graded and "words that are in the lesson above" in graded)
    check("an answer's source line is read, and never shown or said",
          talk.source_of("It was a welcome.\nSOURCE: ch/03-chapter-1-the-causeway.md:3") == "ch/03-chapter-1-the-causeway.md:3"
          and talk.clean("It was a welcome.\nSOURCE: outside") == "It was a welcome." and talk.clean("It was.\nSOUR", streaming=True) == "It was.")

    host = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build", "cyberslate", "cyberslate-host")
    if os.path.exists(host): play(host, [ov, art, rv], src, P[c1], P[c2])
    else: print("(no Mac build at %s: the lesson is not played)" % host)
    print("ALL PASSED" if all(ok) else "%d FAILED" % ok.count(False))
    sys.exit(0 if all(ok) else 1)


def play(host: str, arts: "list[dict]", src: str, p1: "list[str]", p2: "list[str]") -> None:
    """The compiled lesson on the Mac build, by presses of its words (no voice there: each step waits for ⏭)."""
    sys.path.insert(0, TOOLS)
    import fake_llm
    from drive import Slate
    tmp = tempfile.mkdtemp()
    seed, sec = os.path.join(tmp, "seed"), os.path.join(tmp, "sec")
    shutil.copytree(os.path.join(ROOT, "tools", "shots-seed"), seed)
    os.makedirs(os.path.join(seed, "academy", "artifacts")); os.makedirs(os.path.join(seed, "academy", "imports")); os.makedirs(sec)
    open(os.path.join(seed, "academy", ".pyapp"), "w").close()
    for a in arts:
        with open(os.path.join(seed, "academy", "artifacts", a["id"] + ".json"), "w", encoding="utf-8") as f: json.dump(a, f, ensure_ascii=False)
    shutil.copy(src, os.path.join(seed, "academy", "imports", os.path.basename(src)))
    srv = fake_llm.start()
    la, lb = srv.env_lines()
    open(os.path.join(sec, "llm.env"), "w").write(la); open(os.path.join(sec, "claude.env"), "w").write(lb)
    s = Slate("academy", host=host, seed=seed, env=dict(CYBERSLATE_SECRETS=sec, CYBERSLATE_FAKE_IP="10.0.0.5",
                                                         ACADEMY_HEARD='use tool: grep {"pattern": "counterfeited"}'))
    art = arts[1]
    steps = [dict(st, part_id=p["id"]) for p in art["parts"] for st in p["flow"]]

    def nxt() -> None:
        """⏭: the next step (a step on more than one page, "1 / 2", turns its pages first)"""
        for at, of in (w.split(" / ") for w in s.seen().words() if re.fullmatch(r"\d+ / \d+", w)):
            for _ in range(int(of) - int(at)): s.press_id(HOT_NEXT)
        s.press_id(HOT_NEXT)

    def reach(k: int) -> None:
        """⏭ until step K is on (plain narration in a row is one block: a press goes past all of it)"""
        for _ in range(len(steps)):
            if s.logged("step %d (" % k): return
            nxt()

    try:
        s.press("Meeting")   # Home: the book's cover (its title is drawn a word a line)
        s.press("Listen")    # the series' engagement pill
        check("the engagement dial: Listen", s.logged("series: mode explore"))
        s.press("Pause and think")
        s.press(art["title"])   # the lesson's card
        s.press("Begin lesson")
        check("the lesson opens on its bottom lines", s.logged("step 0 (bottom-line):"), s.logtext()[-600:])
        nxt()
        check("then its cast", s.logged("step 1 (cast):"))
        nxt()
        check("then the body", s.logged("step 2 (s1-the-causeway):"))
        s.press("Bottom lines")
        check("the bottom lines are a tap away", s.logged("lesson: the bottom lines"))
        s.tap(512, 400)   # (anywhere: the card closes)
        # a raised hand: the teacher has the step's own paragraphs, and the book to look in
        s.hold(200, s.seen().hot(HOT_PAUSE)[1], secs=0.5, wait=4.0)   # the glyph (no words, no id): the dock's frame left of ⏸
        check("a raised hand opens the teacher", s.logged("step 2: a raised hand"))
        reqs = [r for r in srv.requests if "chat/completions" in r["path"]]
        sysm = [m for m in reqs[0]["body"]["messages"] if m["role"] == "system"][0]["content"] if reqs else ""
        check("the teacher is given the book's own words for what was just heard",
              "THE BOOK'S OWN WORDS" in sysm and "ch/03-chapter-1-the-causeway.md:2: Speeches were made through two interpreters" in sysm, sysm[-1500:])
        check("and the book's tools", reqs and sorted(t["function"]["name"] for t in reqs[0]["body"].get("tools", [])) == ["grep", "ls", "read", "search"])
        check("the teacher looked in the book", s.logged("talk: grep") and len(reqs) >= 2
              and "ch/04-chapter-2-the-price-of-feathers.md:2:" in json.dumps(reqs[-1]["body"]["messages"]), s.logtext()[-800:])
        s.back()
        for k in range(3, len(steps) - 1):
            if steps[k].get("think") and not steps[k].get("say"):
                reach(k)
                check("a pause comes after its part (step %d)" % k, s.logged("step %d (%s): a thinking pause" % (k, steps[k]["part_id"])))
                s.press("Continue")
        reach(len(steps) - 1)
        check("the lesson ends on its bottom lines again", s.logged("step %d (recap):" % (len(steps) - 1)), s.logtext()[-600:])
        nxt()
        check("and then the oral exam's questions", s.logged("the end: Socrates' questions"))
    finally:
        s.close(); srv.stop(); shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
