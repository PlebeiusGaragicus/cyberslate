#!/usr/bin/env python3
"""
tools/bt-idle-test.py — Bluetooth off by itself, and not under a headset that is connected for calls (radio.c's guard,
docs/proposal-headset-start.md task 1, 2026-12-03), on the Mac: `rossini-host radio-look SECONDS` runs the guard's
look once a second with btfd stood in for (lipc-get-prop: BTstate 1, "on, nothing connected", as btfd says once it
has ended the music's link; lipc-set-prop: its arguments kept) and the wait given in seconds (ROSSINI_BT_IDLE_S).
  nothing connected: BTenable 0 asked once the wait is over, and said;
  a headset our stack has for calls (KAPPS_HEADSET, standing in for its state file): never asked, said once;
  bt_idle_min 0: never.
Usage: python3 -I tools/bt-idle-test.py [BUILD_DIR/rossini-host]
"""
import os, shutil, subprocess, sys, tempfile
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/rossini/rossini-host"
ok = []
def check(n, g): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n)

def run(headset=None, conf="", secs=4):
    """the guard's look for SECS seconds: (what was set, the log, what it printed)"""
    tmp = tempfile.mkdtemp(prefix="btidle-")
    shutil.copytree(f"{root}/tools/shots-seed", f"{tmp}/home")
    if conf: open(f"{tmp}/home/config/radio.conf", "w").write(conf)
    os.makedirs(f"{tmp}/bin")
    open(f"{tmp}/set.txt", "w").close()
    for t, body in {"lipc-get-prop": 'case "$*" in *BTstate*) echo 1 ;; *wirelessEnable*) echo 0 ;; *) echo ;; esac',
                    "lipc-set-prop": f'echo "$*" >> \'{tmp}/set.txt\''}.items():
        open(f"{tmp}/bin/{t}", "w").write("#!/bin/sh\n" + body + "\n"); os.chmod(f"{tmp}/bin/{t}", 0o755)
    env = dict(os.environ, KAPPS_STORAGE_TEST="1", KAPPS_HOME=f"{tmp}/home", KAPPS_DIR=__import__("drive").kapps_dir(root), KAPPS_LOG=f"{tmp}/radio.txt",
               ROSSINI_BT_IDLE_S="2", PATH=f"{tmp}/bin:{os.environ['PATH']}")
    env.pop("KAPPS_HEADSET", None)
    if headset: env["KAPPS_HEADSET"] = headset
    r = subprocess.run([host, "radio-look", str(secs)], env=env, capture_output=True, text=True, timeout=60)
    import time; time.sleep(0.5)   # (lipc-set-prop runs in the background)
    out = open(f"{tmp}/set.txt").read(), (open(f"{tmp}/radio.txt").read() if os.path.exists(f"{tmp}/radio.txt") else ""), r.stdout
    shutil.rmtree(tmp)
    return out

sets, log, said = run()
check("on with nothing connected: Bluetooth off once the wait is over", sets.count("BTenable 0:6") == 1
      and "radio: Bluetooth on with nothing connected for 15 min: off" in log)
check("… and the look says what it saw", "BTstate 1, a headset for calls 0, bt_idle_min 15" in said)
sets, log, said = run(headset="60 80 1 6")
check("a headset connected for calls, btfd says nothing is: Bluetooth left on", "BTenable" not in sets and "a headset for calls 1" in said)
check("… said once, not at every look", log.count("a headset is here for calls: left on") == 1)
sets, log, said = run(headset="-1 -1 0 0")
check("a headset's file with no calls link (music alone, gone by btfd's count): off as before", sets.count("BTenable 0:6") == 1)
sets, log, said = run(conf="bt_idle_min=0\n")
check("bt_idle_min 0: never", "BTenable" not in sets)
print("all as expected" if all(ok) else f"{ok.count(False)} FAILED")
sys.exit(0 if all(ok) else 1)
