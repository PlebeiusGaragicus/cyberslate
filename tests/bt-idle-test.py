#!/usr/bin/env python3
"""
tests/bt-idle-test.py — Bluetooth idle auto-off (radio.c's radio_guard_look) on the Mac via MockDaemons (btd.sock):
  - BT on with nothing connected: sends `off` to btd once the wait expires
  - BT connected (slot active): stays on
  - bt_idle_min=0: never turns off
Usage: python3 -I tests/bt-idle-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mock_daemons import MockDaemons
import drive

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n)


def run(bt_state=1, conf="", secs=4):
    tmp = tempfile.mkdtemp(prefix="btidle-")
    shutil.copytree(f"{root}/tools/shots-seed", f"{tmp}/home")
    if conf:
        open(f"{tmp}/home/config/radio.conf", "w").write(conf)
    os.makedirs(f"{tmp}/run", exist_ok=True)
    slots = (
        [{"addr": "B8:84:11:08:47:8A", "conn": 1, "a2dp": 1, "hfp": 1, "name": "Shokz"}]
        if bt_state == 2
        else None
    )
    with MockDaemons(f"{tmp}/s", wifi_radio=0, bt_state=bt_state, bt_slots=slots) as md:
        env = dict(
            os.environ,
            **md.env(),
            CYBERSLATE_STORAGE_TEST="1",
            CYBERSLATE_HOME=f"{tmp}/home",
            CYBERSLATE_DIR=drive.cs_dir(root),
            CYBERSLATE_LOG=f"{tmp}/radio.txt",
            CYBERSLATE_RUN_DIR=f"{tmp}/run",
            CYBERSLATE_BT_IDLE_S="2",
        )
        r = subprocess.run([host, "radio-look", str(secs)], env=env, capture_output=True, text=True, timeout=60)
        cmds = list(md.btd_cmds)
        log = open(f"{tmp}/radio.txt").read() if os.path.exists(f"{tmp}/radio.txt") else ""
        said = r.stdout
    shutil.rmtree(tmp, ignore_errors=True)
    return cmds, log, said


cmds, log, said = run(bt_state=1)
check("on with nothing connected: Bluetooth off once the wait is over",
      cmds.count("off") == 1 and "radio: Bluetooth on with nothing connected for 15 min: off" in log)
check("… and the look says what it saw", "BTstate 0, a headset for calls 0, bt_idle_min 15" in said)

cmds, log, said = run(bt_state=2)
check("headset connected: Bluetooth left on", "off" not in cmds and "BTstate 2" in said)

cmds, log, said = run(bt_state=1, conf="bt_idle_min=0\n")
check("bt_idle_min 0: never turns off", "off" not in cmds)

print("all as expected" if all(ok) else f"{ok.count(False)} FAILED")
sys.exit(0 if all(ok) else 1)
