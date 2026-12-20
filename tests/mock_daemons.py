#!/usr/bin/env python3
"""
tests/mock_daemons.py — Reusable UNIX-socket mock servers for cyberslate-powerd, cyberslate-netd,
and cyberslate-btd.

Used by:
  - tools/shots.sh (CLI: `python3 tests/mock_daemons.py --serve DIR --shot-seed`)
  - tests/drive.py (`Slate(..., world=True)`)
  - Unit tests (`from mock_daemons import MockDaemons`)

Speaks the exact line protocols parsed by src/boot/{powerd,netd,btd}_cli.c, app_wifinets.c,
and app_bluetooth.c.
"""
import argparse
import os
import signal
import socket
import sys
import threading
import time


DEFAULT_SHOT_PROFILES = [
    {"netid": 1, "ssid": "Harbour Home", "km": "WPA2-PSK"},
    {"netid": 3, "ssid": "Ferry Cafe", "km": "WPA2-PSK"},
    {"netid": 4, "ssid": "Pocket Hotspot", "km": "WPA2-PSK"},
    {"netid": 7, "ssid": "Lighthouse Guest", "km": "WPA2-PSK"},
]

DEFAULT_SHOT_SCANS = [
    {"ssid": "Harbour Home", "sig": 5, "known": True, "secured": True, "km": "WPA2 PSK"},
    {"ssid": "Pocket Hotspot", "sig": 4, "known": True, "secured": True, "km": "WPA2 PSK"},
    {"ssid": "Pier Four Printer", "sig": 3, "known": False, "secured": True, "km": "WPA2 PSK"},
    {"ssid": "Neighbours 5G", "sig": 2, "known": False, "secured": True, "km": "SAE"},
    {"ssid": "Ferry Cafe", "sig": 1, "known": True, "secured": True, "km": "WPA2 PSK"},
]


class _UnixServer:
    def __init__(self, path, handler):
        self.path = path
        self.handler = handler
        self.subs = []
        self.lock = threading.Lock()
        self.stop_ev = threading.Event()
        if os.path.exists(path):
            os.unlink(path)
        self.srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.srv.bind(path)
        self.srv.listen(32)
        self.srv.settimeout(0.2)
        self.thread = threading.Thread(target=self._accept_loop, daemon=True)
        self.thread.start()

    def _accept_loop(self):
        while not self.stop_ev.is_set():
            try:
                conn, _ = self.srv.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            t = threading.Thread(target=self._client_loop, args=(conn,), daemon=True)
            t.start()

    def _client_loop(self, conn):
        subscribed = False
        try:
            conn.settimeout(2.0)
            f = conn.makefile("r", encoding="utf-8", errors="replace")
            for raw in f:
                line = raw.rstrip("\r\n")
                if not line:
                    continue
                if line == "subscribe":
                    conn.sendall(b"ok\n")
                    with self.lock:
                        self.subs.append(conn)
                    subscribed = True
                    # Keep connection open until peer disconnects or server stops
                    conn.settimeout(0.2)
                    while not self.stop_ev.is_set():
                        try:
                            data = conn.recv(64)
                            if not data:
                                break
                        except socket.timeout:
                            continue
                        except OSError:
                            break
                    break
                reply = self.handler(line)
                if reply is not None:
                    conn.sendall(reply.encode("utf-8"))
        except OSError:
            pass
        finally:
            if subscribed:
                with self.lock:
                    if conn in self.subs:
                        self.subs.remove(conn)
            try:
                conn.close()
            except OSError:
                pass

    def push(self, line):
        data = (line.rstrip("\r\n") + "\n").encode("utf-8")
        dead = []
        with self.lock:
            for c in self.subs:
                try:
                    c.sendall(data)
                except OSError:
                    dead.append(c)
            for c in dead:
                self.subs.remove(c)

    def close(self):
        self.stop_ev.set()
        try:
            self.srv.close()
        except OSError:
            pass
        with self.lock:
            for c in list(self.subs):
                try:
                    c.close()
                except OSError:
                    pass
            self.subs.clear()
        self.thread.join(timeout=1.0)
        try:
            if os.path.exists(self.path):
                os.unlink(self.path)
        except OSError:
            pass


