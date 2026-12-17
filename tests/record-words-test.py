#!/usr/bin/env python3
"""
tests/record-words-test.py — the words cyberslate-mic acts on in its live transcript (src/audio/record_words.c),
built for the Mac and asked directly:
  "off the record" is found anywhere in a sentence, however it is written, and not across a sentence's end;
  "on the record" and the questions ("can you hear me") count only as a whole last sentence, begun after what was
  already answered; a final's word times say when "off the record" began.
Usage: python3 -I tests/record-words-test.py [BUILD_DIR/cyberslate-host]
"""
import json, os, subprocess, sys, tempfile
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ok = []
def check(n, g, why=""):
    ok.append(g); print(("ok   " if g else "FAIL ") + n + ("" if g else f"   {why}"))

tmp = tempfile.mkdtemp(prefix="rw-")
with open(f"{tmp}/rw.c", "w") as f: f.write(r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "record_words.h"
int main(int c, char **v) {
	if (c == 3 && !strcmp(v[1], "off")) printf("%d\n", rw_off_at(v[2]));
	else if (c == 3 && !strcmp(v[1], "count")) printf("%d\n", rw_count(v[2]));
	else if (c == 4 && !strcmp(v[1], "alone")) printf("%d\n", rw_said_alone(v[3], atoi(v[2])));
	else if (c == 4 && !strcmp(v[1], "cut")) printf("%.*s\n", (int)rw_offset(v[3], atoi(v[2])), v[3]);
	else if (c == 3 && !strcmp(v[1], "ms")) printf("%lld\n", rw_off_ms(v[2]));
	else return 2;
	return 0;
}
''')
r = subprocess.run(["cc", "-O1", "-Wall", "-Wextra", "-Werror", f"-I{root}/src/audio", f"-I{root}/src/toolkit", "-o", f"{tmp}/rw", f"{tmp}/rw.c",
                    f"{root}/src/audio/record_words.c", f"{root}/src/toolkit/json.c"], capture_output=True, text=True)
check("record_words.c builds with no warning", r.returncode == 0, r.stderr[-400:])
if r.returncode: sys.exit(1)
def rw(*a): return subprocess.run([f"{tmp}/rw", *[str(x) for x in a]], capture_output=True, text=True).stdout.rstrip("\n")

NONE, ON, ASK = "0", "1", "2"
for text, want in [
    ("We agreed on the budget. Off the record, I think it is too low.", 5),
    ("so this is off the record", 3),
    ("This part is off-the-record, okay?", 3),
    ("OFF THE RECORD", 0),
    ("Let's go \u201coff the record\u201d for a minute", 2),
    ("Turn it off. The record shows otherwise.", -1),
    ("He set the record off the charts", -1),
    ("off the recording", -1),
    ("", -1),
]:
    check(f"off the record in {text!r}: word {want}", rw("off", text) == str(want), rw("off", text))
check("the words before it are what is kept", rw("cut", 5, "We agreed on the budget. Off the record, I think") == "We agreed on the budget. ")
check("a cut past the last word keeps it all", rw("cut", 9, "only three words") == "only three words")
check("words are counted without their punctuation", rw("count", "We're back - on the record… okay?") == "6")

for text, frm, want in [
    ("On the record.", 0, ON),
    ("on the record", 0, ON),
    ("The boss is difficult. On the record.", 0, ON),
    ("That is all of it. Okay, we're back on the record.", 0, ON),
    ("Let\u2019s go back on the record", 0, ON),
    ("I would go on the record as saying so", 0, NONE),
    ("On the record, I think it is fine", 0, NONE),
    ("He said it on the record.", 0, NONE),
    ("On the record. And another thing", 0, NONE),
    ("Can you hear me?", 0, ASK),
    ("We talked about lunch. Hey slate, are you still there?", 0, ASK),
    ("Are you still recording", 0, ASK),
    ("Is this thing on?", 0, ASK),
    ("Can you hear me in the back row?", 0, NONE),
    ("I asked whether you can hear me", 0, NONE),
    ("Can you hear me?", 4, NONE),          # (answered already: its words are before FROM)
    ("Fine. Can you hear me?", 1, ASK),
    ("", 0, NONE),
]:
    check(f"said alone {text!r} from {frm}: {want}", rw("alone", frm, text) == want, rw("alone", frm, text))

def final(words, t0=0.5, step=0.3, split=None):
    """A final as Parakeet gives it: one sentence a list of words, a token a word (SPLIT: that word as two pieces)."""
    sents, t = [], t0
    for ws in words:
        toks = []
        for w in ws:
            if w == split: toks += [{"text": " " + w[:2], "start": t, "end": t + 0.1}, {"text": w[2:], "start": t + 0.1, "end": t + 0.2}]
            else: toks.append({"text": " " + w, "start": round(t, 3), "end": round(t + 0.2, 3)})
            t += step
        sents.append({"text": " ".join(ws), "start": toks[0]["start"], "end": toks[-1]["end"], "tokens": toks})
    return json.dumps({"type": "final", "text": " ".join(" ".join(ws) for ws in words), "seq": 3, "sentences": sents})
check("a final's times: the phrase began with its sixth word", rw("ms", final([["We", "agreed", "on", "the", "budget."], ["Off", "the", "record,", "I", "think"]])) == "2000")
check("… a word in two pieces is one word", rw("ms", final([["this", "is", "off", "the", "record"]], split="record")) == "1100")
check("… not across the transcriber's sentences", rw("ms", final([["turn", "it", "off."], ["The", "record", "shows"]])) == "-1")
check("… words given whole, in ms", rw("ms", json.dumps({"sentences": [{"text": "x", "words": [["so", 100, 200], ["off", 300, 400], ["the", 450, 500], ["record.", 520, 800]]}]})) == "300")
check("… no times, no answer", rw("ms", json.dumps({"type": "final", "text": "off the record"})) == "-1")
check("… not JSON, no answer", rw("ms", "off the record") == "-1")

print("record-words-test:", "ok" if all(ok) else "FAILED")
sys.exit(0 if all(ok) else 1)
