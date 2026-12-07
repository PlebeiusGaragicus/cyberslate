#!/usr/bin/env python3
"""
tools/butler-voice-test.py — talking in the Agent's chat (2026-12-04 evening: one chat, typed or talked; Voice mode's
own setup screen went), on the Mac by real taps. Stand-ins in KAPPS_DIR/bin: rossini-tts (the samples) and
rossini-butler (the call: records its arguments and what it's sent, says `state listening`, a question and a long
answer, `heard` for each `pause`); a stand-in Studio key (config/voice.env); KAPPS_FAKE_IP for Wi-Fi.
Checked: the Agent's home has one New chat (no Voice mode card); in a new chat the voice ▾ is in the header (read aloud
off) and its card's speed is kept; a conversational mode (a style), the model (the Studio's card) and a set of tools set there;
Talk beside the box: the call rings with the chat's model, the Agent's voice and speed, --long (Short replies off), the
style in its prompt and the sets of tools chosen; in the call the voice ▾ in the header changes its speed (`speed`),
Push to talk is a small button at the foot (`ptt 1`, kept), the glyph held twice (`talk`, `pause`: one bubble),
Send (`send`); ‹ End: back in the chat, its box under what was said (the chat file: both turns); Talk again: the same
chat talked on (its lines shown, the call told it).
Usage: python3 -I tools/butler-voice-test.py [BUILD_DIR/rossini-host] [SHOT_DIR]   (SHOT_DIR: the screens as PNGs)
"""
import os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/rossini/rossini-host"
shots = sys.argv[2] if len(sys.argv) > 2 else None
tmp = tempfile.mkdtemp(); seed, kd = f"{tmp}/seed", f"{tmp}/kd"
shutil.copytree(f"{ROOT}/tools/shots-seed", seed)
# (VOICE_URL: this Mac's discard port. Without it the picker asked the REAL api.abvstudio.net for its voices with the
# stand-in key: a 401 a run, and five 401s in five minutes ban the home's address at the VPS for an hour (it happened
# twice on 2026-12-01: NOTES).)
open(f"{seed}/config/voice.env", "w").write("API_KEY=stand-in-key\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n")
os.makedirs(f"{kd}/bin")
import drive as _dr; _dr.make_kapps_dir(bin, ROOT, skip=("    ",))
said, call = f"{tmp}/said.txt", f"{tmp}/call.txt"
open(f"{kd}/bin/rossini-tts", "w").write(f"""#!/bin/sh
env | grep '^TTS_' | sed 's/^/env /' >> '{said}'
echo ready
while read l; do
	echo "$l" >> '{said}'
	set -- $l
	case $1 in say|sayc) echo "start $2"; echo "end $2" ;; esac
done
""")
open(f"{kd}/bin/rossini-call", "w").write(f"""#!/bin/sh
echo "args $*" >> '{call}'
[ "$4" = --prompt ] && cat "$5" > '{call}.prompt'
for a in "$@"; do [ "$t" = 1 ] && cat "$a" > '{call}.tools'; t=; [ "$a" = --tools ] && t=1; done
echo "state listening"
echo "you What time is it?"
echo "agent It's half past ten."
echo "agent Anything else?"
i=1; while [ $i -le 30 ]; do echo "agent This is sentence $i of a long answer that goes past the foot of the screen."; i=$((i+1)); done
echo "agent The end."
{{ while :; do echo "wave 99 8 6 16 30 43 54 89 93 51 71 96 99 77 54 26 20 16 7 6 3"; sleep 0.18; echo "wave 19 13 10 11 19 11 18 17 13 12 14 12 15 13 15 13 10 9 13 18 13"; sleep 0.18; done & }}
while read l; do
	echo "in $l" >> '{call}'
	[ "$l" = end ] && break
	[ "$l" = talk ] && echo "state hearing"
	[ "$l" = pause ] && {{ n=$((n+1)); echo "state listening"; echo "heard Held phrase $n."; }}
	[ "$l" = send ] && {{ if [ -n "$n" ]; then echo "state thinking"; echo "agent Got both."; echo "state listening"; n=; else echo unheard; echo "state listening"; fi; }}
done
kill $!
echo ended
""")
for f in ("rossini-tts", "rossini-call"): os.chmod(f"{kd}/bin/{f}", 0o755)
open(f"{seed}/config/bot-voice.conf", "w").write("voice=bm_daniel\nrate=2\n")   # (the Agent's voice: Daniel, 1×)
s = Slate("chat", host=host, seed=seed, env=dict(KAPPS_DIR=kd, KAPPS_FAKE_IP="10.0.0.5"))
open(f"{s.home}/touchlog", "w").close()   # (the touch recorder: every refresh in logs/touch.txt; looked for every 2 s)
time.sleep(2.2)
def upds():   # the refreshes so far: [waveform, ("flash",) "x,y", "WxH", …]
    try: return [l.split("upd #", 1)[1].split()[1:] for l in open(f"{s.home}/logs/touch.txt") if "upd #" in l]
    except OSError: return []
def read(p): return open(p).read() if os.path.exists(p) else ""
def conf(): return read(f"{s.home}/config/butler.conf")
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
def shot(n):
    if shots: os.makedirs(shots, exist_ok=True); s.shot(f"{shots}/{n}.png")
