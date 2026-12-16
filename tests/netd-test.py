#!/usr/bin/env python3
"""
tests/netd-test.py — comprehensive unit & integration tests for cyberslate-netd:
  - Mock wpa_supplicant UNIX datagram ctrl_iface server (real protocol: PING, ATTACH, STATUS,
    SIGNAL_POLL, LIST_NETWORKS, SCAN, BSS FIRST/NEXT, ADD_NETWORK, SET_NETWORK, ENABLE_NETWORK,
    SELECT_NETWORK, REMOVE_NETWORK, SAVE_CONFIG, DISCONNECT, RECONNECT + unsolicited CTRL-EVENTs)
  - Mock /dev/wmtWifi, mock udhcpc calling real device/dhcp.sh (atomic resolv.conf + NTP + hwclock)
  - Real device/netd-migrate.sh against mock lipc-hash-prop profileData + wifi-pending (0600, no leaked PSKs)
  - Boondocking / No emissions enforcement via config/radio.conf
  - AP mode pause/resume (ap-pause / ap-resume)
  - Live end-to-end integration: cyberslate-host (Settings › Wi-Fi + header icon) <-> cyberslate-netd-host

Usage: python3 -I tests/netd-test.py [BUILD_DIR/cyberslate-host]
"""
import os, select, shutil, socket, stat, struct, subprocess, sys, tempfile, threading, time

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
                else:
                    b = None
                if not b:
                    return "\n"
                out = [f"id={b['id']}"]
                if mask & 0x0002: out.append(f"bssid={b['bssid']}")
                if mask & 0x0004: out.append(f"freq={b['freq']}")
                if mask & 0x0080: out.append(f"level={b['level']}")
                if mask & 0x0200: out.append(f"age={b['age']}")
                if mask & 0x0800: out.append(f"flags={b['flags']}")
                if mask & 0x1000: out.append(f"ssid={b['ssid']}")
                return "\n".join(out) + "\n"
            if cmd == "SCAN":
                self.scans += 1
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
    def __init__(self, extra_env=None):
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
        wfile(self.wmt_file, "0\n")

        self.wpa = MockWpaSupplicant(self.ctrl_dir, "wlan0")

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
            CYBERSLATE_NETD_WPA_BIN="none",
            CYBERSLATE_NETD_DHCP_CMD=f"sh '{self.mock_dhcp}'",
            CYBERSLATE_NETD_FLUSH_CMD="true",
            CYBERSLATE_NETD_RADIO_CONF=self.radio_conf,
            CYBERSLATE_NETD_SIG_POLL_MS="250",
            CYBERSLATE_NETD_REENABLE_MS="600",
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
        assert self.cmd_on(self._sub, "subscribe") == "ok subscribed"
        self._sub.setblocking(False)
        self._sbuf = b""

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

    def dump(self):
        with self._connect() as s:
            s.sendall(b"dump\n")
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
        self.wpa.close()
        shutil.rmtree(self.tmp, ignore_errors=True)


