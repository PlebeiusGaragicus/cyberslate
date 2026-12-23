#!/usr/bin/env python3
"""
tests/light-test.py — the light and the LED end to end (docs/device-contract.md, "The screen light" and "The bezel
LED"): cyberslate-host against the real cyberslate-powerd-host, whose light, warmth and LED are files here. The owner's
hand: a finger on the control centre and on Settings › Night Shift, the power button on the daemon's key device, a
front button held for a recording.
  1. the light: the owner's set, a sleep and the wake each fade; standby keeps the owner's level; a sleep alone puts
     it out
  2. the LED: the charger lights nothing; blinking while a recording runs; steady while a message waits
  3. Night Shift: 21:00 to 06:00 unless set; in them the owner's 0 is lit at 1, awake and in standby; the warmth is
     the night's own once one is set, the owner's kept; dark mode only by its own switch; switched off in Settings,
     the owner's level and warmth again
No warmth while an app shows colour: tests/color-ref-test.py. The daemon alone (a set held through a sleep, the light
kept across a restart): tests/powerd-test.py.

Usage: python3 -I tests/light-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
sys.argv = [sys.argv[0], HOST]
sys.path.insert(0, os.path.join(ROOT, "tests"))
from drive import Slate
from powerd_fixture import check, ok, rfile, wfile

if not os.path.exists(HOST):
    print("no cyberslate-host: not run")
    sys.exit(0)

DAY = 1794508200          # the shell's clock: 2026-11-12 10:30 Pacific, the seed's today (tools/shots.sh)
NIGHT = DAY + 12 * 3600   # … and 22:30 that day: in the night's hours as they are unless set
L1, L12, L24 = 7, 170, 2047   # the stand-in light's raw value at levels 1, 12 and 24 (the daemon's table)
STATUS = 9003             # the header's status slot: a finger on it opens the control centre
MOON, SUN = 6, 7          # the control centre's light: none, full (status.c: HOT_P_DOWN, HOT_P_UP)
WARMER, DARK = 41, 42     # Night Shift's "Warmth at night" + and its "Dark mode at night" switch (app_nightshift.c)
TMP = tempfile.mkdtemp(prefix="light-test-")
WARM, LED = f"{TMP}/warm/color", f"{TMP}/led"


def slate(app, now, **env):
    """The shell on the real power daemon, its clock at NOW, the owner's light at 12 and warmth at 6, the LED off"""
    shutil.rmtree(f"{TMP}/wn", ignore_errors=True)   # (no message waits)
    for f, v in ((WARM, "0"), (f"{TMP}/warm/max_color", "10"), (f"{LED}/trigger", "none"), (f"{LED}/brightness", "0")):
        wfile(f, v + "\n")
    s = Slate(app, host=HOST, powerd="real", evdev=True, wait=0.5, files={"config/messages.conf": "proto=whitenoise\n"},
              powerd_env={"CYBERSLATE_POWERD_FADE_MS": "400", "CYBERSLATE_POWERD_SLEEP_PREP_MS": "600",
                          "CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000", "CYBERSLATE_POWERD_SUSPEND_DELAY_MS": "60000",
                          "CYBERSLATE_POWERD_WARM_SYSFS": WARM, "CYBERSLATE_POWERD_WARM_INV": "0",
                          "CYBERSLATE_POWERD_LED_DIR": LED},
              env=dict(env, CYBERSLATE_SSH_PID="/nonexistent/no-sshd.pid", WNKIT_DATA=f"{TMP}/wn",
                       SHOT_NOW=f"{now}@{int(time.time())}"))
    s.up = s.wait_log("loaded ", 6.0) and s.wait_log("standby: stayed by", 3.0) and s.wait_log("led: off", 3.0)
    s.d.cmd("warmth set 6"); s.d.cmd("light set 12")
    s.wait_for(lambda: raw(s) == L12)
    return s


def raw(s):
    """The light itself (read again when caught between the daemon's truncate and its write)"""
    for _ in range(20):
        v = rfile(s.d.fl_file)
        if v: return int(v)
        time.sleep(0.005)
    return -1


