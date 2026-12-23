#!/usr/bin/env python3
"""
tests/control-center-test.py — what the control center shows for a headset (src/shell/status.c; the headset's row is
src/shell/headset.c's) and for a network the slate hosts: cyberslate-host against stand-in daemons
(tests/mock_daemons.py), Bluetooth's with a headset connected or with none, and a last played kept. The control center
is the header's status, tapped.
  No headset (Bluetooth on and nothing connected, then off): no row for a headset, and none for what was last played.
  A headset connected: Bluetooth's tile names it, and its row has its name, its battery as the headset tells it (a
  level, low, charging) and a volume, whose + and − ask the daemon for a step each way from the volume the headset
  told; a tap on the bars between them asks nothing, and a headset that tells no volume has none to step. Above it is
  what was last played.
  The headset going while the control center is open takes both rows away and leaves it open: a tap where they were
  is under it now, and closes it. The headset back, they are back, and the last played's row opens Audio with it in
  the player, where nothing plays.
  A network of the slate's own up for a screen's page (Audiobooks › + › Direct Wi-Fi hotspot, src/runtime/ownnet.c, on
  a stand-in hostnet.sh): the Wi-Fi tile names who hosts it, and its switch asks in a card before anything is done.
  Cancel leaves the network up; End it stops it as its host does, the Wi-Fi daemon is never told off, and the host's
  screen says why its page is gone.
Usage: python3 -I tests/control-center-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
sys.path.insert(0, os.path.join(ROOT, "tests"))
from drive import Slate

if not os.path.exists(HOST):
    print("no cyberslate-host: not run")
    sys.exit(0)

ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-400:]))

tmp = tempfile.mkdtemp(prefix="control-center-")
# the player: it says a headset is there and writes down what it is told (nothing, unless something is played)
open(f"{tmp}/play", "w").write(f'#!/bin/sh\necho ready; echo "out 1 Test Buds"\nwhile IFS= read -r line; do echo "$line" >> "{tmp}/play.log"; done\n')
os.chmod(f"{tmp}/play", 0o755)
def played(): return open(f"{tmp}/play.log").read() if os.path.exists(f"{tmp}/play.log") else ""

BUDS = {"addr": "AA:BB:CC:DD:EE:FF", "conn": 1, "a2dp": 1, "hfp": 1, "vol": 60, "batt": 80, "chg": 0, "name": "Test Buds"}
NONE = {"addr": "-", "conn": 0, "a2dp": 0, "hfp": 0, "vol": -1, "batt": -1, "chg": 0, "name": "-"}
EPISODE, SHOW = "The North Wall", "Podcasts · Mosses"   # (the last played, as its row says it)
STATUS = 9003                                           # the header's status, which has no words (src/toolkit/ui.h)
PLAY, PLAYROW, VOL_DOWN, VOL_UP, HEAD = 17, 18, 320, 321, 322   # status.c's: the last played's ⏯ and row; the headset's − and +, and its row
WIFI = 1                                                # … and the Wi-Fi tile's switch (HOT_P_WIFI)
ADD = 62                                                # src/apps/audio/app_audiobooks.c: the library's + (HOT_ADD)
ROWS = {PLAY, PLAYROW, VOL_DOWN, VOL_UP, HEAD}


def slate(headset=True):
    """The shell at Apps on stand-in daemons: Bluetooth on with a headset connected, or with nothing connected; no Wi-Fi;
    a last played kept; touches as the touchscreen's own events, so the daemons' events are heard"""
    s = Slate("apps", host=HOST, evdev=True, wait=0.5,
              daemons=dict(bt_state=2 if headset else 1, bt_slots=[BUDS] if headset else [], wifi_radio=0, wifi_state="DISCONNECTED"),
              files={"config/startup.conf": "start=apps\n", "config/lastplay": f"podcasts\ta077d29a85bb69e5\t{EPISODE}\tMosses\t\n"},
              env={"CYBERSLATE_PLAY_CMD": f"{tmp}/play"})
    s.up = s.wait_log("loaded ", 6.0)
    return s


def opened(s):
    s.press_id(STATUS, wait=0.3)
    return s.wait_for(lambda: s.seen().screen == "status")


def rows(v): return ROWS & {h[0] for h in v.hots if h[5] == "status"}   # (which of the two rows' controls the control center drew)


def says(v, id, *words):
    """The row of the control center whose control is ID has each of WORDS as a text in it"""
    r = next((h for h in v.hots if h[0] == id and h[5] == "status"), None)
    there = [t[4] for t in v.texts if r and r[1] <= t[0] < r[1] + r[3] and r[2] <= t[1] < r[2] + r[4]]
    return bool(words) and all(w in there for w in words)


def tile(v, name):
    """What the tile NAME says: the line under its name"""
    x, y = next(((t[0], t[1]) for t in v.texts if t[4] == name), (-1e9, -1e9))
    return next((t[4] for t in v.texts if abs(t[0] - x) < 1 and 0 < t[1] - y < 60), "")


def bluetooth(v): return tile(v, "Bluetooth")
def wifi(v): return tile(v, "Wi-Fi")


def tells(s, state=None, **slot):
    """The headset is other than it was: the daemon's first slot has SLOT (and Bluetooth is in STATE, 0 off, 1 on, 2
    connected), and the daemon says so to who listens, in the real one's words"""
    d = s.md.bt_slots[0]
    d.update(slot)
    s.md.push_btd(f"event slot 1 {d['addr']} conn={d['conn']} a2dp={d['a2dp']} hfp={d['hfp']} vol={d['vol']} batt={d['batt']} chg={d['chg']} {d['name']}")
    if state is not None:
        s.md.bt_state = state
        s.md.push_btd(f"event state {('OFF', 'ON', 'CONNECTED')[state]} nconn={d['conn']}")


