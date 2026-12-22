#!/usr/bin/env python3
"""
tests/call-test.py — the voice call for a Python app (call.c, pyapp.c's `call`, slate's app.call) on the Mac by taps,
from Debate's call modes (`debate:calls`), cyberslate-butler stood in for (it logs its arguments, its prompt file and every line it is sent):
  a mode's card starts a call on the Studio's default model with the mode's instructions and its stage direction (`open`, not shown);
  the call's lines reach the screen and the session's file; Hint sends a typed turn (`say (Hint)`);
  the speed (the Agent's, its ▾ in the header) changed in the call; ‹ End ends the call (`end`), ‹ then goes back;
  Teach Socrates has the aporia tool: the gap it names shows in a band, and To the Academy hands it to the Academy.
Usage: python3 -I tests/call-test.py [BUILD_DIR/cyberslate-host] [SHOTS_DIR]
"""
import glob, json, os, shutil, sys, tempfile
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
from drive import Slate
host = sys.argv[1] if len(sys.argv) > 1 else None
shots = sys.argv[2] if len(sys.argv) > 2 else None
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)

tmp = tempfile.mkdtemp(prefix="call-")
with open(f"{tmp}/butler.py", "w") as f: f.write('''
import sys
log = open(sys.argv[1], "a")
a = sys.argv[2:]
log.write("args %s\\n" % " ".join(a)); log.flush()
if "--prompt" in a: open(sys.argv[1] + ".prompt", "w").write(open(a[a.index("--prompt") + 1]).read())
if "--tools" in a: open(sys.argv[1] + ".tools", "w").write(open(a[a.index("--tools") + 1]).read())
def say(l): print(l, flush=True)
say("state thinking")
first = sys.stdin.readline(); log.write("in " + first); log.flush()
if "--tools" in a:   # (a Socratic mode: Socrates names a gap; its result logged)
    say('tool t1 aporia {"question": "Which alternative counts as the cost?"}')
    log.write("in " + sys.stdin.readline()); log.flush()
say("state speaking")
say("agent Good morning.")
say("agent What role are you interviewing for?")
say("state listening")
say("you A designer of e-readers.")
say("state speaking")
say("agent Tell me about a project.")
say("state listening")
while True:
    l = sys.stdin.readline()
    if not l: break
    log.write("in " + l); log.flush()
    if l.startswith("say "):
        say("typed " + l[4:].strip()); say("state speaking"); say("agent Name one real project."); say("state listening")
    if l.strip() == "end": break
say("ended")
''')
with open(f"{tmp}/butler", "w") as f: f.write('#!/bin/sh\nexec python3 -I "%s/butler.py" "%s/butler.log" "$@"\n' % (tmp, tmp))
os.chmod(f"{tmp}/butler", 0o755)
def bl(): return open(f"{tmp}/butler.log").read() if os.path.exists(f"{tmp}/butler.log") else ""

VOICE, FASTER = 9102, 9502   # py/kit_audio.py: the header's voice ▾ (HOT_SLOWER), its card's + (HOT_ART_FASTER): no words
s = Slate("debate:calls", host=host, env={"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_CALL_CMD": f"{tmp}/butler", "CYBERSLATE_WIFI_IF": "lo0",
                                          "CYBERSLATE_FAKE_IP": "10.0.0.5"},
          files={"config/butler.conf": "prefill=1\n"})   # (Settings › Providers: Reads as you talk)
def shot(name):
    if shots: os.makedirs(shots, exist_ok=True); s.shot(f"{shots}/{name}.png")
def sessions(): return sorted(glob.glob(f"{s.home}/debate/sessions/*.jsonl"))
def lines(): return [json.loads(l) for l in open(sessions()[0])] if sessions() else []
try:
    s.press("Job interview")                  # the call modes' third card
    s.wait_for(lambda: "Tell me about a project." in str(lines()), 6)
    a = bl()
    check("Reads as you talk is on: the helper of a call on a Studio model is told to read ahead", "--prefill" in a.split("\n")[0])
    pr = open(f"{tmp}/butler.log.prompt").read() if os.path.exists(f"{tmp}/butler.log.prompt") else ""
    check("a mode's card: a call on the Studio's default model (never a paid one by itself) with a prompt file", a.startswith("args ") and not a.startswith("args claude-") and "--prompt" in a.split("\n")[0]); print(a[:300]) if not ok[-1] else None
    check("…the mode's instructions in it", "hiring manager" in pr and "Stay in role" in pr)
    check("…its stage direction sent as `open` (Claude speaks first)", "in open (The interview starts now." in a)
    shot("call-talk")
    L = lines()
    check("the call's lines in the session's file, the agent's sentences a line a turn",
          len(L) >= 3 and L[0].get("mode") == "interview" and L[1] == {"who": "agent", "text": "Good morning. What role are you interviewing for?"}
          and L[2] == {"who": "you", "text": "A designer of e-readers."})
    s.press("Hint")
    check("Hint: a typed turn", s.wait_for(lambda: "in say (Hint)" in bl(), 4))
    s.wait_for(lambda: lines()[-1:] == [{"who": "agent", "text": "Name one real project."}], 4)
    L = lines()
    check("…kept as a note, and its answer after it", {"who": "note", "text": "(Hint)"} in L and L[-1] == {"who": "agent", "text": "Name one real project."})
    s.press_id(VOICE, 1.0)
    s.press_id(FASTER)
    check("faster: `speed 1.20` to the call, kept as the Agent's", s.wait_for(lambda: "in speed 1.20" in bl(), 3) and "rate=3" in open(f"{s.home}/config/bot-voice.conf").read())
    s.press("Good morning.")                  # (beside the card: it closes)
    shot("call-hint")
    s.back()                                  # ‹ End
    check("‹ End ends the call", s.wait_log("call: ended (Debate)", 4) and "in end" in bl())
    s.back()                                  # ‹ (out of a call: back)
    s.press("The arena")                      # a second call, a second session
    check("another mode: another call, its own session", s.wait_for(lambda: "in open (The session starts now." in bl(), 5)
          and bl().count("args ") == 2 and len(sessions()) == 2)
    s.mark()
    s.back(); s.wait_log("call: ended (Debate)", 4, since=True)   # ‹ End
    s.back()                                  # ‹
    s.press("Teach Socrates")                 # the aporia tool
    s.wait_log("debate: aporia", 5)
    args3 = bl().split("args ")[-1].split("\n")[0]
    tl = open(f"{tmp}/butler.log.tools").read() if os.path.exists(f"{tmp}/butler.log.tools") else ""
    check("Teach Socrates: a call with the aporia tool, Socrates in the prompt", "--tools" in args3 and "aporia" in tl
          and "You are Socrates" in open(f"{tmp}/butler.log.prompt").read())
    check("…the tool answered, the gap logged", "in result t1 " in bl() and s.logged("debate: aporia (6 words)"))
    shot("call-aporia")
    s.press("To the Academy")                 # the band's button
    check("To the Academy: handed to Plato's app", s.wait_log("hand: to academy", 4) and s.logged("debate: an aporia to the Academy"))
    inbox = glob.glob(f"{s.home}/academy/inbox/*.json")
    check("…in the Academy's inbox", len(inbox) == 1 and json.load(open(inbox[0])).get("q") == "Which alternative counts as the cost?")
    if not all(ok): print(s.logtext()[-2500:], bl())
finally:
    s.close()
    shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