def watch(s, to=None, secs=3.0):
    """Each value the light takes from now until it is at TO (or, with no TO, for SECS)"""
    seen, end = [raw(s)], time.time() + (secs if to is not None else 0.6)
    while time.time() < end and seen[-1] != to:
        v = raw(s)
        if v != seen[-1]: seen.append(v)
        time.sleep(0.004)
    return seen


def faded(seen, a, b):
    """SEEN ends at B, in order, by way of values between A and B: a fade and no snap"""
    between = [v for v in seen if min(a, b) < v < max(a, b)]
    return seen[-1] == b and len(between) >= 2 and seen == sorted(seen, reverse=a > b)


def led(): return rfile(f"{LED}/trigger"), rfile(f"{LED}/brightness")   # (off: none 0; steady: none 1; blinking: timer)


try:
    # ---- 1. the light: it fades; the owner's level awake and in standby; off only in a sleep ----
    s = slate("apps", DAY, CYBERSLATE_PAGEKEYS="1", CYBERSLATE_HEADSET="60 100 1 6", CYBERSLATE_MIC_CMD=f"{ROOT}/tests/fake-mic.sh")
    try:
        check("1a. the shell is up on the daemon, the owner's level lit; at 10:30 it is not Night Shift's hours",
              s.up and raw(s) == L12 and s.wait_log("night shift: the night's hours over, or none"), s.d.cmd("status") + s.logtext()[-300:])
        s.press_id(STATUS)
        s.press_id(SUN, wait=0)
        f = watch(s, L24)
        check("1b. it always fades, it never snaps: the owner's set (the control centre's sun)",
              faded(f, L12, L24) and s.d.cmd("light get").startswith("ok 24 24"), f)
        s.power(wait=0)
        f = s.wait_state("standby") and watch(s)
        check("1c. in standby: the owner's level", f == [L24], f)
        s.power(wait=0)
        check("1d. awake again: the owner's level", s.wait_state("active") and watch(s) == [L24], s.d.cmd("status"))
        s.press_id(STATUS)
        s.mark(); s.press("Sleep", wait=0)
        f = watch(s, 0)
        check("1e. it is off only in a sleep, and it fades out", faded(f, L24, 0) and s.wait_log("power 1: sleeping", 5.0, since=True)
              and s.wait_state("screenSaver"), f)
        s.mark(); s.power(wait=0)
        f = watch(s, L24)
        check("1f. the wake fades it back to the owner's level", faded(f, 0, L24) and s.wait_log("power 0: awake", 4.0, since=True), f)

        # ---- 2. the LED: never for charging; blinking: recording; steady: something waits for the owner ----
        wfile(s.d.ac_file, "1\n"); wfile(os.path.join(s.d.bat_dir, "status"), "Charging\n")
        s.d.cmd("poll")
        check("2a. never for charging: the charger plugged in lights nothing", s.wait_for(lambda: "chg=1 " in s.d.cmd("status"))
              and led() == ("none", "0"), s.d.cmd("status") + str(led()))
        s.mark(); s.button("left", secs=1.4, wait=0)   # (held: Journal's voice notebook records)
        check("2b. blinking: recording", s.wait_log("led: the microphone is hot: blinking", 6.0, since=True)
              and s.wait_for(lambda: led()[0] == "timer"), str(led()) + s.since()[-300:])
        s.wait_sees("Save note"); s.wait_log("journal: offline: the words after Stop", 6.0, since=True)   # (the notebook is up)
        s.button("right", wait=0)   # (what the dock over it says: Save note; the recording is ended and kept)
        check("2c. the recording over, the charger still in: off", s.wait_for(lambda: led() == ("none", "0"), 6.0), str(led()) + s.since()[-300:])
        s.mark(); wfile(f"{TMP}/wn/unread", "2\n")   # (as Messages' sidecar writes it: two messages wait)
        check("2d. steady: something waits for the owner (a message)", s.wait_log("led: a message waits: steady", 5.0, since=True)
              and s.wait_for(lambda: led() == ("none", "1")), str(led()) + s.since()[-300:])
        for _ in range(3):   # (a tap made while Home is still coming back from the notebook is dropped: tap settle)
            s.press_id(STATUS)
            if s.wait_sees("Sleep", 1.5): break
        s.mark(); s.press("Sleep", wait=0)
        check("2e. off in sleep: the steady LED is put out as the slate sleeps",
              s.wait_log("power 1: sleeping", 5.0, since=True) and s.wait_for(lambda: led() == ("none", "0")), str(led()))
        s.mark(); s.power(wait=0)
        check("2f. … and steady again at the wake, the message still waiting",
              s.wait_log("power 0: awake", 4.0, since=True) and s.wait_for(lambda: led() == ("none", "1")), str(led()))
        s.mark(); wfile(f"{LED}/brightness", "0"); s.d.restart()   # (a daemon that starts knows nothing of the LED)
        check("2g. the power daemon started again under the shell: it is told the LED again",
              s.wait_log("power daemon: back", 8.0, since=True) and s.wait_for(lambda: led() == ("none", "1"), 5.0), str(led()) + s.since()[-300:])
        s.power(wait=0); there = s.wait_state("standby") and s.wait_log("open standby")
        s.mark(); s.d.restart()
        check("2h. … started again while the slate is in standby: the state is the daemon's, and the shell takes it (awake)",
              there and s.wait_log("standby: awake again (the power daemon started again)", 8.0, since=True) and s.wait_state("active")
              and s.wait_for(lambda: s.seen().screen != "standby"), s.d.cmd("status") + s.since()[-300:])
        for _ in range(3):
            s.press_id(STATUS)
            if s.wait_sees("Sleep", 1.5): break
        s.mark(); s.press("Sleep", wait=0)
        slept = s.wait_log("power 1: sleeping", 5.0, since=True)
        s.mark(); s.d.restart()
        woke = s.wait_log("power 0: awake", 8.0, since=True) and s.wait_state("active")
        s.mark(); s.press_id(STATUS, wait=0)
        check("2i. … started again while the slate sleeps: the shell is awake with it, and a finger is answered again",
              slept and woke and s.wait_log("status: control center opened", 4.0, since=True), s.d.cmd("status") + s.since()[-400:])
    finally:
        s.close()

    # ---- 3. Night Shift: never under 1, awake and in standby; its own warmth; dark mode only by its own switch ----
    s = slate("nightshift", NIGHT)
    try:
        check("3a. Night Shift is 21:00 to 06:00 unless Settings changes it: at 22:30 the shell tells the daemon it is night",
              s.up and s.sees("9:00 PM") and s.sees("6:00 AM") and s.wait_log("night shift: the night's hours now"), s.logtext()[-300:])
        s.press_id(STATUS)
        s.press_id(MOON, wait=0)
        f = watch(s, L1)
        check("3b. the level is never under 1, awake: the owner's 0 fades to 1 and is still told as 0",
              faded(f, L12, L1) and watch(s) == [L1] and s.d.cmd("light get").startswith("ok 0 24"), f)
        s.power(wait=0)
        f = s.wait_state("standby") and watch(s)
        check("3c. … and in standby", f == [L1], f)
        s.power(wait=0); s.wait_state("active")
        day = rfile(WARM)
        s.press_id(WARMER, wait=0)   # (from the day's to a warmth of its own: 0)
        check("3d. it sets its own warmth: the day's until one is set, then the night's lit and the owner's kept",
              day == "6" and s.wait_for(lambda: rfile(WARM) == "0") and s.d.cmd("warmth get") == "ok 6 10 0",
              f"day={day} lit={rfile(WARM)} " + s.d.cmd("warmth get"))
        dark = "night shift: dark mode" in s.logtext()
        s.mark(); s.press_id(DARK, wait=0)
        check("3e. it switches dark mode only if its own switch for that is on",
              not dark and s.wait_log("night shift: dark mode on", 3.0, since=True), s.logtext()[-300:])
        s.mark(); s.press("Off", wait=0)
        f = watch(s, 0)
        check("3f. out of its hours (here: switched off in Settings): the owner's level and the owner's warmth",
              f[-1] == 0 and s.wait_log("night shift: the night's hours over", 3.0, since=True)
              and s.wait_for(lambda: rfile(WARM) == "6"), f"{f} warm={rfile(WARM)}")
    finally:
        s.close()
finally:
    shutil.rmtree(TMP, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
