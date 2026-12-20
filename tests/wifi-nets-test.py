#!/usr/bin/env python3
"""
tests/wifi-nets-test.py — Settings › Wi-Fi (app_wifinets.c) on the Mac by real taps via MockDaemons (netd.sock + btd.sock).
Checked:
  - tapping connected Harbour Home sends `reconnect 1`, never `off`
  - tapping saved Pocket Hotspot sends `join 4`
  - tapping Lighthouse Guest's › opens its page without forgetting
  - Wi-Fi off in one tap (Wi-Fi screen & Control Center) sends `off` to netd without touching Bluetooth
  - no password reaches the log
Usage: python3 -I tests/wifi-nets-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mock_daemons import MockDaemons, DEFAULT_SHOT_PROFILES
import drive

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
tmp = tempfile.mkdtemp(prefix="wifinets-")
home, bin_, run_d = f"{tmp}/home", f"{tmp}/bin", f"{tmp}/run"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True)
os.makedirs(bin_, exist_ok=True)
os.makedirs(run_d, exist_ok=True)
for t in ("curl", "wget"):
    open(f"{bin_}/{t}", "w").write("#!/bin/sh\nexit 7\n")
    os.chmod(f"{bin_}/{t}", 0o755)
fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
os.mkfifo(fifo)

ok = []
def check(n, g):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n)

ROW = lambda i: 88 + 12 + 118 + 10 + 54 + i * 80 + 40
FORGET_X = 758 - 30 - 62

with MockDaemons(
    f"{tmp}/s",
    wifi_radio=1,
    wifi_state="CONNECTED",
    wifi_ssid="Harbour Home",
    wifi_profiles=DEFAULT_SHOT_PROFILES,
    wifi_scans=[{"ssid": "Pocket Hotspot", "sig": 4, "known": True, "secured": True, "km": "WPA2-PSK"}],
    bt_state=2,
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
        PATH=f"{bin_}:{os.environ['PATH']}",
    )

    def tap(out, cs, x, y, wait=0.7):
        for what in ("down", "up"):
            cs[0] += 5
            out.write(f"{cs[0]} {what} {round(x * 1072 / 758)} {round(y * 1072 / 758)} 0 0\n")
            out.flush()
            time.sleep(0.08)
        time.sleep(wait)

    p = subprocess.Popen([host, "wifi"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    out, cs = open(fifo, "w"), [99990000000]
    time.sleep(2.2)
    tap(out, cs, 300, ROW(0), 1.2)                  # Harbour Home (connected): reconnect
    check("reconnect uses netd reconnect 1, never off", "reconnect 1" in md.netd_cmds and "off" not in md.netd_cmds)
    tap(out, cs, 300, ROW(2), 1.0)                  # Pocket Hotspot: join 4
    check("a tap joins it, by its netid", "join 4" in md.netd_cmds)
    tap(out, cs, FORGET_X + 30, ROW(3), 0.8)        # Lighthouse Guest's ›: its page
    check("a saved network's › opens its page", "open wifinet" in open(log).read())
    tap(out, cs, 44, 44, 0.8)                       # back
    check("nothing deleted on the way", not any(c.startswith("forget ") for c in md.netd_cmds))
    tap(out, cs, 648, 88 + 12 + 59, 1.2)            # Wi-Fi switch: off in one tap
    check("Wi-Fi's switch: off in one tap, Bluetooth untouched", "off" in md.netd_cmds and "off" not in md.btd_cmds)
    out.close()
    p.terminate()
    p.wait(5)

    # Control Center Wi-Fi tile over Apps
    md.netd_cmds.clear()
    md.btd_cmds.clear()
    md.wifi_radio = 1
    md.wifi_state = "CONNECTED"
    md.wifi_ssid = "Harbour Home"
    p = subprocess.Popen([host, "apps"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    out = open(fifo, "w")
    time.sleep(2.2)
    tap(out, cs, 690, 44, 0.7)                      # Control Center
    tap(out, cs, 377, 257, 1.5)                     # Wi-Fi tile off (below light + warmth rows)
    check("the control center: Wi-Fi off in one tap, Bluetooth untouched", "off" in md.netd_cmds and "off" not in md.btd_cmds)
    out.close()
    p.terminate()
    p.wait(5)

check("no password in the log", "not-a-real-password" not in open(log).read())
shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