def cfg(n): return read(f"{s.home}/config/{n}").strip()
shot("talk-1-home")
check("the home: one New chat, no Voice mode card", s.logged("open bookchat_home"))
s.tap(379, 210, 1.2)              # New chat
check("a new chat", s.logged("open bookchat"))
s.tap(300, 946, 1.0); s.tap(697, 868, 1.0)   # the box (the keyboard up), then backspace with nothing typed (ticket #159)
check("backspace with nothing to delete puts the keyboard away", s.logged("keyboard: put away"))
s.tap(300, 946, 1.0); s.tap(200, 868, 0.8); s.tap(379, 300, 1.0)   # the keyboard again, a letter, a tap on the blurred options
check("a tap on the blurred options puts the keyboard away, the letter kept",
      s.logged("a tap on the blurred options") and s.logtext().count("keyboard: put away") == 1)
s.tap(300, 946, 1.0); s.tap(697, 868, 0.8); s.tap(697, 868, 1.0)   # back: the letter deleted, then backspace again hides
check("…then backspace deletes it, and again puts the keyboard away", s.logtext().count("keyboard: put away") == 2)
s.tap(294, 44, 1.0)               # the voice ▾ in the header (read aloud off: there all the same)
check("the voice card", s.logged("open bookchat_speed"))
s.tap(381, 176, 1.0)              # its + : 1.2×
check("the speed kept (rate=3: 1.2×)", "rate=3" in read(f"{s.home}/config/bot-voice.conf"))
s.tap(700, 700, 0.8)              # a tap beside the card closes it
s.tap(675, 555, 1.0)              # Conversational modes: More › (after the six shown, two rows: 2026-12-05)
check("all the modes on a card", s.logged("open bookchat_modes"))
s.tap(419, 569, 1.0)              # Socratic, among them
check("the mode (a skill file) kept, for this new chat (not config/'s: #180)", s.logged("bookchat: the mode socratic") and cfg("mode") == "")
s.tap(552, 182, 1.0)              # the model's Studio half (the options from the top)
s.tap(379, 461, 1.0)              # its first: Open Model Large
check("the model kept", cfg("model") in ("", "open-model-large"))
s.hold(535, 308, 1.0, 1.0)        # Thinking: High, by a long press (2026-12-04: "it often took several taps")
check("a long press on a thinking level is its tap", s.logged("bookchat: thinking high"))
s.swipe(378, 308, 378, 326, 1.0, steps=3)   # … Medium, by a tap that moved a little
check("a tap that moves a little is still its tap", s.logged("bookchat: thinking medium"))
s.tap(559, 407, 1.0)              # a set of tools off: Generative UI
check("a set of tools off: kept", s.logged("bookchat: tools views off"))
shot("talk-2-chat")
s.tap(697, 946, 1.5)              # Talk, right of Send
a = read(call)
check("Talk: the call rings", "args " in a and s.logged("open butler"))
check("…with the chat's model, the Agent's voice and speed, long replies",
      "args open-model-large bm_daniel 1.20" in a and "--long" in a)
check("…the style in its prompt, the tools without the set turned off",
      "This conversation's mode is Socratic" in read(call + ".prompt") and '"show"' not in read(call + ".tools") and '"web_search"' in read(call + ".tools"))
time.sleep(1.5)
a2 = [u for u in upds() if u[0] == "A2"]
check("the mic's glyph moves: its row alone, in A2 (%d frames)" % len(a2), "--wave" in a and len(a2) >= 3 and len({" ".join(u[1:3]) for u in a2}) == 1)
shot("talk-3-call")
s.tap(250, 44, 1.0)               # the voice ▾ in the call's header, after ‹ End
check("…its card", s.logtext().count("open bookchat_speed") >= 2)
s.tap(337, 176, 1.0)              # + : 1.4×
check("+ in the call: `speed 1.40` sent", "in speed 1.40" in read(call))
s.tap(100, 700, 0.8)              # beside the card: closed
s.tap(633, 865, 1.0)              # Push to talk: a small button at the foot's right
check("push to talk: `ptt 1` to the call, kept", "in ptt 1" in read(call) and "ptt=1" in conf())
shot("talk-4-ptt")
s.tap(650, 946, 1.0)              # Send with nothing said: nothing
check("Send with nothing held: nothing sent", "in send" not in read(call))
s.hold(250, 946, 1.0, 1.2)        # the glyph held, then let go
check("held: `talk`, let go: `pause`", "in talk\nin pause" in read(call))
s.hold(250, 946, 0.8, 1.2)        # again
check("…twice, both phrases' words in one bubble of yours", read(call).count("in pause") == 2 and s.logged("butler: held: Held phrase 2."))
shot("talk-5-held")
s.tap(650, 946, 1.5)              # Send
check("Send: `send`", "in send" in read(call))
s.tap(60, 44, 2.0)                # ‹ End
check("ended: back in the chat", "in end" in read(call) and s.logged("bookchat: back from the call"))
shot("talk-6-back")
import glob, json
def voice_chats(): return sorted(glob.glob(f"{s.home}/chats/*.voice"))
v1 = voice_chats()
cur = f"{s.home}/chats/current.jsonl"
lines = [json.loads(l) for l in read(cur).splitlines()]
check("the chat in front holds the call (marked talked when it is filed)", lines[:1] == [{"role": "user", "content": "What time is it?"}]
      and {"role": "user", "content": "Held phrase 1. Held phrase 2."} in lines and {"role": "assistant", "content": "Got both."} in lines)
s.tap(697, 946, 1.5)              # Talk again: the same chat talked on
check("Talk again: the chat talked on", s.logged("talked on") and read(call).count("args ") == 2)
s.tap(60, 44, 2.0)                # ‹ End
check("…and back again", s.logtext().count("bookchat: back from the call") == 2)
s.close()
shutil.rmtree(tmp)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
