#!/usr/bin/env python3
"""
tests/offrecord-device.py — off the record, on the Kindle itself (not run by tools/check.sh: it needs the Kindle on
SSH, and no Mac build has the recorder). cyberslate-mic's own `live` mode takes a 22 s recording at the speed it was
spoken and streams it to a stand-in transcriber on the Kindle's loopback (tests/offrecord/fakestt.py), which says what
the recording "says". No headset is needed and nothing is played.
The recording is a 440 Hz tone, and a 2 kHz tone from where "off the record" begins until after "on the record":
  the words before "off the record" are told, cut before the phrase; `off`, then `cut` at where the phrase began;
  nothing said off the record is told, in a partial or a final, and the transcriber is told to let it go;
  "can you hear me" is noticed off the record and on it; "on the record" said alone brings the recording back: `on`;
  the words after it are told, their times the memo's own (they begin at the cut);
  the memo has none of the 2 kHz tone, is as long as what was kept, and its cleaned copy is as long.
Usage: python3 -I tests/offrecord-device.py [HOST]     (tools/build.sh first: bin/cyberslate-mic)
"""
import json, math, os, re, struct, subprocess, sys, tempfile
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
kssh = [f"{root}/tools/kssh"] + sys.argv[1:2]
K, PORT, PY = "/var/tmp/offrecord", 18766, "/mnt/base-us/python3/bin/python3.14"
bad = []
def check(n, g, why=""):
    print(("ok   " if g else "FAIL ") + n + ("" if g else f"   {why}"))
    if not g: bad.append(n)

WORDS = [("We", 0.5), ("agreed", 0.8), ("on", 1.1), ("the", 1.4), ("budget.", 1.7),
         ("Okay,", 3.0), ("off", 3.3), ("the", 3.6), ("record,", 3.9), ("the", 4.2), ("boss", 4.5), ("is", 4.8), ("difficult.", 5.1),
         ("Can", 7.5), ("you", 7.8), ("hear", 8.1), ("me?", 8.4),
         ("On", 10.5), ("the", 10.8), ("record.", 11.1),
         ("Next", 16.0), ("item", 16.3), ("is", 16.6), ("lunch.", 16.9),
         ("Can", 19.0), ("you", 19.3), ("hear", 19.6), ("me?", 19.9), ("Done.", 24.5)]
SECS, OFF_AT, TONE_END = 26, 3.3, 11.6
tmp = tempfile.mkdtemp(prefix="offrec-")
pcm = struct.pack("<%dh" % (SECS * 16000), *(int(3000 * math.sin(2 * math.pi * (2000 if OFF_AT <= i / 16000 < TONE_END else 440) * i / 16000)) for i in range(SECS * 16000)))
with open(f"{tmp}/in.wav", "wb") as f:
    f.write(b"RIFF" + struct.pack("<I", 36 + len(pcm)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16) + b"data" + struct.pack("<I", len(pcm)) + pcm)
with open(f"{tmp}/words.json", "w") as f: json.dump(WORDS, f)
with open(f"{tmp}/voice.env", "w") as f:   # (a made-up key: every address is the Kindle's own loopback, never the Studio)
    f.write(f"API_KEY=test-key\nTRANSCRIBE_URL=http://127.0.0.1:{PORT}/v1/audio/transcriptions\nTRANSCRIBE_WS_URL=ws://127.0.0.1:{PORT}/v1/audio/transcriptions/stream\n")
with open(f"{tmp}/run.sh", "w") as f: f.write(f"""#!/bin/sh
cd {K} || exit 1
rm -f out.wav copy.wav srv.log err.log
{PY} -u fakestt.py {PORT} words.json $1 > srv.log 2>&1 & SP=$!
trap 'kill $SP 2>/dev/null' EXIT INT TERM HUP
for i in 1 2 3 4 5 6 7 8 9 10; do grep -q listening srv.log 2>/dev/null && break; sleep 1; done
CYBERSLATE_SECRETS={K}/sec MIC_STREAM=1 MIC_OFFRECORD=1 ./cyberslate-mic live in.wav out.wav copy.wav 2> err.log |
	{PY} -u -c "
import sys,time
t0=time.time()
for l in sys.stdin: print(f'{{time.time()-t0:7.2f}} {{l}}', end='', flush=True)"
sed 's/^/err /' err.log
sed 's/^/srv /' srv.log
ls -l out.wav copy.wav | awk '{{print "size", $NF, $5}}'
""")
def put(local, name): subprocess.run(kssh + [f"mkdir -p {K}/sec && cat > {K}/{name}"], stdin=open(local, "rb"), check=True)
for local, name in ((f"{root}/bin/cyberslate-mic", "cyberslate-mic"), (f"{root}/tests/offrecord/fakestt.py", "fakestt.py"), (f"{tmp}/in.wav", "in.wav"),
                    (f"{tmp}/words.json", "words.json"), (f"{tmp}/voice.env", "sec/voice.env"), (f"{tmp}/run.sh", "run.sh")):
    put(local, name)
def power(block, hz):   # (Goertzel: how much of HZ is in it)
    k, a, b = 2 * math.cos(2 * math.pi * hz / 16000), 0.0, 0.0
    for x in block: a, b = x + k * a - b, a
    return a * a + b * b - k * a * b

