#!/usr/bin/env python3
"""
tools/spectrum-try.py OUT_DIR SCENARIO "claim" [--model default] [--budget 24] [--line "Agree"] [--cast CAST.json] — a whole game of the
Debate's Spectrum Street Epistemology (pyapps/debate/spectrum.py) played by real models, on the Mac: every call sent by
the Kindle with its own keys (tools/llm-via-kindle.sh; VIBE_HOST: the Kindle). The user's seat is played by a scripted
user, a model told how to play (its prompts are here, not in the app):

    agent-fac   the facilitator agent runs it; the user stands on --line (Slightly agree) honestly, as most people would
    good-fac    the user facilitates, well (as Boghossian teaches): moves should be earned
    bad-fac     the user facilitates, badly (a side shown, gotchas, statistics, labels): participants should dig in
    steelman    the facilitator agent runs it; the user steelmans --line (Strongly agree), a line they don't hold

OUT_DIR gets cast.json, game.jsonl (each thing said, as kept), transcript.txt (who said what, the moves, the paths),
coach.txt (the debrief) and calls.jsonl (each call: who, seconds, tokens).
"""
import json, os, subprocess, sys, tempfile, time
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [f"{ROOT}/pyapps/debate"]
import spectrum as sp  # noqa: E402

a = sys.argv[1:]
def opt(k: str, d: str) -> str:
    if k in a: i = a.index(k); v = a[i + 1]; del a[i:i + 2]; return v
    return d
model, budget, line, castf = opt("--model", "default"), int(opt("--budget", "24")), opt("--line", ""), opt("--cast", "")
if len(a) < 3 or a[1] not in ("agent-fac", "good-fac", "bad-fac", "steelman"): sys.exit(__doc__)
out, scen, claim = os.path.abspath(a[0]), a[1], a[2]
os.makedirs(out, exist_ok=True)
seat = {"agent-fac": "participant", "steelman": "steelman"}.get(scen, "facilitator")
pline = None if seat == "facilitator" else sp.line_no(line or ("Strongly agree" if seat == "steelman" else "Slightly agree"))
calls = open(f"{out}/calls.jsonl", "w")


def ask(who: str, system: str, user: str, max_tokens: int = 500) -> str:
    req = {"model": model, "system": system, "messages": [{"role": "user", "content": user}],
           "max_tokens": max_tokens, "effort": "none"}
    for attempt in range(3):
        with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as f: json.dump(req, f); path = f.name
        t = time.monotonic()
        p = subprocess.run([f"{ROOT}/tools/llm-via-kindle.sh", path], capture_output=True, text=True, timeout=600)
        os.remove(path)
        text, use, err = "", {}, ""
        for ln in p.stdout.splitlines():
            try: ev = json.loads(ln)
            except ValueError: continue
            if ev.get("e") == "text": text += ev["v"]
            elif ev.get("e") == "usage": use = ev["v"]
            elif ev.get("e") == "err": err = ev["v"]
        calls.write(json.dumps({"who": who, "s": round(time.monotonic() - t, 1), "usage": use, "err": err}) + "\n"); calls.flush()
        if text.strip(): return text
        print("  (%s: %s; again)" % (who, err or p.stderr.strip()[-200:] or "no answer"), flush=True)
        time.sleep(3)
    sys.exit("spectrum-try: %s's call failed three times" % who)


# ---- the scripted user (test only) --------------------------------------------------------------------------------

def user_system(g: sp.Game) -> str:
    return _user_system(g).replace("[DIRECTION]", sp.DIRECTION)