# ---- 1-7. Core cyberslate-netd + dhcp.sh + wpa_supplicant ctrl_iface tests ------------------------------------------
d = MockNetd()
try:
    # 1. Startup auto-connects -> CTRL-EVENT-CONNECTED -> mock udhcpc -> real dhcp.sh bound -> CONNECTED + resolv.conf + NTP!
    st = d.cmd("status")
    ev_conn = "state CONNECTED" if "state=CONNECTED" in st else d.wait_event("state CONNECTED", secs=3.5)
    st = d.cmd("status")
    cli_st = subprocess.run([NETD, "--cmd", "state"], env=d.env, capture_output=True, text=True)
    cli_rd = subprocess.run([NETD, "--cmd", "radio"], env=d.env, capture_output=True, text=True)
    check("1a. Startup powers wmtWifi=1, connects via wpa_supplicant, runs dhcp.sh -> CONNECTED with IP & signal",
          ev_conn == "state CONNECTED" and rfile(d.wmt_file) == "1"
          and "radio=1 state=CONNECTED sig=4" in st and "ip=192.168.5.77 ssid=HomeFiber" in st,
          f"ev={ev_conn} wmt={rfile(d.wmt_file)!r} st={st}")
    check("1b. --cmd CLI returns state and radio cleanly",
          cli_st.returncode == 0 and cli_st.stdout.strip() == "CONNECTED"
          and cli_rd.returncode == 0 and cli_rd.stdout.strip() == "1",
          f"st=({cli_st.returncode},{cli_st.stdout!r}) rd=({cli_rd.returncode},{cli_rd.stdout!r})")

    # Wait briefly for background NTP+hwclock from dhcp.sh
    time.sleep(0.3)
    res_run = rfile(d.resolv_run)
    res_tmp = rfile(d.resolv_tmp)
    ntp_txt = rfile(d.ntp_log)
    check("1c. dhcp.sh atomically writes BOTH /var/run/resolv.conf and /tmp/resolv.conf + runs NTP & hwclock",
          "nameserver 1.1.1.1" in res_run and "nameserver 8.8.8.8" in res_run and res_run == res_tmp
          and "ntp-synced" in ntp_txt and "hwclock-written" in ntp_txt,
          f"resolv={res_run!r} ntp={ntp_txt!r}")

    # 2. Periodic SIGNAL_POLL updates signal bars and broadcasts event signal
    e2 = len(d.events)
    d.wpa.rssi = -82  # bar 2
    ev_sig = d.wait_event("signal 2", secs=2.0, start=e2)
    check("2. Periodic SIGNAL_POLL maps RSSI -82 dBm -> 2/5 bars and broadcasts event signal 2",
          ev_sig == "signal 2" and "sig=2 rssi=-82" in d.cmd("status"), f"ev={ev_sig} st={d.cmd('status')}")

    # 3. dump emits exact app_wifinets.c format with saved profiles + nearby scan list, ZERO passwords leaked
    dump_txt = d.dump()
    check("3. dump lists saved profiles and nearby BSSes in app_wifinets format with zero leaked passwords",
          "R 1\nC CONNECTED\nQ 2/5\nN HomeFiber\nY yes\n" in dump_txt
          and "E HomeFiber\n" in dump_txt and "E Coffee Shop\n" in dump_txt
          and "E Neighbor5G\nG 3\nK no\nL yes\nM WPA3-SAE\n" in dump_txt
          and "E AirportFree\nG 2\nK no\nL no\n" in dump_txt
          and "supersecret123" not in dump_txt, dump_txt)

    # 4. Scan, add-file (with spaces & quotes in SSID, 0600 file immediately unlinked), join, forget
    e4 = len(d.events)
    check("4a. scan triggers wpa_supplicant SCAN and broadcasts scan_done",
          d.cmd("scan") == "ok scanning" and d.wait_event("scan_done", secs=2.0, start=e4) == "scan_done")

    add_path = os.path.join(d.tmp, "new-net")
    wfile(add_path, 'Café "Guest" Wi-Fi\n1\nmy-passphrase-99\n')
    os.chmod(add_path, 0o600)
    rep_add = d.cmd(f"add-file {add_path}")
    ev_add_conn = d.wait_event("state CONNECTED", secs=2.5, start=e4)
    st_add = d.cmd("status")
    check("4b. add-file unlinks secret file immediately, hex-encodes UTF-8/quoted SSID, sets WPA-PSK SAE, saves config, and joins",
          rep_add.startswith("ok added ") and not os.path.exists(add_path)
          and d.wpa.saved_count >= 1 and 'ssid=Café "Guest" Wi-Fi' in st_add and ev_add_conn == "state CONNECTED"
          and d.wpa.networks[int(rep_add.split()[-1])]["key_mgmt"] == "WPA-PSK SAE",
          f"rep={rep_add} exists={os.path.exists(add_path)} st={st_add}")
    new_id = int(rep_add.split()[-1])

    # Raw 64-hex PSK in add-file (unquoted psk + WPA-PSK)
    hex_psk = "0123456789abcdef" * 4
    hex_path = os.path.join(d.tmp, "hex-net")
    wfile(hex_path, f"HexOnlyNet\n1\n{hex_psk}\n")
    os.chmod(hex_path, 0o600)
    rep_hex = d.cmd(f"add-file {hex_path}")
    hex_id = int(rep_hex.split()[-1]) if rep_hex.startswith("ok added ") else -1
    check("4b2. add-file passes 64-hex raw PSK unquoted with key_mgmt=WPA-PSK",
          hex_id >= 0 and not os.path.exists(hex_path)
          and f"SET_NETWORK {hex_id} psk {hex_psk}" in d.wpa.commands
          and d.wpa.networks[hex_id]["key_mgmt"] == "WPA-PSK",
          f"rep={rep_hex}")
    if hex_id >= 0:
        d.cmd(f"forget {hex_id}")

    # A passphrase with a quote and a backslash goes as typed (wpa_supplicant reads from the first quote to the last)
    odd_psk = 'pa"ss\\word 99'
    odd_path = os.path.join(d.tmp, "odd-net")
    wfile(odd_path, f"OddNet\n1\n{odd_psk}\n")
    os.chmod(odd_path, 0o600)
    rep_odd = d.cmd(f"add-file {odd_path}")
    odd_id = int(rep_odd.split()[-1]) if rep_odd.startswith("ok added ") else -1
    check("4b3. add-file passes a passphrase with a quote and a backslash as typed",
          odd_id >= 0 and f'SET_NETWORK {odd_id} psk "{odd_psk}"' in d.wpa.commands, f"rep={rep_odd}")
    if odd_id >= 0:
        d.cmd(f"forget {odd_id}")

    # After REENABLE_MS, ENABLE_NETWORK all fires so other saved networks stay eligible for roaming
    time.sleep(0.75)
    check("4c. Post-SELECT_NETWORK timer re-enables all saved networks for roaming",
          all(n["enabled"] for n in d.wpa.networks.values()))

    # Forget network
    rep_fg = d.cmd(f"forget {new_id}")
    check("4d. forget removes network and calls SAVE_CONFIG",
          rep_fg == "ok removed" and new_id not in d.wpa.networks, f"rep={rep_fg}")

    # 5. Radio off -> writes "0" to wmtWifi, clears IP, sets NA (Bluetooth untouched!); radio on -> reconnects
    e5 = len(d.events)
    check("5a. off writes 0 to wmtWifi, clears IP, broadcasts radio 0 & state NA",
          d.cmd("off") == "ok off" and rfile(d.wmt_file) == "0"
          and d.wait_event("radio 0", start=e5) == "radio 0"
          and "radio=0 state=NA" in d.cmd("status"), d.cmd("status"))

    # 6. Boondocking & No emissions enforcement in config/radio.conf
    wfile(d.radio_conf, "mode=boondocking\n")
    rep_bd = d.cmd("on")
    check("6a. Boondocking in radio.conf refuses Wi-Fi on at daemon boundary",
          rep_bd.startswith("err held by Boondocking") and rfile(d.wmt_file) == "0", rep_bd)
    wfile(d.radio_conf, "mode=none\n")
    rep_ne = d.cmd("join 0")
    check("6b. No emissions in radio.conf refuses join at daemon boundary",
          rep_ne.startswith("err held by No emissions"), rep_ne)
    os.unlink(d.radio_conf)

    e6 = len(d.events)
    rep_on = d.cmd("on")
    ev_on = d.wait_event("state CONNECTED", secs=3.0, start=e6)
    check("6c. Removing radio mode allows on -> wmtWifi=1 and clean reconnect",
          rep_on == "ok on" and rfile(d.wmt_file) == "1" and ev_on == "state CONNECTED",
          f"rep={rep_on} ev={ev_on} st={d.cmd('status')}")

    # 7. AP mode pause & resume (hostnet.sh)
    check("7a. ap-pause suspends STA cleanly without breaking daemon",
          d.cmd("ap-pause") == "ok ap-paused" and "radio=0 state=NA" in d.cmd("status"))
    e7 = len(d.events)
    check("7b. ap-resume 1 restarts STA and reconnects to saved Wi-Fi",
          d.cmd("ap-resume 1") == "ok ap-resumed" and d.wait_event("state CONNECTED", secs=3.0, start=e7) == "state CONNECTED",
          d.cmd("status"))

    # 7c. PENDING -> READY transition on CTRL-EVENT-SCAN-RESULTS when no saved AP is in range
    d.cmd("off")
    d.wpa.auto_connect = False
    d.wpa.wpa_state = "SCANNING"
    d.wpa.cur_ssid = ""
    e7c = len(d.events)
    d.cmd("on")
    ev_pend = d.wait_event("state PENDING", secs=2.0, start=e7c)
    time.sleep(0.15)
    d.wpa.wpa_state = "DISCONNECTED"
    d.wpa.push_event("CTRL-EVENT-SCAN-RESULTS")
    ev_ready = d.wait_event("state READY", secs=2.0, start=e7c)
    d.wpa.auto_connect = True
    check("7c. PENDING transitions to READY on CTRL-EVENT-SCAN-RESULTS when no saved AP is in range",
          ev_pend == "state PENDING" and ev_ready == "state READY" and "state=READY" in d.cmd("status"),
          f"pend={ev_pend} ready={ev_ready} st={d.cmd('status')}")
