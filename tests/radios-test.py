#!/usr/bin/env python3
"""
tests/radios-test.py — the radios (docs/device-contract.md, "Radios", and the Wi-Fi, Bluetooth row of "The three
states"): cyberslate-host against the real cyberslate-powerd-host and the real cyberslate-netd-host, which runs over a
fake wpa_supplicant and DHCP (tests/netd_fixture.py). Bluetooth's daemon is a stand-in that keeps what the shell asks
of it (tests/mock_daemons.py). Checked: both on awake and in standby, off in a sleep, on again at the wake;
Boondocking by its switch, and nothing turning Wi-Fi on; Wi-Fi off when no network is found for the time (15 minutes
on the slate, 2 s here) and on again back in awake, when asked, and plugged in, where it joins and syncs; a network
marked as a phone's hotspot by its switch, and the Wi-Fi daemon alone, beside a wpa_supplicant it starts itself (the
fake one, as a process), keeping that link busy.

Usage: python3 -I tests/radios-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
sys.argv = [sys.argv[0], HOST]
sys.path.insert(0, os.path.join(ROOT, "tests"))
from drive import Slate
from netd_fixture import MockNetd, check, ok, rfile, wfile

if not os.path.exists(HOST):
    print("no cyberslate-host: not run")
    sys.exit(0)


def slate(app="apps", giveup_ms=900000):
    """The shell on the real power and Wi-Fi daemons (s.d, s.n) and a stand-in for Bluetooth's (s.md); the daemon reads
    the shell's own config/radio.conf; the charger is a file (plug); curl and wget answer nothing: no network is used"""
    n = MockNetd(extra_env={"CYBERSLATE_NETD_GIVEUP_MS": str(giveup_ms), "CYBERSLATE_NETD_REENABLE_MS": "60000"})
    wfile(f"{n.tmp}/batt/status", "Discharging\n"); wfile(f"{n.tmp}/batt/capacity", "80\n")
    for t in ("curl", "wget"):
        wfile(f"{n.tmp}/bin/{t}", "#!/bin/sh\nexit 7\n"); os.chmod(f"{n.tmp}/bin/{t}", 0o755)
    try:
        s = Slate(app, host=HOST, powerd="real", daemons={"bt_state": 1}, evdev=True, wait=0.5,
                  files={"config/startup.conf": "start=apps\n", "cache/today-synced": f"{int(time.time())} ok"},
                  powerd_env={"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000", "CYBERSLATE_POWERD_RTS_GRACE_MS": "60000"},
                  env={"CYBERSLATE_NETD_SOCK": n.sock_path, "CYBERSLATE_BATT": f"{n.tmp}/batt",
                       "PATH": f"{n.tmp}/bin:{os.environ['PATH']}", "CYBERSLATE_SSH_PID": "/nonexistent/no-sshd.pid"})
    except BaseException:
        n.close(); raise
    os.symlink(f"{s.home}/config/radio.conf", n.radio_conf)
    s.n = n
    s.up = s.wait_log("loaded ", 6.0) and s.wait_log("standby: stayed by", 3.0)
    return s


def end(s): s.close(); s.n.close()
def plug(s): wfile(f"{s.n.tmp}/batt/status", "Charging\n")
def bt_asked(s): return [c for c in s.md.btd_cmds if c in ("on", "off")]   # (what the shell asked of Bluetooth's daemon)


def wifi(s):
    """The Wi-Fi daemon's word (radio, state, address) and the radio's own switch, as the daemon wrote it"""
    return s.n.cmd("status").split(" ssid=")[0][3:] + " switch=" + rfile(s.n.wmt_file)


def wifi_is(s, on, secs=5.0):
    want = "radio=1 state=CONNECTED" if on == "joined" else f"radio={on} "
    return s.wait_for(lambda: want in wifi(s) and wifi(s).endswith(f"switch={1 if on else 0}"), secs)


