#!/usr/bin/env python3
"""
tests/wifi-join-test.py — Utilities › Wi-Fi (app_wifinets.c) on the Mac by real taps, against a fake wifid
that logs what it's told: a saved network joins by its netid (ensureConnection "wifi:4", never its name: cmd only
resolves numbers); a nearby one asks for its password and makes a profile from a file (the password in the hash, never
on a command line, the file gone after); a saved network's page forgets it after two taps.
Usage: python3 -I tests/wifi-join-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
tmp = tempfile.mkdtemp(); home, sec, bin_ = f"{tmp}/home", f"{tmp}/sec", f"{tmp}/bin"
shutil.copytree(f"{root}/tools/shots-seed", home)
for d in (f"{home}/logs", sec, bin_): os.makedirs(d, exist_ok=True)
calls, made = f"{tmp}/calls", f"{tmp}/made"
def fake(name, body):
    open(f"{bin_}/{name}", "w").write("#!/bin/sh\n" + body); os.chmod(f"{bin_}/{name}", 0o755)
fake("lipc-get-prop", 'case "$*" in *cmState*) echo CONNECTED ;; *wirelessEnable*) echo 1 ;; *signalStrength*) echo 4/5 ;; *) echo ;; esac\n')
fake("lipc-set-prop", f'echo "$*" >> {calls}\n')
fake("lipc-hash-prop", f'''case "$*" in
*createProfile*) echo "ARGS $*" >> {calls}; cat > {made} ;;
*profileData*) cat > /dev/null; n=0; for e in "1 Harbour Home" "3 Ferry Cafe" "4 Pocket Hotspot"; do
	printf 'Hash Index: %d\\n\\tnetid = (%s)\\n\\tessid = "%s"\\n\\tsecured = "yes"\\n\\tpsk = "x"\\n\\n' $n "${{e%% *}}" "${{e#* }}"; n=$((n + 1)); done ;;
*scanList*) cat > /dev/null; n=0; for e in "5:Harbour Home:yes" "4:Pocket Hotspot:yes" "3:Pier Four Printer:no" "1:Ferry Cafe:yes"; do
	printf 'Hash Index: %d\\n\\tessid = "%s"\\n\\tsecured = "yes"\\n\\tknown = "%s"\\n\\tsignal = (%s)\\n\\n' $n "$(echo "$e" | cut -d: -f2)" "${{e##*:}}" "${{e%%:*}}"; n=$((n + 1)); done ;;
*currentEssid*) cat > /dev/null; printf 'Hash Index: 0\\n\\tnetid = (1)\\n\\tessid = "Harbour Home"\\n\\tconnected = "yes"\\n' ;;
*) cat > /dev/null ;;
esac
''')
for t in ("lipc-send-event", "lipc-wait-event", "iptables", "wpa_cli"): fake(t, "exit 0\n")
for t in ("curl", "wget"): fake(t, "exit 7\n")
fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
os.mkfifo(fifo)
env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=__import__("drive").cs_dir(root), CYBERSLATE_SECRETS=sec, CYBERSLATE_STORAGE_TEST="1",
           CYBERSLATE_LOG=log, CYBERSLATE_INPUT=fifo, CYBERSLATE_SCREEN="1072x1448@300", PATH=f"{bin_}:{os.environ['PATH']}")
p = subprocess.Popen([host, "wifi"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out, cs = open(fifo, "w"), [99990000000]
def tap(x, y, wait=0.6):
    for what in ("down", "up"):
        cs[0] += 5; out.write(f"{cs[0]} {what} {round(x*1072/758)} {round(y*1072/758)} 0 0\n"); out.flush(); time.sleep(0.08)
    time.sleep(wait)
def called(): return open(calls).read() if os.path.exists(calls) else ""
time.sleep(3)
# app_wifinets.c: the list from LIST_Y = 88 + 12 + 118 + 10 = 228: the saved header (54), rows of 80
ROW = lambda k: 228 + 54 + 80 * k + 40
tap(200, ROW(2), 1.5)                                  # Pocket Hotspot (netid 4)
check("a saved network joins by its netid", 'ensureConnection "wifi:4"' in called() or "ensureConnection wifi:4" in called())
check("… never by its name", "wifi:Pocket" not in called())
tap(200, ROW(3) + 54, 1.2)                             # nearby: Pier Four Printer (after the 3 saved and its header)
check("a nearby secured one asks for its password", "open field" in open(log).read())
for x in (80.6, 155.6, 230.5, 302.6, 379, 452.5, 527.5, 602.5): tap(x, 772, 0.25)   # a s d f g h j k
tap(510, 44, 2.5)                                      # Save
h = open(made).read() if os.path.exists(made) else ""
check("its profile made: name, secured, the password", 'essid = "Pier Four Printer"' in h and 'secured = "yes"' in h
      and 'psk = "' in h and "sdfghjk" in h)
check("the password never on a command line or in the log", "sdfghjk" not in called() and "sdfghjk" not in open(log).read())
check("its file gone", not os.path.exists(f"{sec}/wifi-new"))
tap(700, ROW(1), 1.2)                                  # Ferry Cafe's ›
check("a saved network's page", "open wifinet" in open(log).read())
y_forget = 88 + 20 + 4 * 68 + 30 + 104 + 42
tap(379, y_forget, 0.8)
check("Forget: one tap opens confirm card, does nothing yet", "deleteProfile" not in called())
tap(519, 502, 1.2)
check("… confirm card forgets it (netid 3)", "deleteProfile 3" in called())
p.terminate(); p.wait()
if not all(ok): print(called()); print(open(log).read()[-1500:])
shutil.rmtree(tmp)
print("all as expected" if all(ok) else "NOT as expected")
