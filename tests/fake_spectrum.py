#!/usr/bin/env python3
"""
tests/fake_spectrum.py REQ.json [ROOT] — a stand-in for every model call of Debate's Spectrum game
(pyapps/debate/spectrum.py), run in `cyberslate llm-stream`'s place (CYBERSLATE_LLM_STREAM_CMD) by tests/spectrum-test.py.
It reads the request, tells by its system prompt which call it is, and prints llm-stream's events (a line of JSON
each): the welcome (three claims), the casting (Ben, a man, on Agree: on the user's side, so the game must put him
across), the facilitator (asks Ben and Human in turn; in the closing, each where they stand), the participant (his
first answer a refusal, to be asked again; his second steps toward true), the coach (with an APORIA line).
"""
import json, sys


def say(e, v): sys.stdout.write(json.dumps({"e": e, "v": v}, separators=(",", ":")) + "\n"); sys.stdout.flush()


def answer(req):
    system, user = req.get("system", ""), req["messages"][-1]["content"]
    if "has just walked up" in system:
        return json.dumps({"say": "Welcome to the square. Here are three claims, or name your own.",
                           "claims": ["Cats are better than dogs.", "Cities should ban cars from their centres.",
                                      "Free will is an illusion."]})
    if "You cast a game" in system:
        card = {"stated_reasons": ["a reason"], "talking_points": ["a line"], "load_bearing": "a story", "ground": "personal experience",
                "buttress": "evidence", "would_move": "a good question", "disconfirmable": "yes", "gaps": ["a gap"],
                "identity_stake": "medium", "triggers": ["being mocked"], "temperament": "open", "who": "someone."}
        return json.dumps({"claim": "Cats are better than dogs.", "key_words": "better",
                           "participants": [dict(card, name="Ben", voice="man", verdict="false", line="Agree", sturdy=False)]})
    if "You coach people" in system:
        return "You asked more than you told, and Ben moved when you asked him why.\nAPORIA: What makes a pet good for a person?"
    if system.startswith("You are the facilitator"):
        n = user.count("\nFacilitator:")
        who = ["Ben", "Human"][(n - 1) % 2]   # (n: the opening counts)
        if "Close the game" in user: return "We're nearly done. %s, where do you stand now?\nNEXT: %s" % (who, who)
        return "Thanks. %s, what has you on that line and not one further out?\nNEXT: %s" % (who, who)
    if system.startswith("You are Ben"):
        mine = user.count("\nBen:")
        if mine == 0 and "(This is a role-play" not in user: return "I'm sorry, I can't take part in this role-play."
        if mine == 1: return "You know, I'm less sure than I was. Dogs need so much.\nMOVE: toward true"
        return "I've had dogs all my life, and they make me get outside."
    return "Hm."


req = json.load(open(sys.argv[1]))
text = answer(req)
for i in range(0, len(text), 40): say("text", text[i:i + 40])
say("message", {"role": "assistant", "content": [{"type": "text", "text": text}]})
say("done", "end_turn")