def switch(s, words):
    """A finger on the switch in the row of WORDS: the control to their right (the words are not one)"""
    v = s.seen(); x, y = v.where(words)
    s.tap(*next((hx + hw / 2, hy + hh / 2) for _, hx, hy, hw, hh, _ in v.hots if hy <= y <= hy + hh and hx > x), 0.2)


def ask(s):
    """The owner asks for Wi-Fi: the header's status (the control center), then its Wi-Fi tile's icon: two controls
    with no words (src/toolkit/ui.h's header, src/shell/status.c's HOT_P_WIFI)"""
    s.press_id(9003); s.press_id(1, wait=0.3)


def standby_and_back(s):
    s.power(wait=0); there = s.wait_state("standby") and s.wait_log("standby: the power button", since=True)
    s.power(wait=0); return there and s.wait_state("active")


# ---- 1. Awake and standby: Wi-Fi and Bluetooth on. Sleep: off. ----
s = slate()
try:
    check("1a. awake: Wi-Fi on and joined, Bluetooth on", s.up and wifi_is(s, "joined") and s.md.bt_state == 1 and not bt_asked(s), wifi(s))
    s.mark(); s.power(wait=0)
    check("1b. standby: Wi-Fi and Bluetooth on",
          s.wait_state("standby") and s.wait_log("standby: the power button", since=True) and not wifi_is(s, 0, 0.8)
          and wifi_is(s, "joined") and s.md.bt_state == 1 and not bt_asked(s), wifi(s) + str(bt_asked(s)))
    s.d.send_key(1); time.sleep(0.6); s.d.send_key(0)   # (held: awake, the power pop-up)
    s.wait_log("open power_opts", since=True)
    s.mark(); s.press("Sleep", wait=0.2)
    check("1c. sleep: Wi-Fi and Bluetooth off",
          s.wait_log("power 1: sleeping", 5.0, since=True) and wifi_is(s, 0) and s.wait_for(lambda: s.md.bt_state == 0)
          and "state=active" not in s.d.cmd("status"), wifi(s) + str(bt_asked(s)) + s.d.cmd("status") + s.since()[-300:])
    e = len(s.n.events); s.mark(); plug(s)
    check("1c2. … and plugged in while it sleeps: Wi-Fi stays off",
          s.wait_log("charger: plugged in", 12.0, since=True) and not s.n.wait_event("radio 1", 2.5, e) and wifi_is(s, 0), wifi(s) + s.since()[-300:])
    s.mark(); s.power(wait=0)
    check("1d. awake again: Wi-Fi on and joined, Bluetooth on",
          s.wait_log("power 0: awake", 4.0, since=True) and s.wait_state("active") and wifi_is(s, "joined")
          and s.wait_for(lambda: s.md.bt_state == 1), wifi(s) + str(bt_asked(s)) + s.since()[-300:])
finally:
    end(s)

# ---- 2. Boondocking: Wi-Fi stays off and nothing turns it on ----
s = slate("bluetooth")
try:
    s.mark(); switch(s, "Boondocking")
    check("2a. Boondocking, by its switch: Wi-Fi off, Bluetooth as it was",
          s.up and wifi_is(s, 0) and "mode=boondocking" in rfile(f"{s.home}/config/radio.conf") and not bt_asked(s),
          wifi(s) + str(bt_asked(s)) + s.since()[-300:])
    asked = [s.n.cmd(c) for c in ("on", "join 0", "ensure", "reconnect")]
    check("2b. … asked of the daemon, as anything that wants Wi-Fi asks: refused",
          all(a == "err held by Boondocking" for a in asked) and wifi_is(s, 0), str(asked))
    s.mark(); plug(s)
    plugged = s.wait_log("charger: plugged in; Wi-Fi is held off (Boondocking)", 12.0, since=True)
    back = standby_and_back(s)
    ask(s)
    check("2c. … plugged in, back in awake, asked by the owner: still off", plugged and back and not wifi_is(s, 1, 0.8) and wifi_is(s, 0),
          wifi(s) + s.since()[-400:])
finally:
    end(s)

