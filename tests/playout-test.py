#!/usr/bin/env python3
"""
tests/playout-test.py — a call's sound for the headset (cyberslate/src/helpers/playout.c, cyberslate-duplex's queue) on the
Mac: the file compiled as it is and driven through ctypes with frames whose arrivals are made up (a clock of 7.5 ms
packets, as the headset's link takes them):
  frames a little early and late: no gap, nothing cut;
  a stall of 0.6 s and its burst in the middle of speech: one gap, nothing cut whole, the delay back at the lead
  within seconds, the voice's pitch as it was and no click where a period was taken out;
  the same with pauses in the speech: the quiet goes first;
  a stall of 3 s: only then is sound cut whole;
  a frame late by more than the lead: the lead grows by what was missing; a stall leaves it; a calm half minute
  makes it shorter; a CVSD link's 8 kHz the same.
Usage: python3 -I tests/playout-test.py [BUILD_DIR/cyberslate-host]
"""
import ctypes, math, os, random, subprocess, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
build = os.path.dirname(os.path.abspath(sys.argv[1])) if len(sys.argv) > 1 else f"{root}/.build/cyberslate"
ok = []
def check(n, g): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n)

lib_path = f"{build}/playout-test.dylib"
subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-shared", "-o", lib_path, f"{root}/src/audio/playout.c"], check=True)
lib = ctypes.CDLL(lib_path)
Q = 16000 * 4
class Playout(ctypes.Structure):   # (playout.h's, field for field)
    _fields_ = [("rate", ctypes.c_int), ("q", ctypes.c_int16 * Q), ("head", ctypes.c_size_t), ("len", ctypes.c_size_t), ("playing", ctypes.c_int),
                ("play_at", ctypes.c_double), ("lead", ctypes.c_double), ("dry_at", ctypes.c_double), ("recent", ctypes.c_double * 4), ("nrecent", ctypes.c_uint),
                ("debt", ctypes.c_size_t), ("hold", ctypes.c_size_t), ("low", ctypes.c_double), ("low_since", ctypes.c_double), ("gaps", ctypes.c_uint),
                ("dropped_s", ctypes.c_double), ("squeezed_s", ctypes.c_double), ("quiet_s", ctypes.c_double)]
lib.playout_push.argtypes = [ctypes.POINTER(Playout), ctypes.POINTER(ctypes.c_int16), ctypes.c_size_t, ctypes.c_double, ctypes.c_int]
lib.playout_pop.argtypes = [ctypes.POINTER(Playout), ctypes.POINTER(ctypes.c_int16), ctypes.c_size_t, ctypes.c_double, ctypes.c_int]

FRAME = 0.08
def voice(rate, seconds, pauses, seed=1):
    """A voice made up: a 140 Hz tone with overtones, its pitch drifting; with PAUSES, 0.3-0.9 s of it then 0.2-0.6 s of near silence."""
    r, out, phase, t, on, until = random.Random(seed), [], 0.0, 0.0, True, 0.6
    for i in range(int(seconds * rate)):
        t = i / rate
        if pauses and t >= until:
            on = not on
            until = t + (r.uniform(0.3, 0.9) if on else r.uniform(0.2, 0.6))
        phase += 2 * math.pi * (140 + 15 * math.sin(t * 1.3)) / rate
        out.append(int(6000 * (math.sin(phase) + 0.5 * math.sin(2 * phase) + 0.25 * math.sin(3 * phase))) if on else r.randint(-4, 4))
    return out

