#!/usr/bin/env python3
"""
tests/netd_fixture.py — the real Wi-Fi daemon for a test: cyberslate-netd-host started over stand-ins (MockNetd), with
the small helpers its tests share (check, ok, wfile, rfile). The stand-ins: a fake wpa_supplicant (MockWpaSupplicant:
its control socket's protocol), a DHCP client that runs the real device/dhcp.sh dry, and files in a folder of its own
for the radio's switch, config/radio.conf, the hotspots' marks and the kernel's routes. The daemon is the one beside
the cyberslate-host a test was given (tools/check.sh passes BUILD_DIR/cyberslate-host as argv[1]).

    from netd_fixture import MockNetd, check, ok
    d = MockNetd(extra_env={"CYBERSLATE_NETD_GIVEUP_MS": "900"})
    d.cmd("status"); d.dump(); d.dump("heard"); d.wait_event("state CONNECTED"); d.wpa.auto_connect = False; d.close()
A shell is pointed at it with CYBERSLATE_NETD_SOCK=d.sock_path. It hears the power daemon a test gives it
(os.symlink(p.sock_path, d.powerd_sock), p a powerd_fixture.Powerd), and none until then.

MockNetd(wpa_process=True): the daemon starts the fake wpa_supplicant itself, as it starts the real one on the slate
(CYBERSLATE_NETD_WPA_BIN is a script that runs this file with --wpa). What the daemon does only beside a
wpa_supplicant of its own is seen that way: the keep-alive to a phone's hotspot. d.wpa is then None.
"""
import os, select, shutil, socket, subprocess, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if len(sys.argv) > 1 and os.path.basename(sys.argv[1]).startswith("cyberslate-host"):
    NETD = os.path.join(os.path.dirname(os.path.abspath(sys.argv[1])), "cyberslate-netd-host")
    CYBERSLATE_HOST = os.path.abspath(sys.argv[1])
else:
    NETD = os.path.join(ROOT, ".build/cyberslate/cyberslate-netd-host")
    CYBERSLATE_HOST = os.path.join(ROOT, ".build/cyberslate/cyberslate-host")

ok = []


def check(name, cond, detail=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond or not detail else f"   [{detail}]"))


