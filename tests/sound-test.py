#!/usr/bin/env python3
"""
tests/sound-test.py — sound, and the headset's button (docs/device-contract.md, "Sound" and "The headset's button"):
cyberslate-host against the real cyberslate-powerd-host and a stand-in Bluetooth daemon, whose events are the
headset's buttons (a press: `event media N play|pause`, and of Next and Prev `next|prev`; a hold: `event button N
voice`). The player, the recorder, Pink Noise's maker of sounds and the daemon's sound socket are each stood in for
here by something that writes down what it is told.
  Sound. Nothing makes a sound by itself: the slate up with a headset and a last played, and Audio opened with an
  episode in its player, play nothing; a headset that went while it played and is back plays nothing. There is no
  microphone without a headset: in standby the left button held says so, and no recorder starts, and so it is with
  no Bluetooth daemon at all. Audio stops when its app is left (on its own list it plays on; on Home it has stopped),
  and goes on through standby, past the time a standby lasts. A tap on a player's ⏯ is heard: the player's click.
  The headset's button. A press pauses and plays what is in the player, awake and in standby, Pink Noise's sounds as
  an episode, and with nothing in a player it plays the last played; a hold opens a recording at once, over the app
  in front: the recorder runs before Journal is up.
  The player's own. A headset's Next and Prev skip by the player's seconds; its sleep timer is set from a card.
Usage: python3 -I tests/sound-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, socket, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
sys.argv = [sys.argv[0], HOST]
sys.path.insert(0, os.path.join(ROOT, "tests"))
from drive import Slate, make_cs_dir
from powerd_fixture import check, ok

if not os.path.exists(HOST):
    print("no cyberslate-host: not run")
    sys.exit(0)

tmp = tempfile.mkdtemp(prefix="sound-")
# the player: it says a headset is there, writes down what it is told, and says on what the test gives it to say
open(f"{tmp}/play", "w").write(f"""#!/bin/sh
: >> "{tmp}/say"; tail -n 0 -f "{tmp}/say" & T=$!
trap 'kill $T 2>/dev/null' EXIT
echo ready; echo "out 1 Test Buds"
while IFS= read -r line; do
  echo "$line" >> "{tmp}/play.log"
  set -- $line
  case "$1" in go) echo "file $2 600000"; echo "pos $2 $3" ;; quit) exit 0 ;; esac
