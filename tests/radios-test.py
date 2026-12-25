#!/usr/bin/env python3
"""
tests/radios-test.py — the radios (docs/device-contract.md, "Radios", and the Wi-Fi, Bluetooth row of "The three
states"): cyberslate-host against the real cyberslate-powerd-host and the real cyberslate-netd-host, which runs over a
fake wpa_supplicant and DHCP (tests/netd_fixture.py). Bluetooth's daemon is a stand-in that keeps what the shell asks
of it (tests/mock_daemons.py), but in 1 and 11, where it is the real cyberslate-btd-host over btd-test.py's stand-in
controller. Checked: both on awake and in standby, off in a sleep, on again at the wake;
Boondocking by its switch, and nothing turning Wi-Fi on; Wi-Fi off when no network is found for the time (15 minutes
on the slate, 2 s here) and on again back in awake, when asked, and plugged in, where it joins and syncs (the charger
as the power daemon reads it: its word is the shell's, the gauge saying Discharging throughout; a shell started on the
charger finds it so by the daemon's status, and begins nothing for it); a network marked as a phone's hotspot by its
switch, and the Wi-Fi daemon alone, beside a wpa_supplicant it starts itself (the fake one, as a process), keeping
that link busy; in Boondocking Bluetooth still switched by the control center, and
no sync of the sleep screen's; No emissions by its switch, Wi-Fi and Bluetooth off whatever asks, until it is switched
off; a tap on the network Settings › Wi-Fi is joined to joining it again; Wi-Fi switched off by the owner (the control
center) kept off until the owner switches it on, Bluetooth as it was; the shell asking the daemon to look again while
Wi-Fi is on with no network joined, three times and no more; in a home where no app has run, the apps whose app.json
says "online" syncing when Wi-Fi has its address, and those that say "core" in the core sync.
Across a sleep each daemon switches its own radio, by the power daemon's word: 10 is the Wi-Fi daemon with no shell at
all (btd-test.py has Bluetooth's), 11 the sleep face's fetch, which has Wi-Fi for as long as it takes.

Usage: python3 -I tests/radios-test.py [BUILD_DIR/cyberslate-host]
"""
import importlib.util, json, os, re, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
sys.argv = [sys.argv[0], HOST]
sys.path.insert(0, os.path.join(ROOT, "tests"))
from drive import Slate
from netd_fixture import MockNetd, check, ok, rfile, wfile
from powerd_fixture import Powerd

if not os.path.exists(HOST):
    print("no cyberslate-host: not run")
    sys.exit(0)


