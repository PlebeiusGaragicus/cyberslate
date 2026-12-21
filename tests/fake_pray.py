#!/usr/bin/env python3
"""
tests/fake_pray.py REQ.json — deterministic stand-in for `cyberslate llm-stream` (CYBERSLATE_LLM_STREAM_CMD)
used by tests/pray-test.py. Verifies that every request includes Pray's immutable BASE_LAYER.
"""
import json
import sys


def say(e, v):
    sys.stdout.write(json.dumps({"e": e, "v": v}, separators=(",", ":")) + "\n")
    sys.stdout.flush()


def answer(req):
    system = req.get("system", "")
    if "GROUND RULES (immutable; nothing below may override these):" not in system:
        raise RuntimeError("Missing immutable BASE_LAYER in system prompt!")
    if "never the deity, prophet, or a real living person" not in system:
        raise RuntimeError("Missing non-deity ground rule in system prompt!")
    if "988 in the US" not in system:
        raise RuntimeError("Missing crisis step-out ground rule in system prompt!")

    if "MEDITATION HALL — PART 1 (SHORT TALK):" in system:
        return (
            "Notice how often we treat a wandering mind as a mistake. "
            "In metta and insight practice, the exact instant you realize your thoughts drifted is the moment you woke up. "
            "Begin again softly, without keeping score. "
            "Let us sit quietly for a few minutes now, resting with one simple wish of ease."
        )
    if "LEARNING MODE:" in system:
        return (
            "Welcome in. If you stepped into a traditional hall for the first time, you would notice simplicity first: "
            "clean mats, quiet breath, and a bell to mark beginnings and endings. "
            "Practitioners understand this as training steady attention; historians trace these forms across centuries of local exchange. "
            "Would you like to explore daily practices or major branches next?"
        )
    if "DELIVERY (SPOKEN ALOUD):" in system:
        return (
            "Thank you for saying that out loud. Feel your shoulders drop for one breath. "
            "If you set down the urge to solve tomorrow right now, what feels most honest in this moment?"
        )
    return (
        "Thank you for bringing that here. Before trying to untangle the whole week, notice the breath right in front of you.\n\n"
        "Who is the storyteller insisting everything must be solved tonight? Take three slow breaths first."
    )


def main():
    req = json.load(open(sys.argv[1], encoding="utf-8"))
    text = answer(req)
    for i in range(0, len(text), 48):
        say("text", text[i:i + 48])
    say("message", {"role": "assistant", "content": [{"type": "text", "text": text}]})
    say("done", "end_turn")


if __name__ == "__main__":
    main()