done
""")
# the recorder: it writes down how it was started, listens, and ends when told to
open(f"{tmp}/mic", "w").write(f"""#!/bin/sh
echo "$1" >> "{tmp}/mic.log"
sleep 0.2; echo rec
while read l; do case "$l" in stop|sent) break ;; esac; done
echo "done 1.0"
""")
# Pink Noise's maker of sounds, which the shell takes from its own folder's bin: that folder without the slate's programs
DIR = make_cs_dir(f"{tmp}/dir", skip=("bin",))
os.mkdir(f"{DIR}/bin")
open(f"{DIR}/bin/cyberslate-noise", "w").write(f"""#!/bin/sh
echo ready; echo "out 1 Test Buds"
while IFS= read -r line; do echo "$line" >> "{tmp}/noise.log"; done
""")
for f in ("play", "mic", "dir/bin/cyberslate-noise"): os.chmod(f"{tmp}/{f}", 0o755)
rd = lambda f: open(f"{tmp}/{f}").read() if os.path.exists(f"{tmp}/{f}") else ""
told, mic, noise = lambda: rd("play.log"), lambda: rd("mic.log"), lambda: rd("noise.log")
def say(line):
    with open(f"{tmp}/say", "a") as f: f.write(line + "\n")

sent = []   # what is sent to the daemon's sound socket (the slate's own clicks), in bytes
srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
srv.bind(f"{tmp}/pcm"); srv.listen(2)
def heard():
    while True:
        try: c, _ = srv.accept()
        except OSError: return
        while True:
            b = c.recv(65536)
            if not b: break
            sent.append(len(b))
threading.Thread(target=heard, daemon=True).start()

BUDS = [{"addr": "AA:BB:CC:DD:EE:FF", "conn": 1, "a2dp": 1, "hfp": 1, "vol": 60, "batt": 80, "name": "Test Buds"}]
EPISODE = "The North Wall"   # (the seed's; the last played)
STANDBY_MS = 1000           # (a standby with nothing staying it lasts this long, where a check is about that)
SLEEP, MINI_PLAY = 72, 61   # (controls with no words: the player's moon, app_audiobooks.c's HOT_SLEEP; its list's ⏯, abook.h)


def slate(app, headset=True, standby_ms=60000, btd=True, env=None):
    """The shell on the real power daemon and a stand-in Bluetooth daemon (a headset connected, or Bluetooth on and
    nothing connected; btd=False: no Bluetooth daemon at all, its socket is not there), no Wi-Fi; touches as the
    touchscreen's own events, so the daemons' events are heard"""
    s = Slate(app, host=HOST, powerd="real", evdev=True, wait=0.5,
              daemons=dict(bt_state=2 if headset else 1, bt_slots=BUDS if headset else [], wifi_radio=0, wifi_state="DISCONNECTED"),
              powerd_env={"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": str(standby_ms), "CYBERSLATE_POWERD_SLEEP_PREP_MS": "600"},
              files={"config/startup.conf": "start=apps\n", "journal/settings.conf": "brief=0\n",
                     "config/lastplay": f"podcasts\ta077d29a85bb69e5\t{EPISODE}\tMosses\t\n"},
              env={"CYBERSLATE_PLAY_CMD": f"{tmp}/play", "CYBERSLATE_MIC_CMD": f"{tmp}/mic", "CYBERSLATE_BTD_PCM": f"{tmp}/pcm",
                   "CYBERSLATE_PAGEKEYS": "1", "CYBERSLATE_SSH_PID": "/nonexistent/no-sshd.pid",
                   **({} if btd else {"CYBERSLATE_BTD_SOCK": f"{tmp}/no-btd.sock"}), **(env or {})})
    s.up = s.wait_log("loaded ", 6.0) and s.wait_log("standby: stayed by", 4.0)
    return s


def press(s, what): s.md.push_btd(f"event media 1 {what}")   # (a button of the headset's pressed: the daemon's word)
def hold(s): s.md.push_btd("event button 1 voice")           # (… and held)
def tells(n, text, secs=3.0): return s.wait_for(lambda: told()[n:] == text, secs)   # (the player told just that since N)
def standby(s): return "state=standby " in s.d.cmd("status")
def shows(s, word): return s.wait_for(lambda: word in s.seen().words())   # (WORD is a text on the screen, the whole of one)


try:
    # ---- 1. a player: nothing by itself, the headset's press, standby, the app left ----
    s = slate("apps", standby_ms=STANDBY_MS)
    try:
        s.press("Audio", wait=0.2)
        check("1a. nothing makes a sound by itself: the slate up with a headset, Audio opened with an episode in its player",
              s.up and s.wait_sees(EPISODE) and s.wait_log("podcasts: in the player") and told() == "" and sent == []
              and "audio" not in s.logtext().split("stayed by")[-1].split("\n")[0], told() + str(sent) + s.logtext()[-300:])
        s.mark(); s.press(EPISODE, wait=0.2)
        playing = s.wait_for(lambda: told().endswith("go 0 0\n")) and s.wait_log("stayed by audio", 4.0, since=True)
        n = len(told())
        say("out 0")
        gone = tells(n, "pause\n") and s.wait_log("open audiobook_headphones", since=True)
        s.mark(); say("out 1 Test Buds")
        check("1b. … nor a headset that went while it played, and is back: paused, and it stays so",
              playing and gone and s.wait_log("headphones connected", since=True) and not s.wait_for(lambda: told()[n:] != "pause\n", 1.5),
              told()[n:] + s.since()[-300:])
        press(s, "play"); played = tells(n, "pause\nresume\n")
        press(s, "pause"); paused = tells(n, "pause\nresume\npause\n")
        press(s, "play")
        check("1c. a press of the headset's button plays, pauses, and plays again", played and paused and tells(n, "pause\nresume\npause\nresume\n"), told()[n:])
        n, went, skips = len(told()), "", []
        for what, to, at in (("next", 30000, "0:30"), ("next", 60000, "1:00"), ("prev", 30000, "0:30"), ("prev", 0, "0:00")):
            press(s, what); went += f"go 0 {to}\n"
            skips.append(tells(n, went) and shows(s, at))
        check("1c2. the headset's Next and Prev skip in the player, by its 30 seconds: on twice and back twice, each shown, and no click is asked for",
              skips == [True] * 4, f"{skips} {told()[n:]!r}")
        s.mark(); n = len(told()); s.press_id(SLEEP, wait=0.3)
        card = s.wait_for(lambda: s.seen().screen == "audiobook_sleep") and all(s.sees(w) for w in ("Sleep timer", "Pauses the episode", "End of chapter"))
        s.press("15 min", wait=0.3)
        timed = s.wait_log("audiobooks: sleep timer 15 min", since=True) and s.wait_for(lambda: s.seen().screen == "audiobook") and shows(s, "15")
        s.press_id(SLEEP, wait=0.3); left = s.wait_sees("Stops in 15 min")
        s.press("End of episode", wait=0.3)
        check("1c3. the player's sleep timer is set from its card: 15 minutes, shown on its button and in the card, and off again; the episode plays on",
              card and timed and left and s.wait_log("audiobooks: sleep timer End of episode", since=True) and s.seen().screen == "audiobook"
              and "15" not in s.seen().words() and "pause" not in told()[n:], f"{card} {timed} {left} {told()[n:]!r} {s.since()[-300:]}")
        s.mark(); n = len(told()); s.power(wait=0)
        there = s.wait_state("standby") and s.wait_log("open standby", since=True)
        check("1d. audio goes on through standby: past a standby's time the slate is in standby and the player was told nothing",
              there and not s.wait_for(lambda: not standby(s) or told()[n:], 2.5 * STANDBY_MS / 1000), s.d.cmd("status") + told()[n:])
        press(s, "pause"); paused = tells(n, "pause\n")
        press(s, "play")
        check("1e. in standby a press of the headset's button pauses and plays, and the slate stays in standby",
              paused and tells(n, "pause\nresume\n") and standby(s) and s.seen().screen == "standby", told()[n:] + s.d.cmd("status"))
        s.power(wait=0); awake = s.wait_state("active")
        s.mark(); n = len(told()); s.back()
        on_list = s.seen().screen == "audio" and not s.wait_for(lambda: told()[n:], 1.0)
        s.press_id(MINI_PLAY, wait=0.3); off = tells(n, "pause\nclick pause\n")
        s.press_id(MINI_PLAY, wait=0.3)
        check("1e2. a tap on the ⏯ beside what plays, on the list, pauses and plays, and each is heard in the headset: the player's click",
              on_list and off and tells(n, "pause\nclick pause\nresume\nclick play\n"), told()[n:])
        # (awake.c looks once a second: it has seen the episode play on before the app is left)
        s.wait_for(lambda: s.logtext().rsplit("hold: playing ", 1)[-1].startswith("on"))
        s.mark(); n = len(told()); s.back(wait=0.2)
        check("1f. audio stops when its app is left: on its list it plays on, on Home it has stopped",
              awake and on_list and tells(n, "pause\n") and s.wait_log("hold: playing off (stopped", 4.0, since=True)
              and s.seen().screen == "apps", told()[n:] + s.since()[-300:])
        s.mark(); n = len(told()); press(s, "play")
        check("1g. with nothing in a player, a press of the headset's button plays the last played",
              s.wait_log(f"the last played (the headphones' Play): podcasts a077d29a85bb69e5 ({EPISODE}), playing", since=True)
              and s.wait_for(lambda: told()[n:].endswith("go 0 0\n")), told()[n:] + s.since()[-300:])
    finally:
        s.close()

    s = slate("apps")
    try:
        s.power(wait=0); there = s.wait_state("standby") and s.wait_log("open standby")
        s.mark(); n = len(told()); press(s, "play")
        screens, end = set(), time.time() + 2.5
        while time.time() < end: screens.add(s.seen().screen)
        check("1h. in standby a press of the headset's button plays the last played, and the screen stays standby's face",
              there and told()[n:].endswith("go 0 0\n") and screens == {"standby"} and standby(s), str(screens) + s.since()[-300:])
    finally:
        s.close()

    # ---- 2. a hold of the headset's button, over an app (the to-do list, a page of Calendar's) ----
    s = slate("todo")
    try:
        up = s.up and s.wait_for(lambda: s.seen().screen == "calendar")
        s.mark(); hold(s)
        check("2. a hold of the headset's button opens a recording at once, over the app in front: the recorder runs before Journal is up",
              up and s.wait_log("record: listening", 5.0, since=True) and mic() == "record\n" and s.seen().screen == "journal"
              and 0 <= s.since().find("record: started at the press") < s.since().find("open journal")
              and "pyapp calendar: ended" not in s.since(), mic() + s.since()[-500:])
    finally:
        s.close()

    # ---- 3. no headset: Bluetooth on, nothing connected ----
    s = slate("apps", headset=False)
    try:
        s.power(wait=0); there = s.wait_state("standby") and s.wait_log("open standby")
        s.mark(); n = len(mic()); s.button("left", secs=1.4, wait=0.2)
        check("3. there is no microphone without a headset: in standby the left button held says so, and no recorder starts",
              s.up and there and s.wait_log("no microphone connected", since=True) and s.wait_sees("No microphone connected")
              and not s.wait_for(lambda: mic()[n:] or "open journal" in s.since(), 1.5), mic()[n:] + s.since()[-300:])
        s.power(wait=0); s.wait_state("active"); time.sleep(1.0)
        s.mark(); n = len(mic()); s.button("left", secs=1.4, wait=0.2)
        check("3b. … and awake the same: a short message, and neither Journal nor a recorder opens",
              s.wait_log("the left one held: a voice memo", since=True) and s.wait_log("no microphone connected", since=True)
              and s.wait_sees("No microphone connected") and not s.wait_for(lambda: mic()[n:] or "open journal" in s.since(), 1.5),
              mic()[n:] + s.since()[-300:])
    finally:
        s.close()

    s = slate("apps", btd=False)
    try:
        s.mark(); n = len(mic()); s.button("left", secs=1.4, wait=0.2)
        check("3c. … and with no Bluetooth daemon at all there is no headset: nothing stays a standby, the left button held says so, no recorder starts",
              s.up and s.logged("standby: stayed by nothing") and s.wait_log("no microphone connected", since=True)
              and s.wait_sees("No microphone connected") and not s.wait_for(lambda: mic()[n:] or "open journal" in s.since(), 1.5)
              and s.md.btd_cmds == [], mic()[n:] + str(s.md.btd_cmds) + s.logtext()[-400:])
    finally:
        s.close()

    # ---- 4. Pink Noise, the other player: sounds its own program makes ----
    s = slate("pinknoise", env={"CYBERSLATE_DIR": DIR})
    try:
        s.mark(); s.press("Rain", wait=0.2)
        playing = s.wait_for(lambda: noise().endswith("play\n")) and s.wait_log("pinknoise: playing 1 sound", since=True)
        n = len(noise()); press(s, "pause"); paused = s.wait_for(lambda: noise()[n:] == "pause\n")
        press(s, "play")
        check("4. Pink Noise too: a press of the headset's button pauses its sounds and plays them again, and no click is asked for",
              s.up and playing and paused and s.wait_for(lambda: noise()[n:].endswith("play\n")) and "click" not in noise()[n:],
              noise()[n:] + s.since()[-300:])
    finally:
        s.close()
finally:
    say("bye"); srv.close()   # (a player's `tail` that outlived it ends at its next line)
    shutil.rmtree(tmp, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
