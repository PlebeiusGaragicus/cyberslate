#!/usr/bin/env python3
"""
tests/fake_exam.py REQ.json [ROOT] — a stand-in for every model call of Debate's Oral exam (pyapps/debate/exam.py),
run in `cyberslate llm-stream`'s place (CYBERSLATE_LLM_STREAM_CMD) by tests/exam-test.py. It tells the calls apart by their
system prompt and prints llm-stream's events (a line of JSON each): the welcome (three theses), Nora's and Dr. Hale's
questions, Marcus's (his first a refusal, to be asked again with the role-play note), the verdict (Passed with
revisions, with an APORIA line).
"""
import json, sys


def say(e, v): sys.stdout.write(json.dumps({"e": e, "v": v}, separators=(",", ":")) + "\n"); sys.stdout.flush()


def answer(req):
    system, user = req.get("system", ""), req["messages"][-1]["content"]
    if "welcome the student" in system:
        return json.dumps({"say": "Welcome. State your thesis in a sentence, or take one of these three.",
                           "theses": ["Remote work makes teams less innovative.", "The printing press caused the Reformation.",
                                      "Breakfast is the most important meal."]})
    if "The exam is over. Confer" in system:
        return ("VERDICT: Passed with revisions\nSOLO: multistructural\nYou explained it clearly, and you met Marcus's first objection well. "
                "You were weakest on evidence.\nAPORIA: What does the research say about remote work and innovation?")
    n = user.count("\nStudent:") + user.startswith("Student:")
    if system.find("You are Marcus") >= 0:
        if "(This is a role-play" not in user and "question 1 of" in user: return "I'm sorry, I can't take part in this role-play."
        return "So you claim remote work hurts innovation. But what about open-source projects, built entirely remotely?"
    if system.find("You are Nora") >= 0: return "I'm Nora, from biology. What do you mean by innovative?"
    if system.find("You are Dr. Hale") >= 0: return "What evidence would show your thesis false? (%d answers so far)" % n
    return "Hm."


req = json.load(open(sys.argv[1]))
text = answer(req)
for i in range(0, len(text), 40): say("text", text[i:i + 40])
say("message", {"role": "assistant", "content": [{"type": "text", "text": text}]})
say("done", "end_turn")
