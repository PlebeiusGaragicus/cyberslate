#!/usr/bin/env python3
"""
tests/hostnet-test.py — the slate's own network and whose the radio is: the real device/hostnet.sh beside the real
cyberslate-netd-host (tests/netd_fixture.py: its stand-in /dev/wmtWifi, a fake wpa_supplicant and DHCP). What is the
script's own is stood in for by small scripts on its PATH (ip, iw, iptables, flock, start-stop-daemon, pidof, a quick
sleep) and a hostapd that only lives, a minute at most; `ip link show ap0` answers by what the radio's node says, as
the driver makes ap0. Checked: start and stop ask the daemon for the radio's mode (A, then S, written by the daemon,
the station paused between and joined again after); the daemon's refusal stands, nothing is hosted and Wi-Fi is put
back; a daemon that does not know the commands, and no daemon at all at the stop, have the script write the node
itself.

Usage: python3 -I tests/hostnet-test.py [BUILD_DIR/cyberslate-host]
"""
import os, subprocess, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from netd_fixture import ROOT, NETD, MockNetd, check, ok, wfile, rfile

if not os.path.exists(NETD):
    print("no cyberslate-netd-host: not run")
    sys.exit(0)

d = MockNetd()
T = d.tmp
calls, log, run = f"{T}/calls", f"{T}/home/logs/hostnet.txt", f"{T}/run"


def script(path, body):
    wfile(path, "#!/bin/sh\n" + body); os.chmod(path, 0o755)


for t in ("iw", "iptables", "flock", "start-stop-daemon", "pidof"):
    script(f"{T}/stub/{t}", "exit 0\n")
script(f"{T}/stub/sleep", "exec /bin/sleep 0.05\n")
script(f"{T}/stub/ip", f'echo "ip $*" >> {calls}\ncase "$*" in "link show ap0") grep -q A {d.wmt_file} ;; esac\n')
hostapd = f'echo "hostapd wmt=$(cat {d.wmt_file})" >> {calls}\n/bin/sleep 60 > /dev/null 2>&1 &\necho $! > "$3"\n'
script(f"{T}/cs/bin/hostapd", hostapd)                      # (-B -P PIDFILE CONF)
os.symlink(NETD, f"{T}/cs/bin/cyberslate-netd")
script(f"{T}/old/bin/hostapd", hostapd)                     # … beside a daemon that knows neither command
script(f"{T}/old/bin/cyberslate-netd",
       f'case "$2" in ap-start|ap-stop) echo "err unknown command" >&2; exit 1 ;; esac\nexec {NETD} "$@"\n')


def hostnet(*args, cs="cs"):
    e = dict(d.env, CYBERSLATE_DIR=f"{T}/{cs}", CYBERSLATE_HOME=f"{T}/home", HOSTNET_RUN=run, HOSTNET_PSK="testpass1",
             PATH=f"{T}/stub:{os.environ['PATH']}", LC_ALL="C")
    r = subprocess.run(["sh", f"{ROOT}/device/hostnet.sh", *args], env=e, capture_output=True, text=True, timeout=90)
    return r.stdout.strip()


def joined(secs=6.0):
    t = time.time() + secs
    while time.time() < t:
        if "radio=1 state=CONNECTED" in d.cmd("status"): return True
        time.sleep(0.1)
    return False


def lives(pid):
    """The process PID is there (asked of ps: this test sends no signal to a number read from a file)"""
    return pid > 1 and subprocess.run(["ps", "-p", str(pid)], capture_output=True).returncode == 0


def netd_said(): return rfile(d.stderr_log)
def node(): return rfile(d.wmt_file)
def hosted(): return rfile(calls).count("hostapd ")


