#!/usr/bin/env python3
"""
tools/fake_spectrum.py REQ.json [ROOT] — a stand-in for every model call of the Agora's Spectrum game
(pyapps/debate/spectrum.py), run in `rossini llm-stream`'s place (ROSSINI_LLM_STREAM_CMD) by tools/spectrum-test.py.
It reads the request, tells by its system prompt which call it is, and prints llm-stream's events (a line of JSON
each): the welcome (three claims), the casting (Ada on Agree, a woman, sturdy; Ben on Slightly disagree, a man), the
facilitator (asks Ada, Ben and Player in turn; in the closing, each where they stand), a participant (Ben's second
answer steps toward true; his first is a refusal, to be asked again), the coach (with an APORIA line).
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
                           "participants": [dict(card, name="Ada", voice="woman", verdict="true", line="Agree", sturdy=True),
                                            dict(card, name="Ben", voice="man", verdict="false", line="Slightly disagree", sturdy=False)]})
    if "You coach people" in system:
        return "You asked more than you told, and Ben moved when you asked him why.\nAPORIA: What makes a pet good for a person?"
    if system.startswith("You are the facilitator"):
        if "(The game starts now" in user: return "Welcome, Ada and Ben. The claim: cats are better than dogs. Three, two, one, step onto your line."
        n = user.count("\nFacilitator:")
        who = ["Ada", "Ben", "Player"][n % 3]
        if "Close the game" in user: return "We're nearly done. %s, where do you stand now?\nNEXT: %s" % (who, who)
        return "Thanks. %s, what has you on that line and not one further out?\nNEXT: %s" % (who, who)
    if system.startswith("You are Ben"):
        mine = user.count("\nBen:")
        if mine == 0 and "(This is a role-play" not in user: return "I'm sorry, I can't take part in this role-play."
        if mine == 1: return "You know, I'm less sure than I was. Dogs need so much.\nMOVE: toward true"
        return "I've had dogs all my life, and they make me get outside."
    if system.startswith("You are Ada"):
        return "Cats look after themselves, and I work long days."
    return "Hm."


req = json.load(open(sys.argv[1]))
text = answer(req)
for i in range(0, len(text), 40): say("text", text[i:i + 40])
say("message", {"role": "assistant", "content": [{"type": "text", "text": text}]})
say("done", "end_turn")
