#!/usr/bin/env python3
"""
tests/lock-test.py — the lock (docs/device-contract.md, "The lock": "Asked at the wake from sleep. Never between awake
and standby."; "Unlock once"; in "What moves it", the rows "Standby, a tap of the power button: Awake, with no lock" and
"Sleep: the power button, then the lock"): cyberslate-host against the real cyberslate-powerd-host, the power button
pressed on the daemon's key device, a finger on the shell's touchscreen.

  1. A pattern is set. Between awake and standby nothing is asked; after Sleep in the power pop-up the power button
     wakes it to the lock, which no swipe and no finger gets past; a wrong pattern stays locked, the right one gives
     what was open; unlocked, standby and back ask nothing again. Then what src/shell/lockscreen.c adds, which the
     contract does not say: a press of the power button over the lock, or 10 s with the lock untouched, sleeps it.
  2. Settings › Unlock is what sets it: with none set a wake asks nothing; a pattern, then a PIN (the one before asked
     first, and deleted), each saved as a salted hash; a standby that nothing holds becomes a sleep and its wake asks
     the PIN; None, after the PIN, deletes it and a wake asks nothing.

Usage: python3 -I tests/lock-test.py [BUILD_DIR/cyberslate-host]
"""
import hashlib, os, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
sys.argv = [sys.argv[0], HOST]
sys.path.insert(0, os.path.join(ROOT, "tests"))
from drive import Slate
from powerd_fixture import check, ok

if not os.path.exists(HOST):
    print("no cyberslate-host: not run")
    sys.exit(0)

# the 3 x 3 grid's dots, 0 to 8 by rows (lockscreen.c: dot_x, and grid_cy on the lock and on Unlock's two screens);
# seen() names no dot, so these are places
GX, LOCK_GY, SET_GY = (386, 512, 638), (306, 432, 558), (238, 364, 490)
HOT_K0, HOT_KOK = 200, 211   # (lockscreen.c: the keypad's digits from HOT_K0, its OK)


def slate(app, standby_sleep_ms, files):
    """The shell on the real power daemon, touches as the touchscreen's own events; a standby nothing holds becomes a
    sleep after STANDBY_SLEEP_MS, and the sleep stays short of the suspend"""
    s = Slate(app, host=HOST, powerd="real", evdev=True, wait=0.5, files=files,
              powerd_env={"CYBERSLATE_POWERD_SLEEP_PREP_MS": "600", "CYBERSLATE_POWERD_SUSPEND_DELAY_MS": "60000",
                          "CYBERSLATE_POWERD_STANDBY_SLEEP_MS": str(standby_sleep_ms)},
              env={"CYBERSLATE_SSH_PID": "/nonexistent/no-sshd.pid"})
    s.up = s.wait_log("loaded ", 6.0)
    s.wait_log("standby: stayed by", 3.0)   # (the shell's first telling of what stays it: said once, soon after it is up)
    return s


def conf(s): return open(f"{s.home}/config/startup.conf").read()
def secret(s, name): return f"{s.tmp}/sec/{name}"   # (the secrets folder)
def screen(s): return s.seen().screen


def salted(s, name, code):
    """The secret NAME is "SALT HASH", the hash SHA-256 of SALT:CODE, and CODE itself is not in it"""
    st = open(secret(s, name)).read().split() if os.path.exists(secret(s, name)) else []
    return len(st) == 2 and hashlib.sha256(f"{st[0]}:{code}".encode()).hexdigest() == st[1] and code not in " ".join(st)


