#!/usr/bin/env python3
"""
tests/standby-test.py — standby end to end (docs/device-contract.md, "The three states"): cyberslate-host against the
real cyberslate-powerd-host, the power button pressed on the daemon's key device, a finger on the shell's touchscreen.

Usage: python3 -I tests/standby-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
sys.argv = [sys.argv[0], HOST]
sys.path.insert(0, os.path.join(ROOT, "tests"))
from drive import Slate
from powerd_fixture import check, ok, rfile

if not os.path.exists(HOST):
    print("no cyberslate-host: not run")
    sys.exit(0)


def slate(powerd_env, app="apps", idle_s=None, evdev=True, **env):
    """The shell on the real power daemon; touches as the touchscreen's own events, which standby's closed input is
    about (EVDEV False: the front buttons and the daemon's lines as input lines)"""
    if idle_s: env["CYBERSLATE_IDLE_SLEEP_S"] = str(idle_s)
    s = Slate(app, host=HOST, powerd="real", evdev=evdev, wait=0.5, files={"config/startup.conf": "start=apps\n"},
              powerd_env=dict({"CYBERSLATE_POWERD_SLEEP_PREP_MS": "600"}, **powerd_env),
              env=dict(env, CYBERSLATE_SSH_PID="/nonexistent/no-sshd.pid"))
    s.d.cmd("light set 12")
    s.up = s.wait_log("loaded ", 6.0)
    s.wait_log("standby: stayed by", 3.0)   # (the shell's first telling of what stays it: said once, soon after it is up)
    return s


def hold_power(s): s.d.send_key(1); time.sleep(0.6); s.d.send_key(0)   # (the stand-in daemon's hold is 280 ms)


# ---- 1. a tap of the power button: standby and back; a finger does nothing in between ----
s = slate({"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000"})
try:
    check("1a. the shell is up and listening to the daemon", s.up, s.logtext()[-300:])
    tile = s.find("Assistant")   # (Home's first tile: awake, a finger on it opens the app)
    s.mark(); s.power(wait=0)
    check("1b. a tap of the power button: the daemon in standby, the shell's face up",
          s.wait_state("standby") and s.wait_log("standby: the power button", since=True), s.d.cmd("status") + s.since()[-300:])
    s.mark()
    s.tap(*tile, 0.5); s.tap(512, 500, 0.5)
    check("1c. a finger in standby opens nothing", "open" not in s.since() and s.wait_state("standby"), s.since()[-300:])
    s.mark(); s.power(wait=0)
    check("1d. a tap of the power button in standby: awake, told once, no lock",
          s.wait_state("active") and s.wait_log("standby: awake again", since=True) and "lock:" not in s.since(),
          s.d.cmd("status") + s.since()[-300:])
    s.mark()
    s.tap(*tile, 0.2)
    check("1e. awake again, the same tap opens the app", s.wait_log("apps: open", 3.0, since=True), s.since()[-400:])
finally:
    s.close()

# ---- 2. untouched for the setting's time: standby; nothing staying it: the daemon sleeps it; the press wakes it ----
s = slate({"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "700", "CYBERSLATE_POWERD_SUSPEND_DELAY_MS": "60000"}, idle_s=2)
try:
    check("2a. untouched for the time: the shell asks for standby (not a sleep)",
          s.wait_log(": standby", 6.0) and s.wait_state("standby", 2.0) and "the slate sleeps" not in s.logtext(), s.logtext()[-300:])
    check("2b. nothing stays it: the daemon sleeps the slate, the shell draws its sleep face",
          s.wait_log("standby: the slate sleeps", 4.0) and s.wait_log("power 1: sleeping", 4.0)
          and rfile(s.d.fl_file) == "0", s.d.cmd("status") + s.logtext()[-400:])
    s.mark(); s.power(wait=0)
    check("2c. the power button wakes it from that sleep: awake, the light back",
          s.wait_log("power 0: awake", 4.0, since=True) and s.wait_state("active") and rfile(s.d.fl_file) == "170",
          s.d.cmd("status") + s.since()[-300:])
finally:
    s.close()

# ---- 3. a stay told by the shell keeps standby: SSH (the developer's mode) ----
s = slate({"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "600"})
try:
    check("3a. with nothing on, the shell tells the daemon nothing stays it", "stays=0" in s.d.cmd("status"), s.d.cmd("status"))
    s.d.cmd("stay-set headset")   # (as the shell would, with a headset connected)
    s.power(wait=1.5)
    check("3b. stayed: standby is kept past its time", s.wait_state("standby", 0.5), s.d.cmd("status"))
finally:
    s.close()

# ---- 4. the power button held: the power pop-up, from awake and from standby; Sleep in it sleeps ----
s = slate({"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000", "CYBERSLATE_POWERD_SUSPEND_DELAY_MS": "60000"})
try:
    s.mark(); hold_power(s)
    check("4a. held, awake: the power pop-up, and no standby", s.wait_log("open power_opts", since=True) and s.wait_state("active", 0.5)
          and "standby:" not in s.since(), s.since()[-300:])
    s.tap(512, 60)   # (above the card: it closes)
    s.power(wait=0)
    s.wait_state("standby")
    s.mark(); hold_power(s)
    check("4b. held, in standby: awake first, then the pop-up",
          s.wait_log("standby: awake again (the power button held)", since=True) and s.wait_log("open power_opts", since=True)
          and s.wait_state("active"), s.since()[-300:])
    s.mark()
    s.press("Sleep", wait=0.2)
    check("4c. Sleep in the pop-up sleeps the slate",
          s.wait_log("the power pop-up's Sleep: the slate sleeps", since=True) and s.wait_log("power 1: sleeping", 5.0, since=True),
          s.since()[-300:])
finally:
    s.close()

# ---- 5. the front buttons in standby do what the dock over them shows (input as lines: the buttons are not a device
#         here; a recording and its exchange: tests/standby-voice-test.py) ----
def front(app="apps", headset=True):   # (a headset connected: the only microphone there is)
    s = Slate(app, host=HOST, powerd="real", powerd_env={"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000"},
              env=dict({"CYBERSLATE_PAGEKEYS": "1"}, **({"CYBERSLATE_HEADSET": "60 100 1 6"} if headset else {})), wait=3.0)
    return s.d, s


def button(s, which, secs=0.05, wait=0.8): s.button(which, secs, wait)


def memo_then_standby(s):   # (awake: the left button held opens Journal's voice notebook)
    n = len(s.logtext())
    button(s, "left", secs=3.3, wait=4.0)
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    return "open journal" in s.logtext()[n:] and "standby: the power button" in s.logtext()[n:] and "open standby" not in s.logtext()[n:]


d, s = front(headset=False)
try:
    s._line("powerkey 1 0 0"); time.sleep(1.0)
    button(s, "left"); button(s, "right")
    check("5a. on the face a press of a button with nothing in a player does nothing", s.logged("open standby") and not s.logged("the left button") and not s.logged("the right button"), s.logtext()[-300:])
    button(s, "left", secs=3.3)
    check("5b. the left button held: a recording asked for (here: no microphone)",
          s.logged("standby: the left button held: Record") and s.logged("no microphone connected") and not s.logged("open journal"), s.logtext()[-300:])
finally:
    s.close()
d, s = front()
try:
    check("5c. a voice session in front stays in front through a standby: no face over it", memo_then_standby(s), s.logtext()[-400:])
    button(s, "right")
    check("5d. a press the dock has no place for (nothing recorded, so nothing to end or send) is the session's all the same",
          s.logged("standby: the right button: the session's (not on the dock)"), s.logtext()[-300:])
finally:
    s.close()
d, s = front()
try:
    up = memo_then_standby(s)
    button(s, "left"); button(s, "right", secs=3.3, wait=1.5)
    check("5e. on a session left is the microphone, and right held puts the exchange away: the face again",
          up and s.logged("standby: the left button: Speak") and s.logged("standby: the right button held: Close") and s.logged("open standby\n"), s.logtext()[-400:])
finally:
    s.close()
d, s = front()
try:
    up = memo_then_standby(s)
    n = len(s.logtext())
    s._line("power 1 0 0"); time.sleep(2.0)   # (the daemon's line, as the slate sleeps)
    check("5g. the slate sleeps with a session in front: the session ends with the standby",
          up and "standby: the slate sleeps" in s.logtext()[n:] and "pyapp journal: ended" in s.logtext()[n:], s.logtext()[n:][-500:])
finally:
    s.close()
d, s = front(app="todo")
try:
    s._line("powerkey 1 0 0"); time.sleep(2.5)
    check("5f. a Python app that is no voice session gets the face over it", s.logged("open standby\n"), s.logtext()[-300:])
finally:
    s.close()
d, s = front(app="assistant", headset=False)
try:
    time.sleep(1.5)
    s._line("powerkey 1 0 0"); time.sleep(2.5)
    check("5h. a chat that is typed (no headset) is no voice session either: the face over it", s.logged("open standby\n"), s.logtext()[-300:])
finally:
    s.close()

# ---- 6. the daemon's word is never lost to the input's reset (ui.c's tap_reset, at every change of screen: input stamped
#         before it is dropped). As input lines stamped long before, the way a line read late is: a finger's is dropped,
#         the power button's and the daemon's sleep and wake are taken. Then by the daemon's own socket, a tap as each comes ----
def stale(s, send):   # (what SEND sends is stamped with the first moments after the boot)
    cs, s.cs = s.cs, 0
    try: send()
    finally: s.cs = cs


def once(s, *lines): return all(s.since().count(l) == 1 for l in lines)


d, s = front(headset=False)
try:
    tile = s.find("Settings")
    s.mark(); stale(s, lambda: s.tap(*tile, 0.6))
    dropped = "open " not in s.since() and s.seen().screen == "apps"
    s.tap(*tile, 0)   # (the same tap stamped now: Settings opens, and that change of screen is a reset)
    check("6a. a finger's line stamped before the reset is dropped; the same tap stamped now is taken",
          dropped and s.wait_log("open utilities", since=True), s.since()[-300:])
    s.mark(); stale(s, lambda: s.line("powerkey 1 0 0"))
    check("6b. the power button's press stamped so is taken all the same: standby",
          s.wait_log("standby: the power button", since=True) and s.wait_state("standby"), s.d.cmd("status") + s.since()[-300:])
    s.line("powerkey 1 0 0"); s.wait_log("standby: awake again", since=True)
    s.mark(); stale(s, lambda: s.line("power 1 0 0"))
    slept = s.wait_log("power 1: sleeping", since=True)
    stale(s, lambda: s.line("power 0 0 0"))
    check("6c. … and so are the daemon's sleep and its wake, each once",
          slept and s.wait_log("power 0: awake", since=True) and once(s, "power 1: sleeping", "power 0: awake"), s.since()[-300:])
finally:
    s.close()
s = slate({"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000", "CYBERSLATE_POWERD_SUSPEND_DELAY_MS": "60000"})
try:
    tile = s.find("Settings")
    s.mark(); s.tap(*tile, 0); s.d.cmd("sleep")   # (a tap that changes the screen as the daemon sleeps the slate)
    slept = s.wait_log("power 1: sleeping", 5.0, since=True) and s.wait_for(lambda: rfile(s.d.fl_file) == "0")
    s.tap(*tile, 0); s.power(wait=0)   # (… and a finger as the power button wakes it)
    check("6d. by the daemon's own socket, a tap as it sleeps and a tap as it wakes: the shell is told both, each once",
          slept and s.wait_log("power 0: awake", 4.0, since=True) and s.wait_state("active") and once(s, "power 1: sleeping", "power 0: awake"),
          s.d.cmd("status") + s.since()[-400:])
finally:
    s.close()

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
