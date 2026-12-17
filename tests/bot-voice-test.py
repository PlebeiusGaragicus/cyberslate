#!/usr/bin/env python3
"""
tests/bot-voice-test.py — the Agent's read-aloud voice picker, on the Mac by real taps: read aloud on, its ▾ card,
Voice › (Read Along's picker), Salli, then George (a Studio voice). A stand-in cyberslate-tts (CYBERSLATE_DIR/bin, a shell
script) records the lines it's sent and its TTS_ settings; a stand-in Studio key (config/voice.env). Checked:
bot-voice.conf keeps the voice; Salli's sample is a `say` to a program started anew; George's a `sayc … bm_george`
with the Studio's URL and the Agent's own audio folder (cache/bot-voice).
Usage: python3 -I tests/bot-voice-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
tmp = tempfile.mkdtemp(); home, kd = f"{tmp}/home", f"{tmp}/kd"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True)
# (VOICE_URL: this Mac's discard port. Without it the picker asks the real api.abvstudio.net for its voices with the
# stand-in key: five 401s in five minutes ban this IP at the VPS for an hour.)
open(f"{home}/config/voice.env", "w").write("API_KEY=stand-in-key\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n")
os.makedirs(f"{kd}/bin")
import drive as _dr; _dr.make_cs_dir(kd, root, skip=("bin",))
if os.path.islink(f"{kd}/voices"): os.remove(f"{kd}/voices")
os.makedirs(f"{kd}/voices/english", exist_ok=True)   # (stand-ins for the Kindle's two voices: both offered)
for v in ("joanna", "salli"):
    for x in ("json", "mpa"): open(f"{kd}/voices/english/en_us_{v}24_a11y.{x}", "w").close()
said = f"{tmp}/said.txt"
tts = f"{kd}/bin/cyberslate-tts"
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
fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
os.mkfifo(fifo)
env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=kd, CYBERSLATE_SECRETS=f"{tmp}/sec", CYBERSLATE_STORAGE_TEST="1",
           CYBERSLATE_LOG=log, CYBERSLATE_INPUT=fifo, CYBERSLATE_SCREEN="1072x1448@300", CYBERSLATE_FAKE_IP="10.0.0.5")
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
tap(652, 330)                     # the Assistant home: Options › (Row 2 Right)
check("a chat open", logged("open bookchat"))
tap(315, 44)                      # read aloud on (the 🗣 right of "Assistant")
tap(365, 44)                      # its ▾: the card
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