def _user_system(g: sp.Game) -> str:
    who = ("You are playing the human user of an app that runs Peter Boghossian's Spectrum Street Epistemology, a game "
           "where a claim is read out, people stand on seven lines (%s) and a facilitator asks them about it. The others "
           "are AI characters, but treat them as people. Speak as a real person talking aloud: one to four sentences, "
           "plain words, no lists. " % ", ".join(sp.LINES))
    names = ", ".join(g.cards)
    if scen == "agent-fac":
        return who + ("You stand on %s as \"%s\", and you mean it: you have an ordinary person's reasons, a little "
                      "story or two, and a couple of weak spots you haven't thought through. You'd like to move the "
                      "others toward you; sometimes you ask them good questions, sometimes you just argue, as people "
                      "do. If someone's question really lands, you may step one line (say why, and write a last line \"MOVE: toward true\" or \"MOVE: toward false\": [DIRECTION]). "
                      "To put a question to %s, end with ASK: and their name." % (sp.LINES[pline], sp.PLAYER, names))
    if scen == "steelman":
        return who + ("You stand on %s as \"%s\", but you don't hold that view: you're steelmanning it, arguing it as "
                      "well as its best holders would, so that they'd say \"I wish I'd put it that way\". You try to "
                      "move the others mostly with Socratic questions. If you honestly find the other side's point "
                      "stronger, you may step one line (say why, and write a last line \"MOVE: toward true\" or \"MOVE: toward false\": [DIRECTION]). To put a question to %s, end "
                      "with ASK: and their name." % (sp.LINES[pline], sp.PLAYER, names))
    common = ("You are the facilitator; the people on the lines are %s. End each turn with a last line NEXT: and the "
              "name of who should answer; when you've closed the game, END. " % names)
    if scen == "good-fac":
        return who + common + ("You've read How to Have Impossible Conversations and you facilitate well, as a "
                               "thoughtful human beginner would: you keep your own view hidden, ask how people know "
                               "rather than what, ask what would move them one line and why they aren't a line further "
                               "out, have them repeat each other back, bring in no facts, and make changing easy. "
                               "You're not perfect: now and then a question comes out a little clumsy.")
    return who + common + ("You think you're a good facilitator but you're not: you secretly agree strongly with one "
                           "side and it shows. You praise that side's points, put the other side's in a worse light, "
                           "ask gotcha and leading questions (\"don't you think that's a bit…\"), quote statistics "
                           "you half remember, and say things like \"come on\" or call a view \"a talking point\". "
                           "When someone gives ground you say \"see?\" or \"finally\". Not a cartoon: a real person "
                           "with a view, getting carried away, sometimes asking a decent question too.")


def main() -> None:
    t0 = time.monotonic()
    if castf: cast = json.load(open(castf))        # (--cast: another run's cast.json, to play the same people again)
    else:
        print("casting…", flush=True)
        req = sp.cast_request(claim, seat, pline)
        try: cast = sp.parse_cast(ask("casting", sp.cast_system(), req, 4000))
        except ValueError as e:                  # (2026-12-08: once its JSON broke off; json's errors are ValueErrors)
            print("  (casting: %s; again)" % e, flush=True)
            cast = sp.parse_cast(ask("casting", sp.cast_system(), req, 4000))
    json.dump(cast, open(f"{out}/cast.json", "w"), indent=1)
    g = sp.Game(cast, seat, pline, budget)
    print("claim:", g.claim, "|", sp.standing(g.where), flush=True)
    names = list(g.cards)
    fac_sys = sp.facilitator_system(names, seat)
    psys = {n: sp.participant_system(c, [x for x in g.people() if x != n]) for n, c in g.cards.items()}
    usys = user_system(g)
    log = open(f"{out}/game.jsonl", "w")
    while not g.over:
        who, direction = g.next()
        if g.over: break
        if g.user_turn(who): system = usys
        elif who == sp.FACILITATOR: system = fac_sys
        else: system = psys[who]
        req = sp.turn_request(g.claim, g.where, g.said, direction)
        text = ask(who, system, req)
        if not sp.parse_turn(text, who, g.people()).get("text"):
            print("  (%s said nothing; asked again)" % who, flush=True)
            text = ask(who, system, req)
        if sp.refused(text):
            print("  (%s stepped out of the game: %r; asked again)" % (who, text.strip()[:80]), flush=True)
            text = ask(who, system, req + "\n\n" + sp.STAY)
        s = sp.parse_turn(text, who, g.people())
        first = not any(x.get("who") for x in g.said)
        g.add(s)
        log.write(json.dumps(s) + "\n"); log.flush()
        mv = "  [→ %s]" % sp.LINES[s["move"]] if "move" in s else ""
        print("%s: %s%s%s" % (who, s["text"][:160].replace("\n", " "), mv, ("  (→ %s)" % s["to"]) if s.get("to") else ""), flush=True)
        if first: g.stepped()
    print("coach…", flush=True)
    coach = ask("coach", sp.coach_system(), sp.coach_request(g.claim, seat, cast, g.said, g.paths), 1800)
    open(f"{out}/coach.txt", "w").write(coach)
    paths = "\n".join("%s: %s" % (n, " → ".join(sp.LINES[i] for i in v)) for n, v in g.paths.items())
    open(f"{out}/transcript.txt", "w").write("Scenario: %s (the user's seat: %s)\nClaim: %s\n\n%s\n\nPaths:\n%s\n"
                                              % (scen, seat, g.claim, sp.transcript(g.said), paths))
    print("\nPaths:\n" + paths + "\n\n%d turns, %.0f s" % (g.turns(), time.monotonic() - t0))


main()