def run(rate, sound, arrive):
    """SOUND cut into frames, frame K coming at ARRIVE(K); what was played (None: a packet's time with nothing), the
    queue's state, and what was left queued as each frame came after the first 3 s (when, how much)."""
    p = Playout()
    lib.playout_init(ctypes.byref(p), rate)
    n, per = int(FRAME * rate), rate * 75 // 10000
    frames = [(arrive(k), sound[k * n:(k + 1) * n]) for k in range(len(sound) // n)]
    out, left, t, k, buf = [], [], 0.0, 0, (ctypes.c_int16 * per)()
    end = frames[-1][0]   # (the sound's own end would count as running dry)
    while t < end:
        while k < len(frames) and frames[k][0] <= t:
            if p.playing and t >= p.play_at:
                left.append((t, p.len / rate))
            lib.playout_push(ctypes.byref(p), (ctypes.c_int16 * n)(*frames[k][1]), n, frames[k][0], 0)
            k += 1
        out.append(list(buf) if lib.playout_pop(ctypes.byref(p), buf, per, t, 0) else None)
        t += per / rate
    return out, p, left

def stalled(at, seconds, jitter=0.0, seed=2):
    r = random.Random(seed)
    def arrive(k):
        t = k * FRAME + 0.05 + r.uniform(0, jitter)
        return max(t, at + seconds) if at <= t < at + seconds else t   # (held, then all at once: a TCP stream's stall)
    return arrive
def jumps(out):
    """The largest step between two samples played one after the other (not across a gap)."""
    worst = 0
    for a in out:
        if a:
            worst = max(worst, max(abs(a[i + 1] - a[i]) for i in range(len(a) - 1)))
    for a, b in zip(out, out[1:]):
        if a and b:
            worst = max(worst, abs(b[0] - a[-1]))
    return worst
def crossings(xs, rate):   # upward zero crossings a second: the pitch of the made-up voice
    return sum(1 for a, b in zip(xs, xs[1:]) if a < 0 <= b) * rate / len(xs)

for rate in (16000, 8000):
    tag = f"{rate // 1000} kHz: "
    steady = voice(rate, 20, False)
    # 1. Jitter of 40 ms: nothing happens.
    out, p, left = run(rate, steady, stalled(1e9, 0, jitter=0.04))
    check(tag + "frames up to 40 ms late: no gap, nothing cut, shortened or skipped",
          (p.gaps, p.dropped_s) == (0, 0) and p.squeezed_s + p.quiet_s < 0.05)
    # 2. A stall of 0.6 s in unbroken speech.
    out, p, left = run(rate, steady, stalled(8, 0.6))
    late = [q for t, q in left if 13 < t < 19]
    check(tag + "0.6 s stalled in speech: one gap, nothing cut whole, the 0.6 s taken out of the speech a period at a time",
          p.gaps == 1 and p.dropped_s == 0 and 0.4 < p.squeezed_s < 0.75 and p.quiet_s == 0)
    check(tag + "… and five seconds on a frame comes with the lead queued again (the lead as it was: no buffer hides 0.6 s)",
          abs(p.lead - 0.18) < 1e-6 and late and max(late) < p.lead + 0.08 and min(late) > p.lead - 0.08)
    played = [s for a in out if a for s in a]
    whole, during = jumps([steady[i:i + 120] for i in range(0, len(steady) - 120, 120)]), jumps(out)
    check(tag + f"… with no click where a period went (the largest step {during}, the voice's own {whole}) and the pitch unchanged",
          during <= whole * 1.25 and abs(crossings(played, rate) - crossings(steady, rate)) < 3)
    behind = [(t, q) for t, q in left if t > 8.6]
    caught = next((t for t, q in behind if q < p.lead + 0.08), None)
    check(tag + f"… caught up in under four seconds ({caught and round(caught - 8.6, 1)} s: about a fifth faster)", caught and caught - 8.6 < 4)
    # 3. The same in speech with pauses: the quiet goes first.
    out, p, left = run(rate, voice(rate, 20, True), stalled(8, 0.6))
    check(tag + "0.6 s stalled in speech with pauses: nothing cut whole, the quiet skipped before speech is shortened",
          p.gaps == 1 and p.dropped_s == 0 and p.quiet_s > 0.15 and 0.4 < p.quiet_s + p.squeezed_s < 0.75)
    # 4. Seconds behind: cut.
    out, p, left = run(rate, steady, stalled(8, 3.0))
    late = [q for t, q in left if 16 < t < 19]
    check(tag + "3 s stalled: the oldest is cut whole, the rest caught up", p.dropped_s > 1.5 and late and max(late) < p.lead + 0.08)
    # 5. The lead: longer by what a late frame missed, shorter after a calm half minute.
    out, p, left = run(rate, voice(rate, 20, True, seed=5), stalled(4, 0.26))
    grown = p.lead
    check(tag + f"frames 260 ms late: one gap, and the lead grows from 180 ms to cover it ({round(grown * 1000)} ms)", p.gaps == 1 and 0.2 < grown < 0.31 and p.dropped_s == 0)
    out, p, left = run(rate, voice(rate, 75, True, seed=5), stalled(4, 0.26))
    check(tag + f"… and two calm half minutes on it is 40 ms shorter ({round(p.lead * 1000)} ms)", p.gaps == 1 and abs(p.lead - (grown - 0.04)) < 1e-6)

print("all as expected" if all(ok) else f"{ok.count(False)} FAILED")
sys.exit(0 if all(ok) else 1)