def draw(s, dots, gy=LOCK_GY, wait=0.5): s.stroke([(GX[d % 3], gy[d // 3]) for d in dots], step=0.08, wait=wait)


def pin(s, code):
    for c in code: s.press_id(HOT_K0 + int(c), wait=0.15)
    s.press_id(HOT_KOK, wait=0.3)


def standby_and_back(s):
    """A tap of the power button to standby and a tap back to awake: True if both happened and no lock was asked"""
    s.mark(); s.power(wait=0)
    there = s.wait_state("standby") and s.wait_log("standby: the power button", since=True)
    s.power(wait=0)
    back = s.wait_state("active") and s.wait_log("standby: awake again", since=True)
    return there and back and "lock:" not in s.since() and screen(s) != "lock"


def popup_sleep(s):
    s.mark(); s.power(secs=0.6, wait=0)   # (held: the power pop-up; the stand-in daemon's hold is 280 ms)
    if not s.wait_log("open power_opts", since=True): return False
    s.press("Sleep", wait=0.2)
    return s.wait_log("power 1: sleeping", 6.0, since=True)


def wake(s):
    s.mark(); s.power(wait=0)
    return s.wait_log("power 0: awake", 5.0, since=True) and s.wait_state("active")


PAST = ("status: control center opened", "apps: open", "home: a swipe down")
def ways_past(s, tile):
    """A swipe down from the top right corner (the control center; a finger under its card closes it), a finger on
    Home's tile (its app), a swipe down from the top edge (Home again): those of them the shell took, by its log"""
    s.mark()
    s.swipe(920, 10, 920, 250); s.tap(300, 700, 0.4); s.tap(*tile, 1.0); s.swipe(512, 20, 512, 380, wait=1.0)
    return [w for w in PAST if w in s.since()]


# ---- 1. a pattern (dots 0-3-6-7) is set: asked at the wake from sleep, never between awake and standby ----
s = slate("apps", 60000, {"config/startup.conf": "start=apps\nlock=pattern\n",
                          "../sec/unlock-pattern": "abc123 " + hashlib.sha256(b"abc123:0367").hexdigest() + "\n"})
try:
    tile = s.find("Assistant")   # (Home's first tile: unlocked, a finger on it opens the app)
    check("1a. the shell is up on the daemon, awake, with no lock", s.up and screen(s) == "apps" and "lock:" not in s.logtext(), s.logtext()[-300:])
    check("1b. never between awake and standby: a tap of the power button and a tap back ask nothing", standby_and_back(s), s.since()[-300:])
    check("1c. Sleep in the power pop-up: the slate sleeps", popup_sleep(s), s.d.cmd("status") + s.since()[-300:])
    check("1d. asked at the wake from sleep: the power button, then the lock", wake(s) and screen(s) == "lock" and s.sees("Draw your pattern"),
          screen(s) + s.since()[-300:])
    past = ways_past(s, tile)
    check("1e. asked: no control center, nothing under it by a finger and no Home while it is up", past == [] and screen(s) == "lock", str(past))
    draw(s, (0, 1, 2, 5))
    check("1f. a wrong pattern: still the lock", s.wait_log("a wrong pattern (1 in a row)", since=True) and screen(s) == "lock", s.since()[-300:])
    draw(s, (0, 1))
    check("1g. two dots: still the lock", s.wait_log("a wrong pattern (2 in a row)", since=True) and screen(s) == "lock", s.since()[-300:])
    draw(s, (0, 6, 7))   # (straight from 0 to 6: the dot between, 3, is joined)
    check("1h. the pattern: awake, on what was open", s.wait_log("lock: unlocked", since=True) and screen(s) == "apps", screen(s) + s.since()[-300:])
    check("1i. unlock once: after it, standby and back ask nothing", standby_and_back(s), s.since()[-300:])
    past = ways_past(s, tile)
    check("1j. … and the same swipes and finger are taken again", past == list(PAST) and screen(s) == "apps", str(past) + s.since()[-300:])
    popup_sleep(s); wake(s)
    check("1m. asked at the wake from sleep: a shell started again while the lock is up shows the lock (a crash, a deploy)",
          s.restart() and screen(s) == "lock", screen(s) + s.since()[-300:])
    draw(s, (0, 6, 7)); popup_sleep(s)
    again = s.restart()   # (the daemon says the slate sleeps)
    check("1n. … and one started while the slate slept wakes to the lock, not to standby",
          again and wake(s) and screen(s) == "lock" and "power button: standby" not in s.since(), s.d.cmd("status") + screen(s) + s.since()[-300:])
    draw(s, (0, 6, 7))
    # what lockscreen.c adds to the contract's two sentences
    popup_sleep(s); wake(s)
    time.sleep(1.0)   # (a press in the 800 ms after a wake is taken for the one that woke it: powermenu.c)
    s.mark(); s.power(wait=0)
    check("1k. the lock's own: a press of the power button over it sleeps the slate (no standby, no pop-up)",
          s.wait_log("power 1: sleeping", 6.0, since=True) and "a press over the lock" in s.since()
          and not any(w in s.since() for w in ("power button: standby", "open power_opts")), s.since()[-300:])
    woke = wake(s) and screen(s) == "lock"
    check("1l. the lock's own: left alone for 10 s, back to sleep", woke and s.wait_log("lock: not unlocked in 10 s", 14.0, since=True)
          and s.wait_log("power 1: sleeping", 6.0, since=True), s.since()[-300:])
finally:
    s.close()

# ---- 2. Settings › Unlock sets what a wake asks: none, a pattern, a PIN; a standby nothing holds becomes the sleep ----
s = slate("unlock", 700, {"config/startup.conf": "start=apps\nlock=slide\n",   # ("slide" is a mode no more: none)
                          "../sec/unlock-pattern": "abc123 " + hashlib.sha256(b"abc123:0367").hexdigest() + "\n"})


def sleep_and_wake(s):
    """Standby by the power button, the sleep the daemon makes of it, the power button again: True once awake"""
    s.mark(); s.power(wait=0)
    return s.wait_log("standby: the slate sleeps", 5.0, since=True) and s.wait_log("power 1: sleeping", 6.0, since=True) and wake(s)


try:
    check("2a. Unlock opened with None on: a pattern left in the secrets folder is deleted", s.up and not os.path.exists(secret(s, "unlock-pattern")))
    check("2b. no lock set: the wake from a sleep asks nothing", sleep_and_wake(s) and screen(s) == "unlock" and "lock:" not in s.since(),
          screen(s) + s.since()[-300:])
    s.press("Pattern")
    draw(s, (0, 1, 2, 5), SET_GY); draw(s, (0, 1, 2, 5), SET_GY)
    check("2c. Pattern, drawn twice: saved as a salted hash, the mode pattern",
          s.wait_log("a new pattern saved") and salted(s, "unlock-pattern", "0125") and "lock=pattern" in conf(s), s.logtext()[-300:])
    s.press("PIN")   # (the pattern is asked first)
    draw(s, (3, 4, 5, 8), SET_GY)
    check("2d. PIN, the pattern asked first: a wrong one is refused and the pattern kept",
          s.wait_log("a wrong pattern at Unlock") and salted(s, "unlock-pattern", "0125") and "lock=pattern" in conf(s), s.logtext()[-300:])
    draw(s, (0, 1, 2, 5), SET_GY)
    pin(s, "1234"); pin(s, "1234")
    check("2e. the PIN, typed twice: saved as a salted hash, the mode pin, the pattern deleted",
          s.wait_log("a new PIN saved") and salted(s, "unlock-pin", "1234") and "lock=pin" in conf(s)
          and not os.path.exists(secret(s, "unlock-pattern")), s.logtext()[-300:])
    check("2f. asked at the wake from sleep (a standby nothing held): the PIN", sleep_and_wake(s) and screen(s) == "lock" and s.sees("Enter your PIN"),
          screen(s) + s.since()[-300:])
    pin(s, "9999")
    check("2g. a wrong PIN: still the lock", s.wait_log("a wrong PIN (1 in a row)", since=True) and screen(s) == "lock", s.since()[-300:])
    pin(s, "1234")
    check("2h. the PIN: awake, on what was open", s.wait_log("lock: unlocked", since=True) and screen(s) == "unlock", screen(s) + s.since()[-300:])
    s.mark(); s.press("None")   # (the PIN is asked first)
    pin(s, "9999")
    check("2i. None, the PIN asked first: a wrong one is refused and the PIN kept",
          s.wait_log("a wrong PIN at Unlock", since=True) and "lock=pin" in conf(s) and salted(s, "unlock-pin", "1234"), s.since()[-300:])
    pin(s, "1234")
    check("2j. the right one: the mode none, the PIN deleted",
          s.wait_log("lock: none", since=True) and "lock=none" in conf(s) and not os.path.exists(secret(s, "unlock-pin")), s.since()[-300:])
    check("2k. … and the wake from a sleep asks nothing", sleep_and_wake(s) and screen(s) == "unlock" and "lock:" not in s.since(),
          screen(s) + s.since()[-300:])
finally:
    s.close()

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