def run(mode=""):
    """One recording through the recorder (MODE: the stand-in transcriber's): its lines with their times, its
    stderr, the server's log, its files' sizes, the memo's samples."""
    r = subprocess.run(kssh + [f"chmod +x {K}/cyberslate-mic && sh {K}/run.sh {mode}"], capture_output=True, text=True, timeout=180)
    if os.environ.get("V"): print(r.stdout, r.stderr)
    ev, err, srv, size = [], [], [], {}
    for l in r.stdout.splitlines():
        m = re.match(r"\s*(\d+\.\d+) (.*)", l)
        if m: ev.append((float(m.group(1)), m.group(2)))
        elif l.startswith("err "): err.append(l[4:])
        elif l.startswith("srv "): srv.append(l[4:])
        elif l.startswith("size "): size[l.split()[1]] = int(l.split()[2])
    wav = subprocess.run(kssh + [f"cat {K}/out.wav"], capture_output=True, timeout=120).stdout
    s = struct.unpack("<%dh" % ((len(wav) - 44) // 2), wav[44:44 + (len(wav) - 44) // 2 * 2]) if len(wav) > 44 else ()
    return ev, err, srv, size, s, r

def the_same(tag, ev, err, srv, size, s, r):
    """What holds however the transcriber marks a pause; returns (when it came back, where the memo was cut)."""
    def at(pat, after=0.0): return next((t for t, l in ev if t >= after and re.search(pat, l)), None)
    def line(pat, after=0.0): return next((l for t, l in ev if t >= after and re.search(pat, l)), "")
    check(f"{tag}the recorder ran to its end", at(r"^done ") is not None, (r.stdout[-600:], r.stderr[-300:]))
    t_off, t_cut, t_on = at(r"^off$"), at(r"^cut "), at(r"^on$")
    check(f"{tag}off, cut, on, in that order", None not in (t_off, t_cut, t_on) and t_off <= t_cut < t_on, (t_off, t_cut, t_on))
    check(f"{tag}off the record is heard within 2 s of being said", t_off is not None and 3.9 <= t_off <= 6.2, t_off)
    before = line(r"^final ")
    check(f"{tag}the words before it are told, cut before the phrase", re.fullmatch(r"final 0 \d+ We agreed on the budget\. Okay", before) is not None, before)
    cut = int(line(r"^cut ").split()[1]) if t_cut is not None else -1
    check(f"{tag}the memo is cut where the phrase began (3.3 s), by the final's word times", abs(cut - 3300) <= 60, cut)
    told = " ".join(l for _, l in ev if re.match(r"(partial|final|final_words) ", l))
    check(f"{tag}nothing said off the record is told", not re.search(r"boss|difficult|record", told), told[-400:])
    check(f"{tag}… and the transcriber is asked for two finals only: before it, and after", sum(" final " in l for l in srv) == 2 and any("cancel" in l for l in srv), srv)
    check(f"{tag}the words after it are told as they are said", at(r"^partial .*Next", t_on or 0) is not None and at(r"^partial .*Next") >= (t_on or 0), told[-300:])
    last = line(r"^final \d+ \d+ Next")
    check(f"{tag}… and whole at the end, their times the memo's own", re.fullmatch(r"final (\d+) \d+ Next item is lunch\. Can you hear me\? Done\.", last) is not None and
          abs(int(last.split()[1]) - cut) <= 20, (last, cut))
    done = float(line(r"^done ").split()[1]) if at(r"^done ") is not None else 0
    check(f"{tag}the memo is as long as what was kept", t_on is not None and abs(done - (SECS - (t_on - cut / 1000))) <= 0.6, (done, t_on, cut))
    check(f"{tag}its files are that long, the cleaned copy too", size.get("out.wav") == size.get("copy.wav") and abs(size.get("out.wav", 0) - 44 - done * 32000) <= 3200, (size, done))
    hi = [i for i in range(0, len(s) - 1600, 1600) if power(s[i:i + 1600], 2000) > power(s[i:i + 1600], 440)]
    check(f"{tag}the memo has none of what was said off the record (no 2 kHz tone in any tenth of a second)", len(s) > 16000 and not hi, (len(s), [i / 16000 for i in hi[:8]]))
    loud = sum(1 for i in range(0, len(s) - 1600, 1600) if max(abs(x) for x in s[i:i + 1600]) > 1000)
    check(f"{tag}… and the 440 Hz of the rest all through", len(s) > 16000 and loud >= (len(s) // 1600) * 0.95, (loud, len(s) // 1600))
    return t_on, cut

ev, err, srv, size, s, r = run()
t_on, cut = the_same("", ev, err, srv, size, s, r)
check("each stretch off the record is let go at its pause", sum("cancel" in l for l in srv) >= 2, srv)
check("can you hear me is noticed off the record, and on it", sum("asked whether it hears, off the record" in l for l in err) == 1 and
      sum("asked whether it hears, on the record" in l for l in err) == 1, err)
check("on the record said alone brings it back, within 3 s", t_on is not None and 11.3 <= t_on <= 14.4, t_on)

ev, err, srv, size, s, r = run("stuck")
t_on, cut = the_same("a last word left provisional: ", ev, err, srv, size, s, r)
check("a last word left provisional: on the record still brings it back, 2.5 s after the last partial", t_on is not None and 13.5 <= t_on <= 15.6, t_on)
check("a last word left provisional: can you hear me is still noticed on the record", any("asked whether it hears, on the record" in l for l in err), err)
subprocess.run(kssh + [f"rm -rf {K}"], capture_output=True)
print("offrecord-device:", "FAILED" if bad else "ok")
sys.exit(1 if bad else 0)
