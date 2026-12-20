#!/usr/bin/env python3
"""
tests/radio-test.py — Boondocking and No emissions on the Mac (radio.c) via MockDaemons (netd.sock, btd.sock, powerd.sock).

With config/radio.conf's mode set, nothing turns a held radio on: an internet app (Assistant), the control center's
Wi-Fi tile, the sleep screen's sync (`sleep-sync --force`); in Boondocking Bluetooth still turns on, in No emissions
it doesn't. Control center and Settings › Bluetooth switches write the mode and cut the radios.
Usage: python3 -I tests/radio-test.py [BUILD_DIR/cyberslate-host]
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

# where the taps go (design units; apps:status with Kobo warmth row +84, and Settings › Bluetooth POWER & RADIOS)
CC_BT, CC_WIFI, CC_BOON, CC_SSH = (136, 257), (377, 257), (533, 241), (533, 337)
BT_BOON, BT_NOEMIT = (679, 527), (679, 597)


class SlateRadio:
    def __init__(self, app, mode="", wifi=0, bt=0, args=()):
        self.tmp = tempfile.mkdtemp(prefix="radio-")
        home, bin_, run_d = f"{self.tmp}/home", f"{self.tmp}/bin", f"{self.tmp}/run"
        self.home = home
        shutil.copytree(f"{root}/tools/shots-seed", home)
        os.makedirs(f"{home}/logs", exist_ok=True)
        os.makedirs(f"{home}/cache", exist_ok=True)
        os.makedirs(bin_, exist_ok=True)
        os.makedirs(run_d, exist_ok=True)
        if mode:
            open(f"{home}/config/radio.conf", "w").write(f"mode={mode}\nsince={int(time.time())}\n")
        for t in ("curl", "wget"):
            open(f"{bin_}/{t}", "w").write("#!/bin/sh\nexit 7\n")
            os.chmod(f"{bin_}/{t}", 0o755)
        self.md = MockDaemons(
            f"{self.tmp}/s",
            wifi_radio=wifi,
            wifi_state=("CONNECTED" if wifi else "NOT_CONNECTED"),
            bt_state=bt,
        )
        self.fifo, self.log = f"{self.tmp}/in", f"{home}/logs/cyberslate.txt"
        os.mkfifo(self.fifo)
        self.env = dict(
            os.environ,
            **self.md.env(),
            CYBERSLATE_HOME=home,
            CYBERSLATE_DIR=drive.cs_dir(root),
            CYBERSLATE_SECRETS=f"{self.tmp}/sec",
            CYBERSLATE_RUN_DIR=run_d,
            CYBERSLATE_STORAGE_TEST="1",
            CYBERSLATE_LOG=self.log,
            CYBERSLATE_INPUT=self.fifo,
            CYBERSLATE_SCREEN="1072x1448@300",
            CYBERSLATE_WIFI_SCALE="0.01",
            CYBERSLATE_PAUSE_SLEEP_CMD="true",
            PATH=f"{bin_}:{os.environ['PATH']}",
        )
        self.p = subprocess.Popen([host, app, *args], env=self.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.out, self.cs = open(self.fifo, "w"), 99990000000
        time.sleep(1.5)

    def tap(self, xy, wait=1.0):
        for what in ("down", "up"):
            self.cs += 5
            self.out.write(f"{self.cs} {what} {round(xy[0] * 1072 / 758)} {round(xy[1] * 1072 / 758)} 0 0\n")
            self.out.flush()
            time.sleep(0.08)
        time.sleep(wait)

    def logged(self, s):
        return os.path.exists(self.log) and s in open(self.log).read()

    def conf(self):
        p = f"{self.home}/config/radio.conf"
        return open(p).read() if os.path.exists(p) else ""

    def close(self):
        try:
            self.out.close()
        except OSError:
            pass
        self.p.terminate()
        self.p.wait(5)
        self.md.close()
        shutil.rmtree(self.tmp, ignore_errors=True)


# Boondocking: an internet app opens on what it has; an explicit user Wi-Fi need (Sync) is refused and logged
k = SlateRadio("chat", mode="boondocking")
time.sleep(1.5)
check("Boondocking: Assistant opened, Wi-Fi not turned on", "on" not in k.md.netd_cmds)
k.close()

k = SlateRadio("apps:status", mode="boondocking")
k.tap((379, 432))                       # Sync tile in the control center (below light + warmth rows)
check("… its need refused, said", "on" not in k.md.netd_cmds and k.logged("Boondocking holds Wi-Fi off"))
k.close()

# Boondocking: the control center
k = SlateRadio("apps:status", mode="boondocking", bt=0)
k.tap(CC_WIFI)
check("Boondocking: the Wi-Fi tile turns nothing on …", "on" not in k.md.netd_cmds)
check("… and opens Settings › Bluetooth", k.logged("open bluetooth"))
k.close()

k = SlateRadio("apps:status", mode="boondocking", bt=0)
k.tap(CC_BT)
check("Boondocking: Bluetooth still turns on", "on" in k.md.btd_cmds)
k.close()

k = SlateRadio("apps:status", mode="boondocking")
k.tap(CC_SSH)
check("Boondocking: the SSH tile opens Settings › Bluetooth", k.logged("open bluetooth") and not k.logged("status: ssh start"))
k.close()

# No emissions: Bluetooth held off too
k = SlateRadio("apps:status", mode="no-emissions", bt=0)
k.tap(CC_BT)
check("No emissions: the Bluetooth tile turns nothing on", "on" not in k.md.btd_cmds and k.logged("open bluetooth"))
k.close()

# Control center Boondocking switch and Settings › Bluetooth No emissions switch
k = SlateRadio("apps:status", wifi=1, bt=1)
k.tap(CC_BOON, 1.8)
check("the control center's Boondocking: on, written, Wi-Fi off",
      "mode=boondocking" in k.conf() and "off" in k.md.netd_cmds and k.logged("radio: Boondocking on (the control center)"))
check("… Bluetooth not cut for it", "off" not in k.md.btd_cmds)
k.close()

k = SlateRadio("bluetooth", wifi=1, bt=2)
k.tap(BT_NOEMIT, 1.8)
check("Bluetooth › No emissions: on, written, Wi-Fi and Bluetooth off",
      "mode=no-emissions" in k.conf() and "off" in k.md.netd_cmds and "off" in k.md.btd_cmds)
k.md.netd_cmds.clear()
k.tap(BT_NOEMIT)
check("… its second tap: off, nothing turned on",
      "mode=\n" in k.conf() and "on" not in k.md.netd_cmds and k.logged("No emissions off"))
k.close()

# Sleep screen sync: no Wi-Fi in a mode
tmp = tempfile.mkdtemp(prefix="radio-sync-")
shutil.copytree(f"{root}/tools/shots-seed", f"{tmp}/home")
open(f"{tmp}/home/config/radio.conf", "w").write("mode=boondocking\n")
with MockDaemons(f"{tmp}/s", wifi_radio=0) as md:
    env = dict(
        os.environ,
        **md.env(),
        CYBERSLATE_STORAGE_TEST="1",
        CYBERSLATE_HOME=f"{tmp}/home",
        CYBERSLATE_DIR=drive.cs_dir(root),
        CYBERSLATE_LOG=f"{tmp}/sleep.txt",
    )
    subprocess.run([host, "sleep-sync", "--force"], env=env, capture_output=True, timeout=30)
    log = open(f"{tmp}/sleep.txt").read() if os.path.exists(f"{tmp}/sleep.txt") else ""
    check("Boondocking: the sleep screen's sync turns Wi-Fi on not",
          "on" not in md.netd_cmds and "sleep-sync: none: Boondocking holds Wi-Fi off" in log)
shutil.rmtree(tmp, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