def asked(s): return [c for c in s.md.btd_cmds if c.startswith("volume")]   # (the volumes the shell asked of the daemon)


try:
    # ---- 1. no headset ----
    s = slate(headset=False)
    try:
        there = opened(s) and s.wait_for(lambda: bluetooth(s.seen()) == "On"); v = s.seen()
        on = not rows(v) and EPISODE not in v.words()
        s.mark(); tells(s, state=0)
        off = s.wait_log("bluetooth: btd says off", since=True) and s.wait_for(lambda: bluetooth(s.seen()) == "Off")
        v = s.seen()
        check("1. no headset, Bluetooth on and then off: the control center has no row for a headset and none for what was last played",
              s.up and there and on and off and not rows(v) and EPISODE not in v.words() and v.screen == "status",
              f"{there} {on} {off} {rows(v)} {bluetooth(v)!r} {s.since()[-300:]}")
    finally:
        s.close()

    # ---- 2. a headset connected ----
    s = slate()
    try:
        there = opened(s) and s.wait_for(lambda: says(s.seen(), HEAD, "Test Buds")); v = s.seen()
        check("2a. a headset connected: Bluetooth's tile names it; its row has its name, its battery and a volume; above it is what was last played",
              s.up and there and bluetooth(v) == "Test Buds" and says(v, HEAD, "Test Buds", "80%") and rows(v) == ROWS
              and says(v, PLAYROW, EPISODE, SHOW) and v.hot(PLAYROW)[1] < v.hot(HEAD)[1], f"{bluetooth(v)!r} {rows(v)} {v.words()[-12:]}")
        s.mark(); s.press_id(VOL_UP, wait=0.2); up = s.wait_for(lambda: asked(s) == ["volume 1 68"])
        s.md.bt_slots[0]["vol"] = 68   # (the headset has it: the stand-in keeps no volume that is asked of it)
        s.press_id(VOL_DOWN, wait=0.2); down = s.wait_for(lambda: asked(s) == ["volume 1 68", "volume 1 60"])
        s.md.bt_slots[0]["vol"] = 60
        a, b = v.hot(VOL_DOWN), v.hot(VOL_UP)
        s.tap((a[0] + b[0]) / 2, a[1], wait=0.2)   # (the bars between them)
        check("2b. the volume's + and − ask the daemon for a step each way, from the volume the headset told; a tap on the bars between asks nothing",
              up and down and not s.wait_for(lambda: len(asked(s)) > 2 or s.seen().screen != "status", 1.0)
              and "headset: slot 1 volume 68 of 127" in s.since(), f"{asked(s)} {s.seen().screen} {s.since()[-300:]}")
        tells(s, batt=12); low = s.wait_for(lambda: says(s.seen(), HEAD, "12% · Low"))
        tells(s, chg=1); charging = s.wait_for(lambda: says(s.seen(), HEAD, "12% · Charging"))
        tells(s, vol=-1); mute = s.wait_for(lambda: rows(s.seen()) == {PLAY, PLAYROW, HEAD})
        check("2c. the battery is shown as the headset tells it, low and charging; a headset that tells no volume has none to step",
              low and charging and mute and says(s.seen(), HEAD, "Test Buds"), f"{low} {charging} {mute} {rows(s.seen())} {s.seen().words()[-6:]}")
        at = v.hot(HEAD)   # (where the headset's row is)
        s.mark(); tells(s, state=1, **NONE)
        gone = s.wait_for(lambda: not rows(s.seen())); v = s.seen()
        still = v.screen == "status" and bluetooth(v) == "On" and EPISODE not in v.words()
        s.tap(*at, wait=0.2)
        check("2d. the headset going while the control center is open takes both rows away and leaves it open; a tap where they were closes it",
              gone and still and s.wait_for(lambda: s.seen().screen == "apps") and "the last played" not in s.since() and "open audio" not in s.since(),
              f"{gone} {still} {s.seen().screen} {s.since()[-300:]}")
        s.mark(); tells(s, state=2, **BUDS)
        back = opened(s) and s.wait_for(lambda: rows(s.seen()) == ROWS and says(s.seen(), HEAD, "Test Buds", "80%") and says(s.seen(), PLAYROW, EPISODE, SHOW))
        s.press_id(PLAYROW, wait=0.2)
        check("2e. the headset back, both rows are back; the last played's row opens Audio with it in the player, and nothing plays",
              back and s.wait_log(f"the last played (the control center): podcasts a077d29a85bb69e5 ({EPISODE})", since=True)
              and s.wait_log(f"podcasts: in the player: {EPISODE}", since=True) and s.wait_for(lambda: s.seen().screen == "audio")
              and not s.wait_for(played, 1.0),
              f"{back} {s.seen().screen} {played()!r} {s.since()[-300:]}")
    finally:
        s.close()

    # ---- 3. a network of the slate's own, hosted for a screen's page ----
    run = f"{tmp}/hostnet"; os.mkdir(run)
    open(f"{tmp}/hostnet.sh", "w").write(f'''#!/bin/sh
echo "$*" >> {tmp}/hostnet.calls
case "$1" in
start) echo up > {run}/state; echo "on CyberSlate-TEST k7mq2xh9ra 127.0.0.1" ;;
stop) rm -f {run}/state; echo off ;;
esac
''')
    def calls(): return open(f"{tmp}/hostnet.calls").read().splitlines() if os.path.exists(f"{tmp}/hostnet.calls") else []
    def left(s): return os.path.exists(f"{run}/state") and len(calls()) == 1 and "off" not in s.md.netd_cmds   # (up, and nothing asked of it)
    s = Slate("audiobooks", host=HOST, evdev=True, wait=0.5,
              daemons=dict(bt_state=1, bt_slots=[], wifi_radio=1, wifi_state="DISCONNECTED"),
              env={"CYBERSLATE_HOSTNET": f"{tmp}/hostnet.sh", "HOSTNET_RUN": run, "CYBERSLATE_ALL_APPS": "1"})
    try:
        up = s.wait_log("loaded ", 6.0) and s.wait_for(lambda: s.seen().hot(ADD))
        s.press_id(ADD, wait=0.3); s.wait_for(lambda: s.seen().screen == "audiobook_source")
        s.press("Direct Wi-Fi hotspot", wait=0.3)
        hosted = s.wait_log("ownnet: up for audiobooks", 6.0) and s.wait_sees("CyberSlate-TEST")
        there = opened(s) and s.wait_for(lambda: wifi(s.seen()) == "Audiobooks")
        check("3a. the slate hosting a network for Audiobooks' page: the Wi-Fi tile names who hosts it",
              up and hosted and there and left(s), f"{up} {hosted} {there} {wifi(s.seen())!r} {calls()} {s.md.netd_cmds}")
        s.mark(); s.press_id(WIFI, wait=0.3)
        asks = s.wait_for(lambda: s.seen().screen == "confirm"); v = s.seen()
        check("3b. a tap on its switch asks in a card, which names the host: nothing is told the Wi-Fi daemon, and the network is up",
              asks and v.has("End the slate's network?") and v.has("Audiobooks is using it") and v.has("Cancel") and v.has("End it")
              and left(s), f"{asks} {v.words()[-6:]} {calls()} {s.md.netd_cmds}")
        s.press("Cancel", wait=0.3)
        back = s.wait_for(lambda: s.seen().screen == "status")
        check("3c. Cancel leaves it up: the control center as it was, the tile naming the host still",
              back and not s.wait_for(lambda: not left(s), 1.0) and wifi(s.seen()) == "Audiobooks" and "network ended" not in s.since(),
              f"{back} {wifi(s.seen())!r} {calls()} {s.md.netd_cmds} {s.since()[-300:]}")
        s.press_id(WIFI, wait=0.3); again = s.wait_for(lambda: s.seen().screen == "confirm")
        s.press("End it", wait=0.3)
        ended = s.wait_log("ownnet: stopped (audiobooks)", since=True) and s.wait_for(lambda: calls()[1:] == ["stop ownnet"] and not os.path.exists(f"{run}/state"))
        tells = s.wait_for(lambda: s.seen().screen == "status" and wifi(s.seen()) != "Audiobooks") and "off" not in s.md.netd_cmds
        s.press_id(WIFI, wait=0.3)   # (the switch is Wi-Fi's own again: no card)
        own = s.wait_for(lambda: "off" in s.md.netd_cmds) and s.seen().screen == "status"
        s.tap(512, 600, wait=0.3)    # (under the control center: it closes)
        check("3d. End it ends it as its host does: the network's stop asked for, the Wi-Fi daemon not told off, and the host's screen says why; the switch is Wi-Fi's again",
              again and ended and tells and own and s.wait_for(lambda: s.seen().screen == "audiobook_add")
              and s.wait_sees("The slate's own network was ended at the control center."),
              f"{again} {ended} {tells} {own} {s.seen().screen} {calls()} {s.md.netd_cmds} {s.since()[-300:]}")
    finally:
        s.close()
finally:
    shutil.rmtree(tmp, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