class Btd:
    """cyberslate-btd-host itself over btd-test.py's stand-in controller, in the folder TMP, hearing the power daemon at POWERD"""
    def __init__(self, tmp, powerd):
        spec = importlib.util.spec_from_file_location("btd_test", f"{ROOT}/tests/btd-test.py")
        self.t = importlib.util.module_from_spec(spec); spec.loader.exec_module(self.t)
        self.hci, self.sock, self.log = self.t.MockHciController(f"{tmp}/hci.sock"), f"{tmp}/btd.sock", f"{tmp}/btd.log"
        self.p = subprocess.Popen([self.t.BTD, "--sock", self.sock, "--pcm", f"{tmp}/a2dp.pcm", "--db", f"{tmp}/btstack.tlv", "--state", f"{tmp}/bt.conf",
                                   "--dev", f"{tmp}/hci.sock", "--unix-hci", "--radio-conf", f"{tmp}/radio.conf", "--log", self.log],
                                  env=dict(os.environ, CYBERSLATE_POWERD_SOCK=powerd, CYBERSLATE_RUN_DIR=tmp), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.t.wait_for(self.status)

    def status(self): return self.t.btd_cmd(self.sock, "status")
    def close(self): self.t.stop_btd(self.p); self.hci.close()


def slate(app="apps", giveup_ms=900000, env=None, powerd_env=None, btd=False):
    """The shell on the real power and Wi-Fi daemons (s.d, s.n) and a stand-in for Bluetooth's (s.md); the daemon reads
    the shell's own config/radio.conf; the charger is the power daemon's file (plug), and the gauge the shell could read
    by itself says Discharging throughout; curl and wget answer nothing: no network is used.
    ENV, POWERD_ENV: more of the shell's environment, of the power daemon's. BTD: Bluetooth's real daemon too (s.b)"""
    n = MockNetd(extra_env={"CYBERSLATE_NETD_GIVEUP_MS": str(giveup_ms), "CYBERSLATE_NETD_REENABLE_MS": "60000"})
    wfile(f"{n.tmp}/batt/status", "Discharging\n"); wfile(f"{n.tmp}/batt/capacity", "80\n")
    for t in ("curl", "wget"):
        wfile(f"{n.tmp}/bin/{t}", "#!/bin/sh\nexit 7\n"); os.chmod(f"{n.tmp}/bin/{t}", 0o755)
    b = None
    try:
        b = Btd(n.tmp, n.powerd_sock) if btd else None
        s = Slate(app, host=HOST, powerd="real", daemons={"bt_state": 1}, evdev=True, wait=0.5,
                  files={"config/startup.conf": "start=apps\n", "cache/today-synced": f"{int(time.time())} ok"},
                  powerd_env={"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000", "CYBERSLATE_POWERD_RTS_GRACE_MS": "60000", **(powerd_env or {})},
                  env={"CYBERSLATE_NETD_SOCK": n.sock_path, "CYBERSLATE_BATT": f"{n.tmp}/batt",
                       "PATH": f"{n.tmp}/bin:{os.environ['PATH']}", "CYBERSLATE_SSH_PID": "/nonexistent/no-sshd.pid",
                       **({"CYBERSLATE_BTD_SOCK": b.sock} if b else {}), **(env or {})})
    except BaseException:
        if b: b.close()
        n.close(); raise
    os.symlink(f"{s.home}/config/radio.conf", n.radio_conf)
    os.symlink(s.d.sock_path, n.powerd_sock)
    s.n, s.b = n, b
    s.up = s.wait_log("loaded ", 6.0) and s.wait_log("standby: stayed by", 3.0)
    return s


def end(s):
    s.close()
    if s.b: s.b.close()
    s.n.close()


def hears(log): return Slate.wait_for(None, lambda: "hearing the power daemon" in rfile(log), 5.0)
def plug(s, on=1): wfile(s.d.ac_file, f"{on}\n")   # (the charger, where the power daemon reads it)
def bt_asked(s): return [c for c in s.md.btd_cmds if c in ("on", "off")]   # (what the shell asked of Bluetooth's daemon)


def wifi(s):
    """The Wi-Fi daemon's word (radio, state, address) and the radio's own switch, as the daemon wrote it"""
    return s.n.cmd("status").split(" ssid=")[0][3:] + " switch=" + rfile(s.n.wmt_file)


def bt_is(s, on, secs=6.0): return s.wait_for(lambda: f"radio={on} state={'ON' if on else 'OFF'} " in s.b.status(), secs)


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


def bluetooth(s):
    """… and for Bluetooth, the control center open: its Bluetooth tile's icon (HOT_P_BT)"""
    s.press_id(2, wait=0.3)


def standby_and_back(s):
    s.power(wait=0); there = s.wait_state("standby") and s.wait_log("standby: the power button", since=True)
    s.power(wait=0); return there and s.wait_state("active")


# ---- 1. Awake and standby: Wi-Fi and Bluetooth on. Sleep: off. ----
s = slate(btd=True)
try:
    check("1a. awake: Wi-Fi on and joined, Bluetooth on, and both their daemons hear the power daemon",
          s.up and wifi_is(s, "joined") and bt_is(s, 1) and hears(s.n.stderr_log) and hears(s.b.log), wifi(s) + s.b.status() + rfile(s.b.log)[-300:])
    s.mark(); s.press_id(9003); s.press("Sync", wait=0.3)
    check("1a2. the control center's Sync: a sync of everything, the owner's", s.wait_log("sync: starting (the owner's: everything)", 4.0, since=True),
          s.since()[-300:])
    s.mark(); s.power(wait=0)
    check("1b. standby: Wi-Fi and Bluetooth on",
          s.wait_state("standby") and s.wait_log("standby: the power button", since=True) and not wifi_is(s, 0, 0.8)
          and wifi_is(s, "joined") and bt_is(s, 1) and "radio off" not in rfile(s.n.stderr_log) + rfile(s.b.log), wifi(s) + s.b.status())
    s.d.send_key(1); time.sleep(0.6); s.d.send_key(0)   # (held: awake, the power pop-up)
    s.wait_log("open power_opts", since=True)
    s.mark(); s.press("Sleep", wait=0.2)
    check("1c. sleep: Wi-Fi and Bluetooth off, each by its own daemon: the shell asks neither",
          s.wait_log("power 1: sleeping", 5.0, since=True) and wifi_is(s, 0) and bt_is(s, 0)
          and "state=active" not in s.d.cmd("status") and "radio off (asleep)" in rfile(s.n.stderr_log) and "radio off (cmd)" not in rfile(s.n.stderr_log)
          and "asleep: the radio off until the wake" in rfile(s.b.log), wifi(s) + s.b.status() + s.d.cmd("status") + s.since()[-300:])
    e = len(s.n.events); s.mark(); plug(s)
    check("1c2. … and plugged in while it sleeps: nothing comes on, the join and the sync wait for the wake",
          s.wait_log("charger: plugged in while it sleeps", 12.0, since=True) and not s.n.wait_event("radio 1", 2.5, e) and wifi_is(s, 0)
          and "sync: starting" not in s.since(), wifi(s) + s.since()[-300:])
    s.mark(); s.power(wait=0)
    check("1d. awake again: Wi-Fi on and joined, Bluetooth on, and what the charger asks for is begun",
          s.wait_log("power 0: awake", 4.0, since=True) and s.wait_state("active") and wifi_is(s, "joined")
          and bt_is(s, 1) and s.wait_log("charger: plugged in: Wi-Fi on while it charges, a sync", 8.0, since=True),
          wifi(s) + s.b.status() + s.since()[-300:])
    check("1d2. … on the power daemon's word alone: the gauge the shell could read says Discharging (80%), powerd says 85%",
          "hold: charger on (plugged in at 85%)" in s.logtext() and rfile(f"{s.n.tmp}/batt/status") == "Discharging", s.logtext()[-300:])
    s.mark(); plug(s, 0)
    check("1e. pulled out: the daemon says so, and the hold ends", s.wait_log("hold: charger off (unplugged at 85%", 8.0, since=True), s.since()[-300:])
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
    s.press_id(9003); bluetooth(s)
    off = s.wait_for(lambda: s.md.bt_state == 0) and s.wait_for(lambda: not s.sees("Turning"), 6.0)   # (the tile says "Off": the shell knows)
    bluetooth(s)
    check("2d. … Bluetooth is left to its own switch: the control center's turns it off, and on again",
          off and s.wait_for(lambda: s.md.bt_state == 1) and bt_asked(s) == ["off", "on"] and wifi_is(s, 0), wifi(s) + str(bt_asked(s)) + s.since()[-300:])
    s.mark(); refused = rfile(s.n.stderr_log).count("radio on refused")
    try: ran = subprocess.run([HOST, "sleep-sync", "--force"], env=s.env, capture_output=True, timeout=20).returncode
    except subprocess.TimeoutExpired: ran = "still running after 20 s"
    check("2e. … the sleep screen's sync (`cyberslate sleep-sync --force`): none, and the daemon is not asked for Wi-Fi",
          ran == 0 and s.wait_log("sleep-sync: none: Boondocking holds Wi-Fi off", since=True)
          and rfile(s.n.stderr_log).count("radio on refused") == refused and wifi_is(s, 0), f"exit: {ran} " + wifi(s) + s.since()[-300:])
    s.mark()
    if not s.sees("Sync"): s.press_id(9003)   # (the control center, if the last check left it shut)
    s.press("Sync", wait=0.3)
    check("2f. … the control center's Sync: none, and it is said why", s.wait_log("sync: not started: Boondocking holds Wi-Fi off", 4.0, since=True)
          and "sync: starting" not in s.since() and wifi_is(s, 0), wifi(s) + s.since()[-300:])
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

# ---- 5. No emissions: Wi-Fi and Bluetooth off, and nothing turns either on ----
s = slate("bluetooth")
try:
    mode = lambda: rfile(f"{s.home}/config/radio.conf")
    s.mark(); switch(s, "No emissions")
    check("5a. No emissions, by its switch: Wi-Fi off, Bluetooth off",
          s.up and wifi_is(s, 0) and s.wait_for(lambda: s.md.bt_state == 0) and bt_asked(s) == ["off"] and "mode=no-emissions" in mode(),
          wifi(s) + str(bt_asked(s)) + mode() + s.since()[-300:])
    asked = [s.n.cmd(c) for c in ("on", "join 0", "ensure", "reconnect")]
    s.mark(); plug(s)
    plugged = s.wait_log("charger: plugged in; Wi-Fi is held off (No emissions)", 12.0, since=True)
    check("5b. … Wi-Fi asked of the daemon, plugged in, back in awake: still off",
          all(a == "err held by No emissions" for a in asked) and plugged and standby_and_back(s) and not wifi_is(s, 1, 0.8) and wifi_is(s, 0),
          str(asked) + wifi(s) + s.since()[-400:])
    s.back(); away = s.seen().screen   # (Apps in front, not Settings › Bluetooth)
    s.mark(); s.press_id(9003); bluetooth(s)
    opened = s.wait_log("open bluetooth", since=True) and s.wait_for(lambda: s.seen().screen == "bluetooth")
    s.back(); away += " " + s.seen().screen
    s.mark(); ask(s)
    check("5c. … asked by the owner, the control center's Bluetooth and its Wi-Fi: nothing on, and each opens Settings › Bluetooth, where the mode is",
          away == "apps apps" and opened and s.wait_log("open bluetooth", since=True) and s.wait_for(lambda: s.seen().screen == "bluetooth")
          and bt_asked(s) == ["off"] and s.md.bt_state == 0 and not wifi_is(s, 1, 0.8) and wifi_is(s, 0),
          f"from: {away}, now: {s.seen().screen} " + wifi(s) + str(bt_asked(s)) + s.since()[-300:])
    s.mark(); switch(s, "No emissions")
    off = s.wait_log("radio: No emissions off (Settings › Bluetooth)", since=True) and "no-emissions" not in mode()
    check("5d. its switch again: the mode is off, and Wi-Fi and Bluetooth come on by themselves (awake, both are on)",
          off and wifi_is(s, "joined") and s.wait_for(lambda: s.md.bt_state == 1) and bt_asked(s) == ["off", "on"], wifi(s) + str(bt_asked(s)) + mode() + s.since()[-400:])
finally:
    end(s)

# ---- 6. the owner's own switch: a network joined again; Wi-Fi off is kept off until the owner turns it on ----
s = slate("wifi")
try:
    n = s.n
    held = lambda h: s.wait_for(lambda: f"hold={h}" in rfile(f"{s.home}/config/wifi.conf"))
    c, e = len(n.wpa.commands), len(n.events); s.mark(); s.press("tap to reconnect", wait=0.2)   # (the row of the network it is joined to)
    said = s.wait_log("wifi: reconnect HomeFiber (netid 0)", since=True)
    again = bool(n.wait_event("state CONNECTED", 6.0, e)); told = n.wpa.commands[c:]
    check("6a. Settings › Wi-Fi, a tap on the network it is joined to: left and joined again (the daemon's reconnect), the radio never off",
          s.up and said and again and "DISCONNECT" in told and "SELECT_NETWORK 0" in told and not [v for v in n.events[e:] if v.startswith("radio ")]
          and wifi_is(s, "joined"), wifi(s) + str(n.events[e:]) + s.since()[-300:])
    s.mark(); ask(s)   # (Wi-Fi is on: its tile switches it off)
    check("6b. the control center's Wi-Fi, tapped while it is on: off, and kept (config/wifi.conf hold=1); Bluetooth as it was",
          wifi_is(s, 0) and held(1) and s.md.bt_state == 1 and not bt_asked(s), wifi(s) + str(bt_asked(s)) + s.since()[-300:])
    e = len(n.events); s.mark(); plug(s)
    plugged = s.wait_log("charger: plugged in; Wi-Fi is held off (the user): no sync", 12.0, since=True)
    check("6c. … kept off by what brings Wi-Fi back: plugged in, back in awake",
          plugged and standby_and_back(s) and not n.wait_event("radio 1", 1.5, e) and wifi_is(s, 0) and held(1) and "sync: starting" not in s.since(),
          wifi(s) + str(n.events[e:]) + s.since()[-400:])
    s.mark(); e = len(n.events)
    try: ran = subprocess.run([HOST, "sleep-sync", "--force"], env=s.env, capture_output=True, timeout=20).returncode
    except subprocess.TimeoutExpired: ran = "still running after 20 s"
    check("6c2. … by the sleep face's fetch: none", ran == 0 and s.wait_log("sleep-sync: none: the user holds Wi-Fi off", since=True)
          and not n.wait_event("radio 1", 0.5, e) and wifi_is(s, 0), f"exit: {ran} " + wifi(s) + s.since()[-300:])
    e = len(n.events); s.mark(); s.d.cmd("sleep")
    slept = s.wait_log("power 1: sleeping", 6.0, since=True) and s.wait_state("readyToSuspend")
    s.power(wait=0)
    check("6c3. … and through a sleep: off at the wake as it was before it",
          slept and s.wait_log("power 0: awake", 4.0, since=True) and s.wait_state("active") and not n.wait_event("radio 1", 2.0, e) and wifi_is(s, 0) and held(1),
          wifi(s) + str(n.events[e:]) + s.since()[-400:])
    s.mark(); ask(s)
    check("6d. … until the owner turns it on: on and joined, no longer kept (hold=0)", wifi_is(s, "joined") and held(0), wifi(s) + s.since()[-300:])
finally:
    end(s)

# ---- 7. Wi-Fi on and no network joined: the shell asks the daemon to look again (`ensure`), three times and no more ----
s = slate(env={"CYBERSLATE_WIFI_SCALE": "0.01"})   # (the waits before each ask, 4 s, 20 s and a minute: a hundredth of them)
try:
    n = s.n
    asks = lambda: s.logtext().count("wifi: ensure (")   # (all of them since the shell started: three is the lot)
    n.wpa.auto_connect = False   # (no saved network in range)
    c = len(n.wpa.commands); s.mark(); n.cmd("disconnect")
    three = s.wait_for(lambda: asks() >= 3, 15.0)
    check("7a. the network gone, Wi-Fi on: the shell asks the daemon to look again, which tells wpa_supplicant; three times and no more",
          s.up and three and not s.wait_for(lambda: asks() > 3, 3.0) and "wifi: ensure (reconnect; cm=READY)" in s.since()
          and n.wpa.commands[c:].count("RECONNECT") == s.since().count("wifi: ensure (") and wifi_is(s, 1), wifi(s) + s.since()[-400:])
    n.cmd("off"); off = wifi_is(s, 0)
    n.wpa.wpa_state = "SCANNING"   # (wpa_supplicant looking and not finding: the daemon's PENDING, for as long as it lasts)
    s.mark(); ask(s)
    check("7b. … and asked again when Wi-Fi comes on and only goes on looking (PENDING)",
          off and s.wait_log("wifi: ensure (stalled", 10.0, since=True) and s.wait_for(lambda: "state=PENDING" in wifi(s)), wifi(s) + s.since()[-400:])
finally:
    end(s)

# ---- 8. a home where no app has run: an app's sync is its manifest's to say, not a first run's ----
def says(key):
    """The apps whose app.json says KEY"""
    out = set()
    for root in ("pyapps", "vibe"):
        for id in os.listdir(f"{ROOT}/{root}"):
            try: out |= {id} if json.load(open(f"{ROOT}/{root}/{id}/app.json")).get(key) else set()
            except (OSError, ValueError): pass
    return out


ONLINE, CORE = says("online"), says("core")
s = slate(env={"CYBERSLATE_FAKE_IP": "192.168.5.77"})   # (the Mac has no wlan0: the address the join gave, said for it)
try:
    asked = lambda text: set(re.findall(r"pyapp (\S+): its sync, asked for \(no screen\)", text))
    kept = lambda ids: [i for i in ids if os.path.exists(f"{s.home}/pyapps/{i}.caps")]   # (what a run leaves: what the app said it offers)
    never = not os.path.isdir(f"{ROOT}/tools/shots-seed/pyapps")   # (the home's seed: nothing has run in it)
    check("8a. Wi-Fi has its address: the apps that say online sync, though none has run here, and no other",
          s.up and never and "journal" in ONLINE and s.wait_for(lambda: asked(s.logtext()) >= ONLINE, 15.0) and asked(s.logtext()) == ONLINE,
          f"online: {sorted(ONLINE)}, asked: {sorted(asked(s.logtext()))} " + s.logtext()[-300:])
    unrun = not kept(CORE - ONLINE)
    s.mark(); plug(s)
    check("8b. plugged in, the core sync: the apps that say core sync, though one has never run here, and none that says neither",
          unrun and CORE - ONLINE and s.wait_log("sync: starting (the core)", 12.0, since=True)
          and s.wait_for(lambda: asked(s.since()) >= CORE, 15.0) and asked(s.since()) <= CORE | ONLINE and s.wait_log("sync: the apps' own", 30.0, since=True),
          f"core: {sorted(CORE)}, asked: {sorted(asked(s.since()))}, had run: {kept(CORE - ONLINE)} " + s.since()[-300:])
finally:
    end(s)

# ---- 9. A shell that starts on the charger: the power daemon's status says so, and that is no plugging in ----
ac = tempfile.mkdtemp(prefix="radios-ac-") + "/ac_online"
wfile(ac, "1\n")
s = slate(powerd_env={"CYBERSLATE_POWERD_AC_ONLINE": ac})
try:
    check("9. started on the charger: the hold is found on by the daemon's status, and no join or sync is begun for it",
          s.up and "chg=1 " in s.d.cmd("status") and s.wait_log("hold: charger on (plugged in at 85%; already as the app starts)", 6.0)
          and not s.wait_log("charger: plugged in", 3.0), s.logtext()[-400:])
finally:
    end(s); os.unlink(ac); os.rmdir(os.path.dirname(ac))

# ---- 10. no shell: the Wi-Fi daemon hears the power daemon itself, and switches its radio across a sleep ----
class Pair:
    """The two daemons and nothing else: SUSPEND_MS from a sleep to the suspend's countdown, GRACE_MS of that"""
    def __init__(self, suspend_ms=300, grace_ms=60000):
        self.n = MockNetd()
        self.d = Powerd(extra_env={"CYBERSLATE_POWERD_SUSPEND_DELAY_MS": str(suspend_ms), "CYBERSLATE_POWERD_RTS_GRACE_MS": str(grace_ms)})
        os.symlink(self.d.sock_path, self.n.powerd_sock)
        self.up = hears(self.n.stderr_log) and self.is_("joined")

    def wait_for(self, f, secs=5.0): return Slate.wait_for(None, f, secs)
    def is_(self, on, secs=5.0): return wifi_is(self, on, secs)
    def log(self): return rfile(self.n.stderr_log)
    def said(self): return f"{wifi(self)} {self.d.cmd('state')} {self.log()[-500:]}"

    def sleep(self):
        """Asleep as far as the countdown"""
        e = len(self.d.events); self.d.cmd("sleep"); return bool(self.d.wait_event("readyToSuspend", 5.0, e))

    def close(self): self.d.close(); self.n.close()


p = Pair()
try:
    n, d = p.n, p.d
    check("10a. at the suspend's countdown: off, by the daemon alone", p.up and p.sleep() and p.is_(0) and "radio off (asleep)" in p.log(), p.said())
    d.cmd("wake")
    check("10b. at the wake: on, and joined again", p.is_("joined") and "radio on (the wake)" in p.log(), p.said())
    more = all(p.sleep() and p.is_(0) and d.cmd("wake") == "ok awake" and p.is_("joined") for _ in range(3))
    check("10c. … and at every sleep after it", more, p.said())
    off = p.log().count("radio off (asleep)")
    slept = p.sleep(); d.cmd("wake")   # (the wake right behind the countdown: the daemon may still be switching)
    check("10d. … and where the wake comes right behind the countdown", slept and p.wait_for(lambda: p.log().count("radio off (asleep)") == off + 1) and p.is_("joined"), p.said())

    n.cmd("off"); n.drain_events(); e = len(n.events)
    slept = p.is_(0) and p.sleep() and p.wait_for(lambda: "asleep: the radio was off" in p.log())
    d.cmd("wake")
    check("10e. a radio that was off before the sleep stays off at the wake", slept and not n.wait_event("radio 1", 1.5, e) and p.is_(0), p.said())

    n.cmd("on"); on = p.is_("joined")
    slept = p.sleep() and p.is_(0); n.drain_events()
    wfile(n.radio_conf, "mode=boondocking\n"); e = len(n.events); d.cmd("wake")
    check("10f. a mode set in the sleep: not put back", on and slept and p.wait_for(lambda: "radio on refused (the wake): held by Boondocking" in p.log())
          and not n.wait_event("radio 1", 1.0, e) and p.is_(0), p.said())
    os.unlink(n.radio_conf); n.cmd("on"); on = p.is_("joined")

    heard = p.log().count("hearing the power daemon"); d.restart()
    again = p.wait_for(lambda: p.log().count("hearing the power daemon") == heard + 1)
    check("10g. the power daemon started again is heard again: off at its sleep, on at its wake",
          on and again and p.sleep() and p.is_(0) and d.cmd("wake") == "ok awake" and p.is_("joined"), p.said())
    slept = p.sleep() and p.is_(0); d.restart()   # (awake as it starts, and it has no wake to say)
    check("10h. … started again in the middle of a sleep: the radio is put back", slept and p.is_("joined"), p.said())
    slept = p.wait_for(lambda: p.log().count("hearing the power daemon") == heard + 2) and p.sleep() and p.is_(0)
    d.p.kill(); d.p.wait()
    check("10i. … gone in the middle of a sleep and not back: the radio is put back all the same", slept and p.is_("joined"), wifi(p) + p.log()[-500:])
finally:
    p.close()

p = Pair(suspend_ms=1500)
try:
    p.n.drain_events(); e, f = len(p.n.events), len(p.d.events)
    p.d.cmd("sleep"); asleep = bool(p.d.wait_event("sleep", 2.0, f)); time.sleep(0.5); p.d.cmd("wake")
    check("10j. a sleep woken before the countdown never switches it",
          p.up and asleep and not p.n.wait_event("radio", 2.5, e) and not p.n.wait_event("state", 0.1, e) and p.is_("joined")
          and not p.d.wait_event("readyToSuspend", 0.1, f), p.said() + str(p.n.events[e:]))
finally:
    p.close()

for was in (1, 0):   # (the RTC's wake: the stand-in kernel's suspend is over at once, and is begun again until the alarm is due)
    p = Pair(suspend_ms=600, grace_ms=900)
    try:
        n, d = p.n, p.d
        if not was: n.cmd("off"); p.is_(0)
        e = len(d.events); slept = p.sleep(); d.cmd("rtc +3")
        off = p.is_(0, 0.7)
        rtc = bool(d.wait_event("rtc_wake", 5.0, e)); d.cmd("hold sleep-sync"); n.cmd("on")
        fetch = p.is_("joined") and "holds=1" in d.cmd("status")
        time.sleep(1.0); kept = p.is_("joined")   # (longer than the next countdown would take to come)
        d.drain_events(); e = len(d.events); d.cmd("unhold sleep-sync")
        check(f"10k. the RTC's wake, Wi-Fi {'on' if was else 'off'} before the sleep: on for the fetch, and off again at the countdown after it",
              p.up and slept and off and rtc and fetch and kept and bool(d.wait_event("readyToSuspend", 4.0, e)) and p.is_(0), p.said())
        n.drain_events(); e = len(n.events); d.cmd("wake")
        check("10l. … and at the wake " + ("on" if was else "off, as before the sleep"),
              p.is_("joined") if was else not n.wait_event("radio 1", 1.5, e) and p.is_(0), p.said())
    finally:
        p.close()

n = MockNetd()
try:
    log = lambda: rfile(n.stderr_log)
    on = Slate.wait_for(None, lambda: "state=CONNECTED" in n.cmd("status"), 5.0); time.sleep(2.5)
    check("10m. with no power daemon there: said once, and nothing switched",
          on and log().count("no power daemon to hear") == 1 and "radio off" not in log() and "state=CONNECTED" in n.cmd("status"), log()[-400:])
finally:
    n.close()

# ---- 11. the sleep face's fetch, at the RTC's wake: it has Wi-Fi, which is off again after it, and on at the wake ----
s = slate(btd=True, env={"CYBERSLATE_SLEEP_TEST_WAKE": "3"},
          powerd_env={"CYBERSLATE_POWERD_RTS_GRACE_MS": "900", "CYBERSLATE_POWERD_SUSPEND_DELAY_MS": "800"})
try:
    n = s.n
    joined = s.up and wifi_is(s, "joined") and bt_is(s, 1) and hears(n.stderr_log) and hears(s.b.log)
    n.drain_events(); e = len(n.events); s.mark(); s.d.cmd("sleep")
    def radio():
        n.drain_events(); return [v for v in n.events[e:] if v.startswith("radio ")]
    fetched = s.wait_log("sleep: sync: Wi-Fi connected", 20.0, since=True) and s.wait_log("the sleep face's fetch finished", 20.0, since=True)
    again = s.wait_for(lambda: len(radio()) >= 3, 8.0)
    check("11a. asleep, the RTC's wake: off, on for the fetch, off again after it; Bluetooth off throughout",
          joined and fetched and again and radio()[:3] == ["radio 0", "radio 1", "radio 0"] and rfile(s.b.log).count("btd: radio on") == 1 and bt_is(s, 0, 0.5),
          str(radio()) + rfile(s.b.log)[-300:] + s.since()[-600:])
    s.power(wait=0)
    check("11b. … and the power button: both on again", s.wait_log("power 0: awake", 6.0, since=True) and s.wait_state("active") and wifi_is(s, "joined", 8.0) and bt_is(s, 1),
          wifi(s) + s.b.status() + s.since()[-400:])
    time.sleep(2.0)
    check("11c. … and they stay so: no fetch of the sleep's switches Wi-Fi off after the wake", wifi_is(s, "joined", 0.5) and bt_is(s, 1, 0.5), wifi(s) + s.since()[-400:])
    n.wpa.auto_connect = False   # (the fetch waits for its network)
    n.drain_events(); e = len(n.events); s.mark(); s.d.cmd("sleep")
    fetching = s.wait_log("sleep: rtc_wake: the sleep face's fetch", 20.0, since=True) and s.wait_for(lambda: radio() == ["radio 0", "radio 1"], 8.0)
    s.power(wait=0); woke = s.wait_log("power 0: awake", 6.0, since=True)
    n.wpa.auto_connect = True; n.cmd("ensure")
    done = s.wait_log("sleep: sync: Wi-Fi connected", 20.0, since=True)
    time.sleep(1.5)
    check("11d. … woken in the middle of the fetch: Wi-Fi is on when the fetch has ended", fetching and woke and done and wifi_is(s, "joined") and radio()[-1] == "radio 1",
          wifi(s) + str(radio()) + s.since()[-500:])
finally:
    end(s)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
