#!/usr/bin/env python3
"""
tests/radio-test.py — Boondocking and No emissions on the Mac (radio.c).
Stand-in Kindle tools as tests/wifi-need-test.py's: the radios are files (lipc-set-prop wirelessEnable / BTenable write
them, lipc-get-prop reads them), every set recorded. With config/radio.conf's mode set, nothing that asks turns a radio
on: an internet app (the Bot), the control center's Wi-Fi tile, the sleep screen's sync (`sleep-sync --force`); in
Boondocking Bluetooth still turns on, in No emissions it doesn't. Utilities › Power's switches write the mode and cut
the radios; a held tile opens that page. Usage: python3 -I tests/radio-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)

# where the taps go (design units; apps-status and Settings › Bluetooth POWER & RADIOS)
CC_BT, CC_WIFI, CC_BOON, CC_SSH = (136, 173), (377, 173), (533, 157), (533, 253)
BT_BOON, BT_NOEMIT = (679, 527), (679, 597)


class Kindle:
    def __init__(self, app, mode="", wifi=0, bt=0, args=()):
        self.tmp = tempfile.mkdtemp(); home, bin_ = f"{self.tmp}/home", f"{self.tmp}/bin"
        self.home = home
        shutil.copytree(f"{root}/tools/shots-seed", home)
        os.makedirs(f"{home}/logs", exist_ok=True); os.makedirs(f"{home}/cache", exist_ok=True); os.makedirs(bin_)
        if mode: open(f"{home}/config/radio.conf", "w").write(f"mode={mode}\nsince={int(time.time())}\n")
        self.rf, self.bf, self.setlog = f"{self.tmp}/radio", f"{self.tmp}/bt", f"{self.tmp}/set.txt"
        open(self.rf, "w").write(str(wifi)); open(self.bf, "w").write(str(bt)); open(self.setlog, "w").close()
        tools = {
            "lipc-get-prop": f'case "$*" in *wirelessEnable*) cat \'{self.rf}\' ;; *cmState*) [ "$(cat \'{self.rf}\')" = 1 ] && echo CONNECTED || echo NA ;; '
                             f'*signalStrength*) echo 4/5 ;; *BTstate*) cat \'{self.bf}\' ;; *state*) echo active ;; *) echo ;; esac',
            "lipc-set-prop": f'echo "$*" >> \'{self.setlog}\'; case "$*" in *"wirelessEnable 0"*) echo 0 > \'{self.rf}\' ;; '
                             f'*"wirelessEnable 1"*) echo 1 > \'{self.rf}\' ;; *"BTenable 1"*) echo 1 > \'{self.bf}\' ;; *"BTenable 0"*) echo 0 > \'{self.bf}\' ;; esac',
        }
        for t in ("lipc-send-event", "lipc-wait-event", "lipc-hash-prop", "wpa_cli", "iptables"): tools[t] = "exit 0"
        for t in ("curl", "wget"): tools[t] = "exit 7"
        for t, body in tools.items():
            open(f"{bin_}/{t}", "w").write("#!/bin/sh\n" + body + "\n"); os.chmod(f"{bin_}/{t}", 0o755)
        self.fifo, self.log = f"{self.tmp}/in", f"{home}/logs/cyberslate.txt"
        os.mkfifo(self.fifo)
        self.env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=__import__("drive").cs_dir(root), CYBERSLATE_SECRETS=f"{self.tmp}/sec", CYBERSLATE_STORAGE_TEST="1",
                        CYBERSLATE_LOG=self.log, CYBERSLATE_INPUT=self.fifo, CYBERSLATE_SCREEN="1072x1448@300", CYBERSLATE_WIFI_SCALE="0.01",
                        CYBERSLATE_PAUSE_SLEEP_CMD="true", PATH=f"{bin_}:{os.environ['PATH']}")
        self.p = subprocess.Popen([host, app, *args], env=self.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.out, self.cs = open(self.fifo, "w"), 99990000000
        time.sleep(1.5)

    def tap(self, xy, wait=1.0):
        for what in ("down", "up"):
            self.cs += 5; self.out.write(f"{self.cs} {what} {round(xy[0]*1072/758)} {round(xy[1]*1072/758)} 0 0\n"); self.out.flush(); time.sleep(0.08)
        time.sleep(wait)
    def sets(self): return open(self.setlog).read()
    def logged(self, s): return s in open(self.log).read()
    def conf(self):
        p = f"{self.home}/config/radio.conf"
        return open(p).read() if os.path.exists(p) else ""
    def close(self):
        self.p.terminate(); self.p.wait(); shutil.rmtree(self.tmp)


# Boondocking: an internet app opens on what it has; an explicit user Wi-Fi need (Sync) is refused and logged
k = Kindle("chat", mode="boondocking")
time.sleep(2)
check("Boondocking: the Bot opened, Wi-Fi not turned on", "wirelessEnable 1" not in k.sets())
k.close()
k = Kindle("apps:status", mode="boondocking")
k.tap((379, 348))                       # Sync tile in the control center
check("… its need refused, said", "wirelessEnable 1" not in k.sets() and k.logged("Boondocking holds Wi-Fi off"))
k.close()

# Boondocking: the control center
k = Kindle("apps:status", mode="boondocking", bt=0)
k.tap(CC_WIFI)
check("Boondocking: the Wi-Fi tile turns nothing on …", "wirelessEnable 1" not in k.sets())
check("… and opens Settings › Bluetooth", k.logged("open bluetooth"))
k.close()
k = Kindle("apps:status", mode="boondocking", bt=0)
k.tap(CC_BT)
check("Boondocking: Bluetooth still turns on", "BTenable 1" in k.sets())
k.close()
k = Kindle("apps:status", mode="boondocking")
k.tap(CC_SSH)
check("Boondocking: the SSH tile opens Settings › Bluetooth (no sshd.sh)", k.logged("open bluetooth") and not k.logged("status: ssh start"))
k.close()

# No emissions: Bluetooth held off too
k = Kindle("apps:status", mode="no-emissions", bt=0)
k.tap(CC_BT)
check("No emissions: the Bluetooth tile turns nothing on", "BTenable 1" not in k.sets() and k.logged("open bluetooth"))
k.close()

# the control center's Boondocking switch, and Utilities › Power's
k = Kindle("apps:status", wifi=1, bt=1)
k.tap(CC_BOON, 2.5)
check("the control center's Boondocking: on, written, Wi-Fi off", "mode=boondocking" in k.conf() and "wirelessEnable 0" in k.sets()
      and k.logged("radio: Boondocking on (the control center)"))
check("… Bluetooth not cut for it (on again after the off: wifi_off's keep)", "BTenable 0" not in k.sets())
k.close()
k = Kindle("bluetooth", wifi=1, bt=2)
k.tap(BT_NOEMIT, 2.5)
check("Bluetooth › No emissions: on, written, Wi-Fi and Bluetooth off", "mode=no-emissions" in k.conf() and "wirelessEnable 0" in k.sets()
      and "BTenable 0" in k.sets())
k.tap(BT_NOEMIT)
check("… its second tap: off, nothing turned on", "mode=\n" in k.conf() and "wirelessEnable 1" not in k.sets() and k.logged("No emissions off"))
k.close()

# the sleep screen's sync: no Wi-Fi in a mode
tmp = tempfile.mkdtemp()
shutil.copytree(f"{root}/tools/shots-seed", f"{tmp}/home")
open(f"{tmp}/home/config/radio.conf", "w").write("mode=boondocking\n")
os.makedirs(f"{tmp}/bin")
open(f"{tmp}/set.txt", "w").close()
for t, body in {"lipc-get-prop": 'case "$*" in *wirelessEnable*) echo 0 ;; *) echo ;; esac',
                "lipc-set-prop": f'echo "$*" >> \'{tmp}/set.txt\''}.items():
    open(f"{tmp}/bin/{t}", "w").write("#!/bin/sh\n" + body + "\n"); os.chmod(f"{tmp}/bin/{t}", 0o755)
env = dict(os.environ, CYBERSLATE_STORAGE_TEST="1", CYBERSLATE_HOME=f"{tmp}/home", CYBERSLATE_DIR=f"{tmp}/home", CYBERSLATE_LOG=f"{tmp}/sleep.txt", PATH=f"{tmp}/bin:{os.environ['PATH']}")
subprocess.run([host, "sleep-sync", "--force"], env=env, capture_output=True, timeout=30)
log = open(f"{tmp}/sleep.txt").read() if os.path.exists(f"{tmp}/sleep.txt") else ""
check("Boondocking: the sleep screen's sync turns Wi-Fi on not", "wirelessEnable 1" not in open(f"{tmp}/set.txt").read()
      and "sleep-sync: none: Boondocking holds Wi-Fi off" in log)
shutil.rmtree(tmp)

print("all as expected" if all(ok) else "NOT as expected")
