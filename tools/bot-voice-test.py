#!/usr/bin/env python3
"""
tools/bot-voice-test.py — vibe code ticket #16 (2026-11-14), on the Mac by real taps: the Bot's read aloud on, its ▾
card, Voice › (Read Along's picker), Salli, then George (a Studio voice). A stand-in rossini-tts (KAPPS_DIR/bin, a
shell script) records the lines it's sent and its TTS_ settings; a stand-in Studio key (config/voice.env). Checked:
bot-voice.conf keeps the voice; Salli's sample is a `say` to a program started anew; George's a `sayc … bm_george`
with the Studio's URL and the Bot's own audio folder (cache/bot-voice).
Usage: python3 -I tools/bot-voice-test.py [BUILD_DIR/rossini-host]
"""
import os, shutil, subprocess, sys, tempfile, time
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/rossini/rossini-host"
tmp = tempfile.mkdtemp(); home, kd = f"{tmp}/home", f"{tmp}/kd"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True)
# (VOICE_URL: this Mac's discard port. Without it the picker asked the REAL api.abvstudio.net for its voices with the
# stand-in key: a 401 a run, and five 401s in five minutes ban the home's address at the VPS for an hour (it happened
# twice on 2026-12-01: NOTES).)
open(f"{home}/config/voice.env", "w").write("API_KEY=stand-in-key\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n")
os.makedirs(f"{kd}/bin")
import drive as _dr; _dr.make_kapps_dir(bin, root, skip=("    ",))
if os.path.islink(f"{kd}/voices"): os.remove(f"{kd}/voices")
os.makedirs(f"{kd}/voices/english", exist_ok=True)   # (stand-ins for the Kindle's two voices: both offered)
for v in ("joanna", "salli"):
    for x in ("json", "mpa"): open(f"{kd}/voices/english/en_us_{v}24_a11y.{x}", "w").close()
said = f"{tmp}/said.txt"
tts = f"{kd}/bin/rossini-tts"
open(tts, "w").write(f"""#!/bin/sh
env | grep '^TTS_' | sed 's/^/env /' >> '{said}'
echo ready
while read l; do
	echo "$l" >> '{said}'
	set -- $l
	case $1 in say|sayc) echo "start $2"; echo "end $2" ;; esac
done
""")
os.chmod(tts, 0o755)
fifo, log = f"{tmp}/in", f"{home}/logs/kapps.txt"
os.mkfifo(fifo)
env = dict(os.environ, KAPPS_HOME=home, KAPPS_DIR=kd, ROSSINI_SECRETS=f"{tmp}/sec", KAPPS_STORAGE_TEST="1",
           KAPPS_LOG=log, KAPPS_INPUT=fifo, KAPPS_SCREEN="1072x1448@300")
p = subprocess.Popen([host, "chat"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out, cs = open(fifo, "w"), [99990000000]
def tap(x, y, wait=0.8):
    for what in ("down", "up"):
        cs[0] += 5; out.write(f"{cs[0]} {what} {round(x*1072/758)} {round(y*1072/758)} 0 0\n"); out.flush(); time.sleep(0.08)
    time.sleep(wait)
def logged(s): return s in open(log).read()
def lines(): return open(said).read() if os.path.exists(said) else ""
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
time.sleep(2)
tap(141, 212)                     # the Agent's home: New chat (its first card)
check("a chat open", logged("open bookchat"))
tap(242, 44)                      # read aloud on (the 🗣 right of "Agent": "Bot" until 2026-11-30)
tap(297, 44)                      # its ▾: the card
check("the card", logged("open bookchat_speed"))
tap(250, 276)                     # Voice ›
check("the picker", logged("open voice-pick"))
tap(290, 196, 1.5)                # Salli
conf = open(f"{home}/config/bot-voice.conf").read() if os.path.exists(f"{home}/config/bot-voice.conf") else ""
check("Salli kept", "voice=kindle:salli" in conf)
check("Salli's sample: a say, in her voice", "\nsay " in lines() and "Hello! This is how" in lines() and "env TTS_VOICE=" in lines() and "salli24" in lines().split("env TTS_VOICE=")[-1].split("\n")[0])
tap(113, 400, 1.5)                # George
conf = open(f"{home}/config/bot-voice.conf").read()
check("George kept", "voice=bm_george" in conf)
s = lines()
check("George's sample: a sayc in bm_george", "sayc " in s and " bm_george 1.00 Hello! This is how" in s)
check("with the Studio and the Bot's folder", "env TTS_CLOUD_URL=http://127.0.0.1:9/v1/audio/speech" in s
      and f"env TTS_CLOUD_DIR={home}/cache/bot-voice" in s)
p.terminate(); p.wait()
shutil.rmtree(tmp)
print("all as expected" if all(ok) else "NOT as expected")
