#!/usr/bin/env python3
"""
tools/wifi-need-test.py — the CyberSlate's smart Wi-Fi (wifi_need.c) on the Mac,
its minutes as seconds (KAPPS_WIFI_SCALE=0.01: the Bot's 5 min after closing = 3 s, the grace of 10 min = 6 s).
Stand-in Kindle tools: the radio is a file (lipc-set-prop wirelessEnable writes it, lipc-get-prop reads it), every
set recorded. Checked: on already and nothing needing it → off after the grace; the Bot turns it on, keeps it while
in front, off 5 min (3 s) after it closes; held off (config/wifi.conf hold=1) the Bot doesn't turn it on; Podcasts
opened with the last sync 6+ h old syncs (on), but not while held; the control center's switch holds it off and its
on releases the hold. Usage: python3 -I tools/wifi-need-test.py [BUILD_DIR/rossini-host]
"""
import os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/rossini/rossini-host"
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)

def run(app, radio, steps, held=False, synced_ago=60, cm=None, cm_connect=False):
    tmp = tempfile.mkdtemp(); home, bin_ = f"{tmp}/home", f"{tmp}/bin"
    shutil.copytree(f"{root}/tools/shots-seed", home)
    os.makedirs(f"{home}/logs", exist_ok=True); os.makedirs(f"{home}/cache", exist_ok=True); os.makedirs(bin_)
    open(f"{home}/cache/today-synced", "w").write(f"{int(time.time()) - synced_ago} ok")
    if held: open(f"{home}/config/wifi.conf", "w").write("hold=1\n")
    rf, cmf, setlog = f"{tmp}/radio", f"{tmp}/cm", f"{tmp}/set.txt"
    open(rf, "w").write(str(radio))
    if cm is not None: open(cmf, "w").write(cm)
    cm_get = f"cat '{cmf}'" if cm is not None else f'[ "$(cat \'{rf}\')" = 1 ] && echo CONNECTED || echo NA'
    cm_set = f' *"ensureConnection wifi"*) echo CONNECTED > \'{cmf}\' ;;' if (cm is not None and cm_connect) else ""
    tools = {
        "lipc-get-prop": f'case "$*" in *wirelessEnable*) cat \'{rf}\' ;; *cmState*) {cm_get} ;; '
                         '*signalStrength*) echo 4/5 ;; *BTstate*) echo 0 ;; *) echo ;; esac',
        "lipc-set-prop": f'echo "$(date +%s) $*" >> \'{setlog}\'; case "$*" in *"wirelessEnable 0"*) echo 0 > \'{rf}\' ;; *"wirelessEnable 1"*) echo 1 > \'{rf}\' ;;{cm_set} esac',
    }
    for t in ("lipc-send-event", "lipc-wait-event", "lipc-hash-prop", "wpa_cli", "iptables"): tools[t] = "exit 0"
    for t in ("curl", "wget"): tools[t] = "exit 7"
    for t, body in tools.items():
        open(f"{bin_}/{t}", "w").write("#!/bin/sh\n" + body + "\n"); os.chmod(f"{bin_}/{t}", 0o755)
    fifo, log = f"{tmp}/in", f"{home}/logs/kapps.txt"
    os.mkfifo(fifo)
    env = dict(os.environ, KAPPS_HOME=home, KAPPS_DIR=__import__("drive").kapps_dir(root), ROSSINI_SECRETS=f"{tmp}/sec", KAPPS_STORAGE_TEST="1",
               KAPPS_LOG=log, KAPPS_INPUT=fifo, KAPPS_SCREEN="1072x1448@300", KAPPS_WIFI_SCALE="0.01",
               PATH=f"{bin_}:{os.environ['PATH']}")
    p = subprocess.Popen([host, app], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    out, cs = open(fifo, "w"), [99990000000]
    def tap(x, y, wait=0.7):
        for what in ("down", "up"):
            cs[0] += 5; out.write(f"{cs[0]} {what} {round(x*1072/758)} {round(y*1072/758)} 0 0\n"); out.flush(); time.sleep(0.08)
        time.sleep(wait)
    def radio_now(): return open(rf).read().strip()
    def logged(s): return s in open(log).read()
    def conf(): return open(f"{home}/config/wifi.conf").read() if os.path.exists(f"{home}/config/wifi.conf") else ""
    def sets(): return open(setlog).read() if os.path.exists(setlog) else ""
    time.sleep(1.5)
    steps(tap, radio_now, logged, conf, sets)
    p.terminate(); p.wait()
    shutil.rmtree(tmp)

def on_already(tap, radio, logged, conf, sets):
    time.sleep(2)
    check("on already, nothing needs it: still on in its grace", radio() == "1")
    time.sleep(6)
    check("… off after the grace (10 min = 6 s)", radio() == "0" and logged("nothing needs it: off"))
run("apps", 1, on_already)

def bot(tap, radio, logged, conf, sets):
    time.sleep(2.5)
    check("the Bot turns it on", radio() == "1")
    time.sleep(8)
    check("… and keeps it while it's in front", radio() == "1")
    tap(44, 44)                         # the Bot's home: ✕ (to Apps)
    time.sleep(1.5)
    check("closed: still on in its linger (5 min = 3 s)", radio() == "1")
    time.sleep(7)
    check("… off after it", radio() == "0")
run("chat", 0, bot)

def bot_held(tap, radio, logged, conf, sets):
    time.sleep(4)
    check("held off: the Bot doesn't turn it on", radio() == "0" and logged("but it's held off"))
run("chat", 0, bot_held, held=True)

def pods_stale(tap, radio, logged, conf, sets):
    time.sleep(3)
    check("Podcasts, the last sync 7 h old: a sync, on", radio() == "1" and logged("sync: starting"))
run("podcasts", 0, pods_stale, synced_ago=7 * 3600)

def pods_stale_held(tap, radio, logged, conf, sets):
    time.sleep(3)
    check("… but not while held off", radio() == "0" and not logged("sync: starting"))
run("podcasts", 0, pods_stale_held, held=True, synced_ago=7 * 3600)

def switch(tap, radio, logged, conf, sets):
    tap(690, 44)                        # the control center
    tap(377, 173, 1.5)                  # Wi-Fi off, one tap
    check("the control center's off: off and held", radio() == "0" and "hold=1" in conf())
    tap(377, 173, 3)                    # on again
    check("its on: on, the hold released", radio() == "1" and "hold=0" in conf())
run("apps", 1, switch)

def ready_demand(tap, radio, logged, conf, sets):
    time.sleep(1.5)
    check("radio on but READY: Bot nudges ensureConnection wifi", "-s com.lab126.cmd ensureConnection wifi" in sets() and logged("wifi: ensure"))
run("chat", 1, ready_demand, cm="READY", cm_connect=True)

def ready_capped(tap, radio, logged, conf, sets):
    time.sleep(5)
    n = sets().count("ensureConnection wifi")
    check("radio on, stays READY (out of range): auto-retries capped at 3", 1 <= n <= 3)
run("apps", 1, ready_capped, cm="READY", cm_connect=False)

def pending_stalled(tap, radio, logged, conf, sets):
    time.sleep(2.5)
    check("radio on, stalled PENDING: nudges ensureConnection wifi", "-s com.lab126.cmd ensureConnection wifi" in sets() and logged("stalled"))
run("apps", 1, pending_stalled, cm="PENDING", cm_connect=True)
print("all as expected" if all(ok) else "NOT as expected")
