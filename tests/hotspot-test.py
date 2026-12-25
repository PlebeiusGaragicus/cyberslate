#!/usr/bin/env python3
"""
tests/hotspot-test.py — Hotspot Hunt (src/apps/app_hotspot.c) over the real Wi-Fi daemon and its stand-in wpa_supplicant
(tests/netd_fixture.py). The app has no socket of its own: what it shows is what the daemon says the radio hears. Its
base stations are the joined network's access points, grouped into units by their addresses, a hidden twin with them,
one heard long ago and a neighbour's left out; Go scans the units' channels only and logs each radio's level as its
beacons come; with no radio to ask it waits, and says so. Usage: python3 -I tests/hotspot-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from netd_fixture import MockNetd, check, ok, wfile
from drive import Slate
host = sys.argv[1] if len(sys.argv) > 1 else None

HEARD = [   # (address, channel, dBm, seconds since it was heard, name)
    ("d8:1b:7a:73:50:01", 5180, -54, 2, "HomeFiber"),     # unit A: a router's two bands …
    ("da:1b:7a:73:50:02", 2437, -61, 3, "HomeFiber"),
    ("de:1b:7a:73:50:05", 5180, -55, 3, ""),              # … and its hidden twin
    ("10:22:33:44:55:61", 2412, -70, 5, "HomeFiber"),     # unit B: the same network from another box
    ("aa:bb:cc:dd:ee:02", 2437, -40, 3, "Neighbor5G"),    # stronger, and not the network joined
    ("10:22:33:44:66:71", 2462, -45, 300, "HomeFiber"),   # heard five minutes ago
]
d = MockNetd()
d.wpa.bss = [dict(id=i, bssid=m, freq=f, level=l, age=a, flags="[WPA2-PSK-CCMP][ESS]", ssid=n) for i, (m, f, l, a, n) in enumerate(HEARD)]
d.wait_event("state CONNECTED", secs=4)
asked = lambda what: [c for c in d.wpa.commands if c.startswith(what)]

s = Slate("hotspot", host=host, env={"CYBERSLATE_NETD_SOCK": d.sock_path}, wait=0.3)
found = s.wait_sees("BASE STATIONS", 8)
w = s.seen().words()
check("the base stations are the joined network's units, strongest first, as the daemon heard them",
      found and [x for x in w if "HomeFiber" in x or "radio" in x or "dBm" in x]
      == ["A  HomeFiber", "3 radios · …73:50:0x", "-54 dBm", "B  HomeFiber", "1 radio · …44:55:6x", "-70 dBm"], w)
check("… after a scan of every channel", asked("SCAN") == ["SCAN"] and s.logged('hotspot: 2 units, 4 radios, 3 channels (connected to "HomeFiber")'), asked("SCAN"))
s.press("Go")
scanned = s.wait_for(lambda: len(asked("SCAN freq=")) >= 3, 4)
d.wpa.bss[0]["level"] = -47                      # (the router's 5 GHz radio, once the slate faces it)
s.wait(5.5)                                      # the countdown's three seconds, and some of the first turn
check("Go: the units' channels are scanned, and nothing else", scanned and set(asked("SCAN freq=")) == {"SCAN freq=5180,2437,2412"}, set(asked("SCAN")))
s.back()                                         # (leaving closes the spin's log)
rows = [l.split("\t") for l in open(f"{s.home}/hotspot/hotspot.tsv").read().splitlines() if l and l[0] != "#"]
by = {m: [int(r[4]) for r in rows if r[2] == m] for m in {r[2] for r in rows}}
check("… each radio's level is logged as its beacons come, the level the radio has then",
      set(by) == {m for m, *_ in HEARD[:4]} and set(by["d8:1b:7a:73:50:01"]) == {-47} and set(by["10:22:33:44:55:61"]) == {-70}
      and all(len(v) >= 3 for v in by.values()), {m: v[:4] for m, v in by.items()})
s.close()

wfile(d.radio_conf, "mode=boondocking\n")        # the radio held off: opening the app does not bring it on
d.cmd("off")
n = len(d.wpa.commands)
s = Slate("hotspot", host=host, env={"CYBERSLATE_NETD_SOCK": d.sock_path}, wait=0.3)
check("no radio to ask: it waits for Wi-Fi, and asks wpa_supplicant nothing",
      s.wait_sees("Waiting for Wi-Fi", 4) and not d.wpa.commands[n:] and "radio=0" in d.cmd("status"), d.wpa.commands[n:])
s.close()
d.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
