#!/usr/bin/env python3
"""
tests/wifi-join-test.py — Settings › Wi-Fi (app_wifinets.c) on the Mac by real taps against MockDaemons (netd.sock):
  - a saved network joins by its netid (`join 4`, never its name)
  - a nearby secured network asks for its password and calls `add-file` (password never on command line/log, file gone after)
  - a saved network's page forgets it only after confirming in the popup card (`forget 3`)
Usage: python3 -I tests/wifi-join-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mock_daemons import MockDaemons
import drive

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n)

tmp = tempfile.mkdtemp(prefix="wifijoin-")
home, sec, bin_, run_d = f"{tmp}/home", f"{tmp}/sec", f"{tmp}/bin", f"{tmp}/run"
shutil.copytree(f"{root}/tools/shots-seed", home)
for d in (f"{home}/logs", sec, bin_, run_d):
    os.makedirs(d, exist_ok=True)
for t in ("curl", "wget"):
    open(f"{bin_}/{t}", "w").write("#!/bin/sh\nexit 7\n")
    os.chmod(f"{bin_}/{t}", 0o755)
fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
os.mkfifo(fifo)

profiles = [
    {"netid": 1, "ssid": "Harbour Home", "km": "WPA2-PSK"},
    {"netid": 3, "ssid": "Ferry Cafe", "km": "WPA2-PSK"},
    {"netid": 4, "ssid": "Pocket Hotspot", "km": "WPA2-PSK"},
]
scans = [
    {"ssid": "Harbour Home", "sig": 5, "known": True, "secured": True, "km": "WPA2-PSK"},
    {"ssid": "Pocket Hotspot", "sig": 4, "known": True, "secured": True, "km": "WPA2-PSK"},
    {"ssid": "Pier Four Printer", "sig": 3, "known": False, "secured": True, "km": "WPA2-PSK"},
    {"ssid": "Ferry Cafe", "sig": 1, "known": True, "secured": True, "km": "WPA2-PSK"},
]

captured_add = []


class _CapturingDaemons(MockDaemons):
    def _handle_netd(self, line):
        if line.startswith("add-file "):
            path = line[len("add-file "):].strip()
            try:
                captured_add.append(open(path, "r", encoding="utf-8", errors="replace").read())
            except OSError:
                pass
        return super()._handle_netd(line)


with _CapturingDaemons(
    f"{tmp}/s",
    wifi_radio=1,
    wifi_state="CONNECTED",
    wifi_ssid="Harbour Home",
    wifi_profiles=profiles,
    wifi_scans=scans,
) as md:
    env = dict(
        os.environ,
        **md.env(),
        CYBERSLATE_HOME=home,
        CYBERSLATE_DIR=drive.cs_dir(root),
        CYBERSLATE_SECRETS=sec,
        CYBERSLATE_RUN_DIR=run_d,
        CYBERSLATE_STORAGE_TEST="1",
        CYBERSLATE_LOG=log,
        CYBERSLATE_INPUT=fifo,
        CYBERSLATE_SCREEN="1072x1448@300",
        PATH=f"{bin_}:{os.environ['PATH']}",
    )
    p = subprocess.Popen([host, "wifi"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    out, cs = open(fifo, "w"), [99990000000]

    def tap(x, y, wait=0.6):
        for what in ("down", "up"):
            cs[0] += 5
            out.write(f"{cs[0]} {what} {round(x * 1072 / 758)} {round(y * 1072 / 758)} 0 0\n")
            out.flush()
            time.sleep(0.08)
        time.sleep(wait)

    time.sleep(2.5)
    ROW = lambda k: 228 + 54 + 80 * k + 40
    tap(200, ROW(2), 1.2)                                  # Pocket Hotspot (netid 4)
    check("a saved network joins by its netid", "join 4" in md.netd_cmds)
    check("… never by its name", not any("Pocket" in c for c in md.netd_cmds))

    tap(200, ROW(3) + 54, 1.2)                             # nearby: Pier Four Printer
    check("a nearby secured one asks for its password", "open field" in open(log).read())
    for x in (80.6, 155.6, 230.5, 302.6, 379, 452.5, 527.5, 602.5):
        tap(x, 772, 0.25)   # a s d f g h j k
    tap(510, 44, 2.0)                                      # Save
    h = captured_add[0] if captured_add else ""
    lines = h.splitlines()
    check("its profile sent via add-file: ssid, secured, password",
          len(lines) >= 3 and lines[0] == "Pier Four Printer" and lines[1] == "1" and "sdfghjk" in lines[2])
    check("the password never in netd command or log",
          not any("sdfghjk" in c for c in md.netd_cmds) and "sdfghjk" not in open(log).read())
    check("its temp file gone", not os.path.exists(f"{sec}/wifi-new"))

    tap(700, ROW(1), 1.2)                                  # Ferry Cafe's ›
    check("a saved network's page", "open wifinet" in open(log).read())
    y_forget = 580   # (under the four rows, the hotspot switch and Join)
    tap(379, y_forget, 0.8)
    check("Forget: one tap opens confirm card, does nothing yet", "forget 3" not in md.netd_cmds)
    tap(519, 502, 1.2)
    check("… confirm card forgets it (netid 3)", "forget 3" in md.netd_cmds)

    out.close()
    p.terminate()
    p.wait(5)
    if not all(ok):
        print("netd_cmds:", md.netd_cmds)
        print(open(log).read()[-1500:])

shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