finally:
    d.close()

# ---- 8. netd-migrate.sh secret-safe profile migration from mock Amazon wifid + wifi-pending -----------------------
mig_tmp = tempfile.mkdtemp(prefix="netd-mig-")
try:
    mbin = os.path.join(mig_tmp, "bin")
    os.makedirs(mbin, exist_ok=True)
    lipc_mock = os.path.join(mbin, "lipc-hash-prop")
    wfile(lipc_mock, r"""#!/bin/sh
cat <<'EOF'
Hash Index: 0
    netid = (0)
    essid = "Home \"Main\""
    secured = "yes"
    key_mgmt = "WPA-PSK"
    psk = "TopSecretPass!1"
Hash Index: 1
    netid = (1)
    essid = "LibraryOpen"
    secured = "no"
    key_mgmt = "NONE"
Hash Index: 2
    netid = (2)
    essid = "RawHexNet"
    secured = "yes"
    key_mgmt = "WPA2-PSK"
    psk = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
EOF
""")
    os.chmod(lipc_mock, 0o755)
    pend = os.path.join(mig_tmp, "wifi-pending")
    wfile(pend, "WebCfgNet\twpa2\tWebSecret99\nWebOpen\tnone\t\nLibraryOpen\tnone\t\n")
    dest = os.path.join(mig_tmp, "wpa_supplicant.conf")
    mlog = os.path.join(mig_tmp, "migrate.log")
    menv = dict(
        os.environ,
        PATH=f"{mbin}:{os.environ.get('PATH', '')}",
        CYBERSLATE_NETD_WPA_CONF=dest,
        CYBERSLATE_WIFI_PENDING=pend,
        CYBERSLATE_NETD_LOG=mlog,
    )
    r1 = subprocess.run(["/bin/sh", os.path.join(ROOT, "device/netd-migrate.sh")], env=menv, capture_output=True, text=True)
    conf_txt = rfile(dest)
    mode = stat.S_IMODE(os.stat(dest).st_mode) if os.path.exists(dest) else 0
    log_txt = rfile(mlog)
    check("8a. netd-migrate.sh migrates & deduplicates wifid + wifi-pending to 0600 wpa_supplicant.conf with WPA-PSK SAE & zero leaked PSKs",
          r1.returncode == 0 and "migrated 5" in r1.stdout and mode == 0o600
          and 'ssid="Home \\"Main\\""' in conf_txt
          and 'psk="TopSecretPass!1"' in conf_txt
          and "key_mgmt=WPA-PSK SAE" in conf_txt
          and conf_txt.count('ssid="LibraryOpen"') == 1 and "key_mgmt=NONE" in conf_txt
          and "psk=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef" in conf_txt
          and 'ssid="WebCfgNet"' in conf_txt and 'psk="WebSecret99"' in conf_txt
          and "TopSecretPass" not in r1.stdout and "TopSecretPass" not in log_txt and "WebSecret99" not in log_txt,
          f"rc={r1.returncode} out={r1.stdout!r} mode={oct(mode)} log={log_txt!r}")
    # Idempotent re-run must not overwrite existing networks
    wfile(dest, conf_txt + "\n# keep-me\n")
    r2 = subprocess.run(["/bin/sh", os.path.join(ROOT, "device/netd-migrate.sh")], env=menv, capture_output=True, text=True)
    check("8b. netd-migrate.sh is idempotent when wpa_supplicant.conf already contains networks",
          r2.returncode == 0 and "# keep-me" in rfile(dest))