class MockDaemons:
    """In-process mock daemons for powerd, netd, and btd."""

    def __init__(
        self,
        sock_dir,
        *,
        light=12,
        light_max=24,
        warmth=0,
        warmth_max=10,
        wifi_radio=1,
        wifi_state="CONNECTED",
        wifi_sig=4,
        wifi_ssid="Harbour Home",
        wifi_ip="192.168.1.42",
        wifi_profiles=None,
        wifi_scans=None,
        bt_state=0,
        bt_paired=None,
        bt_found=None,
        bt_slots=None,
        bt_route="both",
        bt_sco=0,
        auto_join=True,
    ):
        self.sock_dir = os.path.abspath(sock_dir)
        os.makedirs(self.sock_dir, exist_ok=True)
        self.lock = threading.Lock()

        # powerd state
        self.power_state = "active"
        self.light = light
        self.light_max = light_max
        self.warmth = warmth
        self.warmth_max = warmth_max
        self.holds = set()
        self.rtc = 0
        self.led = "off"
        self.powerd_cmds = []

        # netd state
        self.wifi_radio = 1 if wifi_radio else 0
        self.wifi_state = wifi_state if self.wifi_radio else "NOT_CONNECTED"
        self.wifi_sig = wifi_sig
        self.wifi_ssid = wifi_ssid if self.wifi_radio and self.wifi_state == "CONNECTED" else ""
        self.wifi_ip = wifi_ip if self.wifi_radio and self.wifi_state == "CONNECTED" else ""
        self.wifi_profiles = [dict(p) for p in (wifi_profiles if wifi_profiles is not None else [])]
        self.wifi_scans = [dict(s) for s in (wifi_scans if wifi_scans is not None else [])]
        self.auto_join = auto_join
        self.netd_cmds = []

        # btd state (0=OFF, 1=ON, 2=CONNECTED, 3=STARTING, 4=STOPPING)
        self.bt_state = bt_state
        self.bt_paired = [dict(d) for d in (bt_paired if bt_paired is not None else [])]
        self.bt_found = [dict(d) for d in (bt_found if bt_found is not None else [])]
        self.bt_slots = [
            {"addr": "-", "conn": 0, "a2dp": 0, "hfp": 0, "vol": -1, "batt": -1, "chg": 0, "pin": "-", "name": "-"},
            {"addr": "-", "conn": 0, "a2dp": 0, "hfp": 0, "vol": -1, "batt": -1, "chg": 0, "pin": "-", "name": "-"},
        ]
        if bt_slots:
            for i in range(min(2, len(bt_slots))):
                self.bt_slots[i].update(bt_slots[i])
        self.bt_route = bt_route
        self.bt_sco = bt_sco
        self.bt_pin = None  # tuple (addr, code) or None
        self.btd_cmds = []

        self.powerd_sock = os.path.join(self.sock_dir, "powerd.sock")
        self.netd_sock = os.path.join(self.sock_dir, "netd.sock")
        self.btd_sock = os.path.join(self.sock_dir, "btd.sock")

        self._powerd = _UnixServer(self.powerd_sock, self._handle_powerd)
        self._netd = _UnixServer(self.netd_sock, self._handle_netd)
        self._btd = _UnixServer(self.btd_sock, self._handle_btd)

    def env(self):
        return {
            "CYBERSLATE_POWERD_SOCK": self.powerd_sock,
            "CYBERSLATE_NETD_SOCK": self.netd_sock,
            "CYBERSLATE_BTD_SOCK": self.btd_sock,
        }

    def push_powerd(self, line):
        self._powerd.push(line)

    def push_netd(self, line):
        self._netd.push(line)

    def push_btd(self, line):
        self._btd.push(line)

    def close(self):
        self._powerd.close()
        self._netd.close()
        self._btd.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    # ---- powerd handler ----
    def _handle_powerd(self, line):
        with self.lock:
            self.powerd_cmds.append(line)
            parts = line.split()
            if not parts:
                return "err empty\n"
            cmd = parts[0]
            if cmd == "status":
                w = self.warmth if self.warmth is not None else -1
                return (
                    f"ok state={self.power_state} light={self.light} warmth={w} "
                    f"holds={len(self.holds)} rtc={self.rtc}\n"
                )
            if cmd == "light" and len(parts) >= 2:
                sub = parts[1]
                if sub == "get":
                    return f"ok {self.light} {self.light_max}\n"
                if sub == "set" and len(parts) >= 3:
                    self.light = max(0, min(self.light_max, int(parts[2])))
                    return "ok\n"
                if sub == "fade" and len(parts) >= 3:
                    self.light = max(0, min(self.light_max, int(parts[2])))
                    return "ok\n"
            if cmd == "warmth" and len(parts) >= 2:
                sub = parts[1]
                if sub == "get":
                    if self.warmth is None:
                        return "err unavailable\n"
                    return f"ok {self.warmth} {self.warmth_max}\n"
                if sub == "set" and len(parts) >= 3:
                    if self.warmth is None:
                        return "err unavailable\n"
                    self.warmth = max(0, min(self.warmth_max, int(parts[2])))
                    return "ok\n"
            if cmd == "hold" and len(parts) >= 2:
                self.holds.add(parts[1])
                return "ok\n"
            if cmd == "unhold" and len(parts) >= 2:
                self.holds.discard(parts[1])
                return "ok\n"
            if cmd == "sleep":
                self.power_state = "asleep"
                return "ok\n"
            if cmd == "wake":
                self.power_state = "active"
                return "ok\n"
            if cmd == "sleep_ready":
                return "ok\n"
            if cmd == "rtc" and len(parts) >= 2:
                v = parts[1]
                self.rtc = int(v[1:]) if v.startswith("+") else int(v)
                return "ok\n"
            if cmd == "led" and len(parts) >= 2:
                self.led = parts[1]
                return "ok\n"
            return "err unknown\n"

    # ---- netd handler ----
    def _handle_netd(self, line):
        with self.lock:
            self.netd_cmds.append(line)
            parts = line.split()
            if not parts:
                return "err empty\n"
            cmd = parts[0]
            if cmd == "status":
                ssid = self.wifi_ssid if self.wifi_ssid else "-"
                ip = self.wifi_ip if self.wifi_ip else "-"
                return (
                    f"ok radio={self.wifi_radio} state={self.wifi_state} "
                    f"sig={self.wifi_sig} ip={ip} ssid={ssid}\n"
                )
            if cmd == "dump":
                conn = "yes" if (self.wifi_radio and self.wifi_state == "CONNECTED") else "no"
                out = [
                    f"R {self.wifi_radio}",
                    f"C {self.wifi_state}",
                    f"Q {self.wifi_sig}/5",
                    f"N {self.wifi_ssid}",
                    f"Y {conn}",
                ]
                for p in self.wifi_profiles:
                    out.append("P")
                    out.append(f"I {p['netid']}")
                    out.append(f"E {p['ssid']}")
                    if p.get("km"):
                        out.append(f"M {p['km']}")
                for s in self.wifi_scans:
                    out.append("S")
                    out.append(f"E {s['ssid']}")
                    out.append(f"G {s.get('sig', 3)}")
                    out.append(f"K {'yes' if s.get('known') else 'no'}")
                    out.append(f"L {'yes' if s.get('secured', True) else 'no'}")
                    if s.get("km"):
                        out.append(f"M {s['km']}")
                out.append("END")
                return "\n".join(out) + "\n"
            if cmd in ("on", "ensure"):
                self.wifi_radio = 1
                if self.auto_join:
                    if not self.wifi_ssid and self.wifi_profiles:
                        self.wifi_ssid = self.wifi_profiles[0]["ssid"]
                    if self.wifi_ssid:
                        self.wifi_state = "CONNECTED"
                        if not self.wifi_ip:
                            self.wifi_ip = "192.168.1.42"
                return "ok\n"
            if cmd == "off":
                self.wifi_radio = 0
                self.wifi_state = "NOT_CONNECTED"
                self.wifi_ssid = ""
                self.wifi_ip = ""
                return "ok\n"
            if cmd == "scan":
                return "ok\n"
            if cmd in ("join", "reconnect") and len(parts) >= 2:
                nid = int(parts[1])
                self.wifi_radio = 1
                for p in self.wifi_profiles:
                    if p["netid"] == nid:
                        if self.auto_join:
                            self.wifi_ssid = p["ssid"]
                            self.wifi_state = "CONNECTED"
                            if not self.wifi_ip:
                                self.wifi_ip = "192.168.1.42"
                        return "ok\n"
                return "err notfound\n"
            if cmd == "forget" and len(parts) >= 2:
                nid = int(parts[1])
                for i, p in enumerate(self.wifi_profiles):
                    if p["netid"] == nid:
                        if self.wifi_ssid == p["ssid"]:
                            self.wifi_ssid = ""
                            self.wifi_state = "NOT_CONNECTED"
                            self.wifi_ip = ""
                        self.wifi_profiles.pop(i)
                        return "ok\n"
                return "ok\n"
            if cmd == "add-file" and len(parts) >= 2:
                path = line[len("add-file "):].strip()
                ssid, secured, km = "", 1, "WPA2-PSK"
                try:
                    with open(path, "r", encoding="utf-8", errors="replace") as f:
                        lines = [fl.rstrip("\r\n") for fl in f]
                    if lines:
                        ssid = lines[0]
                    if len(lines) >= 2 and lines[1] == "0":
                        secured = 0
                        km = "NONE"
                except OSError:
                    return "err read\n"
                try:
                    os.unlink(path)
                except OSError:
                    pass
                if not ssid:
                    return "err ssid\n"
                existing = next((p for p in self.wifi_profiles if p["ssid"] == ssid), None)
                if existing:
                    nid = existing["netid"]
                else:
                    nid = max((p["netid"] for p in self.wifi_profiles), default=0) + 1
                    self.wifi_profiles.append({"netid": nid, "ssid": ssid, "km": km if secured else "NONE"})
                self.wifi_radio = 1
                if self.auto_join:
                    self.wifi_ssid = ssid
                    self.wifi_state = "CONNECTED"
                    if not self.wifi_ip:
                        self.wifi_ip = "192.168.1.42"
                return f"ok {nid}\n"
            return "err unknown\n"

    # ---- btd handler ----
    def _bt_state_str(self):
        return {0: "OFF", 1: "ON", 2: "CONNECTED", 3: "STARTING", 4: "STOPPING"}.get(self.bt_state, "OFF")

    def _bt_recalc_state(self):
        if self.bt_state == 0:
            return
        nconn = sum(1 for s in self.bt_slots if s["conn"]) + sum(
            1 for d in self.bt_paired if d.get("conn") and d.get("hid")
        )
        self.bt_state = 2 if nconn > 0 else 1

    def _handle_btd(self, line):
        with self.lock:
            self.btd_cmds.append(line)
            parts = line.split()
            if not parts:
                return "err empty\n"
            cmd = parts[0]
            if cmd == "status":
                nconn = sum(1 for s in self.bt_slots if s["conn"])
                radio = 1 if self.bt_state in (1, 2, 3) else 0
                return (
                    f"ok radio={radio} state={self._bt_state_str()} "
                    f"nconn={nconn} route={self.bt_route} sco={self.bt_sco}\n"
                )
            if cmd == "dump":
                out = [
                    f"S {self.bt_state}",
                    f"D {self.bt_route}",
                    f"M {self.bt_sco}",
                ]
                if self.bt_pin:
                    out.append(f"K {self.bt_pin[0]} {self.bt_pin[1]}")
                for i, s in enumerate(self.bt_slots, 1):
                    out.append(
                        f"L {i} {s['addr']} {s['conn']} {s['a2dp']} {s['hfp']} "
                        f"{s['vol']} {s['batt']} {s['chg']} {s['pin']} {s['name']}"
                    )
                for d in self.bt_paired:
                    out.append(
                        f"P {d['addr']} {1 if d.get('conn') else 0} {d.get('slot', 0)} "
                        f"{d.get('cod', 0x240404):x} {1 if d.get('hid') else 0} {d.get('name', '-')}"
                    )
                for f in self.bt_found:
                    out.append(
                        f"F {f['addr']} {f.get('rssi', -55)} {f.get('cod', 0x240404):x} {f.get('name', '-')}"
                    )
                out.append("END")
                return "\n".join(out) + "\n"
            if cmd == "on":
                if self.bt_state == 0:
                    self.bt_state = 1
                self._bt_recalc_state()
                return "ok\n"
            if cmd == "off":
                self.bt_state = 0
                for s in self.bt_slots:
                    s.update(addr="-", conn=0, a2dp=0, hfp=0, name="-")
                for d in self.bt_paired:
                    d["conn"] = 0
                    d["slot"] = 0
                return "ok\n"
            if cmd in ("scan", "scan-stop", "volume"):
                return "ok\n"
            if cmd == "route" and len(parts) >= 2:
                self.bt_route = parts[1]
                return "ok\n"
            if cmd == "swap":
                self.bt_slots[0], self.bt_slots[1] = self.bt_slots[1], self.bt_slots[0]
                return "ok\n"
            if cmd == "pin" and len(parts) >= 3:
                sid = int(parts[1]) - 1
                if 0 <= sid < 2:
                    self.bt_slots[sid]["pin"] = parts[2]
                return "ok\n"
            if cmd in ("pair", "connect") and len(parts) >= 2:
                addr = parts[1].upper()
                if self.bt_state == 0:
                    self.bt_state = 1
                dev = next((d for d in self.bt_paired if d["addr"].upper() == addr), None)
                if not dev:
                    found = next((f for f in self.bt_found if f["addr"].upper() == addr), None)
                    dev = {
                        "addr": addr,
                        "name": found["name"] if found else addr,
                        "cod": found.get("cod", 0x240404) if found else 0x240404,
                        "hid": 0,
                        "conn": 0,
                        "slot": 0,
                    }
                    self.bt_paired.append(dev)
                    self.bt_found = [f for f in self.bt_found if f["addr"].upper() != addr]
                dev["conn"] = 1
                if not dev.get("hid"):
                    slot_idx = next((i for i, s in enumerate(self.bt_slots) if not s["conn"]), 0)
                    dev["slot"] = slot_idx + 1
                    self.bt_slots[slot_idx].update(
                        addr=addr, conn=1, a2dp=1, hfp=1, vol=80, batt=85, chg=0, name=dev["name"]
                    )
                self._bt_recalc_state()
                return "ok\n"
            if cmd == "disconnect" and len(parts) >= 2:
                addr = parts[1].upper()
                for d in self.bt_paired:
                    if d["addr"].upper() == addr:
                        d["conn"] = 0
                        d["slot"] = 0
                for s in self.bt_slots:
                    if s["addr"].upper() == addr:
                        s.update(addr="-", conn=0, a2dp=0, hfp=0, name="-")
                self._bt_recalc_state()
                return "ok\n"
            if cmd == "forget" and len(parts) >= 2:
                addr = parts[1].upper()
                self.bt_paired = [d for d in self.bt_paired if d["addr"].upper() != addr]
                for s in self.bt_slots:
                    if s["addr"].upper() == addr:
                        s.update(addr="-", conn=0, a2dp=0, hfp=0, name="-")
                    if s["pin"].upper() == addr:
                        s["pin"] = "-"
                self._bt_recalc_state()
                return "ok\n"
            return "err unknown\n"


