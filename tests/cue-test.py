#!/usr/bin/env python3
"""
tests/cue-test.py — the microphone session's cues (src/audio/sco_cue.c), built here and rendered to samples: each
cue's length, its loudness, and the pitch of its notes in order (rising where it must rise), at both of the link's
rates; and a cue pushed onto a ring is whole there, wrapped, padded to a packet.
Usage: python3 -I tests/cue-test.py
"""
import os, shutil, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ok = []
def check(n, g, why=""):
    ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[:400]))
MAIN = r'''
#include <stdio.h>
#include "sco_cue.h"
int main(void) {
	static int16_t b[SCO_CUE_MAX], ring[2000];
	for (int rate = 8000; rate <= 16000; rate += 8000)
		for (int c = 0; c < CUE_COUNT; c++) {
			size_t n = sco_cue_pcm(c, rate, b, SCO_CUE_MAX);
			printf("cue %d %d %zu", rate, c, n);
			for (size_t i = 0; i < n; i++) printf(" %d", b[i]);
			printf("\n");
		}
	size_t len = 0, head = 1900;
	sco_cue_push(ring, 2000, head, &len, 8000, 120, CUE_HERE);
	printf("ring %zu", len);
	for (size_t i = 0; i < len; i++) printf(" %d", ring[(head + i) % 2000]);
	printf("\n");
	return 0;
}
'''
tmp = tempfile.mkdtemp(prefix="cue-")
try:
    open(f"{tmp}/main.c", "w").write(MAIN)
    r = subprocess.run(["cc", "-O1", "-Wall", "-Wextra", "-Werror", "-I", f"{ROOT}/src/audio", f"{tmp}/main.c", f"{ROOT}/src/audio/sco_cue.c", "-lm", "-o", f"{tmp}/cue"],
                       capture_output=True, text=True)
    check("sco_cue.c builds by itself, no warnings", r.returncode == 0, r.stderr)
    out = subprocess.run([f"{tmp}/cue"], capture_output=True, text=True).stdout.split("\n") if r.returncode == 0 else []
    cues, ring = {}, []
    for l in out:
        w = l.split()
        if w[:1] == ["cue"]: cues[(int(w[1]), int(w[2]))] = [int(x) for x in w[4:]]
        if w[:1] == ["ring"]: ring = [int(x) for x in w[2:]]
    def notes(pcm, rate):
        """The pitch of each sounding stretch (zero crossings), in order."""
        got, run = [], []
        quiet = 0
        for v in pcm + [0] * (rate // 50):
            if abs(v) < 40:
                quiet += 1
                if quiet > rate // 125 and len(run) > rate // 50:   # (8 ms of silence ends a note of 20 ms or more)
                    x = sum(1 for a, b in zip(run, run[1:]) if (a < 0) != (b < 0))
                    got.append(x * rate / 2.0 / len(run)); run = []
                elif quiet > rate // 125: run = []
            else:
                quiet = 0; run.append(v)
        return got
    START, PAUSE, SENT, END, OFF, ON, HERE = range(7)
    WANT = {START: [523, 784], PAUSE: [784, 523], SENT: [659, 784, 1047], END: [660, 440], OFF: [784, 659, 523], ON: [523, 659, 784], HERE: [659, 659]}
    MS = {START: 200, PAUSE: 200, SENT: 235, END: 450, OFF: 315, ON: 315, HERE: 210}
    for rate in (8000, 16000):
        bad = []
        for c, want in WANT.items():
            pcm = cues.get((rate, c), [])
            got = notes(pcm, rate)
            if len(got) != len(want) or any(abs(g - w) > w * 0.06 for g, w in zip(got, want)): bad.append((c, [round(g) for g in got]))
            if abs(len(pcm) - rate * MS[c] // 1000) > 2: bad.append((c, "length", len(pcm)))
            if not (3500 <= max(map(abs, pcm or [0])) <= 7000): bad.append((c, "peak", max(map(abs, pcm or [0]))))
        check("at %d Hz: each cue's notes, in their order, its length and its level" % rate, not bad, bad)
    here = cues.get((8000, HERE), [])
    check("a cue pushed onto a ring: whole across the wrap, padded with silence to a packet",
          ring[:len(here)] == here and len(ring) % 120 == 0 and len(ring) - len(here) < 120 and not any(ring[len(here):]), (len(ring), len(here)))
finally:
    shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