try:
    check("0. the daemon alone: joined, the radio a station", joined() and node() == "1", d.cmd("status"))

    # ---- 1. start and stop: the mode is the daemon's to write ----
    out = hostnet("start", "0", "local")
    check("1a. start: the daemon is asked, and writes A; hostapd starts on a radio that is an access point",
          out.startswith("on CyberSlate-") and out.endswith(" testpass1 10.42.0.1") and node() == "A"
          and "ap-start: the radio is an access point" in netd_said() and "hostapd wmt=A" in rfile(calls)
          and "from here" not in rfile(log), f"{out!r} node={node()!r} {rfile(log)[-300:]}")
    check("1b. … the station paused under it", "radio=0 state=NA" in d.cmd("status") and d.cmd("on") == "err AP mode active", d.cmd("status"))
    check("1c. status: on", hostnet("status") == out + " 0", hostnet("status"))
    out = hostnet("stop")
    said = netd_said()
    check("1d. stop: the daemon writes S, then the station is resumed and joins again",
          out == "off" and "ap-stop: the radio is a station" in said and said.index("ap-stop: the radio") < said.index("ap-resume:")
          and joined() and node() == "1" and "from here" not in rfile(log) and hostnet("status") == "off",
          f"{out!r} node={node()!r} {said[-300:]} {rfile(log)[-300:]}")

    # ---- 2. the daemon's refusal stands ----
    wfile(d.radio_conf, "mode=none\n")   # (the daemon's own radio.conf; the script's is the home's, which has none)
    n = hosted()
    out = hostnet("start", "0", "local")
    check("2. a radio mode at the daemon: ap-start refused, the node never A, nothing hosted",
          out == "fail AP mode refused" and node() != "A" and hosted() == n
          and "ap-start: cyberslate-netd: err held by No emissions" in rfile(log) and "from here" not in rfile(log),
          f"{out!r} node={node()!r} {rfile(log)[-300:]}")
    check("2b. … and the station is left paused by no failed start: Wi-Fi as the mode has it, off, not an access point's",
          d.cmd("on") == "err held by No emissions" and node() == "0" and not os.path.exists(f"{run}/wireless"), d.cmd("on") + " " + node())
    os.unlink(d.radio_conf)
    check("2c. … the mode gone: on when asked, and joined again", d.cmd("on") == "ok on" and joined() and node() == "1", d.cmd("status"))

    # ---- 3. a daemon that does not know the commands: the script writes the node itself ----
    n = netd_said().count("ap-start: the radio")
    out = hostnet("start", "0", "local", cs="old")
    check("3a. start beside a daemon that knows no ap-start: A from the script, the station paused by the daemon",
          out.startswith("on CyberSlate-") and node() == "A" and netd_said().count("ap-start: the radio") == n
          and f"ap-start: no cyberslate-netd answers: A to {d.wmt_file} from here" in rfile(log)
          and "radio=0 state=NA" in d.cmd("status"), f"{out!r} node={node()!r} {rfile(log)[-300:]}")
    out = hostnet("stop", cs="old")
    check("3b. … and its stop: S from the script, the station resumed",
          out == "off" and f"ap-stop: no cyberslate-netd answers: S to {d.wmt_file} from here" in rfile(log)
          and joined() and node() == "1", f"{out!r} node={node()!r} {rfile(log)[-300:]}")

    # ---- 4. no daemon at the stop: the network still comes down ----
    out = hostnet("start", "0", "local")
    up = out.startswith("on CyberSlate-") and node() == "A"
    pid = int(rfile(f"{run}/hostapd.pid") or 0)
    up = up and lives(pid)
    d.p.terminate(); d.p.wait(timeout=3)
    wfile(d.wmt_file, "A\n")             # (the radio as the network left it, whatever the daemon wrote as it ended)
    mark = len(rfile(log))
    out = hostnet("stop")
    gone = not lives(pid)
    check("4. the daemon gone while a network is up: stop writes S itself, and hostapd is ended",
          up and out == "off" and node() == "S" and gone and "ap-stop: no cyberslate-netd answers: S to" in rfile(log)[mark:]
          and hostnet("status") == "off", f"{out!r} node={node()!r} gone={gone} {rfile(log)[mark:][-300:]}")
finally:
    d.close()   # (a hostapd stand-in left by a check that failed ends by itself within its minute)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
