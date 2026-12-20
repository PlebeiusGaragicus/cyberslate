#!/usr/bin/env python3
"""
tests/wifi-need-test.py — CyberSlate's manual Wi-Fi policy (wifi_need.c) on the Mac via MockDaemons (netd.sock).

Checked:
- Wi-Fi on and idle: NEVER turns off automatically while awake.
- Wi-Fi off: opening a networked app (Assistant / chat) does NOT auto-turn Wi-Fi on.
- Control center switch: turning off sets hold=1; turning on clears hold=0.
- Radio on but READY / stalled PENDING: nudges `ensure` on netd (retries capped at 3).

Usage: python3 -I tests/wifi-need-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mock_daemons import MockDaemons, DEFAULT_SHOT_PROFILES
import drive

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n)


def run(app, radio, steps, held=False, synced_ago=60, cm=None, cm_connect=False):
    tmp = tempfile.mkdtemp(prefix="wifineed-")
    home, bin_, run_d = f"{tmp}/home", f"{tmp}/bin", f"{tmp}/run"
    shutil.copytree(f"{root}/tools/shots-seed", home)
    os.makedirs(f"{home}/logs", exist_ok=True)
    os.makedirs(f"{home}/cache", exist_ok=True)
    os.makedirs(bin_, exist_ok=True)
    os.makedirs(run_d, exist_ok=True)
    open(f"{home}/cache/today-synced", "w").write(f"{int(time.time()) - synced_ago} ok")
    if held:
        open(f"{home}/config/wifi.conf", "w").write("hold=1\n")
    for t in ("curl", "wget"):
        open(f"{bin_}/{t}", "w").write("#!/bin/sh\nexit 7\n")
        os.chmod(f"{bin_}/{t}", 0o755)
    fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
    os.mkfifo(fifo)

    init_cm = cm if cm is not None else ("CONNECTED" if radio else "NOT_CONNECTED")
    with MockDaemons(
        f"{tmp}/s",
        wifi_radio=radio,
        wifi_state=init_cm,
        wifi_profiles=DEFAULT_SHOT_PROFILES,
        auto_join=(cm is None or cm_connect),
    ) as md:
        env = dict(
            os.environ,
            **md.env(),
            CYBERSLATE_HOME=home,
            CYBERSLATE_DIR=drive.cs_dir(root),
            CYBERSLATE_SECRETS=f"{tmp}/sec",
            CYBERSLATE_RUN_DIR=run_d,
            CYBERSLATE_STORAGE_TEST="1",
            CYBERSLATE_LOG=log,
            CYBERSLATE_INPUT=fifo,
            CYBERSLATE_SCREEN="1072x1448@300",
            CYBERSLATE_WIFI_SCALE="0.01",
            PATH=f"{bin_}:{os.environ['PATH']}",
        )
        p = subprocess.Popen([host, app], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        out, cs = open(fifo, "w"), [99990000000]

        def tap(x, y, wait=0.7):
            for what in ("down", "up"):
                cs[0] += 5
                out.write(f"{cs[0]} {what} {round(x * 1072 / 758)} {round(y * 1072 / 758)} 0 0\n")
                out.flush()
                time.sleep(0.08)
            time.sleep(wait)

        def radio_now():
            return str(md.wifi_radio)

        def logged(s):
            return os.path.exists(log) and s in open(log).read()

        def wait_for(fn, secs=6.0):
            t0 = time.time()
            while time.time() - t0 < secs:
                if fn():
                    return True
                time.sleep(0.15)
            return fn()

        def conf():
            p_ = f"{home}/config/wifi.conf"
            return open(p_).read() if os.path.exists(p_) else ""

        def cmds():
            return list(md.netd_cmds)

        wait_for(lambda: logged("loaded "), 8.0)
        time.sleep(0.4)
        steps(tap, radio_now, logged, conf, cmds, wait_for)
        out.close()
        p.terminate()
        p.wait(5)
    shutil.rmtree(tmp, ignore_errors=True)


def stays_on_when_idle(tap, radio, logged, conf, cmds, wait_for):
    time.sleep(5)
    check("on and idle: stays on (never auto-turns off while awake)", radio() == "1" and not logged("nothing needs it: off"))
run("apps", 1, stays_on_when_idle)


def stays_off_when_off(tap, radio, logged, conf, cmds, wait_for):
    time.sleep(2.5)
    check("off already: opening chat does NOT auto-turn Wi-Fi on", radio() == "0")
run("chat", 0, stays_off_when_off)


def switch(tap, radio, logged, conf, cmds, wait_for):
    tap(690, 44, 0.5)                   # the control center
    wait_for(lambda: logged("open status"), 5.0)
    tap(377, 257, 1.5)                  # Wi-Fi off, one tap (below light + warmth rows)
    wait_for(lambda: radio() == "0" and "hold=1" in conf(), 5.0)
    check("the control center's off: off and hold=1", radio() == "0" and "hold=1" in conf())
    tap(377, 257, 1.5)                  # on again
    wait_for(lambda: radio() == "1" and "hold=0" in conf(), 5.0)
    check("its on: on and hold=0", radio() == "1" and "hold=0" in conf())
run("apps", 1, switch)


def ready_demand(tap, radio, logged, conf, cmds, wait_for):
    wait_for(lambda: "ensure" in cmds() and logged("wifi: ensure"), 6.0)
    check("radio on but READY: chat nudges netd ensure", "ensure" in cmds() and logged("wifi: ensure"))
run("chat", 1, ready_demand, cm="READY", cm_connect=True)


def ready_capped(tap, radio, logged, conf, cmds, wait_for):
    time.sleep(4)
    n = cmds().count("ensure")
    check("radio on, stays READY (out of range): auto-retries capped at 3", 1 <= n <= 3)
run("apps", 1, ready_capped, cm="READY", cm_connect=False)


def pending_stalled(tap, radio, logged, conf, cmds, wait_for):
    wait_for(lambda: "ensure" in cmds() and logged("stalled"), 6.0)
    check("radio on, stalled PENDING: nudges netd ensure", "ensure" in cmds() and logged("stalled"))
run("apps", 1, pending_stalled, cm="PENDING", cm_connect=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