def wfile(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(text)


def rfile(path):
    return open(path, errors="replace").read().strip() if os.path.exists(path) else ""


class MockWpaSupplicant:
    """In-process UNIX datagram server implementing wpa_supplicant's ctrl_iface protocol."""

    def __init__(self, ctrl_dir, iface="wlan0"):
        self.ctrl_dir = ctrl_dir
        os.makedirs(ctrl_dir, exist_ok=True)
        self.path = os.path.join(ctrl_dir, iface)
        if os.path.exists(self.path):
            os.unlink(self.path)
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.sock.bind(self.path)
        self.sock.settimeout(0.1)

        self.monitors = set()
        self.lock = threading.Lock()
        self.stop = False
        self.saved_count = 0
        self.auto_connect = True
        self.scans = 0
        self.scan_busy = False   # (a scan is running: another is refused, FAIL-BUSY)
        self.commands = []

        self.wpa_state = "DISCONNECTED"
        self.cur_ssid = ""
        self.rssi = -58
        self.networks = {
            0: {"ssid": "HomeFiber", "psk": "supersecret123", "key_mgmt": "WPA-PSK", "enabled": True},
            1: {"ssid": "Coffee Shop", "psk": "", "key_mgmt": "NONE", "enabled": True},
        }
        self.next_id = 2
        self.bss = [
            {"id": 0, "bssid": "aa:bb:cc:dd:ee:01", "freq": 5180, "level": -54, "age": 2,
             "flags": "[WPA2-PSK-CCMP][ESS]", "ssid": "HomeFiber"},
            {"id": 1, "bssid": "aa:bb:cc:dd:ee:02", "freq": 2437, "level": -68, "age": 3,
             "flags": "[WPA2-PSK+SAE-CCMP][ESS]", "ssid": "Neighbor5G"},
            {"id": 2, "bssid": "aa:bb:cc:dd:ee:03", "freq": 2412, "level": -79, "age": 5,
             "flags": "[ESS]", "ssid": "AirportFree"},
        ]
        self.thr = threading.Thread(target=self._serve, daemon=True)
        self.thr.start()

    def push_event(self, text):
        data = f"<3>{text}\n".encode()
        with self.lock:
            dead = []
            for peer in self.monitors:
                try:
                    self.sock.sendto(data, peer)
                except OSError:
                    dead.append(peer)
            for peer in dead:
                self.monitors.discard(peer)

    def _decode_val(self, v):
        if len(v) >= 2 and v[0] == '"' and v[-1] == '"':
            return v[1:-1].replace('\\"', '"').replace("\\\\", "\\")
        # Hex-encoded SSID
        if len(v) >= 2 and len(v) % 2 == 0 and all(c in "0123456789abcdefABCDEF" for c in v):
            return bytes.fromhex(v).decode("utf-8", errors="replace")
        return v

    def _handle(self, cmd, addr):
        with self.lock:
            self.commands.append(cmd)
            if cmd == "PING":
                return "PONG\n"
            if cmd == "ATTACH":
                self.monitors.add(addr)
                return "OK\n"
            if cmd == "DETACH":
                self.monitors.discard(addr)
                return "OK\n"
            if cmd == "STATUS":
                lines = [f"wpa_state={self.wpa_state}"]
                if self.cur_ssid:
                    lines.append(f"ssid={self.cur_ssid}")
                return "\n".join(lines) + "\n"
            if cmd == "SIGNAL_POLL":
                return f"RSSI={self.rssi}\nLINKSPEED=72\nNOISE=-92\nFREQUENCY=5180\n"
            if cmd == "LIST_NETWORKS":
                out = ["network id / ssid / bssid / flags"]
                for nid in sorted(self.networks):
                    n = self.networks[nid]
                    fl = "[CURRENT]" if (self.wpa_state == "COMPLETED" and self.cur_ssid == n["ssid"]) else ("" if n["enabled"] else "[DISABLED]")
                    # Match Rossini's patched wpa_supplicant which wraps LIST_NETWORKS SSIDs in [...]
                    out.append(f"{nid}\t[{n['ssid']}]\tany\t{fl}")
                return "\n".join(out) + "\n"
            if cmd.startswith("GET_NETWORK "):
                parts = cmd.split()
                if len(parts) == 3:
                    nid = int(parts[1])
                    key = parts[2]
                    if nid in self.networks and key in self.networks[nid]:
                        v = str(self.networks[nid][key])
                        if key == "ssid":
                            v = '"' + v.replace("\\", "\\\\").replace('"', '\\"') + '"'
                        return v + "\n"
                return "FAIL\n"
            if cmd.startswith("BSS "):
                parts = cmd.split()
                tok = parts[1]
                mask = 0xffff
                for pt in parts[2:]:
                    if pt.startswith("MASK="):
                        mask = int(pt[5:], 0)
                if tok == "FIRST":
                    b = self.bss[0] if self.bss else None
                elif tok.startswith("NEXT-"):
                    prev = int(tok[5:])
                    nxt = [x for x in self.bss if x["id"] > prev]
                    b = nxt[0] if nxt else None
                else:   # (one access point, by its address)
                    b = next((x for x in self.bss if x["bssid"] == tok), None)
                if not b:
                    return "\n"
                out = [f"id={b['id']}"] if mask & 0x0001 else []
                if mask & 0x0002: out.append(f"bssid={b['bssid']}")
                if mask & 0x0004: out.append(f"freq={b['freq']}")
                if mask & 0x0080: out.append(f"level={b['level']}")
                if mask & 0x0100: out.append(f"tsf={b.get('tsf', 0):016d}")
                if mask & 0x0200: out.append(f"age={b['age']}")
                if mask & 0x0800: out.append(f"flags={b['flags']}")
                if mask & 0x1000: out.append(f"ssid={b['ssid']}")
                return "\n".join(out) + "\n"
            if cmd == "SCAN" or cmd.startswith("SCAN freq="):   # (every channel, or those: a beacon of each heard anew)
                if self.scan_busy:
                    return "FAIL-BUSY\n"
                self.scans += 1
                freqs = [int(f) for f in cmd[10:].split(",")] if cmd != "SCAN" else None
                for x in self.bss:
                    if freqs is None or x["freq"] in freqs:
                        x["tsf"] = x.get("tsf", 0) + 102400
                threading.Timer(0.05, lambda: self.push_event("CTRL-EVENT-SCAN-RESULTS")).start()
                return "OK\n"
            if cmd == "ADD_NETWORK":
                nid = self.next_id
                self.next_id += 1
                self.networks[nid] = {"ssid": "", "psk": "", "key_mgmt": "WPA-PSK", "enabled": False}
                return f"{nid}\n"
            if cmd.startswith("SET_NETWORK "):
                rest = cmd[12:]
                p1 = rest.find(" ")
                p2 = rest.find(" ", p1 + 1)
                if p1 > 0 and p2 > p1:
                    nid = int(rest[:p1])
                    key = rest[p1 + 1:p2]
                    val = rest[p2 + 1:]
                    if nid in self.networks:
                        if key == "ssid":
                            self.networks[nid]["ssid"] = self._decode_val(val)
                        elif key == "psk":
                            self.networks[nid]["psk"] = self._decode_val(val)
                            self.networks[nid]["key_mgmt"] = "WPA-PSK"
                        elif key == "key_mgmt":
                            self.networks[nid]["key_mgmt"] = val
                        return "OK\n"
                return "FAIL\n"
            if cmd.startswith("ENABLE_NETWORK "):
                arg = cmd[15:]
                if arg == "all":
                    for n in self.networks.values():
                        n["enabled"] = True
                    return "OK\n"
                nid = int(arg)
                if nid in self.networks:
                    self.networks[nid]["enabled"] = True
                    return "OK\n"
                return "FAIL\n"
            if cmd.startswith("SELECT_NETWORK "):
                nid = int(cmd[15:])
                if nid in self.networks:
                    for k, n in self.networks.items():
                        n["enabled"] = (k == nid)
                    self.wpa_state = "COMPLETED"
                    self.cur_ssid = self.networks[nid]["ssid"]
                    threading.Timer(0.05, lambda: self.push_event(f"CTRL-EVENT-CONNECTED - Connection to aa:bb:cc:dd:ee:01 completed [id={nid}]")).start()
                    return "OK\n"
                return "FAIL\n"
            if cmd.startswith("REMOVE_NETWORK "):
                nid = int(cmd[15:])
                if nid in self.networks:
                    del self.networks[nid]
                    return "OK\n"
                return "FAIL\n"
            if cmd == "SAVE_CONFIG":
                self.saved_count += 1
                return "OK\n"
            if cmd == "DISCONNECT":
                self.wpa_state = "DISCONNECTED"
                self.cur_ssid = ""
                threading.Timer(0.03, lambda: self.push_event("CTRL-EVENT-DISCONNECTED bssid=aa:bb:cc:dd:ee:01 reason=3")).start()
                return "OK\n"
            if cmd == "RECONNECT":
                if self.networks and self.auto_connect:
                    first = sorted(self.networks)[0]
                    self.wpa_state = "COMPLETED"
                    self.cur_ssid = self.networks[first]["ssid"]
                    threading.Timer(0.05, lambda: self.push_event(f"CTRL-EVENT-CONNECTED - Connection completed [id={first}]")).start()
                return "OK\n"
            return "UNKNOWN COMMAND\n"

    def _serve(self):
        while not self.stop:
            try:
                data, addr = self.sock.recvfrom(2048)
            except socket.timeout:
                continue
            except OSError:
                break
            cmd = data.decode(errors="replace").strip()
            rep = self._handle(cmd, addr)
            try:
                self.sock.sendto(rep.encode(), addr)
            except OSError:
                pass

    def close(self):
        self.stop = True
        self.thr.join(timeout=1.0)
        self.sock.close()
        if os.path.exists(self.path):
            os.unlink(self.path)


class MockNetd:
    """cyberslate-netd-host itself, over the stand-ins; hotspots="SSID\t1\n": config/wifi-hotspots as it starts"""
    def __init__(self, extra_env=None, wpa_process=False, hotspots=""):
        self.tmp = tempfile.mkdtemp(prefix="netd-test-")
        self.sock_path = os.path.join(self.tmp, "netd.sock")
        self.ctrl_dir = os.path.join(self.tmp, "wpa_ctrl")
        self.wpa_conf = os.path.join(self.tmp, "wpa_supplicant.conf")
        self.wmt_file = os.path.join(self.tmp, "wmtWifi")
        self.radio_conf = os.path.join(self.tmp, "radio.conf")
        self.resolv_run = os.path.join(self.tmp, "var-run-resolv.conf")
        self.resolv_tmp = os.path.join(self.tmp, "tmp-resolv.conf")
        self.ntp_log = os.path.join(self.tmp, "ntp.log")
        self.dhcp_log = os.path.join(self.tmp, "dhcp.log")
        self.stderr_log = os.path.join(self.tmp, "stderr.log")
        self.hotspots = os.path.join(self.tmp, "wifi-hotspots")
        self.route = os.path.join(self.tmp, "route")
        self.powerd_sock = os.path.join(self.tmp, "powerd.sock")   # (nothing there: a test links a power daemon's to it)
        wfile(self.wmt_file, "0\n")
        wfile(self.hotspots, hotspots)
        wfile(self.route, "Iface\tDestination\tGateway\nwlan0\t00000000\t0100007F\n")   # (the gateway: 127.0.0.1)

        self.wpa = None if wpa_process else MockWpaSupplicant(self.ctrl_dir, "wlan0")
        self.wpa_bin = os.path.join(self.tmp, "fake-wpa.sh")
        wfile(self.wpa_bin, f"#!/bin/sh\nexec '{sys.executable}' -I '{os.path.abspath(__file__)}' --wpa '{self.ctrl_dir}'\n")
        os.chmod(self.wpa_bin, 0o755)

        # Mock DHCP client that invokes real device/dhcp.sh in dry mode (writes resolv.conf, NTP, notifies netd!)
        dhcp_sh = os.path.join(ROOT, "device/dhcp.sh")
        self.mock_dhcp = os.path.join(self.tmp, "mock-udhcpc.sh")
        wfile(self.mock_dhcp, f"""#!/bin/sh
export CYBERSLATE_NETD_BIN="{NETD}"
export CYBERSLATE_NETD_SOCK="{self.sock_path}"
export CYBERSLATE_RESOLV_RUN="{self.resolv_run}"
export CYBERSLATE_RESOLV_TMP="{self.resolv_tmp}"
export CYBERSLATE_IF_STATE_DIR="{self.tmp}"
export CYBERSLATE_NTP_STAMP="{self.tmp}/ntp-stamp"
export CYBERSLATE_DHCP_LOG="{self.dhcp_log}"
export CYBERSLATE_DHCP_DRY=1
export CYBERSLATE_NTP_CMD='echo ntp-synced >> "{self.ntp_log}"'
export CYBERSLATE_HWCLOCK_CMD='echo hwclock-written >> "{self.ntp_log}"'
export interface=wlan0 ip=192.168.5.77 subnet=255.255.255.0 router=192.168.5.1 dns="1.1.1.1 8.8.8.8" domain="lan"
sh "{dhcp_sh}" bound
sleep 60
""")
        os.chmod(self.mock_dhcp, 0o755)

        self.env = dict(
            os.environ,
            CYBERSLATE_NETD_SOCK=self.sock_path,
            CYBERSLATE_NETD_WPA_CONF=self.wpa_conf,
            CYBERSLATE_NETD_WPA_CTRL_DIR=self.ctrl_dir,
            CYBERSLATE_NETD_IFACE="wlan0",
            CYBERSLATE_NETD_WMT_DEV=self.wmt_file,
            CYBERSLATE_NETD_WPA_BIN=self.wpa_bin if wpa_process else "none",
            CYBERSLATE_NETD_HOTSPOTS=self.hotspots,
            CYBERSLATE_NETD_ROUTE=self.route,
            CYBERSLATE_NETD_DHCP_CMD=f"sh '{self.mock_dhcp}'",
            CYBERSLATE_NETD_FLUSH_CMD="true",
            CYBERSLATE_NETD_RADIO_CONF=self.radio_conf,
            CYBERSLATE_NETD_SIG_POLL_MS="250",
            CYBERSLATE_NETD_REENABLE_MS="600",
            CYBERSLATE_POWERD_SOCK=self.powerd_sock,
        )
        if extra_env:
            self.env.update(extra_env)

        self._err = open(self.stderr_log, "w")
        self.p = subprocess.Popen([NETD], env=self.env, stdout=subprocess.DEVNULL, stderr=self._err)
        for _ in range(50):
            if os.path.exists(self.sock_path):
                break
            time.sleep(0.05)

        self.events = []
        self._sub = self._connect()
        # (an event the daemon sends right behind its answer comes in the same read: the answer is the first line)
        first, _, rest = self.cmd_on(self._sub, "subscribe").partition("\n")
        if first != "ok subscribed":
            self.close()
            raise AssertionError(f"netd_fixture: subscribe answered {first!r}")
        self._sub.setblocking(False)
        self._sbuf = (rest + "\n").encode() if rest else b""

    def _connect(self):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(3.0)
        s.connect(self.sock_path)
        return s

    def cmd_on(self, s, line):
        s.sendall((line + "\n").encode())
        buf = b""
        while b"\n" not in buf:
            ch = s.recv(4096)
            if not ch:
                break
            buf += ch
        return buf.decode(errors="replace").strip()

    def cmd(self, line):
        with self._connect() as s:
            return self.cmd_on(s, line)

    def dump(self, line="dump"):
        """An answer of several lines, up to END: dump, heard …"""
        with self._connect() as s:
            s.sendall((line + "\n").encode())
            buf = b""
            while b"END\n" not in buf:
                ch = s.recv(4096)
                if not ch:
                    break
                buf += ch
            return buf.decode(errors="replace")

    def drain_events(self, wait_s=0.05):
        end = time.time() + wait_s
        while True:
            rem = max(0.0, end - time.time())
            r, _, _ = select.select([self._sub], [], [], rem)
            if not r:
                break
            try:
                chunk = self._sub.recv(4096)
                if not chunk:
                    break
                self._sbuf += chunk
                while b"\n" in self._sbuf:
                    line, self._sbuf = self._sbuf.split(b"\n", 1)
                    txt = line.decode(errors="replace").strip()
                    if txt.startswith("event "):
                        self.events.append(txt[6:])
            except BlockingIOError:
                break

    def wait_event(self, prefix, secs=3.0, start=0):
        end = time.time() + secs
        while time.time() < end:
            self.drain_events(0.05)
            for ev in self.events[start:]:
                if ev.startswith(prefix):
                    return ev
        return None

    def close(self):
        try:
            self._sub.close()
        except Exception:
            pass
        if self.p.poll() is None:
            self.p.terminate()
            try:
                self.p.wait(timeout=2.0)
            except subprocess.TimeoutExpired:
                self.p.kill()
        self._err.close()
        if self.wpa:
            self.wpa.close()
        shutil.rmtree(self.tmp, ignore_errors=True)


if __name__ == "__main__" and sys.argv[1:2] == ["--wpa"]:   # the fake wpa_supplicant as a process, until its daemon is gone
    w = MockWpaSupplicant(sys.argv[2])
    while os.getppid() != 1:
        time.sleep(0.2)
    w.close()