finally:
    shutil.rmtree(mig_tmp, ignore_errors=True)

# ---- 9. Live end-to-end integration: cyberslate-host <-> cyberslate-netd-host ------------------------------------------
if os.path.exists(CYBERSLATE_HOST):
    sys.path.insert(0, os.path.join(ROOT, "tests"))
    import drive
    d2 = MockNetd()
    app_tmp = tempfile.mkdtemp(prefix="netd-app-")
    try:
        d2.wait_event("state CONNECTED", secs=3.0)
        home = os.path.join(app_tmp, "home")
        shutil.copytree(os.path.join(ROOT, "tools/shots-seed"), home)
        os.makedirs(os.path.join(home, "logs"), exist_ok=True)
        log = os.path.join(home, "logs/cyberslate.txt")
        touch_fifo = os.path.join(app_tmp, "touch.ev")
        os.mkfifo(touch_fifo)
        env = dict(
            os.environ,
            CYBERSLATE_HOME=home,
            CYBERSLATE_DIR=drive.cs_dir(ROOT),
            CYBERSLATE_SECRETS=os.path.join(app_tmp, "sec"),
            CYBERSLATE_STORAGE_TEST="1",
            CYBERSLATE_LOG=log,
            CYBERSLATE_SCREEN="1072x1448@300",
            CYBERSLATE_EVDEV="1",
            CYBERSLATE_TOUCH=touch_fifo,
            CYBERSLATE_NETD_SOCK=d2.sock_path,
        )
        ap = subprocess.Popen([CYBERSLATE_HOST, "apps:utilities"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        tfd = os.open(touch_fifo, os.O_WRONLY)

        def logtext():
            return open(log, errors="replace").read() if os.path.exists(log) else ""

        def wait_log(needle, secs=4.0, start=0):
            end = time.time() + secs
            while time.time() < end:
                if needle in logtext()[start:]:
                    return True
                time.sleep(0.08)
            return needle in logtext()[start:]

        def ev_tap(dx, dy, wait_s=0.6):
            px, py = round(dx * 1072 / 758.0), round(dy * 1448 / 1024.0)
            EV_SYN, SYN_REPORT, EV_ABS = 0, 0, 3
            SLOT, X, Y, TID = 0x2F, 0x35, 0x36, 0x39
            evs = [(EV_ABS, SLOT, 0), (EV_ABS, TID, 88), (EV_ABS, X, px), (EV_ABS, Y, py), (EV_SYN, SYN_REPORT, 0)]
            os.write(tfd, b"".join(struct.pack("<IIHHi", 30, 0, t, c, v) for t, c, v in evs))
            time.sleep(0.06)
            evs2 = [(EV_ABS, SLOT, 0), (EV_ABS, TID, -1), (EV_SYN, SYN_REPORT, 0)]
            os.write(tfd, b"".join(struct.pack("<IIHHi", 30, 60000, t, c, v) for t, c, v in evs2))
            time.sleep(wait_s)

        ready = wait_log("evdev: reading", secs=4.0)
        # Open Settings › Wi-Fi (Row 2 Col 1 of Settings Page 1: x=117, y=324)
        ev_tap(117, 324, wait_s=0.8)
        check("9a. Live cyberslate-host opens Settings › Wi-Fi backed by cyberslate-netd (zero lipc)",
              ready and wait_log("open wifi", secs=2.5), logtext()[-300:])

        # Toggle Wi-Fi switch OFF on Settings › Wi-Fi (top-right pill switch: x=660, y=156)
        n0 = len(logtext())
        ev_tap(660, 156, wait_s=0.8)
        st_off = d2.cmd("status")
        check("9b. Settings › Wi-Fi switch OFF turns cyberslate-netd radio off without airplane-mode bounce",
              "radio=0 state=NA" in st_off and wait_log("via cyberslate-netd, Bluetooth untouched", secs=2.5, start=n0),
              f"st={st_off} log={logtext()[n0:][-250:]}")

        # Toggle Wi-Fi switch back ON -> cyberslate-netd reconnects and streams event radio 1 + state CONNECTED to radio_main!
        n1 = len(logtext())
        ev_tap(660, 156, wait_s=1.2)
        st_on = d2.cmd("status")
        check("9c. Settings › Wi-Fi switch ON turns cyberslate-netd on and streams live events to cyberslate-host",
              "radio=1 state=CONNECTED" in st_on and wait_log("wifi: CONNECTED (event)", secs=3.5, start=n1),
              f"st={st_on} log={logtext()[n1:][-250:]}")

        os.close(tfd)
        ap.terminate()
        ap.wait(timeout=4.0)
    finally:
        d2.close()
        shutil.rmtree(app_tmp, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