def _main():
    ap = argparse.ArgumentParser(description="Run mock cyberslate powerd/netd/btd UNIX sockets")
    ap.add_argument("--serve", required=True, help="Directory for powerd.sock, netd.sock, btd.sock")
    ap.add_argument("--shot-seed", action="store_true", help="Populate default tools/shots.sh Wi-Fi profiles and scan list")
    ap.add_argument("--light", type=int, default=12)
    ap.add_argument("--warmth", type=int, default=0)
    ap.add_argument("--no-warmth", action="store_true")
    ap.add_argument("--bt", type=int, default=0)
    args = ap.parse_args()

    profiles = DEFAULT_SHOT_PROFILES if args.shot_seed else []
    scans = DEFAULT_SHOT_SCANS if args.shot_seed else []
    warmth = None if args.no_warmth else args.warmth
    md = MockDaemons(
        args.serve,
        light=args.light,
        warmth=warmth,
        wifi_profiles=profiles,
        wifi_scans=scans,
        bt_state=args.bt,
    )

    stop = threading.Event()

    def _sig(*_):
        stop.set()

    signal.signal(signal.SIGTERM, _sig)
    signal.signal(signal.SIGINT, _sig)

    ready_path = os.path.join(args.serve, "ready")
    with open(ready_path, "w", encoding="utf-8") as f:
        f.write("ok\n")

    try:
        while not stop.is_set():
            time.sleep(0.1)
    finally:
        md.close()
        try:
            os.unlink(ready_path)
        except OSError:
            pass


if __name__ == "__main__":
    _main()
