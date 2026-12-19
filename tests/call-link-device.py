#!/usr/bin/env python3
"""
tests/call-link-device.py — a voice call's transcription on a link that fails, on the Kindle itself (not run by
tools/check.sh: it needs the Kindle on SSH, and no Mac build has the helper). cyberslate-call's own stt_main is driven
with made-up phrases (tests/call-link/harness.c) against a stand-in server on the Kindle's loopback
(tests/call-link/fakestt.py); the link is cut with two iptables rules on that port alone (tests/call-link/run.sh).
  cut:   the link dies under a phrase: its clip is saved within seconds, not after the 15 s a final may take; a phrase
         said on the dead link is saved too; the link back, the next phrase streams live while both clips still wait,
         its words come at once, then theirs, and what is kept for `send` is in the order it was said
  stuck: one phrase the server refuses three times, the link fine: the phrases after it stream and are heard at once,
         on the one socket; the refused one comes when the server takes it, in its place
  slow:  a server that takes 7 s over a final is waited for (it acknowledges what it is sent: not a dead link)
  nows:  a server with no streaming (404): every phrase by plain transcription, and no "offline" said
  reset: a `reset` while a clip is being tried on a dead link: the clip is let go, the next phrase is heard
Usage: python3 -I tests/call-link-device.py [BUILD_DIR] [HOST]     (tools/build.sh BUILD_DIR first: its libraries)
"""
import os, re, subprocess, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
B = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else f"{root}/.build/cyberslate"
kssh = [f"{root}/tools/kssh"] + sys.argv[2:3]
src, T, out, K = f"{root}/src", f"{root}/tests/call-link", f"{B}/call-link", "/var/tmp/call-link"
bad = []
def check(n, g, why=""):
    print(("ok   " if g else "FAIL ") + n + ("" if g else f"   {why}"))
    if not g: bad.append(n)

SCRIPTS = {
"cut": "talk\nsay 3\npause\nwait 2\ntalk\nsay 2\nsh down\nsay 3\npause\nwait 1\ntalk\nsay 2\npause\nwait 3\nsh up\ntalk\nsay 5\npause\nwait 8\nheld\n",
"stuck": "talk\nsay 2\npause\nwait 1\ntalk\nsay 3\npause\nwait 1\ntalk\nsay 4\npause\nwait 1\ntalk\nsay 4\npause\nwait 12\nheld\n",
"slow": "talk\nsay 3\npause\nwait 10\nheld\n",
"nows": "talk\nsay 3\npause\nwait 3\ntalk\nsay 2\npause\nwait 3\nheld\n",
"reset": "talk\nsay 2\nsh down\nsay 6\npause\nwait 2\nreset\nwait 1\nsh up\ntalk\nsay 3\npause\nwait 6\nheld\n",
"reset_keep": "talk\nsay 2\nsh down\nsay 3\npause\nwait 6\nreset\nwait 1\nsh up\ntalk\nsay 3\npause\nwait 6\nheld\n",
"giveup": "talk\nsay 2\npause\nwait 1\ntalk\nsay 3\npause\nwait 1\ntalk\nsay 3\npause\nretry\nwait 1\nretry\nwait 1\nretry\nwait 1\nretry\nwait 2\nheld\n",
"cont_silent": "talk\nsay 2\nsh down\nsay 3\npause\nwait 2\nsh up\ntalk\nsilent 6\npause\nwait 2\nheld\n",
}
MODES = {"stuck": "err4", "slow": "slow", "nows": "nows", "giveup": "err_forever"}

os.makedirs(out, exist_ok=True)
call = open(f"{src}/audio/cyberslate_call.c").read().replace("/var/tmp/butler-", f"{K}/b-")
open(f"{out}/call_copy.c", "w").write(call)
L = f"{B}/cyberslate-arm"
cc = ["zig", "cc", "-target", "arm-linux-gnueabihf.2.20", "-mcpu=cortex_a7", "-O2", "-w", f"-I{src}", f"-I{src}/daemons", f"-I{src}/audio",
      f"-I{src}/sidecars", f"-I{src}/toolkit", f"-I{B}/rnnoise-0.1/include", f"-I{B}/sbc-2.0", f"-I{out}", "-o", f"{out}/call-link", f"{T}/harness.c"]