# ---- 3. no network found for the time: Wi-Fi off, until the slate comes back to awake, is asked, or is plugged in ----
s = slate(giveup_ms=2000)
try:
    n = s.n
    def gives_up():
        e = len(n.events)
        return bool(n.wait_event("gaveup", 8.0, e)) and wifi_is(s, 0)

    def comes_on(e, joined=False): return bool(n.wait_event("radio 1", 5.0, e)) and (not joined or bool(n.wait_event("state CONNECTED", 5.0, e)))

    n.wpa.auto_connect = False   # (no saved network in range)
    s.mark(); n.cmd("disconnect")
    check("3a. no network found for the time: Wi-Fi off, the shell told",
          s.up and gives_up() and s.wait_log("wifi: no network found in 15 minutes: off", since=True), wifi(s) + s.since()[-300:])
    e = len(n.events); s.mark()
    check("3b. … until the slate comes back to awake", standby_and_back(s) and comes_on(e) and s.wait_log("wifi: looking again (back to awake)", since=True),
          wifi(s) + s.since()[-300:])
    off = gives_up()
    e = len(n.events); s.mark(); ask(s)
    check("3c. … until it is asked (the control center's Wi-Fi)", off and comes_on(e), wifi(s) + s.since()[-300:])
    off = gives_up()
    n.wpa.auto_connect = True   # (a saved network in range again)
    e = len(n.events); s.mark(); plug(s)
    check("3d. … until the slate is plugged in: Wi-Fi comes on to join and sync",
          off and s.wait_log("charger: plugged in: Wi-Fi on while it charges, a sync", 12.0, since=True) and comes_on(e, joined=True)
          and wifi_is(s, "joined") and s.wait_log("sync: starting (the core)", since=True), wifi(s) + s.since()[-400:])
    e = len(n.events); s.mark(); n.cmd("off")   # (off, and not by a give-up the shell heard, a mode or the owner's switch)
    off = wifi_is(s, 0)
    check("3e. Wi-Fi that is off for any other reason comes on too, back in awake: nothing but a mode or the owner holds it off",
          off and standby_and_back(s) and comes_on(e, joined=True) and wifi_is(s, "joined"), wifi(s) + s.since()[-300:])
finally:
    end(s)

# ---- 4. a saved network marked as a phone's hotspot: the slate keeps the link busy ----


def kept_busy(marks):
    """The daemon beside a wpa_supplicant of its own, with MARKS as config/wifi-hotspots: (it joined HomeFiber, it sent
    its datagram to the gateway, which the stand-in route makes 127.0.0.1)"""
    n = MockNetd(wpa_process=True, hotspots=marks)
    try:
        joined = Slate.wait_for(None, lambda: "state=CONNECTED" in n.cmd("status"), 8.0)
        n.cmd("status"); n.cmd("status")   # (answered twice: its loop has turned since it joined, the datagram's place in it passed)
        said = lambda: "hotspot keepalive active (HomeFiber, gw 127.0.0.1)" in rfile(n.stderr_log)
        return joined, Slate.wait_for(None, said, 3.0 if "\t1" in marks else 0)
    finally:
        n.close()


s = slate("wifi")
try:
    s.press("›"); s.mark(); switch(s, "A phone's hotspot")   # (the first saved network's page: HomeFiber's)
    marked = s.wait_log("wifi: HomeFiber is marked as a phone's hotspot", since=True)
    marks = rfile(f"{s.home}/config/wifi-hotspots")
    check("4a. a saved network can be marked as a phone's hotspot", s.up and marked and marks == "HomeFiber\t1", repr(marks) + s.since()[-300:])
finally:
    end(s)
busy, idle = kept_busy(marks + "\n"), kept_busy("HomeFiber\t0\n")
check("4b. … the slate then keeps the link busy (the daemon's datagram to the gateway); a network not marked gets none",
      busy == (True, True) and idle == (True, False), f"marked: {busy}, not marked: {idle} (joined, datagram sent)")

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
