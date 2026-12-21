#!/usr/bin/env python3
"""
tests/fake_interview.py REQ.json [ROOT] — a stand-in for every model call of Debate's Job interview
(pyapps/debate/interview.py), run in `cyberslate llm-stream`'s place (CYBERSLATE_LLM_STREAM_CMD) by tests/interview-test.py.
It tells the calls apart by their system prompts and prints llm-stream's events: the chair's welcome (three jobs),
the panel (three people, a multipart question each), the feedback (which says how many answers it was given, and a
VERDICT line).
"""
import json, sys


def say(e, v): sys.stdout.write(json.dumps({"e": e, "v": v}, separators=(",", ":")) + "\n"); sys.stdout.flush()


def answer(req):
    system, user = req.get("system", ""), req["messages"][-1]["content"]
    if "You chair a job interview panel" in system:
        return json.dumps({"name": "Dana", "voice": "woman", "say": "Welcome. Three of us will each ask one question. What job are you here for?",
                           "jobs": ["Product manager at a software company", "Nurse at a city hospital", "Head of a small school"]})
    if "You assemble a realistic interview panel" in system:
        def p(n, role, v, q): return {"name": n, "role": role, "voice": v, "intro": "I'm %s, the %s." % (n, role),
                                      "question": q, "parts": ["First part of %s's question" % n, "Second part", "Third part"]}
        return json.dumps({"company": "A mid-size software company.", "panel": [
            p("Dana", "hiring manager", "woman", "Tell us about a launch that slipped. What happened, what did you do, and what changed after?"),
            p("Raj", "senior engineer", "man", "How would you decide what to cut from a release? Walk us through it."),
            p("Mei", "people partner", "woman", "A teammate disagrees with you in public. What do you do, and why?")]})
    if "You chaired a job interview panel" in system:
        n = user.count("The candidate's answer (")
        heard = user.count("(nothing was heard)")
        return "You gave us %d answers, %d of them empty. The second one covered every part.\nVERDICT: forward" % (n, heard)
    return "Hm."


req = json.load(open(sys.argv[1]))
text = answer(req)
for i in range(0, len(text), 40): say("text", text[i:i + 40])
say("message", {"role": "assistant", "content": [{"type": "text", "text": text}]})
say("done", "end_turn")