cc += [f"{src}/audio/{f}.c" for f in ("mic_wave", "sco_dict", "stt_ws", "sco_session", "sco_cue", "cvsd", "msbc", "memo_clean")] + [f"{src}/toolkit/json.c"]
cc += [f"{L}/rnnoise/librnnoise.a", f"{L}/sbc/libsbc.a", f"{L}/sonic.o", "-lpthread", "-lm", "-ldl"]
r = subprocess.run(cc, capture_output=True, text=True)
check("the harness builds around the helper's source", r.returncode == 0, r.stderr[-600:])
if bad: sys.exit("call-link-device: FAILED")
def put(local, name): subprocess.run(kssh + [f"mkdir -p {K} && cat > {K}/{name}"], stdin=open(local, "rb"), check=True)
put(f"{out}/call-link", "call-link"); put(f"{T}/fakestt.py", "fakestt.py"); put(f"{T}/run.sh", "run.sh")
subprocess.run(kssh + [f"chmod +x {K}/call-link {K}/run.sh"], check=True)

def run(name):
    subprocess.run(kssh + [f"cat > {K}/{name}.txt"], input=SCRIPTS[name].encode(), check=True)
    r = subprocess.run(kssh + [f"cd {K} && sh run.sh {name}.txt {MODES.get(name, '')}"], capture_output=True, text=True, timeout=240)
    ev, srv, left = [], [], []
    for l in r.stdout.splitlines():
        m = re.match(r"\s*(\d+\.\d+) (.*)", l)
        if m: ev.append((float(m.group(1)), m.group(2)))
        elif l.startswith("srv "): srv.append(l[4:])
        elif l.startswith("left "): left.append(l[5:])
    if os.environ.get("V"): print(r.stdout)
    return ev, srv, left
def at(ev, pat, nth=0, after=0.0):
    hits = [t for t, l in ev if t >= after and re.search(pat, l)]
    return hits[nth] if len(hits) > nth else None
def held(ev): return next((l for _, l in reversed(ev) if l.startswith("== held")), "")
def within(a, b, s): return a is not None and b is not None and 0 <= a - b <= s

ev, srv, left = run("cut")
p = [t for t, l in ev if l == "-- pause"]; down, up = at(ev, "run.sh down"), at(ev, "run.sh up")
check("cut: the first phrase is heard at once", within(at(ev, "^heard phrase2"), p[0], 1.5), ev[:12])
s4 = at(ev, r"^saved_wav \S+-4\.wav")
check("cut: the phrase the link died under is a saved clip within 8 s of the cut (4 s unacknowledged)", within(s4, down, 8), (down, s4))
check("cut: … and within 3 s of its end, not 15", within(s4, p[1], 3), (p[1], s4))
check("cut: a phrase said on the dead link is saved within 6 s", within(at(ev, r"^saved_wav \S+-6\.wav"), p[2], 6))
check("cut: the link back, the next phrase streams live while both clips wait", at(ev, "^partial", after=up) is not None and at(ev, "^partial", after=up) < p[3] < at(ev, "^saved_ok"), (up, p[3]))
check("cut: … and is heard at once", within(at(ev, "^heard phrase8"), p[3], 1.5))
check("cut: both clips' words come into their bubbles right after", within(at(ev, r"^saved_ok \S+-4\.wav phrase4"), p[3], 4) and within(at(ev, r"^saved_ok \S+-6\.wav phrase6"), p[3], 4))
check("cut: kept for `send` in the order it was said, nothing left waiting", re.search(r"phrase2 .*phrase4 .*phrase6 .*phrase8 .*pending 0 \| queued no", held(ev)) is not None and not left, (held(ev), left))

