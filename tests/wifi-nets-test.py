#!/usr/bin/env python3
"""
tests/wifi-nets-test.py — the CyberSlate's Wi-Fi (app_wifinets.c) on the Mac by real taps, with stand-in
Kindle tools (lipc-hash-prop answers four saved networks, with a password in each, and a scan; lipc-set-prop records
what it's asked; Bluetooth connected). Checked: a tap on a saved network joins it (cmd ensureConnection "wifi:NETID",
since cmd ignores "wifi:NAME"); its › opens its page (Forget is tested in tests/wifi-join-test.py); no password
reaches the app's log; Wi-Fi off in one tap (its switch, and the control center's over Apps) turns Bluetooth on again.
Usage: python3 -I tests/wifi-nets-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
tmp = tempfile.mkdtemp(); home, bin_ = f"{tmp}/home", f"{tmp}/bin"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True); os.makedirs(bin_)
setlog = f"{tmp}/set.txt"
tools = {
    "lipc-get-prop": "case \"$*\" in *cmState*) echo CONNECTED ;; *wirelessEnable*) echo 1 ;; *signalStrength*) echo 4/5 ;; *BTstate*) echo 2 ;; *) echo ;; esac",
    "lipc-set-prop": f"echo \"$*\" >> '{setlog}'",
    "lipc-hash-prop": """cat > /dev/null
case "$*" in
*profileData*) n=0; for e in "1 Harbour Home" "3 Ferry Cafe" "4 Pocket Hotspot" "7 Lighthouse Guest"; do
	printf 'Hash Index: %d\\n\\tnetid = (%s)\\n\\tessid = "%s"\\n\\tpsk = "not-a-real-password"\\n\\n' $n "${e%% *}" "${e#* }"; n=$((n + 1)); done ;;
*scanList*) printf 'Hash Index: 0\\n\\tessid = "Pocket Hotspot"\\n\\tknown = "yes"\\n\\tsignal = (4)\\n' ;;
*currentEssid*) printf 'Hash Index: 0\\n\\tessid = "Harbour Home"\\n\\tconnected = "yes"\\n' ;;
esac""",
}
for t in ("lipc-send-event", "lipc-wait-event", "wpa_cli", "iptables"): tools[t] = "exit 0"
for t in ("curl", "wget"): tools[t] = "exit 7"
for t, body in tools.items():
    open(f"{bin_}/{t}", "w").write("#!/bin/sh\n" + body + "\n"); os.chmod(f"{bin_}/{t}", 0o755)
fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
os.mkfifo(fifo)
env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=__import__("drive").cs_dir(root), CYBERSLATE_SECRETS=f"{tmp}/sec", CYBERSLATE_STORAGE_TEST="1",
           CYBERSLATE_LOG=log, CYBERSLATE_INPUT=fifo, CYBERSLATE_SCREEN="1072x1448@300", PATH=f"{bin_}:{os.environ['PATH']}")
p = subprocess.Popen([host, "wifi"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out, cs = open(fifo, "w"), [99990000000]
def tap(x, y, wait=0.7):
    for what in ("down", "up"):
        cs[0] += 5; out.write(f"{cs[0]} {what} {round(x*1072/758)} {round(y*1072/758)} 0 0\n"); out.flush(); time.sleep(0.08)
    time.sleep(wait)
def sets(): return open(setlog).read() if os.path.exists(setlog) else ""
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
ROW = lambda i: 88 + 12 + 118 + 10 + 54 + i * 80 + 40   # app_wifinets.c: LIST_Y + the header + row i's middle
FORGET_X = 758 - 30 - 62
time.sleep(2.5)
tap(300, ROW(0), 2.0)                  # Harbour Home (connected): reconnect without dropping Bluetooth
check("reconnect uses cmDisconnect + ensureConnection, never wirelessEnable 0",
      "-s com.lab126.wifid cmDisconnect" in sets() and "-s com.lab126.cmd ensureConnection wifi:1" in sets()
      and "wirelessEnable 0" not in sets())
tap(300, ROW(2))                       # Pocket Hotspot: join
check("a tap joins it, by its netid", "-s com.lab126.cmd ensureConnection wifi:4" in sets())
tap(FORGET_X + 30, ROW(3))             # Lighthouse Guest's ›: its page
check("a saved network's › opens its page", "open wifinet" in open(log).read())
tap(44, 44)                            # back
check("nothing deleted on the way", "deleteProfile" not in sets())
tap(648, 88 + 12 + 59, 3.5)            # the switch: off, one tap; Bluetooth (BTstate 2) on again 2 s later
check("Wi-Fi's switch: off in one tap, Bluetooth on again", "com.lab126.cmd wirelessEnable 0" in sets() and "com.lab126.btfd BTenable 1:6" in sets())
p.terminate(); p.wait()
open(setlog, "w").close()                # the control center's tile, over Apps
p = subprocess.Popen([host, "apps"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(2.5)
tap(690, 44)                           # the control center
tap(377, 173, 3.5)                     # its Wi-Fi switch, once
check("the control center: off in one tap, Bluetooth on again", "com.lab126.cmd wirelessEnable 0" in sets() and "com.lab126.btfd BTenable 1:6" in sets())
p.terminate(); p.wait()
check("no password in the log", "not-a-real-password" not in open(log).read())
shutil.rmtree(tmp)
print("all as expected" if all(ok) else "NOT as expected")
