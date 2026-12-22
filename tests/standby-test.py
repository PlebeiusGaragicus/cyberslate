#!/usr/bin/env python3
"""
tests/standby-test.py — standby end to end (docs/device-contract.md, "The three states"): cyberslate-host against the
real cyberslate-powerd-host, the power button pressed on the daemon's key device, a finger on the shell's touchscreen.

Usage: python3 -I tests/standby-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, struct, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
sys.argv = [sys.argv[0], HOST]
sys.path.insert(0, os.path.join(ROOT, "tests"))
import drive

# the daemon's stand-in device (MockPowerd) is powerd-test.py's: taken from it without running its tests
src = open(os.path.join(ROOT, "tests/powerd-test.py")).read()
ns = {"__name__": "powerd_fixture", "__file__": os.path.join(ROOT, "tests/powerd-test.py")}
exec(compile(src[:src.index("# ---- Run all tests ----")], "powerd-test.py", "exec"), ns)
MockPowerd, check, ok, rfile, wfile = ns["MockPowerd"], ns["check"], ns["ok"], ns["rfile"], ns["wfile"]

W, H = 1680, 1264   # the panel, landscape; the design is 1024 x 758


def run(extra_powerd, idle_s=None):
    d = MockPowerd(extra_env=dict({"CYBERSLATE_POWERD_SLEEP_PREP_MS": "600"}, **extra_powerd))
    d.cmd("light set 12")
    tmp = tempfile.mkdtemp(prefix="standby-app-")
    home = os.path.join(tmp, "home")
    shutil.copytree(os.path.join(ROOT, "tools/shots-seed"), home)
    for sub in ("logs", "config"):
        os.makedirs(os.path.join(home, sub), exist_ok=True)
    os.makedirs(os.path.join(tmp, "run"), exist_ok=True)
    wfile(os.path.join(home, "config/startup.conf"), "start=apps\n")
    fifo = os.path.join(tmp, "touch.ev")
    os.mkfifo(fifo)
    log = os.path.join(home, "logs/cyberslate.txt")
    env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=drive.cs_dir(ROOT),
               CYBERSLATE_SECRETS=os.path.join(tmp, "sec"), CYBERSLATE_RUN_DIR=os.path.join(tmp, "run"),
               CYBERSLATE_STORAGE_TEST="1", CYBERSLATE_LOG=log, CYBERSLATE_SCREEN=f"{W}x{H}@300",
               CYBERSLATE_EVDEV="1", CYBERSLATE_TOUCH=fifo, CYBERSLATE_POWERD_SOCK=d.sock_path,
               CYBERSLATE_SSH_PID=os.path.join(tmp, "no-sshd.pid"))
    if idle_s:
        env["CYBERSLATE_IDLE_SLEEP_S"] = str(idle_s)
    ap = subprocess.Popen([HOST, "apps"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    tfd = os.open(fifo, os.O_WRONLY)

    class T:
        pass
    t = T()
    t.d, t.tmp, t.ap, t.tfd, t.log = d, tmp, ap, tfd, log
    return t


def logtext(t):
    return open(t.log, errors="replace").read() if os.path.exists(t.log) else ""


def wait_log(t, needle, secs=4.0, start=0):
    end = time.time() + secs
    while time.time() < end:
        if needle in logtext(t)[start:]:
            return True
        time.sleep(0.05)
    return needle in logtext(t)[start:]


def wait_state(t, name, secs=3.0):
    end = time.time() + secs
    while time.time() < end:
        if f"state={name} " in t.d.cmd("status"):
            return True
        time.sleep(0.05)
    return False


def tap(t, dx, dy, wait_s=0.5):
    px, py = round(dx * W / 1024.0), round(dy * H / 758.0)
    SLOT, X, Y, TID = 0x2F, 0x35, 0x36, 0x39
    down = [(3, SLOT, 0), (3, TID, 77), (3, X, px), (3, Y, py), (0, 0, 0)]
    os.write(t.tfd, b"".join(struct.pack("<IIHHi", 20, 0, a, c, v) for a, c, v in down))
    time.sleep(0.06)
    up = [(3, SLOT, 0), (3, TID, -1), (0, 0, 0)]
    os.write(t.tfd, b"".join(struct.pack("<IIHHi", 20, 60000, a, c, v) for a, c, v in up))
    time.sleep(wait_s)


def press(t):
    t.d.send_key(1); time.sleep(0.05); t.d.send_key(0)


def stop(t):
    try:
        os.close(t.tfd)
        t.ap.terminate()
        t.ap.wait(timeout=4.0)
    except Exception:
        t.ap.kill()
    t.d.close()
    shutil.rmtree(t.tmp, ignore_errors=True)


if not os.path.exists(HOST):
    print("no cyberslate-host: not run")
    sys.exit(0)

# ---- 1. a tap of the power button: standby and back; a finger does nothing in between ----
t = run({"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000", "CYBERSLATE_POWERD_STANDBY_LIGHT_MS": "60000"})
try:
    up = wait_log(t, "loaded ", secs=6.0)
    check("1a. the shell is up and listening to the daemon", up, logtext(t)[-300:])
    n = len(logtext(t))
    press(t)
    check("1b. a tap of the power button: the daemon in standby, the shell's face up",
          wait_state(t, "standby") and wait_log(t, "standby: the power button", start=n), t.d.cmd("status") + logtext(t)[n:][-300:])
    n = len(logtext(t))
    tap(t, 150, 250)   # (Home's first tile: awake, it opens an app)
    tap(t, 512, 500)
    check("1c. a finger in standby opens nothing", "open" not in logtext(t)[n:] and wait_state(t, "standby"), logtext(t)[n:][-300:])
    n = len(logtext(t))
    press(t)
    check("1d. a tap of the power button in standby: awake, told once, no lock",
          wait_state(t, "active") and wait_log(t, "standby: awake again", start=n) and "lock:" not in logtext(t)[n:],
          t.d.cmd("status") + logtext(t)[n:][-300:])
    n = len(logtext(t))
    tap(t, 150, 250, wait_s=0.2)
    check("1e. awake again, the same tap opens the app", wait_log(t, "apps: open", secs=3.0, start=n), logtext(t)[n:][-400:])
finally:
    stop(t)

# ---- 2. untouched for the setting's time: standby; nothing staying it: the daemon sleeps it; the press wakes it ----
t = run({"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "700", "CYBERSLATE_POWERD_STANDBY_LIGHT_MS": "300",
         "CYBERSLATE_POWERD_STANDBY_FADE_MS": "100", "CYBERSLATE_POWERD_SUSPEND_DELAY_MS": "60000"}, idle_s=2)
try:
    wait_log(t, "loaded ", secs=6.0)
    n = len(logtext(t))
    check("2a. untouched for the time: the shell asks for standby (not a sleep)",
          wait_log(t, ": standby", secs=6.0, start=n) and wait_state(t, "standby", secs=2.0)
          and "the slate sleeps" not in logtext(t)[n:], logtext(t)[n:][-300:])
    check("2b. nothing stays it: the daemon sleeps the slate, the shell draws its sleep face",
          wait_log(t, "standby: the slate sleeps", secs=4.0, start=n) and wait_log(t, "power 1: sleeping", secs=4.0, start=n)
          and rfile(t.d.fl_file) == "0", t.d.cmd("status") + logtext(t)[n:][-400:])
    n = len(logtext(t))
    press(t)
    check("2c. the power button wakes it from that sleep: awake, the light back",
          wait_log(t, "power 0: awake", secs=4.0, start=n) and wait_state(t, "active") and rfile(t.d.fl_file) == "170",
          t.d.cmd("status") + logtext(t)[n:][-300:])
finally:
    stop(t)

# ---- 3. a stay told by the shell keeps standby: SSH (the developer's mode) ----
t = run({"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "600", "CYBERSLATE_POWERD_STANDBY_LIGHT_MS": "60000"})
try:
    wait_log(t, "loaded ", secs=6.0)
    time.sleep(1.2)   # (the shell's first telling of what stays it)
    check("3a. with nothing on, the shell tells the daemon nothing stays it", "stays=0" in t.d.cmd("status"), t.d.cmd("status"))
    t.d.cmd("stay-set headset")   # (as the shell would, with a headset connected)
    press(t)
    time.sleep(1.5)
    check("3b. stayed: standby is kept past its time", wait_state(t, "standby", secs=0.5), t.d.cmd("status"))
finally:
    stop(t)

# ---- 4. the power button held: the power pop-up, from awake and from standby; Sleep in it sleeps ----
t = run({"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000", "CYBERSLATE_POWERD_STANDBY_LIGHT_MS": "60000",
         "CYBERSLATE_POWERD_SUSPEND_DELAY_MS": "60000"})
try:
    wait_log(t, "loaded ", secs=6.0)
    n = len(logtext(t))
    t.d.send_key(1); time.sleep(0.6); t.d.send_key(0)   # (the stand-in daemon's hold is 280 ms)
    check("4a. held, awake: the power pop-up, and no standby", wait_log(t, "open power_opts", start=n) and wait_state(t, "active", secs=0.5)
          and "standby:" not in logtext(t)[n:], logtext(t)[n:][-300:])
    tap(t, 512, 60)   # (outside the card: closed)
    press(t)
    wait_state(t, "standby")
    n = len(logtext(t))
    t.d.send_key(1); time.sleep(0.6); t.d.send_key(0)
    check("4b. held, in standby: awake first, then the pop-up",
          wait_log(t, "standby: awake again (the power button held)", start=n) and wait_log(t, "open power_opts", start=n)
          and wait_state(t, "active"), logtext(t)[n:][-300:])
    n = len(logtext(t))
    tap(t, 340, 345, wait_s=0.2)   # (the card's Sleep, top left of its four)
    check("4c. Sleep in the pop-up sleeps the slate",
          wait_log(t, "the power pop-up's Sleep: the slate sleeps", start=n) and wait_log(t, "power 1: sleeping", secs=5.0, start=n),
          logtext(t)[n:][-300:])
finally:
    stop(t)

# ---- 5. the front buttons in standby do what the dock over them shows (input as lines: the buttons are not a device here) ----
def front(headset=None, app="apps"):   # (HEADSET: a stand-in Bluetooth daemon with one connected)
    d = MockPowerd(extra_env={"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000", "CYBERSLATE_POWERD_STANDBY_LIGHT_MS": "60000"})
    env = dict(headset.env() if headset else {}, CYBERSLATE_POWERD_SOCK=d.sock_path, CYBERSLATE_PAGEKEYS="1")
    return d, drive.Slate(app, host=HOST, env=env, wait=4.0 if headset else 3.0)


def button(s, which, secs=0.05, wait=0.8):
    s._line(f"pagebtn {which} 1 0 0"); time.sleep(secs); s._line(f"pagebtn {which} 0 0 0"); time.sleep(wait)


def memo_then_standby(s):   # (awake: the right button pressed, then held, opens Journal's voice notebook)
    n = len(s.logtext())
    button(s, "right", wait=0.15); button(s, "right", secs=0.9, wait=4.0)
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    return "open journal" in s.logtext()[n:] and "standby: the power button" in s.logtext()[n:] and "open standby" not in s.logtext()[n:]


d, s = front()
try:
    s._line("powerkey 1 0 0"); time.sleep(1.0)
    button(s, "left"); button(s, "right")
    check("5a. on the face a press of a button with nothing in a player does nothing", s.logged("open standby") and not s.logged("the left button") and not s.logged("the right button"), s.logtext()[-300:])
    button(s, "left", secs=0.9)
    check("5b. the left button held: a recording asked for (here: no microphone)",
          s.logged("open standby_hold") and s.logged("standby: the left button held: Record") and s.logged("no microphone connected"), s.logtext()[-300:])
    s._line("powerkey 1 0 0"); time.sleep(1.0)
    check("5c. a voice session in front stays in front through a standby: no face over it", memo_then_standby(s), s.logtext()[-400:])
    button(s, "right"); button(s, "right")
    check("5d. right ends the turn, right again sends", s.logged("standby: the right button: Done") and s.logged("standby: the right button again: Send"), s.logtext()[-300:])
finally:
    s.close(); d.close()
d, s = front()
try:
    up = memo_then_standby(s)
    button(s, "left"); button(s, "right", secs=0.9, wait=1.5)
    check("5e. on a session left asks for a turn, and right held hangs up: the face again",
          up and s.logged("standby: the left button: Record") and s.logged("standby: the right button held: Hang up") and s.logged("open standby\n"), s.logtext()[-400:])
finally:
    s.close(); d.close()
d, s = front(app="todo")
try:
    s._line("powerkey 1 0 0"); time.sleep(2.5)
    check("5h. a Python app that is no voice session gets the face over it", s.logged("open standby\n"), s.logtext()[-300:])
finally:
    s.close(); d.close()
from mock_daemons import MockDaemons
md = MockDaemons(tempfile.mkdtemp(prefix="standby-bt-"), bt_state=2,
                 bt_slots=[{"addr": "AA:BB:CC:DD:EE:FF", "conn": 1, "a2dp": 1, "hfp": 1, "vol": 60, "batt": 80, "name": "Test Buds"}])
d, s = front(headset=md)
try:
    s._line("powerkey 1 0 0"); time.sleep(1.5)
    n = len(s.logtext())
    button(s, "left", secs=0.9, wait=4.0)
    check("5f. with a headset, left held on the face: Journal's notebook opens and is shown in standby, no face over it",
          "standby: the left button held: Record" in s.logtext()[n:] and "open journal" in s.logtext()[n:]
          and "open standby\n" not in s.logtext()[n:] and "awake again" not in s.logtext()[n:], s.logtext()[n:][-400:])
    button(s, "right", secs=0.9, wait=1.5)
    check("5g. … and right held hangs it up: the face again", "standby: the right button held: Hang up" in s.logtext()[n:]
          and "open standby\n" in s.logtext()[n:], s.logtext()[n:][-300:])
finally:
    s.close(); d.close(); md.close()

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