ev, srv, left = run("stuck")
p = [t for t, l in ev if l == "-- pause"]
check("stuck: the refused phrase is a saved clip at once", within(at(ev, r"^saved_wav \S+-4\.wav"), p[1], 1.5))
ok4 = at(ev, r"^saved_ok \S+-4\.wav phrase4")
check("stuck: the phrases after it are heard at once, before it", within(at(ev, "^heard phrase6"), p[2], 1.5) and within(at(ev, "^heard phrase8"), p[3], 1.5) and ok4 is not None and ok4 > at(ev, "^heard phrase6"))
n6 = len([1 for t, l in ev if l.startswith("partial") and p[1] < t < p[2]]); n8 = len([1 for t, l in ev if l.startswith("partial") and p[2] < t < p[3]])
check("stuck: … streaming live as they are said, on the one socket", n6 >= 2 and n8 >= 3 and sum("ws open" in l for l in srv) == 1, (n6, n8, srv))
check("stuck: the refused one comes when the server takes it, in its place", re.search(r"phrase2 .*phrase4 .*phrase6 .*phrase8 .*pending 0", held(ev)) is not None, held(ev))

ev, srv, left = run("slow")
p = [t for t, l in ev if l == "-- pause"]; h = at(ev, "^heard phrase2")
check("slow: a final that takes 7 s is waited for, on the same socket", h is not None and 6.5 <= h - p[0] <= 9 and sum("ws open" in l for l in srv) == 1 and not at(ev, "^saved_wav"), (p, h, srv))

ev, srv, left = run("nows")
p = [t for t, l in ev if l == "-- pause"]
check("nows: no streaming on the server: each phrase by plain transcription", within(at(ev, "^heard posted 3 s"), p[0], 2) and within(at(ev, "^heard posted 2 s"), p[1], 2), ev)
check("nows: … and nothing said to be offline", not at(ev, r"^saved [1-9]") and not at(ev, "^saved_wav"))

ev, srv, left = run("reset")
check("reset: the clip being tried on the dead link is let go", not at(ev, "^saved_wav") and not at(ev, "phrase2") and not left, left)
check("reset: … and the next phrase is heard", re.search(r"held\[\d+\]: phrase4 of \S+ \| pending 0 \| queued no", held(ev)) is not None, held(ev))

ev, srv, left = run("reset_keep")
check("reset_keep: an already-reported saved clip stays on disk for the archived thread", at(ev, r"^saved_wav \S+-2\.wav") is not None and any(f.endswith("-2.wav") for f in left), (ev, left))
check("reset_keep: … saved count resets to 0 and the next phrase is heard", at(ev, r"^saved 0 0") is not None and re.search(r"held\[\d+\]: phrase4 of \S+ \| pending 0 \| queued no", held(ev)) is not None, (held(ev), left))

ev, srv, left = run("giveup")
check("giveup: a permanently refused phrase is handed off after 5 tries (saved_giveup, WAV kept)", at(ev, r"^saved_giveup \S+-4\.wav") is not None and any(f.endswith("-4.wav") for f in left), (ev, left))
check("giveup: … and held/send settles with the other phrases, nothing left waiting", re.search(r"phrase2 .*phrase6 .*pending 0 \| queued no", held(ev)) is not None and "phrase4" not in held(ev), held(ev))

ev, srv, left = run("cont_silent")
p = [t for t, l in ev if l == "-- pause"]; up = at(ev, "run.sh up"); ok2 = at(ev, r"^saved_ok \S+-2\.wav phrase2")
check("cont_silent: quiet Continuous wait does not block saved-clip retry", ok2 is not None and up is not None and up < ok2 < p[1] and re.search(r"phrase2 .*pending 0 \| queued no", held(ev)) is not None and not left, (up, ok2, p, held(ev), left))

rules = subprocess.run(kssh + ["iptables -S | grep -c 18765; rm -rf /var/tmp/call-link"], capture_output=True, text=True).stdout.strip()
check("the Kindle's firewall is as it was", rules == "0", rules)
print("call-link-device: " + ("FAILED" if bad else "ok"))
sys.exit(1 if bad else 0)
